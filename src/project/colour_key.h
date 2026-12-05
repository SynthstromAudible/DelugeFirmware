#pragma once

/// @file
/// @brief A new clip's or note row's colour offset: a hash of the song's colour seed and a key naming the thing, so
///        the same seed gives the same colours whatever other random draws came before or between.

#include "project/topology/ids.h"

#include <cstdint>
#include <variant>

namespace deluge::project {

/// @brief A clip, by its id.
struct ClipColourKey {
	ClipId clip{};
};

/// @brief A melodic clip's row, by its clip and pitch: the same pitch in the same clip keeps its colour.
struct PitchRowColourKey {
	ClipId clip{};
	int32_t y{};
};

/// @brief A kit clip's row, by its row id.
struct KitRowColourKey {
	NoteRowId row{};
};

/// @brief What a colour is derived from. Each kind hashes in a domain of its own.
using ColourKey = std::variant<ClipColourKey, PitchRowColourKey, KitRowColourKey>;

/// The largest offset a new clip takes (inclusive).
inline constexpr int32_t kClipColourMax = 72;
/// The largest offset a new row takes (inclusive).
inline constexpr int32_t kRowColourMax = 71;
/// The colour seed a host build uses when none is pinned: the generators' boot seed.
inline constexpr uint32_t kHostColourSeed = 380116160;

/// @brief The colour offset for @p key under @p seed.
/// @param max The largest offset, inclusive; at least 0.
/// @return An offset from 0 to @p max.
[[nodiscard]] int16_t colour_offset_for(uint32_t seed, const ColourKey& key, int32_t max);

} // namespace deluge::project
