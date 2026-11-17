# Local playback API v1

TouchPlay milestone 2 implements host-tested control and bridge support.
Hardware/audio and coordinated deployment qualification remain milestone 4.
Native clients and persistent scoped pairing are milestone 5. Development uses
an existing browser cookie obtained through physical Web Access PIN pairing.
The trusted-LAN HTTP transport does not encrypt credentials or audio.

This API dispatches before the general management gate, with its own browser
session and Origin checks. Each pairing has a distinct opaque principal. A
caller cannot name a principal. An internal capability does not authorize the
public API; a browser cookie does not authorize the internal bridge.

## Public routes

All responses are JSON with `Cache-Control: no-store`. POST requires
`Content-Type: application/json`, a single valid `Content-Length`, and at most
8192 bytes. Chunked bodies are rejected at headers. Objects reject unknown or
duplicate fields, trailing commas/data and malformed text. Integers are decimal
digits without exponent/fraction and must be exactly representable by Lua.
Strings support UTF-8 and Unicode escapes, including surrogate pairs; NUL,
controls and malformed UTF-8 are rejected.

| Route | Contract |
| --- | --- |
| GET `/api/local-playback/capabilities` | API version, boot ID, readiness, MP3/FLAC formats, controls, lease and command limit. `bridge: "on_demand"` means readiness does not claim a live decoder probe. |
| POST `/api/local-playback/sessions` | 202 with server-owned identity, revision and accepted state. An exact retained retry returns its original session's current state. |
| GET `/api/local-playback/sessions/<id>` | Confirmed status for the owning principal. |
| POST `/api/local-playback/sessions/<id>/commands` | Idempotent pause, play (resume), stop and seek. Acceptance is not decoder confirmation. |
| POST `/api/local-playback/sessions/<id>/heartbeat` | Renew a nonterminal session's 30-second lease. Send every five seconds. |

Create:

```json
{
  "api_version": 1,
  "request_id": "unique-per-invocation",
  "audio_url": "http://192.168.1.12:12345/s/random/audio.mp3",
  "format": "mp3",
  "track": {
    "title": "Title", "artist": "Artist", "album": "Album",
    "duration_ms": 180000,
    "artwork_url": "http://192.168.1.12:12345/s/random/cover.jpg"
  }
}
```

Title is required; artist/album default to empty. Duration and cover are
optional; omit unknown duration. Tags are at most 255 UTF-8 bytes, URLs 383 bytes.
Set the optional top-level `seekable` boolean only when the client serves seek
responses for this file and capabilities include `seek`. Seekable sessions
require a positive duration within signed 32-bit milliseconds and a query-free
audio URL.
Canonical literal IPv4 HTTP URLs must match the actual TCP peer (forwarded
headers are ignored), with the same effective audio/cover port/origin. They
require a path and reject loopback, unspecified, multicast/reserved high IPs,
userinfo, fragments, ambiguous IPv4 spelling, whitespace and backslashes.
Radio rejects redirects. Base never fetches the laptop URL itself.

Status includes `api_version`, `boot_id`, `session_id`, `generation`, `revision`,
`state`, `position_ms`, `terminal_reason` (empty if nonterminal). States are
accepted, buffering, playing, paused, completed, stopped, failed, preempted,
expired. Radio is authoritative; a tiny file can complete between polls without
a visible playing sample. Terminal states never resume. Unchanged status samples
do not increment revision.

Command body (session ID comes from the path):

```json
{
  "boot_id": "server-boot-id", "generation": 1,
  "command_id": "unique-command-id", "action": "pause"
}
```

Heartbeat takes only `boot_id` and `generation`. IDs are 1..64 ASCII
alphanumeric/dot/underscore/hyphen bytes. Reusing an ID with changed content is
`id_conflict`. Create IDs are retained with bounded session history. Control IDs
stay for the session: 127 distinct pause/resume/seek IDs plus a reserved Stop ID.
Use `"action":"seek"` with an integer `target_ms` below the file duration.
One seek may be pending per session. Status exposes `seek_id` and `seek_state`
(`pending`, `applied`, or `failed`) once a seek is queued. On `applied`,
`position_ms` uses the effective stream start and decoder elapsed time. Stop
and heartbeats remain available during a seek.
Capabilities advertise the limit; further new controls return `command_limit`.
Accepted retries remain safe, and Stop remains available when ordinary queue
capacity or the pause/resume ID budget is exhausted.

Errors are `{"error":"code"}`: unauthorized (401 public / 403 internal),
cross_origin/read_only (403), invalid_request/unsupported_format (400),
stale_session/id_conflict/queue_full/command_limit (409), maintenance_busy (423),
bridge_unavailable (503), request_too_large (413), content_length_required (411),
content_type_required (415). Radio admission is asynchronous: wrong_source and
alarm_active become failed status with that `terminal_reason` after a valid
create. Read-only blocks public writes. Firmware permission or restore preempts
pending/active playback and rejects new public writes; guarded internal Stops
and events remain available for cleanup.

## Bridge and lifecycle

The server initializes the engine, ticks it on the existing event loop and
frees it on startup failure. Process loss discards sessions; new random boot
identity and cleared marker invalidate old tuples. Radio's independent lease
protects a decoder whose native session owner disappeared.
Each HTTP transaction uses one monotonic clock sample for its maintenance/expiry
tick and all subsequent engine operations, preserving newly terminal records.

Base initializes/frees `LocalPlaybackBridge.lua` with its applet. The existing
250 ms RemoteBridge timer ticks playback before the screen-marker early return.
Playback has its own SocketHttp and scheduling marker; it acquires no screen
lease, injects no input and captures no frames. The marker is
`/tmp/standalonebase/local-playback-active`, a hint rather than authorization.
Idle playback adds no HTTP traffic, flash write or maintenance-lock probing.

Both internal routes require actual loopback plus `X-Remote-Capability`:

- GET `/api/internal/local-playback/commands`: API version/boot ID and up to four
  commands with full tuple, internal sequence, fixed action (start/pause/play/
  stop/heartbeat/seek), remaining lease_ms and validated track fields for Start.
  Seek includes `target_ms`; its queue sequence also identifies the attempt.
  Fetch is non-destructive.
- POST `/api/internal/local-playback/events`: boot_id, session_id, generation,
  sequence, state, position_ms, optional terminal_reason. Sequence acknowledges
  one exact queued command; zero is an unsolicited status sample.
  Optional `seek_sequence` and `seek_state` report the asynchronous outcome.

The bridge serializes requests/events, deduplicates side effects, guards late
callbacks with tokens, closes timed-out sockets after five seconds and uses the
firmware's required LTN12 POST body source. End-of-body `(nil,nil)` callbacks are
ignored. Fetches are at most once per second with an immediate first fetch;
progress, including retries, is at most once per second. The bridge subtracts
fetch latency from remaining leases. It calls only Radio's three structured
services documented in `SBStandalone/docs/LOCAL_FILE_PLAYBACK.md`.
When both command fetch and status observation are due, they alternate so slow
successful requests cannot starve either kind of work. Stock RequestHttp drops
non-200 bodies; the bridge reads the third-argument request's HTTP status. An
event acknowledgement returning 409 discards the cached batch and fetches the
canonical queue before executing more commands, without replaying side effects.
If Radio rejects a heartbeat/pause/resume for a terminal owner, the bridge
retrieves that exact tuple's status and preserves its actual terminal cause.

On a new boot it stops the old tuple before using the successor. A restarted
Base bridge can re-observe an existing Radio owner without replaying Play. An
old tuple's Stop cannot affect its successor; missing Stop services are retried
rather than falsely acknowledged. Radio callbacks and native events from old
generations cannot update the successor.

There is one active session, at most eight terminal records retained up to five
minutes (older entries may be displaced sooner), and at most 16 queued commands
with expiry-Stop capacity reserved. Replacement discards old pending controls,
retains its guarded Stop and queues the new Start. A queued Stop can still be
acknowledged after its terminal record is evicted. Startup is limited to 20
seconds independently of heartbeats. Playing/paused sessions expire after 30
seconds without renewal. The marker stays through any Stop awaiting terminal
acknowledgement. Catalog refresh behavior is unchanged.

## Validation

See `tests/local_playback/README.md`. Host tests use decoder/network fixtures;
they do not establish hardware codec/audio support or deployment equality.
Milestone 4 must package source commits, back up, install and verify file and
running executable hashes through the coordinated workflow.


For a coordinated hardware candidate, `sh scripts/build-arm.sh fab4 sbwebserver`
builds and verifies only the changed webserver. It needs the ARM compiler and
static zlib, without rebuilding proxy TLS or unrelated helpers. The full build
remains the default. The targeted manifest is appended by the package builder;
a subsequent full build clears it. Before packaging, compare the five retained
native files against the verified deployment package by SHA-256, and record
both Base/Radio source commits and every changed package entry. A targeted build
alone does not establish that the retained payloads match the device.


## Local trusted-LAN deployment (15 November 2026)

At the user's explicit request, the local `touch-deploy` applet launches the
webserver with `SB_TRUSTED_LAN=1`. Every user-facing playback and management
path then accepts the actual RFC1918 IPv4 peer (and device loopback) without a
PIN or cookie. The browser opens directly; Web Access shows the device address
instead of a pairing code. PIN issuance is disabled in this mode. Access is not
restricted to one laptop: other devices on the private network can manage the
Touch. IPv6, public/unspecified/multicast source addresses and forwarded identity
headers do not grant trusted access.

The engine's ownership principal is a separate high-bit namespace containing
the actual IPv4 peer, so one peer cannot control another peer's session. Processes
sharing an address share this trust identity; generation/session guards remain.
Origin checks, read-only and maintenance exclusions, request bounds, audio URL
peer/origin restrictions and capability-authenticated loopback bridges remain.
Firmware's independent physical-action guards remain; those are not pairing PINs.

Without the explicit environment flag, the server retains the paired default
for upstream use and regression fixtures. `trusted_lan_peers` exercises the real
auth implementation's source-address boundaries; `trusted_lan_http` checks the
actual PIN-free server, browser/playback access, disabled PIN issuance and the
remaining internal/Origin/read-only guards. Existing paired-mode tests still run.


The hardware stock SocketHttp emits POST Content-Length automatically from
`t_bodySource`, then writes explicit request headers in a second loop. The
bridge must not supply Content-Length itself: duplicate lengths are correctly
rejected by the API's request-boundary guard. The Lua wire-contract regression
counts generated and explicit headers, covering the hardware startup-timeout
failure without weakening the native duplicate-header rejection.


Hardware numeric contract: the Touch reports `Lua 5.1.1T-int-lno`. Its INT32
parser turns large integer literals (including 9007199254740991 and 4294967296)
into -1. Use explicit floating literals `9007199254740991.0` and `4294967296.0`
for generation bounds and tick-wrap arithmetic. This is reproduced under the
upstream 32-bit ARM SqueezePlay Lua build, not standard host Lua alone. Base's
`scripts/test-stock-lua.sh /path/to/ARM/lua [Radio-repository]` runs the real
bridge and Radio adapter suites under QEMU. Source provenance and before/after
evidence are retained in the workspace milestone 4 stock-runtime manifest.


Hardware cover routing: local-file PNG/JPEG artwork from a literal RFC1918
HTTP origin must preserve its exact URL and high port through ImageRender and
Radio UrlTransport. The public converter only accepts ordinary public origins;
wrapping the laptop cover there returns 400. Jive can fetch/decode the bounded
laptop-prepared raster directly. Public domains, including private-IP-looking
hostname prefixes, still use the converter. Image-helper regressions exercise
this actual cross-applet route under both host and ARM stock Lua.
