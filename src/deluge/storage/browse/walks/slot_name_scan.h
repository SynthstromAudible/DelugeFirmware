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

#include "definitions_cxx.hpp"

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace deluge::ui::scenes::bind {
class Lister;
}

namespace deluge::storage::browse {

/// @brief Where a @ref SlotNameScan has got to.
enum class ScanPhase : uint8_t { Idle, Read, Done, Failed };

/// @brief The name a new blank instrument takes: the slot after the highest-numbered preset of its type.
///
/// One folder listed whole through a walk's lister, the song's instruments of the type beside the card's files: a
/// numbered synth that exists only in memory still takes its slot. The highest-numbered entry is the last one before
/// "<thing>:", the colon sorting after every digit. The scan waits while the lister does.
class SlotNameScan {
public:
	/// @brief Start a scan of @p dir for @p outputType's next slot name, listing through @p lister.
	void arm(deluge::ui::scenes::bind::Lister& lister, std::string_view dir, OutputType outputType);

	/// @brief Advance the scan.
	/// @return Whether it is still waiting on its listing.
	bool tick();

	[[nodiscard]] bool running() const { return phase_ == ScanPhase::Read; }

	/// @brief The slot name, or the error the listing ended with. Meaningful once @ref running is false.
	[[nodiscard]] std::expected<std::string, Error> result() const { return result_; }

private:
	ScanPhase phase_{ScanPhase::Idle};
	deluge::ui::scenes::bind::Lister* lister_{};
	OutputType outputType_{OutputType::SYNTH};
	std::expected<std::string, Error> result_{std::unexpected{Error::UNSPECIFIED}};
};

} // namespace deluge::storage::browse
