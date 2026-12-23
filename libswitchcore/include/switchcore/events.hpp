// SPDX-License-Identifier: Apache-2.0
//
// Events (rare, durable, actionable) and audit records. The daemon maps
// EventSink to phosphor-logging; tests use RecordingEventSink.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace switchcore
{

enum class EventSeverity
{
    OK,
    Warning,
    Critical,
};

struct Event
{
    std::string messageId;
    EventSeverity severity = EventSeverity::OK;
    std::vector<std::string> args;
};

/// Who changed what. Kept separate from events and not clearable by the
/// NetworkAdmin role (docs/threat-model.md).
struct AuditRecord
{
    std::string user;
    std::string source;
    std::string action; ///< "commit", "confirm", "rollback", "auto-rollback"
    uint64_t fromGeneration = 0;
    uint64_t toGeneration = 0;
    std::vector<std::string> changes; ///< one line per planned operation
};

class EventSink
{
  public:
    virtual ~EventSink() = default;
    virtual void emit(const Event& event) = 0;
    virtual void audit(const AuditRecord& record) = 0;
};

class RecordingEventSink final : public EventSink
{
  public:
    void emit(const Event& event) override
    {
        events.push_back(event);
    }
    void audit(const AuditRecord& record) override
    {
        audits.push_back(record);
    }
    bool saw(std::string_view messageId) const
    {
        for (const auto& e : events)
        {
            if (e.messageId == messageId)
            {
                return true;
            }
        }
        return false;
    }

    std::vector<Event> events;
    std::vector<AuditRecord> audits;
};

} // namespace switchcore
