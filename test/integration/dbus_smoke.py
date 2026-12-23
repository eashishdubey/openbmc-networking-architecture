#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""End-to-end check of phosphor-switchd on a private D-Bus bus.

Starts dbus-daemon, runs the daemon with the fake backend and the example
platform, and drives it with busctl the way bmcweb would. No BMC, no root.

    dbus_smoke.py <phosphor-switchd binary> <source root>
"""
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

SVC = "xyz.openbmc_project.Network.Switch"
IF = SVC
ROOT = "/xyz/openbmc_project/network/switch/tor0"

daemon_bin, src = sys.argv[1], sys.argv[2]
sys.path.insert(0, str(pathlib.Path(src) / "tools"))
import check_dbus_contract  # noqa: E402
ex = os.path.join(src, "examples")
tmp = tempfile.mkdtemp(prefix="switchd-smoke-")
bus = os.path.join(tmp, "bus")
address = f"unix:path={bus}"
failures = []


def busctl(*args, check=True):
    r = subprocess.run(["busctl", f"--address={address}", "--json=short", *args],
                       capture_output=True, text=True, timeout=20)
    if check and r.returncode != 0:
        raise RuntimeError(f"busctl {' '.join(args)}: {r.stderr.strip()}")
    return r


def prop(path, iface, name):
    return json.loads(busctl("get-property", SVC, path, iface, name).stdout)["data"]


def expect(cond, what):
    print(("PASS " if cond else "FAIL ") + what)
    if not cond:
        failures.append(what)


def start_daemon():
    env = dict(os.environ, DBUS_SYSTEM_BUS_ADDRESS=address,
               DBUS_STARTER_BUS_TYPE="system")
    p = subprocess.Popen(
        [daemon_bin, "--platform", f"{ex}/platform-tor.json",
         "--factory", f"{ex}/factory-default.json",
         "--backend", f"{ex}/backend-fake.json",
         "--state-dir", f"{tmp}/state"],
        env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(50):
        if busctl("status", SVC, check=False).returncode == 0:
            return p
        time.sleep(0.1)
    p.kill()
    raise RuntimeError("phosphor-switchd did not claim its bus name")


bus_proc = subprocess.Popen(
    ["dbus-daemon", "--session", f"--address={address}", "--nofork",
     "--nopidfile"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
daemon = None
try:
    for _ in range(50):
        if os.path.exists(bus):
            break
        time.sleep(0.05)
    daemon = start_daemon()
    port = f"{ROOT}/port/cage5_1"
    prot = f"{ROOT}/port/cage33_1"

    tree = busctl("tree", SVC, "--list").stdout
    expect(port in tree, "ports use readable paths (cage5_1)")
    expect(prop(ROOT, f"{IF}.Configuration", "Generation") == 1,
           "factory default is generation 1")

    r = busctl("call", SVC, ROOT, f"{IF}.VLAN.Create", "CreateVLAN", "qs",
               "100", "tenant-a")
    expect(json.loads(r.stdout)["data"][0] == f"{ROOT}/vlan/100",
           "CreateVLAN returns the VLAN object path")

    busctl("set-property", SVC, port, f"{IF}.Port.VLAN", "AccessVLAN", "q", "100")
    expect(prop(port, f"{IF}.Port.VLAN", "AccessVLAN") == 100,
           "property write commits (AccessVLAN=100)")
    expect(prop(ROOT, f"{IF}.Configuration", "Generation") == 3,
           "each write is one generation")

    r = busctl("set-property", SVC, port, f"{IF}.Port.VLAN", "AccessVLAN",
               "q", "999", check=False)
    expect(r.returncode != 0 and "VLANNotDefined" in r.stderr,
           "invalid write fails with the registry message ID")
    expect(prop(port, f"{IF}.Port.VLAN", "AccessVLAN") == 100,
           "rejected write leaves the property unchanged")

    r = busctl("set-property", SVC, prot, f"{IF}.Port", "Description", "s",
               "x", check=False)
    expect(r.returncode != 0 and "ProtectedObjectChange" in r.stderr,
           "protected port refuses a plain write")

    bad = '{"schemaVersion":1,"vlans":{"4000":{}},"ports":{"cage1/1":{"l2":{"accessVlan":77}}}}'
    diags = json.loads(busctl("call", SVC, ROOT, f"{IF}.Configuration",
                              "Validate", "s", bad).stdout)["data"][0]
    expect(any(d[1] == "SwitchConfig.1.0.VLANNotDefined" for d in diags),
           "Validate returns structured diagnostics")

    gen = prop(ROOT, f"{IF}.Configuration", "Generation")
    doc = open(f"{ex}/tenant-example.json").read()
    r = busctl("call", SVC, ROOT, f"{IF}.Configuration", "Apply", "sssubt",
               doc, "alice", "redfish", "30", "true", str(gen))
    new_gen, pending = json.loads(r.stdout)["data"][0]
    expect(pending and new_gen == gen + 1, "Apply with force opens a confirm window")
    expect(prop(ROOT, f"{IF}.Configuration", "PendingConfirmGeneration") == new_gen,
           "PendingConfirmGeneration is published")

    r = busctl("call", SVC, ROOT, f"{IF}.Configuration", "Apply", "sssubt",
               doc, "bob", "redfish", "0", "true", str(gen), check=False)
    expect(r.returncode != 0, "stale If-Match generation is rejected")

    busctl("call", SVC, ROOT, f"{IF}.Configuration", "Confirm", "ts",
           str(new_gen), "alice")
    expect(prop(ROOT, f"{IF}.Configuration", "PendingConfirmGeneration") == 0,
           "Confirm closes the window")
    tree = busctl("tree", SVC, "--list").stdout
    expect(f"{ROOT}/lag/po1" in tree, "LAG object published")

    # Contract: what the daemon publishes is exactly what the YAML declares.
    for path in (ROOT, f"{ROOT}/port/cage1_1", f"{ROOT}/vlan/100",
                 f"{ROOT}/lag/po1"):
        xml = subprocess.run(["busctl", f"--address={address}", "introspect",
                              "--xml-interface", SVC, path],
                             capture_output=True, text=True, check=True).stdout
        values = {}
        for iface, prop_name in ((f"{IF}.Port", "AdminState"),
                                 (f"{IF}.Port", "OperState"),
                                 (f"{IF}.Port", "ForwardingBlockedReasons"),
                                 (f"{IF}.Port.Ethernet", "FEC"),
                                 (f"{IF}.Port.VLAN", "Mode"),
                                 (f"{IF}.LAG", "Mode"),
                                 (f"{IF}.LAG", "LACPRate")):
            if f'interface name="{iface}"' in xml:
                values[(iface, prop_name)] = prop(path, iface, prop_name)
        problems = check_dbus_contract.check(src, xml, values)
        for problem in problems:
            print("     " + problem)
        expect(not problems, f"D-Bus contract matches YAML at {path}")

    r = busctl("set-property", SVC, f"{ROOT}/lag/po1", f"{IF}.LAG", "MinLinks",
               "y", "2", check=False)
    expect(r.returncode != 0 and "ConfirmRequired" in r.stderr,
           "uplink LAG write needs an explicit confirmed commit")
    expect(prop(ROOT, f"{IF}.Configuration", "PendingConfirmGeneration") == 0,
           "refused write opened no confirm window")
    busctl("set-property", SVC, f"{ROOT}/vlan/100", f"{IF}.VLAN", "Name", "s",
           "tenant-a-renamed")
    expect(prop(f"{ROOT}/vlan/100", f"{IF}.VLAN", "Name") == "tenant-a-renamed",
           "VLAN property write commits")

    gen = prop(ROOT, f"{IF}.Configuration", "Generation")
    cur = json.loads(json.loads(busctl("call", SVC, ROOT, f"{IF}.Configuration",
                                       "Get").stdout)["data"][0])
    cur["vlans"]["555"] = {"name": "temp"}
    r = busctl("call", SVC, ROOT, f"{IF}.Configuration", "Apply", "sssubt",
               json.dumps(cur), "alice", "redfish", "2", "false", str(gen))
    expect(json.loads(r.stdout)["data"][0][1], "short confirm window opened")
    time.sleep(4)
    tree = busctl("tree", SVC, "--list").stdout
    expect(f"{ROOT}/vlan/555" not in tree and
           prop(ROOT, f"{IF}.Configuration", "PendingConfirmGeneration") == 0,
           "unconfirmed commit auto-rolls back on the daemon's timer")
    final_gen = prop(ROOT, f"{IF}.Configuration", "Generation")

    daemon.terminate()
    daemon.wait(timeout=10)
    daemon = start_daemon()
    expect(prop(ROOT, f"{IF}.Configuration", "Generation") == final_gen,
           "configuration survives a daemon restart")
    expect(f"{ROOT}/vlan/555" not in busctl("tree", SVC, "--list").stdout,
           "rolled-back VLAN stays gone after restart")
finally:
    if daemon:
        daemon.kill()
    bus_proc.kill()
    shutil.rmtree(tmp, ignore_errors=True)

print(f"{len(failures)} failures")
sys.exit(1 if failures else 0)
