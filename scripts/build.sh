#!/usr/bin/env bash
set -euo pipefail

project_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
zig_bin=${ZIG:-$(command -v zig)}

cmake -S "$project_dir" -B "$project_dir/build/native" -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build "$project_dir/build/native"

"$zig_bin" c++ -w -target x86_64-windows-gnu -std=c++17 -O2 -g \
  -I/usr/include/openvr -I"$project_dir/include" \
  "$project_dir/probe/probe_host.cpp" -municode -lws2_32 \
  -o "$project_dir/build/standable-host.exe"

printf 'Built:\n  %s\n  %s\n' \
  "$project_dir/build/native/driver_standable.so" \
  "$project_dir/build/standable-host.exe"
