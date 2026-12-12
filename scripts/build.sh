#!/usr/bin/env bash
# Builds the two release binaries with zig as the only toolchain:
#   build/release/driver_standable.so  native SteamVR driver, linked against glibc 2.31
#                                      with libc++ inside, so it loads on older distros
#                                      and SteamOS as well as current ones
#   build/release/standable-host.exe   Windows estimator host, run under Proton
# Set ZIG to pick a zig binary. Pass --tools to also build the OpenVR device inspector
# (needs cmake, ninja and the system OpenVR library).
set -euo pipefail

project_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
zig_bin=${ZIG:-$(command -v zig || true)}
if [[ -z "$zig_bin" ]]; then
  printf 'zig is required to build (https://ziglang.org/download/, or your distro package).\n' >&2
  exit 1
fi
out="$project_dir/build/release"
mkdir -p "$out"
includes=(-isystem "$project_dir/third_party/openvr" -I"$project_dir/include")

"$zig_bin" c++ -target x86_64-linux-gnu.2.31 -std=c++17 -O2 -g -shared -fPIC \
  -fvisibility=hidden -Wall -Wextra "${includes[@]}" \
  "$project_dir/native/driver_main.cpp" -lpthread -ldl \
  -Wl,--version-script="$project_dir/native/exports.map" \
  -o "$out/driver_standable.so"

"$zig_bin" c++ -w -target x86_64-windows-gnu -std=c++17 -O2 -g "${includes[@]}" \
  "$project_dir/probe/probe_host.cpp" -municode -lws2_32 \
  -o "$out/standable-host.exe"
rm -f "$out"/*.pdb "$out"/*.lib

if [[ "${1:-}" == "--tools" ]]; then
  cmake -S "$project_dir" -B "$project_dir/build/native" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
  cmake --build "$project_dir/build/native"
fi

printf 'Built:\n  %s\n  %s\n' "$out/driver_standable.so" "$out/standable-host.exe"
