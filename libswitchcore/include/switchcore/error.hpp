// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <expected>
#include <string>
#include <utility>
#include <vector>

namespace switchcore
{

/// One finding from validation. `messageId` is a Redfish message registry
/// ID (see registry.hpp and schemas/registries/), so bmcweb can return it
/// verbatim in @Message.ExtendedInfo.
struct Diagnostic
{
    enum class Level
    {
        Error,
        Warning,
    };

    Level level = Level::Error;
    std::string messageId;
    std::string path; ///< object in the config document, e.g. "ports/cage1/1"
    std::vector<std::string> args;
    std::string message;
};

struct Error
{
    std::string messageId;
    std::string message;
    std::vector<Diagnostic> diagnostics;
};

using Status = std::expected<void, Error>;

template <typename T>
using Result = std::expected<T, Error>;

inline std::unexpected<Error> fail(std::string messageId, std::string message,
                                   std::vector<Diagnostic> diagnostics = {})
{
    return std::unexpected(Error{std::move(messageId), std::move(message),
                                 std::move(diagnostics)});
}

inline Status ok()
{
    return {};
}

} // namespace switchcore
