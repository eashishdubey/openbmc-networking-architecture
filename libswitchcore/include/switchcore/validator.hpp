// SPDX-License-Identifier: Apache-2.0
//
// Validation stages 2-5 of the commit pipeline (docs/design, section
// "Commit pipeline"): schema ranges, cross-object semantics, backend
// capabilities, and management-plane safety.
#pragma once

#include "switchcore/error.hpp"
#include "switchcore/platform.hpp"
#include "switchcore/types.hpp"

#include <vector>

namespace switchcore
{

struct ValidateOptions
{
    /// Allow changes to protected objects (Administrator only; ADR-0005).
    bool force = false;
};

struct ValidationResult
{
    std::vector<Diagnostic> diagnostics;
    bool touchesProtected = false;
    bool touchesUplink = false;

    bool ok() const;
    std::vector<Diagnostic> errors() const;
    std::vector<Diagnostic> warnings() const;
    /// A commit touching protected objects or uplinks must be confirmed.
    bool requiresConfirm() const
    {
        return touchesProtected || touchesUplink;
    }
};

ValidationResult validate(const SwitchConfig& candidate,
                          const SwitchConfig& running,
                          const PlatformDescription& platform,
                          const Capabilities& caps,
                          const ValidateOptions& options = {});

} // namespace switchcore
