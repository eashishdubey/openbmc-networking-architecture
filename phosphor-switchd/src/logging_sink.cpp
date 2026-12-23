// SPDX-License-Identifier: Apache-2.0
#include "logging_sink.hpp"

#include <nlohmann/json.hpp>
#include <phosphor-logging/lg2.hpp>

#include <chrono>
#include <fstream>
#include <map>

namespace switchd
{

LoggingEventSink::LoggingEventSink(
    std::shared_ptr<sdbusplus::asio::connection> conn,
    std::filesystem::path auditLog)
    : conn(std::move(conn)), auditLog(std::move(auditLog))
{
}

void LoggingEventSink::emit(const switchcore::Event& event)
{
    using Level = std::string;
    const Level severity =
        event.severity == switchcore::EventSeverity::Critical
            ? "xyz.openbmc_project.Logging.Entry.Level.Critical"
        : event.severity == switchcore::EventSeverity::Warning
            ? "xyz.openbmc_project.Logging.Entry.Level.Warning"
            : "xyz.openbmc_project.Logging.Entry.Level.Informational";

    // bmcweb maps REDFISH_MESSAGE_ID / REDFISH_MESSAGE_ARGS to the Redfish
    // LogEntry MessageId and MessageArgs.
    std::string args;
    for (size_t i = 0; i < event.args.size(); ++i)
    {
        args += (i ? "," : "") + event.args[i];
    }
    std::map<std::string, std::string> data{
        {"REDFISH_MESSAGE_ID", event.messageId},
        {"REDFISH_MESSAGE_ARGS", args},
    };
    conn->async_method_call(
        [](const boost::system::error_code& ec)
        {
            if (ec)
            {
                lg2::error("Logging.Create failed: {ERR}", "ERR", ec.message());
            }
        },
        "xyz.openbmc_project.Logging", "/xyz/openbmc_project/logging",
        "xyz.openbmc_project.Logging.Create", "Create", event.messageId,
        severity, data);
    lg2::info("{MSGID} {ARGS}", "MSGID", event.messageId, "ARGS", args);
}

void LoggingEventSink::audit(const switchcore::AuditRecord& r)
{
    nlohmann::json j{
        {"time", std::chrono::duration_cast<std::chrono::seconds>(
                     std::chrono::system_clock::now().time_since_epoch())
                     .count()},
        {"user", r.user},
        {"source", r.source},
        {"action", r.action},
        {"from", r.fromGeneration},
        {"to", r.toGeneration},
        {"changes", r.changes},
    };
    std::ofstream out(auditLog, std::ios::app);
    out << j.dump() << '\n';
    // TODO: size-based rotation with a retained tail; never truncate.
}

} // namespace switchd
