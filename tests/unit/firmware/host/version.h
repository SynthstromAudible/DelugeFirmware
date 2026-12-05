// The version header the firmware's build generates, with its names.
#pragma once

// NOLINTBEGIN(cppcoreguidelines-macro-usage,cppcoreguidelines-macro-to-enum,modernize-macro-to-enum)
#define FIRMWARE_VERSION_MAJOR 0
#define FIRMWARE_VERSION_MINOR 0
#define FIRMWARE_VERSION_PATCH 0
// NOLINTEND(cppcoreguidelines-macro-usage,cppcoreguidelines-macro-to-enum,modernize-macro-to-enum)

// NOLINTBEGIN(bugprone-dynamic-static-initializers,readability-identifier-naming)
#ifdef __cplusplus
extern char const* kFirmwareVersionString;
extern char const* kFirmwareVersionStringShort;
#else
extern char const* kCommitShort;
#endif
// NOLINTEND(bugprone-dynamic-static-initializers,readability-identifier-naming)
