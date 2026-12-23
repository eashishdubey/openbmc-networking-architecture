# SPDX-License-Identifier: Apache-2.0
SUMMARY = "BMC as switch authority"
PR = "r1"
inherit packagegroup
RDEPENDS:${PN} = " \
    phosphor-switchd \
    phosphor-transceiverd \
"
