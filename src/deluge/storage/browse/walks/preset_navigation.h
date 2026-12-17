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
#include "storage/browse/walks/walk_listing.h"
#include "storage/preset_acquisition.h"
#include "ui/scenes/bind/ports/lister.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>

class Instrument;

namespace deluge::gui {

/// @brief The preset turn: from an instrument's preset to the next one along its folder, either way.
///
/// One whole folder listed through a walk's lister, the song's instruments beside its files, those with an active
/// session clip left out as the turn's read always left them. A turn moves one preset on (`decideNavigation`); a
/// pile, the detents of a turn made while one of the same output loaded, moves by all of them from where that turn
/// landed (`movePile`).
class PresetNavigation {
public:
	/// @brief Start a turn from @p spec's preset, one preset on in its direction, or by its pile.
	void arm(deluge::ui::scenes::bind::Lister& lister, const deluge::storage::AcquireWalkSpec& spec);
	/// @return Whether it is still waiting on its listing.
	bool tick();
	/// @brief What it landed on, or the error it ended with: NO_ERROR_BUT_GET_OUT when there was nowhere to go.
	[[nodiscard]] std::expected<deluge::gui::shell_host::WalkHit, Error> result() const { return result_; }
	/// @return Where a turn that landed did: what a pile turned meanwhile moves on from.
	[[nodiscard]] const std::optional<deluge::storage::NavigationPile>& landing() const { return landing_; }

private:
	enum class Phase : uint8_t { Idle, Read, Done };
	/// @brief Decide on the folder's @p listing, and finish.
	void decide(deluge::ui::scenes::bind::FolderListing listing);
	void finish(std::expected<deluge::gui::shell_host::WalkHit, Error> result);

	Phase phase_{Phase::Idle};
	deluge::ui::scenes::bind::Lister* lister_{};
	std::string oldName_; ///< the preset moved on from, with its extension
	Instrument* oldInstrument_{};
	int32_t offset_{};
	bool skipInSong_{};
	std::optional<deluge::storage::NavigationPile> pile_;
	std::optional<deluge::storage::NavigationPile> landing_;
	std::expected<deluge::gui::shell_host::WalkHit, Error> result_{std::unexpected{Error::UNSPECIFIED}};
};

} // namespace deluge::gui
