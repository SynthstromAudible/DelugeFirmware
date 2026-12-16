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
#include "gui/ui/shell_host/walks/preset_walk.h"
#include "gui/ui/shell_host/walks/walk_listing.h"
#include "storage/preset_acquisition.h"

#include <cstdint>
#include <expected>
#include <string>

namespace deluge::ui::scenes::bind {
class Lister;
}

namespace deluge::gui {

/// @brief The SYNTH/KIT change-type: the preset a clip last had of the new type, else the next one after it that may
///        be used, wrapping to the folder's start, else any at all.
///
/// One whole folder listed through a walk's lister, the song's instruments beside its files. "Any at all" is the
/// whole-type Unlaunched search, run by an embedded @ref PresetWalk on the same lister; a folder that does not exist
/// goes there too.
class ConfirmPreset {
public:
	/// @brief Start the change-type @p spec asks for, listing through @p lister.
	void arm(deluge::ui::scenes::bind::Lister& lister, const deluge::storage::AcquireWalkSpec& spec);
	/// @return Whether it is still waiting on a listing.
	bool tick();
	/// @brief What it landed on, or the error it ended with. Meaningful once @ref tick has returned false.
	[[nodiscard]] std::expected<deluge::gui::shell_host::WalkHit, Error> result() const { return result_; }

private:
	enum class Phase : uint8_t { Idle, Read, Walk, Done };
	void finish(std::expected<deluge::gui::shell_host::WalkHit, Error> result);
	void startAnyPreset();

	Phase phase_{Phase::Idle};
	PresetWalk walk_{};
	deluge::ui::scenes::bind::Lister* lister_{};
	std::string name_; ///< the preset asked for, without its extension
	OutputType outputType_{OutputType::SYNTH};
	Availability availability_{Availability::ANY};
	std::expected<deluge::gui::shell_host::WalkHit, Error> result_{std::unexpected{Error::UNSPECIFIED}};
};

} // namespace deluge::gui
