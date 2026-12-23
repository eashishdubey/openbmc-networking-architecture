# SPDX-License-Identifier: Apache-2.0
SUMMARY = "BMC switch management authority and pluggable-optics manager"
DESCRIPTION = "phosphor-switchd owns the top-of-rack switch configuration \
(validate, plan, apply, persist, confirm/rollback, drift). \
phosphor-transceiverd manages module presence, inventory and DOM."
HOMEPAGE = "https://github.com/eashishdubey/openbmc-networking-architecture"
LICENSE = "Apache-2.0"
LIC_FILES_CHKSUM = "file://LICENSE;md5=c46fbdcfa300a01154c8f98acc0f1f0d"

SRC_URI = "git://github.com/eashishdubey/openbmc-networking-architecture;branch=main;protocol=https"
# Pin a reviewed commit; AUTOREV is for development only.
SRCREV = "${AUTOREV}"
PV = "0.1+git${SRCPV}"
S = "${WORKDIR}/git"

inherit meson pkgconfig systemd

DEPENDS = " \
    boost \
    nlohmann-json \
    openssl \
    phosphor-logging \
    sdbusplus \
    systemd \
"

PACKAGECONFIG ??= "switchdev"
PACKAGECONFIG[switchdev] = "-Dbackend-switchdev=enabled,-Dbackend-switchdev=disabled"
PACKAGECONFIG[swss] = "-Dbackend-swss=enabled -Dhiredis=enabled,-Dbackend-swss=disabled,hiredis"

EXTRA_OEMESON = " \
    -Ddbus=enabled \
    -Dtests=disabled \
    -Dstate-dir=${localstatedir}/lib/phosphor-switchd \
    -Ddata-dir=${datadir}/phosphor-switchd \
"

PACKAGE_BEFORE_PN = "phosphor-transceiverd"

SYSTEMD_PACKAGES = "${PN} phosphor-transceiverd"
SYSTEMD_SERVICE:${PN} = "xyz.openbmc_project.Network.Switch.service switch-ready.target"
SYSTEMD_SERVICE:phosphor-transceiverd = "xyz.openbmc_project.Network.Transceiver.service"

FILES:${PN} += " \
    ${libexecdir}/phosphor-switchd \
    ${datadir}/dbus-1/system.d/xyz.openbmc_project.Network.Switch.conf \
    ${datadir}/phosphor-switchd/platform.json \
    ${datadir}/phosphor-switchd/factory-default.json \
    ${datadir}/phosphor-switchd/backend.json \
"
FILES:phosphor-transceiverd = " \
    ${libexecdir}/phosphor-transceiverd \
    ${systemd_system_unitdir}/xyz.openbmc_project.Network.Transceiver.service \
    ${datadir}/phosphor-switchd/cages.json \
"

# Defaults are the repository examples with the *fake* backend, so an image
# never programs real hardware from an example file. A machine layer
# overrides them with a bbappend that adds its own files to SRC_URI and
# installs them over these (see README.md in this layer).
do_install:append() {
    install -d ${D}${datadir}/phosphor-switchd
    install -m 0644 ${S}/examples/platform-tor.json ${D}${datadir}/phosphor-switchd/platform.json
    install -m 0644 ${S}/examples/factory-default.json ${D}${datadir}/phosphor-switchd/factory-default.json
    install -m 0644 ${S}/examples/backend-fake.json ${D}${datadir}/phosphor-switchd/backend.json
    install -m 0644 ${S}/examples/cages.json ${D}${datadir}/phosphor-switchd/cages.json
}
