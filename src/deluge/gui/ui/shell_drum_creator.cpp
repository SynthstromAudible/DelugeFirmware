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

#include "gui/ui/shell_drum_creator.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_host_ui.h"
#include "ports/browser_host.h"
#include "ports/clip_edits.h"
#include "ports/sample_visit.h"

#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"
#include "ports/instrument_clip_view.h"
#include "ports/view.h"
#include "processing/sound/sound_drum.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "storage/multi_range/multisample_range.h"
#include "util/menu_entry.h"

#include "project/clip_address.h"
#include "project/topology/ids.h"
import std;

namespace deluge::gui::ui {

namespace {

/// The drum the creator made for the guest now open, until the guest closes.
SoundDrum* creatorDrum = nullptr;
/// Whether BACK with no file undoes the creator's sample visit (`openShellDrumCreator`).
bool creatorUndoesOnBack = false;

/// Whether @p kit still holds @p drum: the guest's own loads can replace a kit's drums before it closes.
bool kitHolds(const Kit& kit, const SoundDrum* drum) {
	for (const Drum* d : kit.drums()) {
		if (d == drum) {
			return true;
		}
	}
	return false;
}

/// `soundEditor.getCurrentAudioFileHolder()->filePath.isEmpty()` for a new drum: its first range's file.
bool fileChosen(SoundDrum& drum) {
	if (std::ssize(drum.sourceResources[0].ranges) == 0) {
		return false;
	}
	const auto* range = static_cast<const MultisampleRange*>(drum.sourceResources[0].ranges.getElement(0));
	return !range->sampleHolder.filePath.empty();
}

} // namespace

bool openShellDrumCreator(InstrumentClip* clip, SoundDrum* drum, bool undo_on_back) {
	// `enterDrumCreator`'s `soundEditor.setup(clip, &menu_item::file0SelectorMenu, 0)`: a kit clip under the clip view,
	// on source 0's file selector, whose hook pushes the browser.
	if (!openMenu(clip, /*sourceIndex=*/0, /*performanceView=*/false, /*sessionOrArrangerRoot=*/false,
	              /*sessionViewRoot=*/false, /*kitGlobalFx=*/false, MenuNode::Osc0FileSelector)) {
		return false;
	}
	creatorDrum = drum;
	creatorUndoesOnBack = undo_on_back;
	// Legacy opens the browser over the clip view with no editor; its exit leaves the UI mode alone.
	shellHostUI.markVisitWithoutEditor();
	// The browser is pushed from the menu's next render, after this returns; `enterDrumCreator` opens it with no
	// `beginScreen`, so the file selector's own blink is never armed.
	deluge::ports::setShellBrowserFromDrumCreator(true);
	return true;
}

bool openShellDrumRecorder(InstrumentClip* clip) {
	// `enterDrumCreator`'s `soundEditor.setup(clip, &menu_item::file0SelectorMenu, 0)` and `openUI(&audioRecorder)`.
	// No drum is remembered: legacy deletes a creator's drum only on the browser's exit, and a take's drum stays.
	if (!openMenu(clip, /*sourceIndex=*/0, /*performanceView=*/false, /*sessionOrArrangerRoot=*/false,
	              /*sessionViewRoot=*/false, /*kitGlobalFx=*/false, MenuNode::Osc0Recorder)) {
		return false;
	}
	// And should the recorder refuse, the fallback's file selector, whose browser legacy opens on the new drum.
	landMenuOnFileSelectorIfRecorderRefuses();
	// Legacy opens the recorder over the clip view with no editor; the take's end leaves the UI mode alone.
	shellHostUI.markVisitWithoutEditor();
	return true;
}

void forgetShellDrumCreator() {
	if (std::exchange(creatorDrum, nullptr) != nullptr) {
		(void)deluge::ports::close_sample_visit(
		    deluge::ports::SampleVisitEnd::Chosen); // what it landed stands, as a guest's teardown leaves it
	}
	deluge::ports::setShellBrowserFromDrumCreator(false);
}

void discardShellDrumCreatorBeforeClose() {
	SoundDrum* drum = std::exchange(creatorDrum, nullptr);
	if (drum == nullptr) {
		return;
	}
	Kit* kit = getCurrentKit();
	if (kit == nullptr || !kitHolds(*kit, drum)) {
		(void)deluge::ports::close_sample_visit(
		    deluge::ports::SampleVisitEnd::Dropped); // what it landed and still stands is undone
		return;
	}
	InstrumentClip* clip = getCurrentInstrumentClip();
	// With no file chosen the visit's row and drum are undone; with one, they and the sample are one step
	const bool chosen = fileChosen(*drum);
	if (!deluge::ports::close_sample_visit(chosen || !std::exchange(creatorUndoesOnBack, false)
	                                           ? deluge::ports::SampleVisitEnd::Chosen
											   : deluge::ports::SampleVisitEnd::Dropped)) {
		if (deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kInstrumentClip)) {
			deluge::ports::view::redraw_grid();
		}
		return;
	}
	// A history wipe let go of the visit: `SampleBrowser::exitAction`
	// (`origin/main:src/deluge/gui/ui/browser/sample_browser.cpp`) deletes the drum, only with no file chosen, and
	// only while the kit holds a drum no row uses.
	if (kit->getFirstUnassignedDrum(clip) != nullptr && !chosen && drum->id()) {
		deluge::ports::remove_drum(project::ClipAddress{.clip_id = clip->id()}, project::KitRowId{*drum->id()});
		if (deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kInstrumentClip)) {
			deluge::ports::view::redraw_grid();
		}
	}
}

} // namespace deluge::gui::ui
