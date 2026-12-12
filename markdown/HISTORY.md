# Bridge development history and design notes

This was the project README until v0.1.0 (2026-12-12). Its "Build and install" section
describes the old layout; current instructions are in `../README.md`.

Experimental compatibility bridge for the Windows-only SteamVR driver bundled with
Standable: Full Body Estimation.

The original driver and estimator run under Standable's Proton prefix. A small native
OpenVR driver forwards HMD/controller poses to that host over localhost UDP and forwards
the eight estimated tracker poses back to native SteamVR. SteamVR itself is not patched.

## Current status

- The proprietary v3.0.4 driver initializes successfully under Proton.
- Steam authentication succeeds with a current Steamworks redistributable.
- All eight trackers activate; enabled trackers emit valid, moving poses in native SteamVR.
- The Linux-to-Windows-to-Linux UDP protocol passes a standalone loopback smoke test.
- Native device metadata is mirrored into the Windows driver, so controller discovery does
  not depend on fixed SteamVR device indices.
- The Windows driver waits for a complete native device snapshot before initialization and
  receives activation/deactivation events afterward. Controllers may therefore be powered
  on later, and runtime hand/controller transitions do not depend on startup timing.
- The estimator host is auto-started only after Steam has begun launching Standable's GUI,
  avoiding competition between two Steamworks processes using app ID 2370570.
- Native proxy outputs are excluded from that input feed so Standable cannot link a virtual
  tracker back to itself during calibration.
- Tracker property writes are mirrored back into native SteamVR. This preserves Standable's
  dynamic custom render models and its original input-profile/device metadata.
- Known Standable serials are assigned their matching SteamVR full-body roles (waist, chest,
  elbows, knees, and feet) because Standable's Proton GUI cannot restore roles through its
  Windows-only SteamVR client path.

## Restarting Standable without restarting SteamVR (2026-10-22)

`./scripts/restart-standable.sh` closes Standable, makes sure the estimator host is gone,
and starts Standable again through Steam. Closing and reopening Standable by hand works too.

Live-verified on 2026-10-22 with SteamVR running: the script closed the GUI in under 2 s,
the launcher stopped the host, and a relaunched host reconnected with the enabled proxies
tracking again. The 3 s / 5 s relaunch timing is installed but was not yet loaded in that
session (it used 10 s), so the next SteamVR session should recover faster.

Findings behind the design:

- `steam://stop/2370570` does not close the Proton GUI. The script runs `taskkill` in
  Standable's prefix (normal close, then `/F`, then a Linux signal).
- Steam's reaper/Proton wrappers outlive the GUI until the prefix's wineserver exits, and
  the host shares that wineserver. The launcher therefore stops the host when the Windows
  GUI process (`X:\...\Standable.exe`) disappears, matched exactly, not by any process
  mentioning `Standable.exe`.
- Proton starts the GUI with `waitforexitandrun`, which waits for that wineserver first.
  Starting the host as soon as Steam's wrappers appear deadlocks the GUI launch, so the
  launcher waits for the Windows GUI process itself.
- Proton runs the host under `start.exe`; the launcher stops `standable-host.exe` by name.
- The native driver relaunches the launcher after 3 s of host silence, retrying every 5 s;
  retries while a launcher holds the lock are silent no-ops.

## Linked-tracker hiding and host supervision (2026-10-22)

Source finding: Standable's Windows driver uses MinHook on
`IVRServerDriverHost::TrackedDevicePoseUpdated` (versions 005/006) to hide physical
trackers it has linked to a proxy (`Use Proxy Trackers`). Under this bridge the hook only
reaches the Proton host's stand-in server, so real trackers stayed visible next to their
proxies and VRChat could bind both to one bone.

- The host replays every physical device's pose through the hooked function each frame
  and reports devices that do not come back connected and valid (protocol v2,
  `kHiddenDevices`). That packet doubles as the host heartbeat.
- The native driver patches the same vtable slot in the real vrserver and reports hidden
  generic trackers as disconnected. It never hides the HMD, controllers, or its own
  proxies. Standable keeps receiving the hidden trackers' captured original poses.
- After 1 s without host traffic, all proxies report disconnected rather than freezing,
  and every hidden tracker is restored. After 3 s of silence the driver relaunches the
  host launcher, retrying every 5 s. The host itself exits after 15 s without native traffic.
- `launcher.log` records the host's exit status. Relaunches do not stack lifecycle
  watchers.

Offline-tested: vtable patch/restore on read-only memory, masking, and pose conversion
round trip. Live behavior (hook installation inside the host, what Standable's detour
does to replayed poses, and whether vrserver shares one host vtable across drivers) is
not yet verified; check `vrserver.txt` for `Pose hook observed`, `Hiding linked tracker`,
and the `hide:` lines in `/tmp/standable-probe-win.log`.
Pre-change sources and binaries: `~/.local/state/standable-linux/backup-20261022/`.

## SteamVR runtime startup repair (2026-10-03)

Live inspection found the native bridge loaded but no estimator host listening on
UDP 29761. SteamVR's pressure-vessel `/usr` lacks `pgrep`, so the old automatic
launcher exited during its GUI/process checks before starting Proton. The launcher
now uses `steam-runtime-launch-client --alongside-steam` to run itself on the host
before those checks. Both the source and installed script were updated; no driver
binary or proprietary DLL was changed.

Validation: a separate mount namespace using the running SteamVR runtime's `/usr`
exercised the escape path and started the host with both controllers connected.
Native OpenVR then reported valid poses for the enabled Standable trackers.
A complete SteamVR restart has not yet been tested. Launcher diagnostics now go to
`~/.local/state/standable-linux/launcher.log`; estimator output remains in `host.log`.
Original launchers are saved in `~/.local/state/vr-startup-backup-20261003/`.

## Build and install

```sh
./scripts/build.sh
./scripts/install.sh
```

Installation adds `bin/linux64/driver_standable.so`, `bin/linux64/run-host.sh`, and
`bin/linux64/standable-host.exe` beneath the existing Standable Steam installation plus
a chaperone-file snapshot inside Standable's Proton prefix. It reuses Standable's
existing registered driver manifest.
After restarting SteamVR, the Proton estimator host is launched automatically
alongside SteamVR by the bridge driver. Launch Standable normally from Steam.
You can still run the host manually with:

```sh
./scripts/run-host.sh
```

The host exits automatically if it has received native bridge traffic and that traffic
then stops for fifteen seconds. For automatic launches, the launcher also asks Steam to stop
Standable's GUI when `vrserver` exits. `Ctrl+C` stops a manually launched host. Logs are
written under `${XDG_STATE_HOME:-~/.local/state}/standable-linux/` and
`/tmp/standable-probe-win.log`.

To inspect current poses, orientation matrices, and model/profile properties:

```sh
./build/native/standable-list-devices
```

To remove the installed bridge files:

```sh
./scripts/uninstall.sh
```

## Notes

This does not redistribute Standable or Steamworks binaries. The launcher finds a
compatible `steam_api64.dll` from locally installed Steam games; this is temporary
prototype plumbing and should be replaced with a cleaner Steamworks-loading path.

Standable's GUI currently reports that SteamVR is disconnected and may show its driver
path warning on each launch. Those checks expect a full Windows SteamVR installation;
Proton exposes native SteamVR through the smaller `C:\vrclient` bridge instead. They are
cosmetic with this bridge: live tracker validity and movement are verified through the
native OpenVR API. Dismiss the path warning rather than repeatedly reinstalling the
driver.
