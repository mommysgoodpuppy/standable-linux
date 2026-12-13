#!/usr/bin/env bash
# Builds the release binaries and packs a ready-to-install archive into dist/.
# Friends unpack it and run ./scripts/install.sh; no compiler needed on their side.
set -euo pipefail

project_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
version=$(<"$project_dir/VERSION")
name="standable-linux-$version"
stage="$project_dir/build/package/$name"

"$project_dir/scripts/build.sh"

rm -rf "$stage"
mkdir -p "$stage/prebuilt" "$stage/scripts" "$stage/third_party/openvr" "$project_dir/dist"
install -m755 "$project_dir/build/release/driver_standable.so" "$stage/prebuilt/"
install -m644 "$project_dir/build/release/standable-host.exe" "$stage/prebuilt/"
# Debug info embeds build paths; release copies don't need it. Set LLVM_STRIP to pick
# a specific llvm-strip (distros sometimes only ship versioned names like llvm-strip-18).
strip_bin=${LLVM_STRIP:-$(command -v llvm-strip || true)}
[[ -n "$strip_bin" ]] || { printf 'llvm-strip is required to package (set LLVM_STRIP).\n' >&2; exit 1; }
"$strip_bin" --strip-debug "$stage/prebuilt/driver_standable.so" "$stage/prebuilt/standable-host.exe"
for script in install.sh uninstall.sh doctor.sh run-host.sh restart-standable.sh; do
  install -m755 "$project_dir/scripts/$script" "$stage/scripts/"
done
install -m644 "$project_dir/scripts/steam-paths.sh" "$stage/scripts/"
install -m644 "$project_dir/README.md" "$project_dir/VERSION" "$stage/"
[[ -f "$project_dir/LICENSE" ]] && install -m644 "$project_dir/LICENSE" "$stage/"
install -m644 "$project_dir/third_party/openvr/LICENSE" "$project_dir/third_party/openvr/README" \
  "$stage/third_party/openvr/"

archive="$project_dir/dist/$name.tar.gz"
tar -C "$(dirname -- "$stage")" --owner=0 --group=0 --numeric-owner -czf "$archive" "$name"
sha256sum "$archive" | sed "s|$project_dir/dist/||" >"$archive.sha256"
printf 'Packed %s\n' "$archive"
