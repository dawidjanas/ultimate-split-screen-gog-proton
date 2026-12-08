#!/usr/bin/env bash
# Linux counterpart of build.ps1. Needs the i686 llvm-mingw toolchain (clang) on PATH,
# or pass the compiler path as the first argument.
# Set WITH_INJECTOR=1 to also build Enable-Split.exe, the older injector that dinput8.dll replaces.
set -euo pipefail

compiler="${1:-i686-w64-mingw32-clang++}"
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
output="${2:-$here/build}"
compiler_path="$(command -v "$compiler")"
strip_tool="$(dirname "$compiler_path")/llvm-strip"
mkdir -p "$output"

flags=(-std=c++17 -O2 -Wall -Wextra -Werror -static -Wl,--no-insert-timestamp)

"$compiler_path" "${flags[@]}" -shared -Wl,--kill-at "$here/split.cpp" -o "$output/TCS-Split-Prototype.dll"
"$strip_tool" --strip-all "$output/TCS-Split-Prototype.dll"

if [ "${WITH_INJECTOR:-0}" = "1" ]; then
    "$compiler_path" "${flags[@]}" -s -municode "$here/attach.cpp" -lbcrypt -o "$output/Enable-Split.exe"
fi

"$compiler_path" "${flags[@]}" -shared -Wl,--kill-at "$here/proxy.cpp" -o "$output/dinput8.dll"
"$strip_tool" --strip-all "$output/dinput8.dll"

echo "Built into $output:"
ls -l "$output"
