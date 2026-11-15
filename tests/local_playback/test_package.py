"""Source-bearing, synthetic package fixtures; no ARM payload/deployment claim."""
import importlib.util
from pathlib import Path
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("deploy_local_playback", ROOT / "scripts/deploy_dist.py")
deploy = importlib.util.module_from_spec(spec)
spec.loader.exec_module(deploy)

assert "LocalPlaybackBridge.lua" in deploy.APPLET_FILES
builder = (ROOT / "packaging/build-package.sh").read_text()
assert '"$root/applet/LocalPlaybackBridge.lua" "$stage/"' in builder
# PowerShell delegates all module selection to the Unix package builder.
assert "packaging/build-package.sh" in (ROOT / "packaging/build-package.ps1").read_text()

with tempfile.TemporaryDirectory(prefix="sb-local-playback-package-") as directory:
    dist = Path(directory) / "dist"
    dist.mkdir()
    path = dist / "StandaloneBase-0.7.0-fab4.zip"
    files = {}
    for name in deploy.APPLET_FILES:
        source = ROOT / "applet" / name
        files[name] = source.read_bytes() if source.exists() else b"fab4\n"
    for name in deploy.REQUIRED:
        if name not in files:
            if name in deploy.EXECUTABLES and not name.endswith(".sh"):
                data = bytearray(52); data[:6] = b"\x7fELF\x01\x01"; data[18:20] = b"\x28\x00"
                files[name] = bytes(data)
            else:
                files[name] = b"{}" if name.endswith(".json") else b"fixture"

    def write(selected):
        with zipfile.ZipFile(path, "w") as archive:
            for name, value in selected.items():
                archive.writestr(name, value)

    write(files)
    assert "LocalPlaybackBridge.lua" in deploy.validate_package(path)[0]
    assert "LocalPlaybackBridge.lua" in deploy.validate_package(path, applet_only=True)[0]
    write({name: data for name, data in files.items() if name != "LocalPlaybackBridge.lua"})
    for applet_only in (False, True):
        try:
            deploy.validate_package(path, applet_only=applet_only)
        except ValueError as error:
            assert "LocalPlaybackBridge.lua" in str(error)
        else:
            raise AssertionError("missing playback bridge was accepted")
print("local-playback-package: module inclusion, both builder paths, full/applet validation and missing-module rejection passed")
