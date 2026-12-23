// SPDX-License-Identifier: Apache-2.0
//
// Pluggable-module memory-map parsing (SFF-8636, CMIS 4.0/5.x) and DOM
// threshold evaluation. Pure functions over byte images so every module type
// seen in the lab can be replayed in unit tests (test/data/eeprom/).
//
// Offsets follow SFF-8636 rev 2.10 and CMIS 5.2. Verify against the
// revision your modules implement; vendor quirks go in quirks.cpp, never in
// the parsers.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace transceiver
{

/// 256-byte window as the host sees it: bytes 0-127 lower memory, bytes
/// 128-255 the currently selected upper page.
using PageImage = std::array<uint8_t, 256>;

enum class MgmtInterface
{
    Unknown,
    Sff8472, ///< SFP
    Sff8636, ///< QSFP/QSFP+/QSFP28
    Cmis,    ///< QSFP-DD, OSFP, QSFP-CMIS
};

/// SFF-8024 identifier byte -> name and management interface.
std::string_view identifierName(uint8_t id);
MgmtInterface interfaceFor(uint8_t id);

struct Identity
{
    uint8_t identifier = 0;
    std::string vendor;
    std::string partNumber;
    std::string revision;
    std::string serialNumber;
};

struct ModuleMonitors
{
    double temperatureC = 0;
    double supplyVolts = 0;
};

struct LaneMonitors
{
    std::vector<double> txBiasMilliAmps;
    std::vector<double> txPowerMilliWatts;
    std::vector<double> rxPowerMilliWatts;
};

// --- CMIS
// ----------------------------------------------------------------------

enum class CmisModuleState
{
    Reserved,
    LowPwr,
    PwrUp,
    Ready,
    PwrDn,
    Fault,
};

std::string_view toString(CmisModuleState s);

/// `page00`: lower memory + upper page 00h.
CmisModuleState cmisModuleState(const PageImage& page00);
Identity cmisIdentity(const PageImage& page00);
ModuleMonitors cmisModuleMonitors(const PageImage& page00);
/// `page11`: lower memory + upper page 11h (bank 0). `biasMultiplier` comes
/// from page 01h byte 160 bits 4-3 (1, 2 or 4).
LaneMonitors cmisLaneMonitors(const PageImage& page11, unsigned lanes,
                              unsigned biasMultiplier = 1);

// --- SFF-8636
// --------------------------------------------------------------------

Identity sff8636Identity(const PageImage& page00);
ModuleMonitors sff8636ModuleMonitors(const PageImage& page00);
LaneMonitors sff8636LaneMonitors(const PageImage& page00);

// --- Units and thresholds
// ----------------------------------------------------------

double milliWattsToDbm(double mw);

struct Thresholds
{
    std::optional<double> highAlarm;
    std::optional<double> highWarning;
    std::optional<double> lowWarning;
    std::optional<double> lowAlarm;
};

enum class ThresholdLevel
{
    Normal,
    Warning,
    Alarm,
};

struct ThresholdResult
{
    ThresholdLevel level = ThresholdLevel::Normal;
    bool high = false; ///< which side was crossed
};

ThresholdResult evaluate(double value, const Thresholds& t);

} // namespace transceiver
