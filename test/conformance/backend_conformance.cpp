// SPDX-License-Identifier: Apache-2.0
//
// Backend conformance suite (ADR-0003). Every backend must pass it against
// the methods it reports as capable; anything else must return NotSupported
// instead of pretending. Run against:
//   - FakeBackend (reference implementation)
//   - SwssBackend over MemoryRedis (CONFIG_DB projection)
//   - SwitchdevBackend over netdevsim, only when SWITCHD_NETDEVSIM=1 and the
//     test runs as root (ci/netdevsim.sh sets this up)
#include "../helpers.hpp"
#include "switchbe/fake_backend.hpp"
#include "switchbe/swss_backend.hpp"
#include "switchcore/json.hpp"
#include "switchcore/planner.hpp"
#include "switchcore/reconcile.hpp"
#include "switchcore/registry.hpp"

#ifdef HAVE_SWITCHDEV
#include "switchbe/switchdev_backend.hpp"
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <memory>

using namespace switchcore;

struct BackendCase
{
    std::string name;
    std::function<std::unique_ptr<Backend>()> make;
    bool observesHardware; ///< observedConfig reflects real state
};

void PrintTo(const BackendCase& c, std::ostream* os)
{
    *os << c.name;
}

class Conformance : public ::testing::TestWithParam<BackendCase>
{
  protected:
    void SetUp() override
    {
        if (GetParam().name == "switchdev" &&
            std::getenv("SWITCHD_NETDEVSIM") == nullptr)
        {
            GTEST_SKIP() << "set SWITCHD_NETDEVSIM=1 (ci/netdevsim.sh)";
        }
        be = GetParam().make();
        auto s = be->init(platform);
        ASSERT_TRUE(s) << s.error().message;
        // Real hardware does not start in the model's default state (e.g.
        // netdevsim ports come up with MTU 1500, the model default is 9100).
        // The daemon handles that with a warm start; do the same, so every
        // test begins from a known baseline and the reconcile path itself
        // is exercised against the real backend.
        RecordingEventSink events;
        Reconciler reconciler(*be, platform, events);
        auto ws = reconciler.warmStart(SwitchConfig{});
        ASSERT_TRUE(ws) << ws.error().message;
        auto obs = be->observedConfig();
        ASSERT_TRUE(obs) << obs.error().message;
        auto residual = makePlan(*obs, SwitchConfig{}, platform);
        ASSERT_TRUE(residual.empty())
            << "warm start did not converge: " << describe(residual.front());
    }

    /// Apply the incremental plan `from` -> `to` (what a commit does) and
    /// check the hardware reads back as `to`.
    void converge(const SwitchConfig& from, const SwitchConfig& to)
    {
        auto rep =
            execute(makePlan(from, to, platform), *be, ExecMode::StopOnError);
        ASSERT_TRUE(rep.ok()) << rep.errors.front();
        auto obs = be->observedConfig();
        ASSERT_TRUE(obs) << obs.error().message;
        auto residual = makePlan(*obs, to, platform);
        ASSERT_TRUE(residual.empty())
            << describe(residual.front()) << "\nobserved: " << serialize(*obs)
            << "\nwanted:   " << serialize(to);
    }

    bool has(std::string_view f) const
    {
        return be->capabilities().has(f);
    }

    PlatformDescription platform = testutil::smallPlatform();
    std::unique_ptr<Backend> be;
};

TEST_P(Conformance, ReportsNameAndCapabilities)
{
    EXPECT_FALSE(be->name().empty());
    const auto caps = be->capabilities();
    EXPECT_LE(caps.minMtu, caps.maxMtu);
    EXPECT_GT(caps.vlanCapacity, 0u);
}

TEST_P(Conformance, CounterNamesAreTheContract)
{
    auto snap = be->counters("cage1/1");
    if (!snap)
    {
        EXPECT_EQ(snap.error().messageId, msg::NotSupported);
        return;
    }
    for (const auto& [name, value] : snap->values)
    {
        EXPECT_TRUE(std::ranges::find(counterNames, name) != counterNames.end())
            << name << " is not in switchcore::counterNames";
    }
}

TEST_P(Conformance, VlanLifecycle)
{
    SwitchConfig a;
    SwitchConfig b;
    b.vlans[10] = {"ten", true};
    b.vlans[20] = {"twenty", true};
    converge(a, b);
    converge(b, a);
}

TEST_P(Conformance, AccessAndTrunkPorts)
{
    SwitchConfig a;
    SwitchConfig b;
    b.vlans[10] = {};
    b.vlans[20] = {};
    b.ports["cage1/1"] = testutil::accessPort(10);
    PortConfig trunk;
    trunk.admin = AdminState::Up;
    trunk.l2.mode = VlanMode::Trunk;
    trunk.l2.nativeVlan = 10;
    trunk.l2.allowed = {{20, 20}};
    b.ports["cage2/1"] = trunk;
    converge(a, b);
    converge(b, a);
}

TEST_P(Conformance, ApplyIsIdempotent)
{
    VlanConfig v{"ten", true};
    ASSERT_TRUE(be->applyVlan(10, v));
    ASSERT_TRUE(be->applyVlan(10, v));
    PortConfig p = testutil::accessPort(10);
    ASSERT_TRUE(be->applyPort("cage1/1", p));
    ASSERT_TRUE(be->applyPort("cage1/1", p));
}

TEST_P(Conformance, LagLifecycle)
{
    if (!has(feature::LagLacp))
    {
        GTEST_SKIP() << "no LAG.LACP";
    }
    SwitchConfig a;
    a.vlans[10] = {};
    converge(SwitchConfig{}, a);
    SwitchConfig b = a;
    b.lags["po1"].members = {"cage1/1", "cage2/1"};
    b.lags["po1"].l2.mode = VlanMode::Access;
    b.lags["po1"].l2.accessVlan = 10;
    converge(a, b);
    SwitchConfig c = b;
    c.lags["po1"].members = {"cage1/1"};
    converge(b, c);
    converge(c, a);
}

TEST_P(Conformance, BreakoutOrNotSupported)
{
    auto s = be->applyBreakout("cage1", "4x25G");
    if (!has(feature::Breakout))
    {
        ASSERT_FALSE(s);
        EXPECT_EQ(s.error().messageId, msg::NotSupported);
        return;
    }
    ASSERT_TRUE(s) << s.error().message;
}

TEST_P(Conformance, UnsupportedFeaturesSayNotSupported)
{
    if (!has(feature::SpeedConfig))
    {
        PortConfig p;
        p.speedMbps = 100000;
        auto s = be->applyPort("cage1/1", p);
        ASSERT_FALSE(s);
        EXPECT_EQ(s.error().messageId, msg::NotSupported);
    }
    if (!has(feature::FdbQuery))
    {
        auto r = be->fdb({}, 0, 10);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().messageId, msg::NotSupported);
    }
}

TEST_P(Conformance, StpApplies)
{
    StpConfig s;
    s.protocol = has(feature::StpRstp) ? StpProtocol::RSTP : StpProtocol::None;
    EXPECT_TRUE(be->applyStp(s));
}

TEST_P(Conformance, WarmReattachKeepsState)
{
    SwitchConfig a;
    SwitchConfig b;
    b.vlans[10] = {};
    converge(a, b);
    if (auto s = be->warmReattach(); !s)
    {
        EXPECT_EQ(s.error().messageId, msg::NotSupported);
        return;
    }
    auto obs = be->observedConfig();
    ASSERT_TRUE(obs);
    EXPECT_TRUE(obs->vlans.contains(10));
}

namespace
{
std::vector<BackendCase> cases()
{
    std::vector<BackendCase> v{
        {"fake", [] { return std::make_unique<switchbe::FakeBackend>(); },
         true},
        {"swss",
         []
         {
             return std::make_unique<switchbe::swss::SwssBackend>(
                 std::make_unique<switchbe::swss::MemoryRedis>(),
                 switchbe::swss::PortNameMap{{"cage1/1", "Ethernet0"},
                                             {"cage2/1", "Ethernet8"},
                                             {"cage3/1", "Ethernet16"},
                                             {"cage4/1", "Ethernet24"}});
         },
         false},
    };
#ifdef HAVE_SWITCHDEV
    v.push_back({"switchdev",
                 []
                 {
                     switchbe::SwitchdevOptions o;
                     o.bridge = "br-conf";
                     o.netdevs = {{"cage1/1", "eni0np1"},
                                  {"cage2/1", "eni0np2"},
                                  {"cage3/1", "eni0np3"},
                                  {"cage4/1", "eni0np4"}};
                     return std::make_unique<switchbe::SwitchdevBackend>(o);
                 },
                 true});
#endif
    return v;
}
} // namespace

INSTANTIATE_TEST_SUITE_P(Backends, Conformance, ::testing::ValuesIn(cases()),
                         [](const auto& info) { return info.param.name; });
