// SPDX-License-Identifier: Apache-2.0
//
// The commit engine: candidate -> validate -> plan -> apply -> persist ->
// publish, with inverse-plan rollback on failure and confirmed commit for
// changes that can cut off management (ADR-0004, ADR-0005).
//
// Single-threaded by design: the daemon drives it from one event loop.
#pragma once

#include "switchcore/backend.hpp"
#include "switchcore/clock.hpp"
#include "switchcore/error.hpp"
#include "switchcore/events.hpp"
#include "switchcore/planner.hpp"
#include "switchcore/platform.hpp"
#include "switchcore/store.hpp"
#include "switchcore/validator.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace switchcore
{

struct CommitRequest
{
    std::string user = "unknown";
    std::string source = "local";
    bool force = false;
    /// > 0 asks for a confirmed commit; validation may also require one.
    std::chrono::seconds confirmTimeout{0};
    /// Optimistic concurrency (Redfish If-Match): reject if running moved on.
    std::optional<uint64_t> ifMatchGeneration;
};

struct CommitReceipt
{
    uint64_t generation = 0;
    size_t operations = 0;
    bool pendingConfirm = false;
    std::vector<Diagnostic> warnings;
};

struct PendingConfirm
{
    uint64_t generation = 0;
    SwitchConfig previous;
    TimePoint deadline{};
};

class CommitEngine
{
  public:
    CommitEngine(Backend& backend, ConfigStore& store,
                 PlatformDescription platform, Clock& clock, EventSink& events,
                 std::chrono::seconds defaultConfirmTimeout =
                     std::chrono::seconds{120});

    /// Load the newest valid generation (or the factory default on first
    /// boot) and warm-reconcile the backend to it.
    Status start(const SwitchConfig& factoryDefault);

    Result<CommitReceipt> commit(SwitchConfig candidate,
                                 const CommitRequest& request);
    /// Validation only; nothing is applied.
    ValidationResult dryRun(const SwitchConfig& candidate,
                            const CommitRequest& request) const;

    Status confirm(uint64_t generation, const std::string& user);
    Result<CommitReceipt> rollbackTo(uint64_t generation,
                                     const CommitRequest& request);

    /// Drive timers. Call at least once per second.
    void tick();

    const SwitchConfig& running() const
    {
        return runningCfg;
    }
    const std::optional<PendingConfirm>& pending() const
    {
        return pendingConfirm;
    }
    const PlatformDescription& platform() const
    {
        return platformDesc;
    }
    /// True after a failed rollback left the backend in an unknown state;
    /// the daemon should run Reconciler::periodic(Revert) soon.
    bool needsReconcile() const
    {
        return reconcileNeeded;
    }
    void clearNeedsReconcile()
    {
        reconcileNeeded = false;
    }

  private:
    void undo(const SwitchConfig& attempted, const SwitchConfig& target);
    Status switchTo(SwitchConfig target, const std::string& user,
                    const std::string& action);

    Backend& backend;
    ConfigStore& store;
    PlatformDescription platformDesc;
    Clock& clock;
    EventSink& events;
    std::chrono::seconds defaultConfirmTimeout;

    SwitchConfig runningCfg;
    std::optional<PendingConfirm> pendingConfirm;
    bool reconcileNeeded = false;
};

} // namespace switchcore
