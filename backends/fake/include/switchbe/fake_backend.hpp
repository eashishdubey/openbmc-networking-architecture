// SPDX-License-Identifier: Apache-2.0
//
// In-memory backend with fault injection. Used by every unit test above the
// backend line, by the conformance suite as the reference implementation,
// and by `phosphor-switchd --backend=fake` for QEMU and UI development.
#pragma once

#include "switchcore/backend.hpp"

#include <map>
#include <string>
#include <vector>

namespace switchbe
{

class FakeBackend final : public switchcore::Backend
{
  public:
    FakeBackend();
    explicit FakeBackend(switchcore::Capabilities caps);

    std::string name() const override
    {
        return "fake";
    }
    switchcore::Capabilities capabilities() const override
    {
        return caps;
    }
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

    // --- Test controls -------------------------------------------------------
    /// Fail the next `times` calls of `method` ("applyPort", "applyVlan", ...).
    void failNext(const std::string& method, unsigned times = 1);
    /// Change hardware state behind the daemon's back (drift).
    switchcore::SwitchConfig& hardware()
    {
        return observed;
    }
    void learn(switchcore::FdbEntry entry);
    void inject(const switchcore::BackendEvent& event);
    void setWarmCapable(bool capable)
    {
        warmCapable = capable;
    }

    std::vector<std::string> calls; ///< every mutating call, in order

  private:
    switchcore::Status check(const std::string& method);

    switchcore::Capabilities caps;
    switchcore::PlatformDescription platform;
    switchcore::SwitchConfig observed;
    std::vector<switchcore::FdbEntry> fdbEntries;
    std::map<std::string, unsigned> failures;
    std::map<std::string, uint64_t> counterBase;
    std::function<void(const switchcore::BackendEvent&)> callback;
    bool warmCapable = true;
};

/// Capabilities of a fully featured switch, for tests.
switchcore::Capabilities fullCapabilities();

} // namespace switchbe
