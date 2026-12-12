#!/usr/bin/env bash
# Removes everything install.sh added. Standable itself is left untouched.
set -euo pipefail

project_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
# shellcheck source=steam-paths.sh
source "$project_dir/scripts/steam-paths.sh"

standable_dir=$(sp_standable_dir) || { printf 'Standable is not installed; nothing to remove.\n'; exit 0; }
target="$standable_dir/bin/linux64"
for file in driver_standable.so standable-host.exe run-host.sh steam-paths.sh \
  restart-standable.sh standable-linux.conf; do
  rm -f -- "$target/$file"
done
rmdir --ignore-fail-on-non-empty -- "$target" 2>/dev/null || true

if prefix_dir=$(sp_prefix); then
  rm -f -- "$prefix_dir/drive_c/Program Files (x86)/Steam/config/chaperone_info.vrchap"
fi
if steamvr_dir=$(sp_steamvr_dir); then
  "$steamvr_dir/bin/vrpathreg.sh" removedriver "$standable_dir" >/dev/null 2>&1 || true
fi
printf 'Removed the Standable Linux bridge. Restart SteamVR to unload it.\n'
