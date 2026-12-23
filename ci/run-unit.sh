#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Host build and test, exactly as CI runs it. Usage: ci/run-unit.sh [plain|asan|dbus]
set -euo pipefail
mode=${1:-plain}
cd "$(dirname "$0")/.."
case "$mode" in
plain) opts=(-Ddbus=disabled) ;;
asan)
    # GCC 13 false positives inside libstdc++ under ASan; silenced only here.
    opts=(-Ddbus=disabled -Db_sanitize=address,undefined -Db_lundef=false
          "-Dcpp_args=-Wno-array-bounds -Wno-stringop-overread") ;;
dbus)
    export PKG_CONFIG_PATH="/usr/local/lib/x86_64-linux-gnu/pkgconfig:/usr/local/share/pkgconfig:${PKG_CONFIG_PATH:-}"
    opts=(-Ddbus=enabled) ;;
*) echo "unknown mode $mode" >&2; exit 2 ;;
esac
meson setup "build-$mode" "${opts[@]}" --wipe 2>/dev/null || meson setup "build-$mode" "${opts[@]}"
meson compile -C "build-$mode"
meson test -C "build-$mode" --print-errorlogs
