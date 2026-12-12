# Ignition migration assessment

## Plan (2026-12-12)

Goal: friends can install Standable on Linux. v1 (0.1.0) packages the working UDP bridge:
path detection for any Steam library/Proton, portable zig-built binaries, installer,
`doctor.sh`, release archive. v2 swaps the transport for Ignition once the separate-prefix
test below passes; the installer/doctor front end stays.

Re-checked against Ignition `1d455c7b` (2026-11-24): no Standable-relevant changes.
`ignition.json` `wine_cmd` allows a custom launcher, but `HmdDriverFactory` blocks on the
first RPC, so the server cannot simply wait for Standable's GUI. Approach for v2: a Windows
loader DLL as Ignition's `driver_dll` that returns a provider immediately and loads
`driver_standable.dll` once the GUI is running, plus a small native driver for linked-tracker
hiding (Standable's pose hook only sees Ignition's proxy host, not other drivers' poses).
Open question to test first: does the driver pass entitlement and reach the GUI when
running in a separate Proton prefix?

Reviewed against BnuuySolutions/Ignition main at commit
`afd396f32890cb3c4939289f65d9d4df6e880d78` (2026-09-12).

## Recommendation

Use Ignition as the eventual transport/runtime instead of continuing to expand the custom
UDP bridge. Keep the current bridge as the working reference until a side-by-side Ignition
prototype passes Standable calibration and controller hotplug tests.

Ignition already proxies the OpenVR surfaces that Standable needs: server-driver host,
tracked devices, properties, settings, resources, driver input, raw poses, and the real
SteamVR event stream. It also uses shared-memory RPC rather than fixed-size UDP snapshots.
That removes most of the index, event, property, and ABI emulation maintained here.

## Standable-specific gaps

Stock Ignition is not yet a drop-in replacement:

1. `driver_standable.dll` imports `steam_api64.dll`, but Standable does not place that DLL
   beside the driver. The current host explicitly adds a locally installed compatible
   Steamworks directory to the Windows DLL search path. Ignition needs an equivalent
   configurable DLL search directory or a Standable launch wrapper.
2. The driver must initialize Steamworks as app 2370570 for its entitlement check. Starting
   that process before the real Standable GUI can interfere with launching the GUI. The
   current bridge waits until Steam has started the GUI; Ignition currently starts its
   Windows server synchronously when SteamVR loads the shim.
3. Standable reads a Windows SteamVR chaperone path directly. The current installer provides
   a snapshot in the Proton prefix; an Ignition setup still needs that compatibility file.
4. Tracker-role defaults and the GUI's cosmetic Windows SteamVR path check remain
   Standable-specific policy outside Ignition's generic RPC transport.

## Prototype acceptance tests

- GUI launches reliably after SteamVR, including repeated sessions.
- Driver entitlement succeeds without redistributing Steamworks binaries.
- Index/Quest controllers powered on after driver initialization appear in Standable.
- Quest controller-to-hand and hand-to-controller transitions are reflected without a
  driver or SteamVR restart.
- T-pose calibration works before and after each transition.
- Virtual trackers never become eligible as their own physical link targets.
- Tracker roles, dynamic render models, floor/chaperone alignment, and enabled/disabled
  state match the current bridge.
