// SPDX-License-Identifier: Apache-2.0
#include "switchcore/reconcile.hpp"

#include "switchcore/registry.hpp"

namespace switchcore
{

DriftReport computeDrift(const SwitchConfig& desired,
                         const SwitchConfig& observed,
                         const PlatformDescription& platform)
{
    DriftReport report;
    report.corrective = makePlan(observed, desired, platform);
    for (const auto& op : report.corrective)
    {
        report.driftedObjects.push_back(objectPath(op));
    }
    return report;
}

Reconciler::Reconciler(Backend& backend, const PlatformDescription& platform,
                       EventSink& events) :
    backend(backend), platform(platform), events(events)
{}

Status Reconciler::warmStart(const SwitchConfig& desired)
{
    // A backend that cannot reattach is cold-started below; that is the
    // only case in which we program everything.
    const bool warm = backend.warmReattach().has_value();
    Plan plan;
    if (auto observed = warm ? backend.observedConfig()
                             : Result<SwitchConfig>(std::unexpected(Error{})))
    {
        plan = makePlan(*observed, desired, platform);
    }
    else
    {
        plan = makePlan(SwitchConfig{}, desired, platform);
    }
    auto report = execute(plan, backend, ExecMode::BestEffort);
    if (!report.ok())
    {
        events.emit({std::string(msg::ConfigurationApplyFailed),
                     EventSeverity::Critical,
                     {"warm start", report.errors.front()}});
        return fail(std::string(msg::BackendApplyFailed), report.errors.front());
    }
    return ok();
}

Result<DriftReport> Reconciler::periodic(const SwitchConfig& desired,
                                         DriftPolicy policy)
{
    auto observed = backend.observedConfig();
    if (!observed)
    {
        return std::unexpected(observed.error());
    }
    auto report = computeDrift(desired, *observed, platform);
    for (const auto& obj : report.driftedObjects)
    {
        events.emit({std::string(msg::ConfigurationDriftDetected),
                     EventSeverity::Warning,
                     {obj, policy == DriftPolicy::Revert ? "reverted"
                                                         : "alert-only"}});
    }
    if (policy == DriftPolicy::Revert && !report.empty())
    {
        execute(report.corrective, backend, ExecMode::BestEffort);
    }
    return report;
}

} // namespace switchcore
