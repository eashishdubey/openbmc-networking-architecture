// SPDX-License-Identifier: Apache-2.0
//
// Diff two configuration documents into an ordered list of whole-object
// backend operations. The inverse of a plan is simply
// makePlan(to, from): idempotent whole-object apply makes that safe.
#pragma once

#include "switchcore/backend.hpp"
#include "switchcore/platform.hpp"
#include "switchcore/types.hpp"

#include <string>
#include <variant>
#include <vector>

namespace switchcore
{

struct OpSetBreakout
{
    std::string cage;
    std::string mode;
};
struct OpApplyVlan
{
    uint16_t vid;
    VlanConfig cfg;
};
struct OpRemoveVlan
{
    uint16_t vid;
};
struct OpApplyPort
{
    std::string key;
    PortConfig cfg;
};
struct OpApplyLag
{
    std::string name;
    LagConfig cfg;
};
struct OpRemoveLag
{
    std::string name;
};
struct OpApplyStp
{
    StpConfig cfg;
};

using Op = std::variant<OpSetBreakout, OpApplyVlan, OpRemoveVlan, OpApplyPort,
                        OpApplyLag, OpRemoveLag, OpApplyStp>;
using Plan = std::vector<Op>;

/// Ordering (each phase depends on the ones before it):
///   1. remove deleted LAGs            5. apply changed ports
///   2. release departing LAG members  6. apply new/changed LAGs
///   3. change breakout                7. remove deleted VLANs
///   4. create/update VLANs            8. apply STP
Plan makePlan(const SwitchConfig& from, const SwitchConfig& to,
              const PlatformDescription& platform);

/// Object path in the config document touched by an op, e.g. "ports/cage1/1".
std::string objectPath(const Op& op);
/// Human-readable one-liner for audit logs.
std::string describe(const Op& op);

enum class ExecMode
{
    StopOnError, ///< forward apply: stop at the first failure
    BestEffort,  ///< rollback/reconcile: keep going, collect errors
};

struct ExecutionReport
{
    size_t applied = 0;
    std::vector<std::string> errors;
    bool ok() const
    {
        return errors.empty();
    }
};

ExecutionReport execute(const Plan& plan, Backend& backend, ExecMode mode);

} // namespace switchcore
