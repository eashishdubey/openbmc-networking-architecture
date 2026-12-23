// SPDX-License-Identifier: Apache-2.0
//
// The backend line (ADR-0003). Nothing above this interface knows how an
// ASIC is programmed; nothing below it knows about D-Bus or Redfish.
//
// Contract every implementation must honour (enforced by
// test/conformance/backend_conformance.cpp):
//   1. apply* calls are idempotent and take the WHOLE desired object.
//   2. Physical keys ("cage12/1") are the only identity crossing the line;
//      vendor handles never escape.
//   3. capabilities() is truthful: validation relies on it.
//   4. warmReattach() never disturbs forwarding.
#pragma once

#include "switchcore/error.hpp"
#include "switchcore/platform.hpp"
#include "switchcore/types.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace switchcore
{

struct PortState
{
    OperState oper = OperState::NotPresent;
    uint32_t negotiatedSpeedMbps = 0;
    Fec operFec = Fec::None;
    StpPortState stp = StpPortState::Forwarding;
    bool lagCollecting = false;
    bool bpduGuardTripped = false;
    bool stormSuppressing = false;
    bool moduleAbsent = false;
};

/// Counter names a backend may report, after RFC 2863 / RFC 3635. This is
/// the D-Bus contract of Port.Counters.Get (bmcweb maps these to
/// PortMetrics), and the conformance suite rejects any other name.
/// InPkts/OutPkts count all frames, not only unicast.
inline constexpr std::array<std::string_view, 11> counterNames = {
    "InOctets",  "OutOctets",    "InPkts",          "OutPkts",
    "InErrors",  "OutErrors",    "InDiscards",      "OutDiscards",
    "FCSErrors", "FECCorrected", "FECUncorrectable"};

struct CounterSnapshot
{
    std::map<std::string, uint64_t> values;
    uint64_t collectedAtUs = 0;
};

struct FdbEntry
{
    std::string mac;
    uint16_t vlan = 0;
    std::string port;
    bool isStatic = false;
    uint32_t ageSeconds = 0;
};

struct FdbFilter
{
    std::optional<uint16_t> vlan;
    std::optional<std::string> port;
    std::optional<std::string> mac;
};

struct BackendEvent
{
    enum class Kind
    {
        LinkUp,
        LinkDown,
        ModuleInserted,
        ModuleRemoved,
        AsicFault,
    };
    Kind kind = Kind::LinkDown;
    std::string port; ///< port key or cage, empty for switch-wide events
    std::string detail;
};

class Backend
{
  public:
    virtual ~Backend() = default;

    virtual std::string name() const = 0;
    virtual Capabilities capabilities() const = 0;

    // Lifecycle
    virtual Status init(const PlatformDescription& platform) = 0;
    /// BMC restarted while the ASIC kept forwarding: re-learn handles and
    /// state without reprogramming anything.
    virtual Status warmReattach() = 0;

    // Desired-state application: idempotent, whole-object.
    virtual Status applyBreakout(const std::string& cage,
                                 const std::string& mode) = 0;
    virtual Status applyVlan(uint16_t vid, const VlanConfig& cfg) = 0;
    virtual Status removeVlan(uint16_t vid) = 0;
    virtual Status applyPort(const std::string& key, const PortConfig& cfg) = 0;
    virtual Status applyLag(const std::string& name, const LagConfig& cfg) = 0;
    virtual Status removeLag(const std::string& name) = 0;
    virtual Status applyStp(const StpConfig& cfg) = 0;

    // Observation
    /// Configuration as programmed in hardware (for reconcile and drift).
    virtual Result<SwitchConfig> observedConfig() = 0;
    virtual Result<PortState> portState(const std::string& key) = 0;
    virtual Result<CounterSnapshot> counters(const std::string& key) = 0;
    virtual Result<std::vector<FdbEntry>>
    fdb(const FdbFilter& filter, uint32_t offset, uint32_t limit) = 0;
    virtual Status fdbFlush(const FdbFilter& filter) = 0;

    /// Asynchronous events (link, module, fault). One subscriber.
    virtual void subscribe(std::function<void(const BackendEvent&)> cb) = 0;
};

} // namespace switchcore
