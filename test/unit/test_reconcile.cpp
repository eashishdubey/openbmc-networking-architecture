// SPDX-License-Identifier: Apache-2.0
#include "../helpers.hpp"
#include "switchbe/fake_backend.hpp"
#include "switchcore/planner.hpp"
#include "switchcore/reconcile.hpp"
#include "switchcore/registry.hpp"

#include <gtest/gtest.h>

using namespace switchcore;

class Reconcile : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        ASSERT_TRUE(backend.init(platform));
        desired.vlans[10] = {"ten", true};
        desired.ports["cage1/1"] = testutil::accessPort(10);
    }
    PlatformDescription platform = testutil::smallPlatform();
    switchbe::FakeBackend backend;
    RecordingEventSink events;
    SwitchConfig desired = testutil::baseConfig();
    Reconciler reconciler{backend, platform, events};
};

TEST_F(Reconcile, WarmStartAppliesOnlyDifference)
{
    ASSERT_TRUE(reconciler.warmStart(desired));
    backend.calls.clear();
    ASSERT_TRUE(reconciler.warmStart(desired));
    EXPECT_TRUE(backend.calls.empty()) << backend.calls.front();
}

TEST_F(Reconcile, DriftIsDetectedAndReverted)
{
    ASSERT_TRUE(reconciler.warmStart(desired));
    backend.hardware().ports["cage1/1"].admin = AdminState::Down;
    auto r = reconciler.periodic(desired, DriftPolicy::Revert);
    ASSERT_TRUE(r);
    EXPECT_FALSE(r->empty());
    EXPECT_EQ(r->driftedObjects, std::vector<std::string>{"ports/cage1/1"});
    EXPECT_TRUE(events.saw(msg::ConfigurationDriftDetected));
    EXPECT_EQ(backend.observedConfig()->port("cage1/1").admin,
              AdminState::Up);
}

TEST_F(Reconcile, AlertOnlyLeavesHardware)
{
    ASSERT_TRUE(reconciler.warmStart(desired));
    backend.hardware().vlans[77] = {};
    auto r = reconciler.periodic(desired, DriftPolicy::AlertOnly);
    ASSERT_TRUE(r);
    EXPECT_FALSE(r->empty());
    EXPECT_TRUE(backend.observedConfig()->vlans.contains(77));
}

TEST_F(Reconcile, NoDriftNoEvent)
{
    ASSERT_TRUE(reconciler.warmStart(desired));
    auto r = reconciler.periodic(desired, DriftPolicy::Revert);
    ASSERT_TRUE(r);
    EXPECT_TRUE(r->empty());
    EXPECT_FALSE(events.saw(msg::ConfigurationDriftDetected));
}

TEST_F(Reconcile, ColdBackendGetsFullPlan)
{
    backend.setWarmCapable(false);
    ASSERT_TRUE(reconciler.warmStart(desired));
    EXPECT_TRUE(makePlan(*backend.observedConfig(), desired, platform).empty());
}
