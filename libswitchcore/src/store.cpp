// SPDX-License-Identifier: Apache-2.0
#include "switchcore/store.hpp"

#include "switchcore/json.hpp"
#include "switchcore/registry.hpp"

#include <fcntl.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <format>
#include <fstream>
#include <sstream>

namespace switchcore
{

namespace fs = std::filesystem;

// --- HMAC --------------------------------------------------------------------

HmacSha256Signer::HmacSha256Signer(std::vector<uint8_t> key) :
    key(std::move(key))
{}

std::string HmacSha256Signer::sign(std::string_view data) const
{
    unsigned char mac[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
         reinterpret_cast<const unsigned char*>(data.data()), data.size(), mac,
         &len);
    std::string hex;
    hex.reserve(len * 2);
    for (unsigned i = 0; i < len; ++i)
    {
        hex += std::format("{:02x}", mac[i]);
    }
    return hex;
}

bool HmacSha256Signer::verify(std::string_view data, std::string_view tag) const
{
    const std::string expected = sign(data);
    return expected.size() == tag.size() &&
           CRYPTO_memcmp(expected.data(), tag.data(), tag.size()) == 0;
}

// --- Memory store --------------------------------------------------------------

Status MemoryConfigStore::save(const SwitchConfig& cfg)
{
    if (failNextSave)
    {
        failNextSave = false;
        return fail(std::string(msg::PersistFailed), "injected save failure");
    }
    docs[cfg.generation] = cfg;
    return ok();
}

std::optional<SwitchConfig> MemoryConfigStore::loadLatestValid()
{
    if (docs.empty())
    {
        return std::nullopt;
    }
    return docs.rbegin()->second;
}

std::optional<SwitchConfig> MemoryConfigStore::load(uint64_t generation)
{
    auto it = docs.find(generation);
    return it == docs.end() ? std::nullopt : std::optional{it->second};
}

std::vector<uint64_t> MemoryConfigStore::generations()
{
    std::vector<uint64_t> out;
    for (const auto& [g, d] : docs)
    {
        out.push_back(g);
    }
    return out;
}

// --- File store ----------------------------------------------------------------

namespace
{

Status writeAtomic(const fs::path& target, std::string_view data)
{
    const fs::path tmp = target.string() + ".tmp";
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0)
    {
        return fail(std::string(msg::PersistFailed),
                    std::format("open {}: {}", tmp.string(),
                                std::strerror(errno)));
    }
    size_t written = 0;
    while (written < data.size())
    {
        ssize_t n = ::write(fd, data.data() + written, data.size() - written);
        if (n < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            ::close(fd);
            return fail(std::string(msg::PersistFailed),
                        std::format("write: {}", std::strerror(errno)));
        }
        written += static_cast<size_t>(n);
    }
    if (::fsync(fd) != 0 || ::close(fd) != 0)
    {
        return fail(std::string(msg::PersistFailed),
                    std::format("fsync: {}", std::strerror(errno)));
    }
    if (::rename(tmp.c_str(), target.c_str()) != 0)
    {
        return fail(std::string(msg::PersistFailed),
                    std::format("rename: {}", std::strerror(errno)));
    }
    int dfd = ::open(target.parent_path().c_str(), O_RDONLY | O_DIRECTORY);
    if (dfd >= 0)
    {
        ::fsync(dfd);
        ::close(dfd);
    }
    return ok();
}

std::optional<std::string> readFile(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    if (!in)
    {
        return std::nullopt;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

FileConfigStore::FileConfigStore(fs::path dir, const Signer& signer,
                                 size_t keep, EventSink* events) :
    dir(std::move(dir)), signer(signer), keep(std::max<size_t>(keep, 2)),
    events(events)
{
    fs::create_directories(this->dir);
}

fs::path FileConfigStore::pathFor(uint64_t generation) const
{
    return dir / std::format("gen-{:020}.json", generation);
}

Status FileConfigStore::save(const SwitchConfig& cfg)
{
    const std::string data = serialize(cfg);
    const fs::path doc = pathFor(cfg.generation);
    // Document first, tag second: a crash in between leaves an unsigned
    // document, which loadLatestValid() skips.
    if (auto s = writeAtomic(doc, data); !s)
    {
        return s;
    }
    if (auto s = writeAtomic(doc.string() + ".sig", signer.sign(data)); !s)
    {
        return s;
    }
    prune();
    return ok();
}

std::vector<uint64_t> FileConfigStore::generations()
{
    std::vector<uint64_t> out;
    for (const auto& e : fs::directory_iterator(dir))
    {
        const auto name = e.path().filename().string();
        if (name.starts_with("gen-") && name.ends_with(".json") &&
            name.size() == 4 + 20 + 5)
        {
            out.push_back(std::stoull(name.substr(4, 20)));
        }
    }
    std::ranges::sort(out);
    return out;
}

std::optional<SwitchConfig> FileConfigStore::loadVerified(uint64_t generation,
                                                          bool reportCorrupt)
{
    const fs::path doc = pathFor(generation);
    auto data = readFile(doc);
    auto tag = readFile(doc.string() + ".sig");
    auto corrupt = [&](std::string why) -> std::optional<SwitchConfig> {
        if (reportCorrupt && events)
        {
            events->emit({std::string(msg::ConfigurationCorrupt),
                          EventSeverity::Warning,
                          {std::to_string(generation), std::move(why)}});
        }
        return std::nullopt;
    };
    if (!data || !tag)
    {
        return corrupt("missing document or signature");
    }
    if (!signer.verify(*data, *tag))
    {
        return corrupt("signature mismatch");
    }
    auto cfg = parseConfig(*data);
    if (!cfg)
    {
        return corrupt(cfg.error().message);
    }
    if (cfg->generation != generation)
    {
        return corrupt("generation does not match file name");
    }
    return *cfg;
}

std::optional<SwitchConfig> FileConfigStore::loadLatestValid()
{
    auto gens = generations();
    for (auto it = gens.rbegin(); it != gens.rend(); ++it)
    {
        if (auto cfg = loadVerified(*it, true))
        {
            return cfg;
        }
    }
    return std::nullopt;
}

std::optional<SwitchConfig> FileConfigStore::load(uint64_t generation)
{
    return loadVerified(generation, false);
}

void FileConfigStore::prune()
{
    auto gens = generations();
    while (gens.size() > keep)
    {
        const fs::path doc = pathFor(gens.front());
        std::error_code ec;
        fs::remove(doc, ec);
        fs::remove(doc.string() + ".sig", ec);
        gens.erase(gens.begin());
    }
}

} // namespace switchcore
