// SPDX-License-Identifier: Apache-2.0
#include "../helpers.hpp"
#include "switchbe/fake_backend.hpp"
#include "switchcore/commit.hpp"
#include "switchcore/registry.hpp"

#include <gtest/gtest.h>

using namespace switchcore;
using namespace std::chrono_literals;
using testutil::accessPort;

class Commit : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        ASSERT_TRUE(backend.init(platform));
        ASSERT_TRUE(engine.start(testutil::baseConfig()));
    }

    SwitchConfig withVlan(uint16_t vid) const
    {
        auto c = engine.running();
        c.vlans[vid] = {"v" + std::to_string(vid), true};
        return c;
    }

    PlatformDescription platform = testutil::smallPlatform();
    switchbe::FakeBackend backend;
    MemoryConfigStore store;
    ManualClock clock;
    RecordingEventSink events;
    CommitEngine engine{backend, store, platform, clock, events, 60s};
};

TEST_F(Commit, StartPersistsFactoryDefault)
{
    EXPECT_EQ(engine.running().generation, 1u);
    EXPECT_EQ(store.generations(), std::vector<uint64_t>{1});
    EXPECT_TRUE(backend.observedConfig()->vlans.contains(4000));
}

TEST_F(Commit, CommitAdvancesGenerationAndAudits)
{
    auto r =
        engine.commit(withVlan(10), {.user = "alice", .source = "redfish"});
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(r->generation, 2u);
    EXPECT_FALSE(r->pendingConfirm);
    EXPECT_EQ(engine.running().generation, 2u);
    EXPECT_TRUE(events.saw(msg::ConfigurationCommitted));
    ASSERT_FALSE(events.audits.empty());
    EXPECT_EQ(events.audits.back().user, "alice");
    EXPECT_EQ(events.audits.back().toGeneration, 2u);
}

TEST_F(Commit, NoOpCommitKeepsGeneration)
{
    auto r = engine.commit(engine.running(), {});
    ASSERT_TRUE(r);
    EXPECT_EQ(r->generation, 1u);
    EXPECT_EQ(r->operations, 0u);
    EXPECT_EQ(store.generations().size(), 1u);
}

TEST_F(Commit, ValidationFailureChangesNothing)
{
    auto c = engine.running();
    c.ports["cage1/1"] = accessPort(99);
    auto r = engine.commit(c, {});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().messageId, msg::ValidationFailed);
    EXPECT_FALSE(r.error().diagnostics.empty());
    EXPECT_EQ(engine.running().generation, 1u);
    EXPECT_TRUE(backend.calls.empty() ||
                backend.calls.back().find("cage1/1") == std::string::npos);
}

TEST_F(Commit, IfMatchMismatchIsRejected)
{
    auto r = engine.commit(withVlan(10), {.ifMatchGeneration = 7});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().messageId, msg::PreconditionFailed);
    EXPECT_TRUE(engine.commit(withVlan(10), {.ifMatchGeneration = 1}));
}

TEST_F(Commit, ApplyFailureRollsBackHardware)
{
    auto c = withVlan(10);
    c.vlans[20] = {};
    c.ports["cage1/1"] = accessPort(20);
    backend.failNext("applyPort");
    auto r = engine.commit(c, {});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().messageId, msg::BackendApplyFailed);
    EXPECT_EQ(engine.running().generation, 1u);
    // VLANs created before the failure were undone.
    auto obs = backend.observedConfig();
    EXPECT_FALSE(obs->vlans.contains(10));
    EXPECT_FALSE(obs->vlans.contains(20));
    EXPECT_TRUE(events.saw(msg::ConfigurationApplyFailed));
    EXPECT_FALSE(engine.needsReconcile());
}

TEST_F(Commit, FailedRollbackFlagsReconcile)
{
    auto c = withVlan(10);
    c.ports["cage1/1"] = accessPort(10);
    backend.failNext("applyPort");
    backend.failNext("removeVlan"); // the undo fails too
    ASSERT_FALSE(engine.commit(c, {}));
    EXPECT_TRUE(engine.needsReconcile());
    EXPECT_TRUE(events.saw(msg::RollbackIncomplete));
}

TEST_F(Commit, PersistFailureRollsBack)
{
    store.failNextSave = true;
    auto r = engine.commit(withVlan(10), {});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().messageId, msg::PersistFailed);
    EXPECT_FALSE(backend.observedConfig()->vlans.contains(10));
    EXPECT_EQ(engine.running().generation, 1u);
}

TEST_F(Commit, ProtectedChangeNeedsForceAndConfirm)
{
    auto c = engine.running();
    c.ports["cage4/1"].description = "bmc";
    EXPECT_FALSE(engine.commit(c, {}));
    auto r = engine.commit(c, {.force = true});
    ASSERT_TRUE(r);
    EXPECT_TRUE(r->pendingConfirm);
    ASSERT_TRUE(engine.pending());
    EXPECT_EQ(engine.pending()->generation, 2u);
}

TEST_F(Commit, ConfirmClearsPending)
{
    auto r = engine.commit(withVlan(10), {.confirmTimeout = 30s});
    ASSERT_TRUE(r);
    ASSERT_TRUE(r->pendingConfirm);
    EXPECT_FALSE(engine.confirm(99, "alice"));
    ASSERT_TRUE(engine.confirm(2, "alice"));
    EXPECT_FALSE(engine.pending());
    clock.advance(60s);
    engine.tick();
    EXPECT_EQ(engine.running().generation, 2u);
    EXPECT_TRUE(events.saw(msg::ConfigurationConfirmed));
}

TEST_F(Commit, UnconfirmedCommitAutoRollsBack)
{
    ASSERT_TRUE(engine.commit(withVlan(10), {.confirmTimeout = 30s}));
    clock.advance(29s);
    engine.tick();
    EXPECT_TRUE(engine.pending());
    clock.advance(2s);
    engine.tick();
    EXPECT_FALSE(engine.pending());
    // Rollback is itself a new generation with the old content.
    EXPECT_EQ(engine.running().generation, 3u);
    EXPECT_FALSE(engine.running().vlans.contains(10));
    EXPECT_FALSE(backend.observedConfig()->vlans.contains(10));
    EXPECT_TRUE(events.saw(msg::ConfigurationRolledBack));
}

TEST_F(Commit, CommitRefusedWhileConfirmPending)
{
    ASSERT_TRUE(engine.commit(withVlan(10), {.confirmTimeout = 30s}));
    auto r = engine.commit(withVlan(20), {});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().messageId, msg::ConfirmPending);
}

TEST_F(Commit, NoPendingConfirm)
{
    auto s = engine.confirm(1, "alice");
    ASSERT_FALSE(s);
    EXPECT_EQ(s.error().messageId, msg::NoPendingConfirm);
}

TEST_F(Commit, RollbackToEarlierGeneration)
{
    ASSERT_TRUE(engine.commit(withVlan(10), {}));
    ASSERT_TRUE(engine.commit(withVlan(20), {}));
    auto r = engine.rollbackTo(1, {.user = "alice"});
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(r->generation, 4u);
    EXPECT_FALSE(engine.running().vlans.contains(10));
    EXPECT_FALSE(engine.running().vlans.contains(20));

    auto missing = engine.rollbackTo(42, {});
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().messageId, msg::GenerationNotFound);
}

TEST_F(Commit, RestartResumesLatestGeneration)
{
    ASSERT_TRUE(engine.commit(withVlan(10), {}));
    switchbe::FakeBackend fresh;
    ASSERT_TRUE(fresh.init(platform));
    CommitEngine restarted(fresh, store, platform, clock, events, 60s);
    ASSERT_TRUE(restarted.start(testutil::baseConfig()));
    EXPECT_EQ(restarted.running().generation, 2u);
    EXPECT_TRUE(fresh.observedConfig()->vlans.contains(10));
}

TEST_F(Commit, DryRunAppliesNothing)
{
    const auto before = backend.calls.size();
    auto vr = engine.dryRun(withVlan(10), {});
    EXPECT_TRUE(vr.ok());
    EXPECT_EQ(backend.calls.size(), before);
}
