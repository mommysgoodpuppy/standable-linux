# AGENTS.md

Linux compatibility bridge that runs the Windows-only Standable: Full Body Estimation SteamVR
driver under Proton and feeds its trackers into native SteamVR.

- `README.md`: how the bridge works, current status, build/install/uninstall. Read it first.
- `markdown/`: plans, work in progress and notes that should outlast a session. Start with
  `markdown/IGNITION.md` (planned move to Ignition and packaging for other users). Keep project
  memory here, not in a harness's own memory system.
- Use `_scratch/` for agent scratch files, experiments and local test artifacts. It is ignored by
  Git. Do not use `tmp/` or other project folders for this.
- `native/`: native Linux SteamVR driver (`driver_standable.so`). `probe/`: Windows estimator host
  (`standable-host.exe`, built with zig as a cross-compiler). `include/bridge_protocol.hpp`: UDP
  protocol shared by both sides. `tools/`: native OpenVR device inspector. `scripts/`: build,
  install, launch and restart helpers.
- Build: `./scripts/build.sh` (needs cmake, ninja, zig, OpenVR headers/library). Install:
  `./scripts/install.sh`. Output goes to `build/`, which is ignored.
- Never commit or redistribute Standable binaries, Steamworks binaries (`steam_api64.dll`),
  account IDs, hardware serials or calibration data.
- Installing touches the live Standable Steam install and its Proton prefix; do it with SteamVR
  stopped unless the user says otherwise. Runtime logs live in
  `${XDG_STATE_HOME:-~/.local/state}/standable-linux/` and `/tmp/standable-probe-win.log`.

## Related projects

- `../vrlinux`: hub documentation for the whole VR setup (`STATUS.md`, `TRACKING.md`). Update it
  after substantive changes here.
- Upstream Ignition (BnuuySolutions/Ignition, MIT): planned replacement for the UDP transport.

## Git

Manage git however you see fit. Primary is `main`.

- Commit as the configured git identity. No `Co-Authored-By` or other co-author trailers.
- Never push, open PRs or issues, or publish anything to external sites unless asked for that
  specific action.
- End every agent-made commit message with:

  ```
  Agent: <harness> <version>; model <exact model id>; thread <harness thread/session id>
  ```
