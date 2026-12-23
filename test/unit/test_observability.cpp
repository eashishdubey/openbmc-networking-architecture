// SPDX-License-Identifier: Apache-2.0
#include "switchcore/observability.hpp"

#include <gtest/gtest.h>

using namespace switchcore;
using namespace std::chrono_literals;

TEST(Dampening, EmitsUntilThresholdThenSuppresses)
{
    FlapDampener d({.maxTransitions = 3, .window = 10s, .holdDown = 30s});
    TimePoint t{};
    EXPECT_EQ(d.onTransition("p", t), DampDecision::Emit);
    EXPECT_EQ(d.onTransition("p", t + 1s), DampDecision::Emit);
    EXPECT_EQ(d.onTransition("p", t + 2s), DampDecision::Emit);
    EXPECT_EQ(d.onTransition("p", t + 3s), DampDecision::StartDampening);
    EXPECT_EQ(d.onTransition("p", t + 4s), DampDecision::Suppress);
    EXPECT_TRUE(d.dampened("p", t + 5s));
    EXPECT_EQ(d.onTransition("other", t + 4s), DampDecision::Emit);
}

TEST(Dampening, ReleasesAfterHoldDown)
{
    FlapDampener d({.maxTransitions = 1, .window = 10s, .holdDown = 30s});
    TimePoint t{};
    d.onTransition("p", t);
    EXPECT_EQ(d.onTransition("p", t + 1s), DampDecision::StartDampening);
    EXPECT_FALSE(d.dampened("p", t + 40s));
    EXPECT_EQ(d.onTransition("p", t + 41s), DampDecision::Emit);
}

TEST(Dampening, SlowTransitionsNeverDampen)
{
    FlapDampener d({.maxTransitions = 2, .window = 10s, .holdDown = 30s});
    TimePoint t{};
    for (int i = 0; i < 20; ++i)
    {
        EXPECT_EQ(d.onTransition("p", t + i * 11s), DampDecision::Emit);
    }
}

TEST(Health, Rollup)
{
    EXPECT_EQ(rollup({}), Health::OK);
    EXPECT_EQ(rollup({Health::OK, Health::Warning}), Health::Warning);
    EXPECT_EQ(rollup({Health::Warning, Health::Critical, Health::OK}),
              Health::Critical);
}

TEST(Health, AdminDownPortIsOk)
{
    EXPECT_EQ(portHealth({.admin = AdminState::Down, .oper = OperState::Down}),
              Health::OK);
}

TEST(Health, UplinkDownBecomesCritical)
{
    PortHealthInput in{.type = PortType::Uplink,
                       .admin = AdminState::Up,
                       .oper = OperState::Down,
                       .operDownFor = 10s};
    EXPECT_EQ(portHealth(in), Health::Warning);
    in.operDownFor = 120s;
    EXPECT_EQ(portHealth(in), Health::Critical);
}

TEST(Health, FecAndOptics)
{
    PortHealthInput in{.admin = AdminState::Up, .oper = OperState::Up};
    EXPECT_EQ(portHealth(in), Health::OK);
    in.fecUncorrectablePerSecond = 5;
    EXPECT_EQ(portHealth(in), Health::Critical);
    in.fecUncorrectablePerSecond = 0;
    in.optics = Health::Warning;
    EXPECT_EQ(portHealth(in), Health::Warning);
}

TEST(Health, Lag)
{
    EXPECT_EQ(lagHealth({2, 2, 1}), Health::OK);
    EXPECT_EQ(lagHealth({1, 2, 1}), Health::Warning);
    EXPECT_EQ(lagHealth({0, 2, 1}), Health::Critical);
}

TEST(Counters, DeltaHandlesWrap)
{
    EXPECT_EQ(counterDelta(10, 15), 5u);
    EXPECT_EQ(counterDelta(0xFFFFFFF0u, 0x10u, 32), 0x20u);
    EXPECT_EQ(counterDelta(UINT64_MAX, 4, 64), 5u);
}

TEST(Counters, TrackerRates)
{
    CounterTracker t;
    EXPECT_TRUE(t.update("p", {{{"InOctets", 0}}, 0}).empty());
    auto r = t.update("p", {{{"InOctets", 1000}}, 2'000'000});
    ASSERT_TRUE(r.contains("InOctets"));
    EXPECT_DOUBLE_EQ(r["InOctets"], 500.0);
    t.clear("p");
    EXPECT_TRUE(t.update("p", {{{"InOctets", 5}}, 3'000'000}).empty());
}

TEST(Forwarding, ReasonsMostFundamentalFirst)
{
    PortConfig cfg;
    cfg.admin = AdminState::Down;
    PortState st;
    st.moduleAbsent = true;
    st.oper = OperState::NotPresent;
    auto r = forwardingBlockedReasons(cfg, st, false);
    ASSERT_GE(r.size(), 2u);
    EXPECT_EQ(r[0], BlockedReason::AdminDown);
    EXPECT_EQ(r[1], BlockedReason::ModuleAbsent);
}

TEST(Forwarding, ForwardingPortHasNoReasons)
{
    PortConfig cfg;
    cfg.admin = AdminState::Up;
    PortState st;
    st.oper = OperState::Up;
    st.stp = StpPortState::Forwarding;
    EXPECT_TRUE(forwardingBlockedReasons(cfg, st, false).empty());
}

TEST(Forwarding, LagAndStp)
{
    PortConfig cfg;
    cfg.admin = AdminState::Up;
    PortState st;
    st.oper = OperState::Up;
    st.stp = StpPortState::Blocking;
    st.lagCollecting = false;
    auto r = forwardingBlockedReasons(cfg, st, true);
    EXPECT_NE(std::ranges::find(r, BlockedReason::StpDiscarding), r.end());
    EXPECT_NE(std::ranges::find(r, BlockedReason::LagNotCollecting), r.end());
    EXPECT_EQ(toString(BlockedReason::BpduGuard), "BPDUGuard");
}
