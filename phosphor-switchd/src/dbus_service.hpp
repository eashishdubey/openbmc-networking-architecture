// SPDX-License-Identifier: Apache-2.0
//
// Publishes the switch model on D-Bus and routes writes through the commit
// engine. Interfaces follow yaml/xyz/openbmc_project/Network/Switch/*. Once
// those land in phosphor-dbus-interfaces, replace the hand-registered
// asio interfaces here with the generated sdbusplus server bindings.
#pragma once

#include "switchcore/commit.hpp"
#include "switchcore/observability.hpp"
#include "switchcore/store.hpp"

#include <sdbusplus/asio/connection.hpp>
#include <sdbusplus/asio/object_server.hpp>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace switchd
{

inline constexpr const char* busName = "xyz.openbmc_project.Network.Switch";
inline constexpr const char* ifacePrefix = "xyz.openbmc_project.Network.Switch";

class DbusService
{
  public:
    DbusService(std::shared_ptr<sdbusplus::asio::connection> conn,
                switchcore::CommitEngine& engine,
                switchcore::ConfigStore& store, switchcore::Backend& backend,
                switchcore::EventSink& events);

    /// Re-publish after any change of the running configuration.
    void refresh();
    /// Poll oper state of every port (telemetry timer).
    void pollState();
    /// Feed a backend link event through dampening into the event log.
    void onBackendEvent(const switchcore::BackendEvent& event);

  private:
    using Iface = std::shared_ptr<sdbusplus::asio::dbus_interface>;

    std::string switchPath() const;
    std::string portPath(const std::string& key) const;
    std::string vlanPath(uint16_t vid) const;
    std::string lagPath(const std::string& name) const;

    void addSwitchObject();
    void addPort(const std::string& key);
    void syncVlans();
    void syncLags();
    /// Commit running+mutation as one generation; throws a D-Bus error on
    /// failure so the property write or method call fails.
    void
    commitChange(const std::function<void(switchcore::SwitchConfig&)>& mutate);

    std::shared_ptr<sdbusplus::asio::connection> conn;
    sdbusplus::asio::object_server server;
    switchcore::CommitEngine& engine;
    switchcore::ConfigStore& store;
    switchcore::Backend& backend;
    switchcore::EventSink& events;
    switchcore::FlapDampener dampener;

    Iface configIface;
    Iface vlanCreateIface;
    Iface lagCreateIface;
    std::map<std::string, std::map<std::string, Iface>> portIfaces;
    /// Each VLAN/LAG object: its own interface plus Object.Delete.
    std::map<uint16_t, std::vector<Iface>> vlanIfaces;
    std::map<std::string, std::vector<Iface>> lagIfaces;
    bool publishing = false; ///< suppresses setter re-entry during refresh
};

} // namespace switchd
