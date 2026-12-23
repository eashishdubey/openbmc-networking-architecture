// SPDX-License-Identifier: Apache-2.0
//
// Message IDs. Keep in sync with schemas/registries/*.json; the unit test
// tools/check_registry.py (meson test registry-consistency) fails if an ID
// here is missing from schemas/registries/*.json or vice versa.
#pragma once

#include <string_view>

namespace switchcore::msg
{

// --- SwitchConfig registry: validation and commit results -------------------
inline constexpr std::string_view InvalidVLANId =
    "SwitchConfig.1.0.InvalidVLANId";
inline constexpr std::string_view InvalidVLANRange =
    "SwitchConfig.1.0.InvalidVLANRange";
inline constexpr std::string_view VLANNotDefined =
    "SwitchConfig.1.0.VLANNotDefined";
inline constexpr std::string_view PropertyNotValidForMode =
    "SwitchConfig.1.0.PropertyNotValidForMode";
inline constexpr std::string_view UnknownPort = "SwitchConfig.1.0.UnknownPort";
inline constexpr std::string_view UnknownCage = "SwitchConfig.1.0.UnknownCage";
inline constexpr std::string_view BreakoutModeNotSupported =
    "SwitchConfig.1.0.BreakoutModeNotSupported";
inline constexpr std::string_view BreakoutRecreatesPorts =
    "SwitchConfig.1.0.BreakoutRecreatesPorts";
inline constexpr std::string_view SpeedNotSupported =
    "SwitchConfig.1.0.SpeedNotSupported";
inline constexpr std::string_view FECIncompatible =
    "SwitchConfig.1.0.FECIncompatible";
inline constexpr std::string_view FeatureNotSupported =
    "SwitchConfig.1.0.FeatureNotSupported";
inline constexpr std::string_view MTUOutOfRange =
    "SwitchConfig.1.0.MTUOutOfRange";
inline constexpr std::string_view CapacityExceeded =
    "SwitchConfig.1.0.CapacityExceeded";
inline constexpr std::string_view InvalidLAGName =
    "SwitchConfig.1.0.InvalidLAGName";
inline constexpr std::string_view LAGMemberConflict =
    "SwitchConfig.1.0.LAGMemberConflict";
inline constexpr std::string_view LAGMemberHasL2Config =
    "SwitchConfig.1.0.LAGMemberHasL2Config";
inline constexpr std::string_view LAGMemberSpeedMismatch =
    "SwitchConfig.1.0.LAGMemberSpeedMismatch";
inline constexpr std::string_view LAGMemberMTUMismatch =
    "SwitchConfig.1.0.LAGMemberMTUMismatch";
inline constexpr std::string_view LAGMinLinksInvalid =
    "SwitchConfig.1.0.LAGMinLinksInvalid";
inline constexpr std::string_view StormRateInvalid =
    "SwitchConfig.1.0.StormRateInvalid";
inline constexpr std::string_view ProtectedObjectChange =
    "SwitchConfig.1.0.ProtectedObjectChange";
inline constexpr std::string_view ManagementVLANRemoval =
    "SwitchConfig.1.0.ManagementVLANRemoval";
inline constexpr std::string_view ValidationFailed =
    "SwitchConfig.1.0.ValidationFailed";
inline constexpr std::string_view ConfirmRequired =
    "SwitchConfig.1.0.ConfirmRequired";
inline constexpr std::string_view InternalError =
    "SwitchConfig.1.0.InternalError";
inline constexpr std::string_view ConfirmPending =
    "SwitchConfig.1.0.ConfirmPending";
inline constexpr std::string_view NoPendingConfirm =
    "SwitchConfig.1.0.NoPendingConfirm";
inline constexpr std::string_view PreconditionFailed =
    "SwitchConfig.1.0.PreconditionFailed";
inline constexpr std::string_view GenerationNotFound =
    "SwitchConfig.1.0.GenerationNotFound";
inline constexpr std::string_view ConfigParseError =
    "SwitchConfig.1.0.ConfigParseError";
inline constexpr std::string_view SchemaVersionUnsupported =
    "SwitchConfig.1.0.SchemaVersionUnsupported";
inline constexpr std::string_view BackendApplyFailed =
    "SwitchConfig.1.0.BackendApplyFailed";
inline constexpr std::string_view PersistFailed =
    "SwitchConfig.1.0.PersistFailed";
inline constexpr std::string_view NotSupported =
    "SwitchConfig.1.0.NotSupported";

// --- SwitchEvents registry: log entries and Redfish events ------------------
inline constexpr std::string_view ConfigurationCommitted =
    "SwitchEvents.1.0.ConfigurationCommitted";
inline constexpr std::string_view ConfigurationConfirmed =
    "SwitchEvents.1.0.ConfigurationConfirmed";
inline constexpr std::string_view ConfigurationRolledBack =
    "SwitchEvents.1.0.ConfigurationRolledBack";
inline constexpr std::string_view ConfigurationApplyFailed =
    "SwitchEvents.1.0.ConfigurationApplyFailed";
inline constexpr std::string_view RollbackIncomplete =
    "SwitchEvents.1.0.RollbackIncomplete";
inline constexpr std::string_view ConfigurationDriftDetected =
    "SwitchEvents.1.0.ConfigurationDriftDetected";
inline constexpr std::string_view ConfigurationCorrupt =
    "SwitchEvents.1.0.ConfigurationCorrupt";
inline constexpr std::string_view FactoryDefaultApplied =
    "SwitchEvents.1.0.FactoryDefaultApplied";
inline constexpr std::string_view PortLinkUp = "SwitchEvents.1.0.PortLinkUp";
inline constexpr std::string_view PortLinkDown =
    "SwitchEvents.1.0.PortLinkDown";
inline constexpr std::string_view PortFlapDampened =
    "SwitchEvents.1.0.PortFlapDampened";
inline constexpr std::string_view TransceiverInserted =
    "SwitchEvents.1.0.TransceiverInserted";
inline constexpr std::string_view TransceiverRemoved =
    "SwitchEvents.1.0.TransceiverRemoved";
inline constexpr std::string_view TransceiverThresholdCrossed =
    "SwitchEvents.1.0.TransceiverThresholdCrossed";
inline constexpr std::string_view ASICFault = "SwitchEvents.1.0.ASICFault";

} // namespace switchcore::msg
