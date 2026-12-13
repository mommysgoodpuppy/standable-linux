# Standable on Linux

Runs [Standable: Full Body Estimation](https://store.steampowered.com/app/2370570/) with
native Linux SteamVR. Standable's Windows-only tracking engine runs under Proton, and a
small native SteamVR driver passes its eight estimated trackers (hips, chest, elbows,
knees, feet) into SteamVR, so VRChat and other games see them like real trackers.

You need your own copy of Standable on Steam. Nothing from Standable or Valve is
included in this download.

> **Status: early, friends-and-testers release.** It is used daily on one Lighthouse setup
> (Index controllers, CachyOS, AMD GPU). Other headsets and distros should work but are
> untested. Please report what happens on yours.

## Requirements

- Steam (the normal, non-Flatpak install is what's tested) with **SteamVR** and
  **Standable: Full Body Estimation** installed.
- **Proton** for Standable. Steam picks it automatically for Windows games when Steam
  Play is enabled; Proton Experimental is what's tested.
- A **Steamworks library (`steam_api64.dll`) from any other recent Steam game**. Standable's
  driver needs one but does not ship it. The installer finds one in your installed games
  on its own. If it can't, install any free game that has one (Resonite works), or point the
  installer at a copy with `--steam-api`.

## Install

1. In Steam, launch Standable once, then close it. That creates its Proton prefix.
2. Make sure you have done SteamVR Room Setup at least once.
3. Close SteamVR.
4. Install it, either from the release download or by building it yourself.

   **Release download** (prebuilt, no compiler needed):

   ```sh
   tar xzf standable-linux-*.tar.gz
   cd standable-linux-*/
   ./scripts/install.sh
   ```

   **Build from source** (if you'd rather not run prebuilt binaries). The only thing you
   need is [zig](https://ziglang.org/download/): your distro's package (`pacman -S zig`
   on Arch) or the official download. Versions 0.15 to 0.17 build it; releases are built
   with 0.16. A git checkout has no prebuilt files, so the installer compiles both parts
   itself first:

   ```sh
   git clone https://github.com/mommysgoodpuppy/standable-linux
   cd standable-linux
   git checkout v0.1.3          # or stay on main for the latest
   ./scripts/install.sh
   ```

   Release downloads from v0.1.3 on are built by GitHub Actions from this repo's
   source, not on anyone's PC. To check that a download really came from that build,
   run this with the [GitHub CLI](https://cli.github.com/):

   ```sh
   gh attestation verify standable-linux-*.tar.gz --repo mommysgoodpuppy/standable-linux
   ```

5. Start SteamVR, then launch Standable from Steam as usual. The tracking engine starts by
   itself a few seconds after the Standable window opens.

Two things in Standable's window look like errors but are expected on Linux:

- **"The SteamVR driver path is missing or incorrect!"** pops up each time Standable
  starts. Click **Ignore**, not **Fix It!**. Standable runs under Proton and can't see
  that the bridge registered its driver with your Linux SteamVR, so it thinks the
  driver is missing. Nothing needs fixing.
- The status says SteamVR is **disconnected**. Tracking still works.

Calibrate and use it normally.

Re-run `./scripts/install.sh` after you redo SteamVR Room Setup, so Standable's floor
height stays right.

## Everyday use

- **Restart Standable without restarting SteamVR:** close Standable and open it again from
  Steam. The trackers drop out for a few seconds and come back. The installed
  `restart-standable.sh` in Standable's `bin/linux64` folder does the same in one step.
- **Linked trackers:** with Standable's *Use Proxy Trackers*, real trackers it has linked
  are hidden from games, like on Windows.

## Troubleshooting

Run the health check and look for `[FAIL]` or `[warn]` lines:

```sh
./scripts/doctor.sh
```

When asking for help, paste its output. It hides your Steam ID, but it does show folder
paths, which include your Linux user name.

Logs are in `~/.local/state/standable-linux/`: `launcher.log` (startup decisions) and
`host.log` (the Windows tracking engine). SteamVR's own log is
`~/.local/share/Steam/logs/vrserver.txt`; the driver's lines start with `standable:`.

| Problem | Try |
| --- | --- |
| Installer: no compatible `steam_api64.dll` | Install a recent free Steam game, or use `--steam-api /path/to/steam_api64.dll`. VRChat's copy is too old. |
| Installer: no Proton prefix | Launch Standable once from Steam and close it. |
| Trackers never appear | Is the Standable window open? The engine waits for it. Check `launcher.log`. |
| Trackers freeze or vanish mid-session | The engine stopped. Trackers should disconnect within a second and the engine restart by itself; if it doesn't, restart Standable. |
| Floor is too high or low | Re-run `install.sh` after Room Setup. |

Steam installed as Flatpak or Snap is detected but untested.

## Uninstall

Close SteamVR, then run `./scripts/uninstall.sh`. Standable itself is not touched.

## How it works

- `driver_standable.so` is a native SteamVR driver. It sends your headset and controller
  poses and device details to the Windows engine over localhost UDP, and puts the
  returned tracker poses into SteamVR.
- `standable-host.exe` runs inside Standable's Proton prefix. It loads Standable's own
  Windows driver (`driver_standable.dll`) and emulates the parts of SteamVR it talks to.
- `run-host.sh` starts the engine once the Standable window is running (starting it
  earlier deadlocks Proton) and stops it when Standable closes.

Nothing in SteamVR or Standable is patched on disk. Design details and history are in
[`markdown/HISTORY.md`](markdown/HISTORY.md); the planned move to
[Ignition](https://github.com/BnuuySolutions/Ignition) is in
[`markdown/IGNITION.md`](markdown/IGNITION.md).

## Building from source

Needs [zig](https://ziglang.org/) (0.15 to 0.17 build it; releases use 0.16); nothing
else. Everything is compiled from the sources in this repo plus Valve's OpenVR headers in
`third_party/openvr`.

```sh
./scripts/build.sh      # build/release/driver_standable.so and standable-host.exe
./scripts/install.sh    # builds first if needed
./scripts/package.sh    # dist/standable-linux-<version>.tar.gz for sharing
```

`./scripts/build.sh --tools` also builds `standable-list-devices`, a native OpenVR
device inspector (needs cmake, ninja and the system OpenVR library). `run-host.sh
--dry-run` prints the paths the launcher would use.

## License

MIT; see [`LICENSE`](LICENSE). `third_party/openvr/openvr_driver.h` is Valve's OpenVR
header under its BSD-3-Clause license. Standable and Steamworks are not part of this
project and are not redistributed.
