/* Real engine, deterministic monotonic time; no device or mocked state machine. */
#include "local_playback.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *peer = "192.168.1.12";
static LPRequest request(const char *id)
{
    LPRequest r = {0};
    snprintf(r.request_id, sizeof r.request_id, "%s", id);
    strcpy(r.audio_url, "http://192.168.1.12:12345/s/token/audio.mp3");
    strcpy(r.artwork_url, "http://192.168.1.12:12345/s/token/cover.jpg");
    strcpy(r.format, "mp3");
    strcpy(r.title, "Track \xc3\xa4");
    strcpy(r.artist, "Artist");
    strcpy(r.album, "Album");
    r.duration_ms = 180000;
    return r;
}

static size_t commands(LocalPlayback *p, uint64_t now, LPCommand *out)
{
    return local_playback_commands(p, now, out, LP_QUEUE_MAX);
}

static void admission(void)
{
    LocalPlayback *p = local_playback_new(NULL);
    LPRequest r = request("one"), bad;
    LPStatus a, retry, other;
    LPCommand batch[LP_QUEUE_MAX];
    assert(p && strlen(local_playback_boot_id(p)) == 32);
    assert(local_playback_create(p, 0, peer, &r, 0, &a) == LP_INVALID);
    assert(local_playback_create(p, 1, peer, &r, 0, &a) == LP_OK);
    assert(a.state == LP_ACCEPTED && a.revision == 1 && a.identity.generation == 1);
    assert(commands(p, 0, batch) == 1 && batch[0].action == LP_START && batch[0].lease_ms == 30000);
    assert(!strcmp(batch[0].request.artist, "Artist") && !strcmp(batch[0].request.album, "Album"));
    assert(local_playback_create(p, 1, peer, &r, 100, &retry) == LP_OK);
    assert(!memcmp(&a, &retry, sizeof a) && commands(p, 100, batch) == 1);
    bad = r; strcpy(bad.title, "Changed");
    assert(local_playback_create(p, 1, peer, &bad, 100, &retry) == LP_CONFLICT);
    assert(local_playback_status(p, 2, &a.identity, 100, &retry) == LP_STALE_SESSION);
    assert(local_playback_control(p, 2, &a.identity, "pause", LP_PAUSE, 100, &retry) == LP_STALE_SESSION);
    assert(local_playback_heartbeat(p, 2, &a.identity, 100, &retry) == LP_STALE_SESSION);
    /* Identical invocation IDs are isolated by the authenticated principal. */
    assert(local_playback_create(p, 2, peer, &r, 100, &other) == LP_OK);
    assert(other.identity.generation == 2);
    assert(local_playback_status(p, 1, &a.identity, 100, &retry) == LP_OK && retry.state == LP_PREEMPTED);
    assert(local_playback_create(p, 1, peer, &r, 100, &retry) == LP_OK && retry.state == LP_PREEMPTED);
    assert(commands(p, 100, batch) == 2 && batch[0].action == LP_STOP && batch[1].action == LP_START);
    local_playback_free(p);
}

static void validation(void)
{
    const char *bad_urls[] = {
        "https://192.168.1.12/a", "http://localhost/a", "http://127.0.0.1/a",
        "http://0.1.2.3/a", "http://224.0.0.1/a", "http://255.255.255.255/a",
        "http://192.168.1.13/a", "http://192.168.001.12/a", "http://192.168.1.12",
        "http://u@192.168.1.12/a", "http://192.168.1.12:0/a", "http://192.168.1.12:65536/a",
        "http://192.168.1.12:999999999999/a", "http://192.168.1.12/a#f",
        "http://192.168.1.12/a b", "http://192.168.1.12/a\\b", "http://192.168.1.12\r/a",
        "http://192.168.1.12.evil/a", "http://192.168.1.12:80@evil/a",
        "http://192.168.1.12?x/a", "http://192.168.1.12:/a", "http://192.168.1.12:1x/a"
    };
    const char *bad_text[] = {"", "a\n", "\x7f", "\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe0\x80\x80", "\xf0\x80\x80\x80", "\xe2\x82", "\xff"};
    LocalPlayback *p = local_playback_new(NULL);
    LPRequest r;
    LPStatus out;
    LPCommand batch[LP_QUEUE_MAX];
    for (size_t i = 0; i < sizeof bad_urls / sizeof bad_urls[0]; i++) {
        r = request("invalid"); strcpy(r.audio_url, bad_urls[i]);
        assert(local_playback_create(p, 1, peer, &r, 0, &out) == LP_INVALID);
    }
    for (size_t i = 0; i < sizeof bad_text / sizeof bad_text[0]; i++) {
        r = request("invalid"); strcpy(r.title, bad_text[i]);
        assert(local_playback_create(p, 1, peer, &r, 0, &out) == LP_INVALID);
    }
    r = request("invalid"); memset(r.artist, 'x', sizeof r.artist);
    assert(local_playback_create(p, 1, peer, &r, 0, &out) == LP_INVALID);
    r = request("invalid"); memset(r.audio_url, 'x', sizeof r.audio_url);
    assert(local_playback_create(p, 1, peer, &r, 0, &out) == LP_INVALID);
    r = request("bad/id");
    assert(local_playback_create(p, 1, peer, &r, 0, &out) == LP_INVALID);
    r = request("invalid"); strcpy(r.format, "aac");
    assert(local_playback_create(p, 1, peer, &r, 0, &out) == LP_UNSUPPORTED_FORMAT);
    r = request("invalid"); strcpy(r.artwork_url, "http://192.168.1.12:12346/cover.jpg");
    assert(local_playback_create(p, 1, peer, &r, 0, &out) == LP_INVALID);
    r = request("invalid"); r.duration_ms = UINT64_C(9007199254740992);
    assert(local_playback_create(p, 1, peer, &r, 0, &out) == LP_INVALID);
    assert(commands(p, 0, batch) == 0);
    r = request("valid"); strcpy(r.format, "flac"); r.artwork_url[0] = 0; r.duration_ms = 0;
    memset(r.title, 'x', 255); r.title[255] = 0;
    assert(local_playback_create(p, 1, peer, &r, 0, &out) == LP_OK);
    local_playback_free(p);
}

static void lifecycle(void)
{
    LocalPlayback *p = local_playback_new(NULL);
    LPRequest r = request("lifecycle");
    LPStatus s, out;
    LPCommand batch[LP_QUEUE_MAX];
    uint64_t seq, rev;
    assert(local_playback_create(p, 1, peer, &r, 0, &s) == LP_OK);
    assert(commands(p, 0, batch) == 1); seq = batch[0].sequence;
    assert(commands(p, 1, batch) == 1 && batch[0].sequence == seq);
    assert(local_playback_event(p, &s.identity, seq + 1, LP_PLAYING, 0, NULL, 1) == LP_STALE_SESSION);
    assert(local_playback_event(p, &s.identity, seq, LP_BUFFERING, 0, NULL, 1) == LP_OK);
    assert(commands(p, 1, batch) == 0);
    assert(local_playback_event(p, &s.identity, 0, LP_PLAYING, 1, NULL, 2) == LP_OK);
    assert(local_playback_status(p, 1, &s.identity, 2, &out) == LP_OK && out.state == LP_PLAYING && out.revision == 3);
    rev = out.revision;
    assert(local_playback_event(p, &s.identity, 0, LP_PLAYING, 1, NULL, 3) == LP_OK);
    assert(local_playback_status(p, 1, &s.identity, 3, &out) == LP_OK && out.revision == rev);
    assert(local_playback_event(p, &s.identity, 0, LP_BUFFERING, 0, NULL, 3) == LP_INVALID);
    assert(local_playback_control(p, 1, &s.identity, "pause1", LP_PAUSE, 3, &out) == LP_OK);
    assert(out.state == LP_PLAYING); /* acceptance is not decoder confirmation */
    assert(local_playback_control(p, 1, &s.identity, "pause1", LP_PAUSE, 3, &out) == LP_OK);
    assert(local_playback_control(p, 1, &s.identity, "pause1", LP_PLAY, 3, &out) == LP_CONFLICT);
    assert(commands(p, 3, batch) == 1 && batch[0].action == LP_PAUSE);
    assert(local_playback_event(p, &s.identity, batch[0].sequence, LP_PAUSED, 1000, NULL, 4) == LP_OK);
    assert(local_playback_control(p, 1, &s.identity, "play1", LP_PLAY, 4, &out) == LP_OK);
    assert(commands(p, 4, batch) == 1);
    assert(local_playback_event(p, &s.identity, batch[0].sequence, LP_PLAYING, 1000, NULL, 5) == LP_OK);
    assert(local_playback_event(p, &s.identity, 0, LP_COMPLETED, 180000, NULL, 6) == LP_OK);
    assert(local_playback_event(p, &s.identity, 0, LP_PLAYING, 100, NULL, 7) == LP_OK);
    assert(local_playback_status(p, 1, &s.identity, 7, &out) == LP_OK && out.state == LP_COMPLETED);
    assert(local_playback_control(p, 1, &s.identity, "play2", LP_PLAY, 7, &out) == LP_STALE_SESSION);
    assert(local_playback_heartbeat(p, 1, &s.identity, 7, &out) == LP_STALE_SESSION);
    assert(local_playback_create(p, 1, peer, &r, 7, &out) == LP_OK && out.state == LP_COMPLETED);
    assert(local_playback_status(p, 1, &s.identity, 300006, &out) == LP_STALE_SESSION);
    assert(local_playback_create(p, 1, peer, &r, 300006, &out) == LP_OK && out.identity.generation == 2);
    /* A tiny track can finish between bridge polls, without a visible playing sample. */
    assert(local_playback_event(p, &out.identity, 0, LP_COMPLETED, 1, NULL, 300007) == LP_OK);
    local_playback_free(p);
}

static void leases(void)
{
    LocalPlayback *p = local_playback_new(NULL);
    LPRequest r = request("lease");
    LPStatus s, out;
    LPCommand batch[LP_QUEUE_MAX];
    uint64_t seq;
    assert(local_playback_create(p, 1, peer, &r, 0, &s) == LP_OK);
    assert(local_playback_heartbeat(p, 1, &s.identity, 15000, &out) == LP_OK);
    assert(commands(p, 19999, batch) == 2 && batch[0].lease_ms == 25001);
    local_playback_tick(p, 20000);
    assert(local_playback_status(p, 1, &s.identity, 20000, &out) == LP_OK && out.state == LP_FAILED && !strcmp(out.terminal_reason, "bridge_unavailable"));
    assert(commands(p, 20000, batch) == 1 && batch[0].action == LP_STOP);
    assert(local_playback_event(p, &s.identity, batch[0].sequence, LP_PLAYING, 0, NULL, 20000) == LP_INVALID);
    assert(commands(p, 20000, batch) == 1);
    assert(local_playback_event(p, &s.identity, batch[0].sequence, LP_STOPPED, 0, NULL, 20001) == LP_OK);
    assert(commands(p, 20001, batch) == 0);
    r = request("second");
    assert(local_playback_create(p, 1, peer, &r, 20001, &s) == LP_OK);
    assert(commands(p, 20001, batch) == 1);
    assert(local_playback_event(p, &s.identity, batch[0].sequence, LP_PLAYING, 0, NULL, 20002) == LP_OK);
    assert(local_playback_heartbeat(p, 1, &s.identity, 30000, &out) == LP_OK);
    assert(commands(p, 30000, batch) == 1); seq = batch[0].sequence;
    assert(local_playback_heartbeat(p, 1, &s.identity, 35000, &out) == LP_OK);
    assert(commands(p, 35000, batch) == 1 && batch[0].sequence != seq);
    assert(local_playback_event(p, &s.identity, seq, LP_PLAYING, 10, NULL, 35000) == LP_STALE_SESSION);
    assert(commands(p, 35000, batch) == 1);
    assert(local_playback_event(p, &s.identity, batch[0].sequence, LP_PLAYING, 10, NULL, 35001) == LP_OK);
    assert(local_playback_status(p, 1, &s.identity, 64999, &out) == LP_OK && out.state == LP_PLAYING);
    assert(local_playback_heartbeat(p, 1, &s.identity, 65000, &out) == LP_STALE_SESSION);
    assert(local_playback_status(p, 1, &s.identity, 65000, &out) == LP_OK && out.state == LP_EXPIRED);
    assert(commands(p, 65000, batch) == 1 && batch[0].action == LP_STOP);
    local_playback_free(p);
}

static void replacement_and_restart(void)
{
    LocalPlayback *p = local_playback_new(NULL), *restart = local_playback_new(NULL);
    LPRequest r = request("old");
    LPStatus old, newer, out;
    LPCommand batch[LP_QUEUE_MAX];
    uint64_t old_seq;
    assert(strcmp(local_playback_boot_id(p), local_playback_boot_id(restart)));
    assert(local_playback_create(p, 1, peer, &r, 0, &old) == LP_OK);
    assert(commands(p, 0, batch) == 1); old_seq = batch[0].sequence;
    r = request("new");
    assert(local_playback_create(p, 2, peer, &r, 1, &newer) == LP_OK);
    assert(local_playback_event(p, &old.identity, old_seq, LP_PLAYING, 10, NULL, 2) == LP_STALE_SESSION);
    assert(local_playback_event(p, &old.identity, 0, LP_COMPLETED, 10, NULL, 2) == LP_OK);
    assert(local_playback_status(p, 1, &old.identity, 2, &out) == LP_OK && out.state == LP_PREEMPTED);
    assert(local_playback_status(p, 2, &newer.identity, 2, &out) == LP_OK && out.state == LP_ACCEPTED);
    assert(local_playback_control(p, 1, &old.identity, "stop-old", LP_STOP, 2, &out) == LP_STALE_SESSION);
    assert(commands(p, 2, batch) == 2 && batch[0].action == LP_STOP);
    assert(local_playback_event(p, &old.identity, batch[1].sequence, LP_STOPPED, 0, NULL, 2) == LP_STALE_SESSION);
    assert(local_playback_event(p, &old.identity, batch[0].sequence, LP_STOPPED, 0, NULL, 2) == LP_OK);
    assert(commands(p, 2, batch) == 1 && batch[0].identity.generation == newer.identity.generation);
    assert(local_playback_status(restart, 2, &newer.identity, 2, &out) == LP_STALE_SESSION);
    assert(local_playback_event(restart, &newer.identity, 0, LP_PLAYING, 0, NULL, 2) == LP_STALE_SESSION);
    newer.identity.generation++;
    assert(local_playback_heartbeat(p, 2, &newer.identity, 2, &out) == LP_STALE_SESSION);
    local_playback_free(p); local_playback_free(restart);
}

static void bounds(void)
{
    LocalPlayback *p = local_playback_new(NULL);
    LPRequest r = request("bounded");
    LPStatus s, out;
    LPCommand batch[LP_QUEUE_MAX];
    char id[LP_ID_SIZE];
    assert(local_playback_create(p, 1, peer, &r, 0, &s) == LP_OK);
    for (unsigned i = 0; i < LP_QUEUE_MAX - 2; i++) {
        snprintf(id, sizeof id, "cmd-%u", i);
        assert(local_playback_control(p, 1, &s.identity, id, LP_PAUSE, 1, &out) == LP_OK);
    }
    assert(local_playback_control(p, 1, &s.identity, "overflow", LP_PAUSE, 1, &out) == LP_QUEUE_FULL);
    assert(commands(p, 1, batch) == LP_QUEUE_MAX - 1);
    assert(local_playback_control(p, 1, &s.identity, "stop", LP_STOP, 1, &out) == LP_OK);
    assert(commands(p, 1, batch) == 1 && batch[0].action == LP_STOP);
    assert(commands(p, 30000, batch) == 1 && batch[0].action == LP_STOP);
    local_playback_free(p);
    p = local_playback_new(NULL);
    assert(local_playback_create(p, 1, peer, &r, 0, &s) == LP_OK);
    assert(commands(p, 0, batch) == 1);
    assert(local_playback_event(p, &s.identity, batch[0].sequence, LP_PLAYING, 0, NULL, 1) == LP_OK);
    for (unsigned i = 0; i < LP_COMMAND_IDS_MAX - 1; i++) {
        snprintf(id, sizeof id, "cmd-%u", i);
        assert(local_playback_control(p, 1, &s.identity, id, LP_PAUSE, 1, &out) == LP_OK);
        assert(commands(p, 1, batch) == 1);
        assert(local_playback_event(p, &s.identity, batch[0].sequence, LP_PAUSED, 0, NULL, 1) == LP_OK);
    }
    assert(local_playback_control(p, 1, &s.identity, "too-many", LP_PLAY, 1, &out) == LP_COMMAND_LIMIT);
    assert(local_playback_control(p, 1, &s.identity, "cmd-0", LP_PAUSE, 1, &out) == LP_OK);
    assert(local_playback_control(p, 1, &s.identity, "stop", LP_STOP, 1, &out) == LP_OK);
    assert(commands(p, 1, batch) == 1 && batch[0].action == LP_STOP);
    local_playback_free(p);
    p = local_playback_new(NULL);
    /* Terminal history stays bounded even across rapid source replacement. */
    for (unsigned i = 0; i < 12; i++) {
        snprintf(id, sizeof id, "track-%u", i); r = request(id);
        assert(local_playback_create(p, 1, peer, &r, i, &s) == LP_OK);
        assert(commands(p, i, batch) > 0);
        for (size_t j = 0, n = commands(p, i, batch); j < n; j++) {
            if (batch[j].action == LP_STOP)
                assert(local_playback_event(p, &batch[j].identity, batch[j].sequence, LP_STOPPED, 0, NULL, i) == LP_OK);
        }
        if (i == 0) out = s;
    }
    assert(local_playback_status(p, 1, &out.identity, 12, &s) == LP_STALE_SESSION);
    local_playback_free(p);
}

static void acknowledged_startup(void)
{
    LocalPlayback *p = local_playback_new(NULL);
    LPRequest r = request("accepted");
    LPStatus s, out;
    LPCommand batch[LP_QUEUE_MAX];
    assert(local_playback_create(p, 1, peer, &r, 0, &s) == LP_OK);
    assert(commands(p, 0, batch) == 1);
    /* The service can acknowledge Play before DNS/headers/decoder startup. */
    assert(local_playback_event(p, &s.identity, batch[0].sequence, LP_ACCEPTED, 0, NULL, 1) == LP_OK);
    assert(commands(p, 1, batch) == 0);
    assert(local_playback_heartbeat(p, 1, &s.identity, 19999, &out) == LP_OK);
    assert(local_playback_status(p, 1, &s.identity, 20000, &out) == LP_OK);
    assert(out.state == LP_FAILED && !strcmp(out.terminal_reason, "startup_timeout"));
    assert(commands(p, 20000, batch) == 1 && batch[0].action == LP_STOP);
    local_playback_free(p);
}

static void rejected_replacement_preserves_owner(void)
{
    LocalPlayback *p = local_playback_new(NULL);
    LPRequest r = request("original"), invalid;
    LPStatus s, out;
    LPCommand batch[LP_QUEUE_MAX];
    char id[LP_ID_SIZE];
    assert(local_playback_create(p, 1, peer, &r, 0, &s) == LP_OK);
    invalid = request("invalid"); strcpy(invalid.format, "aac");
    assert(local_playback_create(p, 1, peer, &invalid, 0, &out) == LP_UNSUPPORTED_FORMAT);
    assert(local_playback_status(p, 1, &s.identity, 0, &out) == LP_OK && out.state == LP_ACCEPTED);
    /* A disconnected bridge leaves old Stops pending. Exhaustion rejects the
     * replacement atomically, rather than losing the current owner or a Stop. */
    for (unsigned i = 0; i < LP_QUEUE_MAX; i++) {
        snprintf(id, sizeof id, "replacement-%u", i); r = request(id);
        if (local_playback_create(p, 1, peer, &r, 0, &out) == LP_QUEUE_FULL) break;
        s = out;
    }
    assert(local_playback_create(p, 1, peer, &r, 0, &out) == LP_QUEUE_FULL);
    assert(local_playback_status(p, 1, &s.identity, 0, &out) == LP_OK && out.state == LP_ACCEPTED);
    assert(commands(p, 0, batch) <= LP_QUEUE_MAX);
    local_playback_tick(p, 20000);
    assert(commands(p, 20000, batch) <= LP_QUEUE_MAX);
    /* Expiry still has room to Stop this last admitted tuple. */
    assert(batch[commands(p, 20000, batch) - 1].action == LP_STOP);
    local_playback_free(p);
}

static void markers(void)
{
    char path[] = "/tmp/sb-local-playback-XXXXXX";
    int fd = mkstemp(path);
    LocalPlayback *p;
    LPRequest r = request("marker");
    LPStatus s, out;
    LPCommand batch[LP_QUEUE_MAX];
    assert(fd >= 0); close(fd);
    p = local_playback_new(path);
    assert(p && access(path, F_OK) != 0); /* stale boot marker removed */
    assert(local_playback_create(p, 1, peer, &r, 0, &s) == LP_OK && !access(path, F_OK));
    assert(local_playback_status(p, 1, &s.identity, 30000, &out) == LP_OK && out.state == LP_FAILED);
    assert(!access(path, F_OK)); /* expiry cannot hide the pending Stop from Jive */
    assert(commands(p, 30000, batch) == 1 && batch[0].action == LP_STOP);
    assert(local_playback_event(p, &s.identity, batch[0].sequence, LP_STOPPED, 0, NULL, 30001) == LP_OK);
    assert(access(path, F_OK) != 0);
    local_playback_free(p);
    p = local_playback_new("/nonexistent-touchplay-parent/marker");
    assert(p && local_playback_create(p, 1, peer, &r, 0, &s) == LP_NOT_READY);
    assert(commands(p, 0, batch) == 0);
    local_playback_free(p);
}

static void seeking(void)
{
    LocalPlayback *p = local_playback_new(NULL);
    LPRequest r = request("seek-track");
    LPStatus s, out;
    LPCommand batch[LP_QUEUE_MAX];
    r.seekable = 1;
    r.duration_ms = 30000;
    assert(local_playback_create(p, 1, peer, &r, 0, &s) == LP_OK);
    assert(local_playback_seek(p, 1, &s.identity, "seek-1", 1000, 0, &out) == LP_SEEK_UNAVAILABLE);
    assert(commands(p, 0, batch) == 1);
    assert(local_playback_event(p, &s.identity, batch[0].sequence, LP_PLAYING, 5000, NULL, 1) == LP_OK);
    assert(local_playback_seek(p, 1, &s.identity, "seek-1", 30000, 2, &out) == LP_INVALID);
    assert(local_playback_seek(p, 1, &s.identity, "seek-1", 1000, 2, &out) == LP_OK);
    assert(out.seek_state == LP_SEEK_PENDING && !strcmp(out.seek_id, "seek-1") && out.position_ms == 5000);
    assert(local_playback_seek(p, 1, &s.identity, "seek-1", 1000, 3, &out) == LP_OK);
    assert(local_playback_seek(p, 1, &s.identity, "seek-1", 0, 3, &out) == LP_CONFLICT);
    assert(local_playback_seek(p, 1, &s.identity, "seek-2", 0, 3, &out) == LP_SEEK_IN_PROGRESS);
    assert(commands(p, 3, batch) == 1 && batch[0].action == LP_SEEK && batch[0].target_ms == 1000);
    uint64_t seq = batch[0].sequence;
    assert(local_playback_event_with_seek(p, &s.identity, seq, LP_PLAYING, 5000, NULL, seq, LP_SEEK_PENDING, 4) == LP_OK);
    assert(commands(p, 4, batch) == 0);
    assert(local_playback_event_with_seek(p, &s.identity, 0, LP_PLAYING, 900, NULL, seq, LP_SEEK_APPLIED, 5) == LP_OK);
    assert(local_playback_status(p, 1, &s.identity, 6, &out) == LP_OK && out.position_ms == 900 && out.seek_state == LP_SEEK_APPLIED);
    assert(local_playback_seek(p, 1, &s.identity, "seek-2", 0, 6, &out) == LP_OK);
    assert(local_playback_event_with_seek(p, &s.identity, 0, LP_PLAYING, 900, NULL, seq, LP_SEEK_APPLIED, 7) == LP_OK);
    assert(local_playback_status(p, 1, &s.identity, 7, &out) == LP_OK && out.seek_state == LP_SEEK_PENDING);
    assert(local_playback_heartbeat(p, 1, &s.identity, 10000, &out) == LP_OK);
    assert(local_playback_status(p, 1, &s.identity, 18006, &out) == LP_OK &&
        out.state == LP_FAILED && out.seek_state == LP_SEEK_FAILED && !strcmp(out.terminal_reason, "seek_timeout"));
    assert(commands(p, 18006, batch) == 1 && batch[0].action == LP_STOP);
    local_playback_free(p);
}

int main(void)
{
    admission(); validation(); lifecycle(); leases(); acknowledged_startup(); replacement_and_restart();
    rejected_replacement_preserves_owner(); bounds(); markers(); seeking();
    puts("local playback session engine: admission, validation, lifecycle, lease, replacement, restart, bounds and marker checks passed");
    return 0;
}
