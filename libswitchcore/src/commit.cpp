// SPDX-License-Identifier: Apache-2.0
#include "switchcore/commit.hpp"

#include "switchcore/reconcile.hpp"
#include "switchcore/registry.hpp"

#include <format>
#include <utility>

namespace switchcore
{

CommitEngine::CommitEngine(Backend& backend, ConfigStore& store,
                           PlatformDescription platform, Clock& clock,
                           EventSink& events,
                           std::chrono::seconds defaultConfirmTimeout) :
    backend(backend), store(store), platformDesc(std::move(platform)),
    clock(clock), events(events), defaultConfirmTimeout(defaultConfirmTimeout)
{}

Status CommitEngine::start(const SwitchConfig& factoryDefault)
{
    auto desired = store.loadLatestValid();
    if (desired)
    {
        // Capabilities can change across boots (ASIC firmware, modules).
        auto vr = validate(*desired, *desired, platformDesc,
                           backend.capabilities(), {.force = true});
        if (!vr.ok())
        {
            events.emit({std::string(msg::ConfigurationCorrupt),
                         EventSeverity::Critical,
                         {std::to_string(desired->generation),
                          "no longer valid for this platform; using factory "
                          "default"}});
            const uint64_t next = desired->generation + 1;
            desired = factoryDefault;
            desired->generation = next;
            if (auto s = store.save(*desired); !s)
            {
                return s;
            }
        }
    }
    else
    {
        desired = factoryDefault;
        desired->generation = 1;
        if (auto s = store.save(*desired); !s)
        {
            return s;
        }
        events.emit({std::string(msg::FactoryDefaultApplied),
                     EventSeverity::OK,
                     {}});
    }

    Reconciler reconciler(backend, platformDesc, events);
    auto status = reconciler.warmStart(*desired);
    runningCfg = std::move(*desired);
    if (!status)
    {
        reconcileNeeded = true;
    }
    return status;
}

ValidationResult CommitEngine::dryRun(const SwitchConfig& candidate,
                                      const CommitRequest& request) const
{
    return validate(candidate, runningCfg, platformDesc, backend.capabilities(),
                    {.force = request.force});
}

void CommitEngine::undo(const SwitchConfig& attempted,
                        const SwitchConfig& target)
{
    auto report = execute(makePlan(attempted, target, platformDesc), backend,
                          ExecMode::BestEffort);
    if (!report.ok())
    {
        reconcileNeeded = true;
        events.emit({std::string(msg::RollbackIncomplete),
                     EventSeverity::Critical,
                     {std::to_string(target.generation),
                      report.errors.front()}});
    }
}

Result<CommitReceipt> CommitEngine::commit(SwitchConfig candidate,
                                           const CommitRequest& request)
{
    if (pendingConfirm)
    {
        return fail(std::string(msg::ConfirmPending),
                    std::format("Generation {} awaits confirmation",
                                pendingConfirm->generation));
    }
    if (request.ifMatchGeneration &&
        *request.ifMatchGeneration != runningCfg.generation)
    {
        return fail(std::string(msg::PreconditionFailed),
                    std::format("Running generation is {}, not {}",
                                runningCfg.generation,
                                *request.ifMatchGeneration));
    }
    candidate.schemaVersion = SwitchConfig::kSchemaVersion;
    candidate.generation = runningCfg.generation;

    auto vr = dryRun(candidate, request);
    if (!vr.ok())
    {
        return fail(std::string(msg::ValidationFailed),
                    vr.errors().front().message, vr.errors());
    }

    auto plan = makePlan(runningCfg, candidate, platformDesc);
    CommitReceipt receipt{runningCfg.generation, plan.size(), false,
                          vr.warnings()};
    if (plan.empty())
    {
        return receipt; // idempotent: no new generation
    }

    auto report = execute(plan, backend, ExecMode::StopOnError);
    if (!report.ok())
    {
        undo(candidate, runningCfg);
        events.emit({std::string(msg::ConfigurationApplyFailed),
                     EventSeverity::Warning,
                     {request.user, report.errors.front()}});
        return fail(std::string(msg::BackendApplyFailed),
                    report.errors.front());
    }

    candidate.generation = runningCfg.generation + 1;
    if (auto s = store.save(candidate); !s)
    {
        undo(candidate, runningCfg);
        return std::unexpected(s.error());
    }

    AuditRecord audit{request.user, request.source, "commit",
                      runningCfg.generation, candidate.generation, {}};
    for (const auto& op : plan)
    {
        audit.changes.push_back(describe(op));
    }

    SwitchConfig previous = std::exchange(runningCfg, std::move(candidate));
    const bool confirmNeeded =
        request.confirmTimeout.count() > 0 || vr.requiresConfirm();
    if (confirmNeeded)
    {
        const auto timeout = request.confirmTimeout.count() > 0
                                 ? request.confirmTimeout
                                 : defaultConfirmTimeout;
        pendingConfirm = PendingConfirm{runningCfg.generation,
                                        std::move(previous),
                                        clock.now() + timeout};
    }

    receipt.generation = runningCfg.generation;
    receipt.pendingConfirm = confirmNeeded;
    events.audit(audit);
    events.emit({std::string(msg::ConfigurationCommitted),
                 EventSeverity::OK,
                 {std::to_string(runningCfg.generation), request.user,
                  request.source, std::to_string(plan.size())}});
    return receipt;
}

Status CommitEngine::confirm(uint64_t generation, const std::string& user)
{
    if (!pendingConfirm)
    {
        return fail(std::string(msg::NoPendingConfirm),
                    "No commit awaits confirmation");
    }
    if (pendingConfirm->generation != generation)
    {
        return fail(std::string(msg::PreconditionFailed),
                    std::format("Pending generation is {}, not {}",
                                pendingConfirm->generation, generation));
    }
    pendingConfirm.reset();
    events.audit({user, "", "confirm", generation, generation, {}});
    events.emit({std::string(msg::ConfigurationConfirmed),
                 EventSeverity::OK,
                 {std::to_string(generation), user}});
    return ok();
}

Status CommitEngine::switchTo(SwitchConfig target, const std::string& user,
                              const std::string& action)
{
    const uint64_t from = runningCfg.generation;
    undo(runningCfg, target);
    target.generation = from + 1;
    if (auto s = store.save(target); !s)
    {
        reconcileNeeded = true;
        return s;
    }
    runningCfg = std::move(target);
    events.audit({user, "", action, from, runningCfg.generation, {}});
    events.emit({std::string(msg::ConfigurationRolledBack),
                 EventSeverity::Warning,
                 {std::to_string(from), std::to_string(runningCfg.generation),
                  action}});
    return ok();
}

void CommitEngine::tick()
{
    if (pendingConfirm && clock.now() >= pendingConfirm->deadline)
    {
        auto previous = std::move(pendingConfirm->previous);
        pendingConfirm.reset();
        (void)switchTo(std::move(previous), "system", "auto-rollback");
    }
}

Result<CommitReceipt> CommitEngine::rollbackTo(uint64_t generation,
                                               const CommitRequest& request)
{
    auto doc = store.load(generation);
    if (!doc)
    {
        return fail(std::string(msg::GenerationNotFound),
                    std::format("Generation {} is not stored", generation));
    }
    // A rollback is an ordinary commit: validated again, because the
    // platform may have changed since that generation was written.
    return commit(std::move(*doc), request);
}

} // namespace switchcore
