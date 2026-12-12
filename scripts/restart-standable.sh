#!/usr/bin/env bash
# Restart Standable (GUI and estimator host) while SteamVR keeps running. Stopping the
# GUI makes run-host.sh stop the host; the native driver then relaunches a host that
# starts once the new GUI is up. Proxies report disconnected in between.
set -euo pipefail

script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=steam-paths.sh
source "$script_dir/steam-paths.sh"
if [[ -f "$script_dir/standable-linux.conf" ]]; then
  # shellcheck source=/dev/null
  source "$script_dir/standable-linux.conf"
fi
app_id=$STANDABLE_APP_ID
steam_bin=$(command -v steam) || { printf 'The steam command was not found.\n' >&2; exit 1; }
prefix_dir=$(sp_prefix) || { printf 'Standable Proton prefix not found.\n' >&2; exit 1; }
proton_root=$(sp_proton_root) || proton_root=${PROTON_ROOT_DEFAULT:?No Proton build found}

# The Windows GUI process itself. Steam's reaper/Proton wrappers also mention
# Standable.exe, but they wait for the prefix's wineserver, which the estimator host
# keeps alive, so they only exit after the host does.
gui_pattern='^[A-Za-z]:\\.*\\Standable\.exe$'
host_pattern='[s]tandable-host\.exe'

gui_running() { pgrep -f "$gui_pattern" >/dev/null; }
wait_gui_exit() {
  for _ in $(seq "$1"); do
    gui_running || return 0
    sleep 1
  done
  ! gui_running
}
# steam://stop does not reach a Proton app's Windows process, so close it from inside
# its prefix: a normal close first (lets Standable save settings), then forced.
prefix_taskkill() {
  WINEPREFIX="$prefix_dir" WINEDEBUG=-all \
    PATH="$proton_root/bin:/usr/bin:/bin" \
    LD_LIBRARY_PATH="$proton_root/lib/x86_64-linux-gnu:$proton_root/lib/i386-linux-gnu" \
    "$proton_root/bin/wine" taskkill "$@" /IM Standable.exe >/dev/null 2>&1 || true
}

if gui_running; then
  printf 'Stopping Standable...\n'
  prefix_taskkill
  if ! wait_gui_exit 15; then
    printf 'Standable did not close; forcing it.\n'
    prefix_taskkill /F
    wait_gui_exit 5 || pkill -9 -f "$gui_pattern" || true
  fi
  if ! wait_gui_exit 5; then
    printf 'Standable could not be stopped; not relaunching.\n' >&2
    exit 1
  fi
fi
for _ in {1..5}; do
  pgrep -f "$host_pattern" >/dev/null || break
  sleep 1
done
if pgrep -f "$host_pattern" >/dev/null; then
  printf 'Stopping estimator host...\n'
  pkill -f "$host_pattern" || true
  sleep 3
  pkill -9 -f "$host_pattern" || true
fi
for _ in {1..20}; do
  pgrep -f '[S]tandable\.exe' >/dev/null || break
  sleep 1
done
if pgrep -f '[S]tandable\.exe' >/dev/null; then
  printf 'Steam still reports Standable running after 20 s; not relaunching.\n' >&2
  exit 1
fi
printf 'Starting Standable...\n'
"$steam_bin" -silent "steam://rungameid/$app_id"
