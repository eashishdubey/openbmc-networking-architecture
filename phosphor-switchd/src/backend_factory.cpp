// SPDX-License-Identifier: Apache-2.0
#include "backend_factory.hpp"

#include "switchbe/fake_backend.hpp"
#include "switchcore/registry.hpp"

#ifdef HAVE_SWITCHDEV
#include "switchbe/switchdev_backend.hpp"
#endif
#ifdef HAVE_SWSS
#include "switchbe/swss_backend.hpp"
#endif

#include <nlohmann/json.hpp>

namespace switchd
{

using namespace switchcore;

Result<std::unique_ptr<Backend>> makeBackend(std::string_view backendJson)
{
    nlohmann::json j;
    try
    {
        j = nlohmann::json::parse(backendJson);
    }
    catch (const std::exception& e)
    {
        return fail(std::string(msg::ConfigParseError), e.what());
    }
    const auto type = j.value("type", std::string("fake"));
    if (type == "fake")
    {
        return std::make_unique<switchbe::FakeBackend>();
    }
#ifdef HAVE_SWITCHDEV
    if (type == "switchdev")
    {
        switchbe::SwitchdevOptions o;
        const auto& s = j.at("switchdev");
        o.bridge = s.value("bridge", std::string("br0"));
        o.netdevs = s.at("netdevs").get<std::map<std::string, std::string>>();
        return std::make_unique<switchbe::SwitchdevBackend>(std::move(o));
    }
#endif
#ifdef HAVE_SWSS
    if (type == "swss")
    {
        const auto& s = j.at("swss");
        auto redis = switchbe::swss::makeHiredisClient(
            s.value("host", std::string("127.0.0.1")), s.value("port", 6379),
            s.value("db", 4));
        if (!redis)
        {
            return fail(std::string(msg::NotSupported),
                        "built without hiredis");
        }
        return std::make_unique<switchbe::swss::SwssBackend>(
            std::move(redis),
            s.at("names").get<std::map<std::string, std::string>>());
    }
#endif
    return fail(std::string(msg::NotSupported),
                "backend '" + type + "' is not built into this image");
}

} // namespace switchd
