# Local playback host checks

Milestone 2's native API and asynchronous bridge are integrated. See
[the protocol contract](../../docs/LOCAL_PLAYBACK.md).

Run on Linux/WSL:

```sh
cmake -S . -B build-local-playback-host -DBUILD_SBPROXY=OFF -DCMAKE_BUILD_TYPE=Debug
cmake --build build-local-playback-host --target test_local_playback test_local_playback_http_clock sbwebserver sbwebserver_catalog_test backup_rename_fault -j2
ctest --test-dir build-local-playback-host -R 'local_playback|web_access_pairing|remote_http|radio_management_http|configuration_backup|firmware_bridge_lua|firmware_physical_input|alarm_playback_lua|applet_only_deployment|full_package_deployment' --output-on-failure
```

- `test_sessions.c`: real engine with deterministic timestamps; validation,
  principal isolation, deduplication, revisions, ownership, replacement,
  terminal states, queue/history bounds, startup/lease expiry and markers.
- `test_http_clock.c`: actual HTTP boundary/engine with an advancing clock;
  startup, lease and maintenance terminal records survive the transaction.
- `test_http.py`: real host server, browser PIN API fixture pairing, public and
  internal authorization, header/body limits, Unicode, controls/events,
  preemption, real-time 20/30-second deadlines, cleanup and process restart.
- `test_bridge.lua`: real asynchronous bridge with transport/service fixtures;
  body sources, duplicate delivery, late/end-of-body callbacks, idle isolation,
  boot/service restart, old Stop, progress pacing, timeouts, tick rollover,
  FLAC metadata and natural completion.
  Regression cases include stock RequestHttp's body-less 409 errors, lost
  acknowledgement resynchronization, cancelled batches, terminal control races
  and fair scheduling when both GET and POST responses take a second. When the
  sibling Radio repository is present, `local_playback_radio_contract` also
  exercises the real Radio adapter's completion/heartbeat race.
- `test_maintenance.py`: real firmware/restore locks and internal Stop cleanup
  under readonly management. Firmware identity/stage uses existing host-only
  catalog-test hooks; no updater is invoked.
- `test_package.py`: source-bearing synthetic ZIPs check both builder paths,
  full/applet-only validation and missing-module rejection. Synthetic ELF
  headers are validator fixtures, not native build/deployment candidates.
  PowerShell delegates module selection to the shell builder.

Tests use no Touch, device credentials, real audio or external service. HTTP
fixtures select a host interface using route selection without sending a
packet, then connect only to that host. They run serially because the production
marker lives under `/tmp/standalonebase`. Hardware qualification is milestone 4.
