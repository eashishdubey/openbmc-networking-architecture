// SPDX-License-Identifier: Apache-2.0
//
// EventSink backed by phosphor-logging: events become
// xyz.openbmc_project.Logging.Entry objects (and therefore Redfish
// LogEntries and EventService events); audit records go to an append-only
// file that the NetworkAdmin role cannot clear.
#pragma once

#include "switchcore/events.hpp"

#include <sdbusplus/asio/connection.hpp>

#include <filesystem>
#include <memory>

namespace switchd
{

class LoggingEventSink final : public switchcore::EventSink
{
  public:
    LoggingEventSink(std::shared_ptr<sdbusplus::asio::connection> conn,
                     std::filesystem::path auditLog);

    void emit(const switchcore::Event& event) override;
    void audit(const switchcore::AuditRecord& record) override;

  private:
    std::shared_ptr<sdbusplus::asio::connection> conn;
    std::filesystem::path auditLog;
};

} // namespace switchd
