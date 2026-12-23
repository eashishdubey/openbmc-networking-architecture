// SPDX-License-Identifier: Apache-2.0
//
// The backend is not trusted to hold state. On start we warm-reattach and
// correct only what differs; periodically we look for drift, which means
// something other than this daemon programmed the ASIC (a security signal).
#pragma once

#include "switchcore/backend.hpp"
#include "switchcore/events.hpp"
#include "switchcore/planner.hpp"

#include <string>
#include <vector>

namespace switchcore
{

struct DriftReport
{
    Plan corrective;
    std::vector<std::string> driftedObjects;
    bool empty() const
    {
        return corrective.empty();
    }
};

DriftReport computeDrift(const SwitchConfig& desired,
                         const SwitchConfig& observed,
                         const PlatformDescription& platform);

enum class DriftPolicy
{
    Revert,
    AlertOnly,
};

class Reconciler
{
  public:
    Reconciler(Backend& backend, const PlatformDescription& platform,
               EventSink& events);

    /// BMC (re)start. Never reinitialises a forwarding ASIC: if the backend
    /// can observe its state we apply only the difference.
    Status warmStart(const SwitchConfig& desired);

    /// Periodic drift check.
    Result<DriftReport> periodic(const SwitchConfig& desired,
                                 DriftPolicy policy);

  private:
    Backend& backend;
    const PlatformDescription& platform;
    EventSink& events;
};

} // namespace switchcore
