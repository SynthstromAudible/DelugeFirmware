/// @file
/// @brief `InstrumentClipScene` against the legacy `InstrumentClipView`, case by case, through the differential driver.
///
/// Each case names the completeness-ledger row it closes (the ledger is kept beside the branch, not in the tree) and
/// the song it plays on, and runs with the song stopped and again playing. A case whose row is still open plays into
/// legacy alone, which proves its steps reach the view; the task that ports the row runs it against the scene.

#include "support/clip_note_rig.h"
#include "support/differential/differential.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"

#include "model/settings/runtime_feature_settings.h"

#include "cppspec.hpp"

#include <format>
#include <string>
#include <utility>
#include <vector>

#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace ic = deluge::ui::test::instrument_clip;
using cn::Steps;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief A case, the ledger row it closes and the song it plays on.
struct LedgerCase {
	diff::Case c;
	ic::SongKind song;
	int ledger_row;
	bool open = true; ///< the row's task has not ported it: the case plays into legacy alone
};

constexpr uint8_t kMute = 16;
constexpr uint8_t kAudition = 17;

/// @brief The rows @p k's notes show on.
[[nodiscard]] cn::Rows rows(ic::SongKind k) {
	return cn::rows_of(ic::clip_note_kind(k));
}

void add(std::vector<LedgerCase>& out, std::string name, ic::SongKind song, int row, const Steps& steps) {
	out.push_back({.c = {.name = std::move(name), .steps = steps.s}, .song = song, .ledger_row = row});
}

/// @brief One or more cases per ledger row (`$S/progress.md`), stopped and playing each.
std::vector<LedgerCase> cases() {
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
	for (LedgerCase& lc : out) {
		lc.open = false;
	}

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
	for (LedgerCase& lc : out) {
		lc.open = false;
	}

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
	for (LedgerCase& lc : out) {
		lc.open = false;
	}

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
	add(out, "scale_held_flashes_root", K::SYNTH, 7,
	    Steps{}.hold(ButtonId::Scale).wait(300).wait(300).release(ButtonId::Scale));
	for (LedgerCase& lc : out) {
		lc.open = lc.open && lc.ledger_row != 7;
	}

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
	for (LedgerCase& lc : out) {
		lc.open = lc.open && lc.ledger_row != 9;
	}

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
	// Every row on screen holds a drum: main's learn flash reads a missing row's drum (QI20)
	add(out, "learn_held_audition_kit", K::KIT_SIXTEEN_ROWS, 11,
	    Steps{}.hold(ButtonId::Learn).down(kAudition, 1).up(kAudition, 1).release(ButtonId::Learn));
	for (LedgerCase& lc : out) {
		lc.open = lc.open && lc.ledger_row != 11;
	}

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
	out.back().open = false;

	// Row 13: lifecycle and drawing (every case's first frame); playback begun and ended over the view.
	for (const auto& [name, song] :
	     {std::pair{"open_synth", K::SYNTH}, std::pair{"open_kit", K::KIT},
	      std::pair{"open_kit_affect_entire", K::KIT_AFFECT_ENTIRE}, std::pair{"open_midi", K::MIDI},
	      std::pair{"open_cv", K::CV}, std::pair{"open_scale_accidentals", K::SCALE_ACCIDENTALS},
	      std::pair{"open_kit_sixteen_rows", K::KIT_SIXTEEN_ROWS}}) {
		add(out, name, song, 13, Steps{}.idle(100));
		out.back().open = false;
	}
	add(out, "playback_over_view", K::SYNTH, 13, Steps{}.tap(ButtonId::Play).idle(400).tap(ButtonId::Play));
	return out;
}

/// @brief The run's name: the case's, stopped or playing.
[[nodiscard]] std::string run_name(const std::string& name, bool playing) {
	return name + (playing ? " (playing)" : " (stopped)");
}

/// @brief The quantize feature as the spec found it, put back when it ends.
struct QuantizeSettingGuard {
	uint32_t saved = runtimeFeatureSettings.get(RuntimeFeatureSettingType::Quantize);
	~QuantizeSettingGuard() { runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize, saved); }
};

} // namespace

// clang-format off
describe instrument_clip_differential("scenes/instrument_clip InstrumentClipScene against InstrumentClipView", $ {
	it("names a ledger row for every case, each from 1 to 21", _ {
		for (const LedgerCase& lc : cases()) {
			expect(lc.ledger_row).to_be_between(1, 21, CppSpec::Matchers::RangeMode::inclusive, lc.c.name);
		}
	});

	it("matches the legacy view on every ported case, stopped and playing", _ {
		const QuantizeSettingGuard quantize;
		ic::RunPopups popups;
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::LegacySide legacy{rig, &popups};
		ic::SceneSide scene{rig, popups};
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : cases()) {
				if (lc.open) {
					continue;
				}
				ic::configure(rig, lc.song, playing);
				const diff::Case c{.name = run_name(lc.c.name, playing), .steps = lc.c.steps, .mask = lc.c.mask};
				expect(diff::report(c, diff::run(c, legacy, scene))).to_equal(std::string{});
			}
		}
	});

	it("plays every open case into the legacy view, stopped and playing, reading a frame after each step", _ {
		const QuantizeSettingGuard quantize;
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::LegacySide legacy{rig};
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : cases()) {
				if (!lc.open) {
					continue;
				}
				ic::configure(rig, lc.song, playing);
				const diff::Case c{.name = run_name(lc.c.name, playing), .steps = lc.c.steps};
				expect(ic::plays_into(legacy, c)).to_be_true(c.name + " reaches the view");
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(instrument_clip_differential_spec, instrument_clip_differential)
