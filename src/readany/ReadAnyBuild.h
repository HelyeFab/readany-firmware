#pragma once

// Build identity for this firmware.
//
// The tree is a CrossPoint Reader fork (MIT, see LICENSE and
// docs/readany/HANDOVER.md). These constants are what make it *this* firmware
// rather than an upstream build that happens to carry extra code.
namespace readanybuild {

// Shown in the web status endpoint and the About screen.
inline constexpr const char* NAME = "ReadAny Reader";

// GitHub "owner/repo" whose releases carry THIS firmware's images.
//
// Empty disables the built-in updater entirely. That is deliberate: while it
// pointed at crosspoint-reader/crosspoint-reader, "Check for updates" would
// download official CrossPoint and replace this build. Set it once the ReadAny
// releases repository exists, e.g. "HelyeFab/readany-firmware".
inline constexpr const char* UPDATE_REPO = "";

}  // namespace readanybuild
