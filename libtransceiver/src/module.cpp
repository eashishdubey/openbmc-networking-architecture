// SPDX-License-Identifier: Apache-2.0
#include "transceiver/module.hpp"

#include <cmath>
#include <limits>

namespace transceiver
{

namespace
{

uint16_t be16(const PageImage& p, size_t off)
{
    return static_cast<uint16_t>((p[off] << 8) | p[off + 1]);
}

int16_t be16s(const PageImage& p, size_t off)
{
    return static_cast<int16_t>(be16(p, off));
}

std::string ascii(const PageImage& p, size_t off, size_t len)
{
    std::string s;
    for (size_t i = off; i < off + len; ++i)
    {
        const char c = static_cast<char>(p[i]);
        s += (c >= 0x20 && c < 0x7f) ? c : ' ';
    }
    while (!s.empty() && s.back() == ' ')
    {
        s.pop_back();
    }
    return s;
}

// Shared unit conversions (SFF-8636 Table 6-7, CMIS Table 8-10/8-81).
double tempC(int16_t raw)
{
    return raw / 256.0;
}
double volts(uint16_t raw)
{
    return raw * 100e-6;
}
double powerMw(uint16_t raw)
{
    return raw * 0.1e-3; // 0.1 uW per LSB
}
double biasMa(uint16_t raw, unsigned mult)
{
    return raw * 2e-3 * mult; // 2 uA per LSB
}

} // namespace

std::string_view identifierName(uint8_t id)
{
    switch (id)
    {
        case 0x03:
            return "SFP";
        case 0x0C:
            return "QSFP";
        case 0x0D:
            return "QSFP+";
        case 0x11:
            return "QSFP28";
        case 0x18:
            return "QSFP-DD";
        case 0x19:
            return "OSFP";
        case 0x1E:
            return "QSFP+ CMIS";
        default:
            return "Unknown";
    }
}

MgmtInterface interfaceFor(uint8_t id)
{
    switch (id)
    {
        case 0x03:
            return MgmtInterface::Sff8472;
        case 0x0C:
        case 0x0D:
        case 0x11:
            return MgmtInterface::Sff8636;
        case 0x18:
        case 0x19:
        case 0x1E:
            return MgmtInterface::Cmis;
        default:
            return MgmtInterface::Unknown;
    }
}

std::string_view toString(CmisModuleState s)
{
    switch (s)
    {
        case CmisModuleState::LowPwr:
            return "ModuleLowPwr";
        case CmisModuleState::PwrUp:
            return "ModulePwrUp";
        case CmisModuleState::Ready:
            return "ModuleReady";
        case CmisModuleState::PwrDn:
            return "ModulePwrDn";
        case CmisModuleState::Fault:
            return "ModuleFault";
        case CmisModuleState::Reserved:
            break;
    }
    return "Reserved";
}

CmisModuleState cmisModuleState(const PageImage& p)
{
    // Lower memory byte 3, bits 3-1.
    switch ((p[3] >> 1) & 0x7)
    {
        case 1:
            return CmisModuleState::LowPwr;
        case 2:
            return CmisModuleState::PwrUp;
        case 3:
            return CmisModuleState::Ready;
        case 4:
            return CmisModuleState::PwrDn;
        case 5:
            return CmisModuleState::Fault;
        default:
            return CmisModuleState::Reserved;
    }
}

Identity cmisIdentity(const PageImage& p)
{
    // Upper page 00h: 129-144 vendor, 148-163 PN, 164-165 rev, 166-181 SN.
    return {p[0], ascii(p, 129, 16), ascii(p, 148, 16), ascii(p, 164, 2),
            ascii(p, 166, 16)};
}

ModuleMonitors cmisModuleMonitors(const PageImage& p)
{
    // Lower memory 14-15 temperature, 16-17 supply voltage.
    return {tempC(be16s(p, 14)), volts(be16(p, 16))};
}

LaneMonitors cmisLaneMonitors(const PageImage& p, unsigned lanes,
                              unsigned biasMultiplier)
{
    // Upper page 11h: Tx power 154-169, Tx bias 170-185, Rx power 186-201.
    LaneMonitors m;
    for (unsigned l = 0; l < lanes && l < 8; ++l)
    {
        m.txPowerMilliWatts.push_back(powerMw(be16(p, 154 + 2 * l)));
        m.txBiasMilliAmps.push_back(
            biasMa(be16(p, 170 + 2 * l), biasMultiplier));
        m.rxPowerMilliWatts.push_back(powerMw(be16(p, 186 + 2 * l)));
    }
    return m;
}

Identity sff8636Identity(const PageImage& p)
{
    // Upper page 00h: 148-163 vendor, 168-183 PN, 184-185 rev, 196-211 SN.
    return {p[0], ascii(p, 148, 16), ascii(p, 168, 16), ascii(p, 184, 2),
            ascii(p, 196, 16)};
}

ModuleMonitors sff8636ModuleMonitors(const PageImage& p)
{
    // Lower memory 22-23 temperature, 26-27 supply voltage.
    return {tempC(be16s(p, 22)), volts(be16(p, 26))};
}

LaneMonitors sff8636LaneMonitors(const PageImage& p)
{
    // Lower memory: Rx power 34-41, Tx bias 42-49, Tx power 50-57.
    LaneMonitors m;
    for (unsigned l = 0; l < 4; ++l)
    {
        m.rxPowerMilliWatts.push_back(powerMw(be16(p, 34 + 2 * l)));
        m.txBiasMilliAmps.push_back(biasMa(be16(p, 42 + 2 * l), 1));
        m.txPowerMilliWatts.push_back(powerMw(be16(p, 50 + 2 * l)));
    }
    return m;
}

double milliWattsToDbm(double mw)
{
    if (mw <= 0)
    {
        return -std::numeric_limits<double>::infinity();
    }
    return 10.0 * std::log10(mw);
}

ThresholdResult evaluate(double value, const Thresholds& t)
{
    if (t.highAlarm && value >= *t.highAlarm)
    {
        return {ThresholdLevel::Alarm, true};
    }
    if (t.lowAlarm && value <= *t.lowAlarm)
    {
        return {ThresholdLevel::Alarm, false};
    }
    if (t.highWarning && value >= *t.highWarning)
    {
        return {ThresholdLevel::Warning, true};
    }
    if (t.lowWarning && value <= *t.lowWarning)
    {
        return {ThresholdLevel::Warning, false};
    }
    return {};
}

} // namespace transceiver
