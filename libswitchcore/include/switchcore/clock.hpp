// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <chrono>

namespace switchcore
{

using TimePoint = std::chrono::steady_clock::time_point;

/// Injected clock so that timers (confirmed commit, dampening) are testable.
class Clock
{
  public:
    virtual ~Clock() = default;
    virtual TimePoint now() const = 0;
};

class SteadyClock final : public Clock
{
  public:
    TimePoint now() const override
    {
        return std::chrono::steady_clock::now();
    }
};

class ManualClock final : public Clock
{
  public:
    TimePoint now() const override
    {
        return current;
    }
    void advance(std::chrono::steady_clock::duration d)
    {
        current += d;
    }

  private:
    TimePoint current{};
};

} // namespace switchcore
