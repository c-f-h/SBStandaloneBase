"""Full deployment transaction. Remote paths are fixed; no host binaries run."""
import hashlib
import io
import json
import os
from pathlib import PurePosixPath
import re
import secrets
import shlex
import tarfile
import time
import zipfile

APP = "/usr/share/jive/applets/StandaloneBase"
RADIO = "/usr/share/jive/applets/StandaloneRadio"
CONFIG = "/mnt/storage/standalonebase"
SETTINGS = "/etc/squeezeplay/userpath/settings"
FIRMWARE = ("/usr/share/jive/jive/slim/SlimServer.lua",
            "/usr/share/jive/applets/ImageViewer/ImageSourceServer.lua")
TREES = (APP, RADIO, CONFIG, SETTINGS)
ROOTS = TREES + tuple(p + suffix for p in FIRMWARE
    for suffix in ("", ".pre-standalonebase", ".standalonebase.tmp"))
SERVICES = ("sbproxy", "sbbase", "sbwebserver")
LIMIT = 32 * 1024 * 1024
q = shlex.quote


def sha(data):
    return hashlib.sha256(data).hexdigest()


def board(cpu):
    match = re.search(r"^Hardware\s*:\s*([^\r\n]+)", cpu, re.M)
    name = match.group(1).strip() if match else ""
    if name == "Logitech Fab4 Board":
        return "fab4"
    if name in {"Baby", "Logitech MX25 Baby Board", "Logitech Baby Board"}:
        return "baby"
    raise ValueError("unsupported device board: " + name)


def state(radio, path):
    value = radio.run(f"if test -L {q(path)}; then echo LINK; elif test -d {q(path)}; then echo DIR; "
                      f"elif test -f {q(path)}; then echo FILE; elif test -e {q(path)}; then echo OTHER; else echo ABSENT; fi", attempts=1)
    if value not in {"ABSENT", "DIR", "FILE"}:
        raise RuntimeError("unsafe deployment path: " + path)
    return value


def check_paths(radio):
    for root in ROOTS:
        for parent in reversed(PurePosixPath(root).parents):
            if str(parent) != "/" and state(radio, str(parent)) not in {"DIR", "ABSENT"}:
                raise RuntimeError("non-directory deployment parent: " + str(parent))
        kind = state(radio, root)
        if root in TREES and kind not in {"DIR", "ABSENT"}:
            raise RuntimeError("non-directory deployment tree: " + root)
        if root not in TREES and kind not in {"FILE", "ABSENT"}:
            raise RuntimeError("non-file firmware path: " + root)


def inventory(data):
    if len(data) > LIMIT:
        raise ValueError("backup exceeds size bound")
    records = {}
    with tarfile.open(fileobj=io.BytesIO(data)) as archive:
        for member in archive:
            name = member.name.rstrip("/")
            absolute = "/" + name
            if (name != str(PurePosixPath(name)) or name.startswith("/") or ".." in PurePosixPath(name).parts
                    or not any(absolute == root or (root in TREES and absolute.startswith(root + "/")) for root in ROOTS)
                    or name in records or not (member.isfile() or member.isdir())
                    or member.uid != 0 or member.gid != 0 or member.mode & ~0o777 or member.size > LIMIT):
                raise ValueError("unsafe backup member: " + member.name)
            records[name] = dict(kind="dir" if member.isdir() else "file", mode=member.mode,
                                 mtime=int(member.mtime), sha256=sha(archive.extractfile(member).read()) if member.isfile() else None)
    if sum(1 for _ in records) > 10000:
        raise ValueError("too many backup files")
    return records


def snapshot(radio):
    check_paths(radio)
    present = [root for root in ROOTS if state(radio, root) != "ABSENT"]
    if not present:
        raise RuntimeError("firmware/settings missing; refusing deployment")
    data = radio.run("tar -cpf - -C / " + " ".join(q(p.lstrip("/")) for p in present), attempts=1, binary=True)
    records = inventory(data)
    if any(p.lstrip("/") not in records for p in present):
        raise RuntimeError("incomplete backup")
    return data, records


def save_backup(radio, directory, target):
    directory.mkdir(parents=True, exist_ok=False)
    # Backup files contain device settings; do not use world-readable defaults.
    directory.chmod(0o700)
    data, records = snapshot(radio)
    manifest = dict(schema="SB_FULL_DEPLOY_1", host=radio.host, port=radio.port,
                    target=target, roots=list(ROOTS), archive_sha256=sha(data), files=records)
    for name, payload in (("originals.tar", data), ("manifest.json", json.dumps(manifest, indent=2).encode())):
        with (directory / name).open("xb") as output:
            output.write(payload)
            output.flush()
            os.fsync(output.fileno())
        (directory / name).chmod(0o600)
    return load_backup(directory, radio, target)


def load_backup(directory, radio, target):
    manifest = json.loads((directory / "manifest.json").read_text())
    data = (directory / "originals.tar").read_bytes()
    if (manifest.get("schema") != "SB_FULL_DEPLOY_1" or manifest.get("host") != radio.host
            or manifest.get("port") != radio.port or manifest.get("target") != target
            or manifest.get("roots") != list(ROOTS) or manifest.get("archive_sha256") != sha(data)
            or manifest.get("files") != inventory(data)):
        raise ValueError("full backup identity/hash mismatch")
    return manifest


def exe(path):
    # Stock Touch BusyBox omits readlink. ls and sed are present on both boards.
    return "$(LC_ALL=C ls -l " + path + " 2>/dev/null | sed -n 's/^.* -> //p')"


def running_jive(radio):
    return radio.run("pid=$(cat /var/run/squeezeplay.pid 2>/dev/null); "
                     "if test -n \"$pid\" && test \"" + exe('/proc/$pid/exe') + "\" = /usr/bin/jive; then echo \"$pid\"; "
                     "else for f in /proc/[0-9]*/exe; do if test \"" + exe('"$f"') + "\" = /usr/bin/jive; "
                     "then p=${f#/proc/}; echo \"${p%/exe}\"; break; fi; done; fi", attempts=1)


def stop_services(radio):
    for name in SERVICES:
        path = APP + "/" + name
        radio.run("for f in /proc/[0-9]*/exe; do target=\"" + exe('"$f"') + "\"; "
                  f"if test \"$target\" = {q(path)} || test \"$target\" = {q(path + ' (deleted)')}; then "
                  'pid=${f#/proc/}; pid=${pid%/exe}; '
                  "kill \"$pid\" || exit 1; n=0; "
                  "while kill -0 \"$pid\" 2>/dev/null; do n=$((n+1)); test $n -lt 10 || exit 1; sleep 1; done; fi; done; "
                  f"rm -f /tmp/standalonebase/{name}.pid", attempts=1)


def quiesce(radio, no_restart):
    pid = running_jive(radio)
    if no_restart and pid:
        raise RuntimeError("full --no-restart requires Jive already stopped; use --applet-only for a limited live update")
    if not no_restart:
        # The stock Touch script substitutes a sleep process for the watchdog.
        # A later restart kills that sentinel before starting Jive normally.
        radio.run("/etc/init.d/squeezeplay stopwdog", attempts=1)
        if pid:
            radio.run("n=0; while test \"" + exe(f'/proc/{int(pid)}/exe') + "\" = /usr/bin/jive; do "
                      "n=$((n+1)); test $n -lt 10 || exit 1; sleep 1; done", attempts=1)
    stop_services(radio)


def health(radio, services):
    if not running_jive(radio):
        return False
    if services:
        for name in SERVICES:
            radio.run(f"pid=$(cat /tmp/standalonebase/{name}.pid); test -n \"$pid\" && "
                      "test \"" + exe('/proc/$pid/exe') + f"\" = {q(APP + '/' + name)}", attempts=1)
        for port in (3483, 8765, 9000):
            radio.run("files=/proc/net/tcp; if test -f /proc/net/tcp6; then files=\"$files /proc/net/tcp6\"; fi; awk "
                      + q('$2 ~ /:%04X$/ && $4 == "0A" {found=1} END {exit !found}' % port) + " $files", attempts=1)
    return True


def restart(radio, stage, services=True, timeout=75):
    status = stage + "/restart-" + secrets.token_hex(8) + ".status"
    radio.run("mkdir -p /tmp/standalonebase", attempts=1)
    script = "sleep 1; /etc/init.d/squeezeplay restart; result=$?; printf '%s\\n' \"$result\" > " + q(status)
    try:
        radio.run("nohup sh -c " + q(script) + " >/dev/null 2>&1 </dev/null &", attempts=1)
    except Exception:
        # An acknowledgement can be lost after dispatch. Never replay restart.
        pass
    deadline = time.monotonic() + timeout
    ready = 0
    while time.monotonic() < deadline:
        try:
            result = radio.run("if test -f " + q(status) + "; then cat " + q(status) + "; fi", attempts=1)
            if result and result != "0":
                raise RuntimeError("SqueezePlay restart returned " + result)
            ready = ready + 1 if result == "0" and health(radio, services) else 0
            if ready >= 2:
                return
        except Exception:
            ready = 0
        time.sleep(1)
    raise RuntimeError("SqueezePlay/service restart did not become healthy before timeout")


def upload_verified(radio, source, stage, name):
    radio.upload(source, stage, name)
    if sha(radio.run("cat " + q(stage + "/" + name), attempts=1, binary=True)) != sha(source.read_bytes()):
        raise RuntimeError("uploaded bytes do not match: " + name)


def restore(radio, directory, manifest, stage):
    load_backup(directory, radio, manifest["target"])
    # Upload and verify before removing anything. Reject redirected paths in
    # both the original snapshot and the current on-device state.
    upload_verified(radio, directory / "originals.tar", stage, "originals.tar")
    metadata = directory / "directory-metadata.tar"
    with tarfile.open(metadata, "w", format=tarfile.USTAR_FORMAT) as archive:
        for name, record in sorted(manifest["files"].items(), key=lambda item: item[0].count("/"), reverse=True):
            if record["kind"] == "dir":
                entry=tarfile.TarInfo(name)
                entry.type=tarfile.DIRTYPE;entry.mode=record["mode"];entry.mtime=record["mtime"]
                archive.addfile(entry)
    metadata.chmod(0o600)
    upload_verified(radio, metadata, stage, "directory-metadata.tar")
    check_paths(radio)
    if any(state(radio, root) != "ABSENT" for root in ROOTS):
        snapshot(radio)
    for root in ROOTS:
        radio.run("rm -rf " + q(root), attempts=1)
    radio.run("tar -xpf " + q(stage + "/originals.tar") + " -C /", attempts=1)
    # Replay directory headers after their children. Stock BusyBox omits both
    # readlink and touch's advertised -d option, and tar does not defer mtimes.
    radio.run("tar -xpf " + q(stage + "/directory-metadata.tar") + " -C /", attempts=1)
    _, after = snapshot(radio)
    if after != manifest["files"]:
        raise RuntimeError("full rollback metadata/hash verification failed")


def deploy(radio, args, target, names, executables, replace):
    """Retain a local backup and roll back file changes on every caught failure."""
    if board(radio.run("cat /proc/cpuinfo", attempts=1)) != target:
        raise ValueError("package target does not match device board")
    check_paths(radio)
    radio.run("test ! -e " + CONFIG + "/tinysc-arbitration.enabled && test ! -L " + CONFIG +
              "/tinysc-arbitration.enabled && test ! -e /var/run/standalonebase/tinysc.latch", attempts=1)
    if target == "fab4" and not args.restore_backup:
        sockets = radio.run("for f in /proc/net/tcp /proc/net/tcp6 /proc/net/udp /proc/net/udp6; "
                            "do if test -f \"$f\"; then cat \"$f\" || exit 1; fi; done", attempts=1)
        occupied = any(len(fields) >= 4 and fields[1].rsplit(":", 1)[-1] in {"2328", "0D9B"}
                       and fields[3] in {"0A", "07"} for fields in map(str.split, sockets.splitlines()))
        if occupied and state(radio, APP) != "DIR":
            raise RuntimeError("local LMS ports occupied; inspect TinySC before installing")
    directory = args.restore_backup or args.backup_dir
    manifest = load_backup(directory, radio, target) if args.restore_backup else None
    if not args.restore_backup and directory.exists():
        raise ValueError("backup directory must be new")
    stage = radio.run("mktemp -d /tmp/standalonebase-deploy.XXXXXX", attempts=1)
    if not re.fullmatch(r"/tmp/standalonebase-deploy\.[A-Za-z0-9]+", stage):
        raise RuntimeError("unsafe staging path")
    cleanup = True
    stopped = False
    changed = False
    try:
        if not args.restore_backup:
            upload_verified(radio, args.zip_file.resolve(), stage, "package.zip")
            radio.run("mkdir " + q(stage + "/files") + " && unzip -oq " + q(stage + "/package.zip") + " -d " + q(stage + "/files"), attempts=1)
            if target == "baby":
                helper = q(stage + "/files/sb-storage-helper")
                radio.run("chmod 755 " + helper + " && " + helper + " verify-module " + q(stage + "/files/sbubifs-authorized.ko") +
                          " && " + helper + " verify-sbdata-image " + q(stage + "/files/sbdata-empty.ubifs"), attempts=1)
        # Mark before the command: its acknowledgement can be lost.
        stopped = not args.no_restart
        quiesce(radio, args.no_restart)
        if args.restore_backup:
            changed = True
            restore(radio, directory, manifest, stage)
        else:
            manifest = save_backup(radio, directory, target)
            if snapshot(radio)[1] != manifest["files"]:
                raise RuntimeError("device files changed after backup")
            changed = True
            radio.run("mkdir -p " + q(APP) + " " + q(CONFIG), attempts=1)
            for name in names:
                replace(radio, stage + "/files/" + name, APP + "/" + name, 0o755 if name in executables else 0o644)
            if state(radio, CONFIG + "/config.json") == "ABSENT":
                replace(radio, stage + "/files/config.json", CONFIG + "/config.json", 0o644)
            radio.run(q(APP + "/patch-squeezeplay-artwork.sh"), attempts=1)
            with zipfile.ZipFile(args.zip_file) as package:
                for name in names:
                    installed = radio.run("cat " + q(APP + "/" + name), attempts=1, binary=True)
                    if sha(installed) != sha(package.read(name)):
                        raise RuntimeError("installed hash mismatch: " + name)
        if not args.no_restart:
            restart(radio, stage, services=not bool(args.restore_backup))
        print("Full backup: " + str(directory.resolve()))
    except Exception as failure:
        if args.restore_backup and changed:
            cleanup = False
            raise RuntimeError(f"restore incomplete: {failure}; retain {directory} and remote {stage}; Jive has not been restarted") from failure
        try:
            if changed and manifest and not args.restore_backup:
                quiesce(radio, args.no_restart)
                restore(radio, directory, manifest, stage)
            if stopped:
                restart(radio, stage, services=False)
        except Exception as rollback:
            cleanup = False
            raise RuntimeError(f"{failure}; recovery incomplete: {rollback}; retain {directory} and remote {stage}") from failure
        raise
    finally:
        if cleanup:
            try:
                radio.run("rm -rf " + q(stage), attempts=1)
            except Exception:
                print("Warning: retained remote staging directory " + stage)
