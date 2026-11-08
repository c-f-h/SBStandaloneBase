"""Exercise the best-effort log sender against a disposable Unix socket."""
import ctypes
import os
import socket
import sys
import tempfile
import time

lib = ctypes.CDLL(sys.argv[1])
lib.sb_service_log_init.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
lib.sb_service_log.argtypes = [ctypes.c_char_p]
with tempfile.TemporaryDirectory() as directory:
    path = os.path.join(directory, "log")
    lib.sb_service_log_init(b"test-service", os.fsencode(path))
    # Missing receiver must return promptly and be reported after recovery.
    start = time.monotonic()
    for _ in range(3):
        lib.sb_service_log(b"unavailable")
    assert time.monotonic() - start < 1
    receiver = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    receiver.bind(path)
    receiver.settimeout(1)
    lib.sb_service_log(b"recovered")
    assert b"dropped 3 log records" in receiver.recv(1024)
    assert b"test-service: recovered" in receiver.recv(1024)
    lib.sb_service_log(b"x" * 2000)
    assert receiver.recv(1024).endswith(b"...")
    # Saturate the receive queue, then prove the sender doesn't block.
    start = time.monotonic()
    for _ in range(1000):
        lib.sb_service_log(b"queue fill")
    assert time.monotonic() - start < 1
    receiver.setblocking(False)
    while True:
        try:
            receiver.recv(1024)
        except BlockingIOError:
            break
    receiver.settimeout(1)
    lib.sb_service_log(b"after saturation")
    assert b"dropped " in receiver.recv(1024)
    assert b"after saturation" in receiver.recv(1024)
    receiver.close()
    os.unlink(path)
    lib.sb_service_log(b"receiver stopped")
    receiver = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    receiver.bind(path)
    receiver.settimeout(1)
    lib.sb_service_log(b"receiver restarted")
    assert b"dropped 1 log records" in receiver.recv(1024)
    assert b"receiver restarted" in receiver.recv(1024)
    receiver.close()
