// SPDX-License-Identifier: Apache-2.0
//
// Builds the configured backend from backend.json (machine layer):
//
//   { "type": "switchdev",
//     "switchdev": { "bridge": "br0", "netdevs": { "cage1/1": "swp1" } },
//     "swss": { "host": "169.254.0.2", "port": 6379, "db": 4,
//               "names": { "cage1/1": "Ethernet0" } } }
//
// This is the only file in the daemon that names concrete backends.
#pragma once

#include "switchcore/backend.hpp"

#include <memory>
#include <string_view>

namespace switchd
{

switchcore::Result<std::unique_ptr<switchcore::Backend>>
    makeBackend(std::string_view backendJson);

} // namespace switchd
