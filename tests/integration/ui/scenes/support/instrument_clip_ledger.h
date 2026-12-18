#pragma once
/// @file
/// @brief The instrument clip view's differential cases: each with the completeness-ledger row it closed and the song
///        it plays on, the seeded walks, and the transition images' songs; the live differential, the freezer and the
///        frozen legs read them from here.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "project/clip_address.h"
#include "project/note_probability.h"
#include "support/clip_note_rig.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"

#include "gui/ui/shell_host/host_ports.h"

#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "project/iterance.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

import deluge.ui.gfx.color;

namespace deluge::ui::test::instrument_clip_ledger {

namespace diff = deluge::ui::test::differential;
namespace cn = deluge::ui::test::clip_note;
namespace ic = deluge::ui::test::instrument_clip;
namespace ne = deluge::ui::test::note_edit;
namespace project = deluge::project;
using cn::Steps;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief A case, the ledger row it closed and the song it plays on.
struct LedgerCase {
	diff::Case c;
	ic::SongKind song;
	int ledger_row;
};

constexpr uint8_t kMute = 16;
constexpr uint8_t kAudition = 17;

/// @brief The rows @p k's notes show on.
[[nodiscard]] inline cn::Rows rows(ic::SongKind k) {
	return cn::rows_of(ic::clip_note_kind(k));
}

inline void add(std::vector<LedgerCase>& out, std::string name, ic::SongKind song, int row, const Steps& steps) {
	out.push_back({.c = {.name = std::move(name), .steps = steps.s}, .song = song, .ledger_row = row});
}

/// @brief A seeded walk over the scene's gestures that keep the view: edit, audition and mute pads, every encoder with
///        and without X, Y, SHIFT, LEARN, AFFECT ENTIRE or the tempo encoder held, SELECT, BACK, PLAY, TRIPLETS and
///        waits past the hold time. The buttons that leave the view (KEYBOARD, CLIP, SESSION) have their own cases, and
///        SHIFT + SELECT is never pressed: the settings menu it opens takes the input through the host's guest, which
///        the parity scripts cover.
///        Every pad and button pressed is let go later in the walk or at its end.
inline std::vector<diff::Step> walk(uint32_t seed, size_t length, const cn::Rows& rows) {
	uint32_t state = (seed * 2654435761U) + 1;
	auto next = [&](uint32_t n) {
		state = (state * 1664525U) + 1013904223U;
		return (state >> 8) % n;
	};
	constexpr std::array kButtons{ButtonId::Shift,        ButtonId::YEnc,    ButtonId::XEnc,     ButtonId::SelectEnc,
	                              ButtonId::Back,         ButtonId::Play,    ButtonId::TempoEnc, ButtonId::Learn,
	                              ButtonId::AffectEntire, ButtonId::Triplets};
	constexpr std::array kEncoders{EncoderRole::Select, EncoderRole::Horizontal, EncoderRole::Vertical,
	                               EncoderRole::GoldUpper, EncoderRole::Tempo};
	const std::array<uint8_t, 4> pad_rows{rows.r0, rows.r1, rows.r2, rows.empty};
	std::vector<diff::Step> out;
	std::vector<std::pair<uint8_t, uint8_t>> pads_down;
	std::vector<ButtonId> buttons_down;
	for (size_t i = 0; i < length; ++i) {
		switch (next(6)) {
		case 0:
		case 1:
		case 2: {
			if (!pads_down.empty() && next(2) == 0) {
				const size_t k = next(static_cast<uint32_t>(pads_down.size()));
				out.push_back(diff::Step::pad(pads_down[k].first, pads_down[k].second, false));
				pads_down.erase(pads_down.begin() + static_cast<std::ptrdiff_t>(k));
				break;
			}
			const uint32_t column = next(10);
			const auto x = static_cast<uint8_t>(column < 7 ? 2 + column : column == 7 ? kMute : kAudition);
			const uint8_t y = pad_rows[next(pad_rows.size())];
			if (std::ranges::find(pads_down, std::pair{x, y}) != pads_down.end()) {
				break;
			}
			diff::Step step = diff::Step::pad(x, y, true);
			if (next(4) == 0) {
				step = step.then_wait(static_cast<uint16_t>(100 + next(600)));
			}
			out.push_back(step);
			pads_down.emplace_back(x, y);
			break;
		}
		case 3: {
			const ButtonId b = kButtons[next(kButtons.size())];
			if (auto down = std::ranges::find(buttons_down, b); down != buttons_down.end()) {
				out.push_back(diff::Step::press(b, false));
				buttons_down.erase(down);
				break;
			}
			if (b == ButtonId::SelectEnc && std::ranges::find(buttons_down, ButtonId::Shift) != buttons_down.end()) {
				break;
			}
			out.push_back(diff::Step::press(b, true));
			buttons_down.push_back(b);
			break;
		}
		case 4:
			if (!buttons_down.empty()) {
				out.push_back(diff::Step::press(buttons_down.back(), false));
				buttons_down.pop_back();
				break;
			}
			[[fallthrough]];
		default: {
			const EncoderRole role = kEncoders[next(kEncoders.size())];
			const auto size = static_cast<int8_t>(role == EncoderRole::Select ? 1 : 1 + next(2));
			const bool left = role != EncoderRole::Tempo && next(2) == 0;
			out.push_back(diff::Step::turn(role, static_cast<int8_t>(left ? -size : size)));
			break;
		}
		}
	}
	for (const auto& [x, y] : pads_down) {
		out.push_back(diff::Step::pad(x, y, false));
	}
	for (const ButtonId b : buttons_down) {
		out.push_back(diff::Step::press(b, false));
	}
	return out;
}

/// @brief How many gestures a seeded walk draws.
constexpr size_t kWalkLength = 200;

/// @brief One or more cases per ledger row (`$S/progress.md`), stopped and playing each.
inline std::vector<LedgerCase> cases() {
	using K = ic::SongKind;
	std::vector<LedgerCase> out;
	const cn::Rows s = rows(K::SYNTH);
	const cn::Rows k = rows(K::KIT);

	// Row 1: edit pads and the held-note encoders.
	add(out, "place_and_delete", K::SYNTH, 1, Steps{}.pad(2, s.r0).pad(2, s.r0));
	add(out, "tail_by_second_pad", K::SYNTH, 1, Steps{}.down(2, s.r1).wait(120).pad(6, s.r1).up(2, s.r1));
	add(out, "held_velocity", K::SYNTH, 1,
	    Steps{}.down(4, s.r0).wait(120).turn(EncoderRole::Horizontal, 3).up(4, s.r0));
	add(out, "held_semitone", K::SYNTH, 1,
	    Steps{}.down(4, s.r0).turn_holding(ButtonId::Shift, EncoderRole::Vertical, 1).up(4, s.r0));
	add(out, "nudge_by_x", K::SYNTH, 1,
	    Steps{}.down(4, s.r0).turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1).up(4, s.r0));
	add(out, "held_probability", K::SYNTH, 1,
	    Steps{}.down(4, s.r0).turn(EncoderRole::Select, -2).wait(200).up(4, s.r0));
	add(out, "delete_on_scroll", K::SYNTH, 1, Steps{}.down(6, s.r2).turn(EncoderRole::Horizontal, 1).up(6, s.r2));

	// Row 2: auditions, mute and the selected row.
	add(out, "audition_and_release", K::SYNTH, 2, Steps{}.down(kAudition, s.r1).wait(100).up(kAudition, s.r1));
	add(out, "row_length_then_rotate", K::SYNTH, 2,
	    Steps{}
	        .down(kAudition, s.r1)
	        .wait(100)
	        .turn(EncoderRole::Horizontal, -1)
	        .turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1)
	        .up(kAudition, s.r1));
	add(out, "euclidean_events", K::SYNTH, 2,
	    Steps{}.down(kAudition, s.r0).turn_holding(ButtonId::YEnc, EncoderRole::Vertical, 2).up(kAudition, s.r0));
	add(out, "mute_pad", K::KIT, 2, Steps{}.pad(kMute, k.r1).pad(kMute, k.r1));
	add(out, "audition_selects_kit_row", K::KIT, 2, Steps{}.pad(kAudition, k.r2).pad(kAudition, k.r0));

	// Row 5: kit rows.
	add(out, "kit_row_drag", K::KIT, 5,
	    Steps{}
	        .down(kAudition, k.r0)
	        .down(kMute, k.r0)
	        .turn(EncoderRole::Vertical, 1)
	        .up(kMute, k.r0)
	        .up(kAudition, k.r0));
	// SELECT with one row auditioned opens the note-row editor (row 12); with two it refuses, and its turn flips.
	add(out, "drum_flip", K::KIT, 5,
	    Steps{}
	        .down(kAudition, k.r1)
	        .down(kAudition, k.r0)
	        .hold(ButtonId::SelectEnc)
	        .turn(EncoderRole::Select, 1)
	        .release(ButtonId::SelectEnc)
	        .up(kAudition, k.r0)
	        .up(kAudition, k.r1));
	add(out, "midi_drum_creator", K::KIT, 5,
	    Steps{}.down(kAudition, k.empty).tap(ButtonId::Midi).up(kAudition, k.empty));
	add(out, "kit_scroll_past_rows", K::KIT_SIXTEEN_ROWS, 5,
	    Steps{}.turn(EncoderRole::Vertical, -3).turn(EncoderRole::Vertical, 12).turn(EncoderRole::Vertical, -9));
	add(out, "affect_entire", K::KIT, 5, Steps{}.tap(ButtonId::AffectEntire).tap(ButtonId::AffectEntire));
	add(out, "kit_row_drag_down", K::KIT, 5,
	    Steps{}
	        .down(kAudition, k.r1)
	        .down(kMute, k.r1)
	        .turn(EncoderRole::Vertical, -1)
	        .up(kMute, k.r1)
	        .up(kAudition, k.r1));
	add(out, "kit_row_drag_recording", K::KIT, 5,
	    Steps{}
	        .tap(ButtonId::Record)
	        .down(kAudition, k.r0)
	        .down(kMute, k.r0)
	        .turn(EncoderRole::Vertical, 1)
	        .up(kMute, k.r0)
	        .up(kAudition, k.r0)
	        .tap(ButtonId::Record));
	add(out, "drum_creator_choose", K::KIT, 5,
	    Steps{}
	        .down(kAudition, k.empty)
	        .hold(ButtonId::SelectEnc)
	        .turn(EncoderRole::Select, 1)
	        .turn(EncoderRole::Select, 1)
	        .release(ButtonId::SelectEnc)
	        .up(kAudition, k.empty));
	add(out, "drum_creator_back", K::KIT, 5,
	    Steps{}.down(kAudition, k.empty).tap(ButtonId::Back).up(kAudition, k.empty));
	add(out, "gate_drum_creator", K::KIT, 5, Steps{}.down(kAudition, k.empty).tap(ButtonId::Cv).up(kAudition, k.empty));
	add(out, "drum_creator_under_audition", K::KIT, 5,
	    Steps{}.down(kAudition, k.r0).pad(kAudition, k.empty).up(kAudition, k.r0));
	add(out, "auditioned_row_to_gate", K::KIT, 5, Steps{}.down(kAudition, k.r1).tap(ButtonId::Cv).up(kAudition, k.r1));
	add(out, "delete_kit_row", K::KIT, 8,
	    Steps{}.pad(2, k.r1).down(3, k.r1).tap(ButtonId::Save).up(3, k.r1).back().redo());
	add(out, "delete_unused_kit_rows", K::KIT, 8,
	    Steps{}
	        .hold(ButtonId::Shift)
	        .hold(ButtonId::Kit)
	        .tap(ButtonId::Save)
	        .release(ButtonId::Kit)
	        .release(ButtonId::Shift));
	add(out, "randomize_selected_drum", K::KIT, 8,
	    Steps{}.pad(kAudition, k.r0).hold(ButtonId::Load).pad(15, 2).release(ButtonId::Load).idle(400));

	// Row 7: scale mode.
	add(out, "scale_out_and_back", K::SYNTH, 7, Steps{}.tap(ButtonId::Scale).tap(ButtonId::Scale).back().redo());
	add(out, "root_by_audition", K::SYNTH, 7,
	    Steps{}.down(kAudition, s.r2).tap(ButtonId::Scale).up(kAudition, s.r2).back());
	add(out, "scale_refused_on_kit", K::KIT, 7, Steps{}.tap(ButtonId::Scale));
	add(out, "scale_accidentals", K::SCALE_ACCIDENTALS, 7, Steps{}.tap(ButtonId::Scale).tap(ButtonId::Scale));
	// The rows slide for 150 ms, a step drawn every 50 ms; undo and redo once they have arrived
	add(out, "scale_collapse_frames", K::SYNTH, 7,
	    Steps{}
	        .tap(ButtonId::Scale)
	        .wait(50)
	        .wait(50)
	        .wait(50)
	        .wait(50)
	        .tap(ButtonId::Scale)
	        .wait(50)
	        .wait(50)
	        .wait(50)
	        .wait(50)
	        .back()
	        .wait(200)
	        .redo());
	add(out, "scale_with_note_held", K::SYNTH, 7,
	    Steps{}.down(2, s.r0).tap(ButtonId::Scale).up(2, s.r0).wait(200).back());
	add(out, "scale_pads_wait_out_collapse", K::SYNTH, 7,
	    Steps{}.tap(ButtonId::Scale).pad(4, s.r1).pad(kAudition, s.r1).wait(200).pad(4, s.r1));
	add(out, "learn_user_scale", K::SCALE_ACCIDENTALS, 7,
	    Steps{}.tap(ButtonId::Scale).wait(200).chord({ButtonId::Learn}, ButtonId::Scale).wait(200));
	add(out, "scale_held_audition_root", K::SYNTH, 7,
	    Steps{}.hold(ButtonId::Scale).pad(kAudition, s.r2).release(ButtonId::Scale).wait(200));
	// One frame inside the flash's first period: the harness never fires legacy's flash timer, which the scene runs
	// (its flips are `timer_root_flash`'s); the release still comes after the hold time
	add(out, "scale_held_flashes_root", K::SYNTH, 7, Steps{}.hold(ButtonId::Scale).wait(100).release(ButtonId::Scale));

	// Row 9: navigation, quantize, clipboard.
	add(out, "scroll_and_zoom", K::SYNTH, 9,
	    Steps{}
	        .turn(EncoderRole::Horizontal, 1)
	        .turn(EncoderRole::Horizontal, -1)
	        .turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1)
	        .turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, -1));
	add(out, "rows_scroll", K::SYNTH, 9, Steps{}.turn(EncoderRole::Vertical, 2).turn(EncoderRole::Vertical, -2));
	add(out, "screen_transpose", K::SYNTH, 9, Steps{}.turn_holding(ButtonId::XEnc, EncoderRole::Vertical, 1).back());
	add(out, "key_transpose", K::SYNTH, 9, Steps{}.turn_holding(ButtonId::YEnc, EncoderRole::Vertical, 1).back());
	add(out, "colour_shift", K::SYNTH, 9, Steps{}.turn_holding(ButtonId::Shift, EncoderRole::Vertical, 1).back());
	add(out, "quantize_row", K::SYNTH, 9,
	    Steps{}.down(kAudition, s.r0).turn(EncoderRole::Tempo, 2).up(kAudition, s.r0).back());
	add(out, "quantize_all_scale_rows", K::SCALE_ACCIDENTALS, 9,
	    Steps{}.hold(ButtonId::TempoEnc).turn(EncoderRole::Tempo, 2).release(ButtonId::TempoEnc));
	add(out, "copy_paste_notes", K::SYNTH, 9,
	    Steps{}
	        .hold(ButtonId::Learn)
	        .tap(ButtonId::XEnc)
	        .release(ButtonId::Learn)
	        .turn(EncoderRole::Horizontal, 1)
	        .chord({ButtonId::Shift, ButtonId::Learn}, ButtonId::XEnc)
	        .back());
	add(out, "double_length", K::SYNTH, 9, Steps{}.chord({ButtonId::Shift}, ButtonId::XEnc).back());
	add(out, "triplets", K::SYNTH, 9, Steps{}.tap(ButtonId::Triplets).tap(ButtonId::Triplets));
	add(out, "quantize_undo_redo", K::SYNTH, 9,
	    Steps{}
	        .down(kAudition, s.r0)
	        .turn(EncoderRole::Tempo, 1)
	        .turn(EncoderRole::Tempo, 3)
	        .up(kAudition, s.r0)
	        .back()
	        .redo());
	add(out, "humanize_undo_redo", K::SYNTH, 9,
	    Steps{}
	        .down(kAudition, s.r1)
	        .turn(EncoderRole::Tempo, -1)
	        .turn(EncoderRole::Tempo, -4)
	        .up(kAudition, s.r1)
	        .back()
	        .redo());
	add(out, "quantize_held_pads_refused", K::SYNTH, 9,
	    Steps{}
	        .down(kAudition, s.r0)
	        .turn(EncoderRole::Tempo, 1)
	        .pad(4, s.r1)
	        .pad(kMute, s.r1)
	        .turn(EncoderRole::Vertical, 1)
	        .up(kAudition, s.r0));
	add(out, "quantize_hint_on_tempo_press", K::SYNTH, 9,
	    Steps{}.down(kAudition, s.r0).tap(ButtonId::TempoEnc).up(kAudition, s.r0));
	add(out, "held_press_through_scroll_and_zoom", K::SYNTH, 9,
	    Steps{}
	        .down(4, s.r1)
	        .turn(EncoderRole::Horizontal, 1)
	        .turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1)
	        .up(4, s.r1));
	add(out, "clip_length_and_undo", K::SYNTH, 9,
	    Steps{}
	        .turn_holding(ButtonId::Shift, EncoderRole::Horizontal, 1)
	        .turn_holding(ButtonId::Shift, EncoderRole::Horizontal, 1)
	        .back());
	add(out, "shift_clip_contents", K::SYNTH, 9,
	    Steps{}.turn_holding(ButtonId::YEnc, EncoderRole::Horizontal, 1).back());
	add(out, "screen_transpose_octave", K::SYNTH, 9,
	    Steps{}
	        .hold(ButtonId::XEnc)
	        .turn_holding(ButtonId::YEnc, EncoderRole::Vertical, 1)
	        .release(ButtonId::XEnc)
	        .back());
	add(out, "kit_colour_under_audition", K::KIT, 9,
	    Steps{}.down(kAudition, k.r1).turn_holding(ButtonId::Shift, EncoderRole::Vertical, 2).up(kAudition, k.r1));
	add(out, "paste_keeping_notes", K::SYNTH, 9,
	    Steps{}
	        .chord({ButtonId::Learn}, ButtonId::XEnc)
	        .turn(EncoderRole::Horizontal, 1)
	        .chord({ButtonId::Shift, ButtonId::CrossScreen}, ButtonId::XEnc)
	        .back());
	add(out, "pattern_load_browser", K::SYNTH, 9,
	    Steps{}.hold(ButtonId::Load).tap(ButtonId::XEnc).release(ButtonId::Load).back());
	add(out, "pattern_save_browser", K::SYNTH, 9,
	    Steps{}.hold(ButtonId::Save).tap(ButtonId::XEnc).release(ButtonId::Save).back());
	add(out, "triplets_scroll", K::SYNTH, 9,
	    Steps{}.tap(ButtonId::Triplets).turn(EncoderRole::Horizontal, 1).tap(ButtonId::Triplets));

	// Row 11: screens, pulses, learn.
	add(out, "learn_mute_and_audition", K::SYNTH, 11,
	    Steps{}.hold(ButtonId::Learn).pad(kMute, s.r1).pad(kAudition, s.r1).release(ButtonId::Learn));
	add(out, "midi_clip_screen", K::MIDI, 11, Steps{}.down(kAudition, s.r1).wait(100).up(kAudition, s.r1));
	add(out, "cv_clip_screen", K::CV, 11, Steps{}.pad(3, s.r0).idle(500));
	add(out, "audition_drum_name", K::KIT, 11, Steps{}.down(kAudition, k.r1).wait(100).up(kAudition, k.r1));
	add(out, "held_note_first_press", K::SYNTH, 11, Steps{}.down(2, s.r0).wait(100).up(2, s.r0));
	add(out, "shortcut_pad_under_shift", K::SYNTH, 11,
	    Steps{}.hold(ButtonId::Shift).idle(300).pad(0, 7).release(ButtonId::Shift).back());
	add(out, "session_held_sidebar", K::SYNTH, 11,
	    Steps{}.hold(ButtonId::Session).wait(600).down(kMute, s.r2).up(kMute, s.r2).release(ButtonId::Session));
	// Every row on screen holds a drum: main's learn flash reads a missing row's drum
	add(out, "learn_held_audition_kit", K::KIT_SIXTEEN_ROWS, 11,
	    Steps{}.hold(ButtonId::Learn).down(kAudition, 1).up(kAudition, 1).release(ButtonId::Learn));

	// Row 12: mode switches and the menu editors.
	add(out, "scale_list_by_shift", K::SYNTH, 12, Steps{}.chord({ButtonId::Shift}, ButtonId::Scale).back());
	add(out, "keyboard_and_back", K::SYNTH, 12, Steps{}.tap(ButtonId::Keyboard).tap(ButtonId::Keyboard));
	add(out, "automation_and_back", K::SYNTH, 12, Steps{}.tap(ButtonId::Clip).tap(ButtonId::Clip));
	add(out, "session_and_back", K::SYNTH, 12, Steps{}.tap(ButtonId::Session).tap(ButtonId::Clip));
	add(out, "note_editor", K::SYNTH, 12,
	    Steps{}.down(4, s.r1).hold(ButtonId::SelectEnc).release(ButtonId::SelectEnc).up(4, s.r1).back());
	add(out, "note_row_editor", K::SYNTH, 12,
	    Steps{}.down(kAudition, s.r1).tap(ButtonId::SelectEnc).up(kAudition, s.r1).back());
	add(out, "select_opens_song_menu", K::SYNTH, 12, Steps{}.tap(ButtonId::SelectEnc).back());
	add(out, "shortcut_overview", K::SYNTH, 12, Steps{}.hold(ButtonId::Shift).idle(300).release(ButtonId::Shift));
	add(out, "keyboard_and_back_kit", K::KIT, 12, Steps{}.tap(ButtonId::Keyboard).tap(ButtonId::Keyboard));
	add(out, "session_grid_and_back", K::SESSION_GRID, 12, Steps{}.tap(ButtonId::Session).tap(ButtonId::Clip));
	add(out, "arranger_and_back", K::ARRANGED, 12, Steps{}.tap(ButtonId::Session).tap(ButtonId::Clip));
	add(out, "session_long_hold_stays", K::SYNTH, 12,
	    Steps{}.hold(ButtonId::Session).wait(600).release(ButtonId::Session));
	for (const auto& [name, song, row] :
	     {std::tuple{"velocity_shortcut_synth", K::SYNTH, s.r1}, std::tuple{"velocity_shortcut_kit", K::KIT, k.r1},
	      std::tuple{"velocity_shortcut_kit_affect_entire", K::KIT_AFFECT_ENTIRE, k.r1}}) {
		add(out, name, song, 12, Steps{}.down(kAudition, row).pad(15, 1).up(kAudition, row).tap(ButtonId::Clip));
	}
	for (const auto& [name, b] : {std::pair{"keyboard", ButtonId::Keyboard}, std::pair{"clip", ButtonId::Clip},
	                              std::pair{"session", ButtonId::Session}}) {
		add(out, std::format("edit_pad_held_through_{}", name), K::SYNTH, 12,
		    Steps{}.down(4, s.r1).tap(b).up(4, s.r1).tap(b));
		add(out, std::format("audition_held_through_{}", name), K::KIT, 12,
		    Steps{}.down(kAudition, k.r1).tap(b).up(kAudition, k.r1).tap(b));
	}

	// Row 13: lifecycle and drawing (every case's first frame); playback begun and ended over the view.
	for (const auto& [name, song] :
	     {std::pair{"open_synth", K::SYNTH}, std::pair{"open_kit", K::KIT},
	      std::pair{"open_kit_affect_entire", K::KIT_AFFECT_ENTIRE}, std::pair{"open_midi", K::MIDI},
	      std::pair{"open_cv", K::CV}, std::pair{"open_scale_accidentals", K::SCALE_ACCIDENTALS},
	      std::pair{"open_kit_sixteen_rows", K::KIT_SIXTEEN_ROWS}}) {
		add(out, name, song, 13, Steps{}.idle(100));
	}
	add(out, "playback_over_view", K::SYNTH, 13, Steps{}.tap(ButtonId::Play).idle(400).tap(ButtonId::Play));

	// Row 14: what the port moves that no case above reaches (the coverage map's oracle pool, `$S/cov-legacy.md`).
	// Scale mode entered about an auditioned row, from a chromatic clip: SCALE over a held audition pad, and an
	// audition pad under a held SCALE.
	add(out, "scale_enter_about_audition", K::SYNTH, 14,
	    Steps{}
	        .tap(ButtonId::Scale)
	        .wait(200)
	        .down(kAudition, s.r2)
	        .tap(ButtonId::Scale)
	        .up(kAudition, s.r2)
	        .wait(200));
	add(out, "scale_held_audition_enters", K::SYNTH, 14,
	    Steps{}
	        .tap(ButtonId::Scale)
	        .wait(200)
	        .hold(ButtonId::Scale)
	        .pad(kAudition, s.r2)
	        .release(ButtonId::Scale)
	        .wait(200));
	// A scale-mode row's note moved by SELECT under its held audition pad, both ways.
	add(out, "scale_row_note_offset", K::SYNTH, 14,
	    Steps{}
	        .down(kAudition, s.r1)
	        .hold(ButtonId::SelectEnc)
	        .turn(EncoderRole::Select, 1)
	        .turn(EncoderRole::Select, -1)
	        .release(ButtonId::SelectEnc)
	        .up(kAudition, s.r1));
	// A preset scale picked from SHIFT + SCALE's list.
	add(out, "scale_from_list", K::SYNTH, 14,
	    Steps{}.chord({ButtonId::Shift}, ButtonId::Scale).turn(EncoderRole::Select, 1).tap(ButtonId::SelectEnc).back());
	// SAVE held over a kit row's audition pad: the kit row's save browser.
	add(out, "save_kit_row", K::KIT, 14,
	    Steps{}.hold(ButtonId::Save).pad(kAudition, k.r1).release(ButtonId::Save).back());
	// Auditions recorded into the playing clip: a synth row and a kit row, pressed and let go while recording.
	add(out, "record_audition_synth", K::SYNTH, 14,
	    Steps{}
	        .tap(ButtonId::Record)
	        .tap(ButtonId::Play)
	        .idle(200)
	        .down(kAudition, s.r1)
	        .wait(300)
	        .up(kAudition, s.r1)
	        .idle(200)
	        .tap(ButtonId::Play));
	add(out, "record_audition_kit", K::KIT, 14,
	    Steps{}
	        .tap(ButtonId::Record)
	        .tap(ButtonId::Play)
	        .idle(200)
	        .down(kAudition, k.r1)
	        .wait(300)
	        .up(kAudition, k.r1)
	        .idle(200)
	        .tap(ButtonId::Play));
	// A kit's audition pad on a row with no drum: the row made on release.
	add(out, "kit_audition_empty_row", K::KIT, 14, Steps{}.pad(kAudition, k.empty).idle(200));
	// The pattern browser's preview: PLAY inside it starts the transport, PLAY again stops it.
	add(out, "pattern_preview", K::SYNTH, 14,
	    Steps{}
	        .hold(ButtonId::Load)
	        .tap(ButtonId::XEnc)
	        .release(ButtonId::Load)
	        .tap(ButtonId::Play)
	        .idle(300)
	        .tap(ButtonId::Play)
	        .back());
	// The clip's output changed to MIDI and then CV by their buttons (no preset to load).
	add(out, "output_to_midi_then_cv", K::SYNTH, 14, Steps{}.tap(ButtonId::Midi).idle(200).tap(ButtonId::Cv).idle(200));
	// A new synth in a fresh preset slot: SHIFT + SYNTH, and MOD7 + SYNTH for an FM one.
	add(out, "new_synth_by_shift", K::SYNTH, 14,
	    Steps{}.chord({ButtonId::Shift}, ButtonId::Synth).idle(200).undo_walk());
	add(out, "new_fm_synth", K::SYNTH, 14, Steps{}.chord({ButtonId::Mod7}, ButtonId::Synth).idle(200).undo_walk());

	// Row 15: inside the note editors, and the audition and kit gestures the rows above leave out.
	// The note editor on a held note: its value turned both ways, other notes chosen by their pads, the grid scrolled
	// and zoomed, X's press, then BACK.
	add(out, "note_editor_walk", K::SYNTH, 15,
	    Steps{}
	        .down(4, s.r1)
	        .tap(ButtonId::SelectEnc)
	        .up(4, s.r1)
	        .turn(EncoderRole::Select, 1)
	        .turn(EncoderRole::Select, -1)
	        .pad(4, s.r0)
	        .pad(6, s.r2)
	        .turn(EncoderRole::Horizontal, 1)
	        .turn(EncoderRole::Vertical, 1)
	        .tap(ButtonId::XEnc)
	        .back()
	        .undo_walk());
	// The note-row editor from an audition: its value turned, another row's audition pad (the row changes), a mute
	// pad, a main pad, then BACK.
	add(out, "note_row_editor_walk", K::SYNTH, 15,
	    Steps{}
	        .down(kAudition, s.r1)
	        .tap(ButtonId::SelectEnc)
	        .up(kAudition, s.r1)
	        .turn(EncoderRole::Select, 1)
	        .pad(kAudition, s.r2)
	        .pad(kMute, s.r2)
	        .pad(4, s.r2)
	        .back()
	        .undo_walk());
	// The row editor's row nudged by X held, and its length by the row's audition pad with the horizontal turn.
	add(out, "note_row_editor_nudge_and_length", K::SYNTH, 15,
	    Steps{}
	        .down(kAudition, s.r1)
	        .tap(ButtonId::SelectEnc)
	        .up(kAudition, s.r1)
	        .turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1)
	        .down(kAudition, s.r1)
	        .turn(EncoderRole::Horizontal, -1)
	        .up(kAudition, s.r1)
	        .back()
	        .undo_walk());
	add(out, "note_row_editor_kit_affect_entire", K::KIT_AFFECT_ENTIRE, 15,
	    Steps{}
	        .down(kAudition, k.r1)
	        .tap(ButtonId::SelectEnc)
	        .up(kAudition, k.r1)
	        .turn(EncoderRole::Select, 1)
	        .pad(kAudition, k.r2)
	        .back()
	        .undo_walk());
	// Auditions: under SHIFT (silent), over a held edit pad, two rows held and the later let go first, and the view
	// scrolled under a held one.
	add(out, "audition_under_shift", K::SYNTH, 15,
	    Steps{}.hold(ButtonId::Shift).pad(kAudition, s.r1).release(ButtonId::Shift));
	add(out, "audition_over_held_edit_pad", K::SYNTH, 15,
	    Steps{}.down(4, s.r0).wait(100).pad(kAudition, s.r0).up(4, s.r0));
	add(out, "two_auditions_later_released_first", K::SYNTH, 15,
	    Steps{}.down(kAudition, s.r1).down(kAudition, s.r2).up(kAudition, s.r2).wait(100).up(kAudition, s.r1));
	add(out, "two_kit_auditions_later_released_first", K::KIT, 15,
	    Steps{}.down(kAudition, k.r1).down(kAudition, k.r2).up(kAudition, k.r2).wait(100).up(kAudition, k.r1));
	add(out, "audition_scroll_ride", K::SYNTH, 15,
	    Steps{}
	        .down(kAudition, s.r1)
	        .turn(EncoderRole::Vertical, 1)
	        .turn(EncoderRole::Vertical, -1)
	        .up(kAudition, s.r1));
	// A kit's randomize with the whole kit affected.
	add(out, "randomize_affect_entire", K::KIT_AFFECT_ENTIRE, 15,
	    Steps{}.pad(kAudition, k.r0).hold(ButtonId::Load).pad(15, 2).release(ButtonId::Load).idle(400));

	// The seeded walks, over every song the rig plays
	constexpr std::array kWalkSongs{
	    K::SYNTH, K::KIT, K::KIT_AFFECT_ENTIRE, K::MIDI, K::CV, K::SCALE_ACCIDENTALS, K::KIT_SIXTEEN_ROWS, K::SYNTH};
	for (uint32_t seed = 1; seed <= kWalkSongs.size(); ++seed) {
		const K song = kWalkSongs[seed - 1];
		out.push_back({.c = {.name = std::format("walk {}", seed), .steps = walk(seed, kWalkLength, rows(song))},
		               .song = song,
		               .ledger_row = 12});
		if (seed == 8) {
			// A menu a shortcut opened over a held audition closes with it still held, which `main` then forgets
			out.back().c.mask.stop_d_row = 290;
			out.back().c.mask.stop_at_step = 8;
		}
		// A gold knob over the clip's automated filter edits the clip value in an undo step of its own (#5425's
		// layered editing), where legacy's turn joined the step before or recorded none
		if (const size_t layered = seed == 1 ? 75 : seed == 6 || seed == 7 ? 146 : 0; layered != 0) {
			out.back().c.mask.stop_d_row = 291;
			out.back().c.mask.stop_at_step = layered;
		}
	}
	return out;
}

/// @brief The run's name: the case's, stopped or playing.
[[nodiscard]] inline std::string run_name(const std::string& name, bool playing) {
	return name + (playing ? " (playing)" : " (stopped)");
}

/// @brief The quantize feature as the spec found it, put back when it ends.
struct QuantizeSettingGuard {
	uint32_t saved = runtimeFeatureSettings.get(RuntimeFeatureSettingType::Quantize);
	~QuantizeSettingGuard() { runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize, saved); }
};

/// @brief Notes on @p clip's lowest row that exercise each way a column is decided: one starting inside a square, one
///        whose tail runs over several, one past the window's start, one wrapping round the loop's end, and two in one
///        square.
inline void add_varied_notes(InstrumentClip& clip) {
	if (clip.noteRows.empty()) {
		return;
	}
	const int32_t zoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
	const int32_t loop = clip.loopLength();
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, &clip);
	NoteRow& row = clip.noteRows[0];
	ModelStackWithNoteRow* with_row = stack->addNoteRow(clip.getNoteRowId(&row, 0), &row);
	const auto add = [&](int32_t pos, int32_t length, int32_t velocity, int32_t fill) {
		if (pos < 0 || pos >= loop) {
			return;
		}
		(void)row.attemptNoteAdd(pos, length, velocity, project::kProbabilityValueCount, project::Iterance{}, fill,
		                         with_row);
	};
	add(zoom + zoom / 3, zoom, 90, std::to_underlying(project::FillMode::OFF));
	add(5 * zoom, 4 * zoom, 30, std::to_underlying(project::FillMode::FILL));
	add(12 * zoom + zoom / 4, zoom / 4, 120, std::to_underlying(project::FillMode::NOT_FILL));
	add(12 * zoom + zoom / 2, zoom / 4, 50, std::to_underlying(project::FillMode::OFF));
	add(loop - zoom / 2, 2 * zoom, 70, std::to_underlying(project::FillMode::OFF));
}

/// @brief The view's timers the harness never fires: the remembered note's pulse, the edited row's blink and the
///        default root note's flash.
enum class Timer : uint8_t { NotePulse, RowBlink, RootFlash };

/// @brief A timer's frames: @p steps reach the state it runs in, then it fires @p fires times, a frame after each.
struct TimerCase {
	std::string name;
	ic::SongKind song;
	Timer timer;
	int32_t fires;
	diff::Case c;
};

/// @brief How often @p timer fires in `main`: the remembered note's pulse steps every 50 ms, the row blinks every
///        `NOTE_ROW_BLINK` period and the root flashes every `kFlashTime`.
[[nodiscard]] constexpr uint16_t timer_period_ms(Timer timer) {
	switch (timer) {
	case Timer::NotePulse:
		return 50;
	case Timer::RowBlink:
		return 180;
	case Timer::RootFlash:
		return 110;
	}
	return 0;
}

/// @brief @p tc as a case a scene's clock runs: its steps, then a step pressing nothing for each firing, its frame read
///        a timer's period after the frame before it.
[[nodiscard]] inline diff::Case timer_run(const TimerCase& tc) {
	diff::Case out = tc.c;
	for (int32_t i = 0; i < tc.fires; ++i) {
		out.steps.push_back(
		    diff::Step::turn(ne::kIdle, 0).then_wait(static_cast<uint16_t>(timer_period_ms(tc.timer) - 1)));
	}
	return out;
}

/// @brief Every timer case, stopped: the note editor's remembered note pulsing, the note-row editor's row blinking,
///        SCALE held flashing the default root note.
[[nodiscard]] inline std::vector<TimerCase> timer_cases() {
	using K = ic::SongKind;
	const cn::Rows s = rows(K::SYNTH);
	std::vector<TimerCase> out;
	const auto add = [&](std::string name, K song, Timer timer, int32_t fires, const Steps& steps) {
		out.push_back(
		    {.name = name, .song = song, .timer = timer, .fires = fires, .c = {.name = name, .steps = steps.s}});
	};
	add("timer_note_pulse", K::SYNTH, Timer::NotePulse, 5, Steps{}.down(4, s.r1).tap(ButtonId::SelectEnc).up(4, s.r1));
	add("timer_row_blink", K::SYNTH, Timer::RowBlink, 3,
	    Steps{}.down(kAudition, s.r1).tap(ButtonId::SelectEnc).up(kAudition, s.r1));
	add("timer_root_flash", K::SYNTH, Timer::RootFlash, 2, Steps{}.hold(ButtonId::Scale).wait(100));
	return out;
}

/// @brief A transition image's case: the song, its clip's notes varied (`add_varied_notes`), at a row scroll.
struct TransitionCase {
	const char* name;
	ic::SongKind song;
	int32_t y_scroll; ///< the clip's row scroll, or -1 for the song's own
};

/// @brief The songs whose transition image is frozen, each one file (`transition_<name>.txt`).
inline constexpr std::array kTransitionCases{
    TransitionCase{.name = "synth", .song = ic::SongKind::SYNTH, .y_scroll = -1},
    TransitionCase{.name = "kit", .song = ic::SongKind::KIT, .y_scroll = -1},
    TransitionCase{.name = "kit_sixteen_rows", .song = ic::SongKind::KIT_SIXTEEN_ROWS, .y_scroll = 4},
    TransitionCase{.name = "scale_accidentals", .song = ic::SongKind::SCALE_ACCIDENTALS, .y_scroll = -1},
};

/// @brief The frozen file of transition case @p name.
[[nodiscard]] inline std::string transition_file_name(std::string_view name) {
	return std::format("transition_{}.txt", name);
}

/// @brief A transition image, its ten rows (the off-screen row below, the eight on screen, the row above) of eighteen
///        `rrggbb` as a one-frame file's model holds them; @p at gives row @p y's pad @p x.
template <typename At>
[[nodiscard]] std::string transition_text(At at) {
	std::string out;
	for (size_t y = 0; y < kDisplayHeight + 2; ++y) {
		for (size_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			const gfx::Color c = at(y, x);
			out += std::format("{}{:02x}{:02x}{:02x}", x == 0 ? "" : " ", c.r, c.g, c.b);
		}
		out += '\n';
	}
	return out;
}

/// @brief Where the instrument clip view's frozen files are: `tests/golden/ui/instrument_clip_oracle/`.
[[nodiscard]] inline std::filesystem::path oracle_dir() {
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "instrument_clip_oracle";
}

/// @brief The frozen frames in @p file under `oracle_dir()`, or none when there is no such file or it does not decode.
[[nodiscard]] inline std::optional<std::vector<diff::Frame>> frozen(std::string_view file) {
	const std::optional<std::string> text = diff::read_file(oracle_dir() / file);
	return text ? diff::frozen_decode(*text) : std::nullopt;
}

/// @brief Transition case @p tc's song on the clip view, its clip's notes varied and scrolled; @p use runs on the
/// clip
///        while the view is entered.
template <typename Use>
void with_transition_case(const TransitionCase& tc, Use use) {
	ne::Rig rig{ne::SongKind::SYNTH};
	ic::configure(rig, tc.song, false);
	cn::LiveSide live{rig};
	live.enter();
	InstrumentClip& clip = *static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	add_varied_notes(clip);
	if (tc.y_scroll >= 0) {
		clip.yScroll = tc.y_scroll;
	}
	use(clip);
}

/// @brief The scene's transition image of @p clip, its sidebar and off-screen rows included, as `transition_text`.
[[nodiscard]] inline std::string scene_transition_text(InstrumentClip& clip) {
	auto& scene = deluge::ui::scenes::instrument_clip::instrument_clip_scene();
	deluge::ui::scenes::bind::Ports ports = deluge::gui::shell_host::host_ports();
	const project::ClipAddress at{.clip_id = clip.id()};
	scene.set_ports(&ports);
	scene.reset();
	scene.open(at, &currentSong->project);
	const auto image = scene.transition_image(at, true, true);
	scene.reset();
	scene.set_ports(nullptr);
	return transition_text([&](size_t y, size_t x) { return image[y][x]; });
}

} // namespace deluge::ui::test::instrument_clip_ledger
