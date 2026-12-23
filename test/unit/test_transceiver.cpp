// SPDX-License-Identifier: Apache-2.0
// EEPROM images are synthesised here; real captures from the lab belong in
// test/data/eeprom/ and should be replayed by a test like these.
#include "transceiver/module.hpp"
#include "transceiver/scheduler.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <set>

using namespace transceiver;
using namespace std::chrono_literals;

namespace
{
void putStr(PageImage& p, size_t off, size_t len, const char* s)
{
    std::memset(&p[off], ' ', len);
    std::memcpy(&p[off], s, std::min(len, std::strlen(s)));
}
void put16(PageImage& p, size_t off, uint16_t v)
{
    p[off] = static_cast<uint8_t>(v >> 8);
    p[off + 1] = static_cast<uint8_t>(v & 0xff);
}

PageImage cmisPage00()
{
    PageImage p{};
    p[0] = 0x18;            // QSFP-DD
    p[3] = 3 << 1;          // ModuleReady
    put16(p, 14, 40 * 256); // 40.0 C
    put16(p, 16, 33000);    // 3.3 V
    putStr(p, 129, 16, "ACME OPTICS");
    putStr(p, 148, 16, "QDD-400G-DR4");
    putStr(p, 164, 2, "A1");
    putStr(p, 166, 16, "SN12345");
    return p;
}

PageImage sffPage00()
{
    PageImage p{};
    p[0] = 0x11;            // QSFP28
    put16(p, 22, 25 * 256); // 25.0 C
    put16(p, 26, 32500);    // 3.25 V
    for (unsigned l = 0; l < 4; ++l)
    {
        put16(p, 34 + 2 * l, 10000); // 1.0 mW Rx
        put16(p, 42 + 2 * l, 3000);  // 6 mA bias
        put16(p, 50 + 2 * l, 5000);  // 0.5 mW Tx
    }
    putStr(p, 148, 16, "ACME");
    putStr(p, 168, 16, "QSFP28-SR4");
    putStr(p, 184, 2, "B");
    putStr(p, 196, 16, "XYZ");
    return p;
}
} // namespace

TEST(Identifier, Mapping)
{
    EXPECT_EQ(identifierName(0x18), "QSFP-DD");
    EXPECT_EQ(interfaceFor(0x18), MgmtInterface::Cmis);
    EXPECT_EQ(interfaceFor(0x11), MgmtInterface::Sff8636);
    EXPECT_EQ(interfaceFor(0x03), MgmtInterface::Sff8472);
    EXPECT_EQ(interfaceFor(0xEE), MgmtInterface::Unknown);
}

TEST(Cmis, IdentityAndState)
{
    auto p = cmisPage00();
    EXPECT_EQ(cmisModuleState(p), CmisModuleState::Ready);
    auto id = cmisIdentity(p);
    EXPECT_EQ(id.vendor, "ACME OPTICS");
    EXPECT_EQ(id.partNumber, "QDD-400G-DR4");
    EXPECT_EQ(id.revision, "A1");
    EXPECT_EQ(id.serialNumber, "SN12345");
    p[3] = 5 << 1;
    EXPECT_EQ(cmisModuleState(p), CmisModuleState::Fault);
}

TEST(Cmis, Monitors)
{
    auto m = cmisModuleMonitors(cmisPage00());
    EXPECT_DOUBLE_EQ(m.temperatureC, 40.0);
    EXPECT_NEAR(m.supplyVolts, 3.3, 1e-9);
}

TEST(Cmis, NegativeTemperature)
{
    auto p = cmisPage00();
    put16(p, 14, static_cast<uint16_t>(-5 * 256));
    EXPECT_DOUBLE_EQ(cmisModuleMonitors(p).temperatureC, -5.0);
}

TEST(Cmis, LaneMonitors)
{
    PageImage p11{};
    for (unsigned l = 0; l < 8; ++l)
    {
        put16(p11, 154 + 2 * l, 10000); // 1 mW
        put16(p11, 170 + 2 * l, 1000);  // 2 mA
        put16(p11, 186 + 2 * l, 5000);  // 0.5 mW
    }
    auto m = cmisLaneMonitors(p11, 4, 2);
    ASSERT_EQ(m.txPowerMilliWatts.size(), 4u);
    EXPECT_NEAR(m.txPowerMilliWatts[0], 1.0, 1e-9);
    EXPECT_NEAR(m.txBiasMilliAmps[0], 4.0, 1e-9);
    EXPECT_NEAR(m.rxPowerMilliWatts[3], 0.5, 1e-9);
}

TEST(Sff8636, IdentityAndMonitors)
{
    auto p = sffPage00();
    auto id = sff8636Identity(p);
    EXPECT_EQ(id.vendor, "ACME");
    EXPECT_EQ(id.partNumber, "QSFP28-SR4");
    EXPECT_EQ(id.serialNumber, "XYZ");
    EXPECT_DOUBLE_EQ(sff8636ModuleMonitors(p).temperatureC, 25.0);
    auto lanes = sff8636LaneMonitors(p);
    ASSERT_EQ(lanes.rxPowerMilliWatts.size(), 4u);
    EXPECT_NEAR(lanes.rxPowerMilliWatts[0], 1.0, 1e-9);
    EXPECT_NEAR(lanes.txBiasMilliAmps[0], 6.0, 1e-9);
    EXPECT_NEAR(lanes.txPowerMilliWatts[0], 0.5, 1e-9);
}

TEST(Units, Dbm)
{
    EXPECT_NEAR(milliWattsToDbm(1.0), 0.0, 1e-9);
    EXPECT_NEAR(milliWattsToDbm(0.5), -3.0103, 1e-3);
    EXPECT_TRUE(std::isinf(milliWattsToDbm(0)));
}

TEST(Thresholds, Evaluate)
{
    Thresholds t{75, 70, 0, -5};
    EXPECT_EQ(evaluate(40, t).level, ThresholdLevel::Normal);
    EXPECT_EQ(evaluate(72, t).level, ThresholdLevel::Warning);
    auto hi = evaluate(80, t);
    EXPECT_EQ(hi.level, ThresholdLevel::Alarm);
    EXPECT_TRUE(hi.high);
    auto lo = evaluate(-10, t);
    EXPECT_EQ(lo.level, ThresholdLevel::Alarm);
    EXPECT_FALSE(lo.high);
    EXPECT_EQ(evaluate(1000, Thresholds{}).level, ThresholdLevel::Normal);
}

TEST(Scheduler, PresenceAlwaysScanned)
{
    PollScheduler s({"cage1"}, {.budgetPerCycle = 0ms});
    auto tasks = s.nextCycle(TimePoint{});
    ASSERT_EQ(tasks.size(), 1u);
    EXPECT_EQ(tasks[0].kind, TaskKind::PresenceScan);
}

TEST(Scheduler, PriorityOrder)
{
    PollScheduler s({"cage1", "cage2"});
    s.setPresent("cage1", true);
    s.setPresent("cage2", true);
    TimePoint t0 = TimePoint{} + 1h;
    s.reportResult("cage1", TaskKind::ReadIdentity, true, t0);
    s.markInterrupt("cage1");
    auto tasks = s.nextCycle(t0 + 1h);
    ASSERT_GE(tasks.size(), 4u);
    EXPECT_EQ(tasks[0].kind, TaskKind::PresenceScan);
    EXPECT_EQ(tasks[1].kind, TaskKind::ReadFlags);
    EXPECT_EQ(tasks[2].kind, TaskKind::ReadIdentity);
    EXPECT_EQ(tasks[2].cage, "cage2");
    EXPECT_EQ(tasks[3].kind, TaskKind::ReadDom);
}

TEST(Scheduler, BudgetLimitsDomButIsFair)
{
    std::vector<std::string> cages;
    for (int i = 0; i < 20; ++i)
    {
        cages.push_back("cage" + std::to_string(i));
    }
    PollScheduler s(cages, {.budgetPerCycle = 102ms, .costDom = 20ms});
    TimePoint t = TimePoint{} + 1h;
    for (const auto& c : cages)
    {
        s.setPresent(c, true);
        s.reportResult(c, TaskKind::ReadIdentity, true, t);
    }
    std::set<std::string> served;
    for (int cycle = 0; cycle < 4; ++cycle)
    {
        t += 31s;
        auto tasks = s.nextCycle(t);
        EXPECT_EQ(tasks.size(), 6u); // presence + 5 DOM reads fit
        for (const auto& task : tasks)
        {
            if (task.kind == TaskKind::ReadDom)
            {
                served.insert(task.cage);
                s.reportResult(task.cage, TaskKind::ReadDom, true, t);
            }
        }
    }
    EXPECT_EQ(served.size(), 20u); // nobody starved
}

TEST(Scheduler, IsolatesFailingModule)
{
    PollScheduler s({"cage1"}, {.isolateAfterFailures = 3});
    s.setPresent("cage1", true);
    for (int i = 0; i < 3; ++i)
    {
        s.reportResult("cage1", TaskKind::ReadIdentity, false, TimePoint{});
    }
    EXPECT_TRUE(s.slot("cage1").isolated);
    EXPECT_EQ(s.nextCycle(TimePoint{}).size(), 1u);
    s.clearIsolation("cage1");
    EXPECT_FALSE(s.slot("cage1").isolated);
    EXPECT_EQ(s.nextCycle(TimePoint{}).size(), 2u);
}

TEST(Scheduler, RemovalResetsSlot)
{
    PollScheduler s({"cage1"});
    s.setPresent("cage1", true);
    s.reportResult("cage1", TaskKind::ReadIdentity, true, TimePoint{});
    s.setPresent("cage1", false);
    s.setPresent("cage1", true);
    EXPECT_FALSE(s.slot("cage1").identified);
}
