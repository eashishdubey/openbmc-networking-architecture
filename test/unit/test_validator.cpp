// SPDX-License-Identifier: Apache-2.0
#include "../helpers.hpp"
#include "switchbe/fake_backend.hpp"
#include "switchcore/registry.hpp"
#include "switchcore/validator.hpp"

#include <gtest/gtest.h>

#include <algorithm>

using namespace switchcore;
using testutil::accessPort;

class Validator : public ::testing::Test
{
  protected:
    PlatformDescription platform = testutil::smallPlatform();
    Capabilities caps = switchbe::fullCapabilities();
    SwitchConfig running = testutil::baseConfig();
    SwitchConfig cand = testutil::baseConfig();

    ValidationResult run(ValidateOptions o = {})
    {
        return validate(cand, running, platform, caps, o);
    }
    static bool has(const ValidationResult& r, std::string_view id)
    {
        return std::ranges::any_of(r.diagnostics, [&](const Diagnostic& d)
                                   { return d.messageId == id; });
    }
};

TEST_F(Validator, BaseConfigIsValid)
{
    auto r = run();
    EXPECT_TRUE(r.ok());
    EXPECT_FALSE(r.requiresConfirm());
}

TEST_F(Validator, VlanIdRange)
{
    cand.vlans[0] = {};
    cand.vlans[4095] = {};
    auto r = run();
    EXPECT_FALSE(r.ok());
    EXPECT_TRUE(has(r, msg::InvalidVLANId));
}

TEST_F(Validator, AccessVlanMustExist)
{
    cand.ports["cage1/1"] = accessPort(10);
    auto r = run();
    EXPECT_TRUE(has(r, msg::VLANNotDefined));
    cand.vlans[10] = {"ten", true};
    EXPECT_TRUE(run().ok());
}

TEST_F(Validator, TrunkRangeMembersMustExist)
{
    cand.vlans[10] = {};
    PortConfig p;
    p.l2.mode = VlanMode::Trunk;
    p.l2.allowed = {{10, 11}};
    cand.ports["cage1/1"] = p;
    EXPECT_TRUE(has(run(), msg::VLANNotDefined));
}

TEST_F(Validator, InvertedRange)
{
    cand.vlans[10] = {};
    PortConfig p;
    p.l2.mode = VlanMode::Trunk;
    p.l2.allowed = {{11, 10}};
    cand.ports["cage1/1"] = p;
    EXPECT_TRUE(has(run(), msg::InvalidVLANRange));
}

TEST_F(Validator, AccessVlanOnTrunkIsInvalid)
{
    cand.vlans[10] = {};
    PortConfig p;
    p.l2.mode = VlanMode::Trunk;
    p.l2.accessVlan = 10;
    cand.ports["cage1/1"] = p;
    EXPECT_TRUE(has(run(), msg::PropertyNotValidForMode));
}

TEST_F(Validator, UnknownPortAndCage)
{
    cand.ports["cage9/1"] = {};
    EXPECT_TRUE(has(run(), msg::UnknownPort));
    cand.ports.erase("cage9/1");
    cand.ports["cage1/2"] = {}; // cage1 is 1x100G by default
    EXPECT_TRUE(has(run(), msg::UnknownPort));
    cand.breakout["cage1"] = "4x25G";
    EXPECT_FALSE(has(run(), msg::UnknownPort));
}

TEST_F(Validator, BreakoutMustBeSupported)
{
    cand.breakout["cage1"] = "2x50G";
    EXPECT_TRUE(has(run(), msg::BreakoutModeNotSupported));
    cand.breakout.clear();
    cand.breakout["nocage"] = "1x100G";
    EXPECT_TRUE(has(run(), msg::UnknownCage));
}

TEST_F(Validator, BreakoutChangeWarns)
{
    cand.breakout["cage1"] = "4x25G";
    auto r = run();
    EXPECT_TRUE(r.ok());
    EXPECT_TRUE(has(r, msg::BreakoutRecreatesPorts));
    EXPECT_FALSE(r.warnings().empty());
}

TEST_F(Validator, SpeedPerLane)
{
    PortConfig p;
    p.speedMbps = 100000; // 4 lanes x 25G: supported
    cand.ports["cage1/1"] = p;
    EXPECT_TRUE(run().ok());
    cand.ports["cage1/1"].speedMbps = 30000;
    EXPECT_TRUE(has(run(), msg::SpeedNotSupported));
}

TEST_F(Validator, SpeedNeedsCapability)
{
    caps.features.erase(std::string(feature::SpeedConfig));
    PortConfig p;
    p.speedMbps = 100000;
    cand.ports["cage1/1"] = p;
    EXPECT_TRUE(has(run(), msg::FeatureNotSupported));
}

TEST_F(Validator, FecIncompatibleWithPam4Lanes)
{
    platform.cages["cage1"].breakoutModes = {"1x200G"};
    PortConfig p;
    p.fec = Fec::RS528; // 200G over 4 lanes = 50G PAM4: needs RS544
    cand.ports["cage1/1"] = p;
    EXPECT_TRUE(has(run(), msg::FECIncompatible));
    cand.ports["cage1/1"].fec = Fec::RS544;
    EXPECT_FALSE(has(run(), msg::FECIncompatible));
}

TEST_F(Validator, MtuRange)
{
    PortConfig p;
    p.mtu = 100;
    cand.ports["cage1/1"] = p;
    EXPECT_TRUE(has(run(), msg::MTUOutOfRange));
}

TEST_F(Validator, LagRules)
{
    cand.vlans[10] = {};
    LagConfig l;
    l.members = {"cage1/1", "cage2/1"};
    l.minLinks = 3;
    cand.lags["po1"] = l;
    EXPECT_TRUE(has(run(), msg::LAGMinLinksInvalid));

    cand.lags["po1"].minLinks = 1;
    cand.lags["bad name"] = LagConfig{};
    EXPECT_TRUE(has(run(), msg::InvalidLAGName));
    cand.lags.erase("bad name");

    cand.lags["po2"].members = {"cage1/1"};
    EXPECT_TRUE(has(run(), msg::LAGMemberConflict));
    cand.lags.erase("po2");

    cand.ports["cage1/1"] = accessPort(10);
    EXPECT_TRUE(has(run(), msg::LAGMemberHasL2Config));
}

TEST_F(Validator, LagMemberSpeedMismatch)
{
    cand.breakout["cage2"] = "4x25G";
    LagConfig l;
    l.members = {"cage1/1", "cage2/1"};
    cand.lags["po1"] = l;
    EXPECT_TRUE(has(run(), msg::LAGMemberSpeedMismatch));
}

TEST_F(Validator, LagMemberMtuMismatch)
{
    cand.lags["po1"].members = {"cage1/1", "cage2/1"};
    EXPECT_FALSE(has(run(), msg::LAGMemberMTUMismatch));
    cand.ports["cage2/1"].mtu = 1500;
    EXPECT_TRUE(has(run(), msg::LAGMemberMTUMismatch));
}

TEST_F(Validator, LagCapacity)
{
    caps.lagCapacity = 1;
    cand.lags["po1"].members = {"cage1/1"};
    cand.lags["po2"].members = {"cage2/1"};
    EXPECT_TRUE(has(run(), msg::CapacityExceeded));
}

TEST_F(Validator, ProtectedPortNeedsForce)
{
    cand.ports["cage4/1"].description = "renamed";
    auto r = run();
    EXPECT_FALSE(r.ok());
    EXPECT_TRUE(has(r, msg::ProtectedObjectChange));

    r = run({.force = true});
    EXPECT_TRUE(r.ok());
    EXPECT_TRUE(r.touchesProtected);
    EXPECT_TRUE(r.requiresConfirm());
}

TEST_F(Validator, ManagementVlanRemovalNeedsForceAndConfirm)
{
    cand.vlans.erase(4000);
    cand.ports.erase("cage4/1");
    EXPECT_TRUE(has(run(), msg::ManagementVLANRemoval));
    auto forced = run({.force = true});
    EXPECT_TRUE(forced.ok());
    EXPECT_TRUE(forced.requiresConfirm()); // auto-rollback is the safety net
}

TEST_F(Validator, ManagementVlanNeedsMtu1500)
{
    PortConfig p = accessPort(4000);
    p.mtu = 1400;
    cand.ports["cage1/1"] = p;
    EXPECT_TRUE(has(run(), msg::MTUOutOfRange));
}

TEST_F(Validator, UplinkChangeRequiresConfirm)
{
    cand.ports["cage3/1"].admin = AdminState::Up;
    auto r = run();
    EXPECT_TRUE(r.ok());
    EXPECT_TRUE(r.touchesUplink);
    EXPECT_TRUE(r.requiresConfirm());
}

TEST_F(Validator, StormControlNeedsCapabilityAndRate)
{
    cand.vlans[10] = {};
    PortConfig p = accessPort(10);
    p.l2.storm = StormControl{StormRule{RateUnit::Percent, 150}, {}, {}};
    cand.ports["cage1/1"] = p;
    EXPECT_TRUE(has(run(), msg::StormRateInvalid));
    caps.features.erase(std::string(feature::StormControl));
    EXPECT_TRUE(has(run(), msg::FeatureNotSupported));
}

TEST_F(Validator, StpProtocolNeedsCapability)
{
    caps.features.erase(std::string(feature::StpMstp));
    cand.stp.protocol = StpProtocol::MSTP;
    EXPECT_TRUE(has(run(), msg::FeatureNotSupported));
}

TEST_F(Validator, DiagnosticsCarryPaths)
{
    cand.ports["cage1/1"] = accessPort(77);
    auto r = run();
    ASSERT_FALSE(r.errors().empty());
    EXPECT_EQ(r.errors().front().path, "ports/cage1/1");
}
