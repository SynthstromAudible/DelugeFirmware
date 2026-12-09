/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "plugin/clap/ext/budget.h"
#include "plugin/types/cull_kind.h"

#include <clap/plugin.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

/// @file
/// @brief The voice cull's walk: every budgeted thing the host renders (the legacy sounds as one, each hosted
/// instrument as another), each through its deluge.budget table.
namespace deluge::audio {

/// @brief The cull's participants, at most kCapacity.
/// @details The caller holds the render out across best() and cull(), so the pick and the cull see the same voices.
class CullParticipants {
public:
	static constexpr std::size_t kCapacity = 32;

	/// @brief Adds @p plugin with its budget table. @return false when full or when @p budget is null.
	bool add(const clap_plugin_t* plugin, const plugin::clap::DelugeBudget* budget) {
		if (count_ == kCapacity || budget == nullptr) {
			return false;
		}
		entries_[count_++] = {.plugin = plugin, .budget = budget};
		return true;
	}
	/// @brief Removes @p plugin, if it is a participant; the others keep their order.
	void remove(const clap_plugin_t* plugin) {
		std::size_t kept = 0;
		for (std::size_t i = 0; i < count_; ++i) {
			if (entries_[i].plugin != plugin) {
				entries_[kept++] = entries_[i];
			}
		}
		count_ = kept;
	}
	/// @return The participant whose victim rates strictly highest (the first on a tie), or none when no participant
	/// has a voice to give. @p skip_leaving passes over voices already fading at the cull rate.
	[[nodiscard]] std::optional<std::size_t> best(bool skip_leaving) const {
		std::optional<std::size_t> pick;
		uint32_t best_rating = 0;
		for (std::size_t i = 0; i < count_; ++i) {
			uint32_t rating = 0;
			if (entries_[i].budget->cull_rating(entries_[i].plugin, skip_leaving, &rating)
			    && (!pick || best_rating < rating)) {
				pick = i;
				best_rating = rating;
			}
		}
		return pick;
	}
	/// @brief Culls participant @p index's rated victim.
	void cull(std::size_t index, plugin::CullKind kind) const {
		entries_[index].budget->cull(entries_[index].plugin, static_cast<uint8_t>(kind));
	}
	/// @return Every participant's voices.
	[[nodiscard]] uint32_t voices() const {
		uint32_t n = 0;
		for (std::size_t i = 0; i < count_; ++i) {
			n += entries_[i].budget->voice_count(entries_[i].plugin);
		}
		return n;
	}
	/// @return The participants.
	[[nodiscard]] std::size_t size() const { return count_; }

private:
	struct Entry {
		const clap_plugin_t* plugin = nullptr;
		const plugin::clap::DelugeBudget* budget = nullptr;
	};
	std::array<Entry, kCapacity> entries_{};
	std::size_t count_ = 0;
};

} // namespace deluge::audio
