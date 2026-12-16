#pragma once

#include "util/etl_string.h"
#include <cstdint>
#include <etl/string.h>

#include "util/c_string.h"

#include "plugin/types/sync.h"

using deluge::plugin::SyncLevel;
using deluge::plugin::SyncType;

inline constexpr SyncType SYNC_TYPE_EVEN = SyncType::Even;
inline constexpr SyncType SYNC_TYPE_TRIPLET = SyncType::Triplet;
inline constexpr SyncType SYNC_TYPE_DOTTED = SyncType::Dotted;

// Triplet swing not supported yet.
#define MIN_SWING_INERVAL 1
#define MAX_SWING_INTERVAL (std::to_underlying(SyncType::Triplet) - 1)
#define NUM_SWING_INTERVALS std::to_underlying(SyncType::Triplet)

inline constexpr SyncLevel SYNC_LEVEL_NONE = SyncLevel::None;
inline constexpr SyncLevel SYNC_LEVEL_WHOLE = SyncLevel::Whole;
inline constexpr SyncLevel SYNC_LEVEL_2ND = SyncLevel::Half;
inline constexpr SyncLevel SYNC_LEVEL_4TH = SyncLevel::Quarter;
inline constexpr SyncLevel SYNC_LEVEL_8TH = SyncLevel::Eighth;
inline constexpr SyncLevel SYNC_LEVEL_16TH = SyncLevel::Sixteenth;
inline constexpr SyncLevel SYNC_LEVEL_32ND = SyncLevel::ThirtySecond;
inline constexpr SyncLevel SYNC_LEVEL_64TH = SyncLevel::SixtyFourth;
inline constexpr SyncLevel SYNC_LEVEL_128TH = SyncLevel::OneHundredTwentyEighth;
inline constexpr SyncLevel SYNC_LEVEL_256TH = SyncLevel::TwoHundredFiftySixth;

#define MAX_SYNC_LEVEL 9
#define NUM_SYNC_VALUES 28

SyncLevel syncValueToSyncLevel(int32_t option);

SyncType syncValueToSyncType(int32_t value);

void syncValueToString(uint32_t value, etl::istring& buffer, int32_t tickMagnitude);

/** Modulus of value as a non-zero SyncLevel valid for Swing interval. */
int32_t wrapSwingIntervalSyncLevel(int32_t value);
