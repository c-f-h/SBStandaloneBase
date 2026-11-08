# Service logging

The applet starts sbbase, sbproxy and sbwebserver with `SB_SERVICE_SYSLOG=1`.
Their migrated application diagnostics use nonblocking Unix datagrams to
`/dev/log`. Records are limited to 767 bytes and each process admits at most
60 records per minute; failed or suppressed submissions are counted and a
summary is attempted when logging resumes. The counter is process-local and
is lost on exit. Datagram acceptance does not guarantee syslog retained a
record. Standard output and unmigrated library output go to `/dev/null`.

Image-job service diagnostics are emitted by the parent webserver using the
existing worker result. Failures and timeouts are logged by default; setting
`SB_IMAGE_DIAGNOSTICS` also logs successful results, including cache status
and output size. These records share the parent's rate limit. Detailed image
worker and renderer traces are disabled, including when HTTP tracing is on.

Native HTTP tracing is off by default. Set `SB_HTTP_TRACE=1` together with
`SB_SERVICE_SYSLOG=1` before starting sbproxy or sbwebserver to enable it.
Trace records share the service's existing nonblocking logger and 60-record
budget, including dropped-record summaries; they do not also write to stderr.
`SBPROXY_TLS_DIAGNOSTICS=1` enables TLS details independently of routine HTTP
tracing, using that same service budget and requiring `SB_SERVICE_SYSLOG=1`.

Set `SB_HTTP_TRACE=1` in SqueezePlay's environment before starting it to enable
the applet's HTTP tracing. The `StandaloneHTTP` logger admits up to 60 records
per 60-second window, including suppression summaries, with trace text capped
at 700 bytes. It no longer forces the separate `StandaloneRadio` logger to INFO.

The system log is shared with firmware. On the tested Touch, BusyBox syslogd
normally rotates at 200 KiB with one backup. Firmware chooses a different,
larger rotation policy when a media `log` directory exists at boot. Service
rate limits do not reserve log space against other processes.

Routine sbbase protocol traces are off by default. Setting
`SB_PROTOCOL_TRACE=1` before starting sbbase permits up to 200 records per
process, with Comet request and response excerpts limited to 512 bytes. These
records may include protocol data; use tracing only when needed. All trace
records share the service's overall logging rate limit.

## Touch verification (8 November 2026)

Current Fab4 candidate binaries were tested in a private temporary directory
on a Touch running Linux 2.6.26.8-rt16. Checks passed for real BusyBox syslog
delivery, missing/full/restarted private receivers, 767-byte truncation,
shared diagnostic/trace budgets across two real 60-second windows (including
suppression summaries), trace opt-in/redaction, and disabled worker/renderer
traces. Seventy image jobs produced 60 parent-side records and no worker traces.
The full-queue transport probe returned from 1,000 submissions in 0.344 seconds;
that probe used a raised rate limit to exercise the transport independently.

The installed trial payloads and running service PIDs were preserved, and
temporary audit files were removed. This validates the native candidates on
the firmware kernel; it is not an installation or SqueezePlay/Lua startup test.
The Lua trace helper and Radio changes were checked with host Lua 5.1 fixtures.

The logging-only live rollout later that day installed the four verified Fab4
binaries, the updated HTTP trace helper and Radio OPML client, and an overlay
of the installed Base applet containing only the logging edits. The Touch
trial's disabled catalog refresh was retained. SqueezePlay startup, all three
service processes/listeners, health endpoints, syslog records and supervision
passed; no new HTTP traces or Lua runtime errors appeared with tracing off.
Old service/artwork append logs were archived locally and removed only after
checking that no process retained a descriptor, reclaiming 5,935,956 bytes.
A verified full rollback snapshot was retained before installation.

Previous `/tmp/standalonebase/*.log` files are not automatically removed.
Confirm that no process still holds a file open before removing it: an
unlinked file remains allocated while a writer retains its descriptor.
The system log viewer reads `/var/log/messages`; older retained segments may
need shell access.
