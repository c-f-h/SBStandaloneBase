"""Real management locks with host-only firmware identity fixtures."""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "auth"))
from test_web_pairing import request

binary, web = sys.argv[1:3]
with tempfile.TemporaryDirectory(prefix="sb-playback-maintenance-") as directory:
    root = Path(directory)
    stage = root / "stage"; stage.mkdir()
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); probe.connect(("192.0.2.1", 9))
    peer = probe.getsockname()[0]; probe.close()
    listener = socket.socket(); listener.bind(("", 0)); port = listener.getsockname()[1]; listener.close()
    url = f"http://127.0.0.1:{port}"
    # urllib proxies must not turn an interface-local test into an external call.
    import urllib.request
    urllib.request.install_opener(urllib.request.build_opener(urllib.request.ProxyHandler({})))
    process = subprocess.Popen([binary, "--port", str(port), "--web-root", web, "--config-dir", directory],
        env=os.environ | {"SB_CATALOG_SYNC_DISABLED": "1", "SB_FIRMWARE_TEST_STAGE": str(stage),
            "SB_FIRMWARE_TEST_RUN": str(root / "run")}, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(100):
            try:
                with socket.create_connection(("127.0.0.1", port), .1): break
            except OSError: time.sleep(.05)
        internal = {"X-Remote-Capability": (root / "remote.capability").read_text().strip()}
        _, raw, _ = request(url, "/api/internal/web-access/start", "POST", b"", internal)
        _, _, headers = request(url, "/api/auth/pair", "POST", {"pin": json.loads(raw)["pin"]})
        cookie = headers["Set-Cookie"].split(";", 1)[0]
        payload = {"api_version": 1, "request_id": "maintenance", "format": "mp3",
            "audio_url": f"http://{peer}:12345/s/token/audio.mp3", "track": {"title": "Title"}}
        public = f"http://{peer}:{port}"
        for kind in ("firmware", "restore"):
            payload["request_id"] = kind
            code, raw, _ = request(public, "/api/local-playback/sessions", "POST", payload, cookie=cookie)
            assert code == 202, (code, raw)
            session = json.loads(raw)
            if kind == "firmware":
                permission = dict(installed="9.0.2 r17146", machine="baby", board=5,
                    enabled=True, physicalSupported=True, sequence=1)
                assert request(url, "/api/internal/firmware/permission", "POST", permission, internal)[0] == 200
            else:
                (root / ".backup-restore.lock").write_text(directory)
            code, raw, _ = request(public, "/api/local-playback/sessions", "POST", payload | {"request_id": "blocked"}, cookie=cookie)
            assert code == 423 and json.loads(raw)["error"] == "maintenance_busy"
            _, raw, _ = request(url, "/api/internal/local-playback/commands", headers=internal)
            commands = json.loads(raw)["commands"]
            assert len(commands) == 1 and commands[0]["action"] == "stop"
            path = "/api/local-playback/sessions/" + session["session_id"]
            _, raw, _ = request(url, path, cookie=cookie)
            assert json.loads(raw)["state"] == "preempted" and json.loads(raw)["terminal_reason"] == "maintenance_busy"
            (root / "settings.conf").write_text("readonly=1\n")
            event = {k: commands[0][k] for k in ("boot_id", "session_id", "generation", "sequence")}
            event.update(state="stopped", position_ms=0)
            assert request(url, "/api/internal/local-playback/events", "POST", event, internal)[0] == 200
            assert not Path("/tmp/standalonebase/local-playback-active").exists()
            (root / "settings.conf").write_text("readonly=0\n")
            if kind == "firmware":
                permission.update(enabled=False, sequence=2)
                assert request(url, "/api/internal/firmware/permission", "POST", permission, internal)[0] == 200
            else: (root / ".backup-restore.lock").unlink()
        print("local-playback-maintenance: firmware/restore reject Play, preempt pending starts, preserve Stop and permit readonly cleanup")
    finally:
        process.terminate(); process.wait(timeout=4)
        Path("/tmp/standalonebase/local-playback-active").unlink(missing_ok=True)
