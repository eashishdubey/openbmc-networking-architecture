// SPDX-License-Identifier: Apache-2.0
#include "switchbe/swss_backend.hpp"

#include "switchcore/registry.hpp"

namespace switchbe::swss
{

using namespace switchcore;

namespace
{
Status notYet(const std::string& what)
{
    return fail(std::string(msg::NotSupported),
                "swss backend: " + what + " reads STATE_DB/COUNTERS_DB; "
                                          "not implemented");
}
} // namespace

SwssBackend::SwssBackend(std::unique_ptr<RedisClient> redis,
                         PortNameMap names) :
    redis(std::move(redis)), names(std::move(names))
{}

Capabilities SwssBackend::capabilities() const
{
    Capabilities c;
    for (auto f : {feature::SpeedConfig, feature::FecConfig, feature::AutoNeg,
                   feature::FecRS544, feature::LagLacp})
    {
        c.features.emplace(f);
    }
    c.perLaneSpeedsMbps = {10000, 25000, 50000, 100000};
    c.lagCapacity = 128;
    c.lagMemberCapacity = 32;
    return c;
}

Status SwssBackend::sync()
{
    auto next = toConfigDb(shadow, names);
    auto ops = diff(written, next);
    if (ops.empty())
    {
        return ok();
    }
    if (auto s = redis->apply(ops); !s)
    {
        return s;
    }
    written = std::move(next);
    return ok();
}

Status SwssBackend::init(const PlatformDescription&)
{
    return ok();
}

Status SwssBackend::warmReattach()
{
    // TODO: read CONFIG_DB back into `written` so the first sync() is a
    // true delta. Until then the first sync rewrites every key (no
    // data-plane effect: SONiC ignores unchanged values).
    return ok();
}

Status SwssBackend::applyBreakout(const std::string&, const std::string&)
{
    // SONiC dynamic port breakout uses BREAKOUT_CFG plus port re-creation
    // through `config interface breakout`; integrate via its DPB API.
    return fail(std::string(msg::NotSupported), "swss: breakout via DPB TODO");
}

Status SwssBackend::applyVlan(uint16_t vid, const VlanConfig& cfg)
{
    shadow.vlans[vid] = cfg;
    return sync();
}

Status SwssBackend::removeVlan(uint16_t vid)
{
    shadow.vlans.erase(vid);
    return sync();
}

Status SwssBackend::applyPort(const std::string& key, const PortConfig& cfg)
{
    if (!names.contains(key))
    {
        return fail(std::string(msg::UnknownPort), "no SONiC name for " + key);
    }
    shadow.ports[key] = cfg;
    return sync();
}

Status SwssBackend::applyLag(const std::string& name, const LagConfig& cfg)
{
    shadow.lags[name] = cfg;
    return sync();
}

Status SwssBackend::removeLag(const std::string& name)
{
    shadow.lags.erase(name);
    return sync();
}

Status SwssBackend::applyStp(const StpConfig& cfg)
{
    shadow.stp = cfg; // not projected yet (see config_db.cpp)
    return ok();
}

Result<SwitchConfig> SwssBackend::observedConfig()
{
    // Trusts CONFIG_DB as written. True observation of programmed state
    // reads APPL_DB/STATE_DB: TODO.
    return shadow;
}

Result<PortState> SwssBackend::portState(const std::string&)
{
    return std::unexpected(notYet("portState").error());
}

Result<CounterSnapshot> SwssBackend::counters(const std::string&)
{
    return std::unexpected(notYet("counters").error());
}

Result<std::vector<FdbEntry>> SwssBackend::fdb(const FdbFilter&, uint32_t,
                                               uint32_t)
{
    return std::unexpected(notYet("fdb").error());
}

Status SwssBackend::fdbFlush(const FdbFilter&)
{
    return notYet("fdbFlush");
}

void SwssBackend::subscribe(std::function<void(const BackendEvent&)>)
{
    // TODO: keyspace notifications on STATE_DB PORT_TABLE.
}

} // namespace switchbe::swss
