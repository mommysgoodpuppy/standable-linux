#!/usr/bin/env bash
set -euo pipefail

steam_root=${STEAM_ROOT:-"$HOME/.local/share/Steam"}
standable_dir="$steam_root/steamapps/common/Standable Full Body Estimation"
prefix_dir="$steam_root/steamapps/compatdata/2370570/pfx"
driver_target="$standable_dir/bin/linux64/driver_standable.so"
host_target="$standable_dir/bin/linux64/standable-host.exe"
launcher_target="$standable_dir/bin/linux64/run-host.sh"
chaperone_target="$prefix_dir/drive_c/Program Files (x86)/Steam/config/chaperone_info.vrchap"

if [[ -f "$driver_target" ]]; then
  rm -- "$driver_target"
fi
if [[ -f "$host_target" ]]; then
  rm -- "$host_target"
fi
if [[ -f "$launcher_target" ]]; then
  rm -- "$launcher_target"
fi
if [[ -L "$chaperone_target" || -f "$chaperone_target" ]]; then
  rm -- "$chaperone_target"
fi
printf 'Removed the Standable Linux bridge files. Restart SteamVR to unload it.\n'
