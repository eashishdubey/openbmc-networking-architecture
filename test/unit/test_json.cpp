// SPDX-License-Identifier: Apache-2.0
#include "switchcore/json.hpp"
#include "switchcore/registry.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <sstream>

using namespace switchcore;

namespace
{
std::string slurp(const std::string& rel)
{
    std::ifstream in(std::string(SOURCE_ROOT) + "/" + rel);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
} // namespace

TEST(Json, ExamplesParse)
{
    for (const char* f :
         {"examples/factory-default.json", "examples/tenant-example.json"})
    {
        auto c = parseConfig(slurp(f));
        ASSERT_TRUE(c) << f << ": " << c.error().message;
    }
    auto p = parsePlatform(slurp("examples/platform-tor.json"));
    ASSERT_TRUE(p) << p.error().message;
    EXPECT_EQ(p->cages.size(), 34u);
    EXPECT_EQ(p->managementVlan, 4000);
}

TEST(Json, RoundTripIsLossless)
{
    auto c = parseConfig(slurp("examples/tenant-example.json"));
    ASSERT_TRUE(c);
    auto again = parseConfig(serialize(*c));
    ASSERT_TRUE(again) << again.error().message;
    EXPECT_EQ(*c, *again);
    EXPECT_EQ(serialize(*c), serialize(*again)); // canonical form is stable
}

TEST(Json, RejectsUnknownKeys)
{
    auto c =
        parseConfig(R"({"schemaVersion":1,"ports":{"cage1/1":{"admn":"Up"}}})");
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().messageId, msg::ConfigParseError);
    EXPECT_NE(c.error().message.find("admn"), std::string::npos);
}

TEST(Json, RejectsBadEnum)
{
    auto c = parseConfig(
        R"({"schemaVersion":1,"ports":{"cage1/1":{"fec":"RS999"}}})");
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().messageId, msg::ConfigParseError);
}

TEST(Json, RejectsFutureSchemaVersion)
{
    auto c = parseConfig(R"({"schemaVersion":2})");
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().messageId, msg::SchemaVersionUnsupported);
}

TEST(Json, RejectsMalformedJson)
{
    EXPECT_FALSE(parseConfig("{"));
    EXPECT_FALSE(parsePlatform("[]"));
}

TEST(Json, PlatformRejectsBadBreakout)
{
    auto p = parsePlatform(
        R"({"cages":{"cage1":{"lanes":4,"breakoutModes":["4xFAST"]}}})");
    ASSERT_FALSE(p);
}

TEST(Json, PlatformRejectsUnsafeCageNames)
{
    for (const char* bad : {"cage_1", "1cage", "cage/1", "cage-1", ""})
    {
        auto doc = std::string(R"({"cages":{")") + bad + R"(":{"lanes":4}}})";
        EXPECT_FALSE(parsePlatform(doc)) << bad;
    }
}
