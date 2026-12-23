// SPDX-License-Identifier: Apache-2.0
#include "../helpers.hpp"
#include "switchcore/registry.hpp"
#include "switchcore/store.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

using namespace switchcore;
namespace fs = std::filesystem;

class Store : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        dir = fs::temp_directory_path() /
              ("switchcore-store-" +
               std::string(::testing::UnitTest::GetInstance()
                               ->current_test_info()
                               ->name()));
        fs::remove_all(dir);
    }
    void TearDown() override
    {
        fs::remove_all(dir);
    }
    SwitchConfig gen(uint64_t g)
    {
        auto c = testutil::baseConfig();
        c.generation = g;
        c.vlans[static_cast<uint16_t>(g + 10)] = {};
        return c;
    }

    fs::path dir;
    HmacSha256Signer signer{std::vector<uint8_t>{'k', 'e', 'y'}};
    RecordingEventSink events;
};

TEST_F(Store, SaveAndLoad)
{
    FileConfigStore s(dir, signer, 10, &events);
    ASSERT_TRUE(s.save(gen(1)));
    ASSERT_TRUE(s.save(gen(2)));
    EXPECT_EQ(s.generations(), (std::vector<uint64_t>{1, 2}));
    auto latest = s.loadLatestValid();
    ASSERT_TRUE(latest);
    EXPECT_EQ(*latest, gen(2));
    EXPECT_EQ(*s.load(1), gen(1));
    EXPECT_FALSE(s.load(3));
}

TEST_F(Store, TamperedDocumentIsSkipped)
{
    FileConfigStore s(dir, signer, 10, &events);
    ASSERT_TRUE(s.save(gen(1)));
    ASSERT_TRUE(s.save(gen(2)));
    {
        std::ofstream f(s.pathFor(2), std::ios::app);
        f << " ";
    }
    auto latest = s.loadLatestValid();
    ASSERT_TRUE(latest);
    EXPECT_EQ(latest->generation, 1u);
    EXPECT_TRUE(events.saw(msg::ConfigurationCorrupt));
}

TEST_F(Store, WrongKeyRejectsEverything)
{
    {
        FileConfigStore s(dir, signer, 10, &events);
        ASSERT_TRUE(s.save(gen(1)));
    }
    HmacSha256Signer other{std::vector<uint8_t>{'x'}};
    FileConfigStore s(dir, other, 10, &events);
    EXPECT_FALSE(s.loadLatestValid());
}

TEST_F(Store, MissingSignatureIsCorrupt)
{
    FileConfigStore s(dir, signer, 10, &events);
    ASSERT_TRUE(s.save(gen(1)));
    fs::remove(fs::path(s.pathFor(1)).concat(".sig"));
    EXPECT_FALSE(s.loadLatestValid());
}

TEST_F(Store, PrunesOldGenerations)
{
    FileConfigStore s(dir, signer, 3, &events);
    for (uint64_t g = 1; g <= 6; ++g)
    {
        ASSERT_TRUE(s.save(gen(g)));
    }
    EXPECT_EQ(s.generations(), (std::vector<uint64_t>{4, 5, 6}));
}

TEST_F(Store, NoTempFilesLeftBehind)
{
    FileConfigStore s(dir, signer, 10, &events);
    ASSERT_TRUE(s.save(gen(1)));
    for (const auto& e : fs::directory_iterator(dir))
    {
        EXPECT_EQ(e.path().string().find(".tmp"), std::string::npos)
            << e.path();
    }
}

TEST(HmacSigner, Deterministic)
{
    HmacSha256Signer s{std::vector<uint8_t>{1, 2, 3}};
    EXPECT_EQ(s.sign("abc"), s.sign("abc"));
    EXPECT_NE(s.sign("abc"), s.sign("abd"));
    EXPECT_TRUE(s.verify("abc", s.sign("abc")));
    EXPECT_FALSE(s.verify("abc", "00"));
}

TEST(MemoryStore, FaultInjection)
{
    MemoryConfigStore s;
    s.failNextSave = true;
    auto c = testutil::baseConfig();
    c.generation = 1;
    auto r = s.save(c);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().messageId, msg::PersistFailed);
    EXPECT_TRUE(s.save(c));
}
