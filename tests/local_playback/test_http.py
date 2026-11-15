#!/usr/bin/env python3
"""Real HTTP/auth/session engine over host interfaces; never contact the Touch."""
import copy
import http.client
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time

BINARY, WEB = sys.argv[1:3]
ROOT = "/api/local-playback"
INTERNAL = "/api/internal/local-playback"


def main():
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    probe.connect(("192.0.2.1", 9))  # route selection only: no packet is sent
    peer = probe.getsockname()[0]
    probe.close()
    assert not peer.startswith("127."), "test needs a non-loopback host interface"
    marker = Path("/tmp/standalonebase/local-playback-active")
    with tempfile.TemporaryDirectory(prefix="sb-playback-") as temporary:
        config = Path(temporary)
        listener = socket.socket(); listener.bind(("", 0)); port = listener.getsockname()[1]; listener.close()
        process = None

        def start():
            nonlocal process
            process = subprocess.Popen([BINARY, "--port", str(port), "--web-root", WEB,
                "--config-dir", temporary], env=os.environ | {"SB_CATALOG_SYNC_DISABLED": "1"},
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            for _ in range(100):
                try:
                    with socket.create_connection(("127.0.0.1", port), .1):
                        return
                except OSError:
                    assert process.poll() is None, "server exited during startup"
                    time.sleep(.05)
            raise AssertionError("server did not start")

        def call(path, method="GET", payload=None, cookie=None, headers=None, host="127.0.0.1"):
            connection = http.client.HTTPConnection(host, port, timeout=4)
            h = dict(headers or {})
            if cookie:
                h["Cookie"] = cookie
            if payload is not None:
                h.setdefault("Content-Type", "application/json")
            data = payload if isinstance(payload, bytes) else None if payload is None else json.dumps(payload).encode()
            connection.request(method, path, data, h)
            response = connection.getresponse()
            raw = response.read()
            result = response.status, json.loads(raw), dict(response.getheaders())
            connection.close()
            return result

        def pair():
            status, body, _ = call("/api/internal/web-access/start", "POST", b"", headers=internal)
            assert status == 200
            status, _, headers = call("/api/auth/pair", "POST", {"pin": body["pin"]})
            assert status == 200
            return headers["Set-Cookie"].split(";", 1)[0]

        def play_payload(name):
            return {"api_version": 1, "request_id": name, "format": "mp3",
                "audio_url": f"http://{peer}:12345/s/token/audio.mp3",
                "track": {"title": 'M\u00fcller \u20ac \U0001f3b5 "title"', "artist": "Artist", "album": "Album",
                    "duration_ms": 180000, "artwork_url": f"http://{peer}:12345/s/token/cover.jpg"}}

        def create(payload, who=None):
            return call(ROOT + "/sessions", "POST", payload, who or cookie, host=peer)

        def status(s, who=None):
            return call(ROOT + "/sessions/" + s["session_id"], cookie=who or cookie)

        def event(command, state, reason=None):
            payload = {k: command[k] for k in ("boot_id", "session_id", "generation")}
            payload.update(sequence=command.get("sequence", 0), state=state, position_ms=100)
            if reason:
                payload["terminal_reason"] = reason
            return call(INTERNAL + "/events", "POST", payload, headers=internal)

        def fetch():
            code, body, _ = call(INTERNAL + "/commands", headers=internal)
            assert code == 200
            return body["commands"]

        def drain_stops():
            for _ in range(10):
                batch = fetch()
                if not batch:
                    return
                for command in batch:
                    assert event(command, "stopped")[0] == 200
            raise AssertionError("commands did not drain")

        try:
            start()
            internal = {"X-Remote-Capability": (config / "remote.capability").read_text().strip()}
            assert not marker.exists()
            assert call(ROOT + "/capabilities")[0] == 401
            assert call(INTERNAL + "/commands")[0] == 403
            assert call(INTERNAL + "/commands", headers=internal, host=peer)[0] == 403
            assert call(INTERNAL + "/commands", headers=internal | {"Origin": "http://evil.invalid"})[0] == 403
            cookie, other = pair(), pair()
            code, caps, _ = call(ROOT + "/capabilities", cookie=cookie)
            assert code == 200 and caps["api_version"] == 1 and caps["ready"] and caps["formats"] == ["mp3", "flac"]
            assert call(ROOT + "/capabilities", cookie=cookie, headers={"Origin": "http://evil.invalid"})[0] == 403
            payload = play_payload("one")
            # Header rejection happens without receiving an advertised body.
            for extra, expected in (("Content-Length: 8193\r\n", 413),
                ("Transfer-Encoding: chunked\r\n", 400), ("", 411),
                ("Content-Length: 1\r\nContent-Length: 2\r\n", 400)):
                with socket.create_connection(("127.0.0.1", port), 2) as sock:
                    sock.sendall((f"POST {ROOT}/sessions HTTP/1.1\r\nHost: localhost\r\n" + extra + "\r\n").encode())
                    first = sock.recv(4096).split(b"\r\n", 1)[0]
                    assert str(expected).encode() in first, first
            bad_payloads = [b'{"api_version":1,}', b'{}{}', b'{"api_version":1,"api_version":1}',
                b'{"api_version":1,"request_id":"nul\\u0000tail"}', b'{"api_version":1.0}',
                b'{"api_version":01}', b'{"api_version":1e0}']
            for bad in bad_payloads:
                assert create(bad)[0] == 400
            for change in ({"audio_url": "http://127.0.0.1/a"}, {"audio_url": "http://192.0.2.1/a"},
                {"format": "aac"}, {"request_id": "bad/id"}, {"request_id": "x" * 65}, {"unknown": True}):
                assert create(payload | change)[0] == 400
            for tag in ({"title": "x" * 256}, {"artwork_url": False}, {"duration_ms": -1},
                {"title": "\ud800"}, {"title": "a\x00b"}, {"artwork_url": f"http://{peer}:12346/cover"}):
                bad = copy.deepcopy(payload); bad["track"].update(tag)
                assert create(bad)[0] == 400
            assert not marker.exists()
            # Authorization, readonly, restore exclusions precede mutation.
            assert call(ROOT + "/sessions", "POST", payload, host=peer)[0] == 401
            (config / "settings.conf").write_text("readonly=1\n")
            assert create(payload)[0] == 403
            assert not call(ROOT + "/capabilities", cookie=cookie)[1]["ready"]
            (config / "settings.conf").write_text("readonly=0\n")
            (config / ".backup-restore.lock").write_text(str(config))
            assert create(payload)[0] == 423
            (config / ".backup-restore.lock").unlink()
            code, s, _ = create(payload)
            assert code == 202 and s["state"] == "accepted" and marker.exists()
            assert status(s, other)[0] == 409
            assert create(payload)[1]["session_id"] == s["session_id"]
            assert create(payload | {"audio_url": f"http://{peer}:12345/changed.mp3"})[0] == 409
            commands = fetch(); assert len(commands) == 1
            command = commands[0]
            assert command["track"] == payload["track"], (command["track"], payload["track"])
            assert fetch()[0]["sequence"] == command["sequence"]
            assert status(s)[1]["state"] == "accepted"
            assert event(command, "playing")[0] == 200
            assert status(s)[1]["state"] == "playing"
            assert fetch() == []
            path = ROOT + "/sessions/" + s["session_id"]
            identity = {k: s[k] for k in ("boot_id", "generation")}
            control = identity | {"command_id": "pause-1", "action": "pause"}
            assert call(path + "/commands", "POST", control, other)[0] == 409
            assert call(path + "/commands", "POST", control | {"generation": s["generation"] + 1}, cookie)[0] == 409
            assert call(path + "/commands", "POST", control, cookie)[0] == 202
            assert call(path + "/commands", "POST", control, cookie)[0] == 202
            assert len(fetch()) == 1 and status(s)[1]["state"] == "playing"
            assert call(path + "/commands", "POST", control | {"action": "play"}, cookie)[0] == 409
            assert event(fetch()[0], "paused")[0] == 200
            assert call(path + "/heartbeat", "POST", identity, cookie)[0] == 202
            assert event(fetch()[0], "paused")[0] == 200
            # Physical preemption is authoritative and terminal.
            assert event(s, "preempted", "preempted")[0] == 200
            assert call(path + "/commands", "POST", control | {"command_id": "resume", "action": "play"}, cookie)[0] == 409
            assert event(s, "playing")[0] == 200 and status(s)[1]["state"] == "preempted"
            _, replacement, _ = create(play_payload("replacement"), other)
            assert replacement["generation"] > s["generation"]
            assert event(s, "stopped")[0] == 200
            assert status(replacement, other)[1]["state"] == "accepted"
            assert event(fetch()[0], "failed", "wrong_source")[0] == 200
            assert status(replacement, other)[1]["terminal_reason"] == "wrong_source"
            _, alarm, _ = create(play_payload("alarm"))
            assert event(fetch()[0], "failed", "alarm_active")[0] == 200
            assert status(alarm)[1]["terminal_reason"] == "alarm_active"
            assert not marker.exists()
            # No bridge: startup fails independently of heartbeat renewal.
            _, unavailable, _ = create(play_payload("unavailable"))
            deadline = time.monotonic() + 22
            while status(unavailable)[1]["state"] == "accepted":
                assert time.monotonic() < deadline
                time.sleep(.2)
            assert status(unavailable)[1]["terminal_reason"] == "bridge_unavailable"
            assert marker.exists() and fetch()[0]["action"] == "stop"
            drain_stops(); assert not marker.exists()
            # Confirmed playback lease expiry queues an owner-guarded Stop.
            _, lease, _ = create(play_payload("lease"))
            assert event(fetch()[0], "playing")[0] == 200
            deadline = time.monotonic() + 32
            while status(lease)[1]["state"] == "playing":
                assert time.monotonic() < deadline
                time.sleep(.2)
            assert status(lease)[1]["state"] == "expired" and marker.exists()
            drain_stops(); assert not marker.exists()
            # Crash/restart loses all sessions and invalidates old cookies/tuples.
            _, old, _ = create(play_payload("restart"))
            old_command = fetch()[0]
            process.terminate(); process.wait(timeout=4)
            assert marker.exists()
            start(); assert not marker.exists()
            assert call(ROOT + "/capabilities", cookie=cookie)[0] == 401
            cookie = pair()
            assert call(ROOT + "/capabilities", cookie=cookie)[1]["boot_id"] != caps["boot_id"]
            assert status(old)[0] == 409 and event(old_command, "playing")[0] == 409
            assert call("/api/auth/logout", "POST", b"", cookie)[0] == 200
            assert call(ROOT + "/capabilities", cookie=cookie)[0] == 401
            print("local-playback-http: auth, validation, controls, preemption, expiry, restart and marker checks passed")
        finally:
            if process and process.poll() is None:
                process.terminate(); process.wait(timeout=4)
            marker.unlink(missing_ok=True)


if __name__ == "__main__":
    main()
