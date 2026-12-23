// SPDX-License-Identifier: Apache-2.0
#include "switchcore/names.hpp"
#include "switchcore/types.hpp"

#include <gtest/gtest.h>

using namespace switchcore;

TEST(PortKey, ParsesAndFormats)
{
    auto k = PortKey::parse("cage12/3");
    ASSERT_TRUE(k);
    EXPECT_EQ(k->cage, "cage12");
    EXPECT_EQ(k->subport, 3);
    EXPECT_EQ(k->str(), "cage12/3");
}

TEST(PortKey, RejectsMalformed)
{
    for (const char* bad : {"", "cage1", "cage1/", "/1", "cage1/0", "cage1/x",
                            "cage1/1/1"})
    {
        EXPECT_FALSE(PortKey::parse(bad)) << bad;
    }
}

TEST(BreakoutMode, Parses)
{
    auto m = BreakoutMode::parse("4x100G");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->count, 4);
    EXPECT_EQ(m->speedMbps, 100000u);
    EXPECT_FALSE(BreakoutMode::parse("4x"));
    EXPECT_FALSE(BreakoutMode::parse("0x100G"));
    EXPECT_FALSE(BreakoutMode::parse("4x100"));
}

TEST(L2Config, Carries)
{
    L2Config a;
    a.mode = VlanMode::Access;
    a.accessVlan = 10;
    EXPECT_TRUE(a.carries(10));
    EXPECT_FALSE(a.carries(11));

    L2Config t;
    t.mode = VlanMode::Trunk;
    t.nativeVlan = 5;
    t.allowed = {{100, 199}};
    EXPECT_TRUE(t.carries(5));
    EXPECT_TRUE(t.carries(150));
    EXPECT_FALSE(t.carries(200));
}

TEST(SwitchConfig, AbsentPortIsDefault)
{
    SwitchConfig c;
    EXPECT_EQ(c.port("cage1/1"), PortConfig{});
}

TEST(SwitchConfig, LagOf)
{
    SwitchConfig c;
    c.lags["po1"].members = {"cage1/1", "cage2/1"};
    EXPECT_EQ(c.lagOf("cage2/1"), "po1");
    EXPECT_FALSE(c.lagOf("cage3/1"));
}

TEST(EnumNames, RoundTrip)
{
    EXPECT_EQ(toString(Fec::RS544), "RS544");
    EXPECT_EQ(fromString<Fec>("RS528"), Fec::RS528);
    EXPECT_FALSE(fromString<Fec>("rs528")); // case-sensitive by design
    EXPECT_EQ(fromString<VlanMode>(toString(VlanMode::Trunk)),
              VlanMode::Trunk);
}
