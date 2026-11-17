/* Bounded local-file session state. No sockets, decoder calls or flash writes.
 * All entry points run on the sbwebserver event loop. Radio events, rather than
 * queue delivery, confirm playback. HTTP and Lua boundaries are separate modules. */
#include "local_playback.h"
#include "mongoose.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define LP_EXACT_MAX UINT64_C(9007199254740991)
#define LP_LEASE_MS UINT64_C(30000)
#define LP_STARTUP_MS UINT64_C(20000)
#define LP_SEEK_MS UINT64_C(18000)
#define LP_RETENTION_MS UINT64_C(300000)

typedef struct {
    char id[LP_ID_SIZE];
    LPAction action;
    uint64_t target_ms;
} CommandID;

typedef struct {
    uint64_t principal, accepted_at, renewed_at, terminal_at;
    int started, bridge_seen;
    LPRequest request;
    LPStatus status;
    CommandID ids[LP_COMMAND_IDS_MAX];
    size_t id_count;
    uint64_t seek_sequence, seek_queued_at;
} Session;

struct LocalPlayback {
    char boot_id[LP_ID_SIZE], marker[512];
    uint64_t generation, sequence;
    Session active, history[LP_HISTORY_MAX];
    LPCommand queue[LP_QUEUE_MAX];
    size_t queued;
    int marker_set;
};

static int terminal(LPState s) { return s >= LP_COMPLETED && s <= LP_EXPIRED; }
static int bounded(const char *s, size_t n)
{
    if (!s) return 0;
    for (size_t i = 0; i < n; i++) if (!s[i]) return 1;
    return 0;
}
static int identifier(const char *s, size_t n)
{
    if (!bounded(s, n) || !*s) return 0;
    for (; *s; s++)
        if (!(*s >= 'a' && *s <= 'z') && !(*s >= 'A' && *s <= 'Z') &&
            !(*s >= '0' && *s <= '9') && *s != '.' && *s != '_' && *s != '-') return 0;
    return 1;
}

static int text(const char *s, int required)
{
    const unsigned char *p = (const unsigned char *) s;
    if (!bounded(s, 256) || (required && !*s)) return 0;
    while (*p) {
        unsigned c = *p++, count, i;
        if (c < 32 || c == 127) return 0;
        if (c < 128) continue;
        count = c >= 194 && c <= 223 ? 1 : c >= 224 && c <= 239 ? 2 :
                c >= 240 && c <= 244 ? 3 : 0;
        if (!count || (c == 224 && *p < 160) || (c == 237 && *p > 159) ||
            (c == 240 && *p < 144) || (c == 244 && *p > 143)) return 0;
        for (i = 0; i < count; i++) if (*p < 128 || *p++ > 191) return 0;
    }
    return 1;
}

/* Canonical dotted IPv4 only: reject ambiguous octal/short/hostname forms. */
static int ipv4(const char **cursor, unsigned octets[4])
{
    const char *p = *cursor;
    for (unsigned i = 0; i < 4; i++) {
        const char *start = p;
        unsigned value = 0;
        while (*p >= '0' && *p <= '9') {
            value = value * 10 + (unsigned)(*p++ - '0');
            if (p - start > 3 || value > 255) return 0;
        }
        if (p == start || (p - start > 1 && *start == '0')) return 0;
        octets[i] = value;
        if (i < 3 && *p++ != '.') return 0;
    }
    *cursor = p;
    return octets[0] != 0 && octets[0] != 127 && octets[0] < 224;
}

static int url(const char *s, const unsigned peer[4], unsigned *port)
{
    const char *p;
    unsigned host[4];
    if (!bounded(s, 384) || strncmp(s, "http://", 7)) return 0;
    for (p = s; *p; p++) if ((unsigned char)*p <= 32 || *p == 127 || *p == '#' || *p == '\\') return 0;
    p = s + 7;
    if (!ipv4(&p, host) || memcmp(host, peer, sizeof host)) return 0;
    *port = 80;
    if (*p == ':') {
        const char *start = ++p;
        *port = 0;
        while (*p >= '0' && *p <= '9') {
            *port = *port * 10 + (unsigned)(*p++ - '0');
            if (p - start > 5 || *port > 65535) return 0;
        }
        if (p == start || !*port) return 0;
    }
    return *p == '/';
}

static LPResult validate(const char *peer, const LPRequest *r)
{
    unsigned ip[4], port, art_port;
    if (!peer || !r || !identifier(r->request_id, sizeof r->request_id) ||
        !bounded(r->format, sizeof r->format)) return LP_INVALID;
    if (strcmp(r->format, "mp3") && strcmp(r->format, "flac")) return LP_UNSUPPORTED_FORMAT;
    if (!ipv4(&peer, ip) || *peer || !url(r->audio_url, ip, &port) ||
        !bounded(r->artwork_url, sizeof r->artwork_url) ||
        (r->artwork_url[0] && (!url(r->artwork_url, ip, &art_port) || art_port != port)) ||
        !text(r->title, 1) || !text(r->artist, 0) || !text(r->album, 0) ||
        r->duration_ms > LP_EXACT_MAX ||
        (r->seekable && (!r->duration_ms || r->duration_ms > INT32_MAX || strchr(r->audio_url, '?')))) return LP_INVALID;
    return LP_OK;
}

static int same(const LPIdentity *a, const LPIdentity *b)
{
    return a && b && bounded(a->boot_id, sizeof a->boot_id) &&
        bounded(a->session_id, sizeof a->session_id) &&
        a->generation == b->generation && !strcmp(a->boot_id, b->boot_id) &&
        !strcmp(a->session_id, b->session_id);
}

static int same_request(const LPRequest *a, const LPRequest *b)
{
    return !strcmp(a->audio_url, b->audio_url) && !strcmp(a->format, b->format) &&
        !strcmp(a->title, b->title) && !strcmp(a->artist, b->artist) &&
        !strcmp(a->album, b->album) && !strcmp(a->artwork_url, b->artwork_url) &&
        a->duration_ms == b->duration_ms && a->seekable == b->seekable;
}

static void purge(LocalPlayback *p, uint64_t now)
{
    for (size_t i = 0; i < LP_HISTORY_MAX; i++)
        if (p->history[i].principal && now - p->history[i].terminal_at >= LP_RETENTION_MS)
            memset(&p->history[i], 0, sizeof p->history[i]);
    if (p->active.principal && terminal(p->active.status.state) &&
        now - p->active.terminal_at >= LP_RETENTION_MS)
        memset(&p->active, 0, sizeof p->active);
}

static void limit_history(LocalPlayback *p)
{
    size_t count = 0, oldest = 0;
    if (!p->active.principal || !terminal(p->active.status.state)) return;
    for (size_t i = 0; i < LP_HISTORY_MAX; i++) {
        if (p->history[i].principal) count++;
        if (p->history[i].terminal_at < p->history[oldest].terminal_at) oldest = i;
    }
    if (count == LP_HISTORY_MAX) memset(&p->history[oldest], 0, sizeof p->history[oldest]);
}

static int marker(LocalPlayback *p)
{
    if (!p->marker[0]) return 1;
    if (!p->queued && (!p->active.principal || terminal(p->active.status.state))) {
        if (p->marker_set) unlink(p->marker);
        p->marker_set = 0;
        return 1;
    }
    if (access(p->marker, F_OK)) {
        FILE *f = fopen(p->marker, "w");
        if (!f) return 0;
        if (fclose(f)) return 0;
    }
    p->marker_set = 1;
    return 1;
}

static void drop_commands(LocalPlayback *p, const LPIdentity *id)
{
    size_t kept = 0;
    for (size_t i = 0; i < p->queued; i++)
        if (!same(id, &p->queue[i].identity)) p->queue[kept++] = p->queue[i];
    p->queued = kept;
}

static void enqueue(LocalPlayback *p, const Session *s, LPAction action)
{
    LPCommand *c = &p->queue[p->queued++];
    memset(c, 0, sizeof *c);
    c->identity = s->status.identity;
    c->sequence = ++p->sequence;
    c->action = action;
    if (action == LP_START) c->request = s->request;
}

static void finish(Session *s, LPState state, const char *reason, uint64_t now)
{
    s->status.state = state;
    if (s->status.seek_state == LP_SEEK_PENDING) s->status.seek_state = LP_SEEK_FAILED;
    s->status.revision++;
    snprintf(s->status.terminal_reason, sizeof s->status.terminal_reason, "%s", reason);
    s->terminal_at = now;
}

/* Always reserve one queue entry for expiry Stop. Replacing the active tuple's
 * commands cannot overflow this reserve, including a queue full of old Stops. */
static void terminate(LocalPlayback *p, LPState state, const char *reason, uint64_t now)
{
    drop_commands(p, &p->active.status.identity);
    enqueue(p, &p->active, LP_STOP);
    finish(&p->active, state, reason, now);
    limit_history(p);
    marker(p);
}

LocalPlayback *local_playback_new(const char *marker_path)
{
    unsigned char random[16];
    LocalPlayback *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    if ((marker_path && strlen(marker_path) >= sizeof p->marker) || !mg_random(random, sizeof random)) {
        free(p);
        return NULL;
    }
    for (size_t i = 0; i < sizeof random; i++) snprintf(p->boot_id + i * 2, 3, "%02x", random[i]);
    if (marker_path) snprintf(p->marker, sizeof p->marker, "%s", marker_path);
    /* Playback sessions never survive a server restart. Radio's independent
     * lease cleans up an old decoder even if this process lost all its state. */
    if (p->marker[0]) unlink(p->marker);
    return p;
}

void local_playback_free(LocalPlayback *p)
{
    if (!p) return;
    if (p->marker[0]) unlink(p->marker);
    memset(p, 0, sizeof *p);
    free(p);
}

const char *local_playback_boot_id(const LocalPlayback *p) { return p ? p->boot_id : ""; }
int local_playback_active(const LocalPlayback *p) { return p && p->active.principal && !terminal(p->active.status.state); }
const char *local_playback_state_name(LPState state)
{
    static const char *names[] = {"accepted", "buffering", "playing", "paused", "completed", "stopped", "failed", "preempted", "expired"};
    return state >= LP_ACCEPTED && state <= LP_EXPIRED ? names[state] : "invalid";
}
const char *local_playback_result_name(LPResult result)
{
    static const char *names[] = {"ok", "invalid_request", "unsupported_format", "stale_session", "id_conflict", "queue_full", "command_limit", "bridge_unavailable", "seek_unavailable", "seek_in_progress"};
    return result >= LP_OK && result <= LP_SEEK_IN_PROGRESS ? names[result] : "invalid_request";
}

void local_playback_tick(LocalPlayback *p, uint64_t now)
{
    Session *s;
    if (!p) return;
    purge(p, now);
    s = &p->active;
    if (s->principal && !terminal(s->status.state)) {
        if (!s->started && now - s->accepted_at >= LP_STARTUP_MS)
            terminate(p, LP_FAILED, s->bridge_seen ? "startup_timeout" : "bridge_unavailable", now);
        else if (now - s->renewed_at >= LP_LEASE_MS) terminate(p, LP_EXPIRED, "expired", now);
        else if (s->status.seek_state == LP_SEEK_PENDING && now - s->seek_queued_at >= LP_SEEK_MS)
            terminate(p, LP_FAILED, "seek_timeout", now);
    }
    marker(p);
}

void local_playback_maintenance(LocalPlayback *p, uint64_t now)
{
    if (p && p->active.principal && !terminal(p->active.status.state))
        terminate(p, LP_PREEMPTED, "maintenance_busy", now);
    local_playback_tick(p, now);
}

static Session *find(LocalPlayback *p, uint64_t principal, const LPIdentity *id)
{
    if (p->active.principal && (!principal || p->active.principal == principal) && same(id, &p->active.status.identity)) return &p->active;
    for (size_t i = 0; i < LP_HISTORY_MAX; i++)
        if (p->history[i].principal && (!principal || p->history[i].principal == principal) && same(id, &p->history[i].status.identity)) return &p->history[i];
    return NULL;
}

LPResult local_playback_create(LocalPlayback *p, uint64_t principal,
    const char *peer, const LPRequest *request, uint64_t now, LPStatus *out)
{
    LPResult result;
    Session *slot = NULL, *s;
    if (!p) return LP_NOT_READY;
    if (!principal) return LP_INVALID;
    result = validate(peer, request);
    if (result != LP_OK) return result;
    local_playback_tick(p, now);
    /* Validate before deduplication. Retrying with different bytes is a conflict,
     * including a request ID retained in a terminal record. */
    for (size_t i = 0; i <= LP_HISTORY_MAX; i++) {
        s = i == LP_HISTORY_MAX ? &p->active : &p->history[i];
        if (s->principal == principal && !strcmp(s->request.request_id, request->request_id)) {
            if (!same_request(&s->request, request)) return LP_CONFLICT;
            if (out) *out = s->status;
            return LP_OK;
        }
        if (i < LP_HISTORY_MAX && (!s->principal || (slot && s->terminal_at < slot->terminal_at))) slot = s;
    }
    if (!slot) {
        slot = &p->history[0];
        for (size_t i = 1; i < LP_HISTORY_MAX; i++)
            if (p->history[i].terminal_at < slot->terminal_at) slot = &p->history[i];
    }
    if (p->queued > LP_QUEUE_MAX - 3 || p->generation >= LP_EXACT_MAX || p->sequence >= LP_EXACT_MAX - 3) return LP_QUEUE_FULL;
    s = &p->active;
    /* Establish the marker before changing any owner. A failed scheduling hint
     * must not make a failed Play Now silently preempt the current decoder. */
    if (p->marker[0]) {
        FILE *f = fopen(p->marker, "a");
        if (!f) return LP_NOT_READY;
        if (fclose(f)) return LP_NOT_READY;
        p->marker_set = 1;
    }
    if (s->principal) {
        if (!terminal(s->status.state)) terminate(p, LP_PREEMPTED, "preempted", now);
        *slot = *s;
    }
    memset(s, 0, sizeof *s);
    s->principal = principal;
    s->accepted_at = s->renewed_at = now;
    s->request = *request;
    s->status.state = LP_ACCEPTED;
    s->status.revision = 1;
    s->status.identity.generation = ++p->generation;
    snprintf(s->status.identity.boot_id, LP_ID_SIZE, "%s", p->boot_id);
    snprintf(s->status.identity.session_id, LP_ID_SIZE, "%.32s-%llu", p->boot_id, (unsigned long long)p->generation);
    enqueue(p, s, LP_START);
    if (out) *out = s->status;
    marker(p);
    return LP_OK;
}

LPResult local_playback_status(LocalPlayback *p, uint64_t principal,
    const LPIdentity *id, uint64_t now, LPStatus *out)
{
    Session *s;
    if (!p) return LP_NOT_READY;
    if (!principal) return LP_INVALID;
    local_playback_tick(p, now);
    s = find(p, principal, id);
    if (!s) return LP_STALE_SESSION;
    if (out) *out = s->status;
    return LP_OK;
}

LPResult local_playback_lookup(LocalPlayback *p, uint64_t principal,
    const char *session_id, uint64_t now, LPStatus *out)
{
    if (!p) return LP_NOT_READY;
    if (!principal || !identifier(session_id, LP_ID_SIZE)) return LP_INVALID;
    local_playback_tick(p, now);
    for (size_t i = 0; i <= LP_HISTORY_MAX; i++) {
        Session *s = i == LP_HISTORY_MAX ? &p->active : &p->history[i];
        if (s->principal == principal && !strcmp(s->status.identity.session_id, session_id)) {
            if (out) *out = s->status;
            return LP_OK;
        }
    }
    return LP_STALE_SESSION;
}

static LPResult control(LocalPlayback *p, uint64_t principal,
    const LPIdentity *id, const char *command_id, LPAction action,
    uint64_t target_ms, uint64_t now, LPStatus *out)
{
    Session *s;
    if (!p) return LP_NOT_READY;
    if (!principal || !identifier(command_id, LP_ID_SIZE)) return LP_INVALID;
    local_playback_tick(p, now);
    s = find(p, principal, id);
    if (!s) return LP_STALE_SESSION;
    for (size_t i = 0; i < s->id_count; i++) {
        if (!strcmp(s->ids[i].id, command_id)) {
            if (s->ids[i].action != action || s->ids[i].target_ms != target_ms) return LP_CONFLICT;
            if (out) *out = s->status;
            return LP_OK;
        }
    }
    if (terminal(s->status.state)) return LP_STALE_SESSION;
    if (action != LP_STOP && s->status.seek_state == LP_SEEK_PENDING) return LP_SEEK_IN_PROGRESS;
    if (action == LP_SEEK) {
        if (!s->request.seekable || (s->status.state != LP_PLAYING && s->status.state != LP_PAUSED))
            return LP_SEEK_UNAVAILABLE;
        if (target_ms >= s->request.duration_ms) return LP_INVALID;
    }
    /* Reserve the last deduplication slot for Stop so hitting the bounded
     * command-ID budget cannot strand a paused session. */
    if (s->id_count == LP_COMMAND_IDS_MAX ||
        (s->id_count == LP_COMMAND_IDS_MAX - 1 && action != LP_STOP)) return LP_COMMAND_LIMIT;
    if (p->sequence >= LP_EXACT_MAX - 1) return LP_QUEUE_FULL;
    if (action == LP_STOP) drop_commands(p, id);
    else if (p->queued >= LP_QUEUE_MAX - 1) return LP_QUEUE_FULL;
    snprintf(s->ids[s->id_count].id, LP_ID_SIZE, "%s", command_id);
    s->ids[s->id_count].target_ms = target_ms;
    s->ids[s->id_count++].action = action;
    enqueue(p, s, action);
    if (action == LP_SEEK) {
        p->queue[p->queued - 1].target_ms = target_ms;
        s->seek_sequence = p->sequence;
        s->seek_queued_at = now;
        snprintf(s->status.seek_id, sizeof s->status.seek_id, "%s", command_id);
        s->status.seek_state = LP_SEEK_PENDING;
        s->status.revision++;
    }
    /* Queuing Stop is not a decoder event. Keep the session nonterminal until
     * acknowledgement, and retain its marker even if its lease expires first. */
    if (out) *out = s->status;
    marker(p);
    return LP_OK;
}

LPResult local_playback_control(LocalPlayback *p, uint64_t principal, const LPIdentity *id,
    const char *command_id, LPAction action, uint64_t now, LPStatus *out)
{
    if (action < LP_PAUSE || action > LP_STOP) return LP_INVALID;
    return control(p, principal, id, command_id, action, 0, now, out);
}

LPResult local_playback_seek(LocalPlayback *p, uint64_t principal, const LPIdentity *id,
    const char *command_id, uint64_t target_ms, uint64_t now, LPStatus *out)
{
    return control(p, principal, id, command_id, LP_SEEK, target_ms, now, out);
}

LPResult local_playback_heartbeat(LocalPlayback *p, uint64_t principal,
    const LPIdentity *id, uint64_t now, LPStatus *out)
{
    Session *s;
    if (!p) return LP_NOT_READY;
    if (!principal) return LP_INVALID;
    local_playback_tick(p, now);
    s = find(p, principal, id);
    if (!s || terminal(s->status.state)) return LP_STALE_SESSION;
    /* Coalesce renewal commands without moving their order past pending Stop. */
    for (size_t i = 0; i < p->queued; i++) {
        if (same(id, &p->queue[i].identity) && p->queue[i].action == LP_HEARTBEAT) {
            if (p->sequence >= LP_EXACT_MAX - 1) return LP_QUEUE_FULL;
            /* A response to an earlier fetch must not consume a renewal which
             * was never delivered. Give each coalesced renewal a new sequence. */
            p->queue[i].sequence = ++p->sequence;
            s->renewed_at = now;
            if (out) *out = s->status;
            return LP_OK;
        }
    }
    if (p->queued >= LP_QUEUE_MAX - 1 || p->sequence >= LP_EXACT_MAX - 1) return LP_QUEUE_FULL;
    s->renewed_at = now;
    enqueue(p, s, LP_HEARTBEAT);
    if (out) *out = s->status;
    marker(p);
    return LP_OK;
}

size_t local_playback_commands(LocalPlayback *p, uint64_t now, LPCommand *out, size_t capacity)
{
    size_t count;
    if (!p || !out) return 0;
    local_playback_tick(p, now);
    count = p->queued < capacity ? p->queued : capacity;
    for (size_t i = 0; i < count; i++) {
        out[i] = p->queue[i];
        if (out[i].action != LP_STOP) {
            Session *s = find(p, 0, &out[i].identity);
            if (!s || terminal(s->status.state)) out[i].lease_ms = 0;
            else out[i].lease_ms = (uint32_t)(LP_LEASE_MS - (now - s->renewed_at));
        }
    }
    return count;
}

LPResult local_playback_event_with_seek(LocalPlayback *p, const LPIdentity *id,
    uint64_t ack, LPState state, uint64_t position, const char *reason,
    uint64_t seek_sequence, LPSeekState seek_state, uint64_t now)
{
    Session *s;
    size_t acknowledged = LP_QUEUE_MAX;
    if (!p) return LP_NOT_READY;
    if (state < LP_ACCEPTED || state > LP_EXPIRED || position > LP_EXACT_MAX ||
        seek_state < LP_SEEK_NONE || seek_state > LP_SEEK_FAILED ||
        (!!seek_sequence != (seek_state != LP_SEEK_NONE)) ||
        (reason && *reason && !identifier(reason, 32)) ||
        (!terminal(state) && reason && *reason)) return LP_INVALID;
    local_playback_tick(p, now);
    s = find(p, 0, id);
    /* Old Stops may outlive the bounded history. Their exact queue tuple is
     * sufficient for removal, but never authorizes a status update to a successor. */
    if (ack) {
        for (size_t i = 0; i < p->queued; i++)
            if (p->queue[i].sequence == ack && same(id, &p->queue[i].identity)) acknowledged = i;
        if (acknowledged == LP_QUEUE_MAX) return LP_STALE_SESSION;
        if (p->queue[acknowledged].action == LP_STOP && !terminal(state)) return LP_INVALID;
        if ((!s || terminal(s->status.state)) && p->queue[acknowledged].action != LP_STOP) return LP_STALE_SESSION;
    }
    if (!s && acknowledged == LP_QUEUE_MAX) return LP_STALE_SESSION;
    if (s && !terminal(s->status.state)) {
        if (state == LP_ACCEPTED && s->status.state != LP_ACCEPTED) return LP_INVALID;
        if (state == LP_BUFFERING && s->started) return LP_INVALID;
        if (s->status.seek_state == LP_SEEK_PENDING) {
            if (seek_sequence == s->seek_sequence && seek_state >= LP_SEEK_APPLIED) {
                s->status.seek_state = seek_state;
                s->status.revision++;
            } else if (terminal(state)) {
                s->status.seek_state = LP_SEEK_FAILED;
            }
        }
        s->bridge_seen = 1;
        if (state == LP_PLAYING || state == LP_PAUSED) s->started = 1;
        if (s->status.state != state || s->status.position_ms != position || terminal(state)) {
            s->status.state = state;
            s->status.position_ms = position;
            s->status.revision++;
        }
        if (terminal(state)) {
            snprintf(s->status.terminal_reason, sizeof s->status.terminal_reason, "%s", reason && *reason ? reason : local_playback_state_name(state));
            s->terminal_at = now;
            limit_history(p);
            drop_commands(p, id);
            /* All queued commands for this terminal tuple have been discarded. */
            acknowledged = LP_QUEUE_MAX;
        }
    }
    if (acknowledged != LP_QUEUE_MAX) {
        memmove(&p->queue[acknowledged], &p->queue[acknowledged + 1], (p->queued - acknowledged - 1) * sizeof p->queue[0]);
        p->queued--;
    }
    marker(p);
    return LP_OK;
}

LPResult local_playback_event(LocalPlayback *p, const LPIdentity *id,
    uint64_t ack, LPState state, uint64_t position, const char *reason, uint64_t now)
{
    return local_playback_event_with_seek(p, id, ack, state, position, reason, 0, LP_SEEK_NONE, now);
}
