# Deployment

Build all ARM binaries, run host and QEMU checks, then create the ZIP. Publish neither the ZIP nor `extensions.xml` automatically. Install through the existing remote Applet Installer only after backing up `/mnt/storage` and confirming serial/SSH recovery access.

Installation copies the applet to `/usr/share/jive/applets/StandaloneBase`. On initialization it creates `/mnt/storage/standalonebase` and `/tmp/standalonebase`, starts the three services, migrates the configured bootstrap endpoint to the local service, and reports observed process state in **Standalone Base**.

The package build embeds the tracked root `config.json`, which is the public
applet catalog published on GitHub's `master` branch. It contains public ZIP
download URLs, versions and checksums, plus device-local server defaults;
it must not contain SSH credentials, hosting paths or container settings.
On first boot the packaged
catalog is copied to `/mnt/storage/standalonebase/config.json`; `sbbase` reads
that file and returns its entries for the Applet Installer `jiveapplets`
request. The new [catalog synchronizer](APPLET_CATALOG_SYNC.md) checks GitHub
through sbproxy at startup and every six hours, merges newer applet releases
without replacing local settings, and notifies sbbase to reload. Existing
installations need the new webserver deployed before this automatic refresh
is available; editing GitHub alone cannot update older code.

Update the tracked `config.json` when releasing applets. A private alternative
may remain under `.local/`; select it explicitly with PowerShell `-ConfigPath`
or shell `SB_PACKAGE_CONFIG`. Private deployment configuration remains ignored.
The remote bootstrap catalog remains Base-only; the embedded local catalog
contains Standalone Base, Standalone Radio, Spotify Connect, and Qobuz Connect.
After loading the refreshed catalog, the local Applet Installer can offer Base
updates without switching the selected LMS back to the bootstrap server. The
standard installer performs its normal reboot after installation. This catalog
entry does not add a new self-install mechanism. On installations with catalog
synchronization, the refreshed metadata is merged into persistent configuration
automatically; the user still chooses whether to install an update.

For a Base release, build and publish the ZIP first, then update the public
Base entry to its final version, URL and SHA-1. Do not repack that same ZIP to
embed its own final checksum: that would change the ZIP and invalidate the
checksum. Its packaged catalog may refer to the preceding Base release;
the refreshed public catalog advertises the new release.

On initialization, the applet identifies the bootstrap service by its stable UUID or name and migrates its configured endpoint to `127.0.0.1`. It also replaces the bootstrap server UUID and name with the Standalone Base identity. Before changing a file, it preserves its original contents once in a sibling `.pre-standalonebase` backup. The migration is idempotent and does not modify unrelated configured servers.

SqueezePlay 9.x loads applet settings before third-party applets initialize and can otherwise save the stale bootstrap address over the migrated file. Standalone Base therefore also migrates the live `ChooseMusicSource` and `SlimDiscovery` settings, updates the active discovery poll list, and waits for the correctly identified loopback server before switching a player that is still attached to the bootstrap server. This compatibility path never switches a player away from an unrelated LMS selection.

StandaloneBase also runs `patch-squeezeplay-artwork.sh` against the active
`/usr/share/jive/jive/slim/SlimServer.lua`. It first treats explicit native
loopback support or complete removal of `/public/imageproxy` as **not needed**.
It patches only when the old `jnt:getSNHostname()` image-proxy expression and
both expected private-address anchors occur exactly once. It then saves the
original once as `SlimServer.lua.pre-standalonebase` and adds only direct-fetch
exceptions for `127.0.0.1` and `localhost`. Alternative or ambiguous proxy
implementations are left untouched. The applet reports patch failures through
the `StandaloneBase` logger in `/var/log/messages`. A newly
applied patch requires SqueezePlay to restart because the Lua module is loaded
before the applet initializes.

The native services use bounded syslog diagnostics; see
[service logging](SERVICE_LOGGING.md). They no longer append per-service files
under `/tmp/standalonebase`. Detailed HTTP tracing is opt-in and rate-limited;
image-worker and renderer traces are disabled.
## Deploying a release ZIP over SSH

Full deployment supports both Baby (Radio) and Fab4 (Touch). From the repository
root on Windows, after independently verifying the device host key:

```powershell
.\deploy_dist.cmd .\dist\StandaloneBase-0.7.0-fab4.zip root@TOUCH_IP --known-hosts ..\known_hosts --backup-dir .local\touch-before-install
```

Use the Baby ZIP for a Radio. Both explicit `-baby`/`-fab4` names and the legacy
unsuffixed Baby name are accepted. The ZIP must be in a `dist` directory.
`--dry-run` validates locally without SSH dependencies, authentication or device
changes. Optional `--sha256 <64-hex-digit-digest>` pins the reviewed archive.
Paramiko is required only for SSH operations (`python -m pip install paramiko`).

Full validation checks the target marker against the filename, required runtime
files, internal Lua dependencies, basic ARM ELF identity, flat regular entries,
size limits and CRCs. On connection the installer matches the exact hardware
board before staging. Only Baby verifies the authorized storage module and empty
UBIFS image; Fab4 packages must omit both. Packaging Fab4 does not need those
Radio assets. No deployment initializes Extended Storage.

Unknown SSH host keys remain rejected by default. `--known-hosts` loads an
additional verified OpenSSH host-key file; the default known-hosts file is still
loaded. `--accept-new-host-key` explicitly trusts an unknown key for that run.
Passwords may be supplied through `SB_DEVICE_PASSWORD` instead of an argument.

Full deployment requires a **new local `--backup-dir`**. It stages and verifies
the upload, stops Jive through the firmware's `stopwdog` lifecycle and stops only
verified Base service PIDs, then saves a checked local archive before replacing
persistent files. The backup covers the entire Base applet and configuration
trees, the companion StandaloneRadio applet tree, Jive settings, and both artwork
firmware files and their patch backups.
It contains private device settings; keep it locally and protect it accordingly.
Symlinks, special files, unexpected ownership and oversized backups are refused.
Experimental TinySC arbitration is outside this deployment path and is refused.

Installation uses only the merged `/usr/share/jive/applets/StandaloneBase` path.
It preserves an existing `/mnt/storage/standalonebase/config.json` byte for byte;
packaged defaults are copied there only on first installation. Uploaded and
installed bytes are checked. Per-file writes are staged and renamed without
replaying mutations after a lost acknowledgement.

The installer creates the restart log directory before dispatch, observes the
restart's completion status, and waits for a live Jive process, all three Base
service processes and their expected TCP listeners. It reports success only
after two consecutive healthy observations. A caught installation/health failure
restores the verified backup and restarts the original Jive environment. If
recovery cannot be completed, the error names both the local backup and retained
remote staging directory. A cable/power loss still requires explicit recovery;
this is not an on-device power-failure transaction journal.

The stock 7.8.0 Touch omits `readlink` and its `touch` command rejects the
advertised `-d` option. Process identity is checked through `/proc` executable
symlinks using `ls`/`sed`. Recovery replays saved directory-only tar headers
after file extraction to restore second-resolution directory timestamps on the
old BusyBox tar. Full restoration and subsequent Jive restart were physically
verified during the local Touch trial.

Full `--no-restart` requires Jive to be **already stopped**. It stops remaining
Base services and performs file installation without starting Jive. This avoids
live settings writes and mixed native/Lua revisions. It still patches firmware;
it does not select applet-only mode.

To restore the full backup, use the same target and a valid target-matching ZIP:

```powershell
.\deploy_dist.cmd .\dist\StandaloneBase-0.7.0-fab4.zip root@TOUCH_IP --known-hosts ..\known_hosts --restore-backup .local\touch-before-install
```

The backup is checked against the host, SSH port, platform, fixed path set and
recorded hashes before remote changes. Full restore replaces the backed-up
paths, including removing files created by the installation; it intentionally
restores the saved configuration/settings, so later changes in those trees are
replaced too. Keep the SSH/serial recovery path available. Physical installation,
watchdog behavior and reboot persistence still need validation on each firmware.

## Restricted applet-only deployment

`--applet-only --no-restart --backup-dir <new-directory>` copies the qualified
Lua/data files actually present in a Fab4 package. New modules absent from an
older release are not blindly required; all literal internal dependencies must
still be present. This mode requires an existing idle Base installation and
trusted SSH. It preserves native binaries, configuration, web assets and firmware
hooks, verifies original/installed bytes, and restores originals on copy failure.
It does not reload the applet or restart services.

Restore it with the same target and `--applet-only --no-restart --restore-backup
<directory>`. Unknown current applet revisions are refused. Disk rollback does
not replace Lua modules already loaded by Jive.

## Stock Applet Installer adapter

Packages built from this source include `InstallerTransaction.lua`. Once Base
loads its compatibility adapter, the stock action's initial removal is deferred.
Each package is downloaded once to a separate staging directory, hashing the
same raw bytes that feed ZIP extraction. Missing/mismatched SHA-1, download or
extraction failure and a 60-second timeout leave the original applets in place;
failed transactions neither record new versions nor call the completion reboot.

All requested replacements are verified before directory replacement begins.
Original directories are retained until all renames succeed and restored if a
rename fails. A pending `.standalonebase-install` directory is preserved/refused
for explicit recovery rather than silently overwritten after interruption.
Checksums still rely on trusted catalog metadata; this does not authenticate an
untrusted catalog. The adapter cannot protect Base's own initial stock-route
installation before Base is loaded, and an older published ZIP does not acquire
these changes automatically. Build a new package to include the adapter fixes.
