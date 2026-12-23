// SPDX-License-Identifier: Apache-2.0
#include "dbus_service.hpp"

#include "switchcore/json.hpp"
#include "switchcore/names.hpp"
#include "switchcore/registry.hpp"

#include <boost/asio/post.hpp>
#include <phosphor-logging/lg2.hpp>
#include <sdbusplus/exception.hpp>
#include <sdbusplus/message/native_types.hpp>

#include <cerrno>
#include <format>
#include <tuple>

namespace switchd
{

using namespace switchcore;
using AllowedList = std::vector<std::tuple<uint16_t, uint16_t>>;
using DiagList =
    std::vector<std::tuple<std::string, std::string, std::string, std::string>>;

namespace
{

/// PDI enums travel as fully qualified strings, e.g.
/// "xyz.openbmc_project.Network.Switch.Port.State.Up".
std::string pdi(std::string_view group, std::string_view value)
{
    return std::format("{}.{}.{}", ifacePrefix, group, value);
}

/// D-Bus error carrying the registry message ID in its name, so bmcweb can
/// map it 1:1 to a Redfish message ("SwitchConfig.1.0.VLANNotDefined" ->
/// "xyz.openbmc_project.Network.Switch.Error.VLANNotDefined") and the
/// human-readable text in its description.
class SwitchError final : public sdbusplus::exception::generated_exception
{
  public:
    SwitchError(std::string_view messageId, std::string message)
        : errName(std::string(ifacePrefix) + ".Error." +
                  std::string(messageId.substr(messageId.rfind('.') + 1))),
          errDescription(std::string(messageId) + ": " + std::move(message))
    {
    }
    const char* name() const noexcept override
    {
        return errName.c_str();
    }
    const char* description() const noexcept override
    {
        return errDescription.c_str();
    }
    const char* what() const noexcept override
    {
        return errDescription.c_str();
    }

  private:
    std::string errName;
    std::string errDescription;
};

[[noreturn]] void throwDbus(const std::string& messageId,
                            const std::string& message)
{
    lg2::warning("Switch request rejected: {ID} {MSG}", "ID", messageId, "MSG",
                 message);
    throw SwitchError(messageId, message);
}

/// A failed commit carries the validator's diagnostics; report the first
/// one's specific id (VLANNotDefined, ProtectedObjectChange, ...) rather
/// than the generic ValidationFailed, so clients can map it to a status.
[[noreturn]] void throwCommitFailure(const switchcore::Error& e)
{
    if (!e.diagnostics.empty())
    {
        throwDbus(e.diagnostics.front().messageId,
                  e.diagnostics.front().message);
    }
    throwDbus(e.messageId, e.message);
}

template <typename E>
E fromPdi(std::string_view value)
{
    const auto dot = value.rfind('.');
    auto v = fromString<E>(
        dot == std::string_view::npos ? value : value.substr(dot + 1));
    if (!v)
    {
        throwDbus(std::string(msg::NotSupported),
                  std::format("invalid enum value '{}'", value));
    }
    return *v;
}

AllowedList toDbus(const std::vector<VlanRange>& ranges)
{
    AllowedList out;
    for (const auto& r : ranges)
    {
        out.emplace_back(r.start, r.end);
    }
    return out;
}

std::vector<VlanRange> fromDbus(const AllowedList& list)
{
    std::vector<VlanRange> out;
    for (const auto& [s, e] : list)
    {
        out.push_back({s, e});
    }
    return out;
}

DiagList toDbus(const std::vector<Diagnostic>& diags)
{
    DiagList out;
    for (const auto& d : diags)
    {
        out.emplace_back(d.level == Diagnostic::Level::Error ? "Error"
                                                             : "Warning",
                         d.messageId, d.path, d.message);
    }
    return out;
}

} // namespace

DbusService::DbusService(std::shared_ptr<sdbusplus::asio::connection> conn,
                         CommitEngine& engine, ConfigStore& store,
                         Backend& backend, EventSink& events)
    : conn(conn), server(conn), engine(engine), store(store), backend(backend),
      events(events)
{
    addSwitchObject();
    for (const auto& key : engine.platform().portsFor(engine.running()))
    {
        addPort(key);
    }
    syncVlans();
    syncLags();
}

std::string DbusService::switchPath() const
{
    return "/xyz/openbmc_project/network/switch/" + engine.platform().switchId;
}

std::string DbusService::portPath(const std::string& key) const
{
    // "cage12/1" -> ".../port/cage12_1". Unambiguous because cage names are
    // [A-Za-z][A-Za-z0-9]* (parsePlatform enforces it) and the sub-port is
    // always the digits after the last '_'. object_path's operator/ would
    // escape this to "_63age12_2f1", which nobody can read in Redfish logs.
    auto pk = PortKey::parse(key);
    return std::format("{}/port/{}_{}", switchPath(), pk->cage, pk->subport);
}

std::string DbusService::vlanPath(uint16_t vid) const
{
    return std::format("{}/vlan/{}", switchPath(), vid);
}

std::string DbusService::lagPath(const std::string& name) const
{
    return switchPath() + "/lag/" + name;
}

void DbusService::commitChange(const std::function<void(SwitchConfig&)>& mutate)
{
    SwitchConfig candidate = engine.running();
    Result<CommitReceipt> r = std::unexpected(Error{});
    try
    {
        mutate(candidate);
        // A single-property write cannot carry a confirm timeout. Silently
        // opening a confirm window would revert the write minutes later with
        // no client expecting it, so refuse and point at Apply instead.
        // Validation errors (e.g. ProtectedObjectChange) take precedence.
        if (auto vr = engine.dryRun(candidate, {});
            vr.ok() && vr.requiresConfirm())
        {
            throwDbus(std::string(msg::ConfirmRequired),
                      "this change touches a protected object or uplink; "
                      "use Configuration.Apply with a confirm timeout");
        }
        r = engine.commit(std::move(candidate),
                          {.user = "dbus", .source = "property-set"});
    }
    catch (const sdbusplus::exception_t&)
    {
        throw;
    }
    catch (const std::exception& e)
    {
        // sdbusplus turns any other exception into a bare InvalidArgs;
        // keep the reason visible to bmcweb and the journal.
        throwDbus(std::string(msg::InternalError), e.what());
    }
    if (!r)
    {
        throwCommitFailure(r.error());
    }
    boost::asio::post(conn->get_io_context(), [this] { refresh(); });
}

void DbusService::addSwitchObject()
{
    configIface = server.add_interface(switchPath(), std::string(ifacePrefix) +
                                                         ".Configuration");
    configIface->register_property("Generation", engine.running().generation);
    configIface->register_property("PendingConfirmGeneration", uint64_t{0});
    configIface->register_property("BackendName", backend.name());

    configIface->register_method("Get", [this]
                                 { return serialize(engine.running()); });
    configIface->register_method(
        "Validate",
        [this](const std::string& doc)
        {
            auto cand = parseConfig(doc);
            if (!cand)
            {
                throwDbus(cand.error().messageId, cand.error().message);
            }
            return toDbus(engine.dryRun(*cand, {}).diagnostics);
        });
    configIface->register_method(
        "Apply",
        [this](const std::string& doc, const std::string& user,
               const std::string& source, uint32_t confirmSeconds, bool force,
               uint64_t ifMatch)
        {
            auto cand = parseConfig(doc);
            if (!cand)
            {
                throwDbus(cand.error().messageId, cand.error().message);
            }
            CommitRequest req{user, source, force,
                              std::chrono::seconds{confirmSeconds},
                              ifMatch ? std::optional{ifMatch} : std::nullopt};
            auto r = engine.commit(std::move(*cand), req);
            if (!r)
            {
                throwCommitFailure(r.error());
            }
            boost::asio::post(conn->get_io_context(), [this] { refresh(); });
            return std::make_tuple(r->generation, r->pendingConfirm);
        });
    configIface->register_method(
        "Confirm",
        [this](uint64_t generation, const std::string& user)
        {
            if (auto s = engine.confirm(generation, user); !s)
            {
                throwDbus(s.error().messageId, s.error().message);
            }
            boost::asio::post(conn->get_io_context(), [this] { refresh(); });
        });
    configIface->register_method(
        "Rollback",
        [this](uint64_t generation, const std::string& user,
               const std::string& source)
        {
            auto r =
                engine.rollbackTo(generation, {.user = user, .source = source});
            if (!r)
            {
                throwCommitFailure(r.error());
            }
            boost::asio::post(conn->get_io_context(), [this] { refresh(); });
            return r->generation;
        });
    configIface->register_method("ListGenerations",
                                 [this] { return store.generations(); });
    configIface->initialize();

    vlanCreateIface = server.add_interface(
        switchPath(), std::string(ifacePrefix) + ".VLAN.Create");
    vlanCreateIface->register_method(
        "CreateVLAN",
        [this](uint16_t vid, const std::string& name)
        {
            commitChange([&](SwitchConfig& c) { c.vlans[vid] = {name, true}; });
            return sdbusplus::object_path(vlanPath(vid));
        });
    vlanCreateIface->initialize();

    lagCreateIface = server.add_interface(
        switchPath(), std::string(ifacePrefix) + ".LAG.Create");
    lagCreateIface->register_method(
        "CreateLAG",
        [this](const std::string& name, const std::string& mode)
        {
            commitChange(
                [&](SwitchConfig& c)
                {
                    LagConfig l;
                    l.mode = fromPdi<LagMode>(mode);
                    c.lags[name] = l;
                });
            return sdbusplus::object_path(lagPath(name));
        });
    lagCreateIface->initialize();
}

void DbusService::addPort(const std::string& key)
{
    const auto path = portPath(key);
    const auto cfg = engine.running().port(key);
    auto& ifs = portIfaces[key];

    // Writable property: during refresh() we only mirror state; otherwise
    // the write becomes a one-object commit.
    //
    // Setter closures must capture only trivially copyable values.
    // sdbusplus::asio::register_property_rw() hands the same closure to two
    // callbacks as `CallbackTypeSet(f), std::move(f)` in one argument list;
    // GCC evaluates right to left, so the D-Bus Set path receives a copy of a
    // moved-from closure. A captured std::string or std::function is then
    // empty (bad_function_call). The key lives in the portIfaces node, which
    // outlives the interfaces registered here.
    const std::string* keyp = &portIfaces.find(key)->first;
    auto rw = [this, keyp]<typename T>(Iface& iface, const std::string& name,
                                       T init,
                                       void (*apply)(PortConfig&, const T&))
    {
        iface->register_property(name, init,
                                 [this, keyp, apply](const T& req, T& cur)
                                 {
                                     if (!publishing)
                                     {
                                         commitChange(
                                             [&](SwitchConfig& c)
                                             {
                                                 auto p = c.port(*keyp);
                                                 apply(p, req);
                                                 c.ports[*keyp] = p;
                                             });
                                     }
                                     cur = req;
                                     return true;
                                 });
    };

    auto port = server.add_interface(path, std::string(ifacePrefix) + ".Port");
    rw.operator()<std::string>(port, "AdminState",
                               pdi("Port.State", toString(cfg.admin)),
                               [](PortConfig& p, const std::string& v)
                               { p.admin = fromPdi<AdminState>(v); });
    rw.operator()<uint16_t>(port, "MTU", cfg.mtu,
                            [](PortConfig& p, const uint16_t& v)
                            { p.mtu = v; });
    rw.operator()<std::string>(port, "Description", cfg.description,
                               [](PortConfig& p, const std::string& v)
                               { p.description = v; });
    port->register_property("OperState", pdi("Port.OperStatus", "NotPresent"));
    port->register_property("ForwardingBlockedReasons",
                            std::vector<std::string>{});
    port->initialize();
    ifs["Port"] = port;

    auto eth =
        server.add_interface(path, std::string(ifacePrefix) + ".Port.Ethernet");
    rw.operator()<uint32_t>(eth, "SpeedMbps", cfg.speedMbps,
                            [](PortConfig& p, const uint32_t& v)
                            { p.speedMbps = v; });
    rw.operator()<std::string>(
        eth, "FEC", pdi("Port.Ethernet.FECMode", toString(cfg.fec)),
        [](PortConfig& p, const std::string& v) { p.fec = fromPdi<Fec>(v); });
    rw.operator()<bool>(eth, "AutoNegotiation", cfg.autoneg,
                        [](PortConfig& p, const bool& v) { p.autoneg = v; });
    eth->register_property("NegotiatedSpeedMbps", uint32_t{0});
    eth->initialize();
    ifs["Ethernet"] = eth;

    auto vlan =
        server.add_interface(path, std::string(ifacePrefix) + ".Port.VLAN");
    rw.operator()<std::string>(vlan, "Mode",
                               pdi("Port.VLAN.Mode", toString(cfg.l2.mode)),
                               [](PortConfig& p, const std::string& v)
                               { p.l2.mode = fromPdi<VlanMode>(v); });
    rw.operator()<uint16_t>(vlan, "AccessVLAN", cfg.l2.accessVlan,
                            [](PortConfig& p, const uint16_t& v)
                            { p.l2.accessVlan = v; });
    rw.operator()<uint16_t>(vlan, "NativeVLAN", cfg.l2.nativeVlan,
                            [](PortConfig& p, const uint16_t& v)
                            { p.l2.nativeVlan = v; });
    rw.operator()<AllowedList>(vlan, "AllowedVLANs", toDbus(cfg.l2.allowed),
                               [](PortConfig& p, const AllowedList& v)
                               { p.l2.allowed = fromDbus(v); });
    vlan->initialize();
    ifs["VLAN"] = vlan;

    auto counters =
        server.add_interface(path, std::string(ifacePrefix) + ".Port.Counters");
    counters->register_method("Get",
                              [this, key]
                              {
                                  auto snap = backend.counters(key);
                                  if (!snap)
                                  {
                                      throwDbus(snap.error().messageId,
                                                snap.error().message);
                                  }
                                  return snap->values;
                              });
    counters->initialize();
    ifs["Counters"] = counters;

    auto pk = PortKey::parse(key);
    auto assoc = server.add_interface(
        path, "xyz.openbmc_project.Association.Definitions");
    assoc->register_property(
        "Associations",
        std::vector<std::tuple<std::string, std::string, std::string>>{
            {"connected_to", "ports",
             // Same tree phosphor-transceiverd and entity-manager use:
             // .../switch/<id>/<cage>[/transceiver]
             std::format("/xyz/openbmc_project/inventory/system/switch/{}/{}",
                         engine.platform().switchId, pk ? pk->cage : "")}});
    assoc->initialize();
    ifs["Associations"] = assoc;
}

void DbusService::syncVlans()
{
    for (auto& [vid, ifaces] : vlanIfaces)
    {
        for (auto& iface : ifaces)
        {
            server.remove_interface(iface);
        }
    }
    vlanIfaces.clear();
    const auto& running = engine.running();
    for (const auto& [vid, cfg] : running.vlans)
    {
        auto iface = server.add_interface(vlanPath(vid),
                                          std::string(ifacePrefix) + ".VLAN");
        const uint16_t v = vid;
        iface->register_property("VLANId", v);
        iface->register_property(
            "Name", cfg.name,
            [this, v](const std::string& req, std::string& cur)
            {
                if (!publishing)
                {
                    commitChange([&](SwitchConfig& c)
                                 { c.vlans[v].name = req; });
                }
                cur = req;
                return true;
            });
        iface->register_property("MACLearning", cfg.learning,
                                 [this, v](const bool& req, bool& cur)
                                 {
                                     if (!publishing)
                                     {
                                         commitChange(
                                             [&](SwitchConfig& c)
                                             { c.vlans[v].learning = req; });
                                     }
                                     cur = req;
                                     return true;
                                 });
        // Read-only view; the port side is authoritative (ADR-0006).
        std::vector<sdbusplus::object_path> members;
        for (const auto& [key, p] : running.ports)
        {
            if (p.l2.carries(v))
            {
                members.emplace_back(portPath(key));
            }
        }
        iface->register_property("Members", members);
        iface->initialize();
        auto del = server.add_interface(vlanPath(vid),
                                        "xyz.openbmc_project.Object.Delete");
        del->register_method(
            "Delete", [this, v]
            { commitChange([&](SwitchConfig& c) { c.vlans.erase(v); }); });
        del->initialize();
        vlanIfaces[vid] = {iface, del};
    }
}

void DbusService::syncLags()
{
    for (auto& [name, ifaces] : lagIfaces)
    {
        for (auto& iface : ifaces)
        {
            server.remove_interface(iface);
        }
    }
    lagIfaces.clear();
    for (const auto& [name, cfg] : engine.running().lags)
    {
        auto iface = server.add_interface(lagPath(name),
                                          std::string(ifacePrefix) + ".LAG");
        // See addPort(): capture a pointer to the stable map key, never a
        // std::string, in property setters.
        lagIfaces[name];
        const std::string* np = &lagIfaces.find(name)->first;
        auto set = [this, np](auto mutate)
        { commitChange([&](SwitchConfig& c) { mutate(c.lags[*np]); }); };
        iface->register_property(
            "Mode", pdi("LAG.Mode", toString(cfg.mode)),
            [this, set](const std::string& req, std::string& cur)
            {
                if (!publishing)
                {
                    set([&](LagConfig& l) { l.mode = fromPdi<LagMode>(req); });
                }
                cur = req;
                return true;
            });
        iface->register_property(
            "LACPRate", pdi("LAG.LACPRate", toString(cfg.rate)),
            [this, set](const std::string& req, std::string& cur)
            {
                if (!publishing)
                {
                    set([&](LagConfig& l) { l.rate = fromPdi<LacpRate>(req); });
                }
                cur = req;
                return true;
            });
        iface->register_property("MinLinks", cfg.minLinks,
                                 [this, set](const uint8_t& req, uint8_t& cur)
                                 {
                                     if (!publishing)
                                     {
                                         set([&](LagConfig& l)
                                             { l.minLinks = req; });
                                     }
                                     cur = req;
                                     return true;
                                 });
        iface->register_property(
            "Members", cfg.members,
            [this, set](const std::vector<std::string>& req,
                        std::vector<std::string>& cur)
            {
                if (!publishing)
                {
                    set([&](LagConfig& l) { l.members = req; });
                }
                cur = req;
                return true;
            });
        iface->initialize();
        auto del = server.add_interface(lagPath(name),
                                        "xyz.openbmc_project.Object.Delete");
        del->register_method(
            "Delete", [this, np]
            { commitChange([&](SwitchConfig& c) { c.lags.erase(*np); }); });
        del->initialize();
        lagIfaces[name] = {iface, del};
    }
}

void DbusService::refresh()
{
    publishing = true;
    const auto& running = engine.running();
    configIface->set_property("Generation", running.generation);
    configIface->set_property("PendingConfirmGeneration",
                              engine.pending() ? engine.pending()->generation
                                               : uint64_t{0});

    // Ports appear/disappear with breakout.
    const auto keys = engine.platform().portsFor(running);
    for (auto it = portIfaces.begin(); it != portIfaces.end();)
    {
        if (std::ranges::find(keys, it->first) == keys.end())
        {
            for (auto& [n, iface] : it->second)
            {
                server.remove_interface(iface);
            }
            it = portIfaces.erase(it);
        }
        else
        {
            ++it;
        }
    }
    for (const auto& key : keys)
    {
        if (!portIfaces.contains(key))
        {
            addPort(key);
            continue;
        }
        const auto p = running.port(key);
        auto& ifs = portIfaces[key];
        ifs["Port"]->set_property("AdminState",
                                  pdi("Port.State", toString(p.admin)));
        ifs["Port"]->set_property("MTU", p.mtu);
        ifs["Port"]->set_property("Description", p.description);
        ifs["Ethernet"]->set_property("SpeedMbps", p.speedMbps);
        ifs["Ethernet"]->set_property(
            "FEC", pdi("Port.Ethernet.FECMode", toString(p.fec)));
        ifs["Ethernet"]->set_property("AutoNegotiation", p.autoneg);
        ifs["VLAN"]->set_property("Mode",
                                  pdi("Port.VLAN.Mode", toString(p.l2.mode)));
        ifs["VLAN"]->set_property("AccessVLAN", p.l2.accessVlan);
        ifs["VLAN"]->set_property("NativeVLAN", p.l2.nativeVlan);
        ifs["VLAN"]->set_property("AllowedVLANs", toDbus(p.l2.allowed));
    }
    // TODO: diff instead of rebuild to avoid InterfacesRemoved/Added churn.
    syncVlans();
    syncLags();
    publishing = false;
}

void DbusService::pollState()
{
    const auto& running = engine.running();
    for (auto& [key, ifs] : portIfaces)
    {
        auto st = backend.portState(key);
        if (!st)
        {
            continue;
        }
        ifs["Port"]->set_property("OperState",
                                  pdi("Port.OperStatus", toString(st->oper)));
        ifs["Ethernet"]->set_property("NegotiatedSpeedMbps",
                                      st->negotiatedSpeedMbps);
        std::vector<std::string> reasons;
        for (auto r : forwardingBlockedReasons(running.port(key), *st,
                                               running.lagOf(key).has_value()))
        {
            reasons.push_back(pdi("Port.BlockedReason", toString(r)));
        }
        ifs["Port"]->set_property("ForwardingBlockedReasons", reasons);
    }
}

void DbusService::onBackendEvent(const BackendEvent& e)
{
    using K = BackendEvent::Kind;
    switch (e.kind)
    {
    case K::LinkUp:
    case K::LinkDown:
    {
        auto d =
            dampener.onTransition(e.port, std::chrono::steady_clock::now());
        if (d == DampDecision::StartDampening)
        {
            events.emit({std::string(msg::PortFlapDampened),
                         EventSeverity::Warning,
                         {e.port}});
        }
        else if (d == DampDecision::Emit)
        {
            const bool uplink = engine.platform().uplinkPorts.contains(e.port);
            events.emit({std::string(e.kind == K::LinkUp ? msg::PortLinkUp
                                                         : msg::PortLinkDown),
                         e.kind == K::LinkDown && uplink
                             ? EventSeverity::Warning
                             : EventSeverity::OK,
                         {e.port, e.detail}});
        }
        break;
    }
    case K::ModuleInserted:
        events.emit({std::string(msg::TransceiverInserted),
                     EventSeverity::OK,
                     {e.port}});
        break;
    case K::ModuleRemoved:
        events.emit({std::string(msg::TransceiverRemoved),
                     EventSeverity::OK,
                     {e.port}});
        break;
    case K::AsicFault:
        events.emit(
            {std::string(msg::ASICFault), EventSeverity::Critical, {e.detail}});
        break;
    }
    pollState();
}

} // namespace switchd
