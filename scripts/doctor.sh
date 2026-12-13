#!/usr/bin/env bash
# Read-only health check: what was found, what is installed, and what is running.
# Paste its output when asking for help.
set -uo pipefail

script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=steam-paths.sh
source "$script_dir/steam-paths.sh"

# Output from this script gets pasted into chats when asking for help, so the home
# folder (which usually contains the user's name) is shown as ~.
tilde() { local text="$*"; printf '%s' "${text//"$HOME"/\~}"; }
pass() { printf '  [ok]   %s\n' "$(tilde "$*")"; }
warn() { printf '  [warn] %s\n' "$(tilde "$*")"; }
bad()  { printf '  [FAIL] %s\n' "$(tilde "$*")"; }

printf 'Setup\n'
if steam_root=$(sp_steam_root); then pass "Steam: $steam_root"; else bad 'Steam not found'; fi
case ${steam_root:-} in
  */.var/app/*) warn 'Flatpak Steam: untested with this bridge' ;;
  */snap/*) warn 'Snap Steam: untested with this bridge' ;;
esac
if standable_dir=$(sp_standable_dir); then pass "Standable: $standable_dir"; else bad 'Standable not installed'; fi
if steamvr_dir=$(sp_steamvr_dir); then pass "SteamVR: $steamvr_dir"; else bad 'SteamVR not installed'; fi
if prefix_dir=$(sp_prefix); then pass "Proton prefix: $prefix_dir"; else bad 'No Standable Proton prefix (launch Standable once)'; fi
if proton_root=$(sp_proton_root); then pass "Proton: $proton_root"; else bad 'No Proton build found'; fi

conf="${standable_dir:-/nonexistent}/bin/linux64/standable-linux.conf"
if [[ -f "$conf" ]]; then
  # shellcheck source=/dev/null
  source "$conf"
fi
if dll=$(sp_find_steam_api); then
  pass "Steamworks library: $dll"
elif dll=$(STEAM_API_DLL='' sp_find_steam_api); then
  warn "Configured Steamworks library is gone; would use $dll (re-run install.sh)"
else
  bad 'No compatible steam_api64.dll (see README)'
fi

printf '\nInstall\n'
target="${standable_dir:-/nonexistent}/bin/linux64"
for file in driver_standable.so standable-host.exe run-host.sh steam-paths.sh standable-linux.conf; do
  if [[ -f "$target/$file" ]]; then pass "$file"; else bad "$file missing (run install.sh)"; fi
done
chap="${prefix_dir:-/nonexistent}/drive_c/Program Files (x86)/Steam/config/chaperone_info.vrchap"
if [[ -f "$chap" ]]; then
  if [[ -f "${steam_root:-}/config/chaperone_info.vrchap" ]] &&
    ! cmp -s "$chap" "$steam_root/config/chaperone_info.vrchap"; then
    warn 'Chaperone copy is older than your current room setup (re-run install.sh)'
  else
    pass 'Chaperone copy in prefix'
  fi
else
  warn 'No chaperone copy in prefix (floor alignment may be off)'
fi
paths="$HOME/.config/openvr/openvrpaths.vrpath"
if [[ -n "${standable_dir:-}" && -f "$paths" ]] && grep -qF "$standable_dir" "$paths"; then
  pass 'Registered with SteamVR'
else
  warn 'Not listed in openvrpaths.vrpath (install.sh registers it)'
fi

# Output from this script gets pasted into chats when asking for help. Hide Steam IDs,
# device serials (Lighthouse LHR-… and any serial named in our tracker log lines) and
# the home folder, which usually contains the user's name.
redact() {
  sed -E \
    -e 's/7656119[0-9]{10}/<steam-id>/g' \
    -e 's/LHR-[0-9A-Fa-f]{8}/<serial>/g' \
    -e 's/(Hiding linked tracker )[^ ]+/\1<serial>/g' \
    -e "s#${HOME//#/\\#}#~#g" \
    -e 's/^/         /'
}

printf '\nRunning now\n'
if pgrep -x vrserver >/dev/null; then pass 'SteamVR (vrserver)'; else warn 'SteamVR is not running'; fi
if pgrep -f '^[A-Za-z]:\\.*\\Standable\.exe$' >/dev/null; then pass 'Standable window'; else warn 'Standable window is not open'; fi
if pgrep -f '[s]tandable-host\.exe' >/dev/null; then pass 'Estimator host'; else warn 'Estimator host is not running (starts after the Standable window opens)'; fi
log="${steam_root:-/nonexistent}/logs/vrserver.txt"
if [[ -f "$log" ]]; then
  last=$(grep -E 'Standable estimator host|Pose hook|Hiding linked tracker' "$log" | tail -n 3)
  [[ -n "$last" ]] && printf '%s\n' "$last" | redact
fi

state="${XDG_STATE_HOME:-$HOME/.local/state}/standable-linux"
for name in launcher.log host.log; do
  if [[ -f "$state/$name" ]]; then
    printf '\nLast lines of %s\n' "$(tilde "$state/$name")"
    tail -n 5 "$state/$name" | redact
  fi
done
