// SPDX-License-Identifier: Apache-2.0
//
// Persistent, versioned, integrity-protected configuration generations
// (ADR-0004). Telemetry never goes here.
#pragma once

#include "switchcore/error.hpp"
#include "switchcore/events.hpp"
#include "switchcore/types.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace switchcore
{

/// Integrity tag over a serialized document. Production: a key sealed by
/// the platform root of trust / TPM. Development: NullSigner.
class Signer
{
  public:
    virtual ~Signer() = default;
    virtual std::string name() const = 0;
    virtual std::string sign(std::string_view data) const = 0;
    virtual bool verify(std::string_view data, std::string_view tag) const = 0;
};

/// Accepts everything. Development and unit tests only.
class NullSigner final : public Signer
{
  public:
    std::string name() const override
    {
        return "null";
    }
    std::string sign(std::string_view) const override
    {
        return "unsigned";
    }
    bool verify(std::string_view, std::string_view tag) const override
    {
        return tag == "unsigned";
    }
};

/// HMAC-SHA256 with a symmetric key (OpenSSL).
class HmacSha256Signer final : public Signer
{
  public:
    explicit HmacSha256Signer(std::vector<uint8_t> key);
    std::string name() const override
    {
        return "hmac-sha256";
    }
    std::string sign(std::string_view data) const override;
    bool verify(std::string_view data, std::string_view tag) const override;

  private:
    std::vector<uint8_t> key;
};

class ConfigStore
{
  public:
    virtual ~ConfigStore() = default;
    /// Persist one generation atomically. cfg.generation must be set.
    virtual Status save(const SwitchConfig& cfg) = 0;
    /// Newest generation that parses and verifies; corrupt ones are skipped.
    virtual std::optional<SwitchConfig> loadLatestValid() = 0;
    virtual std::optional<SwitchConfig> load(uint64_t generation) = 0;
    /// Stored generations, ascending.
    virtual std::vector<uint64_t> generations() = 0;
};

class MemoryConfigStore final : public ConfigStore
{
  public:
    Status save(const SwitchConfig& cfg) override;
    std::optional<SwitchConfig> loadLatestValid() override;
    std::optional<SwitchConfig> load(uint64_t generation) override;
    std::vector<uint64_t> generations() override;

    bool failNextSave = false; ///< fault injection for tests

  private:
    std::map<uint64_t, SwitchConfig> docs;
};

/// Files: <dir>/gen-<20 digits>.json and .sig, written with
/// write-temp + fsync + rename + fsync(dir).
class FileConfigStore final : public ConfigStore
{
  public:
    FileConfigStore(std::filesystem::path dir, const Signer& signer,
                    size_t keep = 10, EventSink* events = nullptr);

    Status save(const SwitchConfig& cfg) override;
    std::optional<SwitchConfig> loadLatestValid() override;
    std::optional<SwitchConfig> load(uint64_t generation) override;
    std::vector<uint64_t> generations() override;

    std::filesystem::path pathFor(uint64_t generation) const;

  private:
    std::optional<SwitchConfig> loadVerified(uint64_t generation,
                                             bool reportCorrupt);
    void prune();

    std::filesystem::path dir;
    const Signer& signer;
    size_t keep;
    EventSink* events;
};

} // namespace switchcore
