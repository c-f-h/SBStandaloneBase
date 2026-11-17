/* API v1 boundary. Only this module turns authenticated HTTP into engine calls. */
#define _POSIX_C_SOURCE 200809L
#include "local_playback_http.h"
#include "local_playback.h"
#include "auth.h"
#include "remote.h"
#include "backup.h"
#include "firmware.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define BODY_MAX 8192
#define EXACT_MAX UINT64_C(9007199254740991)
static LocalPlayback *playback;

static int eq(struct mg_str s, const char *v) { return s.len == strlen(v) && !memcmp(s.buf, v, s.len); }
static int prefix(struct mg_str s, const char *v) { return s.len >= strlen(v) && !memcmp(s.buf, v, strlen(v)); }
static int route(struct mg_str s) { return prefix(s, "/api/local-playback/") || prefix(s, "/api/internal/local-playback/"); }
static int whitespace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
static void skip(struct mg_str s, size_t *i) { while (*i < s.len && whitespace(s.buf[*i])) (*i)++; }

static void reply(struct mg_connection *c, int code, const char *body)
{
    mg_http_reply(c, code, "Content-Type: application/json\r\nCache-Control: no-store\r\n"
        "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n", "%s", body);
}
static void error(struct mg_connection *c, int code, const char *name)
{
    char b[128];
    snprintf(b, sizeof b, "{\"error\":\"%s\"}", name);
    reply(c, code, b);
}
static void result(struct mg_connection *c, LPResult r)
{
    error(c, r == LP_INVALID || r == LP_UNSUPPORTED_FORMAT ? 400 : r == LP_NOT_READY ? 503 : 409,
        local_playback_result_name(r));
}

/* Strict shallow objects: no unknown/duplicate/escaped keys, trailing commas or
 * trailing data. Values are subsequently decoded by the expected field type. */
static int object(struct mg_str s, const char *const *names, size_t n, struct mg_str *values)
{
    size_t i = 0;
    unsigned seen = 0;
    memset(values, 0, n * sizeof *values);
    skip(s, &i);
    if (i == s.len || s.buf[i++] != '{') return 0;
    skip(s, &i);
    if (i < s.len && s.buf[i] == '}') { i++; skip(s, &i); return i == s.len; }
    for (;;) {
        size_t start, key, k;
        int len = 0, off;
        if (i == s.len || s.buf[i++] != '"') return 0;
        start = i;
        while (i < s.len && s.buf[i] != '"') {
            if ((unsigned char)s.buf[i] < 32 || s.buf[i] == '\\') return 0;
            i++;
        }
        if (i == s.len) return 0;
        key = i - start;
        for (k = 0; k < n; k++) if (key == strlen(names[k]) && !memcmp(s.buf + start, names[k], key)) break;
        if (k == n || (seen & (1u << k))) return 0;
        seen |= 1u << k;
        i++; skip(s, &i);
        if (i == s.len || s.buf[i++] != ':') return 0;
        skip(s, &i);
        off = mg_json_get(mg_str_n(s.buf + i, s.len - i), "$", &len);
        if (off != 0 || len <= 0 || (size_t)len > s.len - i) return 0;
        values[k] = mg_str_n(s.buf + i, (size_t)len);
        i += (size_t)len; skip(s, &i);
        if (i == s.len) return 0;
        if (s.buf[i] == '}') { i++; skip(s, &i); return i == s.len; }
        if (s.buf[i++] != ',') return 0;
        skip(s, &i);
    }
}

static int number(struct mg_str s, uint64_t minimum, uint64_t *out)
{
    uint64_t v = 0;
    if (!s.len || (s.len > 1 && s.buf[0] == '0')) return 0;
    for (size_t i = 0; i < s.len; i++) {
        if (s.buf[i] < '0' || s.buf[i] > '9') return 0;
        v = v * 10 + (unsigned)(s.buf[i] - '0');
        if (v > EXACT_MAX) return 0;
    }
    if (v < minimum) return 0;
    *out = v;
    return 1;
}
static int hex4(const char *s, unsigned *out)
{
    *out = 0;
    for (unsigned i = 0; i < 4; i++) {
        unsigned c = (unsigned char)s[i], v;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else return 0;
        *out = *out * 16 + v;
    }
    return 1;
}
/* Mongoose's tiny unescaper supports only one-byte \u escapes. Decode actual
 * Unicode here (including surrogate pairs); reject embedded NUL and controls. */
static int string(struct mg_str s, char *out, size_t capacity, int optional)
{
    size_t used = 0;
    if (!s.len) { out[0] = 0; return optional; }
    if (s.len < 2 || s.buf[0] != '"' || s.buf[s.len - 1] != '"') return 0;
    for (size_t i = 1; i < s.len - 1; i++) {
        unsigned c = (unsigned char)s.buf[i];
        unsigned char bytes[4];
        size_t n = 1;
        if (c == '\\') {
            if (++i >= s.len - 1) return 0;
            c = (unsigned char)s.buf[i];
            if (c == 'u') {
                if (i + 4 >= s.len - 1 || !hex4(s.buf + i + 1, &c)) return 0;
                i += 4;
                if (c >= 0xd800 && c <= 0xdbff) {
                    unsigned low;
                    if (i + 6 >= s.len - 1 || s.buf[i + 1] != '\\' || s.buf[i + 2] != 'u' ||
                        !hex4(s.buf + i + 3, &low) || low < 0xdc00 || low > 0xdfff) return 0;
                    c = 0x10000 + (c - 0xd800) * 1024 + low - 0xdc00;
                    i += 6;
                } else if (c >= 0xdc00 && c <= 0xdfff) return 0;
            } else if (c != '"' && c != '\\' && c != '/') return 0;
        } else if (c == '"') return 0;
        if (c < 32 || c == 127) return 0;
        /* Raw UTF-8 bytes are preserved, then validated by the engine. */
        if (c < 128 || (unsigned char)s.buf[i] >= 128) bytes[0] = (unsigned char)c;
        else if (c < 0x800) { bytes[0] = 0xc0 | (c >> 6); bytes[1] = 0x80 | (c & 63); n = 2; }
        else if (c < 0x10000) { bytes[0] = 0xe0 | (c >> 12); bytes[1] = 0x80 | ((c >> 6) & 63); bytes[2] = 0x80 | (c & 63); n = 3; }
        else { bytes[0] = 0xf0 | (c >> 18); bytes[1] = 0x80 | ((c >> 12) & 63); bytes[2] = 0x80 | ((c >> 6) & 63); bytes[3] = 0x80 | (c & 63); n = 4; }
        if (used + n >= capacity) return 0;
        memcpy(out + used, bytes, n); used += n;
    }
    out[used] = 0;
    return 1;
}

static int identity(struct mg_str boot, struct mg_str session, struct mg_str generation, LPIdentity *id)
{
    memset(id, 0, sizeof *id);
    return string(boot, id->boot_id, sizeof id->boot_id, 0) && id->boot_id[0] &&
        string(session, id->session_id, sizeof id->session_id, 0) && id->session_id[0] &&
        number(generation, 1, &id->generation);
}

static const char *const seek_states[] = {"", "pending", "applied", "failed"};

static void status_reply(struct mg_connection *c, int code, const LPStatus *s)
{
    char body[1024];
    size_t used = mg_snprintf(body, sizeof body, "{\"api_version\":1,\"boot_id\":%m,\"session_id\":%m,"
        "\"generation\":%llu,\"revision\":%llu,\"state\":%m,\"position_ms\":%llu,\"terminal_reason\":%m",
        MG_ESC(s->identity.boot_id), MG_ESC(s->identity.session_id), (unsigned long long)s->identity.generation,
        (unsigned long long)s->revision, MG_ESC(local_playback_state_name(s->state)),
        (unsigned long long)s->position_ms, MG_ESC(s->terminal_reason));
    if (s->seek_state != LP_SEEK_NONE)
        used += mg_snprintf(body + used, sizeof body - used, ",\"seek_id\":%m,\"seek_state\":%m",
            MG_ESC(s->seek_id), MG_ESC(seek_states[s->seek_state]));
    snprintf(body + used, sizeof body - used, "}");
    reply(c, code, body);
}

int local_playback_http_init(void)
{
    local_playback_http_free();
    (void)mkdir("/tmp/standalonebase", 0700);
    playback = local_playback_new("/tmp/standalonebase/local-playback-active");
    return playback != NULL;
}
void local_playback_http_free(void) { local_playback_free(playback); playback = NULL; }
static void tick_at(uint64_t now)
{
    if (local_playback_active(playback) && (backup_busy() || firmware_remote_locked()))
        local_playback_maintenance(playback, now);
    else local_playback_tick(playback, now);
}
void local_playback_http_tick(void) { tick_at(mg_millis()); }

int local_playback_http_headers(struct mg_connection *c, struct mg_http_message *m)
{
    struct mg_str *cl;
    uint64_t length = 0;
    unsigned lengths = 0;
    if (!route(m->uri)) return 0;
    for (size_t i = 0; i < MG_MAX_HTTP_HEADERS && m->headers[i].name.len; i++)
        if (mg_strcasecmp(m->headers[i].name, mg_str("Content-Length")) == 0) lengths++;
    cl = mg_http_get_header(m, "Content-Length");
    if (mg_http_get_header(m, "Transfer-Encoding") || lengths > 1 ||
        (cl && !number(*cl, 0, &length))) error(c, 400, "invalid_request");
    else if (eq(m->method, "POST") && !cl) error(c, 411, "content_length_required");
    else if (length > BODY_MAX) error(c, 413, "request_too_large");
    else if (!eq(m->method, "POST") && length) error(c, 400, "invalid_request");
    else return 0;
    c->is_draining = 1;
    return 1;
}

static int create(struct mg_connection *c, struct mg_http_message *m, uint64_t principal, uint64_t now)
{
    static const char *const fields[] = {"api_version", "request_id", "audio_url", "format", "track", "seekable"};
    static const char *const tags[] = {"title", "artist", "album", "duration_ms", "artwork_url"};
    struct mg_str v[6], t[5];
    LPRequest r = {0}; LPStatus s; LPResult res; uint64_t version;
    char peer[32];
    if (c->rem.is_ip6 || !object(m->body, fields, 6, v) || !number(v[0], 1, &version) || version != 1 ||
        (v[5].len && !eq(v[5], "true") && !eq(v[5], "false")) ||
        !string(v[1], r.request_id, sizeof r.request_id, 0) ||
        !string(v[2], r.audio_url, sizeof r.audio_url, 0) || !string(v[3], r.format, sizeof r.format, 0) ||
        !object(v[4], tags, 5, t) || !string(t[0], r.title, sizeof r.title, 0) ||
        !string(t[1], r.artist, sizeof r.artist, 1) || !string(t[2], r.album, sizeof r.album, 1) ||
        (t[3].len && !number(t[3], 1, &r.duration_ms)) || !string(t[4], r.artwork_url, sizeof r.artwork_url, 1)) {
        error(c, 400, "invalid_request"); return 1;
    }
    r.seekable = eq(v[5], "true");
    snprintf(peer, sizeof peer, "%u.%u.%u.%u", c->rem.ip[0], c->rem.ip[1], c->rem.ip[2], c->rem.ip[3]);
    res = local_playback_create(playback, principal, peer, &r, now, &s);
    if (res != LP_OK) result(c, res); else status_reply(c, 202, &s);
    return 1;
}

static void commands(struct mg_connection *c, uint64_t now)
{
    LPCommand batch[4];
    size_t n = local_playback_commands(playback, now, batch, 4), used;
    char *body = malloc(48000);
    static const char *actions[] = {"start", "pause", "play", "stop", "heartbeat", "seek"};
    if (!body) { error(c, 503, "bridge_unavailable"); return; }
    used = mg_snprintf(body, 48000, "{\"api_version\":1,\"boot_id\":%m,\"commands\":[", MG_ESC(local_playback_boot_id(playback)));
    for (size_t i = 0; i < n; i++) {
        LPCommand *cmd = &batch[i]; LPRequest *r = &cmd->request;
        used += mg_snprintf(body + used, 48000 - used, "%s{\"boot_id\":%m,\"session_id\":%m,\"generation\":%llu,"
            "\"sequence\":%llu,\"action\":%m,\"lease_ms\":%u,\"audio_url\":%m,\"format\":%m,"
            "\"track\":{\"title\":%m,\"artist\":%m,\"album\":%m,\"duration_ms\":%llu,\"artwork_url\":%m}",
            i ? "," : "", MG_ESC(cmd->identity.boot_id), MG_ESC(cmd->identity.session_id),
            (unsigned long long)cmd->identity.generation, (unsigned long long)cmd->sequence,
            MG_ESC(actions[cmd->action]), cmd->lease_ms, MG_ESC(r->audio_url), MG_ESC(r->format),
            MG_ESC(r->title), MG_ESC(r->artist), MG_ESC(r->album), (unsigned long long)r->duration_ms, MG_ESC(r->artwork_url));
        if (cmd->action == LP_SEEK)
            used += mg_snprintf(body + used, 48000 - used, ",\"target_ms\":%llu", (unsigned long long)cmd->target_ms);
        body[used++] = '}';
    }
    snprintf(body + used, 48000 - used, "]}");
    reply(c, 200, body);
    free(body);
}

static void event(struct mg_connection *c, struct mg_http_message *m, uint64_t now)
{
    static const char *const fields[] = {"boot_id", "session_id", "generation", "sequence", "state", "position_ms", "terminal_reason", "seek_sequence", "seek_state"};
    struct mg_str v[9]; LPIdentity id; uint64_t seq, position, seek_seq = 0; char state[16], reason[32], seek[16];
    LPState parsed; LPResult res; LPSeekState seek_state = LP_SEEK_NONE;
    if (!object(m->body, fields, 9, v) || !identity(v[0], v[1], v[2], &id) ||
        !number(v[3], 0, &seq) || !string(v[4], state, sizeof state, 0) ||
        !number(v[5], 0, &position) || !string(v[6], reason, sizeof reason, 1) ||
        (!!v[7].len != !!v[8].len) ||
        (v[7].len && (!number(v[7], 1, &seek_seq) || !string(v[8], seek, sizeof seek, 0)))) {
        error(c, 400, "invalid_request"); return;
    }
    if (seek_seq) {
        for (seek_state = LP_SEEK_PENDING; seek_state <= LP_SEEK_FAILED; seek_state++)
            if (!strcmp(seek, seek_states[seek_state])) break;
    }
    for (parsed = LP_ACCEPTED; parsed <= LP_EXPIRED; parsed++) if (!strcmp(state, local_playback_state_name(parsed))) break;
    res = local_playback_event_with_seek(playback, &id, seq, parsed, position, reason, seek_seq, seek_state, now);
    if (res != LP_OK) result(c, res); else reply(c, 200, "{\"ok\":true}");
}

int local_playback_http_handle(struct mg_connection *c, struct mg_http_message *m, int readonly)
{
    uint64_t principal = 0, now = mg_millis();
    int internal, write;
    const char *sessions = "/api/local-playback/sessions/";
    size_t base = strlen(sessions);
    if (!route(m->uri)) return 0;
    internal = prefix(m->uri, "/api/internal/local-playback/");
    if (!auth_origin_ok(m)) { error(c, 403, "cross_origin"); return 1; }
    if (internal) {
        if (!remote_internal_authorized(c, m)) { error(c, 403, "unauthorized"); return 1; }
    } else {
        principal = auth_request_principal(c, m, NULL);
        if (!principal) { error(c, 401, "unauthorized"); return 1; }
    }
    if (!playback) { error(c, 503, "bridge_unavailable"); return 1; }
    tick_at(now);
    if (m->body.len > BODY_MAX) { error(c, 413, "request_too_large"); return 1; }
    write = eq(m->method, "POST");
    if (write) {
        struct mg_str *ct = mg_http_get_header(m, "Content-Type");
        if (!ct || (!eq(*ct, "application/json") && !prefix(*ct, "application/json;"))) {
            error(c, 415, "content_type_required"); return 1;
        }
        if (!internal && readonly) { error(c, 403, "read_only"); return 1; }
        if (!internal && (backup_busy() || firmware_remote_locked())) { error(c, 423, "maintenance_busy"); return 1; }
    }
    if (internal) {
        if (eq(m->uri, "/api/internal/local-playback/commands") && eq(m->method, "GET")) commands(c, now);
        else if (eq(m->uri, "/api/internal/local-playback/events") && write) event(c, m, now);
        else error(c, 404, "not_found");
        return 1;
    }
    if (eq(m->uri, "/api/local-playback/capabilities") && eq(m->method, "GET")) {
        char b[512];
        mg_snprintf(b, sizeof b, "{\"api_version\":1,\"boot_id\":%m,\"ready\":%s,\"bridge\":\"on_demand\","
            "\"formats\":[\"mp3\",\"flac\"],\"controls\":[\"pause\",\"play\",\"stop\",\"seek\"],\"command_limit\":127,\"lease_ms\":30000}",
            MG_ESC(local_playback_boot_id(playback)), readonly || backup_busy() || firmware_remote_locked() ? "false" : "true");
        reply(c, 200, b); return 1;
    }
    if (eq(m->uri, "/api/local-playback/sessions") && write) return create(c, m, principal, now);
    if (prefix(m->uri, sessions)) {
        const char *slash = memchr(m->uri.buf + base, '/', m->uri.len - base);
        size_t n = slash ? (size_t)(slash - m->uri.buf) - base : m->uri.len - base;
        char sid[LP_ID_SIZE]; LPStatus s; LPResult res;
        if (!n || n >= sizeof sid) { error(c, 400, "invalid_request"); return 1; }
        memcpy(sid, m->uri.buf + base, n); sid[n] = 0;
        if (!slash && eq(m->method, "GET")) {
            res = local_playback_lookup(playback, principal, sid, now, &s);
        } else if (slash && write) {
            static const char *const fields[] = {"boot_id", "generation", "command_id", "action", "target_ms"};
            struct mg_str v[5]; LPIdentity id; char cid[LP_ID_SIZE], action[16]; uint64_t target;
            struct mg_str suffix = mg_str_n(slash, m->uri.len - (size_t)(slash - m->uri.buf));
            int heartbeat = eq(suffix, "/heartbeat");
            if (!heartbeat && !eq(suffix, "/commands")) { error(c, 404, "not_found"); return 1; }
            memset(&id, 0, sizeof id); strcpy(id.session_id, sid);
            if (!object(m->body, fields, heartbeat ? 2 : 5, v) ||
                !string(v[0], id.boot_id, sizeof id.boot_id, 0) || !number(v[1], 1, &id.generation)) {
                error(c, 400, "invalid_request"); return 1;
            }
            if (heartbeat) res = local_playback_heartbeat(playback, principal, &id, now, &s);
            else {
                LPAction a;
                if (!string(v[2], cid, sizeof cid, 0) || !string(v[3], action, sizeof action, 0)) { error(c, 400, "invalid_request"); return 1; }
                a = !strcmp(action, "pause") ? LP_PAUSE : !strcmp(action, "play") ? LP_PLAY : !strcmp(action, "stop") ? LP_STOP : LP_START;
                if (!strcmp(action, "seek")) {
                    if (!number(v[4], 0, &target)) { error(c, 400, "invalid_request"); return 1; }
                    res = local_playback_seek(playback, principal, &id, cid, target, now, &s);
                } else if (v[4].len) {
                    error(c, 400, "invalid_request"); return 1;
                } else res = local_playback_control(playback, principal, &id, cid, a, now, &s);
            }
        } else { error(c, 405, "method_not_allowed"); return 1; }
        if (res != LP_OK) result(c, res); else status_reply(c, write ? 202 : 200, &s);
        return 1;
    }
    error(c, 404, "not_found");
    return 1;
}
