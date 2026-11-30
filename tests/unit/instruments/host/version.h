// The version header the firmware's build generates.
#pragma once

#define FIRMWARE_VERSION_MAJOR 0
#define FIRMWARE_VERSION_MINOR 0
#define FIRMWARE_VERSION_PATCH 0

#ifdef __cplusplus
extern char const* kFirmwareVersionString;
extern char const* kFirmwareVersionStringShort;
#else
extern char const* kCommitShort;
#endif
