// SPDX-License-Identifier: Apache-2.0
//
// SONiC SWSS backend: the BMC's document is authoritative and is projected
// into SONiC CONFIG_DB on the switch CPU; SONiC's orchagent/syncd program
// the ASIC (ADR-0003, "NOS-integrated" variant).
//
// Two-sources-of-truth rule: SONiC's own `config save` must be disabled on
// the switch CPU; this backend rewrites CONFIG_DB from the BMC's document.
#pragma once

#include "switchcore/backend.hpp"

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace switchbe::swss
{

/// "TABLE|key" -> field -> value, e.g. "PORT|Ethernet0" -> {"mtu": "9100"}.
using ConfigDb = std::map<std::string, std::map<std::string, std::string>>;

/// Port key -> SONiC port name ("cage1/1" -> "Ethernet0").
using PortNameMap = std::map<std::string, std::string>;

/// Pure projection of the BMC document into CONFIG_DB tables.
ConfigDb toConfigDb(const switchcore::SwitchConfig& cfg,
                    const PortNameMap& names);

struct DbOp
{
    enum class Kind
    {
        Set,
        Del,
    };
    Kind kind;
    std::string key;
    std::map<std::string, std::string> fields; ///< Set only
};

/// Minimal write set turning `before` into `after`. Deletes come first so
/// that SONiC never sees a member of a VLAN or PortChannel being removed.
std::vector<DbOp> diff(const ConfigDb& before, const ConfigDb& after);

/// Redis access, abstracted for tests. The real one uses hiredis against
/// CONFIG_DB (db 4) on the switch CPU's redis.
class RedisClient
{
  public:
    virtual ~RedisClient() = default;
    virtual switchcore::Status apply(const std::vector<DbOp>& ops) = 0;
};

class MemoryRedis final : public RedisClient
{
  public:
    switchcore::Status apply(const std::vector<DbOp>& ops) override;
    ConfigDb db;
    size_t writes = 0;
};

std::unique_ptr<RedisClient> makeHiredisClient(const std::string& host,
                                               int port, int db);

class SwssBackend final : public switchcore::Backend
{
  public:
    SwssBackend(std::unique_ptr<RedisClient> redis, PortNameMap names);

    std::string name() const override
    {
        return "swss";
    }
    switchcore::Capabilities capabilities() const override;
    switchcore::Status init(const switchcore::PlatformDescription& p) override;
    switchcore::Status warmReattach() override;
    switchcore::Status applyBreakout(const std::string& cage,
                                     const std::string& mode) override;
    switchcore::Status applyVlan(uint16_t vid,
                                 const switchcore::VlanConfig& cfg) override;
    switchcore::Status removeVlan(uint16_t vid) override;
    switchcore::Status applyPort(const std::string& key,
                                 const switchcore::PortConfig& cfg) override;
    switchcore::Status applyLag(const std::string& name,
                                const switchcore::LagConfig& cfg) override;
    switchcore::Status removeLag(const std::string& name) override;
    switchcore::Status applyStp(const switchcore::StpConfig& cfg) override;
    switchcore::Result<switchcore::SwitchConfig> observedConfig() override;
    switchcore::Result<switchcore::PortState>
        portState(const std::string& key) override;
    switchcore::Result<switchcore::CounterSnapshot>
        counters(const std::string& key) override;
    switchcore::Result<std::vector<switchcore::FdbEntry>>
        fdb(const switchcore::FdbFilter& filter, uint32_t offset,
            uint32_t limit) override;
    switchcore::Status fdbFlush(const switchcore::FdbFilter& filter) override;
    void subscribe(
        std::function<void(const switchcore::BackendEvent&)> cb) override;

  private:
    switchcore::Status sync();

    std::unique_ptr<RedisClient> redis;
    PortNameMap names;
    switchcore::SwitchConfig shadow;
    ConfigDb written;
};

} // namespace switchbe::swss
