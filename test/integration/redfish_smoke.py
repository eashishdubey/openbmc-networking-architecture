#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""End-to-end Redfish check: real bmcweb + mapper + phosphor-switchd.

Starts a private D-Bus bus, the ObjectMapper (phosphor-objmgr's mapperx),
phosphor-switchd with the fake backend, and bmcweb built with
bmcweb-integration/ applied, then drives bmcweb over HTTP the way a Redfish
client would. No BMC and no root. bmcweb must be built with
-Dinsecure-disable-auth=enabled -Dinsecure-disable-ssl=enabled; it gets its
listening socket the way systemd gives it one (systemd-socket-activate).

    redfish_smoke.py <bmcweb> <mapperx> <phosphor-switchd> <source root>
"""
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

# Absolute: the daemons run with a temporary directory as cwd.
bmcweb_bin, mapper_bin, switchd_bin, src = (os.path.abspath(a)
                                            for a in sys.argv[1:5])
ex = os.path.join(src, "examples")
tmp = tempfile.mkdtemp(prefix="redfish-smoke-")
bus = os.path.join(tmp, "bus")
address = f"unix:path={bus}"
env = dict(os.environ, DBUS_SYSTEM_BUS_ADDRESS=address,
           DBUS_STARTER_BUS_TYPE="system")
failures = []
procs = []

SW = "/redfish/v1/Fabrics/fabric/Switches/tor0"
PORT = f"{SW}/Ports/cage5_1"
ACT = f"{SW}/Actions/Oem/OpenBMCSwitch."


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


http_port = free_port()
BASE = f"http://127.0.0.1:{http_port}"


def request(method, path, body=None):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(BASE + path, data=data, method=method,
                                 headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=20) as r:
            raw = r.read()
            return r.status, (json.loads(raw) if raw else {})
    except urllib.error.HTTPError as e:
        raw = e.read()
        return e.code, (json.loads(raw) if raw else {})


def get(path):
    return request("GET", path)


def message_id(body):
    info = body.get("error", {}).get("@Message.ExtendedInfo", [])
    return info[0].get("MessageId", "") if info else ""


def oem_schema_errors(kind, obj):
    """Validate an Oem.OpenBMC object against schemas/redfish (if jsonschema
    is installed). The embedded Configuration document has its own schema
    and its own test (swcfg.py), so it is checked by key only here."""
    try:
        import jsonschema
    except ImportError:
        return None
    with open(os.path.join(src, "schemas/redfish/OpenBMCSwitch.v1_0_0.json")) as f:
        schema = json.load(f)
    sub = dict(schema["$defs"][kind])
    sub["$defs"] = schema["$defs"]
    obj = dict(obj)
    if kind == "Switch":
        sub["properties"] = dict(sub["properties"], Configuration={"type": "object"})
    v = jsonschema.Draft202012Validator(sub)
    return [e.message for e in v.iter_errors(obj)]


def expect(cond, what):
    print(("PASS " if cond else "FAIL ") + what)
    if not cond:
        failures.append(what)


def spawn(name, argv, ready):
    log = open(os.path.join(tmp, name + ".log"), "w")
    p = subprocess.Popen(argv, env=env, cwd=tmp, stdout=log,
                         stderr=subprocess.STDOUT)
    procs.append(p)
    for _ in range(100):
        if p.poll() is not None:
            raise RuntimeError(f"{name} exited with {p.returncode}; "
                               f"see {log.name}")
        if ready():
            return p
        time.sleep(0.1)
    raise RuntimeError(f"{name} did not become ready; see {log.name}")


def has_name(name):
    r = subprocess.run(["busctl", f"--address={address}", "status", name],
                       capture_output=True)
    return r.returncode == 0


def http_up():
    try:
        with socket.create_connection(("127.0.0.1", http_port), timeout=0.2):
            return get("/redfish/v1")[0] == 200
    except OSError:
        return False


def switch_visible():
    # The mapper introspects new services asynchronously.
    return get(SW)[0] == 200


try:
    spawn("dbus", ["dbus-daemon", "--session", f"--address={address}",
                   "--nofork", "--nopidfile"],
          lambda: os.path.exists(bus))
    spawn("mapper", [mapper_bin],
          lambda: has_name("xyz.openbmc_project.ObjectMapper"))
    spawn("switchd",
          [switchd_bin, "--platform", f"{ex}/platform-tor.json",
           "--factory", f"{ex}/factory-default.json",
           "--backend", f"{ex}/backend-fake.json",
           "--state-dir", f"{tmp}/state"],
          lambda: has_name("xyz.openbmc_project.Network.Switch"))
    spawn("bmcweb",
          ["systemd-socket-activate", "-l", f"127.0.0.1:{http_port}",
           f"--fdname=bmcweb_{http_port}_http_auth",
           # it passes no environment unless told to
           "-E", "DBUS_SYSTEM_BUS_ADDRESS", "-E", "DBUS_STARTER_BUS_TYPE",
           bmcweb_bin], http_up)
    for _ in range(50):
        if switch_visible():
            break
        time.sleep(0.1)

    # --- discovery through upstream's Fabric routes ---------------------
    st, body = get("/redfish/v1/Fabrics/fabric/Switches")
    ids = [m["@odata.id"] for m in body.get("Members", [])]
    expect(st == 200 and SW in ids, "switch listed in the Fabric collection")

    st, sw = get(SW)
    oem = sw.get("Oem", {}).get("OpenBMC", {})
    expect(st == 200 and sw.get("SwitchType") == "Ethernet",
           "Switch is an Ethernet switch")
    gen0 = oem.get("ConfigurationGeneration")
    expect(isinstance(gen0, int) and gen0 >= 1, f"generation exposed ({gen0})")
    expect(oem.get("Backend") == "fake", "backend name exposed")
    expect(oem.get("Configuration", {}).get("generation") == gen0,
           "running document embedded with its generation")
    acts = sw.get("Actions", {}).get("Oem", {})
    expect(set(acts) == {"#OpenBMCSwitch.ValidateConfiguration",
                         "#OpenBMCSwitch.ApplyConfiguration",
                         "#OpenBMCSwitch.Confirm", "#OpenBMCSwitch.Rollback"},
           "OEM actions advertised")

    errs = oem_schema_errors("Switch", oem)
    if errs is not None:
        expect(not errs, f"Switch Oem.OpenBMC matches the OEM schema {errs}")

    st, ports = get(f"{SW}/Ports")
    expect(st == 200 and ports.get("Members@odata.count", 0) >= 34,
           f"port collection ({ports.get('Members@odata.count')} ports)")

    st, p = get(PORT)
    expect(st == 200 and p.get("PortId") == "cage5/1" and
           p.get("PortProtocol") == "Ethernet", "port resource")
    expect(p.get("InterfaceEnabled") is False and
           p.get("Status", {}).get("State") == "Disabled",
           "factory-default port is disabled")
    vlan = p.get("Oem", {}).get("OpenBMC", {}).get("VLAN", {})
    expect(vlan.get("Mode") == "Access" and vlan.get("AllowedVLANs") == [],
           f"VLAN read via typed Get (a(qq) is not in bmcweb's variant): {vlan}")

    errs = oem_schema_errors("Port", p.get("Oem", {}).get("OpenBMC", {}))
    if errs is not None:
        expect(not errs, f"Port Oem.OpenBMC matches the OEM schema {errs}")

    st, m = get(f"{PORT}/Metrics")
    expect(st == 200 and "RXBytes" in m, "port metrics from Counters.Get")

    expect(get(f"{SW}/Ports/cage99_1")[0] == 404, "unknown port is 404")
    expect(get(f"{SW}/Ports/not-a-port")[0] == 404, "malformed port id is 404")
    expect(get("/redfish/v1/Fabrics/fabric/Switches/nope")[0] == 404,
           "unknown switch is 404")

    # --- writes ----------------------------------------------------------
    doc = get(SW)[1]["Oem"]["OpenBMC"]["Configuration"]
    doc["vlans"]["10"] = {"name": "tenant", "learning": True}
    st, body = request("POST", ACT + "ApplyConfiguration",
                       {"Configuration": doc,
                        "IfMatchGeneration": doc["generation"]})
    expect(st == 200 and body.get("Generation") == gen0 + 1 and
           body.get("ConfirmRequired") is False,
           f"ApplyConfiguration adds VLAN 10 ({st} {body})")

    st, body = request("PATCH", PORT, {
        "InterfaceEnabled": True,
        "Oem": {"OpenBMC": {"VLAN": {"Mode": "Access", "AccessVLAN": 10}}}})
    expect(st == 204, f"multi-property PATCH is one commit ({st} {body})")
    st, p = get(PORT)
    vlan = p["Oem"]["OpenBMC"]["VLAN"]
    expect(p.get("InterfaceEnabled") is True and vlan.get("AccessVLAN") == 10,
           "PATCH result visible on GET")
    expect(get(SW)[1]["Oem"]["OpenBMC"]["ConfigurationGeneration"] == gen0 + 2,
           "PATCH produced exactly one generation")

    st, body = request("PATCH", PORT, {
        "Oem": {"OpenBMC": {"VLAN": {"Mode": "Trunk",
                                     "AllowedVLANs": [{"Start": 10,
                                                       "End": 10}]}}}})
    expect(st == 204, f"PATCH to trunk with AllowedVLANs ({st} {body})")
    p = get(PORT)[1]
    vlan = p["Oem"]["OpenBMC"]["VLAN"]
    errs = oem_schema_errors("Port", p["Oem"]["OpenBMC"])
    if errs is not None:
        expect(not errs, f"trunk port still matches the OEM schema {errs}")
    expect(vlan.get("AllowedVLANs") == [{"Start": 10, "End": 10}],
           f"AllowedVLANs round-trips ({vlan.get('AllowedVLANs')})")

    st, body = request("PATCH", PORT, {
        "Oem": {"OpenBMC": {"VLAN": {"Mode": "Access", "AccessVLAN": 999}}}})
    expect(st == 400 and message_id(body) == "SwitchConfig.1.0.VLANNotDefined",
           f"undefined VLAN -> 400 VLANNotDefined ({st} {message_id(body)})")

    st, body = request("PATCH", PORT, {
        "Oem": {"OpenBMC": {"VLAN": {"Mode": "Hybrid"}}}})
    expect(st == 400, f"bad Mode rejected by bmcweb ({st})")

    st, body = request("PATCH", PORT, {"NoSuchProperty": 1})
    expect(st == 400, f"unknown property rejected ({st})")

    st, body = request("PATCH", f"{SW}/Ports/cage33_1",
                       {"InterfaceEnabled": False})
    expect(st == 409 and
           message_id(body) == "SwitchConfig.1.0.ProtectedObjectChange",
           f"protected port -> 409 ProtectedObjectChange "
           f"({st} {message_id(body)})")

    st, body = request("POST", ACT + "ApplyConfiguration",
                       {"Configuration": doc, "IfMatchGeneration": 1})
    expect(st == 412 and
           message_id(body) == "SwitchConfig.1.0.PreconditionFailed",
           f"stale IfMatchGeneration -> 412 ({st} {message_id(body)})")

    bad = dict(doc, vlans={"5000": {}})
    st, body = request("POST", ACT + "ValidateConfiguration",
                       {"Configuration": bad})
    ids = [d.get("MessageId") for d in body.get("Diagnostics", [])]
    expect(st == 200 and body.get("Valid") is False and
           "SwitchConfig.1.0.InvalidVLANId" in ids,
           f"ValidateConfiguration reports diagnostics ({ids})")

    # --- confirmed commit through Redfish -------------------------------
    cur = get(SW)[1]["Oem"]["OpenBMC"]["Configuration"]
    cur["ports"].setdefault("cage31/1", {})["description"] = "uplink A"
    st, body = request("POST", ACT + "ApplyConfiguration",
                       {"Configuration": cur, "ConfirmTimeoutSeconds": 60,
                        "IfMatchGeneration": cur["generation"]})
    pending = body.get("Generation")
    expect(st == 200 and body.get("ConfirmRequired") is True,
           f"uplink change opens a confirm window ({st} {body})")
    sw = get(SW)[1]
    expect(sw["Oem"]["OpenBMC"].get("PendingConfirmGeneration") == pending and
           sw["Status"]["Health"] == "Warning",
           "pending confirm shown on the Switch (Health Warning)")
    st, body = request("PATCH", PORT, {"Description": "blocked"})
    expect(st == 409 and message_id(body) == "SwitchConfig.1.0.ConfirmPending",
           f"writes refused while confirm pending ({st} {message_id(body)})")
    st, body = request("POST", ACT + "Confirm", {"Generation": pending})
    expect(st == 200, f"Confirm ({st} {body})")
    sw = get(SW)[1]
    expect(sw["Oem"]["OpenBMC"].get("PendingConfirmGeneration") is None and
           sw["Status"]["Health"] == "OK", "confirm cleared")
    st, body = request("POST", ACT + "Confirm", {"Generation": pending})
    expect(st == 409 and
           message_id(body) == "SwitchConfig.1.0.NoPendingConfirm",
           f"second Confirm -> 409 NoPendingConfirm ({st} {message_id(body)})")

    st, body = request("POST", ACT + "Rollback", {"Generation": gen0})
    expect(st == 200 and body.get("Generation", 0) > pending,
           f"Rollback commits the old content as a new generation ({body})")
    p = get(PORT)[1]
    expect(p.get("InterfaceEnabled") is False, "rollback restored the port")
    st, body = request("POST", ACT + "Rollback", {"Generation": 999999})
    expect(st == 404, f"rollback to unknown generation -> 404 ({st})")
finally:
    for p in reversed(procs):
        p.terminate()
    for p in procs:
        try:
            p.wait(timeout=5)
        except subprocess.TimeoutExpired:
            p.kill()

if failures:
    print(f"\n{len(failures)} failure(s); logs in {tmp}")
    sys.exit(1)
print("\nall Redfish checks passed")
