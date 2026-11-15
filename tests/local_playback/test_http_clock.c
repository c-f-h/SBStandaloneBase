/* Exercise the actual HTTP transaction/engine with a clock that advances on
 * every read. Include the boundary to seed its private engine without adding
 * production test hooks; only authentication/maintenance are host fixtures. */
#include "../../native/sbwebserver/src/local_playback_http.c"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint64_t clock_base;
static unsigned clock_reads;
static int maintenance;
uint64_t __wrap_mg_millis(void) { return clock_base + clock_reads++; }
uint64_t auth_request_principal(struct mg_connection *c, struct mg_http_message *m, time_t *expires)
{
    (void)c; (void)m; (void)expires; return 1;
}
int auth_origin_ok(struct mg_http_message *m) { (void)m; return 1; }
int remote_internal_authorized(struct mg_connection *c, struct mg_http_message *m)
{
    (void)c; (void)m; return 1;
}
int backup_busy(void) { return maintenance; }
int firmware_remote_locked(void) { return 0; }

static void check(uint64_t now, int started, int busy, LPState expected, const char *reason)
{
    LPRequest request = {0};
    LPStatus original, status;
    struct mg_connection c = {0};
    struct mg_http_message m = {0};
    char path[256];
    playback = local_playback_new(NULL);
    assert(playback);
    strcpy(request.request_id, "clock");
    strcpy(request.audio_url, "http://192.168.1.12:12345/a.mp3");
    strcpy(request.format, "mp3"); strcpy(request.title, "Title");
    maintenance = 0;
    assert(local_playback_create(playback, 1, "192.168.1.12", &request, 0, &original) == LP_OK);
    if (started)
        assert(local_playback_event(playback, &original.identity, 0, LP_PLAYING, 0, NULL, 1) == LP_OK);
    maintenance = busy; clock_base = now; clock_reads = 0;
    snprintf(path, sizeof path, "/api/local-playback/sessions/%s", original.identity.session_id);
    m.uri = mg_str(path); m.method = mg_str("GET");
    assert(local_playback_http_handle(&c, &m, 0));
    assert(c.send.len >= 12 && !memcmp(c.send.buf, "HTTP/1.1 200", 12));
    assert(local_playback_lookup(playback, 1, original.identity.session_id, now + 100, &status) == LP_OK);
    assert(status.state == expected && !strcmp(status.terminal_reason, reason));
    mg_iobuf_free(&c.send);
    local_playback_http_free();
}

int main(void)
{
    check(20000, 0, 0, LP_FAILED, "bridge_unavailable");
    check(30000, 1, 0, LP_EXPIRED, "expired");
    check(200, 0, 1, LP_PREEMPTED, "maintenance_busy");
    puts("HTTP clock: startup/lease/maintenance terminal records survive advancing clock reads");
    return 0;
}
