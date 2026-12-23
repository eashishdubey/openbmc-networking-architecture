# meta-switch-authority

Yocto layer for the BMC-as-switch-authority daemons.

**Status: not yet built with bitbake.** The recipe mirrors the meson options
that CI tests, but nobody has run it in an OpenBMC tree yet. Expect small
fixes, such as the `LAYERSERIES_COMPAT` value and the `systemd` dependency
spelling, on the first build.

## Use

1. Add the layer to `bblayers.conf`, then add the package group to the image:
   `IMAGE_INSTALL:append = " packagegroup-switch-authority"`.
2. Pin `SRCREV` to a reviewed commit (the recipe defaults to `AUTOREV`).
3. In your machine layer, supply the real wiring with a bbappend:

```
# meta-<machine>/recipes-phosphor/switch/phosphor-switchd_%.bbappend
FILESEXTRAPATHS:prepend := "${THISDIR}/files:"
SRC_URI += "file://platform.json file://factory-default.json \
            file://backend.json file://cages.json"
do_install:append() {
    for f in platform factory-default backend cages; do
        install -m 0644 ${WORKDIR}/$f.json ${D}${datadir}/phosphor-switchd/
    done
}
```

Validate those files before you commit them:

```bash
tools/swcfg.py validate platform.json
```

## What the defaults do

The defaults use the repository examples with **the fake backend**. An image
built without a machine bbappend runs the full D-Bus and Redfish surface
against a simulated switch and never touches real hardware.

## Kernel

`linux-aspeed_%.bbappend` adds bridge VLAN filtering, bonding, switchdev and
the I2C mux options. Retarget the bbappend name if your machine uses a
different kernel recipe.
