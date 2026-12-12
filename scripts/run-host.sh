#!/usr/bin/env bash
set -euo pipefail

script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
# SteamVR runs in pressure-vessel, whose /usr lacks host tools (notably pgrep).
# Escape before checking GUI/process state or starting Proton. The launch service
# supplies the host desktop environment instead of SteamVR's runtime libraries.
state_dir=${XDG_STATE_HOME:-"$HOME/.local/state"}/standable-linux
mkdir -p "$state_dir"
if [[ "${1:-}" == "--auto" ]]; then
  exec >>"$state_dir/launcher.log" 2>&1
fi
if [[ -d /run/host/usr && -x /usr/bin/steam-runtime-launch-client ]]; then
  exec /usr/bin/steam-runtime-launch-client --alongside-steam \
    --directory="$script_dir" --pass-env=STEAM_ROOT --pass-env=PROTON_ROOT \
    --pass-env=STEAM_API_DLL --pass-env=XDG_STATE_HOME -- "$script_dir/$(basename -- "${BASH_SOURCE[0]}")" "$@"
fi

# Installed layout: steam-paths.sh, standable-linux.conf and standable-host.exe sit next
# to this script. From a checkout, steam-paths.sh is beside it and the host is in build/.
# shellcheck source=steam-paths.sh
source "$script_dir/steam-paths.sh"
if [[ -f "$script_dir/standable-linux.conf" ]]; then
  # shellcheck source=/dev/null
  source "$script_dir/standable-linux.conf"
fi

standable_dir=$(sp_standable_dir) || { printf 'Standable is not installed.\n' >&2; exit 1; }
prefix_dir=$(sp_prefix) || {
  printf 'Standable has no Proton prefix yet; launch it once from Steam.\n' >&2
  exit 1
}
# The host shares the GUI's wineserver, so it must run the Proton build Steam uses for
# the GUI. Detect it on every launch; the install-time value is only a fallback.
proton_root=$(sp_proton_root) || proton_root=${PROTON_ROOT_DEFAULT:-}
if [[ -z "$proton_root" || ! -x "$proton_root/bin/wine" ]]; then
  printf 'No usable Proton build found.\n' >&2
  exit 1
fi

host_exe="$script_dir/standable-host.exe"
if [[ ! -f "$host_exe" ]]; then
  project_dir=$(cd -- "$script_dir/.." && pwd)
  host_exe="$project_dir/build/standable-host.exe"
  [[ -f "$host_exe" ]] || "$project_dir/scripts/build.sh"
fi

steam_api=$(sp_find_steam_api) || steam_api=''
if [[ -z "$steam_api" && -n "${STEAM_API_DLL:-}" ]]; then
  # The configured copy is gone (its game was uninstalled); search again.
  steam_api=$(STEAM_API_DLL='' sp_find_steam_api) || steam_api=''
fi
if [[ -z "$steam_api" ]]; then
  printf 'No compatible steam_api64.dll was found in installed Steam games.\n' >&2
  printf 'Re-run install.sh with --steam-api /path/to/steam_api64.dll.\n' >&2
  exit 1
fi

if [[ "${1:-}" == "--dry-run" ]]; then
  printf 'Standable: %s\nPrefix: %s\nProton: %s\nHost: %s\nSteam API: %s\n' \
    "$standable_dir" "$prefix_dir" "$proton_root" "$host_exe" "$steam_api"
  exit 0
fi

exec 9>"$state_dir/host.lock"
if ! flock -n 9; then
  # The native driver retries every 30 s while the host is silent; stay quiet when a
  # host (or one still waiting for the GUI) already holds the lock.
  [[ "${1:-}" == "--auto" ]] || printf 'Host is already running.\n'
  exit 0
fi
if [[ "${1:-}" == "--auto" ]]; then
  printf '%(%FT%T%z)T Standable auto-launch requested.\n' -1
fi

if [[ "${1:-}" == "--auto" ]]; then
  # Wait for the actual Windows GUI process, not Steam's reaper/Proton wrappers:
  # Proton launches the GUI with waitforexitandrun, which first waits for the
  # prefix's wineserver to exit, and this host shares that wineserver. Starting
  # earlier deadlocks the GUI launch. Abandon the wait when SteamVR goes away.
  gui_pattern='^[A-Za-z]:\\.*\\Standable\.exe$'
  until pgrep -f "$gui_pattern" >/dev/null; do
    if ! pgrep -x vrserver >/dev/null; then
      exit 0
    fi
    sleep 1
  done

  # Steam launches the dashboard app, so vrserver does not own its process and
  # cannot send it the same quit event as ordinary OpenVR clients. Keep a
  # lock-free watcher alive alongside the estimator host and ask Steam to stop
  # Standable when this SteamVR session ends.
  steam_bin=$(command -v steam || true)
  if [[ -n "$steam_bin" ]]; then
    (
      # Relaunched hosts must not stack watchers.
      exec 8>"$state_dir/lifecycle.lock"
      flock -n 8 || exit 0
      while pgrep -x vrserver >/dev/null; do
        sleep 1
      done
      printf '%(%FT%T%z)T SteamVR exited; stopping Steam app 2370570.\n' -1
      "$steam_bin" -silent 'steam://stop/2370570'
    ) >>"$state_dir/lifecycle.log" 2>&1 9>&- &
  fi
fi

export WINEPREFIX="$prefix_dir"
export WINEDLLPATH="$proton_root/lib/vkd3d:$proton_root/lib/wine"
export PATH="$proton_root/bin:/usr/bin:/bin"
export LD_LIBRARY_PATH="$proton_root/lib/x86_64-linux-gnu:$proton_root/lib/i386-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export WINEDEBUG=-all
export WINEESYNC=1
export WINEFSYNC=1
export SteamAppId=2370570
export SteamGameId=2370570
export STANDABLE_STEAM_API_DIR
STANDABLE_STEAM_API_DIR=$(sp_to_wine_path "$(dirname -- "$steam_api")")
export STANDABLE_DRIVER_DLL
STANDABLE_DRIVER_DLL=$(sp_to_wine_path "$standable_dir/bin/win64/driver_standable.dll")

printf 'Using Steam API: %s\n' "$steam_api"
printf 'Starting Standable estimator host; stop with Ctrl+C.\n'
"$proton_root/bin/wine" "$(sp_to_wine_path "$host_exe")" >>"$state_dir/host.log" 2>&1 &
host_pid=$!
if [[ "${1:-}" == "--auto" ]]; then
  # Standable can be restarted without restarting SteamVR: when its GUI exits, stop the
  # host as well, so Steam no longer sees app 2370570 as running and the Windows driver
  # starts fresh. The native driver soon relaunches this script, which waits for the GUI.
  # Steam's reaper/Proton wrappers also mention Standable.exe and outlive the GUI until
  # this host (sharing the prefix's wineserver) exits, so match only the Windows GUI
  # process itself, and only once it has been seen.
  gui_seen=0
  while kill -0 "$host_pid" 2>/dev/null; do
    if pgrep -f "$gui_pattern" >/dev/null; then
      gui_seen=1
    elif (( gui_seen )) || ! pgrep -f '[S]tandable\.exe' >/dev/null; then
      printf '%(%FT%T%z)T Standable GUI exited; stopping estimator host.\n' -1
      # Proton's wine runs the exe under start.exe, so $! is only that wrapper; signal
      # the host process itself.
      pkill -f '[s]tandable-host\.exe' || true
      for _ in {1..5}; do
        pgrep -f '[s]tandable-host\.exe' >/dev/null || break
        sleep 1
      done
      pkill -9 -f '[s]tandable-host\.exe' || true
      break
    fi
    sleep 1
  done
fi
status=0
wait "$host_pid" || status=$?
printf '%(%FT%T%z)T Estimator host exited with status %s.\n' -1 "$status"
exit "$status"
