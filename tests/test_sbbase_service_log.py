"""Verify sbbase routes opted-in diagnostics to a disposable syslog socket."""
import os
import socket
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as directory:
    path = os.path.join(directory, "log")
    receiver = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    receiver.bind(path)
    receiver.settimeout(3)
    env = dict(os.environ, SB_SERVICE_SYSLOG="1", SB_SERVICE_LOG_SOCKET=path)
    command = (["qemu-arm", "-cpu", "arm1136"] if os.environ.get("SB_TEST_QEMU") else [])
    command += [sys.argv[1], "--unknown"]
    result = subprocess.run(command, env=env, capture_output=True, timeout=5)
    record = receiver.recv(1024)
    assert result.returncode != 0
    if len(sys.argv) > 2:
        assert b"sbproxy" in record and b"unknown" in record, record
    else:
        assert b"sbbase" in record and b"usage:" in record, record
    receiver.close()
    os.unlink(path)
    # Absence of syslog must not block or change command-line failure status.
    missing = subprocess.run(command, env=env, capture_output=True, timeout=5)
    assert missing.returncode == result.returncode
