#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Apply the Ethernet-switch Redfish integration to a bmcweb checkout.
#
#   bmcweb-integration/apply.sh <bmcweb checkout>
#
# The patch is made against the commit in BMCWEB_COMMIT; on a newer bmcweb
# it may need a rebase (git apply --3way is tried).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
bmcweb="$(cd "$1" && pwd)"
want="$(cat "$here/BMCWEB_COMMIT")"
have="$(git -C "$bmcweb" rev-parse HEAD)"
if [ "$have" != "$want" ]; then
    echo "note: bmcweb is at $have, integration was made against $want" >&2
fi
cp "$here/redfish-core/lib/ethernet_switch.hpp" "$bmcweb/redfish-core/lib/"
mkdir -p "$bmcweb/test/redfish-core/lib"
cp "$here/test/redfish-core/lib/ethernet_switch_test.cpp" \
    "$bmcweb/test/redfish-core/lib/"
for p in "$here"/patches/*.patch; do
    git -C "$bmcweb" apply --3way "$p"
done
echo "applied to $bmcweb"
