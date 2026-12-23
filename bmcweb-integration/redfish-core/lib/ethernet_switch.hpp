// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: Copyright OpenBMC Authors
#pragma once

// Redfish for the Ethernet switch the BMC manages (phosphor-switchd).
//
// This extends bmcweb's existing Fabric model (fabric.hpp, switch_port.hpp)
// rather than defining a parallel one: an Ethernet switch is one more member
// of /redfish/v1/Fabrics/<fabric>/Switches, discovered by its
// xyz.openbmc_project.Network.Switch.Configuration interface. fabric.hpp and
// switch_port.hpp dispatch here when the switch's D-Bus path is under
// /xyz/openbmc_project/network/switch/.
//
// Writes never use per-property D-Bus Set. A PATCH with several properties
// must be one atomic change, and property order must not matter (Mode=Access
// plus AccessVLAN=10 is invalid half-applied). So every write reads the
// running document (which carries its generation), edits it, and calls
// Configuration.Apply with IfMatchGeneration: a concurrent change makes the
// write fail with 412 instead of being overwritten.

#include "bmcweb_config.h"

#include "app.hpp"
#include "async_resp.hpp"
#include "dbus_utility.hpp"
#include "error_message_utils.hpp"
#include "error_messages.hpp"
#include "generated/enums/port.hpp"
#include "generated/enums/resource.hpp"
#include "http_request.hpp"
#include "logging.hpp"
#include "query.hpp"
#include "registries/privilege_registry.hpp"
#include "utils/dbus_utils.hpp"
#include "utils/json_utils.hpp"

#include <systemd/sd-bus.h>

#include <boost/beast/http/status.hpp>
#include <boost/beast/http/verb.hpp>
#include <boost/system/error_code.hpp>
#include <boost/url/format.hpp>
#include <nlohmann/json.hpp>
#include <sdbusplus/message.hpp>
#include <sdbusplus/unpack_properties.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace redfish::ethernet_switch
{

constexpr std::string_view switchRoot = "/xyz/openbmc_project/network/switch/";
constexpr const char* configIface =
    "xyz.openbmc_project.Network.Switch.Configuration";
constexpr const char* portIface = "xyz.openbmc_project.Network.Switch.Port";
constexpr const char* ethernetIface =
    "xyz.openbmc_project.Network.Switch.Port.Ethernet";
constexpr const char* vlanIface =
    "xyz.openbmc_project.Network.Switch.Port.VLAN";
constexpr const char* countersIface =
    "xyz.openbmc_project.Network.Switch.Port.Counters";
constexpr std::string_view errorPrefix =
    "xyz.openbmc_project.Network.Switch.Error.";
constexpr std::string_view registryPrefix = "SwitchConfig.1.0.";
constexpr const char* requestSource = "redfish";

using VlanRanges = std::vector<std::tuple<uint16_t, uint16_t>>;

// ---------------------------------------------------------------------------
// Pure helpers (unit tested in ethernet_switch_test.cpp)
// ---------------------------------------------------------------------------

inline bool isEthernetSwitchPath(std::string_view path)
{
    return path.starts_with(switchRoot);
}

/// "xyz.openbmc_project.Network.Switch.Port.State.Up" -> "Up"
inline std::string_view enumLeaf(std::string_view value)
{
    const size_t dot = value.rfind('.');
    return dot == std::string_view::npos ? value : value.substr(dot + 1);
}

inline port::LinkStatus operStateToLinkStatus(std::string_view dbusValue)
{
    const std::string_view s = enumLeaf(dbusValue);
    if (s == "Up")
    {
        return port::LinkStatus::LinkUp;
    }
    if (s == "Down" || s == "LowerLayerDown" || s == "Testing")
    {
        return port::LinkStatus::LinkDown;
    }
    if (s == "NotPresent")
    {
        return port::LinkStatus::NoLink;
    }
    return port::LinkStatus::Invalid;
}

/// Redfish Port Id "cage12_1" -> configuration port key "cage12/1".
/// Cage names are [A-Za-z][A-Za-z0-9]* (enforced by phosphor-switchd), so the
/// last '_' is the only separator.
inline std::optional<std::string> portIdToKey(std::string_view id)
{
    const size_t sep = id.rfind('_');
    if (sep == std::string_view::npos || sep == 0 || sep + 1 == id.size())
    {
        return std::nullopt;
    }
    const std::string_view cage = id.substr(0, sep);
    const std::string_view sub = id.substr(sep + 1);
    if (std::isalpha(static_cast<unsigned char>(cage.front())) == 0 ||
        !std::ranges::all_of(cage,
                             [](char c) {
                                 return std::isalnum(
                                            static_cast<unsigned char>(c)) != 0;
                             }) ||
        !std::ranges::all_of(sub, [](char c) {
            return std::isdigit(static_cast<unsigned char>(c)) != 0;
        }))
    {
        return std::nullopt;
    }
    std::string key(cage);
    key += '/';
    key += sub;
    return key;
}

struct SwitchError
{
    boost::beast::http::status status =
        boost::beast::http::status::internal_server_error;
    std::string messageId; ///< full registry id; empty if not ours
    std::string message;
};

/// Map a phosphor-switchd D-Bus error to an HTTP status and registry message.
/// The daemon names errors <errorPrefix><MessageId> and describes them as
/// "SwitchConfig.1.0.<MessageId>: <text>".
inline SwitchError translateError(std::string_view name,
                                  std::string_view description)
{
    using boost::beast::http::status;
    SwitchError e;
    if (!name.starts_with(errorPrefix))
    {
        return e;
    }
    const std::string_view id = name.substr(errorPrefix.size());
    e.messageId = std::string(registryPrefix) + std::string(id);
    e.message = std::string(description);
    if (const size_t colon = description.find(": ");
        colon != std::string_view::npos &&
        description.substr(0, colon).ends_with(id))
    {
        e.message = std::string(description.substr(colon + 2));
    }

    static constexpr std::array<std::pair<std::string_view, status>, 14>
        statusById{{
            {"PreconditionFailed", status::precondition_failed},
            {"ConfirmPending", status::conflict},
            {"ConfirmRequired", status::conflict},
            {"NoPendingConfirm", status::conflict},
            {"ProtectedObjectChange", status::conflict},
            {"ManagementVLANRemoval", status::conflict},
            {"GenerationNotFound", status::not_found},
            {"BackendApplyFailed", status::internal_server_error},
            {"PersistFailed", status::internal_server_error},
            {"InternalError", status::internal_server_error},
            {"RollbackIncomplete", status::internal_server_error},
            {"ConfigurationCorrupt", status::internal_server_error},
            {"NotSupported", status::bad_request},
            {"FeatureNotSupported", status::bad_request},
        }};
    e.status = status::bad_request; // every other id is a validation error
    for (const auto& [msgId, st] : statusById)
    {
        if (msgId == id)
        {
            e.status = st;
        }
    }
    return e;
}

inline nlohmann::json::object_t makeMessage(const SwitchError& e)
{
    nlohmann::json::object_t m;
    m["@odata.type"] = "#Message.v1_1_1.Message";
    m["MessageId"] = e.messageId;
    m["Message"] = e.message;
    m["MessageArgs"] = nlohmann::json::array_t();
    m["MessageSeverity"] =
        static_cast<unsigned>(e.status) >= 500 ? "Critical" : "Warning";
    m["Resolution"] = "See the SwitchConfig message registry.";
    return m;
}

/// Report a phosphor-switchd error by name and description.
inline void reportSwitchError(crow::Response& res, std::string_view name,
                              std::string_view description)
{
    const SwitchError e = translateError(name, description);
    if (e.messageId.empty())
    {
        BMCWEB_LOG_ERROR("Unexpected D-Bus error {}: {}", name, description);
        messages::internalError(res);
        return;
    }
    res.result(e.status);
    messages::addMessageToErrorJson(res.jsonValue, makeMessage(e));
}

inline void reportDbusError(crow::Response& res,
                            const boost::system::error_code& ec,
                            const sdbusplus::message_t& msg)
{
    const sd_bus_error* err = msg.get_error();
    if (err == nullptr || err->name == nullptr)
    {
        BMCWEB_LOG_ERROR("D-Bus call to phosphor-switchd failed: {}", ec);
        messages::internalError(res);
        return;
    }
    reportSwitchError(res, err->name,
                      err->message == nullptr ? "" : err->message);
}

inline nlohmann::json::array_t vlanRangesToJson(const VlanRanges& ranges)
{
    nlohmann::json::array_t out;
    for (const auto& [start, end] : ranges)
    {
        nlohmann::json::object_t r;
        r["Start"] = start;
        r["End"] = end;
        out.emplace_back(std::move(r));
    }
    return out;
}

/// Fill Port properties from the Port and Port.Ethernet interfaces.
/// Returns false if the D-Bus data does not match the interface definition.
inline bool fillPort(nlohmann::json& j,
                     const dbus::utility::DBusPropertiesMap& portProps,
                     const dbus::utility::DBusPropertiesMap& ethProps)
{
    const std::string* admin = nullptr;
    const std::string* oper = nullptr;
    const uint16_t* mtu = nullptr;
    const std::string* description = nullptr;
    const std::vector<std::string>* blocked = nullptr;
    if (!sdbusplus::unpackPropertiesNoThrow(
            dbus_utils::UnpackErrorPrinter(), portProps, "AdminState", admin,
            "OperState", oper, "MTU", mtu, "Description", description,
            "ForwardingBlockedReasons", blocked))
    {
        return false;
    }
    const uint32_t* speed = nullptr;
    const std::string* fec = nullptr;
    const bool* autoneg = nullptr;
    const uint32_t* negotiated = nullptr;
    if (!sdbusplus::unpackPropertiesNoThrow(
            dbus_utils::UnpackErrorPrinter(), ethProps, "SpeedMbps", speed,
            "FEC", fec, "AutoNegotiation", autoneg, "NegotiatedSpeedMbps",
            negotiated))
    {
        return false;
    }

    const bool enabled = admin != nullptr && enumLeaf(*admin) == "Up";
    j["InterfaceEnabled"] = enabled;
    j["Status"]["State"] =
        enabled ? resource::State::Enabled : resource::State::Disabled;
    j["Status"]["Health"] = resource::Health::OK;
    if (oper != nullptr)
    {
        j["LinkStatus"] = operStateToLinkStatus(*oper);
    }
    if (negotiated != nullptr && *negotiated != 0)
    {
        j["CurrentSpeedGbps"] = static_cast<double>(*negotiated) / 1000.0;
    }
    if (description != nullptr && !description->empty())
    {
        j["Description"] = *description;
    }

    nlohmann::json& oem = j["Oem"]["OpenBMC"];
    oem["@odata.type"] = "#OpenBMCPort.v1_0_0.Port";
    if (mtu != nullptr)
    {
        oem["MTU"] = *mtu;
    }
    if (speed != nullptr)
    {
        oem["ConfiguredSpeedMbps"] = *speed;
    }
    if (fec != nullptr)
    {
        oem["FEC"] = enumLeaf(*fec);
    }
    if (autoneg != nullptr)
    {
        oem["AutoNegotiation"] = *autoneg;
    }
    nlohmann::json::array_t reasons;
    if (blocked != nullptr)
    {
        for (const std::string& r : *blocked)
        {
            reasons.emplace_back(enumLeaf(r));
        }
    }
    // A port that should forward but does not is the operator's first
    // question; surface it in Health, not only in an OEM list.
    if (enabled && !reasons.empty())
    {
        j["Status"]["Health"] = resource::Health::Warning;
    }
    oem["ForwardingBlockedReasons"] = std::move(reasons);
    return true;
}

/// PortMetrics from Port.Counters.Get. Keys are the contract in
/// switchcore::counterNames (RFC 2863 style); unknown keys are ignored.
inline void fillPortMetrics(
    nlohmann::json& j,
    const std::vector<std::pair<std::string, uint64_t>>& counters)
{
    static constexpr std::array<std::pair<std::string_view, std::string_view>,
                                9>
        map{{
            {"InOctets", "/RXBytes"},
            {"OutOctets", "/TXBytes"},
            {"InErrors", "/RXErrors"},
            {"OutErrors", "/TXErrors"},
            {"InPkts", "/Networking/RXFrames"},
            {"OutPkts", "/Networking/TXFrames"},
            {"InDiscards", "/Networking/RXDiscards"},
            {"OutDiscards", "/Networking/TXDiscards"},
            {"FCSErrors", "/Networking/RXFCSErrors"},
        }};
    for (const auto& [name, value] : counters)
    {
        for (const auto& [counter, pointer] : map)
        {
            if (counter == name)
            {
                j[nlohmann::json::json_pointer(std::string(pointer))] = value;
            }
        }
    }
}

/// The parts of a Port PATCH; each is applied to the port's entry in the
/// configuration document.
struct PortPatch
{
    std::optional<bool> interfaceEnabled;
    std::optional<std::string> description;
    std::optional<uint16_t> mtu;
    std::optional<std::string> vlanMode;
    std::optional<uint16_t> accessVlan;
    std::optional<uint16_t> nativeVlan;
    std::optional<std::vector<nlohmann::json::object_t>> allowedVlans;
};

/// Apply a PATCH to the configuration document. Returns the name of the first
/// invalid property, or nullopt. Semantic checks (VLAN exists, property
/// valid for mode, protected port) are the daemon's; this only shapes JSON.
inline std::optional<std::string> applyPortPatch(
    nlohmann::json& document, const std::string& portKey, const PortPatch& p)
{
    nlohmann::json& port = document["ports"][portKey];
    if (!port.is_object())
    {
        port = nlohmann::json::object(); // absent == default (ADR-0004)
    }
    if (p.interfaceEnabled)
    {
        port["admin"] = *p.interfaceEnabled ? "Up" : "Down";
    }
    if (p.description)
    {
        port["description"] = *p.description;
    }
    if (p.mtu)
    {
        port["mtu"] = *p.mtu;
    }
    nlohmann::json& l2 = port["l2"];
    if (!l2.is_object())
    {
        l2 = nlohmann::json::object();
    }
    if (p.vlanMode)
    {
        if (*p.vlanMode != "Access" && *p.vlanMode != "Trunk")
        {
            return "Oem/OpenBMC/VLAN/Mode";
        }
        // A mode change drops what the new mode does not use, so a client
        // can switch Access <-> Trunk in one PATCH without clearing the old
        // mode's fields first. Fields given in the same PATCH apply after.
        const std::string current = l2.value("mode", std::string("Access"));
        if (*p.vlanMode != current)
        {
            if (*p.vlanMode == "Trunk")
            {
                l2.erase("accessVlan");
            }
            else
            {
                l2.erase("allowed");
                l2.erase("nativeVlan");
            }
        }
        l2["mode"] = *p.vlanMode;
    }
    if (p.accessVlan)
    {
        l2["accessVlan"] = *p.accessVlan;
    }
    if (p.nativeVlan)
    {
        l2["nativeVlan"] = *p.nativeVlan;
    }
    if (p.allowedVlans)
    {
        nlohmann::json::array_t ranges;
        for (const nlohmann::json::object_t& r : *p.allowedVlans)
        {
            const auto start = r.find("Start");
            const auto end = r.find("End");
            if (r.size() != 2 || start == r.end() || end == r.end() ||
                !start->second.is_number_unsigned() ||
                !end->second.is_number_unsigned())
            {
                return "Oem/OpenBMC/VLAN/AllowedVLANs";
            }
            const uint64_t s = start->second.get<uint64_t>();
            const uint64_t e = end->second.get<uint64_t>();
            if (s < 1 || e > 4094 || s > e)
            {
                return "Oem/OpenBMC/VLAN/AllowedVLANs";
            }
            ranges.emplace_back(nlohmann::json::array_t{s, e});
        }
        l2["allowed"] = std::move(ranges);
    }
    if (l2.empty())
    {
        port.erase("l2");
    }
    return std::nullopt;
}

inline std::string requestUser(const crow::Request& req)
{
    if (req.session != nullptr && !req.session->username.empty())
    {
        return req.session->username;
    }
    return "anonymous";
}

// ---------------------------------------------------------------------------
// D-Bus plumbing
// ---------------------------------------------------------------------------

inline std::string portPath(const std::string& switchPath,
                            const std::string& portId)
{
    return switchPath + "/port/" + portId;
}

/// Read the running document, edit it, and commit it as one generation.
inline void commitEdit(
    const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
    const std::string& service, const std::string& switchPath,
    const std::string& user,
    std::function<std::optional<std::string>(nlohmann::json&)>&& edit)
{
    dbus::utility::async_method_call(
        asyncResp,
        [asyncResp, service, switchPath, user, edit = std::move(edit)](
            const boost::system::error_code& ec,
            const sdbusplus::message_t& msg, const std::string& text) {
            if (ec)
            {
                reportDbusError(asyncResp->res, ec, msg);
                return;
            }
            nlohmann::json document =
                nlohmann::json::parse(text, nullptr, false);
            if (!document.is_object() || !document.contains("generation") ||
                !document["generation"].is_number_unsigned())
            {
                BMCWEB_LOG_ERROR("phosphor-switchd returned a bad document");
                messages::internalError(asyncResp->res);
                return;
            }
            const uint64_t generation = document["generation"].get<uint64_t>();
            if (std::optional<std::string> bad = edit(document))
            {
                messages::propertyValueIncorrect(asyncResp->res, *bad,
                                                 nlohmann::json());
                return;
            }
            dbus::utility::async_method_call(
                asyncResp,
                [asyncResp](const boost::system::error_code& ec2,
                            const sdbusplus::message_t& msg2,
                            const std::tuple<uint64_t, bool>& /*result*/) {
                    if (ec2)
                    {
                        reportDbusError(asyncResp->res, ec2, msg2);
                        return;
                    }
                    asyncResp->res.result(
                        boost::beast::http::status::no_content);
                },
                service, switchPath, configIface, "Apply", document.dump(),
                user, std::string(requestSource), uint32_t{0}, false,
                generation);
        },
        service, switchPath, configIface, "Get");
}

// ---------------------------------------------------------------------------
// Switch
// ---------------------------------------------------------------------------

inline void addAction(nlohmann::json& actions, const std::string& switchUrl,
                      std::string_view name)
{
    const std::string key = "#OpenBMCSwitch." + std::string(name);
    actions["Oem"][key]["target"] =
        switchUrl + "/Actions/Oem/OpenBMCSwitch." + std::string(name);
}

inline void afterGetSwitchConfig(
    const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
    const boost::system::error_code& ec,
    const dbus::utility::DBusPropertiesMap& props)
{
    if (ec)
    {
        BMCWEB_LOG_ERROR("GetAll Configuration failed: {}", ec);
        messages::internalError(asyncResp->res);
        return;
    }
    const uint64_t* generation = nullptr;
    const uint64_t* pending = nullptr;
    const std::string* backend = nullptr;
    if (!sdbusplus::unpackPropertiesNoThrow(
            dbus_utils::UnpackErrorPrinter(), props, "Generation", generation,
            "PendingConfirmGeneration", pending, "BackendName", backend))
    {
        messages::internalError(asyncResp->res);
        return;
    }
    nlohmann::json& oem = asyncResp->res.jsonValue["Oem"]["OpenBMC"];
    oem["@odata.type"] = "#OpenBMCSwitch.v1_0_0.Switch";
    if (generation != nullptr)
    {
        oem["ConfigurationGeneration"] = *generation;
    }
    if (pending != nullptr)
    {
        oem["PendingConfirmGeneration"] =
            *pending == 0 ? nlohmann::json(nullptr) : nlohmann::json(*pending);
        if (*pending != 0)
        {
            asyncResp->res.jsonValue["Status"]["Health"] =
                resource::Health::Warning;
        }
    }
    if (backend != nullptr)
    {
        oem["Backend"] = *backend;
    }
}

/// GET /redfish/v1/Fabrics/<fabric>/Switches/<switch> for an Ethernet switch.
/// Called by fabric.hpp once the switch has been found.
inline void handleSwitchGet(
    const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
    const std::string& fabricId, const std::string& switchId,
    const std::string& switchPath, const std::string& service)
{
    const std::string url =
        boost::urls::format("/redfish/v1/Fabrics/{}/Switches/{}", fabricId,
                            switchId)
            .buffer();
    nlohmann::json& j = asyncResp->res.jsonValue;
    j["@odata.type"] = "#Switch.v1_7_0.Switch";
    j["@odata.id"] = url;
    j["Id"] = switchId;
    j["Name"] = switchId;
    j["SwitchType"] = "Ethernet";
    j["Status"]["State"] = resource::State::Enabled;
    j["Status"]["Health"] = resource::Health::OK;
    j["Ports"]["@odata.id"] = url + "/Ports";

    nlohmann::json& actions = j["Actions"];
    for (std::string_view a :
         {"ValidateConfiguration", "ApplyConfiguration", "Confirm", "Rollback"})
    {
        addAction(actions, url, a);
    }

    dbus::utility::getAllProperties(
        service, switchPath, configIface,
        std::bind_front(afterGetSwitchConfig, asyncResp));

    // The running document, so a client can edit and ApplyConfiguration it.
    dbus::utility::async_method_call(
        asyncResp,
        [asyncResp](const boost::system::error_code& ec,
                    const std::string& text) {
            if (ec)
            {
                BMCWEB_LOG_ERROR("Configuration.Get failed: {}", ec);
                messages::internalError(asyncResp->res);
                return;
            }
            nlohmann::json doc = nlohmann::json::parse(text, nullptr, false);
            if (doc.is_discarded())
            {
                messages::internalError(asyncResp->res);
                return;
            }
            asyncResp->res.jsonValue["Oem"]["OpenBMC"]["Configuration"] =
                std::move(doc);
        },
        service, switchPath, configIface, "Get");
}

// ---------------------------------------------------------------------------
// Ports
// ---------------------------------------------------------------------------

inline void handlePortCollectionGet(
    const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
    const std::string& fabricId, const std::string& switchId,
    const std::string& switchPath)
{
    constexpr std::array<std::string_view, 1> ifaces{portIface};
    dbus::utility::getSubTreePaths(
        switchPath + "/port", 1, ifaces,
        [asyncResp, fabricId,
         switchId](const boost::system::error_code& ec,
                   const dbus::utility::MapperGetSubTreePathsResponse& paths) {
            if (ec && ec.value() != EBADR)
            {
                BMCWEB_LOG_ERROR("GetSubTreePaths for ports failed: {}", ec);
                messages::internalError(asyncResp->res);
                return;
            }
            nlohmann::json& j = asyncResp->res.jsonValue;
            j["@odata.type"] = "#PortCollection.PortCollection";
            j["@odata.id"] = boost::urls::format(
                "/redfish/v1/Fabrics/{}/Switches/{}/Ports", fabricId, switchId);
            j["Name"] = switchId + " Port Collection";
            std::vector<std::string> names;
            for (const std::string& p : paths)
            {
                names.emplace_back(sdbusplus::object_path(p).filename());
            }
            std::ranges::sort(names);
            nlohmann::json::array_t members;
            for (const std::string& name : names)
            {
                nlohmann::json::object_t m;
                m["@odata.id"] = boost::urls::format(
                    "/redfish/v1/Fabrics/{}/Switches/{}/Ports/{}", fabricId,
                    switchId, name);
                members.emplace_back(std::move(m));
            }
            j["Members@odata.count"] = members.size();
            j["Members"] = std::move(members);
        });
}

template <typename T>
inline void getVlanProperty(const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
                            const std::string& service, const std::string& path,
                            const std::string& property,
                            std::function<nlohmann::json(const T&)> toJson)
{
    // Typed reads: bmcweb's DbusVariantType has no a(qq), so a GetAll of
    // Port.VLAN would fail to decode.
    dbus::utility::getProperty<T>(
        service, path, vlanIface, property,
        [asyncResp, property, toJson = std::move(toJson)](
            const boost::system::error_code& ec, const T& value) {
            if (ec)
            {
                BMCWEB_LOG_ERROR("Get {} failed: {}", property, ec);
                messages::internalError(asyncResp->res);
                return;
            }
            asyncResp->res.jsonValue["Oem"]["OpenBMC"]["VLAN"][property] =
                toJson(value);
        });
}

inline void handlePortGet(const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
                          const std::string& fabricId,
                          const std::string& switchId,
                          const std::string& switchPath,
                          const std::string& service, const std::string& portId)
{
    const std::optional<std::string> key = portIdToKey(portId);
    if (!key)
    {
        messages::resourceNotFound(asyncResp->res, "Port", portId);
        return;
    }
    const std::string path = portPath(switchPath, portId);
    dbus::utility::getAllProperties(
        service, path, portIface,
        [asyncResp, fabricId, switchId, service, path, portId,
         key = *key](const boost::system::error_code& ec,
                     const dbus::utility::DBusPropertiesMap& portProps) {
            if (ec)
            {
                // Unknown object or interface on our own service: no port.
                BMCWEB_LOG_DEBUG("Port {} not found: {}", portId, ec);
                messages::resourceNotFound(asyncResp->res, "Port", portId);
                return;
            }
            dbus::utility::getAllProperties(
                service, path, ethernetIface,
                [asyncResp, fabricId, switchId, portId, key,
                 portProps](const boost::system::error_code& ec2,
                            const dbus::utility::DBusPropertiesMap& ethProps) {
                    if (ec2)
                    {
                        BMCWEB_LOG_ERROR("GetAll Port.Ethernet failed: {}",
                                         ec2);
                        messages::internalError(asyncResp->res);
                        return;
                    }
                    nlohmann::json& j = asyncResp->res.jsonValue;
                    j["@odata.type"] = "#Port.v1_4_0.Port";
                    j["@odata.id"] = boost::urls::format(
                        "/redfish/v1/Fabrics/{}/Switches/{}/Ports/{}", fabricId,
                        switchId, portId);
                    j["Id"] = portId;
                    j["Name"] = std::format("{} {} Port", switchId, portId);
                    j["PortId"] = key;
                    j["PortProtocol"] = "Ethernet";
                    j["Metrics"]["@odata.id"] = boost::urls::format(
                        "/redfish/v1/Fabrics/{}/Switches/{}/Ports/{}/Metrics",
                        fabricId, switchId, portId);
                    if (!fillPort(j, portProps, ethProps))
                    {
                        messages::internalError(asyncResp->res);
                    }
                });
            getVlanProperty<std::string>(
                asyncResp, service, path, "Mode", [](const std::string& v) {
                    return nlohmann::json(enumLeaf(v));
                });
            getVlanProperty<uint16_t>(
                asyncResp, service, path, "AccessVLAN",
                [](const uint16_t& v) { return nlohmann::json(v); });
            getVlanProperty<uint16_t>(
                asyncResp, service, path, "NativeVLAN",
                [](const uint16_t& v) { return nlohmann::json(v); });
            getVlanProperty<VlanRanges>(
                asyncResp, service, path, "AllowedVLANs",
                [](const VlanRanges& v) {
                    return nlohmann::json(vlanRangesToJson(v));
                });
        });
}

inline void handlePortMetricsGet(
    const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
    const std::string& fabricId, const std::string& switchId,
    const std::string& switchPath, const std::string& service,
    const std::string& portId)
{
    if (!portIdToKey(portId))
    {
        messages::resourceNotFound(asyncResp->res, "Port", portId);
        return;
    }
    dbus::utility::async_method_call(
        asyncResp,
        [asyncResp, fabricId, switchId, portId](
            const boost::system::error_code& ec,
            const std::vector<std::pair<std::string, uint64_t>>& counters) {
            if (ec)
            {
                BMCWEB_LOG_DEBUG("Counters.Get for {} failed: {}", portId, ec);
                messages::resourceNotFound(asyncResp->res, "Port", portId);
                return;
            }
            nlohmann::json& j = asyncResp->res.jsonValue;
            j["@odata.type"] = "#PortMetrics.v1_3_0.PortMetrics";
            j["@odata.id"] = boost::urls::format(
                "/redfish/v1/Fabrics/{}/Switches/{}/Ports/{}/Metrics", fabricId,
                switchId, portId);
            j["Id"] = "Metrics";
            j["Name"] = std::format("{} {} Port Metrics", switchId, portId);
            fillPortMetrics(j, counters);
        },
        service, portPath(switchPath, portId), countersIface, "Get");
}

inline void handlePortPatch(const crow::Request& req,
                            const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
                            const std::string& switchPath,
                            const std::string& service,
                            const std::string& portId)
{
    const std::optional<std::string> key = portIdToKey(portId);
    if (!key)
    {
        messages::resourceNotFound(asyncResp->res, "Port", portId);
        return;
    }
    PortPatch p;
    if (!json_util::readJsonPatch(                           //
            req, asyncResp->res,                             //
            "Description", p.description,                    //
            "InterfaceEnabled", p.interfaceEnabled,          //
            "Oem/OpenBMC/MTU", p.mtu,                        //
            "Oem/OpenBMC/VLAN/AccessVLAN", p.accessVlan,     //
            "Oem/OpenBMC/VLAN/AllowedVLANs", p.allowedVlans, //
            "Oem/OpenBMC/VLAN/Mode", p.vlanMode,             //
            "Oem/OpenBMC/VLAN/NativeVLAN", p.nativeVlan      //
            ))
    {
        return;
    }
    commitEdit(asyncResp, service, switchPath, requestUser(req),
               [key = *key, p](nlohmann::json& doc) {
                   return applyPortPatch(doc, key, p);
               });
}

// ---------------------------------------------------------------------------
// OEM actions
// ---------------------------------------------------------------------------

inline void handleValidate(const crow::Request& req,
                           const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
                           const std::string& switchPath,
                           const std::string& service)
{
    nlohmann::json::object_t document;
    if (!json_util::readJsonAction(req, asyncResp->res, "Configuration",
                                   document))
    {
        return;
    }
    using Diags = std::vector<
        std::tuple<std::string, std::string, std::string, std::string>>;
    dbus::utility::async_method_call(
        asyncResp,
        [asyncResp](const boost::system::error_code& ec,
                    const sdbusplus::message_t& msg, const Diags& diags) {
            if (ec)
            {
                reportDbusError(asyncResp->res, ec, msg);
                return;
            }
            nlohmann::json::array_t out;
            bool valid = true;
            for (const auto& [severity, id, path, text] : diags)
            {
                nlohmann::json::object_t d;
                d["Severity"] = severity;
                d["MessageId"] = id;
                d["Path"] = path;
                d["Message"] = text;
                valid = valid && severity != "Error";
                out.emplace_back(std::move(d));
            }
            asyncResp->res.jsonValue["Valid"] = valid;
            asyncResp->res.jsonValue["Diagnostics"] = std::move(out);
        },
        service, switchPath, configIface, "Validate",
        nlohmann::json(document).dump());
}

inline void handleApply(const crow::Request& req,
                        const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
                        const std::string& switchPath,
                        const std::string& service)
{
    nlohmann::json::object_t document;
    std::optional<uint32_t> confirmSeconds;
    std::optional<bool> force;
    std::optional<uint64_t> ifMatch;
    if (!json_util::readJsonAction(                  //
            req, asyncResp->res,                     //
            "Configuration", document,               //
            "ConfirmTimeoutSeconds", confirmSeconds, //
            "Force", force,                          //
            "IfMatchGeneration", ifMatch             //
            ))
    {
        return;
    }
    dbus::utility::async_method_call(
        asyncResp,
        [asyncResp](const boost::system::error_code& ec,
                    const sdbusplus::message_t& msg,
                    const std::tuple<uint64_t, bool>& result) {
            if (ec)
            {
                reportDbusError(asyncResp->res, ec, msg);
                return;
            }
            asyncResp->res.jsonValue["Generation"] = std::get<0>(result);
            asyncResp->res.jsonValue["ConfirmRequired"] = std::get<1>(result);
        },
        service, switchPath, configIface, "Apply",
        nlohmann::json(document).dump(), requestUser(req),
        std::string(requestSource), confirmSeconds.value_or(0),
        force.value_or(false), ifMatch.value_or(0));
}

inline void handleConfirm(const crow::Request& req,
                          const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
                          const std::string& switchPath,
                          const std::string& service)
{
    uint64_t generation = 0;
    if (!json_util::readJsonAction(req, asyncResp->res, "Generation",
                                   generation))
    {
        return;
    }
    dbus::utility::async_method_call(
        asyncResp,
        [asyncResp](const boost::system::error_code& ec,
                    const sdbusplus::message_t& msg) {
            if (ec)
            {
                reportDbusError(asyncResp->res, ec, msg);
                return;
            }
            messages::success(asyncResp->res);
        },
        service, switchPath, configIface, "Confirm", generation,
        requestUser(req));
}

inline void handleRollback(const crow::Request& req,
                           const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
                           const std::string& switchPath,
                           const std::string& service)
{
    uint64_t generation = 0;
    if (!json_util::readJsonAction(req, asyncResp->res, "Generation",
                                   generation))
    {
        return;
    }
    dbus::utility::async_method_call(
        asyncResp,
        [asyncResp](const boost::system::error_code& ec,
                    const sdbusplus::message_t& msg, uint64_t newGeneration) {
            if (ec)
            {
                reportDbusError(asyncResp->res, ec, msg);
                return;
            }
            asyncResp->res.jsonValue["Generation"] = newGeneration;
        },
        service, switchPath, configIface, "Rollback", generation,
        requestUser(req), std::string(requestSource));
}

// ---------------------------------------------------------------------------
// Discovery and write routes. GET routes are upstream's (fabric.hpp,
// switch_port.hpp), which dispatch to the handlers above.
// ---------------------------------------------------------------------------

using SwitchCallback = std::function<void(const std::string& switchPath,
                                          const std::string& service)>;

inline void afterGetEthernetSwitches(
    const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
    const std::string& switchId, const SwitchCallback& callback,
    const boost::system::error_code& ec,
    const dbus::utility::MapperGetSubTreeResponse& subtree)
{
    if (ec && ec.value() != EBADR)
    {
        BMCWEB_LOG_ERROR("GetSubTree for switches failed: {}", ec);
        messages::internalError(asyncResp->res);
        return;
    }
    for (const auto& [path, services] : subtree)
    {
        if (sdbusplus::object_path(path).filename() == switchId &&
            !services.empty())
        {
            callback(path, services.front().first);
            return;
        }
    }
    messages::resourceNotFound(asyncResp->res, "Switch", switchId);
}

/// Find an Ethernet switch managed by phosphor-switchd. Only these accept
/// writes; a PCIe switch (upstream's model) is read-only and reads as
/// not found here.
inline void getEthernetSwitch(
    const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
    const std::string& fabricId, const std::string& switchId,
    SwitchCallback&& callback)
{
    if (fabricId != BMCWEB_REDFISH_FABRIC_URI_NAME)
    {
        messages::resourceNotFound(asyncResp->res, "Fabric", fabricId);
        return;
    }
    constexpr std::array<std::string_view, 1> ifaces{configIface};
    dbus::utility::getSubTree(
        std::string(switchRoot.substr(0, switchRoot.size() - 1)), 1, ifaces,
        std::bind_front(afterGetEthernetSwitches, asyncResp, switchId,
                        std::move(callback)));
}

using ActionHandler = void (*)(const crow::Request&,
                               const std::shared_ptr<bmcweb::AsyncResp>&,
                               const std::string&, const std::string&);

inline void handleSwitchAction(
    ActionHandler handler, App& app, const crow::Request& req,
    const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
    const std::string& fabricId, const std::string& switchId)
{
    if (!redfish::setUpRedfishRoute(app, req, asyncResp))
    {
        return;
    }
    // The request outlives this frame only through the callback; copy what
    // the handler needs from it now.
    auto reqCopy = std::make_shared<crow::Request>(req.copy());
    getEthernetSwitch(asyncResp, fabricId, switchId,
                      [handler, reqCopy, asyncResp](const std::string& path,
                                                    const std::string& svc) {
                          handler(*reqCopy, asyncResp, path, svc);
                      });
}

inline void handlePortPatchRoute(
    App& app, const crow::Request& req,
    const std::shared_ptr<bmcweb::AsyncResp>& asyncResp,
    const std::string& fabricId, const std::string& switchId,
    const std::string& portId)
{
    if (!redfish::setUpRedfishRoute(app, req, asyncResp))
    {
        return;
    }
    auto reqCopy = std::make_shared<crow::Request>(req.copy());
    getEthernetSwitch(
        asyncResp, fabricId, switchId,
        [reqCopy, asyncResp,
         portId](const std::string& path, const std::string& svc) {
            handlePortPatch(*reqCopy, asyncResp, path, svc, portId);
        });
}

} // namespace redfish::ethernet_switch

namespace redfish
{
inline void requestRoutesEthernetSwitch(App& app)
{
    BMCWEB_ROUTE(app, "/redfish/v1/Fabrics/<str>/Switches/<str>/Ports/<str>/")
        .privileges(redfish::privileges::patchPort)
        .methods(boost::beast::http::verb::patch)(std::bind_front(
            ethernet_switch::handlePortPatchRoute, std::ref(app)));

    BMCWEB_ROUTE(app, "/redfish/v1/Fabrics/<str>/Switches/<str>/Actions/Oem/"
                      "OpenBMCSwitch.ValidateConfiguration/")
        .privileges(redfish::privileges::postSwitch)
        .methods(boost::beast::http::verb::post)(
            std::bind_front(ethernet_switch::handleSwitchAction,
                            &ethernet_switch::handleValidate, std::ref(app)));

    BMCWEB_ROUTE(app, "/redfish/v1/Fabrics/<str>/Switches/<str>/Actions/Oem/"
                      "OpenBMCSwitch.ApplyConfiguration/")
        .privileges(redfish::privileges::postSwitch)
        .methods(boost::beast::http::verb::post)(
            std::bind_front(ethernet_switch::handleSwitchAction,
                            &ethernet_switch::handleApply, std::ref(app)));

    BMCWEB_ROUTE(app, "/redfish/v1/Fabrics/<str>/Switches/<str>/Actions/Oem/"
                      "OpenBMCSwitch.Confirm/")
        .privileges(redfish::privileges::postSwitch)
        .methods(boost::beast::http::verb::post)(
            std::bind_front(ethernet_switch::handleSwitchAction,
                            &ethernet_switch::handleConfirm, std::ref(app)));

    BMCWEB_ROUTE(app, "/redfish/v1/Fabrics/<str>/Switches/<str>/Actions/Oem/"
                      "OpenBMCSwitch.Rollback/")
        .privileges(redfish::privileges::postSwitch)
        .methods(boost::beast::http::verb::post)(
            std::bind_front(ethernet_switch::handleSwitchAction,
                            &ethernet_switch::handleRollback, std::ref(app)));
}
} // namespace redfish
