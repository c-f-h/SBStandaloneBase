"""Real shell/file deployment in a disposable tree; never connect to a device."""
import importlib.util
import io
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tarfile
import tempfile
import types
import unittest
import zipfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    value = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(value)
    return value


deploy = module("deploy", ROOT / "scripts/deploy_dist.py")
full = module("full", ROOT / "scripts/deploy_full.py")


class Radio:
    host, port = "offline.invalid", 22

    def __init__(self, root):
        self.root, self.commands = root, []
        self.patch_fail = False

    def run(self, command, attempts=1, binary=False):
        assert attempts == 1, "mutations must not be replayed"
        self.commands.append(command)
        if "verify-module" in command:
            return ""  # Never execute placeholder ARM binaries on the host.
        if command == full.APP + "/patch-squeezeplay-artwork.sh" and self.patch_fail:
            (self.root / full.FIRMWARE[0].lstrip("/")).write_text("partially patched")
            raise RuntimeError("injected artwork patch failure")
        mapped = re.sub(r"/(?:usr|mnt|etc|tmp|var|proc)(?=[/\s'\"]|$)", lambda m: str(self.root) + m[0], command)
        mapped = mapped.replace(" -C / ", " -C " + str(self.root) + " ")
        if mapped.endswith(" -C /"):
            mapped = mapped[:-1] + str(self.root)
        # Model the device's root-owned archive without requiring host root.
        mapped = mapped.replace("tar -cpf -", "tar --owner=0 --group=0 -cpf -")
        value = subprocess.run(["sh", "-c", mapped], capture_output=True, timeout=15)
        if value.returncode:
            raise RuntimeError(value.stderr.decode())
        return value.stdout if binary else value.stdout.decode().rstrip("\r\n").replace(str(self.root), "")

    def upload(self, source, directory, name):
        shutil.copyfile(source, self.root / directory.lstrip("/") / name)


class Deployment(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        for path in (*full.FIRMWARE, full.SETTINGS + "/ChooseMusicSource.lua"):
            target = self.root / path.lstrip("/")
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text("original " + path)
        (self.root / "tmp").mkdir()
        (self.root / "proc/net").mkdir(parents=True)
        (self.root / "proc/cpuinfo").write_text("Hardware : Logitech Fab4 Board\n")
        for name in ("tcp", "tcp6", "udp", "udp6"):
            (self.root / "proc/net" / name).write_text("")
        self.radio = Radio(self.root)
        self.package = self.root / "dist/StandaloneBase-0.7.0-fab4.zip"
        self.package.parent.mkdir()
        self.make_package()
        self.args = types.SimpleNamespace(zip_file=self.package, no_restart=True,
            backup_dir=self.root / "backup", restore_backup=None)

    def tearDown(self):
        self.temp.cleanup()

    def make_package(self, target="fab4", remove=(), marker=None, extra=None):
        self.package = self.package.with_name("StandaloneBase-0.7.0-" + target + ".zip")
        names = deploy.REQUIRED | ({"InstallerCompat.lua"}) | (deploy.RADIO_STORAGE if target == "baby" else set())
        with zipfile.ZipFile(self.package, "w") as archive:
            for name in names - set(remove):
                data = b"fixture"
                if name in deploy.EXECUTABLES:
                    header = bytearray(52)
                    header[:6] = b"\x7fELF\x01\x01"
                    header[18:20] = b"\x28\x00"
                    data = bytes(header)
                if name.endswith(".sh"):
                    data = b"#!/bin/sh\nexit 0\n"
                if name == "build-target":
                    data = (marker or target).encode() + b"\n"
                if name == "config.json":
                    data = b'{"fixture":"new-default"}'
                data = (extra or {}).get(name, data)
                archive.writestr(name, data)
            for name, data in (extra or {}).items():
                if name not in names:
                    archive.writestr(name, data)

    def install(self, replace=deploy.atomic_replace):
        names, _ = deploy.validate_package(self.package)
        full.deploy(self.radio, self.args, "fab4", names, deploy.EXECUTABLES, replace)

    def test_fresh_fab4_install_and_explicit_restore(self):
        _, before = full.snapshot(self.radio)
        self.install()
        self.assertTrue((self.root / full.APP.lstrip("/") / "sbbase").exists())
        self.assertFalse(any("verify-module" in command for command in self.radio.commands))
        # The initial backup also rolls back a Radio installed after Base.
        radio = self.root / full.RADIO.lstrip("/")
        radio.mkdir();(radio / "StandaloneRadioMeta.lua").write_text("new applet")
        self.args.restore_backup, self.args.backup_dir = self.args.backup_dir, None
        self.install()
        self.assertEqual(full.snapshot(self.radio)[1], before)
        self.assertFalse((self.root / full.APP.lstrip("/")).exists())
        self.assertFalse(radio.exists())

    def test_update_preserves_config_and_original_metadata(self):
        config = self.root / full.CONFIG.lstrip("/") / "config.json"
        config.parent.mkdir(parents=True)
        config.write_text('{"my-stations":"keep"}')
        config.chmod(0o600)
        os.utime(config, (1234567890, 1234567890))
        self.install()
        self.assertEqual(config.read_text(), '{"my-stations":"keep"}')
        self.assertEqual(stat.S_IMODE(config.stat().st_mode), 0o600)
        self.assertEqual(int(config.stat().st_mtime), 1234567890)

    def test_lost_copy_acknowledgement_restores_everything(self):
        _, before = full.snapshot(self.radio)
        calls = 0
        def fail_after_copy(*args):
            nonlocal calls
            deploy.atomic_replace(*args)
            calls += 1
            if calls == 4:
                raise RuntimeError("injected lost acknowledgement")
        with self.assertRaisesRegex(RuntimeError, "lost acknowledgement"):
            self.install(fail_after_copy)
        self.assertEqual(full.snapshot(self.radio)[1], before)

    def test_partial_firmware_patch_failure_restores_everything(self):
        _, before = full.snapshot(self.radio)
        self.radio.patch_fail = True
        with self.assertRaisesRegex(RuntimeError, "artwork patch failure"):
            self.install()
        self.assertEqual(full.snapshot(self.radio)[1], before)

    def test_failed_restart_restores_files_then_restarts_original_jive(self):
        _, before = full.snapshot(self.radio)
        self.args.no_restart = False
        with patch.object(full, "quiesce"), patch.object(full, "restart", side_effect=[RuntimeError("failed health"), None]) as restart:
            with self.assertRaisesRegex(RuntimeError, "failed health"):
                self.install()
        self.assertEqual(full.snapshot(self.radio)[1], before)
        self.assertEqual(restart.call_count, 2)
        self.assertFalse(restart.call_args.kwargs["services"])

    def test_corrupt_restore_backup_refused_before_remote_writes(self):
        self.install()
        backup = self.args.backup_dir
        (backup / "originals.tar").write_bytes(b"damaged")
        self.args.restore_backup, self.args.backup_dir = backup, None
        self.radio.commands.clear()
        with self.assertRaises(ValueError):
            self.install()
        self.assertFalse(any(re.match(r"(?:mktemp|rm|cp) ", c) for c in self.radio.commands))

    def test_board_mismatch_refused_before_staging(self):
        (self.root / "proc/cpuinfo").write_text("Hardware : Logitech Baby Board\n")
        with self.assertRaisesRegex(ValueError, "target does not match"):
            self.install()
        self.assertFalse(any("mktemp" in c for c in self.radio.commands))

    def test_full_backup_refuses_symlink_members(self):
        config = self.root / full.CONFIG.lstrip("/")
        config.mkdir(parents=True)
        (config / "link").symlink_to("/untrusted")
        with self.assertRaisesRegex(ValueError, "unsafe backup member"):
            self.install()
        self.assertFalse((self.root / full.APP.lstrip("/")).exists())

    def test_baby_generated_filename_and_radio_requirements(self):
        self.make_package("baby")
        deploy.validate_package(self.package)
        self.make_package("baby", remove={"sbubifs-authorized.ko"})
        with self.assertRaisesRegex(ValueError, "sbubifs-authorized"):
            deploy.validate_package(self.package)

    def test_baby_deployment_verifies_storage_artifacts(self):
        self.make_package("baby")
        self.args.zip_file = self.package
        (self.root / "proc/cpuinfo").write_text("Hardware : Logitech Baby Board\n")
        names, _ = deploy.validate_package(self.package)
        full.deploy(self.radio, self.args, "baby", names, deploy.EXECUTABLES, deploy.atomic_replace)
        self.assertTrue(any("verify-module" in c and "verify-sbdata-image" in c for c in self.radio.commands))

    def test_marker_and_required_binaries_checked(self):
        self.make_package(marker="baby")
        with self.assertRaisesRegex(ValueError, "disagree"):
            deploy.validate_package(self.package)
        self.make_package(remove={"sbbase"})
        with self.assertRaisesRegex(ValueError, "sbbase"):
            deploy.validate_package(self.package)
        self.make_package(extra={"sbubifs-authorized.ko": b"forbidden"})
        with self.assertRaisesRegex(ValueError, "Radio flash"):
            deploy.validate_package(self.package)

    def test_zip_symlinks_and_unsafe_names_rejected(self):
        for name in ("a\nb", "../escape", "file;command"):
            self.make_package(extra={name:b"unsafe"})
            with self.assertRaises(ValueError):
                deploy.validate_package(self.package)
        self.make_package()
        with zipfile.ZipFile(self.package, "a") as archive:
            entry = zipfile.ZipInfo("link")
            entry.external_attr = (stat.S_IFLNK | 0o777) << 16
            archive.writestr(entry, "target")
        with self.assertRaisesRegex(ValueError, "regular files"):
            deploy.validate_package(self.package)

    def test_lua_dependency_closure(self):
        self.make_package(extra={"StandaloneBaseApplet.lua": b'require("applets.StandaloneBase.Missing")'})
        with self.assertRaisesRegex(ValueError, "Lua dependency"):
            deploy.validate_package(self.package)

    def test_outgoing_lms_connection_does_not_block_fresh_install(self):
        (self.root / "proc/net/tcp").write_text("0: 0200000A:AAAA 6800000A:0D9B 02\n")
        # Old kernels may omit the IPv6 proc files altogether.
        (self.root / "proc/net/tcp6").unlink()
        (self.root / "proc/net/udp6").unlink()
        self.install()

    def test_occupied_local_lms_port_blocks_fresh_install(self):
        (self.root / "proc/net/tcp").write_text("0: 00000000:0D9B 00000000:0000 0A\n")
        with self.assertRaisesRegex(RuntimeError, "ports occupied"):
            self.install()
        self.assertFalse(any("mktemp" in c for c in self.radio.commands))

    def test_restore_is_not_blocked_by_stale_base_listener(self):
        self.install()
        self.args.restore_backup,self.args.backup_dir=self.args.backup_dir,None
        (self.root / "proc/net/tcp").write_text("0: 00000000:0D9B 00000000:0000 0A\n")
        self.install()

    def test_jive_identity_without_readlink_command(self):
        binary=self.root / "usr/bin/jive"
        binary.parent.mkdir(parents=True);binary.write_text("fixture")
        link=self.root / "proc/123/exe"
        link.parent.mkdir();link.symlink_to(binary)
        self.assertEqual(full.running_jive(self.radio),"123")
        self.assertFalse(any("readlink" in command for command in self.radio.commands))

    def test_packaging_fab4_without_radio_assets(self):
        fixture = self.root / "packaging-fixture"
        for directory in ("applet", "native/sbwebserver/web", "config"):
            shutil.copytree(ROOT / directory, fixture / directory)
        for name in ("packaging/build-package.sh", "packaging/target-metadata.py", "config.json",
                     "native/svgpngrenderer/THIRD_PARTY.md", "native/sbproxy/cacert.pem",
                     "scripts/storage-setup.sh", "scripts/storage-boot.sh", "scripts/patch-squeezeplay-artwork.sh"):
            target = fixture / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, target)
        (fixture / "scripts/verify-arm.sh").write_text("#!/bin/sh\nexit 0\n")
        binaries = fixture / "build-arm/fab4"
        binaries.mkdir(parents=True)
        with zipfile.ZipFile(self.package) as archive:
            for name in deploy.REQUIRED.intersection(deploy.EXECUTABLES):
                (binaries / name).write_bytes(archive.read(name))
        (binaries / "build-manifest.txt").write_text("offline fixture; not an ARM build")
        output = fixture / "dist"
        value = subprocess.run(["sh", str(fixture / "packaging/build-package.sh"), "fab4"],
            capture_output=True, text=True, env={**os.environ, "SB_PACKAGE_OUTPUT": str(output)}, timeout=20)
        self.assertEqual(value.returncode, 0, value.stderr)
        package = output / "StandaloneBase-0.7.0-fab4.zip"
        deploy.validate_package(package)
        with zipfile.ZipFile(package) as archive:
            self.assertIn("InstallerTransaction.lua", archive.namelist())
            self.assertFalse(deploy.RADIO_STORAGE.intersection(archive.namelist()))
            self.assertNotIn("sb-tinysc-control", archive.namelist())
            self.assertNotIn("LifecycleHeartbeat.lua", archive.namelist())
            self.assertTrue((archive.getinfo("sbbase").external_attr >> 16) & 0o111)

    def test_local_validation_needs_no_ssh_dependency_and_pin_is_checked(self):
        value = subprocess.run(["python3", str(ROOT / "scripts/deploy_dist.py"), str(self.package),
            "root@offline.invalid", "--dry-run", "--sha256", "0" * 64], capture_output=True, text=True)
        self.assertEqual(value.returncode, 2)
        self.assertIn("SHA-256 mismatch", value.stderr)


class HostKeys(unittest.TestCase):
    def test_explicit_known_hosts_loaded_and_unknown_keys_rejected(self):
        client = unittest.mock.Mock()
        paramiko = types.SimpleNamespace(SSHClient=lambda: client, RejectPolicy=lambda:"reject", AutoAddPolicy=lambda:"accept")
        with patch.dict("sys.modules", paramiko=paramiko):
            deploy.Radio("root", "offline.invalid", "unused", 22, False, Path("verified_known_hosts"))
        client.load_system_host_keys.assert_called_once()
        client.load_host_keys.assert_called_once_with("verified_known_hosts")
        client.set_missing_host_key_policy.assert_called_once_with("reject")


class Restart(unittest.TestCase):
    def radio(self, status="0", lose_ack=False):
        commands = []
        def run(command, **kwargs):
            commands.append(command)
            if command.startswith("nohup ") and lose_ack:
                raise RuntimeError("lost acknowledgement")
            if command.startswith("if test -f "):
                return status
            return ""
        return types.SimpleNamespace(run=run, commands=commands)

    def test_missing_runtime_created_and_actual_health_required(self):
        radio = self.radio()
        with patch.object(full, "health", side_effect=[False, True, True]), patch.object(full.time, "sleep"):
            full.restart(radio, "/tmp/standalonebase-deploy.TEST")
        self.assertEqual(radio.commands[0], "mkdir -p /tmp/standalonebase")
        self.assertEqual(sum(c.startswith("nohup ") for c in radio.commands), 1)

    def test_lost_dispatch_acknowledgement_does_not_repeat_restart(self):
        radio = self.radio(lose_ack=True)
        with patch.object(full, "health", return_value=True), patch.object(full.time, "sleep"):
            full.restart(radio, "/tmp/standalonebase-deploy.TEST")
        self.assertEqual(sum(c.startswith("nohup ") for c in radio.commands), 1)

    def test_failed_restart_never_reported_as_success(self):
        radio = self.radio(status="1")
        with patch.object(full.time, "monotonic", side_effect=range(10)), patch.object(full.time, "sleep"):
            with self.assertRaisesRegex(RuntimeError, "did not become healthy"):
                full.restart(radio, "/tmp/standalonebase-deploy.TEST", timeout=3)

    def test_alive_jive_required_for_full_no_restart(self):
        with patch.object(full, "running_jive", return_value="123"):
            with self.assertRaisesRegex(RuntimeError, "already stopped"):
                full.quiesce(self.radio(), True)


if __name__ == "__main__":
    unittest.main()
