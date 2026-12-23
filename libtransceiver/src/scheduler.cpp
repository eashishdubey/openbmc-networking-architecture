// SPDX-License-Identifier: Apache-2.0
#include "transceiver/scheduler.hpp"

#include <algorithm>

namespace transceiver
{

PollScheduler::PollScheduler(std::vector<std::string> cages,
                             SchedulerPolicy policy) :
    policy(policy)
{
    for (auto& c : cages)
    {
        slots.emplace(std::move(c), ModuleSlot{});
    }
}

void PollScheduler::setPresent(const std::string& cage, bool present)
{
    auto& s = slots.at(cage);
    if (s.present == present)
    {
        return;
    }
    s = ModuleSlot{};
    s.present = present;
}

void PollScheduler::markInterrupt(const std::string& cage)
{
    slots.at(cage).interruptPending = true;
}

void PollScheduler::reportResult(const std::string& cage, TaskKind kind,
                                 bool success, TimePoint now)
{
    auto& s = slots.at(cage);
    if (!success)
    {
        if (++s.consecutiveFailures >= policy.isolateAfterFailures)
        {
            s.isolated = true;
        }
        return;
    }
    s.consecutiveFailures = 0;
    switch (kind)
    {
        case TaskKind::ReadFlags:
            s.interruptPending = false;
            break;
        case TaskKind::ReadIdentity:
            s.identified = true;
            s.lastDom = TimePoint{}; // DOM due immediately after identity
            break;
        case TaskKind::ReadDom:
            s.lastDom = now;
            break;
        case TaskKind::PresenceScan:
            break;
    }
}

void PollScheduler::clearIsolation(const std::string& cage)
{
    auto& s = slots.at(cage);
    s.isolated = false;
    s.consecutiveFailures = 0;
}

std::vector<Task> PollScheduler::nextCycle(TimePoint now) const
{
    std::vector<Task> tasks{{TaskKind::PresenceScan, "", policy.costPresence}};
    milliseconds used = policy.costPresence;
    auto tryAdd = [&](TaskKind k, const std::string& cage, milliseconds cost) {
        if (used + cost > policy.budgetPerCycle)
        {
            return false;
        }
        tasks.push_back({k, cage, cost});
        used += cost;
        return true;
    };

    // Alarms first, then inventory of new modules, then routine DOM.
    for (const auto& [cage, s] : slots)
    {
        if (s.present && !s.isolated && s.interruptPending)
        {
            tryAdd(TaskKind::ReadFlags, cage, policy.costFlags);
        }
    }
    for (const auto& [cage, s] : slots)
    {
        if (s.present && !s.isolated && !s.identified)
        {
            tryAdd(TaskKind::ReadIdentity, cage, policy.costIdentity);
        }
    }
    std::vector<std::pair<TimePoint, std::string>> due;
    for (const auto& [cage, s] : slots)
    {
        if (s.present && !s.isolated && s.identified &&
            now - s.lastDom >= policy.domInterval)
        {
            due.emplace_back(s.lastDom, cage);
        }
    }
    std::ranges::sort(due); // oldest reading first: fairness under load
    for (const auto& [last, cage] : due)
    {
        if (!tryAdd(TaskKind::ReadDom, cage, policy.costDom))
        {
            break;
        }
    }
    return tasks;
}

} // namespace transceiver
