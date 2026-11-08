"""Real proxy requests: trace opt-in, redaction and one service-log budget."""
import http.client
import http.server
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time


class Origin(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Type", "image/jpeg")
        self.send_header("Content-Length", "2")
        self.end_headers()
        self.wfile.write(b"ok")

    def log_message(self, *args):
        pass


origin = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Origin)
threading.Thread(target=origin.serve_forever, daemon=True).start()
try:
    for enabled in (False, True):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "log")
            receiver = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
            receiver.bind(path)
            receiver.setblocking(False)
            with socket.socket() as reservation:
                reservation.bind(("127.0.0.1", 0))
                port = reservation.getsockname()[1]
            env = dict(os.environ, SB_SERVICE_SYSLOG="1", SB_SERVICE_LOG_SOCKET=path,
                       SB_HTTP_TRACE="1" if enabled else "0",
                       SB_PROXY_TEST_PORTS=f"{origin.server_port},{origin.server_port}")
            records = []

            def drain():
                while True:
                    try:
                        records.append(receiver.recv(1024))
                    except BlockingIOError:
                        return

            with tempfile.TemporaryFile() as stderr:
                launched = time.monotonic()
                process = subprocess.Popen([sys.argv[1], "--listen", f"127.0.0.1:{port}"],
                                           env=env, stdout=subprocess.DEVNULL, stderr=stderr)
                try:
                    for attempt in range(100):
                        try:
                            with socket.create_connection(("127.0.0.1", port), .1):
                                break
                        except OSError:
                            if attempt == 99:
                                raise
                            time.sleep(.02)
                    drain()
                    for _ in range(40):
                        connection = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
                        try:
                            connection.request("GET", f"/http/127.0.0.1:{origin.server_port}/ok?token=SECRET")
                            response = connection.getresponse()
                            drain()
                            assert response.status == 200, (response.status, records)
                            assert response.read() == b"ok"
                        finally:
                            connection.close()
                        drain()
                    # Completion logging follows the final body write.
                    time.sleep(.05)
                    drain()
                    assert time.monotonic() - launched < 60
                    traces = b"\n".join(record for record in records if b"HTTPTRACE" in record)
                    if enabled:
                        assert b"event=request" in traces and b"event=complete" in traces, traces
                        assert b"SECRET" not in traces, traces
                        assert len(records) == 60, len(records)
                    else:
                        assert not traces, traces
                    stderr.seek(0)
                    assert b"HTTPTRACE" not in stderr.read()
                finally:
                    process.terminate()
                    process.wait(timeout=5)
                    receiver.close()
finally:
    origin.shutdown()
