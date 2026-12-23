// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: Copyright OpenBMC Authors
#include "dbus_utility.hpp"
#include "ethernet_switch.hpp"
#include "generated/enums/port.hpp"
#include "generated/enums/resource.hpp"
#include "http_response.hpp"

#include <boost/beast/http/status.hpp>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace redfish::ethernet_switch
{
namespace
{

using boost::beast::http::status;

constexpr const char* prefix = "xyz.openbmc_project.Network.Switch.Error.";

TEST(EthernetSwitchPath, OnlyNetworkSwitchTreeIsEthernet)
{
    EXPECT_TRUE(
        isEthernetSwitchPath("/xyz/openbmc_project/network/switch/tor0"));
    EXPECT_FALSE(isEthernetSwitchPath(
        "/xyz/openbmc_project/inventory/system/fabric0/switch0"));
    EXPECT_FALSE(isEthernetSwitchPath("/xyz/openbmc_project/network/switchx"));
}

TEST(PortIdToKey, MapsLastUnderscore)
{
    EXPECT_EQ(portIdToKey("cage1_1"), "cage1/1");
    EXPECT_EQ(portIdToKey("cage12_4"), "cage12/4");
    EXPECT_EQ(portIdToKey("cage1"), std::nullopt);
    EXPECT_EQ(portIdToKey("_1"), std::nullopt);
    EXPECT_EQ(portIdToKey("cage1_"), std::nullopt);
    EXPECT_EQ(portIdToKey("cage_1_1"), std::nullopt); // '_' not valid in cage
    EXPECT_EQ(portIdToKey("1cage_1"), std::nullopt);
    EXPECT_EQ(portIdToKey("cage1_x"), std::nullopt);
    EXPECT_EQ(portIdToKey("../cage1_1"), std::nullopt);
}

TEST(OperStateToLinkStatus, MapsEveryDbusValue)
{
    const std::string p = "xyz.openbmc_project.Network.Switch.Port.OperStatus.";
    EXPECT_EQ(operStateToLinkStatus(p + "Up"), port::LinkStatus::LinkUp);
    EXPECT_EQ(operStateToLinkStatus(p + "Down"), port::LinkStatus::LinkDown);
    EXPECT_EQ(operStateToLinkStatus(p + "LowerLayerDown"),
              port::LinkStatus::LinkDown);
    EXPECT_EQ(operStateToLinkStatus(p + "Testing"), port::LinkStatus::LinkDown);
    EXPECT_EQ(operStateToLinkStatus(p + "NotPresent"),
              port::LinkStatus::NoLink);
    EXPECT_EQ(operStateToLinkStatus(p + "Bogus"), port::LinkStatus::Invalid);
}

struct ErrorCase
{
    const char* id;
    status expected;
};

class TranslateError : public ::testing::TestWithParam<ErrorCase>
{};

TEST_P(TranslateError, StatusAndMessageId)
{
    const ErrorCase c = GetParam();
    const std::string name = std::string(prefix) + c.id;
    const std::string desc =
        std::string("SwitchConfig.1.0.") + c.id + ": something happened";
    const SwitchError e = translateError(name, desc);
    EXPECT_EQ(e.status, c.expected);
    EXPECT_EQ(e.messageId, std::string("SwitchConfig.1.0.") + c.id);
    EXPECT_EQ(e.message, "something happened");
}

INSTANTIATE_TEST_SUITE_P(
    AllClasses, TranslateError,
    ::testing::Values(
        ErrorCase{"PreconditionFailed", status::precondition_failed},
        ErrorCase{"ConfirmPending", status::conflict},
        ErrorCase{"ConfirmRequired", status::conflict},
        ErrorCase{"NoPendingConfirm", status::conflict},
        ErrorCase{"ProtectedObjectChange", status::conflict},
        ErrorCase{"ManagementVLANRemoval", status::conflict},
        ErrorCase{"GenerationNotFound", status::not_found},
        ErrorCase{"BackendApplyFailed", status::internal_server_error},
        ErrorCase{"PersistFailed", status::internal_server_error},
        ErrorCase{"InternalError", status::internal_server_error},
        ErrorCase{"RollbackIncomplete", status::internal_server_error},
        ErrorCase{"NotSupported", status::bad_request},
        ErrorCase{"FeatureNotSupported", status::bad_request},
        ErrorCase{"VLANNotDefined", status::bad_request},
        ErrorCase{"MTUOutOfRange", status::bad_request}));

TEST(TranslateErrorEdge, ForeignErrorIsNotOurs)
{
    const SwitchError e =
        translateError("org.freedesktop.DBus.Error.UnknownObject", "nope");
    EXPECT_TRUE(e.messageId.empty());
    EXPECT_EQ(e.status, status::internal_server_error);
}

TEST(TranslateErrorEdge, KeepsDescriptionWithoutPrefix)
{
    const SwitchError e =
        translateError(std::string(prefix) + "VLANNotDefined", "plain text");
    EXPECT_EQ(e.message, "plain text");
}

TEST(ReportSwitchError, FillsExtendedInfo)
{
    crow::Response res;
    reportSwitchError(res, std::string(prefix) + "ConfirmRequired",
                      "SwitchConfig.1.0.ConfirmRequired: use Apply");
    EXPECT_EQ(res.result(), status::conflict);
    const nlohmann::json& info =
        res.jsonValue["error"]["@Message.ExtendedInfo"];
    ASSERT_TRUE(info.is_array());
    ASSERT_EQ(info.size(), 1U);
    EXPECT_EQ(info[0]["MessageId"], "SwitchConfig.1.0.ConfirmRequired");
    EXPECT_EQ(info[0]["Message"], "use Apply");
    EXPECT_EQ(res.jsonValue["error"]["code"],
              "SwitchConfig.1.0.ConfirmRequired");
}

TEST(ReportSwitchError, ForeignErrorIsInternal)
{
    crow::Response res;
    reportSwitchError(res, "org.freedesktop.DBus.Error.NoReply", "timeout");
    EXPECT_EQ(res.result(), status::internal_server_error);
}

dbus::utility::DBusPropertiesMap portProps(const std::string& admin,
                                           const std::string& oper,
                                           std::vector<std::string> blocked)
{
    const std::string p = "xyz.openbmc_project.Network.Switch.Port.";
    std::vector<std::string> full;
    for (const std::string& b : blocked)
    {
        full.emplace_back(p + "BlockedReason." + b);
    }
    return {{"AdminState", p + "State." + admin},
            {"OperState", p + "OperStatus." + oper},
            {"MTU", uint16_t{9100}},
            {"Description", std::string("to host 1")},
            {"ForwardingBlockedReasons", full}};
}

dbus::utility::DBusPropertiesMap ethProps(uint32_t negotiated)
{
    return {{"SpeedMbps", uint32_t{0}},
            {"FEC",
             std::string("xyz.openbmc_project.Network.Switch.Port.Ethernet."
                         "FECMode.RS528")},
            {"AutoNegotiation", false},
            {"NegotiatedSpeedMbps", negotiated}};
}

TEST(FillPort, UpPortForwarding)
{
    nlohmann::json j;
    ASSERT_TRUE(fillPort(j, portProps("Up", "Up", {}), ethProps(100000)));
    EXPECT_EQ(j["InterfaceEnabled"], true);
    EXPECT_EQ(j["LinkStatus"], port::LinkStatus::LinkUp);
    EXPECT_EQ(j["CurrentSpeedGbps"], 100.0);
    EXPECT_EQ(j["Description"], "to host 1");
    EXPECT_EQ(j["Status"]["State"], resource::State::Enabled);
    EXPECT_EQ(j["Status"]["Health"], resource::Health::OK);
    EXPECT_EQ(j["Oem"]["OpenBMC"]["MTU"], 9100);
    EXPECT_EQ(j["Oem"]["OpenBMC"]["FEC"], "RS528");
    EXPECT_EQ(j["Oem"]["OpenBMC"]["ForwardingBlockedReasons"],
              nlohmann::json::array());
}

TEST(FillPort, EnabledButBlockedIsWarning)
{
    nlohmann::json j;
    ASSERT_TRUE(fillPort(j, portProps("Up", "Down", {"LinkDown", "BPDUGuard"}),
                         ethProps(0)));
    EXPECT_EQ(j["Status"]["Health"], resource::Health::Warning);
    EXPECT_EQ(j["Oem"]["OpenBMC"]["ForwardingBlockedReasons"],
              (nlohmann::json{"LinkDown", "BPDUGuard"}));
    EXPECT_FALSE(j.contains("CurrentSpeedGbps"));
}

TEST(FillPort, AdminDownIsDisabledNotWarning)
{
    nlohmann::json j;
    ASSERT_TRUE(
        fillPort(j, portProps("Down", "Down", {"AdminDown"}), ethProps(0)));
    EXPECT_EQ(j["Status"]["State"], resource::State::Disabled);
    EXPECT_EQ(j["Status"]["Health"], resource::Health::OK);
}

TEST(FillPort, WrongTypeFails)
{
    dbus::utility::DBusPropertiesMap bad = {{"MTU", std::string("9100")}};
    nlohmann::json j;
    EXPECT_FALSE(fillPort(j, bad, ethProps(0)));
}

TEST(FillPortMetrics, MapsContractCounterNames)
{
    nlohmann::json j;
    fillPortMetrics(j, {{"InOctets", 10},
                        {"OutOctets", 20},
                        {"InPkts", 3},
                        {"FCSErrors", 1},
                        {"vendor_specific", 99}});
    EXPECT_EQ(j["RXBytes"], 10);
    EXPECT_EQ(j["TXBytes"], 20);
    EXPECT_EQ(j["Networking"]["RXFrames"], 3);
    EXPECT_EQ(j["Networking"]["RXFCSErrors"], 1);
    EXPECT_FALSE(j.dump().contains("vendor_specific"));
}

TEST(VlanRangesToJson, ObjectsWithStartEnd)
{
    EXPECT_EQ(nlohmann::json(vlanRangesToJson({{100, 100}, {200, 300}})),
              nlohmann::json::parse(
                  R"([{"Start":100,"End":100},{"Start":200,"End":300}])"));
}

TEST(ApplyPortPatch, AbsentPortBecomesExplicit)
{
    nlohmann::json doc =
        nlohmann::json::parse(R"({"generation":7,"ports":{}})");
    PortPatch p;
    p.interfaceEnabled = true;
    p.vlanMode = "Access";
    p.accessVlan = 10;
    ASSERT_EQ(applyPortPatch(doc, "cage1/1", p), std::nullopt);
    EXPECT_EQ(doc["ports"]["cage1/1"]["admin"], "Up");
    EXPECT_EQ(doc["ports"]["cage1/1"]["l2"]["mode"], "Access");
    EXPECT_EQ(doc["ports"]["cage1/1"]["l2"]["accessVlan"], 10);
    EXPECT_EQ(doc["generation"], 7); // carried to IfMatchGeneration
}

TEST(ApplyPortPatch, KeepsUntouchedFields)
{
    nlohmann::json doc = nlohmann::json::parse(
        R"({"ports":{"cage1/1":{"admin":"Up","mtu":1500,
            "l2":{"mode":"Trunk","allowed":[[1,5]]}}}})");
    PortPatch p;
    p.description = "uplink";
    ASSERT_EQ(applyPortPatch(doc, "cage1/1", p), std::nullopt);
    EXPECT_EQ(doc["ports"]["cage1/1"]["mtu"], 1500);
    EXPECT_EQ(doc["ports"]["cage1/1"]["l2"]["mode"], "Trunk");
    EXPECT_EQ(doc["ports"]["cage1/1"]["description"], "uplink");
}

TEST(ApplyPortPatch, NoL2ChangeAddsNoL2Object)
{
    nlohmann::json doc = nlohmann::json::parse(R"({"ports":{}})");
    PortPatch p;
    p.mtu = 1500;
    ASSERT_EQ(applyPortPatch(doc, "cage2/1", p), std::nullopt);
    EXPECT_FALSE(doc["ports"]["cage2/1"].contains("l2"));
}

TEST(ApplyPortPatch, ModeChangeDropsFieldsOfOldMode)
{
    nlohmann::json doc = nlohmann::json::parse(
        R"({"ports":{"cage1/1":{"l2":{"mode":"Access","accessVlan":10}}}})");
    PortPatch toTrunk;
    toTrunk.vlanMode = "Trunk";
    ASSERT_EQ(applyPortPatch(doc, "cage1/1", toTrunk), std::nullopt);
    EXPECT_FALSE(doc["ports"]["cage1/1"]["l2"].contains("accessVlan"));

    doc["ports"]["cage1/1"]["l2"]["allowed"] = nlohmann::json::parse("[[1,5]]");
    doc["ports"]["cage1/1"]["l2"]["nativeVlan"] = 1;
    PortPatch toAccess;
    toAccess.vlanMode = "Access";
    toAccess.accessVlan = 20; // given in the same PATCH: kept
    ASSERT_EQ(applyPortPatch(doc, "cage1/1", toAccess), std::nullopt);
    const nlohmann::json& l2 = doc["ports"]["cage1/1"]["l2"];
    EXPECT_FALSE(l2.contains("allowed"));
    EXPECT_FALSE(l2.contains("nativeVlan"));
    EXPECT_EQ(l2["accessVlan"], 20);

    PortPatch same;
    same.vlanMode = "Access"; // no change: nothing dropped
    ASSERT_EQ(applyPortPatch(doc, "cage1/1", same), std::nullopt);
    EXPECT_EQ(doc["ports"]["cage1/1"]["l2"]["accessVlan"], 20);
}

TEST(ApplyPortPatch, RejectsBadMode)
{
    nlohmann::json doc = nlohmann::json::parse(R"({"ports":{}})");
    PortPatch p;
    p.vlanMode = "Hybrid";
    EXPECT_EQ(applyPortPatch(doc, "cage1/1", p), "Oem/OpenBMC/VLAN/Mode");
}

TEST(ApplyPortPatch, AllowedVlanRanges)
{
    nlohmann::json doc = nlohmann::json::parse(R"({"ports":{}})");
    PortPatch p;
    p.allowedVlans = std::vector<nlohmann::json::object_t>{
        nlohmann::json::parse(R"({"Start":100,"End":200})")
            .get<nlohmann::json::object_t>()};
    ASSERT_EQ(applyPortPatch(doc, "cage1/1", p), std::nullopt);
    EXPECT_EQ(doc["ports"]["cage1/1"]["l2"]["allowed"],
              nlohmann::json::parse("[[100,200]]"));

    for (const char* bad :
         {R"({"Start":200,"End":100})", R"({"Start":0,"End":10})",
          R"({"Start":1,"End":4095})", R"({"Start":1})",
          R"({"Start":1,"End":2,"Extra":3})", R"({"Start":"1","End":2})"})
    {
        p.allowedVlans = std::vector<nlohmann::json::object_t>{
            nlohmann::json::parse(bad).get<nlohmann::json::object_t>()};
        EXPECT_EQ(applyPortPatch(doc, "cage1/1", p),
                  "Oem/OpenBMC/VLAN/AllowedVLANs")
            << bad;
    }
}

} // namespace
} // namespace redfish::ethernet_switch
