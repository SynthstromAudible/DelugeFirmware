/// @file
/// @brief The host's `KeyboardColumns`: the model actions of the keyboard's sidebar columns, moved here out of the
///        legacy columns, which call them too until they go.

#include "gui/ui/shell_host/keyboard_columns.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/session_macros.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "instruments/classic/source_constants.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/setting_edit.h"
#include "model/edits/setting_step.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "processing/dx7/dx_patch.h"
#include "processing/sound/sound_instrument.h"
#include "project/arrangement.h"
#include "ui/scenes/bind/ports/keyboard_columns.h"
#include "util/menu_entry.h"
#include "util/sound_menu_open.h"

import std.compat;
import deluge.music.core;
import deluge.dsp.fixed.dx7;
import deluge.instruments.classic.state;

namespace deluge::gui::shell_host {

namespace {

using deluge::project::SessionMacro;
using deluge::project::SessionMacroKind;
using deluge::ui::scenes::bind::DxColumnFacts;
using deluge::ui::scenes::bind::DxOperator;
using deluge::ui::scenes::bind::SongChord;

static_assert(deluge::ui::scenes::bind::kSongChordNotes == MAX_NOTES_CHORD_MEM);
static_assert(deluge::ui::scenes::bind::kSongChordSlots == kDisplayHeight);

/// @brief The clip's DX7 synth, or none.
SoundInstrument* dx_synth() {
	Instrument* instrument = getCurrentInstrument();
	if (instrument == nullptr || instrument->type != OutputType::SYNTH) {
		return nullptr;
	}
	auto* sound = static_cast<SoundInstrument*>(instrument);
	return sound->getSynthMode() == SynthMode::Dx7 ? sound : nullptr;
}

class HostKeyboardColumns final : public deluge::ui::scenes::bind::KeyboardColumns {
public:
	void mod_wheel(uint32_t value) override {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack =
		    setupModelStackWithSong(memory, currentSong)->addTimelineCounter(getCurrentClip());
		getCurrentInstrument()->processParamFromInputMIDIChannel(CC_NUMBER_Y_AXIS, static_cast<int32_t>(value), stack,
		                                                         deluge::gui::ui::userWriteWhileRecording());
	}

	[[nodiscard]] DxColumnFacts dx() const override {
		SoundInstrument* sound = dx_synth();
		DxPatch* patch = sound != nullptr ? sound->dx7Patch.ensure() : nullptr;
		if (patch == nullptr) {
			return {};
		}
		DxColumnFacts out{.dx = true, .flash_row = deluge::gui::ui::dxColumnFlashRow()};
		const int algorithm = std::min<uint8_t>(patch->params[134], 31); // a song can carry any byte
		const auto& ops = deluge::dsp::fixed::dx7::kAlgorithms[algorithm];
		for (int32_t op = 0; op < 6; ++op) {
			using deluge::dsp::fixed::dx7::Flag;
			const bool carrier = deluge::dsp::fixed::dx7::has(ops[op], Flag::OUT_BUS_ONE)
			                     || deluge::dsp::fixed::dx7::has(ops[op], Flag::OUT_BUS_TWO);
			out.operators[op] = !patch->opSwitch(op) ? DxOperator::Off
			                    : carrier            ? DxOperator::Carrier
			                                         : DxOperator::Modulator;
		}
		return out;
	}

	void toggle_dx_operator(int32_t op) override {
		SoundInstrument* sound = dx_synth();
		if (sound == nullptr || op < 0 || op >= 6) {
			return;
		}
		if (std::optional<deluge::instruments::classic::DxPatchState> changed = sound->dx7Patch.state()) {
			changed->params[155] ^= static_cast<uint8_t>(1 << op); // the op switches: one bit per op, as opSwitch reads
			// The user's toggle: a step of its own
			deluge::edits::dxPatchFor(*sound, *changed, deluge::edits::setting_step(deluge::edits::next_setting_run()));
		}
	}

	bool open_dx_page(int32_t op) override { return dx_synth() != nullptr && deluge::gui::ui::openShellDxColumn(op); }

	[[nodiscard]] bool scale_offered(deluge::music::ScaleChoice scale) const override {
		if (const auto* preset = std::get_if<deluge::music::ScaleId>(&scale)) {
			return !currentSong->settings().disabled_scales.contains(*preset);
		}
		return currentSong->project.scale.hasUserScale();
	}

	[[nodiscard]] SongChord song_chord(size_t slot) const override {
		SongChord out;
		if (slot >= kDisplayHeight) {
			return out;
		}
		out.count = currentSong->chordMemNoteCount[slot];
		std::copy_n(currentSong->chordMem[slot], MAX_NOTES_CHORD_MEM, out.notes.begin());
		return out;
	}

	void set_song_chord(size_t slot, const SongChord& chord) override {
		if (slot >= kDisplayHeight) {
			return;
		}
		currentSong->chordMemNoteCount[slot] = chord.count;
		std::ranges::copy(chord.notes, currentSong->chordMem[slot]);
	}

	void cycle_macro(uint8_t y, int32_t offset) override {
		SessionMacro m = currentSong->project.session_macros.get()->slots[y];
		int kind = std::to_underlying(m.kind) + offset;
		if (kind >= std::to_underlying(SessionMacroKind::NUM_KINDS)) {
			kind = 0;
		}
		else if (kind < 0) {
			kind = std::to_underlying(SessionMacroKind::NUM_KINDS) - 1;
		}
		m.kind = static_cast<SessionMacroKind>(kind);
		m.clip_id.reset();
		m.output_id.reset();
		m.section = 0;
		switch (m.kind) {
		case SessionMacroKind::CLIP_LAUNCH:
			if (Clip* clip = getCurrentClip()) {
				m.clip_id = clip->id();
			}
			break;
		case SessionMacroKind::OUTPUT_CYCLE:
			if (Output* output = getCurrentOutput()) {
				m.output_id = currentSong->outputIdFor(*output);
			}
			break;
		case SessionMacroKind::SECTION:
			m.section = getCurrentClip()->section();
			break;
		default:
			break;
		}
		set_session_macro(y, m);
	}

	bool exit_overlay() override { return getCurrentUI()->exitUI() == ActionResult::ACTIONED_AND_CAUSED_CHANGE; }
};

} // namespace

deluge::ui::scenes::bind::KeyboardColumns& keyboard_columns() {
	static constinit HostKeyboardColumns host;
	return host;
}

} // namespace deluge::gui::shell_host
