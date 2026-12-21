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

#include "gui/ui/sample_visit.h"
#include "model/edits/preview_scope.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/version_visit.h"
#include "modulation/action/action_type.h"

import std.compat;

namespace deluge::gui::ui {

namespace {

deluge::edits::PreviewScope& visit() {
	static deluge::edits::PreviewScope scope;
	return scope;
}

/// Opened, and not yet closed: a wipe that let go of the scope leaves the visit for its close to put back.
bool visiting = false;
/// Closed ToTake, and not yet taken by a take nor settled: its preview is still open.
bool handed = false;

/// Closes the open visit as Left does: what an auto-load landed stays as one step, else nothing.
/// @return Whether a history wipe let go of what it landed.
bool leave() {
	if (visit().landed()) {
		visit().commit();
		return false;
	}
	return visit().cancel() == deluge::edits::PreviewCancel::PutBack;
}

} // namespace

bool open_sample_visit(ActionType type) {
	settle_sample_visit();
	if (visiting && visit().is_open()) {
		return false;
	}
	visit().open(type);
	visiting = true;
	return true;
}

deluge::edits::StepOpening sample_visit_step() {
	return visit().step();
}

bool close_sample_visit(SampleVisitEnd end) {
	if (!std::exchange(visiting, false)) {
		return false;
	}
	if (end == SampleVisitEnd::ToTake) {
		handed = visit().is_open(); // its preview stays open for the take to take
		return false;
	}
	if (end == SampleVisitEnd::Chosen) {
		visit().commit();
		return false;
	}
	return end == SampleVisitEnd::Left ? leave() : visit().cancel() == deluge::edits::PreviewCancel::PutBack;
}

void take_sample_visit(deluge::edits::VersionVisit& take) {
	if (!std::exchange(handed, false) || !visit().is_open()) {
		return;
	}
	if (!take.adopt_newest()) {
		(void)visit().cancel(); // nothing landed: nothing to take
	}
}

void settle_sample_visit() {
	if (std::exchange(handed, false) && visit().is_open()) {
		(void)leave();
	}
}

} // namespace deluge::gui::ui
