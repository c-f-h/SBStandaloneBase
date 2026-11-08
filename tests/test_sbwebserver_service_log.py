"""Check startup and forked image-job logging against the service budget."""
import http.client
import os
import socket
import subprocess
import sys
import tempfile
import time

with tempfile.TemporaryDirectory() as directory:
    path = os.path.join(directory, "log")
    receiver = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    receiver.bind(path)
    receiver.settimeout(5)
    env = dict(os.environ, SB_SERVICE_SYSLOG="1", SB_SERVICE_LOG_SOCKET=path,
               SB_HTTP_TRACE="1")
    command = (["qemu-arm", "-cpu", "arm1136"] if os.environ.get("SB_TEST_QEMU") else [])
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        port = reservation.getsockname()[1]
    command += [sys.argv[1], "--port", str(port), "--config-dir", directory]
    launched = time.monotonic()
    process = subprocess.Popen(command,
                               env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        records = [receiver.recv(1024)]
        assert b"sbwebserver: SBWebserver listening" in records[0]
        for attempt in range(100):
            try:
                with socket.create_connection(("127.0.0.1", port), timeout=.1):
                    break
            except OSError:
                if attempt == 99:
                    raise
                time.sleep(.05)
        receiver.setblocking(False)
        # Each request forks a real image worker, then rejects the private
        # destination without downloading or requiring an image renderer.
        # All failures must consume the parent's single logging budget.
        started = time.monotonic()
        for _ in range(70):
            connection = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
            try:
                connection.request("GET", "/api/image/render?url=http%3A%2F%2F127.0.0.1%2Fimage.svg")
                response = connection.getresponse()
                assert response.status == 403, response.status
                response.read()
            finally:
                connection.close()
            while True:
                try:
                    records.append(receiver.recv(1024))
                except BlockingIOError:
                    break
        assert time.monotonic() - started < 60, "test exceeded a rate-limit window"
        assert any(b"[svg-image] result=403 cache=0 bytes=0" in record for record in records), records
        assert not any(b"source=image-render" in record or b"event=image_result" in record
                       for record in records), records
        assert time.monotonic() - launched < 60
        assert len(records) <= 60, len(records)
    finally:
        process.terminate()
        process.wait(timeout=5)
        receiver.close()
