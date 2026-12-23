#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Create a 4-port netdevsim switch and run the backend conformance suite
# against the switchdev backend. Needs root and the netdevsim module
# (linux-modules-extra on Ubuntu). Port names follow eni<id>np<port>.
set -euo pipefail
build=${1:-build-plain}
modprobe netdevsim
echo "10 4" > /sys/bus/netdevsim/new_device
trap 'echo 10 > /sys/bus/netdevsim/del_device || true' EXIT
for _ in $(seq 50); do ip -br link | grep -q eni10np4 && break; sleep 0.1; done
for p in 1 2 3 4; do ip link set "eni10np$p" name "eni0np$p"; done
SWITCHD_NETDEVSIM=1 "$build/test/backend_conformance" --gtest_filter='*switchdev*'
