# HTTP request tracing

HTTP tracing is off by default. Set `SB_HTTP_TRACE=1` in SqueezePlay's
environment before starting it to enable the applet's `StandaloneHTTP` logger
and its HTTP hooks. For native proxy, HLS and catalog traces, start the service
with both `SB_HTTP_TRACE=1` and `SB_SERVICE_SYSLOG=1`. Records use the
`HTTPTRACE` format in syslog (`/var/log/messages` on the radio).

Native traces use the nonblocking service logger, sharing its 60-record budget
per 60-second window with application diagnostics and suppression summaries.
Records are capped at 767 bytes and are not duplicated to stderr. Applet
traces have a separate limit of 60 records per 60-second window, including
suppression summaries, and cap trace text at 700 bytes. Trace events can be
dropped, so request histories may be incomplete even when tracing is enabled.

Detailed image worker and raster renderer traces are disabled. The parent
webserver reports image failures and timeouts; `SB_IMAGE_DIAGNOSTICS` also
enables successful outcomes with cache status and output size. Those outcomes
share the webserver's service-log budget without extending the result pipe.

Use `grep HTTPTRACE /var/log/messages` to inspect requests. Each request has an
`id`; `parent` links redirects and local proxy/render work. Records include:

- `request`: source, method and redacted URL, before the connection attempt.
- `send`: each actual libcurl request, including redirect hops.
- `response`/`header`: status, content type, content length and redirect target.
- `complete`: received bytes, elapsed milliseconds and transport/HTTP error.
- `resource_result`: applet resource outcomes.
- `dns`: applet resolver results.

When enabled, HTTP traces cover the shared Jive SocketHttp/RequestHttp layer, including
directories, playlists, artwork, installer traffic and local service requests.
Standalone Radio uses this trace helper for native audio connections (which bypass
SocketHttp), and starts logo, artwork and RadioFeeds attempts before DNS. The
proxy logs each HTTPS transfer and HLS manifest/segment fetch. The native
catalog client logs its own HTTP connections. Image workers retain trace IDs
for correlation with proxy work but emit no detailed traces themselves.
Trace IDs are diagnostic headers, not authentication tokens;
the proxy removes them from upstream request headers.

Response headers are logged immediately, including for streams that remain
open. Native audio has no exposed byte counter, so its closing record says
`bytes=unknown`; proxy/HLS and ordinary HTTP transfers report measured bytes.
Stream bodies, images, cookies and authorization headers are never logged.
URL userinfo, query values and fragments are redacted; lines and header values
are bounded. Trace state stores counters only, with no payload buffering or
per-audio-chunk logs. Syslog's existing rotation controls retained history;
`/var/log/messages` is temporary and does not survive a radio reboot.

HTTP tracing is included in the Standalone Base 0.5.8 release.
