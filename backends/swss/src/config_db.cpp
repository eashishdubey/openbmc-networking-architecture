// SPDX-License-Identifier: Apache-2.0
//
// CONFIG_DB schema reference: sonic-buildimage
// src/sonic-yang-models (sonic-port, sonic-vlan, sonic-portchannel).
// Verify field names against the SONiC release you integrate with.
#include "switchbe/swss_backend.hpp"
#include "switchcore/names.hpp"

#include <algorithm>
#include <format>

namespace switchbe::swss
{

using namespace switchcore;

namespace
{

std::string sonicFec(Fec f)
{
    // SONiC: "rs" (RS-FEC, Clause 91/134 chosen by speed), "fc", "none".
    switch (f)
    {
    case Fec::RS528:
    case Fec::RS544:
        return "rs";
    case Fec::None:
        return "none";
    case Fec::Auto:
        break;
    }
    return "";
}

std::string lagName(const std::string& name)
{
    // "po12" -> "PortChannel12"
    return "PortChannel" + name.substr(2);
}

void addMembership(ConfigDb& db, const std::string& member, const L2Config& l2)
{
    auto add = [&](uint16_t vid, bool untagged)
    {
        db[std::format("VLAN_MEMBER|Vlan{}|{}", vid, member)] = {
            {"tagging_mode", untagged ? "untagged" : "tagged"}};
    };
    if (l2.mode == VlanMode::Access)
    {
        if (l2.accessVlan != 0)
        {
            add(l2.accessVlan, true);
        }
        return;
    }
    for (const auto& r : l2.allowed)
    {
        for (uint32_t v = r.start; v <= r.end; ++v)
        {
            if (v != l2.nativeVlan)
            {
                add(static_cast<uint16_t>(v), false);
            }
        }
    }
    if (l2.nativeVlan != 0)
    {
        add(l2.nativeVlan, true);
    }
}

} // namespace

ConfigDb toConfigDb(const SwitchConfig& cfg, const PortNameMap& names)
{
    ConfigDb db;
    for (const auto& [vid, v] : cfg.vlans)
    {
        db[std::format("VLAN|Vlan{}", vid)] = {{"vlanid", std::to_string(vid)}};
    }
    for (const auto& [key, sonic] : names)
    {
        const auto p = cfg.port(key);
        std::map<std::string, std::string> f{
            {"admin_status", p.admin == AdminState::Up ? "up" : "down"},
            {"mtu", std::to_string(p.mtu)},
            {"autoneg", p.autoneg ? "on" : "off"},
        };
        if (p.speedMbps != 0)
        {
            f["speed"] = std::to_string(p.speedMbps);
        }
        if (auto fec = sonicFec(p.fec); !fec.empty())
        {
            f["fec"] = fec;
        }
        if (!p.description.empty())
        {
            f["description"] = p.description;
        }
        db["PORT|" + sonic] = std::move(f);
        if (!cfg.lagOf(key))
        {
            addMembership(db, sonic, p.l2);
        }
    }
    for (const auto& [name, lag] : cfg.lags)
    {
        const auto pc = lagName(name);
        db["PORTCHANNEL|" + pc] = {
            {"admin_status", lag.admin == AdminState::Up ? "up" : "down"},
            {"min_links", std::to_string(lag.minLinks)},
            {"fast_rate", lag.rate == LacpRate::Fast ? "true" : "false"},
            {"static", lag.mode == LagMode::Static ? "true" : "false"},
        };
        for (const auto& m : lag.members)
        {
            if (auto it = names.find(m); it != names.end())
            {
                db[std::format("PORTCHANNEL_MEMBER|{}|{}", pc, it->second)] =
                    {};
            }
        }
        addMembership(db, pc, lag.l2);
    }
    // STP: SONiC community STP (STP_GLOBAL / STP_PORT) is not in every
    // release; add it behind a capability once the target release is fixed.
    return db;
}

namespace
{
bool isMemberTable(const std::string& key)
{
    return key.substr(0, key.find('|')).ends_with("_MEMBER");
}
} // namespace

std::vector<DbOp> diff(const ConfigDb& before, const ConfigDb& after)
{
    std::vector<DbOp> ops;
    // Deletes: member entries before their parents (a VLAN or PortChannel
    // with members cannot be removed). Sets: parents before members.
    for (bool members : {true, false})
    {
        for (const auto& [key, fields] : before)
        {
            if (isMemberTable(key) == members && !after.contains(key))
            {
                ops.push_back({DbOp::Kind::Del, key, {}});
            }
        }
    }
    std::vector<const ConfigDb::value_type*> sets;
    for (const auto& entry : after)
    {
        sets.push_back(&entry);
    }
    std::ranges::stable_partition(sets, [](const auto* e)
                                  { return !isMemberTable(e->first); });
    for (const auto* entry : sets)
    {
        const auto& [key, fields] = *entry;
        auto it = before.find(key);
        if (it == before.end() || it->second != fields)
        {
            if (it != before.end())
            {
                // Field removal needs a full rewrite of the hash.
                bool removed = false;
                for (const auto& [f, v] : it->second)
                {
                    removed = removed || !fields.contains(f);
                }
                if (removed)
                {
                    ops.push_back({DbOp::Kind::Del, key, {}});
                }
            }
            ops.push_back({DbOp::Kind::Set, key, fields});
        }
    }
    return ops;
}

Status MemoryRedis::apply(const std::vector<DbOp>& ops)
{
    for (const auto& op : ops)
    {
        ++writes;
        if (op.kind == DbOp::Kind::Del)
        {
            db.erase(op.key);
        }
        else
        {
            db[op.key] = op.fields;
        }
    }
    return ok();
}

} // namespace switchbe::swss
