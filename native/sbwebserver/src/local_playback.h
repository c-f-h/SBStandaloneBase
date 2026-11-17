#ifndef SB_LOCAL_PLAYBACK_H
#define SB_LOCAL_PLAYBACK_H

#include <stddef.h>
#include <stdint.h>

/* In-memory, event-loop-only session engine. The HTTP boundary must authenticate
 * the principal, enforce Origin/maintenance/body limits and supply the actual
 * IPv4 peer. This module exposes no HTTP routes and never persists credentials. */
#define LP_ID_SIZE 65
#define LP_QUEUE_MAX 16
#define LP_HISTORY_MAX 8
#define LP_COMMAND_IDS_MAX 128

typedef enum {
    LP_ACCEPTED, LP_BUFFERING, LP_PLAYING, LP_PAUSED,
    LP_COMPLETED, LP_STOPPED, LP_FAILED, LP_PREEMPTED, LP_EXPIRED
} LPState;

typedef enum { LP_START, LP_PAUSE, LP_PLAY, LP_STOP, LP_HEARTBEAT, LP_SEEK } LPAction;
typedef enum { LP_SEEK_NONE, LP_SEEK_PENDING, LP_SEEK_APPLIED, LP_SEEK_FAILED } LPSeekState;

typedef struct {
    char boot_id[LP_ID_SIZE], session_id[LP_ID_SIZE];
    uint64_t generation;
} LPIdentity;

typedef struct {
    char request_id[LP_ID_SIZE];
    char audio_url[384], format[5];
    char title[256], artist[256], album[256], artwork_url[384];
    uint64_t duration_ms; /* zero means unknown */
    int seekable;
} LPRequest;

typedef struct {
    LPIdentity identity;
    LPState state;
    uint64_t revision, position_ms;
    char terminal_reason[32];
    char seek_id[LP_ID_SIZE];
    LPSeekState seek_state;
} LPStatus;

typedef struct {
    LPIdentity identity;
    uint64_t sequence;
    LPAction action;
    LPRequest request; /* populated only for LP_START */
    uint32_t lease_ms; /* remaining lease at delivery, never a fresh 30 seconds */
    uint64_t target_ms;
} LPCommand;

typedef enum {
    LP_OK, LP_INVALID, LP_UNSUPPORTED_FORMAT, LP_STALE_SESSION,
    LP_CONFLICT, LP_QUEUE_FULL, LP_COMMAND_LIMIT, LP_NOT_READY,
    LP_SEEK_UNAVAILABLE, LP_SEEK_IN_PROGRESS
} LPResult;

typedef struct LocalPlayback LocalPlayback;

/* marker_path is a scheduling hint, not an authorization mechanism. Its parent
 * must already exist. NULL disables marker I/O for isolated host tests. */
LocalPlayback *local_playback_new(const char *marker_path);
void local_playback_free(LocalPlayback *p);
const char *local_playback_boot_id(const LocalPlayback *p);
int local_playback_active(const LocalPlayback *p);
const char *local_playback_state_name(LPState state);
const char *local_playback_result_name(LPResult result);

/* now is monotonic milliseconds, supplied by the server event loop. principal
 * is a nonzero authenticated-session serial, never a user-supplied client ID.
 * All output structs are copies; no internal pointers escape the engine. */
LPResult local_playback_create(LocalPlayback *p, uint64_t principal,
    const char *peer_ipv4, const LPRequest *request, uint64_t now, LPStatus *out);
LPResult local_playback_status(LocalPlayback *p, uint64_t principal,
    const LPIdentity *identity, uint64_t now, LPStatus *out);
LPResult local_playback_lookup(LocalPlayback *p, uint64_t principal,
    const char *session_id, uint64_t now, LPStatus *out);
LPResult local_playback_control(LocalPlayback *p, uint64_t principal,
    const LPIdentity *identity, const char *command_id, LPAction action,
    uint64_t now, LPStatus *out);
LPResult local_playback_seek(LocalPlayback *p, uint64_t principal, const LPIdentity *identity,
    const char *command_id, uint64_t target_ms, uint64_t now, LPStatus *out);
LPResult local_playback_heartbeat(LocalPlayback *p, uint64_t principal,
    const LPIdentity *identity, uint64_t now, LPStatus *out);
void local_playback_tick(LocalPlayback *p, uint64_t now);
/* Maintenance takeover: discard pending Play/controls and retain guarded Stop. */
void local_playback_maintenance(LocalPlayback *p, uint64_t now);

/* Fetch is non-destructive. Commands remain queued until a tuple-matched event
 * acknowledges their sequence. Radio must deduplicate repeated delivery. */
size_t local_playback_commands(LocalPlayback *p, uint64_t now,
    LPCommand *out, size_t capacity);
LPResult local_playback_event(LocalPlayback *p, const LPIdentity *identity,
    uint64_t acknowledged_sequence, LPState state, uint64_t position_ms,
    const char *terminal_reason, uint64_t now);
LPResult local_playback_event_with_seek(LocalPlayback *p, const LPIdentity *identity,
    uint64_t acknowledged_sequence, LPState state, uint64_t position_ms,
    const char *terminal_reason, uint64_t seek_sequence, LPSeekState seek_state, uint64_t now);

#endif
