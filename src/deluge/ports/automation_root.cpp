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

/// @file
/// @brief The host's half of the automation view's steps (`bind::AutomationRoot`), on the state the host still keeps
///        for it.

#include "ports/automation_root.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/shell_root_view.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "hid/led/indicator_leds.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/edits/cable_model.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_selection.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_targets.h"
#include "modulation/patch/patch_cable_set.h"
#include "ports/arrangement_rows.h"
#include "ports/board.h"
#include "ports/knob_focus.h"
#include "ports/note_clipboard.h"
#include "ports/view.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "storage/load/randomize_drums.h"
#include "synth/modulation/cable.h"
#include "ui/controls/knob_focus.h"
#include "ui/scenes/bind/param_facts.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/automation_root.h"
#include "ui/scenes/root_kinds.h"
#include "ui/shell/profile.h"
import std.compat;

namespace deluge::ports {
namespace {

/// @brief @p clip's param selection cleared, as `initParameterSelection` clears it: no param, no shortcut remembered.
void clear_selection(::Clip& clip) {
	clip.selectedParam.reset();
	clip.lastSelectedParamShortcutX = kNoSelection;
	clip.lastSelectedParamShortcutY = kNoSelection;
	clip.lastSelectedPatchSource = PatchSource::None;
	clip.lastSelectedParamArrayPosition = 0;
}

/// @brief Whether @p clip's current sound holds the cable @p index (a packed cable word) in the model's list, which
///        shows an edit before the player follows it.
bool cable_held(::Clip& clip, int32_t index) {
	ParamManagerForTimeline* const params = clip.getCurrentParamManager();
	PatchCableSet* const set = params != nullptr ? params->getPatchCableSetAllowJibberish() : nullptr;
	if (set == nullptr) {
		return false;
	}
	PatchSource source{};
	deluge::synth::CableTarget destination{};
	PatchCableSet::dissectParamId(index, &destination, &source);
	return deluge::edits::cables::index_in(set->cableList(), source, destination).has_value();
}

/// @brief Whether the cable @p index (a packed cable word) is one a sound's shortcut pad names: its lane stays
///        selected without its cable, which an edit makes.
bool shortcut_cable(int32_t index) {
	for (const auto& column : deluge::modulation::params::kSoundParamShortcuts) {
		for (const std::optional<deluge::project::ParamTarget>& cell : column) {
			if (!cell
			    || !deluge::ui::scenes::bind::is_cable(
			        {.plugin = deluge::project::OwnerPlugin::INSTRUMENT, .target = *cell})) {
				continue;
			}
			const std::optional<deluge::bridge::RuntimeParam> runtime =
			    deluge::bridge::runtimeParamOf(deluge::project::OwnerPlugin::INSTRUMENT, *cell);
			if (runtime && runtime->index == index) {
				return true;
			}
		}
	}
	return false;
}

/// @brief What the view writes to the model as it opens on a clip (`main`'s `initializeView` and
///        `openedInBackground`): the clip remembers the automation view as its own (and not the keyboard), a selection
///        the clip's type change since it was made left invalid is cleared, and a kit's affect-entire follows the
///        param selected (a kit-wide param's lane is the kit's, a drum's the row's).
void open_on_clip() {
	::Clip* const current = getCurrentClip();
	if (current == nullptr) {
		return;
	}
	// The song, arranger and keyboard views come back here for this clip.
	current->onAutomationClipView = true;
	InstrumentClip* const clip = getCurrentInstrumentClip();
	if (clip == nullptr || current != clip) {
		return;
	}
	clip->onKeyboardScreen = false;
	const OutputType type = clip->output->type;
	if (type != clip->lastSelectedOutputType) {
		if (deluge::bridge::runtimePairOf(clip->selectedParam).index != deluge::modulation::params::kNoParamID) {
			clear_selection(*clip);
		}
		clip->lastSelectedOutputType = type;
	}
	// An arp param is the kit's own arp's and a drum's alike, so it leaves the setting as it is.
	if (type == OutputType::KIT && clip->selectedParam
	    && clip->selectedParam->target.space != deluge::project::ParamSpace::ARP
	    && clip->selectedParam->target.space != deluge::project::ParamSpace::MIDI_CC) {
		clip->affectEntire = clip->selectedParam->plugin == deluge::project::OwnerPlugin::GLOBAL_EFFECTABLE;
	}
}

/// @brief A selected cable the clip's sound no longer holds, and no shortcut names, cleared: the view goes back to
///        the overview (`main`'s `focusRegained`).
void clear_vanished_cable(::Clip& clip) {
	if (!clip.selectedParam || !deluge::ui::scenes::bind::is_cable(*clip.selectedParam)) {
		return;
	}
	const deluge::bridge::RuntimeParam selected = deluge::bridge::runtimePairOf(clip.selectedParam);
	if (!cable_held(clip, selected.index) && !shortcut_cable(selected.index)) {
		clear_selection(clip);
	}
}

/// @brief `main`'s `focusRegained` statements on the shared legacy state: the shared `View` takes its focus
///        with the knobs on the song (the arrangement, affect-entire on) or the clip, the LEDs the view does not own go
///        out, an instrument clip's minder LEDs are set and a MIDI-transpose clip leaves scale mode.
void focus_regained() {
	if (automation_on_arranger_view()) {
		indicator_leds::setLedState(IndicatorLED::BACK, false);
		indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);
		currentSong->persistentView.affectEntire = true;
		focus_knobs_on(currentSong);
		return;
	}
	Clip* const clip = getCurrentClip();
	if (clip == nullptr) {
		return;
	}
	if (clip->type == ClipType::AUDIO) {
		indicator_leds::setLedState(IndicatorLED::BACK, false);
		indicator_leds::setLedState(IndicatorLED::AFFECT_ENTIRE, true);
		focus_knobs_on(clip);
		return;
	}
	clear_vanished_cable(*clip);
	focus_knobs_on(clip);
	gui::ui::exit_midi_transpose_scale_mode_if_idle();
	// The instrument clip's LEDs as its clip view lights them: the keyboard's off
	indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);
	instrumentClipMinderSetLedStates(instrumentClipMinder());
}

class HostAutomationRoot final : public deluge::ui::scenes::bind::AutomationRoot {
public:
	void opening(bool from_arrangement) override {
		// A press the arranger took on an empty row before the view was left ended under another root; its release is
		// not this view's to take.
		audition_row_.reset();
		if (!from_arrangement) {
			open_on_clip();
		}
	}

	void focus() override { focus_regained(); }

	bool frame() override {
		if (currentSong == nullptr) {
			return false;
		}
		::Clip* const clip = automation_on_arranger_view() ? nullptr : getCurrentClip();
		if (clip != nullptr && clip->type == ClipType::INSTRUMENT) {
			storage::load::randomizeDrums.routine();
		}
		return true;
	}

	bool param_knob_turned(int32_t which, int32_t offset) override {
		return gui::ui::routeGoldTurnToRoot(which, offset);
	}

	bool knob_pushed(uint8_t which, bool on) override {
		if (on && !automation_in_automation_editor()
		    && deluge::ports::board::held(deluge::ui::shell::ButtonId::Learn)) {
			if (deluge::ports::board::shift()) {
				(void)paste_knob_automation(which);
			}
			else {
				(void)copy_knob_automation(which);
			}
			return true;
		}
		// As the current UI, the root view's button already took the push to the scene; handed on from a UI over the
		// view, it reaches the root here.
		if (!view::current_is(deluge::ui::scenes::root_kind::kAutomation)) {
			(void)gui::ui::routeGoldPushToRoot(which, on);
		}
		return false;
	}

	bool audition_pad(int32_t y, int32_t velocity, bool overview_idle) override {
		if (velocity == 0) {
			if (audition_row_ != y) {
				return false;
			}
			audition_row_.reset();
			(void)arrangerAuditionPadUnder(y, velocity, getRootUI());
			return true;
		}
		if (!view::root_is(deluge::ui::scenes::root_kind::kAutomation) || !automation_on_arranger_view()
		    || !overview_idle || knob_focus().vu_meter || y < 0 || y >= kDisplayHeight) {
			return false;
		}
		const auto rows = arrangement_rows().rows_on_screen();
		if (static_cast<size_t>(y) < rows.size() && rows[y].has_value()) {
			return false;
		}
		audition_row_ = y;
		(void)arrangerAuditionPadUnder(y, velocity, getRootUI());
		return true;
	}

private:
	/// The arrangement row whose audition press the arranger took, which takes its release.
	std::optional<int32_t> audition_row_;
};

} // namespace

deluge::ui::scenes::bind::AutomationRoot& automation_root() {
	static HostAutomationRoot root;
	return root;
}

} // namespace deluge::ports
