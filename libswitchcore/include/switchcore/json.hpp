// SPDX-License-Identifier: Apache-2.0
//
// Serialization of the configuration document and the platform description.
// Format: schemas/switch-config.schema.json, schemas/platform.schema.json.
#pragma once

#include "switchcore/error.hpp"
#include "switchcore/platform.hpp"
#include "switchcore/types.hpp"

#include <string>
#include <string_view>

namespace switchcore
{

/// Deterministic (sorted keys, fixed indent) so that equal documents are
/// byte-identical and signatures are stable.
std::string serialize(const SwitchConfig& cfg);
Result<SwitchConfig> parseConfig(std::string_view text);

Result<PlatformDescription> parsePlatform(std::string_view text);

} // namespace switchcore
