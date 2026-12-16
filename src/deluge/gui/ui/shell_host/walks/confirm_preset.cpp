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

#include "gui/ui/shell_host/walks/confirm_preset.h"

#include "base/error.h"
#include "gui/ui/shell_host/walks/walk_listing.h"
#include "storage/preset_acquisition.h"
#include "ui/scenes/bind/ports/lister.h"
#include "util/functions.h" // getInstrumentFolder
#include <cstddef>
#include <cstdint>
#include <expected>
#include <utility>

namespace deluge::gui {

using deluge::gui::shell_host::drop_unavailable;
using deluge::gui::shell_host::hit_of;
using deluge::gui::shell_host::walk_spec;
using deluge::gui::shell_host::WalkHit;
using deluge::ui::scenes::bind::FolderListing;
using deluge::ui::scenes::bind::ListerPoll;

void ConfirmPreset::arm(deluge::ui::scenes::bind::Lister& lister, const deluge::storage::AcquireWalkSpec& spec) {
	lister_ = &lister;
	name_ = spec.name;
	outputType_ = spec.outputType;
	availability_ = spec.availability;
	result_ = std::unexpected{Error::UNSPECIFIED};
	lister_->request(walk_spec(spec.dirPath, outputType_, /*folders=*/false, /*songInstruments=*/true));
	phase_ = Phase::Read;
}

void ConfirmPreset::finish(std::expected<WalkHit, Error> result) {
	result_ = std::move(result);
	phase_ = Phase::Done;
}

void ConfirmPreset::startAnyPreset() {
	// The type's root folder, across the whole song, with the gesture's availability.
	walk_.arm(*lister_, getInstrumentFolder(outputType_), /*songInstruments=*/true, outputType_, availability_);
	phase_ = Phase::Walk;
}

bool ConfirmPreset::tick() {
	if (phase_ == Phase::Walk) {
		if (walk_.tick()) {
			return true;
		}
		finish(walk_.result());
		return false;
	}
	if (phase_ != Phase::Read) {
		return false;
	}
	switch (lister_->poll()) {
	case ListerPoll::Idle:
	case ListerPoll::Waiting:
		return true;
	case ListerPoll::Failed: {
		const auto error =
		    static_cast<Error>(lister_->outcome().error.value_or(static_cast<int16_t>(Error::UNSPECIFIED)));
		if (error == Error::FOLDER_DOESNT_EXIST) {
			startAnyPreset();
			return tick();
		}
		finish(std::unexpected{error});
		return false;
	}
	case ListerPoll::Landed:
		break;
	}
	FolderListing listing = lister_->take();
	drop_unavailable(listing, availability_);
	// The named preset, else the next one after where its name sorts, else from the folder's start: the bare name
	// sorts just before its file, so the scan starts on the file when it is there.
	const std::size_t from = listing.search(name_).index;
	for (std::size_t n = 0; n < listing.size(); ++n) {
		const std::size_t i = (from + n) % listing.size();
		if (!listing.at(i)->folder) {
			finish(hit_of(listing, i));
			return false;
		}
	}
	startAnyPreset();
	return tick(); // on into the walk, whose first listing may land at once
}

} // namespace deluge::gui
