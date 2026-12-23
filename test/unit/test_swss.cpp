// SPDX-License-Identifier: Apache-2.0
#include "../helpers.hpp"
#include "switchbe/swss_backend.hpp"

#include <gtest/gtest.h>

#include <algorithm>

using namespace switchcore;
using namespace switchbe::swss;

namespace
{
PortNameMap names()
{
    return {{"cage1/1", "Ethernet0"},
            {"cage2/1", "Ethernet8"},
            {"cage3/1", "Ethernet16"},
            {"cage4/1", "Ethernet24"}};
}
} // namespace

TEST(ConfigDb, PortProjection)
{
    SwitchConfig c;
    PortConfig p;
    p.admin = AdminState::Up;
    p.mtu = 9100;
    p.fec = Fec::RS544;
    p.description = "host1";
    c.ports["cage1/1"] = p;
    auto db = toConfigDb(c, names());
    ASSERT_TRUE(db.contains("PORT|Ethernet0"));
    const auto& f = db.at("PORT|Ethernet0");
    EXPECT_EQ(f.at("admin_status"), "up");
    EXPECT_EQ(f.at("mtu"), "9100");
    EXPECT_EQ(f.at("fec"), "rs");
    EXPECT_EQ(f.at("description"), "host1");
}

TEST(ConfigDb, VlanMembershipTaggingMode)
{
    SwitchConfig c;
    c.vlans[10] = {};
    c.vlans[20] = {};
    PortConfig p;
    p.l2.mode = VlanMode::Trunk;
    p.l2.nativeVlan = 10;
    p.l2.allowed = {{20, 20}};
    c.ports["cage1/1"] = p;
    auto db = toConfigDb(c, names());
    EXPECT_TRUE(db.contains("VLAN|Vlan10"));
    EXPECT_EQ(db.at("VLAN_MEMBER|Vlan10|Ethernet0").at("tagging_mode"),
              "untagged");
    EXPECT_EQ(db.at("VLAN_MEMBER|Vlan20|Ethernet0").at("tagging_mode"),
              "tagged");
}

TEST(ConfigDb, LagMembersUsePortChannel)
{
    SwitchConfig c;
    c.vlans[10] = {};
    c.lags["po1"].members = {"cage1/1", "cage2/1"};
    c.lags["po1"].l2.mode = VlanMode::Access;
    c.lags["po1"].l2.accessVlan = 10;
    auto db = toConfigDb(c, names());
    EXPECT_TRUE(db.contains("PORTCHANNEL|PortChannel1"));
    EXPECT_TRUE(db.contains("PORTCHANNEL_MEMBER|PortChannel1|Ethernet0"));
    EXPECT_TRUE(db.contains("VLAN_MEMBER|Vlan10|PortChannel1"));
    EXPECT_FALSE(db.contains("VLAN_MEMBER|Vlan10|Ethernet0"));
}

TEST(ConfigDbDiff, MinimalAndOrdered)
{
    ConfigDb before{{"VLAN|Vlan10", {{"vlanid", "10"}}},
                    {"VLAN_MEMBER|Vlan10|Ethernet0", {{"tagging_mode", "untagged"}}}};
    ConfigDb after{{"VLAN|Vlan20", {{"vlanid", "20"}}},
                   {"VLAN_MEMBER|Vlan20|Ethernet0", {{"tagging_mode", "untagged"}}}};
    auto ops = diff(before, after);
    ASSERT_EQ(ops.size(), 4u);
    // Members are deleted before their parent, parents created before members.
    EXPECT_EQ(ops[0].kind, DbOp::Kind::Del);
    EXPECT_EQ(ops[0].key, "VLAN_MEMBER|Vlan10|Ethernet0");
    EXPECT_EQ(ops[1].key, "VLAN|Vlan10");
    EXPECT_EQ(ops[2].kind, DbOp::Kind::Set);
    EXPECT_EQ(ops[2].key, "VLAN|Vlan20");
    EXPECT_EQ(ops[3].key, "VLAN_MEMBER|Vlan20|Ethernet0");
    EXPECT_TRUE(diff(after, after).empty());
}

TEST(SwssBackend, WritesOnlyChanges)
{
    auto redis = std::make_unique<MemoryRedis>();
    auto* r = redis.get();
    SwssBackend be(std::move(redis), names());
    ASSERT_TRUE(be.init(testutil::smallPlatform()));
    ASSERT_TRUE(be.applyVlan(10, {}));
    const auto writes = r->writes;
    ASSERT_TRUE(be.applyVlan(10, {}));
    EXPECT_EQ(r->writes, writes);
    EXPECT_TRUE(r->db.contains("VLAN|Vlan10"));
    ASSERT_TRUE(be.removeVlan(10));
    EXPECT_FALSE(r->db.contains("VLAN|Vlan10"));
}

TEST(SwssBackend, UnmappedPortIsAnError)
{
    SwssBackend be(std::make_unique<MemoryRedis>(), names());
    ASSERT_TRUE(be.init(testutil::smallPlatform()));
    EXPECT_FALSE(be.applyPort("cage9/1", PortConfig{}));
}
