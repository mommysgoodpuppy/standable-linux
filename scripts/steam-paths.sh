# shellcheck shell=bash
# Locates Steam, Standable, SteamVR, Standable's Proton prefix and Proton build, and a
# compatible steam_api64.dll. Sourced by install.sh, run-host.sh, doctor.sh and
# restart-standable.sh; defines functions only.
#
# Every lookup honours an override variable first: STEAM_ROOT, STANDABLE_DIR,
# STANDABLE_PREFIX, STEAMVR_DIR, PROTON_ROOT, STEAM_API_DLL.

STANDABLE_APP_ID=2370570
STEAMVR_APP_ID=250820

# Steam client root: the folder holding steamapps/libraryfolders.vdf.
sp_steam_root() {
  if [[ -n "${STEAM_ROOT:-}" ]]; then
    printf '%s\n' "$STEAM_ROOT"
    return
  fi
  local candidate
  for candidate in \
    "$HOME/.local/share/Steam" \
    "$HOME/.steam/steam" \
    "$HOME/.steam/root" \
    "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam" \
    "$HOME/snap/steam/common/.local/share/Steam"; do
    if [[ -f "$candidate/steamapps/libraryfolders.vdf" ]]; then
      (cd -- "$candidate" && pwd -P)
      return
    fi
  done
  return 1
}

# Every Steam library folder, one per line, the client root first.
sp_libraries() {
  local root
  root=$(sp_steam_root) || return 1
  printf '%s\n' "$root"
  sed -nE 's/^[[:space:]]*"path"[[:space:]]+"(.*)"[[:space:]]*$/\1/p' \
    "$root/steamapps/libraryfolders.vdf" | sed 's/\\\\/\\/g' |
    while IFS= read -r lib; do
      [[ -d "$lib/steamapps" ]] || continue
      [[ "$(cd -- "$lib" && pwd -P)" == "$root" ]] && continue
      printf '%s\n' "$lib"
    done
}

# Library folder holding an installed app.
sp_app_library() {
  local app_id=$1 lib
  while IFS= read -r lib; do
    if [[ -f "$lib/steamapps/appmanifest_$app_id.acf" ]]; then
      printf '%s\n' "$lib"
      return
    fi
  done < <(sp_libraries)
  return 1
}

# Install folder of an app, from its appmanifest's installdir.
sp_app_dir() {
  local app_id=$1 lib installdir
  lib=$(sp_app_library "$app_id") || return 1
  installdir=$(sed -nE 's/^[[:space:]]*"installdir"[[:space:]]+"(.*)"[[:space:]]*$/\1/p' \
    "$lib/steamapps/appmanifest_$app_id.acf" | head -n1)
  [[ -n "$installdir" && -d "$lib/steamapps/common/$installdir" ]] || return 1
  printf '%s\n' "$lib/steamapps/common/$installdir"
}

sp_standable_dir() {
  if [[ -n "${STANDABLE_DIR:-}" ]]; then
    printf '%s\n' "$STANDABLE_DIR"
    return
  fi
  sp_app_dir "$STANDABLE_APP_ID"
}

sp_steamvr_dir() {
  if [[ -n "${STEAMVR_DIR:-}" ]]; then
    printf '%s\n' "$STEAMVR_DIR"
    return
  fi
  sp_app_dir "$STEAMVR_APP_ID"
}

# Standable's compatdata folder (the one containing pfx/). Steam keeps it in the
# library the game is installed in.
sp_compatdata() {
  local lib
  lib=$(sp_app_library "$STANDABLE_APP_ID") || return 1
  printf '%s\n' "$lib/steamapps/compatdata/$STANDABLE_APP_ID"
}

sp_prefix() {
  if [[ -n "${STANDABLE_PREFIX:-}" ]]; then
    printf '%s\n' "$STANDABLE_PREFIX"
    return
  fi
  local compat
  compat=$(sp_compatdata) || return 1
  [[ -d "$compat/pfx/drive_c" ]] || return 1
  printf '%s\n' "$compat/pfx"
}

# A Proton build folder is the one with bin/wine: "files" in current Proton, "dist" in
# older releases.
sp_proton_files() {
  local dir=$1
  if [[ -x "$dir/bin/wine" ]]; then
    printf '%s\n' "$dir"
  elif [[ -x "$dir/files/bin/wine" ]]; then
    printf '%s\n' "$dir/files"
  elif [[ -x "$dir/dist/bin/wine" ]]; then
    printf '%s\n' "$dir/dist"
  else
    return 1
  fi
}

# The Proton build Steam last ran Standable with (recorded in compatdata/config_info),
# else Proton Experimental, else the newest installed Proton.
sp_proton_root() {
  if [[ -n "${PROTON_ROOT:-}" ]]; then
    printf '%s\n' "$PROTON_ROOT"
    return
  fi
  local compat lib_line candidate lib
  if compat=$(sp_compatdata) && [[ -f "$compat/config_info" ]]; then
    lib_line=$(sed -n '3p' "$compat/config_info")
    lib_line=${lib_line%/}
    if [[ "$lib_line" == */lib ]] && sp_proton_files "${lib_line%/lib}"; then
      return
    fi
  fi
  while IFS= read -r lib; do
    if sp_proton_files "$lib/steamapps/common/Proton - Experimental"; then
      return
    fi
  done < <(sp_libraries)
  while IFS= read -r candidate; do
    sp_proton_files "$candidate" && return
  done < <(sp_libraries | while IFS= read -r lib; do
    for candidate in "$lib"/steamapps/common/Proton*; do
      [[ -d "$candidate" ]] && printf '%s\n' "$candidate"
    done
  done | sort -Vr)
  return 1
}

# Standable's driver imports these four functions from steam_api64.dll, so any
# Steamworks redistributable new enough to export all of them works. Older copies (VRChat's,
# for example) lack SteamInternal_SteamAPI_Init.
sp_steam_api_ok() {
  local dll=$1 symbol
  [[ -f "$dll" ]] || return 1
  for symbol in SteamInternal_SteamAPI_Init SteamInternal_FindOrCreateUserInterface \
    SteamInternal_ContextInit SteamAPI_GetHSteamUser; do
    grep -qaF "$symbol" "$dll" || return 1
  done
}

# A compatible steam_api64.dll from any installed game. Standable does not ship one and
# this project does not redistribute it.
sp_find_steam_api() {
  if [[ -n "${STEAM_API_DLL:-}" ]]; then
    sp_steam_api_ok "$STEAM_API_DLL" && printf '%s\n' "$STEAM_API_DLL"
    return
  fi
  local lib dll
  while IFS= read -r lib; do
    while IFS= read -r -d '' dll; do
      if sp_steam_api_ok "$dll"; then
        printf '%s\n' "$dll"
        return
      fi
    done < <(find "$lib/steamapps/common" -maxdepth 8 -type f -iname steam_api64.dll -print0 2>/dev/null)
  done < <(sp_libraries)
  return 1
}

sp_to_wine_path() {
  local path=$1
  printf 'Z:%s' "${path//\//\\}"
}
