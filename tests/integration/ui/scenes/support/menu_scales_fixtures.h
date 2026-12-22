#pragma once

/// @file
/// @brief The fixtures of the two preset-scale checklists: a guard over both sets and the asymmetric set every
///        example starts from.

#include "model/song/song.h"
#include "project/lane_write_scope.h"
#include "storage/flash_storage.h"

#include <cstddef>
#include <cstdint>
#include <string>

import deluge.music.core;

namespace deluge::ui::scenes::spec::scales {

/// @brief Saves and restores both sets, so no example leaks into the next.
struct ScalesGuard {
	deluge::music::ScaleSet saved_flash = FlashStorage::defaultDisabledScales;
	deluge::music::ScaleSet saved_song{};
	Song* song = currentSong;

	ScalesGuard() {
		if (song != nullptr) {
			saved_song = song->settings().disabled_scales;
		}
	}
	ScalesGuard(const ScalesGuard&) = delete;
	ScalesGuard& operator=(const ScalesGuard&) = delete;
	~ScalesGuard() {
		FlashStorage::defaultDisabledScales = saved_flash;
		if (song != nullptr) {
			{
				const deluge::project::DefaultWriteScope seed{
				    deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
				deluge::project::SongSettings written = song->settings();
				written.disabled_scales = saved_song;
				song->writeSettings(written);
			}
		}
	}
};

/// @brief A repeatable, asymmetric starting set -- not all-on and not all-off, so a renderer that drew one box for
///        every row would be visible.
inline deluge::music::ScaleSet sentinel_bits() {
	deluge::music::ScaleSet set;
	for (const deluge::music::ScaleId id : deluge::music::built_in_scales().ids()) {
		if (deluge::music::built_in_scales().index_of(id) % 3 == 1) {
			set.add(id);
		}
	}
	return set;
}

/// @brief The set with every built-in scale it lacks and none it has.
inline deluge::music::ScaleSet complement(deluge::music::ScaleSet set) {
	deluge::music::ScaleSet out;
	for (const deluge::music::ScaleId id : deluge::music::built_in_scales().ids()) {
		if (!set.contains(id)) {
			out.add(id);
		}
	}
	return out;
}

/// @brief Whether the scale at place @p index is in @p set.
inline bool has(const deluge::music::ScaleSet& set, size_t index) {
	return set.contains(*deluge::music::built_in_scales().at(index));
}

/// @brief @p set as the lowercase hex of its bits by place, the way the reference rows hold a bitset.
inline std::string bits_hex(const deluge::music::ScaleSet& set) {
	static constexpr char kDigits[] = "0123456789abcdef";
	const std::size_t count = deluge::music::built_in_scales().size();
	const uint64_t bits = deluge::music::built_in_scales().bits_of(set);
	std::string out;
	for (size_t nibble = (count + 3) / 4; nibble > 0; nibble--) {
		out += kDigits[(bits >> ((nibble - 1) * 4)) & 0xFU];
	}
	return out;
}

} // namespace deluge::ui::scenes::spec::scales
