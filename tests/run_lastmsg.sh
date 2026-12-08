#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd "$script_dir/.." && pwd)"

tmp_dir="$(mktemp -d)"
trap 'rm -rf "$tmp_dir"' EXIT

so="$tmp_dir/lastmsg.so"
test_bin="$tmp_dir/test_lastmsg"

cxx="${CXX:-g++}"

"$cxx" -std=c++20 -O2 -Wall -Wextra -fPIC -shared \
    -I"$repo_root/sdk/include" \
    -I"$repo_root/src" \
    "$repo_root/src/lastmsg.cpp" \
    -pthread \
    -o "$so"

"$cxx" -std=c++20 -O2 -Wall -Wextra \
    -I"$repo_root/sdk/include" \
    -I"$repo_root/src" \
    "$repo_root/tests/test_lastmsg.cpp" \
    -ldl \
    -o "$test_bin"

"$test_bin" "$so"
