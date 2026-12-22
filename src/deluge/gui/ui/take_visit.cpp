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
#include "gui/ui/take_visit.h"
#include "gui/ui/sample_visit.h"
#include "model/edits/version_visit.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"

import std.compat;

namespace deluge::gui::ui {

namespace {

deluge::edits::VersionVisit& visit() {
	// Undo and redo wait for the take: its sound, source and range must not change under it. Never destroyed: at
	// the program's end the history and the song it would put back into may already be gone
	alignas(deluge::edits::VersionVisit) static std::byte storage[sizeof(deluge::edits::VersionVisit)];
	static deluge::edits::VersionVisit* const take =
	    new (storage) deluge::edits::VersionVisit{ActionType::SETTING_EDIT, deluge::edits::VisitReversion::Refused};
	return *take;
}

} // namespace

bool open_take_visit() {
	if (visit().is_open() || currentSong == nullptr) {
		return false;
	}
	if (!visit().open(*currentSong)) {
		settle_sample_visit();
		return false;
	}
	take_sample_visit(visit()); // a browser's RECORD: what its visit landed is the take's
	return true;
}

deluge::edits::VersionVisit* take_visit() {
	return visit().is_open() ? &visit() : nullptr;
}

std::optional<deluge::edits::VisitCancel> close_take_visit(TakeVisitEnd end) {
	if (!visit().is_open()) {
		settle_sample_visit(); // a browser's RECORD no take followed: its visit stands as Left leaves it
		return std::nullopt;   // never opened, or a history wipe (a song load) let go of it
	}
	if (end == TakeVisitEnd::Kept) {
		visit().commit();
		return std::nullopt;
	}
	return visit().cancel();
}

bool take_running() {
	return visit().is_open();
}

} // namespace deluge::gui::ui
