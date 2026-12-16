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

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/walks/walk_listing.h"

#include <array>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace deluge::ui::scenes::bind {
class FolderListing;
class Lister;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui {

/// @brief Where a preset search has got to.
enum class WalkPhase : uint8_t {
	Idle,   ///< nothing is being searched for
	Read,   ///< a folder's listing is out
	Done,   ///< a preset was found
	Failed, ///< no preset, or a listing failed
};

/// @brief The first preset that may be used, depth first in sort order: a folder's files before its subfolders.
///
/// One whole folder listed at a time through a walk's lister, the song's instruments beside its files. Going into a
/// subfolder keeps the parent's place as the subfolder's name; coming back lists the parent again and carries on after
/// that name, so the walk holds one listing, never one per level. A level with no subfolder after the one it went into
/// is left without listing it again. The search waits while the lister does.
class PresetWalk {
public:
	/// How deep the search goes. A fixed bound, so a card nested deeper than any real one cannot grow the walk; a
	/// subfolder past it is counted (@ref depthGiveUps) and the search carries on past it.
	static constexpr int32_t kMaxDepth = 8;

	/// @brief Begin a search of @p startDir, listing through @p lister.
	/// @param songInstruments Whether the song's own instruments are listed, and so may be landed on or ruled out.
	/// @param outputType Which kind of preset is wanted.
	/// @param availability Which of the song's instruments may be landed on.
	void arm(deluge::ui::scenes::bind::Lister& lister, std::string_view startDir, bool songInstruments,
	         OutputType outputType, Availability availability);
	/// @brief Advance the search. @return Whether it is still waiting on a listing.
	bool tick();

	[[nodiscard]] bool running() const { return phase_ == WalkPhase::Read; }
	/// @brief What the search found. Meaningful once @ref running is false.
	[[nodiscard]] std::expected<deluge::gui::shell_host::WalkHit, Error> result() const { return result_; }

	/// @name Lenses for the `preset-load` gate's PW-WALK legs.
	/// @{
	/// The deepest the search went: 1 means it never left the start folder.
	[[nodiscard]] int32_t maxDepthReached() const { return maxDepthReached_; }
	/// Folders listed again on the way back up, to carry on after the subfolder left.
	[[nodiscard]] int32_t reReads() const { return reReads_; }
	/// Subfolders not entered because @ref kMaxDepth was reached.
	[[nodiscard]] int32_t depthGiveUps() const { return depthGiveUps_; }
	/// @}

private:
	/// One level of the search.
	struct Frame {
		std::string dir;         ///< the folder it searches
		std::string resumeAfter; ///< the subfolder it went into last; empty before it has gone into one
		bool anyMoreForLater{};  ///< whether a subfolder sorts after @ref resumeAfter, to look in once that one is done
	};

	/// @brief Ask for the top level's listing.
	void request();
	/// @brief Look through the top level's @p listing: a file to land on, else the next subfolder to go into, else up.
	void scan(deluge::ui::scenes::bind::FolderListing listing);
	/// @brief The top level is spent: back up to the nearest level with a subfolder still to look in, listing it again.
	void up();
	void fail(Error error);

	WalkPhase phase_{WalkPhase::Idle};
	deluge::ui::scenes::bind::Lister* lister_{};
	bool songInstruments_{};
	OutputType outputType_{OutputType::SYNTH};
	Availability availability_{Availability::ANY};
	std::array<Frame, kMaxDepth> frames_{};
	int32_t depth_{};
	std::expected<deluge::gui::shell_host::WalkHit, Error> result_{
	    std::unexpected{Error::NO_FURTHER_FILES_THIS_DIRECTION}};
	int32_t maxDepthReached_{};
	int32_t reReads_{};
	int32_t depthGiveUps_{};
};

} // namespace deluge::gui
