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

#include "storage/browse/walks/slot_name_scan.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "gui/ui/browser/default_name.h"
#include "gui/ui/shell_host/walks/walk_listing.h"
#include "storage/browse/default_name.h"
#include "storage/browse/walks/walk_listing.h"
#include "ui/scenes/bind/ports/lister.h"
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string_view>

namespace deluge::gui {

using deluge::ui::scenes::bind::FolderListing;
using deluge::ui::scenes::bind::ListerPoll;

void SlotNameScan::arm(deluge::ui::scenes::bind::Lister& lister, std::string_view dir, OutputType outputType) {
	lister_ = &lister;
	outputType_ = outputType;
	result_ = std::unexpected{Error::UNSPECIFIED};
	lister_->request(deluge::gui::shell_host::walk_spec(dir, outputType, /*folders=*/false, /*songInstruments=*/true));
	phase_ = ScanPhase::Read;
}

bool SlotNameScan::tick() {
	if (phase_ != ScanPhase::Read) {
		return false;
	}
	switch (lister_->poll()) {
	case ListerPoll::Idle:
	case ListerPoll::Waiting:
		return true;
	case ListerPoll::Failed:
		result_ = std::unexpected{
		    static_cast<Error>(lister_->outcome().error.value_or(static_cast<int16_t>(Error::UNSPECIFIED)))};
		phase_ = ScanPhase::Failed;
		return false;
	case ListerPoll::Landed:
		break;
	}
	const FolderListing listing = lister_->take();
	const char* const thingName = (outputType_ == OutputType::SYNTH) ? "SYNT" : "KIT";
	// The last entry before "<thing>:" is the highest-numbered: the colon sorts after every digit.
	const std::size_t before = listing.search(std::string{thingName} + ":").index;
	std::string last;
	if (before > 0) {
		const std::string_view name = listing.at(before - 1)->name;
		last = std::string{name.substr(0, name.rfind('.'))};
	}
	result_ = deluge::gui::browser::nextSlotName(last, thingName);
	phase_ = ScanPhase::Done;
	return false;
}

} // namespace deluge::gui
