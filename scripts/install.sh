#!/usr/bin/env bash
set -euo pipefail

project_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
steam_root=${STEAM_ROOT:-"$HOME/.local/share/Steam"}
standable_dir="$steam_root/steamapps/common/Standable Full Body Estimation"
prefix_dir="$steam_root/steamapps/compatdata/2370570/pfx"
driver_source="$project_dir/build/native/driver_standable.so"
driver_target="$standable_dir/bin/linux64/driver_standable.so"
chaperone_source="$steam_root/config/chaperone_info.vrchap"
chaperone_target="$prefix_dir/drive_c/Program Files (x86)/Steam/config/chaperone_info.vrchap"

if [[ ! -f "$driver_source" || ! -f "$project_dir/build/standable-host.exe" ]]; then
  "$project_dir/scripts/build.sh"
fi
if [[ ! -f "$standable_dir/driver.vrdrivermanifest" ]]; then
  printf 'Standable installation not found: %s\n' "$standable_dir" >&2
  exit 1
fi

install -Dm755 "$driver_source" "$driver_target"

if [[ -L "$chaperone_target" ]]; then
  unlink "$chaperone_target"
fi
if [[ -f "$chaperone_source" ]]; then
  mkdir -p "$(dirname -- "$chaperone_target")"
  install -m644 "$chaperone_source" "$chaperone_target"
fi

"$steam_root/steamapps/common/SteamVR/bin/vrpathreg.sh" adddriver "$standable_dir"

printf 'Installed native bridge at %s\n' "$driver_target"
install -m755 "$project_dir/scripts/run-host.sh" "$standable_dir/bin/linux64/run-host.sh"
install -Dm755 "$project_dir/build/standable-host.exe" "$standable_dir/bin/linux64/standable-host.exe"
printf 'SteamVR must be restarted before it can load the bridge.\n'
printf 'The Proton estimator host is launched automatically alongside SteamVR.\n'
