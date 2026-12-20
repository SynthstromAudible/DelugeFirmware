/// @file
/// @brief The clip's note edits as the live instrument clip and automation views make them, against their frozen
///        frames and undo logs, case by case through the differential driver.
///
/// Each case names its group (the `ce01-clip-*` parity scripts' notes, params, quantize, transpose, rows, kit rows and
/// clipboard; the automation view's note editor; the menu's note and note-row editors; the hard paths; the known
/// differences; a seeded walk), the song it plays on, and runs with the song stopped and again playing, the quantize
/// feature on as main's default leaves it. Every case ends with the undo walk (`clip_note::kUndoWalk`), whose frame
/// carries each step's type and the song after every undo and every redo. The frozen frames
/// (`tests/golden/ui/clip_note_edits_oracle/`) carry each step's pads, OLED and popups, and as the model the song's
/// notes and rows, the views' press and audition state, the rows the step asked to repaint and the lit LEDs. A case
/// with no file yet is recorded from the live views when `CLIP_NOTE_EDITS_ORACLE_OUT` names a directory; with it unset
/// the spec only compares.

#include "board_layout.hpp"
#include "hid/led/pad_leds.h"
#include "modulation/action/action_type.h"
#include "support/clip_note_rig.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/note_edit_rig.h"

#include "model/settings/runtime_feature_settings.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
using cn::Steps;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief What a case covers.
enum class Group : uint8_t {
	NOTES,     ///< place, tail, delete, velocity, semitone, scroll ride, nudge, a blurred square (`ce01-clip-notes`)
	PARAMS,    ///< note and row probability, iterance, fill, the menu's editors (`ce01-clip-params`)
	QUANTIZE,  ///< a row's quantize, quantize-all, humanize (`ce01-clip-quantize`)
	TRANSPOSE, ///< the screen, the octave, the key, the colour (`ce01-clip-transpose`)
	ROWS,      ///< length, rotate, Euclidean, note repeat, mute, an empty pitch (`ce01-clip-rows`)
	KIT_ROWS,  ///< drum creation, drag, flip, save, delete (`ce01-clip-kit-rows`)
	CLIPBOARD, ///< copy, paste, double, automation copy and paste (`ce01-clip-clipboard`)
	AUTOMATION_NOTES, ///< the automation view's note editor
	HARD_PATHS,       ///< a held turn across a release, a blurred square, an accidental, a row not made yet, kit rows
	KNOWN,            ///< a repaint the view misses, a row value its undo keeps, a length run back at its start, a key
	                  ///< nudge's redo
	WALK,             ///< a seeded walk over all of it
};

/// @brief A case and the song it plays on.
struct LedgerCase {
	diff::Case c;
	Group group;
	cn::SongKind song = cn::SongKind::SYNTH;
};

/// @brief The D-row the velocity editor's screen under a held pad stands for: the velocity the press set, as `main`
///        draws it, where legacy's screen kept the default velocity.
constexpr uint16_t kHeldVelocityValueRow = 302;
/// @brief The D-row the param editor's two-pad press stands for: `main` shows the values at both ends ("L: x" and
///        "R: y"), where legacy's frames showed one, centred.
constexpr uint16_t kTwoPadValuesRow = 307;
/// @brief A legacy model with pads held in the param editor: `main` keeps both ends' values on the screen until the
///        last pad of a two-pad press is let go.
constexpr std::string_view kParamPadsHeld = "c root=t ui=t auto=p ";
/// @brief The presses a legacy model counts when a two-pad press shows both ends on `main`: the mask holds from there
///        until no pad is held, as `main` keeps them until the press's last pad is let go.
constexpr uint8_t kTwoPadPresses = 2;
/// @brief Walk 5's SHIFT presses in the sound menu over the param editor: the steps `main`'s shortcut overlay shows in.
constexpr size_t kShortcutOverlayFrom = 97;
constexpr size_t kShortcutOverlayUntil = 130;
/// @brief The D-row the param editor's press screen stands for in a playing run: `main`'s setAutomationParameterValue
///        draws the pressed value straight (renderDisplay) and keeps it on the screen after the release until the
///        playhead changes the lane, where legacy's frames show the playhead's value.
constexpr uint16_t kPressScreenRow = 318;
/// @brief A legacy model with the param editor open, whatever is over it.
constexpr std::string_view kParamEditorOpen = " auto=p ";
/// @brief The D-row a param editor pad's value stands for in a stopped run: `main`'s setAutomationParameterValue
///        draws the press's value (renderDisplay) and its release's displayAutomation keeps it, where legacy's frames
///        kept the value line from before the press.
constexpr uint16_t kStoppedPressValueRow = 319;
/// @brief The steps of walk 2 whose frames show such a press's value, stopped.
constexpr std::array<size_t, 3> kWalk2PressValueSteps{83, 91, 101};
/// @brief The D-row SHIFT in the sound menu over the param editor stands for: `main` draws its shortcut overlay, where
///        legacy's frames kept the param editor's pads.
constexpr uint16_t kMenuShortcutOverlayRow = 308;
/// @brief A legacy model with the sound menu over the param editor.
constexpr std::string_view kMenuOverParamEditor = " root=t ui=m auto=p ";
/// @brief The D-row the notices raised over the clip view stand for: `main` shows them on its console and popup layers
///        at once, out of the main panel's frame, where legacy's capture drew the queued ones into the menu that opened
///        later.
constexpr uint16_t kLateNoticeRow = 312;
/// @brief Where legacy's late notices fall: the console's lines ("Undo"), four characters from the panel's left edge
///        in its lower rows, and a popup's box ("Sync nudged") across its middle.
constexpr std::array<diff::Mask::OledArea, 2> kLateNoticeAreas{
    diff::Mask::OledArea{.x0 = 0, .x1 = 24, .y0 = 28, .y1 = 48},
    diff::Mask::OledArea{.x0 = 24, .x1 = 105, .y0 = 12, .y1 = 35},
};
/// @brief The D-row a mute pad under the sound menu over the clip view stands for: `main` closes the menu, where legacy
///        kept it open until BACK two steps later closed it.
constexpr uint16_t kMutePadClosesMenuRow = 313;
/// @brief The step of `walk 8 kit` that presses that mute pad.
constexpr size_t kMutePadClosesMenuStep = 137;
/// @brief The first step compared again: after BACK closed legacy's menu, and after the popup log that shows the sync
///        nudge the tempo push between raised (at once on `main`, as the menu was gone; legacy's drawn as its menu
///        closed).
constexpr size_t kMutePadClosesMenuResume = 140;
/// @brief A legacy model with a menu over the clip view.
constexpr std::string_view kMenuOverClipView = " root=i ui=m ";
/// @brief The mute column and the audition column.
constexpr uint8_t kMute = 16;
constexpr uint8_t kAudition = 17;
/// @brief The velocity shortcut pad: the automation view's note editor, from an audition.
constexpr uint8_t kShortcutX = 15;
constexpr uint8_t kShortcutY = 1;
/// @brief The automation overview's pad for the low-pass filter's frequency.
constexpr uint8_t kLpfX = 8;
constexpr uint8_t kLpfY = 7;

/// @brief A case's name for one run: stopped or playing.
std::string run_name(std::string_view name, bool playing) {
	return std::format("{} ({})", name, playing ? "playing" : "stopped");
}

std::string_view song_name(cn::SongKind k) {
	switch (k) {
	case cn::SongKind::SYNTH:
		return "synth";
	case cn::SongKind::KIT:
		return "kit";
	case cn::SongKind::KIT_AFFECT_ENTIRE:
		return "kit_affect_entire";
	case cn::SongKind::MIDI:
		return "midi";
	case cn::SongKind::CV:
		return "cv";
	case cn::SongKind::SCALE_SYNTH:
		return "scale_synth";
	case cn::SongKind::WRAP_EDIT:
		return "wrap_edit";
	}
	return "";
}

/// @brief A note nudged a tick off the grid: its pad held, X pressed, Horizontal turned once.
Steps& nudge_off_grid(Steps& s, uint8_t x, uint8_t y) {
	return s.down(x, y).turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1).up(x, y);
}

/// @brief The view zoomed out one step: X pressed, Horizontal turned left.
Steps& zoom_out(Steps& s) {
	return s.turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, -1);
}

/// @brief The automation view's note editor from the clip view: the audition on @p row held and the velocity
///        shortcut pressed.
Steps& into_velocity_editor(Steps& s, uint8_t row) {
	return s.down(kAudition, row).pad(kShortcutX, kShortcutY).up(kAudition, row);
}

/// @brief The cases of the groups every melodic and kit clip runs.
void add_clip_groups(std::vector<LedgerCase>& out, cn::SongKind k) {
	using G = Group;
	const cn::Rows r = cn::rows_of(k);
	const std::string n{song_name(k)};
	const bool kit = k == cn::SongKind::KIT || k == cn::SongKind::KIT_AFFECT_ENTIRE;
	auto add = [&](std::string name, G group, Steps steps) {
		out.push_back({.c = {.name = std::move(name) + " " + n, .steps = std::move(steps.undo_walk().s)},
		               .group = group,
		               .song = k});
	};

	// Notes: a note placed and taken off, a tail drawn by a second press on the row and deleted with the note, a held
	// note's velocity turned, its semitone moved with SHIFT, the view scrolled under a held note (the note rides), a
	// note nudged, a blurred square deleted after a zoom out.
	add("notes_place_tail_delete", G::NOTES,
	    Steps{}
	        .pad(7, r.r0)
	        .down(4, r.r2)
	        .down(8, r.r2)
	        .up(8, r.r2)
	        .up(4, r.r2)
	        .pad(4, r.r2)
	        .pad(7, r.r0)
	        .back()
	        .back()
	        .redo());
	add("notes_velocity", G::NOTES,
	    Steps{}
	        .down(5, r.r1)
	        .turn(EncoderRole::Horizontal, 2)
	        .turn(EncoderRole::Horizontal, -3)
	        .up(5, r.r1)
	        .back()
	        .redo());
	add("notes_semitone", G::NOTES,
	    Steps{}
	        .down(9, r.r2)
	        .hold(ButtonId::Shift)
	        .turn(EncoderRole::Vertical, 2)
	        .turn(EncoderRole::Vertical, 1)
	        .turn(EncoderRole::Vertical, -2)
	        .release(ButtonId::Shift)
	        .up(9, r.r2)
	        .back()
	        .redo());
	add("notes_ride", G::NOTES,
	    Steps{}.down(9, r.r2).turn(EncoderRole::Vertical, 2).turn(EncoderRole::Vertical, -2).up(9, r.r2).back());
	{
		Steps s;
		add("notes_nudge", G::NOTES,
		    nudge_off_grid(s, 5, r.r1)
		        .down(12, r.r1)
		        .hold(ButtonId::XEnc)
		        .turn(EncoderRole::Horizontal, -1)
		        .turn(EncoderRole::Horizontal, -1)
		        .release(ButtonId::XEnc)
		        .up(12, r.r1)
		        .back()
		        .redo());
	}
	{
		Steps s;
		add("notes_blurred", G::NOTES, zoom_out(s).pad(1, r.r0).pad(6, r.r1).back());
	}

	// Params: a held note's probability (SELECT left first) and iterance (right first, through the presets into
	// custom and back), two notes of different velocities turned together, a row's probability and iterance with its
	// audition held, and fill through the menu's note editor and note-row editor.
	add("params_note_probability", G::PARAMS,
	    Steps{}
	        .down(5, r.r1)
	        .turn(EncoderRole::Select, -1)
	        .turn(EncoderRole::Select, -1)
	        .turn(EncoderRole::Select, -1)
	        .up(5, r.r1)
	        .back()
	        .redo());
	{
		Steps s = Steps{}.down(5, r.r1).turn(EncoderRole::Select, 1);
		for (int i = 0; i < 5; ++i) {
			s.turn(EncoderRole::Select, 10);
		}
		for (int i = 0; i < 6; ++i) {
			s.turn(EncoderRole::Select, -10);
		}
		add("params_note_iterance", G::PARAMS, s.up(5, r.r1).back().redo());
	}
	add("params_two_velocities", G::PARAMS,
	    Steps{}
	        .down(5, r.r1)
	        .down(9, r.r2)
	        .turn(EncoderRole::Horizontal, 2)
	        .turn(EncoderRole::Horizontal, 1)
	        .up(9, r.r2)
	        .up(5, r.r1)
	        .back()
	        .redo());
	add("params_row_probability_iterance", G::PARAMS,
	    Steps{}
	        .down(kAudition, r.r0)
	        .turn(EncoderRole::Select, -1)
	        .turn(EncoderRole::Select, -2)
	        .up(kAudition, r.r0)
	        .down(kAudition, r.r2)
	        .turn(EncoderRole::Select, 1)
	        .turn(EncoderRole::Select, 10)
	        .up(kAudition, r.r2)
	        .back()
	        .back()
	        .redo());
	add("params_note_editor_fill", G::PARAMS,
	    Steps{}
	        .down(5, r.r1)
	        .tap(ButtonId::SelectEnc)
	        .tap(ButtonId::Cv)
	        .turn(EncoderRole::Select, 1)
	        .turn(EncoderRole::Select, -1)
	        .turn(EncoderRole::Select, 1)
	        .up(5, r.r1)
	        .back()
	        .back()
	        .back());
	add("params_row_editor_fill_probability", G::PARAMS,
	    Steps{}
	        .down(kAudition, r.r0)
	        .tap(ButtonId::SelectEnc)
	        .tap(ButtonId::Cv)
	        .turn(EncoderRole::Select, 1)
	        .tap(ButtonId::Kit)
	        .turn(EncoderRole::Select, -2)
	        .up(kAudition, r.r0)
	        .back()
	        .back()
	        .back());

	// Quantize: notes nudged off the grid, a row's audition held and the tempo encoder turned (the first detent
	// starts it) to 100% and back to 0, released; then with the tempo encoder pressed, every row.
	{
		Steps s;
		nudge_off_grid(s, 5, r.r1);
		nudge_off_grid(s, 9, r.r2);
		add("quantize_row", G::QUANTIZE,
		    s.down(kAudition, r.r1)
		        .turn(EncoderRole::Tempo, 1)
		        .turn(EncoderRole::Tempo, 4)
		        .turn(EncoderRole::Tempo, 6)
		        .turn(EncoderRole::Tempo, -10)
		        .turn(EncoderRole::Tempo, 5)
		        .up(kAudition, r.r1)
		        .back()
		        .redo());
	}
	{
		Steps s;
		nudge_off_grid(s, 5, r.r1);
		nudge_off_grid(s, 9, r.r2);
		add("quantize_all", G::QUANTIZE,
		    s.down(kAudition, r.r0)
		        .hold(ButtonId::TempoEnc)
		        .turn(EncoderRole::Tempo, 1)
		        .turn(EncoderRole::Tempo, 10)
		        .release(ButtonId::TempoEnc)
		        .up(kAudition, r.r0)
		        .back()
		        .redo());
	}

	// Transpose (a melodic clip): X + Vertical the screen, X + Y + Vertical the octave, SHIFT + Vertical with no note
	// held the colour.
	if (!kit) {
		add("transpose_screen_octave", G::TRANSPOSE,
		    Steps{}
		        .turn_holding(ButtonId::XEnc, EncoderRole::Vertical, 1)
		        .hold(ButtonId::XEnc)
		        .hold(ButtonId::YEnc)
		        .turn(EncoderRole::Vertical, -1)
		        .release(ButtonId::YEnc)
		        .release(ButtonId::XEnc)
		        .back()
		        .back()
		        .redo());
		add("transpose_colour", G::TRANSPOSE,
		    Steps{}
		        .hold(ButtonId::Shift)
		        .turn(EncoderRole::Vertical, 1)
		        .turn(EncoderRole::Vertical, -2)
		        .release(ButtonId::Shift)
		        .back());
	}

	// Rows: with an audition held, length (Horizontal), rotate (X + Horizontal; a turn within 250 ms of X's release is
	// ignored, one after it sets the length), Euclidean (Y + Vertical); a held note's repeat (Y + Vertical); the mute
	// pad; an empty pitch's length turned (the row made).
	add("rows_length", G::ROWS,
	    Steps{}
	        .down(kAudition, r.r0)
	        .turn(EncoderRole::Horizontal, -1)
	        .turn(EncoderRole::Horizontal, -1)
	        .turn(EncoderRole::Horizontal, 1)
	        .up(kAudition, r.r0)
	        .back()
	        .redo());
	add("rows_rotate_guard", G::ROWS,
	    Steps{}
	        .down(kAudition, r.r1)
	        .hold(ButtonId::XEnc)
	        .turn(EncoderRole::Horizontal, 1)
	        .turn(EncoderRole::Horizontal, 2)
	        .release(ButtonId::XEnc)
	        .turn(EncoderRole::Horizontal, 1)
	        .wait(300)
	        .turn(EncoderRole::Horizontal, -1)
	        .up(kAudition, r.r1)
	        .back()
	        .back());
	add("rows_euclidean", G::ROWS,
	    Steps{}
	        .down(kAudition, r.r2)
	        .hold(ButtonId::YEnc)
	        .turn(EncoderRole::Vertical, 1)
	        .turn(EncoderRole::Vertical, 2)
	        .turn(EncoderRole::Vertical, -1)
	        .release(ButtonId::YEnc)
	        .up(kAudition, r.r2)
	        .back()
	        .redo());
	add("rows_note_repeat", G::ROWS,
	    Steps{}
	        .down(5, r.r1)
	        .hold(ButtonId::YEnc)
	        .turn(EncoderRole::Vertical, 1)
	        .turn(EncoderRole::Vertical, 1)
	        .release(ButtonId::YEnc)
	        .up(5, r.r1)
	        .back()
	        .redo());
	add("rows_mute", G::ROWS, Steps{}.pad(kMute, r.r0).pad(kMute, r.empty).pad(kMute, r.r2).back().redo());
	add("rows_empty_pitch_length", G::ROWS,
	    Steps{}.down(kAudition, r.empty).turn(EncoderRole::Horizontal, 1).up(kAudition, r.empty).back());

	// Clipboard: the screen copied (LEARN + X's push), the view scrolled, pasted (SHIFT + LEARN + X's push), undone,
	// pasted again; the clip doubled (SHIFT + X's push) and undone.
	add("clipboard_copy_paste_double", G::CLIPBOARD,
	    Steps{}
	        .chord({ButtonId::Learn}, ButtonId::XEnc)
	        .turn(EncoderRole::Vertical, 2)
	        .chord({ButtonId::Shift, ButtonId::Learn}, ButtonId::XEnc)
	        .back()
	        .chord({ButtonId::Shift, ButtonId::Learn}, ButtonId::XEnc)
	        .chord({ButtonId::Shift}, ButtonId::XEnc)
	        .back());

	// The automation view's note editor (the velocity shortcut from an audition): a note's velocity turned, its
	// repeat; a row's length, rotation and Euclidean events and its quantize with the audition held; CLIP back.
	{
		Steps s;
		nudge_off_grid(s, 12, r.r1);
		add("automation_note_edits", G::AUTOMATION_NOTES,
		    into_velocity_editor(s, r.r1)
		        .down(5, 4)
		        .turn(EncoderRole::Horizontal, 2)
		        .turn(EncoderRole::Horizontal, -1)
		        .up(5, 4)
		        .down(5, 4)
		        .turn_holding(ButtonId::YEnc, EncoderRole::Vertical, 1)
		        .up(5, 4)
		        .down(kAudition, r.r1)
		        .turn(EncoderRole::Tempo, 1)
		        .turn(EncoderRole::Tempo, 10)
		        .up(kAudition, r.r1)
		        .back()
		        .tap(ButtonId::Clip));
		out.back().c.mask.oled_d_row = kHeldVelocityValueRow;
		out.back().c.mask.oled_when = " mode=c root=t ui=t auto=n ";
	}
	{
		Steps s;
		add("automation_row_edits", G::AUTOMATION_NOTES,
		    into_velocity_editor(s, r.r2)
		        .down(kAudition, r.r2)
		        .turn(EncoderRole::Horizontal, -1)
		        .turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1)
		        .idle(300)
		        .turn_holding(ButtonId::YEnc, EncoderRole::Vertical, 2)
		        .up(kAudition, r.r2)
		        .back()
		        .tap(ButtonId::Clip));
	}
}

/// @brief The kit's own rows: a MIDI drum or a gate drum made on the empty row above the drums, the bottom row dragged
///        up, SELECT pressed with one audition held (which opens the note-row editor) or before any (which opens the
///        sound menu), a drum flipped (SELECT pressed with two auditions held, which cuts them to one, then turned) and
///        a new row's drum chosen (SELECT held over the empty row's audition), the kit-row save browser opened and
///        left, a row deleted; BACK after each.
void add_kit_rows(std::vector<LedgerCase>& out, cn::SongKind k) {
	const cn::Rows r = cn::rows_of(k);
	const std::string n{song_name(k)};
	const auto above = static_cast<uint8_t>(r.r2 + 1);
	auto add = [&](std::string name, Steps steps) {
		out.push_back({.c = {.name = std::move(name) + " " + n, .steps = std::move(steps.undo_walk().s)},
		               .group = Group::KIT_ROWS,
		               .song = k});
	};
	add("kit_midi_drum", Steps{}.down(kAudition, above).tap(ButtonId::Midi).up(kAudition, above).back().redo());
	add("kit_gate_drum", Steps{}.down(kAudition, above).tap(ButtonId::Cv).up(kAudition, above).back());
	add("kit_drag", Steps{}
	                    .down(kAudition, r.r0)
	                    .down(kMute, r.r0)
	                    .turn(EncoderRole::Vertical, 1)
	                    .turn(EncoderRole::Vertical, 1)
	                    .up(kMute, r.r0)
	                    .up(kAudition, r.r0)
	                    .back());
	add("kit_select_opens_row_editor", Steps{}
	                                       .down(kAudition, r.r1)
	                                       .hold(ButtonId::SelectEnc)
	                                       .turn(EncoderRole::Select, 1)
	                                       .turn(EncoderRole::Select, 1)
	                                       .turn(EncoderRole::Select, -2)
	                                       .release(ButtonId::SelectEnc)
	                                       .up(kAudition, r.r1)
	                                       .back());
	add("kit_select_first_opens_sound_menu", Steps{}
	                                             .hold(ButtonId::SelectEnc)
	                                             .down(kAudition, r.r1)
	                                             .turn(EncoderRole::Select, 1)
	                                             .turn(EncoderRole::Select, -1)
	                                             .up(kAudition, r.r1)
	                                             .release(ButtonId::SelectEnc)
	                                             .back());
	add("kit_flip", Steps{}
	                    .down(kAudition, r.r1)
	                    .down(kAudition, r.r2)
	                    .hold(ButtonId::SelectEnc)
	                    .turn(EncoderRole::Select, 1)
	                    .turn(EncoderRole::Select, 1)
	                    .turn(EncoderRole::Select, -1)
	                    .release(ButtonId::SelectEnc)
	                    .up(kAudition, r.r2)
	                    .up(kAudition, r.r1)
	                    .back()
	                    .redo());
	add("kit_flip_new_row", Steps{}
	                            .down(kAudition, above)
	                            .hold(ButtonId::SelectEnc)
	                            .turn(EncoderRole::Select, 1)
	                            .turn(EncoderRole::Select, 1)
	                            .release(ButtonId::SelectEnc)
	                            .up(kAudition, above)
	                            .back());
	add("kit_save_browser", Steps{}.down(kAudition, r.r0).tap(ButtonId::Save).back().up(kAudition, r.r0));
	add("kit_delete_row", Steps{}.down(9, r.r2).tap(ButtonId::Save).up(9, r.r2).back());
}

std::vector<LedgerCase> cases() {
	using K = cn::SongKind;
	using G = Group;
	std::vector<LedgerCase> out;
	auto add = [&](std::string name, G group, K song, Steps steps) {
		out.push_back(
		    {.c = {.name = std::move(name), .steps = std::move(steps.undo_walk().s)}, .group = group, .song = song});
	};

	for (const K k : {K::SYNTH, K::KIT, K::MIDI, K::CV}) {
		add_clip_groups(out, k);
	}
	for (const K k : {K::KIT, K::KIT_AFFECT_ENTIRE}) {
		add_kit_rows(out, k);
	}

	// The scale-mode clip: the note groups over its accidental, the transposes, and the key.
	{
		const cn::Rows r = cn::rows_of(K::SCALE_SYNTH);
		add("notes_accidental scale_synth", G::NOTES, K::SCALE_SYNTH,
		    Steps{}
		        .down(cn::kAccidentalSquare, r.r0)
		        .turn(EncoderRole::Horizontal, 2)
		        .hold(ButtonId::Shift)
		        .turn(EncoderRole::Vertical, 1)
		        .release(ButtonId::Shift)
		        .up(cn::kAccidentalSquare, r.r0)
		        .pad(cn::kAccidentalSquare, r.r0)
		        .back()
		        .back());
		add("transpose_screen_octave scale_synth", G::TRANSPOSE, K::SCALE_SYNTH,
		    Steps{}
		        .turn_holding(ButtonId::XEnc, EncoderRole::Vertical, 1)
		        .hold(ButtonId::XEnc)
		        .hold(ButtonId::YEnc)
		        .turn(EncoderRole::Vertical, 1)
		        .release(ButtonId::YEnc)
		        .release(ButtonId::XEnc)
		        .back()
		        .back());
		{
			Steps s;
			nudge_off_grid(s, 5, r.r1);
			add("quantize_row scale_synth", G::QUANTIZE, K::SCALE_SYNTH,
			    s.down(kAudition, r.r1)
			        .turn(EncoderRole::Tempo, 1)
			        .turn(EncoderRole::Tempo, 10)
			        .up(kAudition, r.r1)
			        .back());
		}
	}
	// The wrap-editing clip: a note placed and taken off, a tail, a velocity turn and a nudge, each copied to the
	// second screen.
	{
		const cn::Rows r = cn::rows_of(K::WRAP_EDIT);
		add("notes_wrap_edit wrap_edit", G::NOTES, K::WRAP_EDIT,
		    Steps{}
		        .pad(7, r.r0)
		        .down(4, r.r2)
		        .down(8, r.r2)
		        .up(8, r.r2)
		        .up(4, r.r2)
		        .down(5, r.r1)
		        .turn(EncoderRole::Horizontal, 2)
		        .turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1)
		        .up(5, r.r1)
		        .pad(7, r.r0)
		        .back()
		        .back()
		        .redo());
	}

	// The automation clipboard: the low-pass frequency painted on three pads of its editor, back in the clip view MOD 1
	// selected (the filter's pair, frequency on the upper knob), LEARN + the upper knob's push copies the frequency's
	// lane, SHIFT + LEARN + the lower knob's push pastes it onto the resonance, BACK undoes, SHIFT + BACK redoes, CLIP
	// shows the lanes.
	add("clipboard_automation synth", G::CLIPBOARD, K::SYNTH,
	    Steps{}
	        .tap(ButtonId::Clip)
	        .pad(kLpfX, kLpfY)
	        .pad(2, 5)
	        .pad(6, 2)
	        .pad(10, 6)
	        .tap(ButtonId::Clip)
	        .tap(ButtonId::Mod1)
	        .chord({ButtonId::Learn}, ButtonId::ModEnc1)
	        .chord({ButtonId::Shift, ButtonId::Learn}, ButtonId::ModEnc0)
	        .back()
	        .redo()
	        .tap(ButtonId::Clip)
	        .tap(ButtonId::Clip));

	// A held turn across a release and a re-press, for velocity, probability, iterance through its
	// presets into custom and back, a row's probability, and quantize to 100% and back through 0 to humanize.
	{
		const cn::Rows r = cn::rows_of(K::SYNTH);
		Steps s = Steps{}
		              .down(5, r.r1)
		              .turn(EncoderRole::Horizontal, 2)
		              .up(5, r.r1)
		              .down(5, r.r1)
		              .turn(EncoderRole::Horizontal, 1)
		              .turn(EncoderRole::Select, -1)
		              .up(5, r.r1)
		              .down(5, r.r1)
		              .turn(EncoderRole::Select, -1)
		              .up(5, r.r1)
		              .down(9, r.r2)
		              .turn(EncoderRole::Select, 1);
		for (int i = 0; i < 5; ++i) {
			s.turn(EncoderRole::Select, 10);
		}
		s.up(9, r.r2).down(9, r.r2);
		for (int i = 0; i < 6; ++i) {
			s.turn(EncoderRole::Select, -10);
		}
		s.up(9, r.r2)
		    .down(kAudition, r.r0)
		    .turn(EncoderRole::Select, -1)
		    .up(kAudition, r.r0)
		    .down(kAudition, r.r0)
		    .turn(EncoderRole::Select, -1)
		    .up(kAudition, r.r0);
		nudge_off_grid(s, 12, r.r1);
		s.down(kAudition, r.r1)
		    .turn(EncoderRole::Tempo, 1)
		    .turn(EncoderRole::Tempo, 10)
		    .turn(EncoderRole::Tempo, -10)
		    .turn(EncoderRole::Tempo, -4)
		    .up(kAudition, r.r1)
		    .back()
		    .back()
		    .redo();
		add("rf1_held_turns_across_release", G::HARD_PATHS, K::SYNTH, std::move(s));
	}
	// A turn on a square zoomed out past several notes on the wrap-editing clip, and on the
	// scale-mode clip's accidental hidden behind its in-scale row, with a semitone move that keeps the press on it.
	{
		const cn::Rows r = cn::rows_of(K::WRAP_EDIT);
		Steps s;
		add("rf2_blurred_wrap_edit", G::HARD_PATHS, K::WRAP_EDIT,
		    zoom_out(s)
		        .down(1, r.r0)
		        .turn(EncoderRole::Horizontal, 2)
		        .turn(EncoderRole::Horizontal, 1)
		        .turn(EncoderRole::Select, -1)
		        .turn(EncoderRole::Select, -1)
		        .up(1, r.r0)
		        .back()
		        .redo());
		const cn::Rows sr = cn::rows_of(K::SCALE_SYNTH);
		add("rf2_accidental_semitone scale_synth", G::HARD_PATHS, K::SCALE_SYNTH,
		    Steps{}
		        .down(cn::kAccidentalSquare, sr.r0)
		        .turn_holding(ButtonId::Shift, EncoderRole::Vertical, -1)
		        .turn(EncoderRole::Horizontal, 1)
		        .turn_holding(ButtonId::Shift, EncoderRole::Vertical, 1)
		        .turn(EncoderRole::Horizontal, 1)
		        .up(cn::kAccidentalSquare, sr.r0)
		        .back());
	}
	// A pitch with no row: its row's probability written, its length changed, a note placed there.
	{
		const cn::Rows r = cn::rows_of(K::SYNTH);
		add("rf3_row_not_yet", G::HARD_PATHS, K::SYNTH,
		    Steps{}
		        .down(kAudition, r.empty)
		        .turn(EncoderRole::Select, -1)
		        .turn(EncoderRole::Horizontal, -1)
		        .up(kAudition, r.empty)
		        .pad(4, r.empty)
		        .back()
		        .back()
		        .back());
	}
	// The kit rows in one run: a MIDI drum made, a row dragged, a drum flipped, a row deleted, BACK
	// after each.
	{
		const cn::Rows r = cn::rows_of(K::KIT);
		const auto above = static_cast<uint8_t>(r.r2 + 1);
		add("rf4_kit_rows", G::HARD_PATHS, K::KIT,
		    Steps{}
		        .down(kAudition, above)
		        .tap(ButtonId::Midi)
		        .up(kAudition, above)
		        .down(kAudition, r.r0)
		        .down(kMute, r.r0)
		        .turn(EncoderRole::Vertical, 1)
		        .up(kMute, r.r0)
		        .up(kAudition, r.r0)
		        .down(kAudition, r.r1)
		        .hold(ButtonId::SelectEnc)
		        .turn(EncoderRole::Select, 1)
		        .release(ButtonId::SelectEnc)
		        .up(kAudition, r.r1)
		        .down(5, r.r1)
		        .tap(ButtonId::Save)
		        .up(5, r.r1)
		        .back()
		        .back()
		        .back()
		        .back());
	}

	// Quantize-all on the scrolled scale-mode clip with notes off the grid, an audition held and the tempo encoder
	// pressed and turned (quantize-all to 100%): the frame after the turn shows which rows the quantize asked to
	// repaint and which rows changed without being asked for, before anything renders the whole grid.
	{
		const cn::Rows r = cn::rows_of(K::SCALE_SYNTH);
		Steps s;
		nudge_off_grid(s, 5, r.r1);
		nudge_off_grid(s, 9, r.r2);
		nudge_off_grid(s, 2, r.r0);
		add("qi1_quantize_all_scale scale_synth", G::KNOWN, K::SCALE_SYNTH,
		    s.down(kAudition, r.r1)
		        .hold(ButtonId::TempoEnc)
		        .turn(EncoderRole::Tempo, 1)
		        .turn(EncoderRole::Tempo, 10)
		        .release(ButtonId::TempoEnc)
		        .up(kAudition, r.r1));
	}
	// A row's probability turned with its audition held, released,
	// undone; the row's own probability is in the digest.
	{
		const cn::Rows r = cn::rows_of(K::SYNTH);
		add("qi2_row_probability_undo", G::KNOWN, K::SYNTH,
		    Steps{}
		        .down(kAudition, r.r0)
		        .turn(EncoderRole::Select, -1)
		        .turn(EncoderRole::Select, -2)
		        .up(kAudition, r.r0)
		        .back());
	}
	// A row-length run that returns to its start, then BACK: a note placed first, so BACK shows which step it takes.
	// Main keeps the run's step, which BACK then takes; the frozen legacy cancelled it (`kMainFixes`).
	{
		const cn::Rows r = cn::rows_of(K::SYNTH);
		add("rows_length_run_returns_then_back", G::KNOWN, K::SYNTH,
		    Steps{}
		        .pad(8, r.r2)
		        .down(kAudition, r.r0)
		        .turn(EncoderRole::Horizontal, 1)
		        .turn(EncoderRole::Horizontal, -1)
		        .up(kAudition, r.r0)
		        .back());
	}
	// A key nudge (Y + Vertical), undone, redone: where the view is left against the notes.
	{
		add("transpose_key_undo_redo scale_synth", G::KNOWN, K::SCALE_SYNTH,
		    Steps{}.turn_holding(ButtonId::YEnc, EncoderRole::Vertical, 1).back().redo().idle(100));
	}
	return out;
}

/// @brief A seeded walk over the clip's note edits: edit and audition pads, the mute column, the encoders (the tempo
///        encoder only rightwards, so no turn humanizes) with and without X, Y, SHIFT, LEARN or the tempo encoder held,
///        SELECT, BACK, CLIP, PLAY and waits past the hold time. Every pad and button pressed is let go later in the
///        walk or at its end.
std::vector<diff::Step> walk(uint32_t seed, size_t length, const cn::Rows& rows) {
	uint32_t state = seed * 2654435761u + 1;
	auto next = [&](uint32_t n) {
		state = state * 1664525u + 1013904223u;
		return (state >> 8) % n;
	};
	constexpr std::array kButtons{ButtonId::Shift, ButtonId::YEnc,        ButtonId::XEnc, ButtonId::SelectEnc,
	                              ButtonId::Back,  ButtonId::Clip,        ButtonId::Play, ButtonId::TempoEnc,
	                              ButtonId::Learn, ButtonId::AffectEntire};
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
	out.push_back(cn::kUndoWalk);
	return out;
}

/// @brief How many gestures a seeded walk draws.
constexpr size_t kWalkLength = 200;

/// @brief The seeded walks: seeds 1-8 over the synth, kit, MIDI, CV, scale-mode and wrap-editing clips.
std::vector<LedgerCase> walks() {
	constexpr std::array kWalkSongs{cn::SongKind::SYNTH, cn::SongKind::KIT,         cn::SongKind::MIDI,
	                                cn::SongKind::CV,    cn::SongKind::SCALE_SYNTH, cn::SongKind::WRAP_EDIT,
	                                cn::SongKind::SYNTH, cn::SongKind::KIT};
	std::vector<LedgerCase> out;
	for (uint32_t seed = 1; seed <= kWalkSongs.size(); ++seed) {
		const cn::SongKind song = kWalkSongs[seed - 1];
		out.push_back({.c = {.name = std::format("walk {} {}", seed, song_name(song)),
		                     .steps = walk(seed, kWalkLength, cn::rows_of(song))},
		               .group = Group::WALK,
		               .song = song});
		if (seed == 2) {
			// Two pads held in the param editor: `main` shows both ends' values.
			diff::Mask& mask = out.back().c.mask;
			mask.oled_d_row = kTwoPadValuesRow;
			mask.oled_when = kParamPadsHeld;
			mask.oled_latch_presses = kTwoPadPresses;
			// A param editor pad pressed with the song stopped: `main` shows the press's value, held and after.
			mask.value_line_d_row = kStoppedPressValueRow;
			mask.value_line_steps = kWalk2PressValueSteps;
		}
		if (seed == 5) {
			// SHIFT pressed in the sound menu over the param editor: `main` draws its shortcut overlay there, every
			// pad redrawn.
			diff::Mask& mask = out.back().c.mask;
			for (size_t x = 0; x < static_cast<size_t>(kDisplayWidth); ++x) {
				for (size_t y = 0; y < diff::Mask::kRows; ++y) {
					mask.mask_pad(x, y, kMenuShortcutOverlayRow);
				}
			}
			mask.pads_when = kMenuOverParamEditor;
			mask.stale_d_row = kMenuShortcutOverlayRow;
			mask.stale_when = kMenuOverParamEditor;
			mask.stale_after_when = kMenuOverParamEditor;
			mask.masks_from_step = kShortcutOverlayFrom;
			mask.masks_until_step = kShortcutOverlayUntil;
		}
		if (seed == 8) {
			// A mute pad under the sound menu over the clip view: `main` closes the menu, legacy kept it until BACK;
			// the frames between are not compared.
			diff::Mask& mask = out.back().c.mask;
			mask.stop_d_row = kMutePadClosesMenuRow;
			mask.stop_at_step = kMutePadClosesMenuStep;
			mask.resume_at_step = kMutePadClosesMenuResume;
		}
		if (seed == 1 || seed == 8) {
			// A menu opened over the clip view after notices were raised there: legacy's capture drew the queued ones
			// into it.
			diff::Mask& mask = out.back().c.mask;
			mask.oled_area_d_row = kLateNoticeRow;
			mask.oled_areas = kLateNoticeAreas;
			mask.oled_area_when = kMenuOverClipView;
		}
	}
	return out;
}

/// @brief Every case and every walk.
std::vector<LedgerCase> all_cases() {
	std::vector<LedgerCase> out = cases();
	std::ranges::move(walks(), std::back_inserter(out));
	return out;
}

/// @brief Whether @p frames end with an undo walk that left the song where it began.
bool undo_walk_returns(const std::vector<diff::Frame>& frames) {
	return frames.back().model.find("RIG ERROR") == std::string::npos;
}

/// @brief A case, or one run of it (its name with " (stopped)" or " (playing)"), whose live frames differ from its
///        frozen legacy for a named reason: they agree up to @p step, where @p field first differs, legacy's text
///        showing @p legacy and the live one @p live (the popups for a popups difference, else the model digest; an
///        OLED difference names its step alone).
struct MainFix {
	std::string_view name;
	size_t step;
	std::string legacy;
	std::string live;
	std::string_view field = "model";
};

/// @brief A run whose gold knob turn over automation at @p step opens a step of its own (#5425's layered editing),
///        where legacy's log stayed at @p undo steps, the newest of type @p last.
MainFix layered_fix(std::string_view run, size_t step, int32_t undo, int32_t last) {
	return {.name = run,
	        .step = step,
	        .legacy = std::format("undo={} last={}", undo, last),
	        .live = std::format("undo={} last={}", undo + 1,
	                            static_cast<int32_t>(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE))};
}

/// @brief The cases the live views fix toward main.
std::vector<MainFix> main_fixes() {
	return {
	    // The length run's return (step 5) keeps its step: two steps, the newest the length edit, where legacy had
	    // cancelled it back to the placed note's one.
	    MainFix{.name = "rows_length_run_returns_then_back",
		        .step = 5,
		        .legacy = "undo=1 last=",
		        .live = std::format("undo=2 last={}", static_cast<int32_t>(ActionType::NOTEROW_LENGTH_EDIT))},
	    // The key nudge's redo (step 7) puts the scroll back with the rows, so the notes are on screen where the nudge
	    // left them (pad rows 3, 5 and 7); legacy left the scroll where undo had put it, every note off the screen.
	    MainFix{.name = "transpose_key_undo_redo scale_synth",
		        .step = 7,
		        .legacy = "[r1 y=10 p74 ",
		        .live = "[r1 y=3 p74 ",
		        .field = "pads"},
	    // A menu open over the clip: main changes these rows' pads and asks no repaint of them, so the device keeps
	    // their old pads until something redraws them; the scene repaints the rows it changes.
	    MainFix{.name = "walk 1 synth", .step = 64, .legacy = "stale=00/40", .live = "stale=00/00"},
	    MainFix{.name = "walk 4 cv", .step = 57, .legacy = "stale=00/ff", .live = "stale=00/00"},
	    MainFix{.name = "walk 5 scale_synth", .step = 6, .legacy = "stale=00/04", .live = "stale=00/00"},
	    MainFix{.name = "walk 6 wrap_edit", .step = 16, .legacy = "stale=2a/00", .live = "stale=00/00"},
	    // #5425's layered editing (upstream-pr/5425 9bdd98940), which main does not have: a gold knob over the clip's
	    // filter automation edits its clip value, the curve moving with it, in a step of its own (legacy's stopped turn
	    // joined the note edit's step, its playing one recorded nothing); and the knob shows the clip value it edits.
	    layered_fix("walk 1 synth (stopped)", 68, 1, 1),
	    layered_fix("walk 6 wrap_edit (stopped)", 146, 20, 1),
	    layered_fix("walk 2 kit (playing)", 34, 4, 1),
	    layered_fix("walk 5 scale_synth (playing)", 26, 4, 0),
	    layered_fix("walk 7 synth (playing)", 148, 9, 1),
	    // #5425's region write (upstream-pr/5425 9bdd98940, AutoParam::setValueForRegion) keeps the clip value under
	    // the
	    // curve it automates: at step 161 the title's frequency reads the clip value (27) the walk's stopped region
	    // writes left under their curve, where legacy's writes had moved it (29)
	    MainFix{.name = "walk 6 wrap_edit (playing)", .step = 161, .field = "oled"},
	    // The filter's graph draws its cutoff at the clip value; the turn's popup shows the clip value it set
	    MainFix{.name = "walk 5 scale_synth (stopped)", .step = 83, .field = "oled"},
	    MainFix{.name = "walk 1 synth (playing)", .step = 113, .field = "oled"},
	    // #5425 (upstream-pr/5425 9bdd98940): the automation editor makes a route only where it writes
	    // (createParamForWrite). The overview's press on the cable shortcut shows the route at depth 0 (step 79), where
	    // legacy's screen stayed clear until its release made the cable. Legacy's repaint of the grid at the earlier
	    // press (step 36) reads as the shell's, as every frozen repaint does
	    MainFix{.name = "walk 2 kit (stopped)", .step = 79, .field = "oled"},
	    // Undoing a row's delete or flip puts the knobs on the row the undo restores, lighting the clip LED (and the
	    // row's mod LED); main resolves their focus before it puts the row back, which leaves them on nothing.
	    MainFix{.name = "kit_delete_row kit", .step = 5, .legacy = "leds=b5", .live = "leds=b3 b5"},
	    MainFix{.name = "kit_flip kit", .step = 10, .legacy = "leds=b5", .live = "leds=b3 b5"},
	};
}

/// @brief The differences from the frozen frames the runs show for a named reason, each passed over as it is met.
constexpr auto kNamed = std::to_array<diff::NamedDifference>({
    // A MIDI or gate drum's LED flashes for one fast period (`kFastFlashTime`) from its naming, as legacy's
    // `blinkLed(led, 1, 1)` does. The frozen frames' steps are 1 ms apart and their UI timers never fire, so legacy's
    // blinker ran on until BACK's undo set the type LEDs again; the scene's flash runs its 60 ms past the undo.
    {.run = "rf4_kit_rows (stopped)", .step = 19, .field = "model", .scene = "b6*", .lingers = true},
    {.run = "rf4_kit_rows (playing)", .step = 19, .field = "model", .scene = "b6*", .lingers = true},
    {.run = "kit_midi_drum kit (stopped)", .step = 5, .field = "model", .scene = "b5 b6*", .lingers = true},
    {.run = "kit_midi_drum kit (playing)", .step = 5, .field = "model", .scene = "b5 b6*", .lingers = true},
    {.run = "kit_midi_drum kit_affect_entire (stopped)",
	 .step = 5,
	 .field = "model",
	 .scene = "b5 b6*",
	 .lingers = true},
    {.run = "kit_midi_drum kit_affect_entire (playing)",
	 .step = 5,
	 .field = "model",
	 .scene = "b5 b6*",
	 .lingers = true},
    {.run = "kit_gate_drum kit (stopped)", .step = 5, .field = "model", .scene = "b5 b7*", .lingers = true},
    {.run = "kit_gate_drum kit (playing)", .step = 5, .field = "model", .scene = "b5 b7*", .lingers = true},
    {.run = "kit_gate_drum kit_affect_entire (stopped)",
	 .step = 5,
	 .field = "model",
	 .scene = "b5 b7*",
	 .lingers = true},
    {.run = "kit_gate_drum kit_affect_entire (playing)",
	 .step = 5,
	 .field = "model",
	 .scene = "b5 b7*",
	 .lingers = true},
    // A note pressed in the note-row editor enters the note editor's page while it is held, and the menu redraws, as
    // main's `enterSubmenu` does; the frozen frames were recorded while that move drew nothing.
    {.run = "rf4_kit_rows (stopped)", .step = 15, .field = "oled", .lingers = true},
    {.run = "rf4_kit_rows (playing)", .step = 15, .field = "oled", .lingers = true},
    // The guest's popup legacy raised again as the guest closed, handing it to its own display: the shell keeps it
    // over the root instead, as main's one display keeps it.
    {.run = "walk 1 synth (stopped)", .step = 50, .field = "popups", .legacy = "popup Select Note"},
    {.run = "walk 1 synth (playing)", .step = 50, .field = "popups", .legacy = "popup Select Note"},
    // One popup slot, as main has: the frozen frames kept the shell's popup over a cancel that took down only legacy's
    // own slot. It goes with the cancel here, as on main.
    {.run = "walk 1 synth (stopped)", .step = 61, .field = "oled", .lingers = true},
    {.run = "walk 1 synth (playing)", .step = 61, .field = "oled", .lingers = true},
    // The cancel legacy made with `OLED::removePopup()`, which the frozen frames could not record: the drum creator's
    // release and the auditions' end take the note popup down.
    {.run = "kit_flip_new_row kit (stopped)", .step = 6, .field = "popups", .scene = "cancel"},
    {.run = "kit_flip_new_row kit (playing)", .step = 6, .field = "popups", .scene = "cancel"},
    {.run = "kit_flip_new_row kit_affect_entire (stopped)", .step = 6, .field = "popups", .scene = "cancel"},
    {.run = "kit_flip_new_row kit_affect_entire (playing)", .step = 6, .field = "popups", .scene = "cancel"},
    {.run = "rows_empty_pitch_length kit (stopped)", .step = 3, .field = "popups", .scene = "cancel"},
    {.run = "rows_empty_pitch_length kit (playing)", .step = 3, .field = "popups", .scene = "cancel"},
    // A velocity turn's first detent edits only while the note's own popup is up, not under any popup as main's
    // `display->hasPopup()` read has it: here another popup is up, so the detent shows the velocity.
    {.run = "walk 3 midi (stopped)", .step = 95, .field = "pads", .lasts = true},
    {.run = "walk 3 midi (playing)", .step = 95, .field = "pads", .lasts = true},
    {.run = "walk 7 synth (stopped)", .step = 86, .field = "pads", .lasts = true},
    {.run = "walk 7 synth (playing)", .step = 86, .field = "pads", .lasts = true},
    // The undo's "Undo" console line, in main's box: the frozen frames hold no console, and the strip outlives its
    // 52000 samples by its shrink off the panel, so it still shows a step later.
    {.run = "walk 8 kit (stopped)", .step = 133, .field = "oled", .lingers = true},
    {.run = "walk 8 kit (playing)", .step = 133, .field = "oled", .lingers = true},
    {.run = "walk 8 kit (stopped)", .step = 156, .field = "pads", .lasts = true},
    {.run = "walk 8 kit (playing)", .step = 156, .field = "pads", .lasts = true},
    // A type change, a preset step and a new instrument are undo steps (TRACK_EDIT, 33) where legacy cleared the
    // history (P5-5 2b-ii-b): the history holds the steps before it and the change from there on.
    {.run = "walk 8 kit (stopped)",
	 .step = 105,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=11",
	 .steps_added = 11},
    {.run = "walk 8 kit (playing)",
	 .step = 105,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=11",
	 .steps_added = 11},
});

/// @brief The text of @p frame a difference in @p field is checked against: its popups, else its model digest.
const std::string& text_for(const diff::Frame& frame, std::string_view field) {
	return field == "popups" ? frame.popups : frame.model;
}

/// @return The fix toward main @p name (a case's name) has, or none.
std::optional<MainFix> main_fix_for(std::string_view name) {
	for (MainFix& fix : main_fixes()) {
		if (fix.name == name) {
			return std::move(fix);
		}
	}
	return std::nullopt;
}

/// @brief The difference a run meets first: a run's own entry (stopped or playing) or its case's, whichever names the
///        earlier step.
std::optional<MainFix> first_fix(std::optional<MainFix> run, std::optional<MainFix> case_fix) {
	if (!run || (case_fix && case_fix->step < run->step)) {
		return case_fix;
	}
	return run;
}

/// @brief Where legacy's frozen frames are (`tests/golden/README.md`).
std::filesystem::path oracle_dir() {
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "clip_note_edits_oracle";
}

/// @brief The frozen frames for @p name, or none when there is no such file or it does not decode.
std::optional<std::vector<diff::Frame>> frozen(std::string_view name) {
	const std::optional<std::string> text = diff::read_file(oracle_dir() / diff::frozen_file_name(name));
	return text ? diff::frozen_decode(*text) : std::nullopt;
}

/// @brief Set @p rig up for @p lc's run: its song, the clip view first, the quantize feature on (main's default).
void configure(ne::Rig& rig, const LedgerCase& lc, bool playing) {
	rig.kind = cn::base_kind(lc.song);
	rig.start = ne::Start::CLIP;
	rig.opens_in = ne::ClipOpensIn::INSTRUMENT_CLIP;
	rig.prepare = cn::kind_preparation(lc.song);
	rig.playing = playing;
	rig.record_store = false;
	rig.flash_cursor = FLASH_CURSOR_OFF;
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize,
	                           static_cast<uint32_t>(RuntimeFeatureStateToggle::On));
}

/// @brief The quantize feature as the spec found it, put back when it ends.
struct QuantizeSettingGuard {
	uint32_t saved = runtimeFeatureSettings.get(RuntimeFeatureSettingType::Quantize);
	~QuantizeSettingGuard() { runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize, saved); }
};

} // namespace

// clang-format off
describe clip_note_edits_differential("scenes/clip note edits: the live clip views against frozen frames", $ {
	it("records the live views' frames for every case with no file yet, when asked to", _ {
		const char* const out = std::getenv("CLIP_NOTE_EDITS_ORACLE_OUT");
		if (out == nullptr || *out == '\0') {
			return; // `CLIP_NOTE_EDITS_ORACLE_OUT=<dir>` writes the files
		}
		const QuantizeSettingGuard quantize;
		ne::Rig rig{ne::SongKind::SYNTH};
		cn::LiveSide live{rig};
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : all_cases()) {
				const diff::Case c{.name = run_name(lc.c.name, playing), .steps = lc.c.steps};
				const std::filesystem::path path = std::filesystem::path{out} / diff::frozen_file_name(c.name);
				if (std::filesystem::exists(path)) {
					continue;
				}
				configure(rig, lc, playing);
				const std::vector<diff::Frame> frames = diff::record(c, live);
				const std::string text = diff::frozen_encode(frames);
				{
					std::ofstream file{path};
					file << text;
					file.close();
					expect(file.good()).to_be_true(c.name + " is written");
				}
				expect(undo_walk_returns(frames)).to_be_true(c.name + "'s undo walk returns where it began");
				// The file read back as the comparison reads it: every frame decodes to what was recorded.
				const std::optional<std::string> written = diff::read_file(path);
				expect(written.has_value()).to_be_true(c.name + " reads back");
				const std::optional<std::vector<diff::Frame>> read =
				    written ? diff::frozen_decode(*written) : std::nullopt;
				expect(read.has_value()).to_be_true(c.name + " decodes");
				if (read) {
					expect(read->size()).to_equal(frames.size());
					for (size_t i = 0; i < std::min(read->size(), frames.size()); ++i) {
						expect(diff::first_difference((*read)[i], frames[i], {}).empty())
						    .to_be_true(std::format("{} frame {} decodes as recorded", c.name, i));
					}
				}
			}
		}
	});

	it("covers every group with at least one case", _ {
		const std::vector<LedgerCase> all = all_cases();
		for (uint8_t g = 0; g <= std::to_underlying(Group::WALK); ++g) {
			const auto covered =
			    std::ranges::count_if(all, [g](const LedgerCase& lc) { return std::to_underlying(lc.group) == g; });
			expect(covered).to_be_greater_than(std::ptrdiff_t{0}, std::format("group {} has a case", g));
		}
	});

	it("holds every case's frames, one before the steps and one after each, the last with its undo log", _ {
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : all_cases()) {
				const std::string name = run_name(lc.c.name, playing);
				const std::optional<std::vector<diff::Frame>> read = frozen(name);
				expect(read.has_value()).to_be_true(name + " is frozen");
				if (read) {
					expect(read->size()).to_equal(lc.c.steps.size() + 1);
					expect(read->back().model).to_contain(std::string{"\nundo log: "}, name + " ends with its undo log");
					expect(undo_walk_returns(*read)).to_be_true(name + "'s undo walk returns where it began");
				}
			}
		}
	});

	it("agrees with the frozen frames and undo logs on every case, stopped and playing, but the named differences", _ {
		const QuantizeSettingGuard quantize;
		ne::Rig rig{ne::SongKind::SYNTH};
		cn::LiveSide live{rig};
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : all_cases()) {
				diff::Case c{.name = run_name(lc.c.name, playing), .steps = lc.c.steps, .mask = lc.c.mask};
				// The press screen is a playing run's; a stopped run names its press values by step.
				if (playing) {
					c.mask.mask_press_screen(kPressScreenRow, kParamEditorOpen);
					c.mask.value_line_d_row = 0;
				}
				const std::optional<std::vector<diff::Frame>> frames = frozen(c.name);
				if (!frames) {
					continue; // reported by the example before
				}
				configure(rig, lc, playing);
				if (const std::optional<MainFix> fix = first_fix(main_fix_for(c.name), main_fix_for(lc.c.name))) {
					// every step runs, so the next case starts from a rig the case left as it ends
					const std::vector<diff::Frame> got = diff::record(c, live);
					// The frozen frames read as the scene's shell draws them, as every other case compares
					const std::vector<diff::Frame> want = cn::shell_hosted_repaints(*frames);
					const std::vector<bool> latched = diff::oled_latches(c.mask, want);
					const std::vector<bool> press_screen = diff::press_screen_latches(c.mask, want);
					// The first difference not named in `kNamed`, the named ones passed over as `diff::run_named` does. One
					// that lasts ends the run before the fix, which the run's other half (stopped or playing) checks.
					diff::NamedMatcher matcher{c.name, kNamed};
					size_t step = 0;
					std::string_view field;
					diff::NamedMatcher::Verdict verdict = diff::NamedMatcher::Verdict::Agrees;
					for (; step < std::min(got.size(), want.size()); ++step) {
						field = matcher.first_difference(want[step], got[step],
						                                 diff::mask_at(c.mask, step, latched[step], press_screen[step]),
						                                 step > 0 ? &want[step - 1] : nullptr);
						verdict = matcher.see(step, field,
						                      field.empty() ? std::string{} : diff::field_text(want[step], field, c.mask),
						                      field.empty() ? std::string{} : diff::field_text(got[step], field, c.mask));
						if (verdict != diff::NamedMatcher::Verdict::Agrees) {
							break;
						}
					}
					for (const diff::NamedDifference& n : matcher.unmet()) {
						expect(n.step).to_be_greater_than(step, std::format("{} differs at step {} as named", c.name, n.step));
					}
					if (verdict == diff::NamedMatcher::Verdict::Ends) {
						expect(step).to_be_less_than(fix->step, c.name + " ends at a lasting difference before its fix");
						continue;
					}
					expect(step).to_equal(fix->step, c.name + " first differs from its frozen legacy at the named step");
					if (step < std::min(got.size(), want.size())) {
						expect(std::string{field}).to_equal(std::string{fix->field},
						                                     c.name + " first differs in its " + std::string{fix->field});
						expect(text_for(want[step], fix->field)).to_contain(fix->legacy, c.name + "'s legacy");
						expect(text_for(got[step], fix->field)).to_contain(fix->live, c.name + "'s live views");
					}
					continue;
				}
				diff::FrozenSide oracle{cn::shell_hosted_repaints(*frames)};
				expect(diff::report_named(c, diff::run_named(c, oracle, live, kNamed))).to_equal(std::string{});
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(clip_note_edits_differential_spec, clip_note_edits_differential)
