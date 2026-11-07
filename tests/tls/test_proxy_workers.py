"""Exercise proxy worker admission, cancellation, and idle recovery locally."""
import http.client
import http.server
import os
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

stop = threading.Event()


class Upstream(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.end_headers()
        try:
            self.wfile.write(b'x')
            self.wfile.flush()
            if self.path == '/stall':
                stop.wait(15)
            elif self.path == '/continuous':
                for _ in range(8):
                    time.sleep(.4)
                    self.wfile.write(b'x')
                    self.wfile.flush()
            elif self.path == '/flood':
                for _ in range(1024):
                    self.wfile.write(b'x' * 65536)
                    self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError, ssl.SSLError):
            pass

    def log_message(self, *args):
        pass


def get(port, path):
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=5)
    c.request('GET', path)
    response = c.getresponse()
    return c, response


def wait_for(predicate, timeout=6):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(.1)
    raise AssertionError('condition did not become true')


with tempfile.TemporaryDirectory() as directory:
    cert, key = Path(directory) / 'cert.pem', Path(directory) / 'key.pem'
    subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes',
                    '-subj', '/CN=localhost', '-days', '1', '-keyout', str(key),
                    '-out', str(cert)], check=True, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)
    upstream = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Upstream)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(cert, key)
    upstream.socket = context.wrap_socket(upstream.socket, server_side=True)
    threading.Thread(target=upstream.serve_forever, daemon=True).start()
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        port = s.getsockname()[1]
    env = dict(os.environ, SB_PROXY_TEST_TIMEOUT_MS='2000')
    proxy = subprocess.Popen(sys.argv[1:] + ['--listen', f'127.0.0.1:{port}'],
                             env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    clients = []
    path = f'/https/127.0.0.1:{upstream.server_port}'
    try:
        def health():
            try:
                c, r = get(port, '/health')
                result = r.status == 200
                r.read(); c.close()
                return result
            except OSError:
                return False
        wait_for(health)
        for _ in range(8):
            c, r = get(port, path + '/stall')
            assert r.status == 200 and r.read(1) == b'x'
            clients.append((c, r))
        assert health()
        c, r = get(port, path + '/ok')
        assert r.status == 503
        r.read(); c.close()
        for c, r in clients:
            r.close(); c.close()
        clients.clear()
        def available():
            c, r = get(port, path + '/ok')
            ok = r.status == 200 and r.read() == b'x'
            r.close(); c.close()
            return ok
        wait_for(available)

        # A connected client is released after upstream inactivity.
        c, r = get(port, path + '/stall')
        assert r.read(1) == b'x'
        started = time.monotonic()
        assert r.read() == b''
        assert time.monotonic() - started < 6
        r.close(); c.close()
        assert available()

        # A stream with frequent body data survives longer than the idle limit.
        c, r = get(port, path + '/continuous')
        assert r.read() == b'x' * 9
        r.close(); c.close()

        # Slow downstream readers cannot hold all transfer slots forever.
        for _ in range(8):
            c = http.client.HTTPConnection('127.0.0.1', port, timeout=5)
            c.connect()
            c.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
            c.request('GET', path + '/flood')
            r = c.getresponse()
            assert r.status == 200
            clients.append((c, r))
        wait_for(available, timeout=8)
        for c, r in clients:
            r.close(); c.close()
        clients.clear()

        # Incomplete request headers are bounded too.
        partial = socket.create_connection(('127.0.0.1', port), timeout=5)
        partial.sendall(b'GET /health HTTP/1.1\r\n')
        partial.settimeout(5)
        assert partial.recv(1024) or partial.recv(1) == b''
        partial.close()
    finally:
        for c, r in clients:
            r.close(); c.close()
        proxy.terminate()
        proxy.wait(timeout=5)
        stop.set()
        upstream.shutdown()
        upstream.server_close()
