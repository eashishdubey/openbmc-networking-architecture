// SPDX-License-Identifier: Apache-2.0
//
// Linux switchdev backend: one netdev per logical port, a VLAN-aware bridge
// for L2, bonding for LAGs, sysfs for state and counters. Works with any
// switchdev driver (mlxsw, prestera, sparx5, DSA) and with veth/netdevsim
// for CI. This is also the DENT-style integration (ADR-0003).
//
// Status of each Backend method is tracked in backends/switchdev/README.md.
#pragma once

#include "switchbe/netlink.hpp"
#include "switchcore/backend.hpp"

#include <filesystem>
#include <map>
#include <memory>
#include <string>

namespace switchbe
{

struct SwitchdevOptions
{
    std::string bridge = "br0";
    /// Port key -> netdev name, e.g. "cage1/1" -> "swp1". From the machine
    /// layer's switchdev-ports.json.
    std::map<std::string, std::string> netdevs;
    /// Root for sysfs reads; tests point this at a fake tree.
    std::filesystem::path sysfsNet = "/sys/class/net";
    bool createBridge = true;
};

class SwitchdevBackend final : public switchcore::Backend
{
  public:
    explicit SwitchdevBackend(SwitchdevOptions options);
    ~SwitchdevBackend() override;

    std::string name() const override
    {
        return "switchdev";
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
    switchcore::Result<int> ifindexOf(const std::string& netdev) const;
    switchcore::Result<std::string> netdevOf(const std::string& key) const;
    switchcore::Status applyL2(const std::string& netdev,
                               const switchcore::L2Config& oldL2,
                               const switchcore::L2Config& newL2);
    std::optional<std::string> readSysfs(const std::string& netdev,
                                         const std::string& attr) const;

    SwitchdevOptions options;
    std::unique_ptr<nl::Socket> sock;
    /// Last L2 config applied per netdev: lets whole-object apply compute
    /// the VLAN delta. TODO(warm): rebuild from an RTM_GETLINK AF_BRIDGE
    /// dump in warmReattach() instead of starting empty.
    std::map<std::string, switchcore::L2Config> appliedL2;
    std::map<std::string, switchcore::LagConfig> appliedLags;
    switchcore::SwitchConfig shadow;
    std::function<void(const switchcore::BackendEvent&)> callback;
};

} // namespace switchbe
