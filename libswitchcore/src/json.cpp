// SPDX-License-Identifier: Apache-2.0
#include "switchcore/json.hpp"

#include "switchcore/names.hpp"
#include "switchcore/registry.hpp"

#include <algorithm>
#include <cctype>

#include <nlohmann/json.hpp>

#include <charconv>
#include <format>
#include <initializer_list>
#include <stdexcept>

namespace switchcore
{

using nlohmann::json;

namespace
{

struct ParseError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

void allowOnly(const json& j, std::string_view where,
               std::initializer_list<std::string_view> keys)
{
    if (!j.is_object())
    {
        throw ParseError(std::format("{}: expected an object", where));
    }
    for (const auto& [k, v] : j.items())
    {
        bool known = false;
        for (auto allowed : keys)
        {
            known = known || allowed == k;
        }
        if (!known)
        {
            throw ParseError(std::format("{}: unknown property '{}'", where, k));
        }
    }
}

template <typename E>
E enumField(const json& j, const char* key, E def, std::string_view where)
{
    if (!j.contains(key))
    {
        return def;
    }
    auto s = j.at(key).get<std::string>();
    auto v = fromString<E>(s);
    if (!v)
    {
        throw ParseError(
            std::format("{}: invalid value '{}' for {}", where, s, key));
    }
    return *v;
}

template <typename T>
T field(const json& j, const char* key, T def)
{
    return j.contains(key) ? j.at(key).get<T>() : def;
}

// --- to JSON -----------------------------------------------------------------

json stormRuleToJson(const StormRule& r)
{
    return {{"unit", toString(r.unit)}, {"rate", r.rate}};
}

json l2ToJson(const L2Config& l2)
{
    json j{{"mode", toString(l2.mode)},
           {"accessVlan", l2.accessVlan},
           {"nativeVlan", l2.nativeVlan},
           {"allowed", json::array()},
           {"stpEdge", l2.stpEdge},
           {"bpduGuard", l2.bpduGuard}};
    for (const auto& r : l2.allowed)
    {
        j["allowed"].push_back({r.start, r.end});
    }
    if (l2.storm)
    {
        json s = json::object();
        if (l2.storm->broadcast)
        {
            s["broadcast"] = stormRuleToJson(*l2.storm->broadcast);
        }
        if (l2.storm->unknownUnicast)
        {
            s["unknownUnicast"] = stormRuleToJson(*l2.storm->unknownUnicast);
        }
        if (l2.storm->multicast)
        {
            s["multicast"] = stormRuleToJson(*l2.storm->multicast);
        }
        j["storm"] = s;
    }
    return j;
}

// --- from JSON ---------------------------------------------------------------

StormRule stormRuleFromJson(const json& j, std::string_view where)
{
    allowOnly(j, where, {"unit", "rate"});
    return {enumField(j, "unit", RateUnit::PPS, where),
            field<uint32_t>(j, "rate", 0)};
}

L2Config l2FromJson(const json& j, std::string_view where)
{
    allowOnly(j, where,
              {"mode", "accessVlan", "nativeVlan", "allowed", "stpEdge",
               "bpduGuard", "storm"});
    L2Config l2;
    l2.mode = enumField(j, "mode", VlanMode::Access, where);
    l2.accessVlan = field<uint16_t>(j, "accessVlan", 0);
    l2.nativeVlan = field<uint16_t>(j, "nativeVlan", 0);
    if (j.contains("allowed"))
    {
        for (const auto& r : j.at("allowed"))
        {
            if (!r.is_array() || r.size() != 2)
            {
                throw ParseError(std::format(
                    "{}: allowed entries must be [start, end] pairs", where));
            }
            l2.allowed.push_back({r[0].get<uint16_t>(), r[1].get<uint16_t>()});
        }
    }
    l2.stpEdge = field<bool>(j, "stpEdge", false);
    l2.bpduGuard = field<bool>(j, "bpduGuard", false);
    if (j.contains("storm"))
    {
        const auto& s = j.at("storm");
        const std::string w = std::string(where) + ".storm";
        allowOnly(s, w, {"broadcast", "unknownUnicast", "multicast"});
        StormControl sc;
        if (s.contains("broadcast"))
        {
            sc.broadcast = stormRuleFromJson(s.at("broadcast"), w);
        }
        if (s.contains("unknownUnicast"))
        {
            sc.unknownUnicast = stormRuleFromJson(s.at("unknownUnicast"), w);
        }
        if (s.contains("multicast"))
        {
            sc.multicast = stormRuleFromJson(s.at("multicast"), w);
        }
        l2.storm = sc;
    }
    return l2;
}

uint16_t parseVid(const std::string& s, std::string_view where)
{
    unsigned v = 0;
    auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || p != s.data() + s.size() || v > 0xFFFF)
    {
        throw ParseError(std::format("{}: invalid VLAN key '{}'", where, s));
    }
    return static_cast<uint16_t>(v);
}

SwitchConfig configFromJson(const json& j)
{
    allowOnly(j, "config",
              {"$schema", "schemaVersion", "generation", "breakout", "ports",
               "vlans", "lags", "stp"});
    SwitchConfig cfg;
    cfg.schemaVersion = field<uint32_t>(j, "schemaVersion", 0);
    if (cfg.schemaVersion != SwitchConfig::kSchemaVersion)
    {
        throw std::invalid_argument(
            std::format("schemaVersion {} is not supported (expected {})",
                        cfg.schemaVersion, SwitchConfig::kSchemaVersion));
    }
    cfg.generation = field<uint64_t>(j, "generation", 0);
    if (j.contains("breakout"))
    {
        cfg.breakout =
            j.at("breakout").get<std::map<std::string, std::string>>();
    }
    if (j.contains("ports"))
    {
        for (const auto& [key, p] : j.at("ports").items())
        {
            const std::string w = "ports/" + key;
            allowOnly(p, w,
                      {"admin", "speedMbps", "fec", "autoneg", "mtu",
                       "description", "l2"});
            PortConfig pc;
            pc.admin = enumField(p, "admin", AdminState::Down, w);
            pc.speedMbps = field<uint32_t>(p, "speedMbps", 0);
            pc.fec = enumField(p, "fec", Fec::Auto, w);
            pc.autoneg = field<bool>(p, "autoneg", false);
            pc.mtu = field<uint16_t>(p, "mtu", 9100);
            pc.description = field<std::string>(p, "description", "");
            if (p.contains("l2"))
            {
                pc.l2 = l2FromJson(p.at("l2"), w + ".l2");
            }
            cfg.ports.emplace(key, std::move(pc));
        }
    }
    if (j.contains("vlans"))
    {
        for (const auto& [key, v] : j.at("vlans").items())
        {
            const std::string w = "vlans/" + key;
            allowOnly(v, w, {"name", "learning"});
            cfg.vlans.emplace(parseVid(key, w),
                              VlanConfig{field<std::string>(v, "name", ""),
                                         field<bool>(v, "learning", true)});
        }
    }
    if (j.contains("lags"))
    {
        for (const auto& [name, l] : j.at("lags").items())
        {
            const std::string w = "lags/" + name;
            allowOnly(l, w,
                      {"mode", "rate", "admin", "minLinks", "members", "l2"});
            LagConfig lc;
            lc.mode = enumField(l, "mode", LagMode::LACP, w);
            lc.rate = enumField(l, "rate", LacpRate::Slow, w);
            lc.admin = enumField(l, "admin", AdminState::Up, w);
            lc.minLinks = field<uint8_t>(l, "minLinks", 1);
            lc.members = field<std::vector<std::string>>(l, "members", {});
            if (l.contains("l2"))
            {
                lc.l2 = l2FromJson(l.at("l2"), w + ".l2");
            }
            cfg.lags.emplace(name, std::move(lc));
        }
    }
    if (j.contains("stp"))
    {
        const auto& s = j.at("stp");
        allowOnly(s, "stp",
                  {"protocol", "bridgePriority", "helloTime", "forwardDelay",
                   "maxAge"});
        cfg.stp.protocol = enumField(s, "protocol", StpProtocol::RSTP, "stp");
        cfg.stp.bridgePriority = field<uint16_t>(s, "bridgePriority", 32768);
        cfg.stp.helloTime = field<uint8_t>(s, "helloTime", 2);
        cfg.stp.forwardDelay = field<uint8_t>(s, "forwardDelay", 15);
        cfg.stp.maxAge = field<uint8_t>(s, "maxAge", 20);
    }
    return cfg;
}

} // namespace

std::string serialize(const SwitchConfig& cfg)
{
    json j;
    j["schemaVersion"] = cfg.schemaVersion;
    j["generation"] = cfg.generation;
    j["breakout"] = cfg.breakout;
    j["ports"] = json::object();
    for (const auto& [key, p] : cfg.ports)
    {
        j["ports"][key] = {{"admin", toString(p.admin)},
                           {"speedMbps", p.speedMbps},
                           {"fec", toString(p.fec)},
                           {"autoneg", p.autoneg},
                           {"mtu", p.mtu},
                           {"description", p.description},
                           {"l2", l2ToJson(p.l2)}};
    }
    j["vlans"] = json::object();
    for (const auto& [vid, v] : cfg.vlans)
    {
        j["vlans"][std::to_string(vid)] = {{"name", v.name},
                                           {"learning", v.learning}};
    }
    j["lags"] = json::object();
    for (const auto& [name, l] : cfg.lags)
    {
        j["lags"][name] = {{"mode", toString(l.mode)},
                           {"rate", toString(l.rate)},
                           {"admin", toString(l.admin)},
                           {"minLinks", l.minLinks},
                           {"members", l.members},
                           {"l2", l2ToJson(l.l2)}};
    }
    j["stp"] = {{"protocol", toString(cfg.stp.protocol)},
                {"bridgePriority", cfg.stp.bridgePriority},
                {"helloTime", cfg.stp.helloTime},
                {"forwardDelay", cfg.stp.forwardDelay},
                {"maxAge", cfg.stp.maxAge}};
    return j.dump(2) + "\n";
}

Result<SwitchConfig> parseConfig(std::string_view text)
{
    try
    {
        return configFromJson(json::parse(text));
    }
    catch (const std::invalid_argument& e)
    {
        return fail(std::string(msg::SchemaVersionUnsupported), e.what());
    }
    catch (const std::exception& e)
    {
        return fail(std::string(msg::ConfigParseError), e.what());
    }
}

Result<PlatformDescription> parsePlatform(std::string_view text)
{
    try
    {
        auto j = json::parse(text);
        allowOnly(j, "platform",
                  {"$schema", "switchId", "managementVlan", "protectedPorts",
                   "uplinkPorts", "cages"});
        PlatformDescription p;
        p.switchId = field<std::string>(j, "switchId", "tor0");
        p.managementVlan = field<uint16_t>(j, "managementVlan", 0);
        p.protectedPorts =
            field<std::set<std::string>>(j, "protectedPorts", {});
        p.uplinkPorts = field<std::set<std::string>>(j, "uplinkPorts", {});
        for (const auto& [name, c] : j.at("cages").items())
        {
            const std::string w = "cages/" + name;
            // Cage names become D-Bus path elements and Redfish Ids.
            const bool nameOk =
                !name.empty() && std::isalpha(static_cast<unsigned char>(name[0])) &&
                std::ranges::all_of(name, [](char ch) {
                    return std::isalnum(static_cast<unsigned char>(ch)) != 0;
                });
            if (!nameOk)
            {
                throw ParseError(std::format(
                    "{}: cage names must match [A-Za-z][A-Za-z0-9]*", w));
            }
            allowOnly(c, w, {"type", "lanes", "breakoutModes"});
            CageInfo info;
            info.type = enumField(c, "type", PortType::FrontPanel, w);
            info.lanes = field<uint8_t>(c, "lanes", 4);
            info.breakoutModes =
                field<std::vector<std::string>>(c, "breakoutModes", {});
            for (const auto& m : info.breakoutModes)
            {
                if (!BreakoutMode::parse(m))
                {
                    throw ParseError(
                        std::format("{}: invalid breakout mode '{}'", w, m));
                }
            }
            p.cages.emplace(name, std::move(info));
        }
        return p;
    }
    catch (const std::exception& e)
    {
        return fail(std::string(msg::ConfigParseError), e.what());
    }
}

} // namespace switchcore
