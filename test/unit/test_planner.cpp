// SPDX-License-Identifier: Apache-2.0
#include "../helpers.hpp"
#include "switchbe/fake_backend.hpp"
#include "switchcore/planner.hpp"

#include <gtest/gtest.h>

#include <algorithm>

using namespace switchcore;
using testutil::accessPort;

namespace
{
std::vector<std::string> describeAll(const Plan& plan)
{
    std::vector<std::string> out;
    for (const auto& op : plan)
    {
        out.push_back(objectPath(op));
    }
    return out;
}

size_t indexOf(const std::vector<std::string>& v, const std::string& s)
{
    auto it = std::ranges::find(v, s);
    EXPECT_NE(it, v.end()) << s;
    return static_cast<size_t>(it - v.begin());
}
} // namespace

class Planner : public ::testing::Test
{
  protected:
    PlatformDescription platform = testutil::smallPlatform();
    SwitchConfig from = testutil::baseConfig();
    SwitchConfig to = testutil::baseConfig();
};

TEST_F(Planner, IdenticalConfigsGiveEmptyPlan)
{
    EXPECT_TRUE(makePlan(from, to, platform).empty());
}

TEST_F(Planner, AbsentEqualsDefault)
{
    to.ports["cage1/1"] = PortConfig{}; // explicit default == absent
    EXPECT_TRUE(makePlan(from, to, platform).empty());
}

TEST_F(Planner, VlanCreatedBeforePortUsesIt)
{
    to.vlans[10] = {"ten", true};
    to.ports["cage1/1"] = accessPort(10);
    auto paths = describeAll(makePlan(from, to, platform));
    EXPECT_LT(indexOf(paths, "vlans/10"), indexOf(paths, "ports/cage1/1"));
}

TEST_F(Planner, VlanRemovedAfterPortsReleaseIt)
{
    from.vlans[10] = {};
    from.ports["cage1/1"] = accessPort(10);
    auto paths = describeAll(makePlan(from, to, platform));
    EXPECT_LT(indexOf(paths, "ports/cage1/1"), indexOf(paths, "vlans/10"));
}

TEST_F(Planner, LagRemovedBeforeMembersReconfigured)
{
    to.vlans[10] = {};
    from.vlans[10] = {};
    from.lags["po1"].members = {"cage1/1", "cage2/1"};
    to.ports["cage1/1"] = accessPort(10);
    auto paths = describeAll(makePlan(from, to, platform));
    EXPECT_LT(indexOf(paths, "lags/po1"), indexOf(paths, "ports/cage1/1"));
}

TEST_F(Planner, DepartingMemberReleasedBeforeLagApplied)
{
    from.lags["po1"].members = {"cage1/1", "cage2/1"};
    to.lags["po1"].members = {"cage1/1"};
    to.lags["po2"].members = {"cage2/1"};
    auto plan = makePlan(from, to, platform);
    auto paths = describeAll(plan);
    // po1 shrinks first (phase 2), then po2 can take cage2/1 (phase 6).
    EXPECT_LT(indexOf(paths, "lags/po1"), indexOf(paths, "lags/po2"));
}

TEST_F(Planner, BreakoutBeforePortsOfThatCage)
{
    to.breakout["cage1"] = "4x25G";
    to.vlans[10] = {};
    to.ports["cage1/3"] = accessPort(10);
    auto paths = describeAll(makePlan(from, to, platform));
    EXPECT_LT(indexOf(paths, "breakout/cage1"),
              indexOf(paths, "ports/cage1/3"));
}

TEST_F(Planner, RecreatedPortsApplyOnlyNonDefault)
{
    to.breakout["cage1"] = "4x25G";
    auto paths = describeAll(makePlan(from, to, platform));
    EXPECT_EQ(std::ranges::count(paths, "ports/cage1/2"), 0);
}

TEST_F(Planner, StpLast)
{
    to.stp.bridgePriority = 4096;
    to.vlans[10] = {};
    auto plan = makePlan(from, to, platform);
    ASSERT_FALSE(plan.empty());
    EXPECT_TRUE(std::holds_alternative<OpApplyStp>(plan.back()));
}

TEST_F(Planner, PlanConvergesFakeBackend)
{
    switchbe::FakeBackend be;
    ASSERT_TRUE(be.init(platform));
    to.breakout["cage1"] = "4x25G";
    to.vlans[10] = {};
    to.vlans[20] = {};
    to.ports["cage1/2"] = accessPort(20);
    to.lags["po1"].members = {"cage2/1", "cage3/1"};
    to.lags["po1"].l2.mode = VlanMode::Trunk;
    to.lags["po1"].l2.allowed = {{10, 10}, {20, 20}};

    ASSERT_TRUE(
        execute(makePlan({}, from, platform), be, ExecMode::StopOnError).ok());
    auto rep = execute(makePlan(from, to, platform), be, ExecMode::StopOnError);
    ASSERT_TRUE(rep.ok()) << rep.errors.front();
    auto obs = be.observedConfig();
    ASSERT_TRUE(obs);
    EXPECT_TRUE(makePlan(*obs, to, platform).empty());
}

TEST_F(Planner, InversePlanRestores)
{
    switchbe::FakeBackend be;
    ASSERT_TRUE(be.init(platform));
    ASSERT_TRUE(
        execute(makePlan({}, from, platform), be, ExecMode::StopOnError).ok());
    to.vlans[10] = {};
    to.ports["cage1/1"] = accessPort(10);
    ASSERT_TRUE(
        execute(makePlan(from, to, platform), be, ExecMode::StopOnError).ok());
    ASSERT_TRUE(
        execute(makePlan(to, from, platform), be, ExecMode::BestEffort).ok());
    EXPECT_TRUE(makePlan(*be.observedConfig(), from, platform).empty());
}

TEST_F(Planner, StopOnErrorStops)
{
    switchbe::FakeBackend be;
    ASSERT_TRUE(be.init(platform));
    to.vlans[10] = {};
    to.vlans[20] = {};
    be.failNext("applyVlan");
    auto rep = execute(makePlan(from, to, platform), be, ExecMode::StopOnError);
    EXPECT_FALSE(rep.ok());
    EXPECT_EQ(rep.applied, 0u);
}

TEST_F(Planner, DescribeIsHumanReadable)
{
    to.vlans[10] = {"ten", true};
    auto plan = makePlan(from, to, platform);
    ASSERT_EQ(plan.size(), 1u);
    EXPECT_NE(describe(plan[0]).find("vlan 10"), std::string::npos);
}
