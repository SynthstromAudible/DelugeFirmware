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
/// @brief The host's half of the instrument clip view's steps (`bind::InstrumentClipRoot`), on the state the host still
///        keeps for it.

#include "ports/instrument_clip_root.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/views/clip_transition_running.h"
#include "gui/views/instrument_clip_root.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/drum/non_audio_drum.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/audition_voices.h"
#include "ports/board.h"
#include "ports/drum_selection.h"
#include "ports/engine_host.h"
#include "ports/host_ports.h"
#include "ports/knob_focus.h"
#include "ports/note_clipboard.h"
#include "ports/note_edit_seam.h"
#include "ports/view.h"
#include "processing/engines/audio_engine.h"
#include "storage/load/randomize_drums.h"
#include "ui/scenes/bind/ports/instrument_clip_root.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
import std.compat;

import deluge.ui.gfx.color;

namespace deluge::ports {
namespace {

using deluge::ui::gfx::Color;
using deluge::ui::scenes::instrument_clip::instrument_clip_scene;
using deluge::ui::scenes::instrument_clip::InstrumentClipScene;

/// @brief While the fade at an explode's end runs, the clip's pads and sidebar into the transition store's fade-to
///        rows, as the clip view draws them as it opens: what the fade ends on. The shell's fade needs none: it
///        fades toward the live pads.
void pads_into_fade_store(const InstrumentClip& clip) {
	if (!gui::clip_transition_fading() || gui::clip_transition_running()) {
		return;
	}
	static const deluge::ui::scenes::bind::Ports ports = host_ports();
	const InstrumentClipScene::TransitionImage drawn = instrument_clip_scene().transition_image_on(
	    ports, currentSong->project, {.clip_id = clip.id()}, true, false, true);
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		Color* const row = PadLEDs::imageStore[kDisplayHeight + y];
		uint8_t* const occupancy = PadLEDs::occupancyMaskStore[kDisplayHeight + y];
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			row[x] = drawn[y + 1][x];
		}
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			occupancy[x] = row[x] != Color{} ? 64 : 0;
		}
		PadLEDs::refreshSidebarOccupancy(row, occupancy);
	}
}

class HostInstrumentClipRoot final : public deluge::ui::scenes::bind::InstrumentClipRoot {
public:
	void opening() override {
		// Renders only while the host drives the render itself (boot, and a host with no audio tier): the view's open
		// is where the engine takes its turn, as `main`'s `openedInBackground` takes it.
		AudioEngine::runRoutine();
		InstrumentClip* const clip = getCurrentInstrumentClip();
		if (clip == nullptr) {
			return;
		}
		clip->onKeyboardScreen = false;
		clip->onAutomationClipView = false;
		pads_into_fade_store(*clip);
	}

	void focus() override {
		storage::load::randomizeDrums.cancelWalk();
		ports::note_edit::set_silent(false);
		// The scene draws its tick squares into its own frame: those another view sent to the pad driver go.
		PadLEDs::clearTickSquares(false);
		focus_knobs_on(getCurrentInstrumentClip());
		gui::ui::exit_midi_transpose_scale_mode_if_idle();
		indicator_leds::setLedState(IndicatorLED::TRIPLETS, currentSong->persistentView.tripletsOn);
		indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);
		// The clip's own LEDs, as `main`'s `focusRegained` ends: there are none to show while no clip is current.
		if (getCurrentInstrumentClip() != nullptr) {
			instrumentClipMinder().InstrumentClipMinder::setLedStates();
		}
	}

	void frame() override { storage::load::randomizeDrums.routine(); }

	[[nodiscard]] bool pads_refused() const override {
		return deluge::ports::load_gate_holds_ui()
		       && (deluge::ports::view::current_is(deluge::ui::scenes::root_kind::kInstrumentClip)
		           || storage::load::randomizeDrums.inFlight());
	}

	void playback_changed() override { auditions().reassess_all(current_audition_clip()); }

	[[nodiscard]] bool record_opens_drum_recorder() const override {
		const bool over_row = deluge::ports::view::held(deluge::ui::shell::Gesture::Auditioning)
		                      || deluge::ports::view::held(deluge::ui::shell::Gesture::AddingDrumRow);
		const InstrumentClip* const clip = getCurrentInstrumentClip();
		return over_row && clip != nullptr && clip->output->type == OutputType::KIT
		       && AudioEngine::foregroundRecordingSource() == AudioInputChannel::NONE
		       && playbackHandler.recording == RecordingMode::OFF
		       && (!playbackHandler.isEitherClockActive() || !playbackHandler.ticksLeftInCountIn);
	}

	void drum_knob_turned(int32_t which, int32_t offset) override {
		InstrumentClip* const clip = getCurrentInstrumentClip();
		if (clip == nullptr || clip->output->type != OutputType::KIT
		    || !deluge::ports::view::held(deluge::ui::shell::Gesture::Auditioning)) {
			return;
		}
		auto& kit = static_cast<Kit&>(*clip->output);
		Drum* const selected = kit.selected_drum();
		if (selected == nullptr || selected->type == DrumType::SOUND || kit.getActiveClip() == nullptr) {
			return;
		}
		if (bridge::turn_drum_knob(*currentSong, kit, *static_cast<NonAudioDrum*>(selected), which, offset)) {
			show_drum_name(selected);
		}
	}

	bool learn_knob_pushed(uint8_t which, bool on) override {
		if (!on || !deluge::ports::board::held(deluge::ui::shell::ButtonId::Learn)) {
			return false;
		}
		if (deluge::ports::board::shift()) {
			(void)paste_knob_automation(which);
		}
		else {
			(void)copy_knob_automation(which);
		}
		return true;
	}
};

} // namespace

deluge::ui::scenes::bind::InstrumentClipRoot& instrument_clip_root() {
	static HostInstrumentClipRoot root;
	return root;
}

} // namespace deluge::ports
