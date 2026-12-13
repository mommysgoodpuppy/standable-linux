#!/usr/bin/env bash
# Installs the Standable Linux bridge into the Steam copy of Standable.
#
# Works from a release archive (prebuilt files in prebuilt/) or from a source checkout
# (builds into build/ when needed). Run with SteamVR closed.
set -euo pipefail

usage() {
  cat <<'EOF'
Usage: install.sh [--steam-api PATH] [--force]

  --steam-api PATH  steam_api64.dll to use, if none is found automatically
  --force           install even while SteamVR is running

Paths can also be overridden with STEAM_ROOT, STANDABLE_DIR, STANDABLE_PREFIX,
STEAMVR_DIR and PROTON_ROOT.
EOF
}

force=0
while (($#)); do
  case $1 in
    --steam-api) STEAM_API_DLL=$(realpath -- "${2:?--steam-api needs a path}"); export STEAM_API_DLL; shift 2 ;;
    --force) force=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) printf 'Unknown option: %s\n\n' "$1" >&2; usage >&2; exit 2 ;;
  esac
done

project_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
# shellcheck source=steam-paths.sh
source "$project_dir/scripts/steam-paths.sh"

fail() { printf 'Error: %s\n' "$*" >&2; exit 1; }
ok() { printf '  ok  %s\n' "$*"; }

if pgrep -x vrserver >/dev/null && ((!force)); then
  fail 'SteamVR is running. Close it first (or pass --force).'
fi

printf 'Looking for Steam, Standable and Proton...\n'
steam_root=$(sp_steam_root) || fail 'Steam not found. Set STEAM_ROOT to the folder containing steamapps/.'
ok "Steam: $steam_root"
standable_dir=$(sp_standable_dir) || fail 'Standable: Full Body Estimation is not installed in Steam.'
[[ -f "$standable_dir/bin/win64/driver_standable.dll" ]] ||
  fail "Standable's Windows driver is missing from $standable_dir. Verify the game files in Steam."
ok "Standable: $standable_dir"
steamvr_dir=$(sp_steamvr_dir) || fail 'SteamVR is not installed in Steam.'
ok "SteamVR: $steamvr_dir"
prefix_dir=$(sp_prefix) ||
  fail 'Standable has no Proton prefix yet. Launch Standable once from Steam, close it, then re-run this.'
ok "Proton prefix: $prefix_dir"
proton_root=$(sp_proton_root) || fail 'No Proton found. Install "Proton Experimental" from Steam.'
ok "Proton: $proton_root"
steam_api=$(sp_find_steam_api) || {
  if [[ -n "${STEAM_API_DLL:-}" ]]; then
    fail "$STEAM_API_DLL is not a compatible steam_api64.dll (too old or not Steamworks)."
  fi
  cat >&2 <<'EOF'
Error: no compatible steam_api64.dll was found in your installed Steam games.

Standable's driver needs Valve's Steamworks library, which it does not ship. Most
recent Steam games include a usable copy; installing a free one such as Resonite
is enough. Then re-run this script, or point at a copy directly:

  ./scripts/install.sh --steam-api /path/to/steam_api64.dll
EOF
  exit 1
}
ok "Steamworks library: $steam_api"

if [[ -f "$project_dir/prebuilt/driver_standable.so" ]]; then
  bin_dir="$project_dir/prebuilt"
else
  bin_dir="$project_dir/build/release"
  if [[ ! -f "$bin_dir/driver_standable.so" || ! -f "$bin_dir/standable-host.exe" ]]; then
    printf 'Building from source...\n'
    "$project_dir/scripts/build.sh"
  fi
fi
for file in driver_standable.so standable-host.exe; do
  [[ -f "$bin_dir/$file" ]] || fail "Missing $bin_dir/$file."
done

target="$standable_dir/bin/linux64"
printf 'Installing into %s\n' "$target"
install -Dm755 "$bin_dir/driver_standable.so" "$target/driver_standable.so"
install -Dm644 "$bin_dir/standable-host.exe" "$target/standable-host.exe"
install -Dm755 "$project_dir/scripts/run-host.sh" "$target/run-host.sh"
install -Dm644 "$project_dir/scripts/steam-paths.sh" "$target/steam-paths.sh"
install -Dm755 "$project_dir/scripts/restart-standable.sh" "$target/restart-standable.sh"

# run-host.sh reads this. Proton is detected again on every launch because Steam may
# move Standable to another Proton build; the value here is only a fallback.
{
  printf '# Written by install.sh on %(%F)T. Re-run install.sh to refresh.\n' -1
  printf 'STEAM_ROOT=%q\n' "$steam_root"
  printf 'STANDABLE_DIR=%q\n' "$standable_dir"
  printf 'STANDABLE_PREFIX=%q\n' "$prefix_dir"
  printf 'STEAM_API_DLL=%q\n' "$steam_api"
  printf 'PROTON_ROOT_DEFAULT=%q\n' "$proton_root"
} >"$target/standable-linux.conf"

# Standable reads the Windows SteamVR chaperone file to align the floor. Give its prefix
# a copy of the native one. A later room setup needs a re-run to refresh it.
chaperone_source="$steam_root/config/chaperone_info.vrchap"
chaperone_target="$prefix_dir/drive_c/Program Files (x86)/Steam/config/chaperone_info.vrchap"
if [[ -L "$chaperone_target" ]]; then
  unlink "$chaperone_target"
fi
if [[ -f "$chaperone_source" ]]; then
  install -Dm644 "$chaperone_source" "$chaperone_target"
else
  printf 'Note: no SteamVR room setup found yet; run Room Setup, then re-run this script.\n'
fi

"$steamvr_dir/bin/vrpathreg.sh" adddriver "$standable_dir" >/dev/null

cat <<EOF

Installed. Next:
  1. Start SteamVR.
  2. Launch Standable from Steam as usual. Its tracking engine starts automatically
     once the Standable window is open.
  3. Calibrate in Standable. Its "SteamVR disconnected" status is expected under Linux,
     and on the "driver path is missing or incorrect" popup click Ignore (not Fix It!). Check ./scripts/doctor.sh if trackers
     do not appear.

Logs: \${XDG_STATE_HOME:-~/.local/state}/standable-linux/
EOF
