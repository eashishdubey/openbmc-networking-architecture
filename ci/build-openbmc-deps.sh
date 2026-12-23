#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Build the OpenBMC libraries phosphor-switchd links against, from source,
# into $PREFIX (default /usr/local). Revisions are pinned: bump them together,
# deliberately, and let CI tell you what broke. Ubuntu 24.04 / GCC 13.
set -euo pipefail

PREFIX=${PREFIX:-/usr/local}
WORK=${WORK:-$(mktemp -d)}
SDBUSPLUS_REV=cd46e53ebbb751dccd058ed8f8b0d22e8ea3792f
PDI_REV=2f5fa8708fd43717a5a6f2eaee84450355e54974
PLOG_REV=f33b8fbc65c23e0ea63517dd6461fccc509f6faf
STDEXEC_REV=400571b532cfe91af16fb6f9349e9a12606cf124

fetch() { # url rev dir
    git init -q "$3"
    git -C "$3" fetch -q --depth 1 "$1" "$2"
    git -C "$3" checkout -q FETCH_HEAD
}

cd "$WORK"
fetch https://github.com/NVIDIA/stdexec "$STDEXEC_REV" stdexec
fetch https://github.com/openbmc/sdbusplus "$SDBUSPLUS_REV" sdbusplus
fetch https://github.com/openbmc/phosphor-dbus-interfaces "$PDI_REV" pdi
fetch https://github.com/openbmc/phosphor-logging "$PLOG_REV" plog

# sdbusplus' async headers need stdexec (header-only).
mkdir -p "$PREFIX/include"
cp -r stdexec/include/* "$PREFIX/include/"

pip install --break-system-packages -q inflection mako pyyaml jsonschema
(cd sdbusplus && meson setup build --prefix="$PREFIX" -Dtests=disabled \
    -Dexamples=disabled && ninja -C build install)
pip install --break-system-packages -q ./sdbusplus/tools

export PKG_CONFIG_PATH="$PREFIX/lib/x86_64-linux-gnu/pkgconfig:$PREFIX/share/pkgconfig:${PKG_CONFIG_PATH:-}"
(cd pdi && meson setup build --prefix="$PREFIX" -Ddata_com_ibm=false \
    -Ddata_org_open_power=false && ninja -C build install)
(cd plog && meson setup build --prefix="$PREFIX" -Dlibonly=true \
    -Dtests=disabled && ninja -C build install)
ldconfig || true
echo "OpenBMC deps installed into $PREFIX"
