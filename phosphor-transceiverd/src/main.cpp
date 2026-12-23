// SPDX-License-Identifier: Apache-2.0
//
// phosphor-transceiverd: presence, identity and DOM for pluggable modules.
//
// cages.json (machine layer; entity-manager can generate it):
//   { "presence": { "bus": 5, "address": 0x3c, "register": 0x10,
//                   "cages": ["cage1", ..., "cage32"] },     // bit n = cage n+1
//     "cages": { "cage1": { "bus": 24 }, ... } }
//
// Publishes per present module, under
//   /xyz/openbmc_project/inventory/system/switch/<switchId>/<cage>/transceiver
//     xyz.openbmc_project.Inventory.Item           (Present, PrettyName)
//     xyz.openbmc_project.Inventory.Decorator.Asset (Manufacturer, PartNumber,
//                                                    SerialNumber)
//     xyz.openbmc_project.Network.Switch.Transceiver (Identifier, ModuleState,
//                                                    Lane* arrays)
// and module temperature as a standard sensor so existing thermal policy and
// Redfish Sensors work unchanged:
//   /xyz/openbmc_project/sensors/temperature/<cage>_module_temp
#include "transceiver/i2c.hpp"
#include "transceiver/module.hpp"
#include "transceiver/scheduler.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <nlohmann/json.hpp>
#include <phosphor-logging/lg2.hpp>
#include <sdbusplus/asio/connection.hpp>
#include <sdbusplus/asio/object_server.hpp>

#include <fstream>
#include <limits>
#include <map>
#include <memory>

using namespace transceiver;

namespace
{

constexpr const char* busName = "xyz.openbmc_project.Network.Transceiver";

struct CageConfig
{
    int bus = -1;
};

struct Published
{
    std::shared_ptr<sdbusplus::asio::dbus_interface> item, asset, xcvr,
        temp;
    MgmtInterface mgmt = MgmtInterface::Unknown;
};

class Daemon
{
  public:
    Daemon(boost::asio::io_context& io,
           std::shared_ptr<sdbusplus::asio::connection> conn,
           const nlohmann::json& cfg) :
        io(io), conn(conn), server(conn), timer(io),
        switchId(cfg.value("switchId", std::string("tor0"))),
        scheduler(cageNames(cfg))
    {
        for (const auto& [name, c] : cfg.at("cages").items())
        {
            cages[name].bus = c.at("bus").get<int>();
        }
        const auto& p = cfg.at("presence");
        presenceBus = p.at("bus").get<int>();
        presenceAddr = p.at("address").get<uint8_t>();
        presenceReg = p.at("register").get<uint8_t>();
        presenceOrder = p.at("cages").get<std::vector<std::string>>();
        server.add_manager("/xyz/openbmc_project/inventory/system/switch");
        arm();
    }

  private:
    static std::vector<std::string> cageNames(const nlohmann::json& cfg)
    {
        std::vector<std::string> out;
        for (const auto& [name, _] : cfg.at("cages").items())
        {
            out.push_back(name);
        }
        return out;
    }

    std::string modulePath(const std::string& cage) const
    {
        return "/xyz/openbmc_project/inventory/system/switch/" + switchId +
               "/" + cage + "/transceiver";
    }

    void arm()
    {
        timer.expires_after(std::chrono::seconds{1});
        timer.async_wait([this](const boost::system::error_code& ec) {
            if (!ec)
            {
                cycle();
                arm();
            }
        });
    }

    void cycle()
    {
        const auto now = Clock::now();
        for (const auto& task : scheduler.nextCycle(now))
        {
            const bool okay = run(task);
            if (task.kind != TaskKind::PresenceScan)
            {
                scheduler.reportResult(task.cage, task.kind, okay, now);
                if (scheduler.slot(task.cage).isolated)
                {
                    lg2::error("Transceiver {CAGE} isolated after repeated "
                               "I2C failures",
                               "CAGE", task.cage);
                }
            }
        }
    }

    bool run(const Task& task)
    {
        switch (task.kind)
        {
            case TaskKind::PresenceScan:
                return scanPresence();
            case TaskKind::ReadIdentity:
                return readIdentity(task.cage);
            case TaskKind::ReadDom:
            case TaskKind::ReadFlags:
                return readDom(task.cage);
        }
        return false;
    }

    bool scanPresence()
    {
        I2cDevice cpld(presenceBus, presenceAddr);
        const size_t bytes = (presenceOrder.size() + 7) / 8;
        auto data = cpld.read(presenceReg, bytes);
        if (!data)
        {
            return false;
        }
        for (size_t i = 0; i < presenceOrder.size(); ++i)
        {
            // Active-low ModPrsL is the common CPLD convention.
            const bool present = ((*data)[i / 8] & (1u << (i % 8))) == 0;
            const auto& cage = presenceOrder[i];
            if (present != scheduler.slot(cage).present)
            {
                scheduler.setPresent(cage, present);
                if (!present)
                {
                    unpublish(cage);
                }
                lg2::info("Transceiver {CAGE} {STATE}", "CAGE", cage, "STATE",
                          present ? "inserted" : "removed");
            }
        }
        return true;
    }

    bool readIdentity(const std::string& cage)
    {
        I2cDevice dev(cages.at(cage).bus);
        auto page = readPage(dev, 0);
        if (!page)
        {
            return false;
        }
        const uint8_t id = (*page)[0];
        const auto mgmt = interfaceFor(id);
        Identity ident = mgmt == MgmtInterface::Cmis ? cmisIdentity(*page)
                                                     : sff8636Identity(*page);
        publish(cage, ident, mgmt);
        return true;
    }

    bool readDom(const std::string& cage)
    {
        auto it = published.find(cage);
        if (it == published.end())
        {
            return true; // not identified yet
        }
        I2cDevice dev(cages.at(cage).bus);
        auto page = readPage(dev, 0);
        if (!page)
        {
            return false;
        }
        ModuleMonitors m{};
        LaneMonitors lanes{};
        if (it->second.mgmt == MgmtInterface::Cmis)
        {
            m = cmisModuleMonitors(*page);
            it->second.xcvr->set_property(
                "ModuleState",
                std::string(toString(cmisModuleState(*page))));
            if (auto p11 = readPage(dev, 0x11))
            {
                lanes = cmisLaneMonitors(*p11, 8);
            }
        }
        else
        {
            m = sff8636ModuleMonitors(*page);
            lanes = sff8636LaneMonitors(*page);
        }
        it->second.temp->set_property("Value", m.temperatureC);
        it->second.xcvr->set_property("SupplyVoltage", m.supplyVolts);
        it->second.xcvr->set_property("LaneTxBiasMilliAmps",
                                      lanes.txBiasMilliAmps);
        it->second.xcvr->set_property("LaneTxPowerMilliWatts",
                                      lanes.txPowerMilliWatts);
        it->second.xcvr->set_property("LaneRxPowerMilliWatts",
                                      lanes.rxPowerMilliWatts);
        return true;
    }

    void publish(const std::string& cage, const Identity& ident,
                 MgmtInterface mgmt)
    {
        unpublish(cage);
        Published p;
        p.mgmt = mgmt;
        const auto path = modulePath(cage);

        p.item = server.add_interface(path,
                                      "xyz.openbmc_project.Inventory.Item");
        p.item->register_property("Present", true);
        p.item->register_property("PrettyName",
                                  std::string(identifierName(ident.identifier)));
        p.item->initialize();

        p.asset = server.add_interface(
            path, "xyz.openbmc_project.Inventory.Decorator.Asset");
        p.asset->register_property("Manufacturer", ident.vendor);
        p.asset->register_property("PartNumber", ident.partNumber);
        p.asset->register_property("SerialNumber", ident.serialNumber);
        p.asset->register_property("Version", ident.revision);
        p.asset->initialize();

        p.xcvr = server.add_interface(
            path, "xyz.openbmc_project.Network.Switch.Transceiver");
        p.xcvr->register_property(
            "Identifier", std::string(identifierName(ident.identifier)));
        p.xcvr->register_property("ModuleState", std::string("Unknown"));
        p.xcvr->register_property("SupplyVoltage", 0.0);
        p.xcvr->register_property("LaneTxBiasMilliAmps",
                                  std::vector<double>{});
        p.xcvr->register_property("LaneTxPowerMilliWatts",
                                  std::vector<double>{});
        p.xcvr->register_property("LaneRxPowerMilliWatts",
                                  std::vector<double>{});
        p.xcvr->initialize();

        p.temp = server.add_interface(
            "/xyz/openbmc_project/sensors/temperature/" + cage +
                "_module_temp",
            "xyz.openbmc_project.Sensor.Value");
        p.temp->register_property("Value",
                                  std::numeric_limits<double>::quiet_NaN());
        p.temp->register_property(
            "Unit",
            std::string("xyz.openbmc_project.Sensor.Value.Unit.DegreesC"));
        p.temp->initialize();

        published[cage] = std::move(p);
    }

    void unpublish(const std::string& cage)
    {
        auto it = published.find(cage);
        if (it == published.end())
        {
            return;
        }
        for (auto& i : {it->second.item, it->second.asset, it->second.xcvr,
                        it->second.temp})
        {
            if (i)
            {
                server.remove_interface(i);
            }
        }
        published.erase(it);
    }

    boost::asio::io_context& io;
    std::shared_ptr<sdbusplus::asio::connection> conn;
    sdbusplus::asio::object_server server;
    boost::asio::steady_timer timer;
    std::string switchId;
    PollScheduler scheduler;
    std::map<std::string, CageConfig> cages;
    int presenceBus = -1;
    uint8_t presenceAddr = 0;
    uint8_t presenceReg = 0;
    std::vector<std::string> presenceOrder;
    std::map<std::string, Published> published;
};

} // namespace

int main(int argc, char** argv)
{
    const char* path = argc > 1 ? argv[1] : TRANSCEIVERD_CONFIG;
    std::ifstream in(path);
    if (!in)
    {
        lg2::error("Cannot open {PATH}", "PATH", path);
        return 1;
    }
    nlohmann::json cfg;
    try
    {
        cfg = nlohmann::json::parse(in);
    }
    catch (const std::exception& e)
    {
        lg2::error("Bad {PATH}: {ERR}", "PATH", path, "ERR", e.what());
        return 1;
    }

    boost::asio::io_context io;
    auto conn = std::make_shared<sdbusplus::asio::connection>(io);
    conn->request_name(busName);
    Daemon daemon(io, conn, cfg);
    io.run();
    return 0;
}
