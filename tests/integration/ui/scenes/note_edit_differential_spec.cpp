/// @file
/// @brief The live instrument clip and automation views against their frozen frames, case by case through the
///        differential driver.
///
/// Each case names its group (the four `n01-note-edit-*` parity scripts, the press buffer, the auditions, the
/// held-audition row edits, the automation view's note editor, the transitions, a fixed quirk's driver, a seeded walk),
/// the song it plays on and where it begins, and runs with the song stopped and again playing. The frozen frames
/// (`tests/golden/ui/note_edit_oracle/`) carry each step's pads, OLED and popups, and as the model the song's notes
/// and rows, the views' press and audition state and, for a transition case, the transition store's rows 0-9. A case
/// with no file yet is recorded from the live views when `NOTE_EDIT_ORACLE_OUT` names a directory; with it unset the
/// spec only compares.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "hid/led/pad_leds.h"
#include "model/clip/clip.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/note_edit_rig.h"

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

#include "ui/scenes/services/clip_transition.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief What a case covers.
enum class Group : uint8_t {
	NOTE_EDITOR,      ///< the menu's note editor over the clip view (`n01-note-edit-note`)
	ROW_EDITOR,       ///< the menu's note-row editor (`n01-note-edit-row`)
	ENTRY,            ///< the velocity-editor entry and CLIP (`n01-note-edit-entry`)
	HOLDS,            ///< pads held across a root switch (`n01-note-edit-holds`)
	EDIT_PADS,        ///< the press buffer
	AUDITIONS,        ///< the audition state, the selected row and its blink
	ROW_EDITS,        ///< the held-audition row edits
	AUTOMATION_NOTES, ///< the automation view's note editor
	TRANSITIONS,      ///< into and out of each clip kind
	QN,               ///< a fixed quirk's driver case
	WALK,             ///< a seeded walk over all of it
};

/// @brief A case, the song it plays on, where it begins, and whether its comparison is pending a later task.
struct LedgerCase {
	diff::Case c;
	Group group;
	ne::SongKind song = ne::SongKind::SYNTH;
	ne::Start start = ne::Start::CLIP;
	ne::ClipOpensIn opens_in = ne::ClipOpensIn::INSTRUMENT_CLIP;
	void (*prepare)() = nullptr;
	/// Pending: frozen with the rest, its comparison reported as pending until the task that changes what it pins.
	bool pending = false;
};

/// @brief Builds a case's steps as a parity script writes them.
struct Steps {
	std::vector<diff::Step> s;
	Steps& tap(ButtonId b) { return hold(b).release(b); }
	Steps& hold(ButtonId b) {
		s.push_back(diff::Step::press(b, true));
		return *this;
	}
	Steps& release(ButtonId b) {
		s.push_back(diff::Step::press(b, false));
		return *this;
	}
	Steps& pad(uint8_t x, uint8_t y) { return down(x, y).up(x, y); }
	Steps& down(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		return *this;
	}
	Steps& up(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, false));
		return *this;
	}
	Steps& turn(EncoderRole role, int8_t detents) {
		s.push_back(diff::Step::turn(role, detents));
		return *this;
	}
	/// @brief The last step's frame read @p ms later: a hold's timer, a blink's phase, an animation's end.
	Steps& wait(uint16_t ms) {
		s.back() = s.back().then_wait(ms);
		return *this;
	}
	/// @brief A step that presses nothing (`ne::kIdle`), its frame read @p ms later: time passes with the frame of the
	///        step before it kept as that step's own (a transition's first animation frame).
	Steps& idle(uint16_t ms) {
		s.push_back(diff::Step::turn(ne::kIdle, 0).then_wait(ms));
		return *this;
	}
	/// @brief The song taken down for a fresh one (`ne::kSongSwap`).
	Steps& swap_song() {
		s.push_back(diff::Step::press(ne::kSongSwap, true));
		return *this;
	}
};

/// @brief The D-row the velocity editor's screen under a held pad stands for: the velocity the press set, as `main`
///        draws it, where legacy's screen kept the default velocity.
constexpr uint16_t kHeldVelocityValueRow = 302;
/// @brief The D-row a kit with affect entire on stands for in the velocity editor: its row named as `main`'s fold names
///        it, where legacy had no fold.
constexpr uint16_t kFoldedRowNameRow = 303;
/// @brief The text of a legacy model in the automation view's velocity editor.
constexpr std::string_view kVelocityEditorFrame = " root=t ui=t auto=n ";
/// @brief The D-row a velocity ramp stands for: `main` keeps the first press's velocity at its end of the ramp, where
///        legacy snapped it to its pad row's press value first.
constexpr uint16_t kVelocityRampRow = 306;
/// @brief Legacy's ramp in `automation_note_velocity_turn`: the second press's note (column 12) at 119, where `main`'s
///        ramp sets it to its pad's 110.
constexpr std::string_view kLegacyRampEnd = "288/24/119/";
/// @brief The D-row the param editor's two-pad press stands for: `main` shows the values at both ends ("L: x" and
///        "R: y"), where legacy's frames showed one, centred.
constexpr uint16_t kTwoPadValuesRow = 307;
/// @brief A legacy model with pads held in the param editor (the notes-pressed mode, an audition's with it or not):
///        `main` keeps both ends' values on the screen until the last pad of a two-pad press is let go, a third press
///        included.
constexpr std::string_view kParamPadsHeld = "c root=t ui=t auto=p ";
/// @brief The presses a legacy model counts when a two-pad press shows both ends on `main`: the mask holds from there
///        until no pad is held, as `main` keeps them until the press's last pad is let go.
constexpr uint8_t kTwoPadPresses = 2;
/// @brief A legacy model with the param editor open, whatever is over it.
constexpr std::string_view kParamEditorOpen = " auto=p ";
/// @brief The D-row the param editor's press screen stands for in a playing run: `main`'s setAutomationParameterValue
///        draws the pressed value straight (renderDisplay) and keeps it on the screen after the release until the
///        playhead changes the lane, where legacy's frames show the playhead's value.
constexpr uint16_t kPressScreenRow = 318;
/// @brief The D-row a param editor pad's value stands for in a stopped run: `main`'s setAutomationParameterValue
///        draws the press's value (renderDisplay) and its release's displayAutomation keeps it, where legacy's frames
///        kept the value line from before the press.
constexpr uint16_t kStoppedPressValueRow = 319;
/// @brief The steps of walks 5, 6 and 8 whose frames show such a press's value, stopped.
constexpr std::array<size_t, 5> kWalk5PressValueSteps{113, 114, 125, 126, 127};
constexpr std::array<size_t, 4> kWalk6PressValueSteps{24, 32, 33, 39};
constexpr std::array<size_t, 6> kWalk8PressValueSteps{147, 148, 149, 150, 151, 162};
/// @brief The D-row SHIFT in the sound menu over the param editor stands for: `main` draws its shortcut overlay, where
///        legacy's frames kept the param editor's pads.
constexpr uint16_t kMenuShortcutOverlayRow = 308;
/// @brief A legacy model with the sound menu over the param editor.
constexpr std::string_view kMenuOverParamEditor = " root=t ui=m auto=p ";
/// @brief The D-row AFFECT ENTIRE under the kit's FX menu stands for: `main` toggles it and redraws no sidebar, where
///        legacy redrew the audition column.
constexpr uint16_t kAffectEntireSidebarRow = 309;
/// @brief A legacy model with a menu over the automation overview.
constexpr std::string_view kMenuOverOverview = " root=t ui=m auto=o ";
/// @brief The D-row a third pad pressed during a two-pad press stands for: `main` keeps the range while any pad is
///        held, so the press writes one node, too narrow for the column's middle, where legacy wrote the whole column.
constexpr uint16_t kRangeThirdPressRow = 310;
/// @brief The columns walk 2's later presses write, after its range's first pad is let go.
constexpr std::array<uint8_t, 2> kThirdPressColumns{4, 5};
/// @brief The step a case entered through the velocity shortcut opens the velocity editor on: the shortcut's press,
///        after the audition's.
constexpr size_t kVelocityEditorOpens = 2;
/// @brief Walk 2's third press, from which its columns differ.
constexpr size_t kThirdPressStep = 123;
/// @brief Walk 1's SHIFT held in the sound menu over the param editor: the steps `main`'s shortcut overlay shows in.
constexpr size_t kShortcutOverlayFrom = 33;
constexpr size_t kShortcutOverlayUntil = 41;
/// @brief A legacy model in the param editor.
constexpr std::string_view kParamEditor = " root=t ui=t auto=p ";
/// @brief The D-row the notices raised over the clip view stand for: `main` shows them on its console and popup layers
///        at once, out of the main panel's frame, where legacy's capture drew the queued ones into the menu that opened
///        later.
constexpr uint16_t kLateNoticeRow = 312;
/// @brief Where legacy's late console lines ("Undo") fall: four characters from the panel's left edge, in its lower
///        rows.
constexpr std::array<diff::Mask::OledArea, 2> kLateNoticeAreas{
    diff::Mask::OledArea{.x0 = 0, .x1 = 24, .y0 = 28, .y1 = 48},
    diff::Mask::OledArea{},
};
/// @brief The D-row the root's notices raised under a menu stand for: legacy's clip view put its scroll position on
///        the popup layer, out of the main panel's frame, where the scene's notice is drawn into the guest's panel,
///        and recorded again when the menu closes and legacy's display shows the queued notice.
constexpr uint16_t kRootPopupOverMenuRow = 322;
/// @brief The box of a one-line popup across the panel's middle.
constexpr std::array<diff::Mask::OledArea, 2> kPopupBoxArea{
    diff::Mask::OledArea{.x0 = 31, .x1 = 98, .y0 = 13, .y1 = 35},
    diff::Mask::OledArea{},
};
/// @brief Walk 7's horizontal turn under the note editor, which shows the scroll position.
constexpr std::array<size_t, 1> kWalk7ScrollPopupSteps{99};
/// @brief Walk 7's BACK out of the note editor, after which the scene's side records the queued notice again.
constexpr size_t kWalk7MenuClosed = 100;
/// @brief A legacy model with a menu over the clip view.
constexpr std::string_view kMenuOverClipView = " root=i ui=m ";
/// @brief The mute column and the audition column.
constexpr uint8_t kMute = 16;
constexpr uint8_t kAudition = 17;

/// @brief The quantize feature as the first case found it, which every case but
///        `qn4_quantize_audition_released_in_automation` runs with.
uint32_t default_quantize() {
	static const uint32_t setting = runtimeFeatureSettings.get(RuntimeFeatureSettingType::Quantize);
	return setting;
}

/// @brief The song's audio clip opening in the automation view.
void audio_on_automation() {
	for (Clip* clip : currentSong->live.clips.session_clips) {
		if (clip->type == ClipType::AUDIO) {
			clip->onAutomationClipView = true;
		}
	}
}

/// @brief A case's name for one run: stopped or playing.
std::string run_name(std::string_view name, bool playing) {
	return std::format("{} ({})", name, playing ? "playing" : "stopped");
}

/// @brief The rows a song's three note rows are on: the melodic clips' `kNoteRows`, the kit's drums from the bottom.
struct Rows {
	uint8_t r0;
	uint8_t r1;
	uint8_t r2;
	uint8_t empty; ///< a row with no notes (a melodic clip's pitch with no row; the kit's row above its drums)
};
Rows rows_of(ne::SongKind song) {
	if (song == ne::SongKind::KIT || song == ne::SongKind::KIT_AFFECT_ENTIRE) {
		return {ne::kKitRows[0], ne::kKitRows[1], ne::kKitRows[2], 4};
	}
	return {ne::kNoteRows[0], ne::kNoteRows[1], ne::kNoteRows[2], 7};
}

/// @brief The velocity shortcut pad: the automation view's note editor, from an audition.
constexpr uint8_t kShortcutX = 15;
constexpr uint8_t kShortcutY = 1;
/// @brief The automation overview's pad for the low-pass filter's frequency, a synth's param.
constexpr uint8_t kLpfX = 8;
constexpr uint8_t kLpfY = 7;

/// @brief The quantize feature on for a case, as the community setting turns it on; `configure` puts it back.
void quantize_on() {
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize,
	                           static_cast<uint32_t>(RuntimeFeatureStateToggle::On));
}

/// @brief SELECT tapped: the note editor with a note held, the note-row editor with an audition held.
Steps& select(Steps& s) {
	return s.tap(ButtonId::SelectEnc);
}

/// @brief SESSION, and the animation back let run out.
Steps back(Steps s) {
	return s.tap(ButtonId::Session).idle(600);
}

std::vector<LedgerCase> cases() {
	using K = ne::SongKind;
	using G = Group;
	using S = ne::Start;
	using O = ne::ClipOpensIn;
	std::vector<LedgerCase> out;
	auto add = [&](std::string name, G group, K song, Steps steps, S start = S::CLIP) {
		out.push_back({.c = {.name = std::move(name), .steps = std::move(steps.s)},
		               .group = group,
		               .song = song,
		               .start = start});
	};
	// The velocity editor's screen: a kit with affect entire on names its folded row as `main` does, where legacy had
	// no fold; elsewhere a held pad shows the velocity the press set, as `main`'s velocity pad action draws it, where
	// legacy's screen kept the default velocity.
	const auto mask_velocity_screen = [&](K song) {
		diff::Mask& mask = out.back().c.mask;
		if (song == K::KIT_AFFECT_ENTIRE) {
			mask.oled_d_row = kFoldedRowNameRow;
			mask.oled_when = kVelocityEditorFrame;
			// The fold draws every drum's notes in the drum's colour; legacy drew the one row's.
			for (size_t x = 0; x < static_cast<size_t>(kDisplayWidth); ++x) {
				for (size_t y = 0; y < diff::Mask::kRows; ++y) {
					mask.mask_pad(x, y, kFoldedRowNameRow);
				}
			}
			mask.pads_when = kVelocityEditorFrame;
			// The fold's presses edit every drum's notes on the step and hold no edit pad; legacy edited the one row's.
			mask.model_d_row = kFoldedRowNameRow;
			mask.model_when = kVelocityEditorFrame;
			// The fold's release cancels no popup; legacy's edit pad release did.
			mask.popups_d_row = kFoldedRowNameRow;
		}
		else {
			mask.oled_d_row = kHeldVelocityValueRow;
			mask.oled_when = " mode=c root=t ui=t auto=n ";
		}
	};
	// A kit with affect entire on edits through `main`'s fold: a press sets every drum's notes on the step and a tap on
	// a note's own velocity keeps the note, where legacy edited (or removed) the one row's. The clip's notes differ
	// from the first such edit on, and so do the pads that show them, in the velocity editor and the clip view after
	// it.
	const auto mask_fold_edits = [&](K song) {
		if (song != K::KIT_AFFECT_ENTIRE) {
			return;
		}
		diff::Mask& mask = out.back().c.mask;
		mask.pads_when = {};
		mask.model_d_row = kFoldedRowNameRow;
		mask.model_when = {};
		// From the velocity editor's opening, where the fold first draws its drums' notes; the frames before it are
		// compared whole.
		mask.masks_from_step = kVelocityEditorOpens;
	};
	constexpr std::array kSongs{K::SYNTH, K::KIT, K::KIT_AFFECT_ENTIRE, K::MIDI};
	auto song_name = [](K k) {
		switch (k) {
		case K::SYNTH:
			return "synth";
		case K::KIT:
			return "kit";
		case K::KIT_AFFECT_ENTIRE:
			return "kit_affect_entire";
		case K::MIDI:
			return "midi";
		case K::CV:
			return "cv";
		}
		return "";
	};

	for (const K k : kSongs) {
		const Rows r = rows_of(k);
		const std::string n = song_name(k);
		const auto zoom_out = [](Steps& s) -> Steps& {
			return s.hold(ButtonId::XEnc).turn(EncoderRole::Horizontal, -1).release(ButtonId::XEnc);
		};

		// The menu's note editor over the clip view, as `n01-note-edit-note` plays it: SYNTH, KIT, MIDI and CV pick
		// velocity, probability, iterance and fill; the pad's release leaves the editor on the remembered note.
		add("note_editor_velocity " + n, G::NOTE_EDITOR, k,
		    select(Steps{}.down(5, r.r1))
		        .turn(EncoderRole::Select, 2)
		        .turn(EncoderRole::Select, -3)
		        .up(5, r.r1)
		        .tap(ButtonId::Back));
		add("note_editor_probability " + n, G::NOTE_EDITOR, k,
		    select(Steps{}.down(5, r.r1))
		        .tap(ButtonId::Kit)
		        .turn(EncoderRole::Select, 2)
		        .turn(EncoderRole::Select, 3)
		        .up(5, r.r1)
		        .tap(ButtonId::Back));
		{
			Steps s = select(Steps{}.down(5, r.r1)).tap(ButtonId::Midi).turn(EncoderRole::Select, 3);
			for (int i = 0; i < 5; ++i) {
				s.turn(EncoderRole::Select, 10);
			}
			for (int i = 0; i < 6; ++i) {
				s.turn(EncoderRole::Select, -10);
			}
			add("note_editor_iterance " + n, G::NOTE_EDITOR, k, s.up(5, r.r1).tap(ButtonId::Back));
		}
		{
			Steps s = select(Steps{}.down(5, r.r1)).tap(ButtonId::Midi);
			for (int i = 0; i < 5; ++i) {
				s.turn(EncoderRole::Select, 10);
			}
			add("note_editor_iterance_custom " + n, G::NOTE_EDITOR, k,
			    select(s).turn(EncoderRole::Select, 1).tap(ButtonId::Back).up(5, r.r1).tap(ButtonId::Back));
		}
		add("note_editor_fill " + n, G::NOTE_EDITOR, k,
		    select(Steps{}.down(5, r.r1))
		        .tap(ButtonId::Cv)
		        .turn(EncoderRole::Select, 1)
		        .turn(EncoderRole::Select, 1)
		        .up(5, r.r1)
		        .tap(ButtonId::Back));
		add("note_editor_remembered " + n, G::NOTE_EDITOR, k,
		    select(Steps{}.down(5, r.r1))
		        .turn(EncoderRole::Select, 2)
		        .up(5, r.r1)
		        .turn(EncoderRole::Select, 2)
		        .tap(ButtonId::Back));
		add("note_editor_two_notes " + n, G::NOTE_EDITOR, k,
		    select(Steps{}.down(12, r.r1).down(5, r.r1))
		        .turn(EncoderRole::Select, 2)
		        .up(12, r.r1)
		        .up(5, r.r1)
		        .turn(EncoderRole::Select, -1)
		        .tap(ButtonId::Back));
		{
			Steps s;
			add("note_editor_blurred " + n, G::NOTE_EDITOR, k,
			    select(zoom_out(s).down(1, r.r0)).turn(EncoderRole::Select, 2).up(1, r.r0).tap(ButtonId::Back));
		}
		{
			// A blurred square holding its row's last notes: a note placed beside the third row's one note, zoomed out
			// so the two share a square. Two Select turns on it held (the second edits their probability), then their
			// velocity turned in the note editor.
			Steps s;
			add("note_editor_blurred_last_notes " + n, G::NOTE_EDITOR, k,
			    select(
			        zoom_out(s.pad(8, r.r2)).down(4, r.r2).turn(EncoderRole::Select, -1).turn(EncoderRole::Select, -1))
			        .turn(EncoderRole::Select, 2)
			        .up(4, r.r2)
			        .tap(ButtonId::Back));
		}

		// The note editor on two held pads: the second row's note given a tail first (held past the hold time, a pad
		// to its right pressed), then a pad on that tail and the third row's note left of it. The tail's note starts
		// first, so its velocity is the one the editor shows.
		add("note_editor_tail_leftmost " + n, G::NOTE_EDITOR, k,
		    select(Steps{}.down(5, r.r1).wait(300).down(11, r.r1).up(11, r.r1).up(5, r.r1).down(10, r.r1).down(9, r.r2))
		        .up(9, r.r2)
		        .up(10, r.r1)
		        .tap(ButtonId::Back));

		// The menu's note-row editor, as `n01-note-edit-row` plays it, and the selected row's blink there.
		add("row_editor_direction " + n, G::ROW_EDITOR, k,
		    select(Steps{}.down(kAudition, r.r0))
		        .turn(EncoderRole::Select, 1)
		        .turn(EncoderRole::Select, 1)
		        .up(kAudition, r.r0)
		        .tap(ButtonId::Back));
		add("row_editor_probability " + n, G::ROW_EDITOR, k,
		    select(Steps{}.down(kAudition, r.r0))
		        .tap(ButtonId::Kit)
		        .turn(EncoderRole::Select, 2)
		        .up(kAudition, r.r0)
		        .turn(EncoderRole::Select, 1)
		        .tap(ButtonId::Back));
		{
			Steps s = select(Steps{}.down(kAudition, r.r0)).tap(ButtonId::Midi).turn(EncoderRole::Select, 3);
			for (int i = 0; i < 5; ++i) {
				s.turn(EncoderRole::Select, 10);
			}
			add("row_editor_iterance " + n, G::ROW_EDITOR, k,
			    select(s).turn(EncoderRole::Select, 1).tap(ButtonId::Back).up(kAudition, r.r0).tap(ButtonId::Back));
		}
		add("row_editor_fill " + n, G::ROW_EDITOR, k,
		    select(Steps{}.down(kAudition, r.r0))
		        .tap(ButtonId::Cv)
		        .turn(EncoderRole::Select, 1)
		        .up(kAudition, r.r0)
		        .tap(ButtonId::Back));
		add("row_editor_second_row " + n, G::ROW_EDITOR, k,
		    select(Steps{}.down(kAudition, r.r0))
		        .tap(ButtonId::Kit)
		        .turn(EncoderRole::Select, 2)
		        .up(kAudition, r.r0)
		        .down(kAudition, r.r2)
		        .turn(EncoderRole::Select, 1)
		        .up(kAudition, r.r2)
		        .tap(ButtonId::Back));
		add("row_editor_blink " + n, G::AUDITIONS, k,
		    select(Steps{}.down(kAudition, r.r1))
		        .wait(100)
		        .up(kAudition, r.r1)
		        .wait(190)
		        .turn(EncoderRole::Select, 1)
		        .wait(190)
		        .turn(EncoderRole::Select, -1)
		        .wait(190)
		        .tap(ButtonId::Back)
		        .wait(190));

		// The velocity-editor entry and CLIP, as `n01-note-edit-entry` plays them.
		add("entry_velocity_shortcut " + n, G::ENTRY, k,
		    Steps{}
		        .down(kAudition, r.r1)
		        .pad(kShortcutX, kShortcutY)
		        .up(kAudition, r.r1)
		        .tap(ButtonId::Clip)
		        .tap(ButtonId::Clip));
		if (k == K::KIT_AFFECT_ENTIRE) {
			mask_velocity_screen(k);
		}
		add("entry_clip " + n, G::ENTRY, k, Steps{}.tap(ButtonId::Clip).tap(ButtonId::Clip).tap(ButtonId::Clip));

		// The press buffer: a press that places a note and one that removes it, a tap that deletes on release, the
		// hold time, a second press on the row for a tail, a blurred square, and presses ended by a scroll.
		add("press_place_remove " + n, G::EDIT_PADS, k, Steps{}.pad(7, r.r0).pad(7, r.r0));
		add("press_delete_on_release " + n, G::EDIT_PADS, k, Steps{}.pad(2, r.r0).pad(5, r.r1));
		add("press_hold_time " + n, G::EDIT_PADS, k,
		    Steps{}.down(2, r.r0).wait(600).up(2, r.r0).down(7, r.r2).wait(600).up(7, r.r2));
		add("press_tail " + n, G::EDIT_PADS, k,
		    Steps{}.down(5, r.r1).down(9, r.r1).up(9, r.r1).up(5, r.r1).down(9, r.r2).down(13, r.r2).up(9, r.r2).up(
		        13, r.r2));
		{
			Steps s;
			add("press_blurred " + n, G::EDIT_PADS, k,
			    zoom_out(s).pad(1, r.r0).down(1, r.r0).wait(600).up(1, r.r0).pad(4, r.r1).pad(6, r.r2));
		}
		add("press_two_rows " + n, G::EDIT_PADS, k, Steps{}.down(2, r.r0).down(9, r.r2).up(2, r.r0).up(9, r.r2));
		add("press_horizontal " + n, G::EDIT_PADS, k,
		    Steps{}.down(5, r.r1).turn(EncoderRole::Horizontal, 1).turn(EncoderRole::Horizontal, -2).up(5, r.r1));
		add("press_nudge " + n, G::EDIT_PADS, k,
		    Steps{}
		        .down(5, r.r1)
		        .hold(ButtonId::XEnc)
		        .turn(EncoderRole::Horizontal, 1)
		        .release(ButtonId::XEnc)
		        .up(5, r.r1));
		add("press_vertical " + n, G::EDIT_PADS, k,
		    Steps{}
		        .down(9, r.r2)
		        .turn(EncoderRole::Vertical, 1)
		        .up(9, r.r2)
		        .down(2, r.r0)
		        .turn(EncoderRole::Vertical, -1)
		        .up(2, r.r0));
		add("press_new_then_scroll " + n, G::EDIT_PADS, k,
		    Steps{}
		        .down(7, r.r0)
		        .turn(EncoderRole::Vertical, 1)
		        .up(7, r.r0)
		        .down(7, r.r1)
		        .turn(EncoderRole::Horizontal, 1)
		        .up(7, r.r1));
		add("press_select_turn " + n, G::EDIT_PADS, k,
		    Steps{}.down(5, r.r1).turn(EncoderRole::Select, 1).turn(EncoderRole::Select, 1).up(5, r.r1));
		add("press_shift_vertical " + n, G::EDIT_PADS, k,
		    Steps{}
		        .down(9, r.r2)
		        .hold(ButtonId::Shift)
		        .turn(EncoderRole::Vertical, 1)
		        .release(ButtonId::Shift)
		        .up(9, r.r2));

		// Auditions: hold, release, a silent one with an encoder button held, two rows, an empty row.
		add("audition_hold " + n, G::AUDITIONS, k, Steps{}.down(kAudition, r.r0).wait(400).up(kAudition, r.r0));
		add("audition_two_rows " + n, G::AUDITIONS, k,
		    Steps{}.down(kAudition, r.r0).down(kAudition, r.r2).up(kAudition, r.r0).up(kAudition, r.r2));
		add("audition_silent " + n, G::AUDITIONS, k,
		    Steps{}
		        .hold(ButtonId::YEnc)
		        .down(kAudition, r.r1)
		        .release(ButtonId::YEnc)
		        .up(kAudition, r.r1)
		        .hold(ButtonId::Shift)
		        .down(kAudition, r.r2)
		        .up(kAudition, r.r2)
		        .release(ButtonId::Shift));
		add("audition_empty_row " + n, G::AUDITIONS, k, Steps{}.down(kAudition, r.empty).up(kAudition, r.empty));
		add("audition_with_note " + n, G::AUDITIONS, k,
		    Steps{}.down(kAudition, r.r1).pad(7, r.r1).down(5, r.r1).up(kAudition, r.r1).up(5, r.r1));

		// The held-audition row edits: length, rotate, the 250 ms guard between them, Euclidean, note repeat, the
		// mute pad, and a kit row dragged.
		add("row_length " + n, G::ROW_EDITS, k,
		    Steps{}
		        .down(kAudition, r.r0)
		        .turn(EncoderRole::Horizontal, -1)
		        .turn(EncoderRole::Horizontal, -1)
		        .turn(EncoderRole::Horizontal, 1)
		        .up(kAudition, r.r0));
		add("row_rotate " + n, G::ROW_EDITS, k,
		    Steps{}
		        .down(kAudition, r.r0)
		        .hold(ButtonId::XEnc)
		        .turn(EncoderRole::Horizontal, 1)
		        .turn(EncoderRole::Horizontal, 2)
		        .release(ButtonId::XEnc)
		        .up(kAudition, r.r0));
		add("row_rotate_then_length " + n, G::ROW_EDITS, k,
		    Steps{}
		        .down(kAudition, r.r0)
		        .hold(ButtonId::XEnc)
		        .turn(EncoderRole::Horizontal, 1)
		        .release(ButtonId::XEnc)
		        .turn(EncoderRole::Horizontal, -1)
		        .wait(300)
		        .turn(EncoderRole::Horizontal, -1)
		        .up(kAudition, r.r0));
		add("row_euclidean " + n, G::ROW_EDITS, k,
		    Steps{}
		        .down(kAudition, r.r2)
		        .hold(ButtonId::YEnc)
		        .turn(EncoderRole::Vertical, 1)
		        .turn(EncoderRole::Vertical, 2)
		        .turn(EncoderRole::Vertical, -1)
		        .release(ButtonId::YEnc)
		        .up(kAudition, r.r2));
		add("row_note_repeat " + n, G::ROW_EDITS, k,
		    Steps{}
		        .down(5, r.r1)
		        .hold(ButtonId::YEnc)
		        .turn(EncoderRole::Vertical, 1)
		        .turn(EncoderRole::Vertical, 1)
		        .release(ButtonId::YEnc)
		        .up(5, r.r1));
		add("row_mute " + n, G::ROW_EDITS, k, Steps{}.pad(kMute, r.r0).pad(kMute, r.empty).pad(kMute, r.r0));
		add("row_drag " + n, G::ROW_EDITS, k,
		    Steps{}
		        .down(kAudition, r.r0)
		        .down(kMute, r.r0)
		        .turn(EncoderRole::Vertical, 1)
		        .turn(EncoderRole::Vertical, 1)
		        .up(kMute, r.r0)
		        .up(kAudition, r.r0));

		// The automation view's note editor, entered through the velocity shortcut: a pad, a ramp, a velocity turn
		// and the encoders with an audition held.
		const auto into_velocity = [&](Steps s) {
			return s.down(kAudition, r.r1).pad(kShortcutX, kShortcutY).up(kAudition, r.r1);
		};
		add("automation_note_pad " + n, G::AUTOMATION_NOTES, k,
		    into_velocity(Steps{}).pad(5, 4).pad(12, 6).pad(5, 2).tap(ButtonId::Clip));
		mask_velocity_screen(k);
		add("automation_note_ramp " + n, G::AUTOMATION_NOTES, k,
		    into_velocity(Steps{}).down(5, 2).down(12, 6).up(12, 6).up(5, 2).tap(ButtonId::Clip));
		mask_velocity_screen(k);
		mask_fold_edits(k);
		// A tap on the pad holding a note's own velocity: the note goes on the release, as an edit pad's tap does.
		add("automation_note_velocity_tap " + n, G::AUTOMATION_NOTES, k,
		    into_velocity(Steps{}).down(5, 4).up(5, 4).tap(ButtonId::Clip));
		mask_velocity_screen(k);
		mask_fold_edits(k);
		// A note held at its own velocity's pad, Horizontal turned before and after a second press on the row (the
		// velocity's fine tune, `adjustVelocity`), then the gold knobs (the params') turned.
		add("automation_note_velocity_turn " + n, G::AUTOMATION_NOTES, k,
		    into_velocity(Steps{})
		        .down(5, 4)
		        .turn(EncoderRole::Horizontal, 2)
		        .down(12, 6)
		        .turn(EncoderRole::Horizontal, -1)
		        .up(12, 6)
		        .up(5, 4)
		        .turn(EncoderRole::GoldUpper, 2)
		        .turn(EncoderRole::GoldLower, -1)
		        .tap(ButtonId::Clip));
		mask_velocity_screen(k);
		{
			diff::Mask& mask = out.back().c.mask;
			mask.model_d_row = kVelocityRampRow;
			mask.model_when = kLegacyRampEnd;
			if (k != K::KIT_AFFECT_ENTIRE) {
				// The two notes' columns: the velocity editor's bars, and the clip view's velocity shading.
				for (size_t y = 0; y < diff::Mask::kRows; ++y) {
					mask.mask_pad(5, y, kVelocityRampRow);
					mask.mask_pad(12, y, kVelocityRampRow);
				}
				mask.pads_when = kLegacyRampEnd;
			}
			else {
				mask_fold_edits(k);
			}
		}
		add("automation_note_audition_encoders " + n, G::AUTOMATION_NOTES, k,
		    into_velocity(Steps{})
		        .down(kAudition, r.r2)
		        .turn(EncoderRole::Horizontal, -1)
		        .hold(ButtonId::YEnc)
		        .turn(EncoderRole::Vertical, 1)
		        .release(ButtonId::YEnc)
		        .up(kAudition, r.r2)
		        .turn(EncoderRole::Vertical, 1)
		        .tap(ButtonId::Clip));
		if (k == K::KIT_AFFECT_ENTIRE) {
			mask_velocity_screen(k);
		}
	}

	// Pads held across a root switch, as `n01-note-edit-holds` plays them: the sound menu over the automation param
	// editor with a pad held, an edit pad held through the velocity shortcut, an audition held through it and CLIP.
	add("holds_menu_over_param", G::HOLDS, K::SYNTH,
	    select(Steps{}.tap(ButtonId::Clip).pad(kLpfX, kLpfY))
	        .down(5, 3)
	        .turn(EncoderRole::Select, 2)
	        .turn(EncoderRole::Horizontal, 1)
	        .up(5, 3)
	        .turn(EncoderRole::Select, 2)
	        .tap(ButtonId::Back)
	        .tap(ButtonId::Clip));
	add("holds_edit_through_shortcut", G::HOLDS, K::SYNTH,
	    Steps{}
	        .down(5, 3)
	        .down(kAudition, 3)
	        .pad(kShortcutX, kShortcutY)
	        .up(5, 3)
	        .up(kAudition, 3)
	        .tap(ButtonId::Clip));
	add("holds_audition_through_clip", G::HOLDS, K::SYNTH,
	    Steps{}.down(kAudition, 3).pad(kShortcutX, kShortcutY).tap(ButtonId::Clip).up(kAudition, 3));
	add("holds_audition_through_clip kit", G::HOLDS, K::KIT,
	    Steps{}.down(kAudition, 1).pad(kShortcutX, kShortcutY).tap(ButtonId::Clip).up(kAudition, 1));

	// Another drum selected under the automation view's param editor and on its overview, by an audition pad (one of
	// them held while its shortcut picks the param) and by a mute pad, with affect-entire off and on: with it off the
	// selection goes back to the overview inside the drum change.
	for (const K k : {K::KIT, K::KIT_AFFECT_ENTIRE}) {
		const std::string n = k == K::KIT ? "kit" : "kit_affect_entire";
		add("drum_change_param_audition " + n, G::AUTOMATION_NOTES, k,
		    Steps{}
		        .pad(kAudition, 0)
		        .pad(kLpfX, kLpfY)
		        .pad(kAudition, 2)
		        .pad(kLpfX, kLpfY)
		        .down(kAudition, 1)
		        .pad(kLpfX, kLpfY)
		        .up(kAudition, 1)
		        .tap(ButtonId::Clip),
		    S::AUTOMATION);
		add("drum_change_param_mute " + n, G::AUTOMATION_NOTES, k,
		    Steps{}
		        .pad(kAudition, 0)
		        .pad(kLpfX, kLpfY)
		        .pad(kMute, 2)
		        .pad(kMute, 2)
		        .pad(kLpfX, kLpfY)
		        .pad(kMute, 0)
		        .pad(kMute, 0)
		        .tap(ButtonId::Clip),
		    S::AUTOMATION);
		add("drum_change_overview_mute " + n, G::AUTOMATION_NOTES, k,
		    Steps{}.pad(kAudition, 0).pad(kMute, 1).pad(kMute, 1).pad(kAudition, 2).tap(ButtonId::Clip), S::AUTOMATION);
	}

	// CLIP between the two views, each way, the automation view resuming as it was left: on a param (the shortcut
	// pad on its overview), in its note editor (the velocity shortcut), and the velocity shortcut taken from the clip
	// view while the automation view was last left on a param, which drops the param for the note editor.
	for (const K k : {K::SYNTH, K::KIT}) {
		const std::string n = k == K::KIT ? "kit" : "synth";
		const Rows r = rows_of(k);
		add("clip_resume_param " + n, G::ENTRY, k,
		    Steps{}.pad(kLpfX, kLpfY).tap(ButtonId::Clip).tap(ButtonId::Clip).tap(ButtonId::Clip), S::AUTOMATION);
		add("clip_resume_note_editor " + n, G::ENTRY, k,
		    Steps{}
		        .down(kAudition, r.r1)
		        .pad(kShortcutX, kShortcutY)
		        .up(kAudition, r.r1)
		        .tap(ButtonId::Clip)
		        .tap(ButtonId::Clip)
		        .tap(ButtonId::Clip),
		    S::AUTOMATION);
		add("velocity_shortcut_over_left_param " + n, G::ENTRY, k,
		    Steps{}
		        .pad(kLpfX, kLpfY)
		        .tap(ButtonId::Clip)
		        .down(kAudition, r.r1)
		        .pad(kShortcutX, kShortcutY)
		        .up(kAudition, r.r1)
		        .tap(ButtonId::Clip)
		        .tap(ButtonId::Clip),
		    S::AUTOMATION);
	}

	// Into each clip kind and out again, from the session's rows and grid and from the arranger: the store rows are
	// recorded at every frame (what a clip's transition frame is compared with), the animations run out across the
	// waits.
	for (const K k : {K::SYNTH, K::KIT, K::MIDI}) {
		for (const O o : {O::INSTRUMENT_CLIP, O::KEYBOARD, O::AUTOMATION}) {
			const std::string n = std::format("{} {}", song_name(k),
			                                  o == O::KEYBOARD     ? "keyboard"
			                                  : o == O::AUTOMATION ? "automation"
			                                                       : "clip");
			auto transition = [&](std::string name, S start, Steps steps) {
				out.push_back({.c = {.name = std::move(name), .steps = std::move(steps.s)},
				               .group = G::TRANSITIONS,
				               .song = k,
				               .start = start,
				               .opens_in = o});
			};
			transition("transition_rows " + n, S::SESSION_ROWS, back(Steps{}.pad(3, 6).idle(600)));
			transition("transition_grid " + n, S::SESSION_GRID, back(Steps{}.pad(17, 6).pad(0, 7).idle(600)));
			transition("transition_arranger " + n, S::ARRANGER, back(Steps{}.pad(4, 0).idle(600)));
		}
	}
	// The audio clip (its sample attached) from the session's rows and grid and from the arranger.
	for (const S s : {S::SESSION_ROWS, S::SESSION_GRID, S::ARRANGER_AUDIO}) {
		const char* const name = s == S::SESSION_ROWS   ? "transition_rows audio"
		                         : s == S::SESSION_GRID ? "transition_grid audio"
		                                                : "transition_arranger audio";
		Steps steps = s == S::SESSION_ROWS   ? Steps{}.pad(3, 7)
		              : s == S::SESSION_GRID ? Steps{}.pad(17, 6).pad(1, 7)
		                                     : Steps{}.pad(4, 0);
		out.push_back({.c = {.name = name, .steps = back(steps.idle(600)).s},
		               .group = G::TRANSITIONS,
		               .song = K::SYNTH,
		               .start = s});
	}

	// The audio clip opening in the automation view, from the grid: the automation view's pads drawn into the store
	// and every explode frame, the first included, drawn from it.
	out.push_back(
	    {.c = {.name = "qn7_grid_audio_on_automation", .steps = back(Steps{}.pad(17, 6).pad(1, 7).idle(600)).s},
		 .group = G::TRANSITIONS,
		 .song = K::SYNTH,
		 .start = S::SESSION_GRID,
		 .prepare = audio_on_automation});

	// An empty pitch's note-row editor opened, each leaf read, and left with BACK. The editor's entry makes the pitch's
	// row, as main's does; the digest's row count shows the reads make no other.
	add("qn2_empty_pitch_row_editor", G::QN, K::SYNTH,
	    select(Steps{}.down(kAudition, 7))
	        .tap(ButtonId::Kit)
	        .tap(ButtonId::Midi)
	        .tap(ButtonId::Cv)
	        .tap(ButtonId::Synth)
	        .up(kAudition, 7)
	        .tap(ButtonId::Back));
	// The sound menu over the automation param editor, a held note's velocity turned through the menu's shortcut
	// (legacy shows no disagreement here, nor with the audition let go first). It pins that the one owner answers as
	// legacy's two questions did.
	out.push_back({.c = {.name = "qn3_menu_over_param_velocity",
	                     .steps = select(Steps{}.tap(ButtonId::Clip).pad(kLpfX, kLpfY))
	                                  .down(kAudition, 3)
	                                  .pad(kShortcutX, kShortcutY)
	                                  .down(5, 3)
	                                  .turn(EncoderRole::Select, 2)
	                                  .turn(EncoderRole::Horizontal, 1)
	                                  .up(5, 3)
	                                  .up(kAudition, 3)
	                                  .tap(ButtonId::Back)
	                                  .tap(ButtonId::Clip)
	                                  .s},
	               .group = G::QN,
	               .song = K::SYNTH});
	// What the selection carries into the next song. Row 3 auditioned and let go selects it; the song
	// is taken down for a fresh one; the digest's `sel` says which row the new song starts with selected.
	out.push_back(
	    {.c = {.name = "qn6_selection_into_next_song", .steps = Steps{}.pad(kAudition, 3).swap_song().idle(200).s},
		 .group = G::QN,
		 .song = K::SYNTH,
		 .pending = true});
	// The automation view's "menu view": SHIFT + the LPF shortcut opens its page, then CLIP on it, so the sound menu
	// lies over the automation view's LPF editor and its grid pads are the view's. A param pad held while the audition
	// ends: legacy asks whether the automation view is the current UI (it is not; the menu is), and removes the popup.
	out.push_back({.c = {.name = "menu_view_audition_ends_over_held_pad",
	                     .steps = Steps{}
	                                  .hold(ButtonId::Shift)
	                                  .pad(kLpfX, kLpfY)
	                                  .release(ButtonId::Shift)
	                                  .tap(ButtonId::Clip)
	                                  .down(kAudition, 3)
	                                  .down(5, 3)
	                                  .up(kAudition, 3)
	                                  .up(5, 3)
	                                  .tap(ButtonId::Back)
	                                  .s},
	               .group = G::AUTOMATION_NOTES,
	               .song = K::SYNTH});
	// The tempo encoder's quantize over an audition, the velocity shortcut into the automation view, and the
	// audition released there.
	out.push_back({.c = {.name = "qn4_quantize_audition_released_in_automation",
	                     .steps = Steps{}
	                                  .down(kAudition, 3)
	                                  .turn(EncoderRole::Tempo, 1)
	                                  .pad(kShortcutX, kShortcutY)
	                                  .up(kAudition, 3)
	                                  .tap(ButtonId::Clip)
	                                  .s},
	               .group = G::QN,
	               .song = K::SYNTH,
	               .prepare = quantize_on});
	return out;
}

/// @brief A seeded walk over the clip view's note editing: edit and audition pads, the mute column, the three
///        encoders with and without Y held, SELECT, BACK, CLIP (into the automation view and back), SHIFT, AFFECT
///        ENTIRE and PLAY, and waits past the hold time. Zoom is left out: the walks were frozen without it, and the
///        zoomed-out squares have their own cases. Every pad and button pressed is let go later in the walk or at its
///        end.
std::vector<diff::Step> walk(uint32_t seed, size_t length, const Rows& rows) {
	uint32_t state = seed * 2654435761u + 1;
	auto next = [&](uint32_t n) {
		state = state * 1664525u + 1013904223u;
		return (state >> 8) % n;
	};
	constexpr std::array kButtons{ButtonId::Shift, ButtonId::YEnc, ButtonId::SelectEnc,   ButtonId::Back,
	                              ButtonId::Clip,  ButtonId::Play, ButtonId::AffectEntire};
	constexpr std::array kEncoders{EncoderRole::Select, EncoderRole::Horizontal, EncoderRole::Vertical,
	                               EncoderRole::GoldUpper};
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
			out.push_back(diff::Step::turn(role, static_cast<int8_t>(next(2) == 0 ? -size : size)));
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

/// @brief The seeded walks: seeds 1-8, 200 steps each, on the synth (odd seeds) and the kit (even seeds).
std::vector<LedgerCase> walks() {
	std::vector<LedgerCase> out;
	for (uint32_t seed = 1; seed <= 8; ++seed) {
		const ne::SongKind song = seed % 2 == 1 ? ne::SongKind::SYNTH : ne::SongKind::KIT;
		out.push_back({.c = {.name = std::format("walk {} {}", seed, seed % 2 == 1 ? "synth" : "kit"),
		                     .steps = walk(seed, 200, rows_of(song))},
		               .group = Group::WALK,
		               .song = song});
		diff::Mask& mask = out.back().c.mask;
		switch (seed) {
		case 1:
			// SHIFT pressed in the sound menu over the param editor: `main` draws its shortcut overlay there.
			for (size_t x = 0; x < static_cast<size_t>(kDisplayWidth); ++x) {
				for (size_t y = 0; y < diff::Mask::kRows; ++y) {
					mask.mask_pad(x, y, kMenuShortcutOverlayRow);
				}
			}
			mask.pads_when = kMenuOverParamEditor;
			mask.masks_from_step = kShortcutOverlayFrom;
			mask.masks_until_step = kShortcutOverlayUntil;
			break;
		case 2:
			// The third press during the range writes one node, as `main` does, where legacy wrote the column.
			for (const uint8_t x : kThirdPressColumns) {
				for (size_t y = 0; y < diff::Mask::kRows; ++y) {
					mask.mask_pad(x, y, kRangeThirdPressRow);
				}
			}
			mask.pads_when = kParamEditor;
			mask.masks_from_step = kThirdPressStep;
			[[fallthrough]];
		case 5:
		case 6:
			// Two pads held in the param editor: `main` shows both ends' values.
			mask.oled_d_row = kTwoPadValuesRow;
			mask.oled_when = kParamPadsHeld;
			mask.oled_latch_presses = kTwoPadPresses;
			break;
		case 4:
			// AFFECT ENTIRE under the kit's FX menu over the overview: `main` redraws no sidebar.
			mask.mask_pad(kAudition, 0, kAffectEntireSidebarRow);
			mask.pads_when = kMenuOverOverview;
			break;
		default:
			break;
		}
		// A param editor pad pressed with the song stopped: `main` shows the press's value, held and after.
		if (seed == 5) {
			mask.value_line_d_row = kStoppedPressValueRow;
			mask.value_line_steps = kWalk5PressValueSteps;
		}
		if (seed == 6) {
			mask.value_line_d_row = kStoppedPressValueRow;
			mask.value_line_steps = kWalk6PressValueSteps;
		}
		if (seed == 8) {
			mask.value_line_d_row = kStoppedPressValueRow;
			mask.value_line_steps = kWalk8PressValueSteps;
		}
		if (seed == 6 || seed == 8) {
			// A menu opened over the clip view after notices were raised there: legacy's capture drew the queued ones
			// into it.
			mask.oled_area_d_row = kLateNoticeRow;
			mask.oled_areas = kLateNoticeAreas;
			mask.oled_area_when = kMenuOverClipView;
		}
		if (seed == 7) {
			mask.oled_area_d_row = kRootPopupOverMenuRow;
			mask.oled_areas = kPopupBoxArea;
			mask.oled_area_when = kMenuOverClipView;
			mask.oled_area_steps = kWalk7ScrollPopupSteps;
			mask.popups_d_row = kRootPopupOverMenuRow;
			mask.masks_from_step = kWalk7MenuClosed;
			mask.masks_until_step = kWalk7MenuClosed + 1;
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

/// @brief Where legacy's frozen frames are (`tests/golden/README.md`).
std::filesystem::path oracle_dir() {
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "note_edit_oracle";
}

/// @brief The frozen frames for @p name, or none when there is no such file or it does not decode.
std::optional<std::vector<diff::Frame>> frozen(std::string_view name) {
	const std::optional<std::string> text = diff::read_file(oracle_dir() / diff::frozen_file_name(name));
	return text ? diff::frozen_decode(*text) : std::nullopt;
}

/// @brief Set @p rig up for @p lc's run.
void configure(ne::Rig& rig, const LedgerCase& lc, bool playing) {
	rig.kind = lc.song;
	rig.start = lc.start;
	rig.opens_in = lc.opens_in;
	rig.prepare = lc.prepare;
	rig.playing = playing;
	rig.record_store = lc.group == Group::TRANSITIONS;
	rig.flash_cursor = FLASH_CURSOR_OFF;
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize, default_quantize());
}

} // namespace

/// @brief The differences from the frozen frames the runs show for a named reason, each passed over as it is met.
constexpr auto kNamed = std::to_array<diff::NamedDifference>({
    // The pads show the shell's clip transition from its start, as the board's do: legacy's side re-renders the session
    // beneath its pad animation.
    {.run = "qn7_grid_audio_on_automation (playing)", .step = 6, .field = "pads", .lingers = true},
    {.run = "qn7_grid_audio_on_automation (stopped)", .step = 6, .field = "pads", .lingers = true},
    {.run = "transition_arranger kit automation (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_arranger kit automation (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_arranger kit clip (playing)", .step = 5, .field = "pads", .lingers = true},
    {.run = "transition_arranger kit clip (stopped)", .step = 5, .field = "pads", .lingers = true},
    {.run = "transition_arranger midi automation (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_arranger midi automation (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_arranger midi clip (playing)", .step = 5, .field = "pads", .lingers = true},
    {.run = "transition_arranger midi clip (stopped)", .step = 5, .field = "pads", .lingers = true},
    {.run = "transition_arranger synth automation (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_arranger synth automation (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_arranger synth clip (playing)", .step = 5, .field = "pads", .lingers = true},
    {.run = "transition_arranger synth clip (stopped)", .step = 5, .field = "pads", .lingers = true},
    {.run = "transition_grid kit automation (playing)", .step = 6, .field = "pads", .lingers = true},
    {.run = "transition_grid kit automation (stopped)", .step = 6, .field = "pads", .lingers = true},
    {.run = "transition_grid midi automation (playing)", .step = 6, .field = "pads", .lingers = true},
    {.run = "transition_grid midi automation (stopped)", .step = 6, .field = "pads", .lingers = true},
    {.run = "transition_grid synth automation (playing)", .step = 6, .field = "pads", .lingers = true},
    {.run = "transition_grid synth automation (stopped)", .step = 6, .field = "pads", .lingers = true},
    {.run = "transition_arranger midi keyboard (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_arranger midi keyboard (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_arranger synth keyboard (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_arranger synth keyboard (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_rows kit automation (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_rows kit automation (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_rows midi automation (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_rows midi automation (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_rows synth automation (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_rows synth automation (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid audio (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid audio (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid kit clip (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid kit clip (playing)", .step = 7, .field = "pads", .lingers = true},
    {.run = "transition_grid kit clip (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid kit clip (stopped)", .step = 7, .field = "pads", .lingers = true},
    {.run = "transition_grid kit keyboard (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid kit keyboard (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid midi clip (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid midi clip (playing)", .step = 7, .field = "pads", .lingers = true},
    {.run = "transition_grid midi clip (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid midi clip (stopped)", .step = 7, .field = "pads", .lingers = true},
    {.run = "transition_grid midi keyboard (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid midi keyboard (playing)", .step = 6, .field = "pads", .lingers = true},
    {.run = "transition_grid midi keyboard (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid midi keyboard (stopped)", .step = 6, .field = "pads", .lingers = true},
    {.run = "transition_grid synth clip (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid synth clip (playing)", .step = 7, .field = "pads", .lingers = true},
    {.run = "transition_grid synth clip (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid synth clip (stopped)", .step = 7, .field = "pads", .lingers = true},
    {.run = "transition_grid synth keyboard (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid synth keyboard (playing)", .step = 6, .field = "pads", .lingers = true},
    {.run = "transition_grid synth keyboard (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid synth keyboard (stopped)", .step = 6, .field = "pads", .lingers = true},
    {.run = "transition_rows audio (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows audio (playing)", .step = 5, .field = "pads", .lingers = true},
    {.run = "transition_rows audio (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows kit clip (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows kit clip (playing)", .step = 5, .field = "pads", .lingers = true},
    {.run = "transition_rows kit clip (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows kit clip (stopped)", .step = 5, .field = "pads", .lingers = true},
    {.run = "transition_rows kit keyboard (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows kit keyboard (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows midi clip (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows midi clip (playing)", .step = 5, .field = "pads", .lingers = true},
    {.run = "transition_rows midi clip (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows midi clip (stopped)", .step = 5, .field = "pads", .lingers = true},
    {.run = "transition_rows midi keyboard (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows midi keyboard (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows synth clip (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows synth clip (playing)", .step = 5, .field = "pads", .lingers = true},
    {.run = "transition_rows synth clip (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows synth clip (stopped)", .step = 5, .field = "pads", .lingers = true},
    {.run = "transition_rows synth keyboard (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows synth keyboard (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger kit automation (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger kit automation (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger kit clip (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger kit clip (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger kit keyboard (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger kit keyboard (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger midi automation (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger midi automation (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger midi clip (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger midi clip (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger midi keyboard (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger midi keyboard (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger synth automation (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger synth automation (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger synth clip (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger synth clip (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger synth keyboard (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger synth keyboard (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger audio (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_arranger audio (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_grid kit automation (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid kit automation (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid midi automation (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid midi automation (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid synth automation (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_grid synth automation (stopped)", .step = 4, .field = "pads", .lingers = true},
    {.run = "transition_rows kit automation (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows kit automation (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows midi automation (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows midi automation (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows synth automation (playing)", .step = 2, .field = "pads", .lingers = true},
    {.run = "transition_rows synth automation (stopped)", .step = 2, .field = "pads", .lingers = true},
    {.run = "qn7_grid_audio_on_automation (playing)", .step = 4, .field = "pads", .lingers = true},
    {.run = "qn7_grid_audio_on_automation (stopped)", .step = 4, .field = "pads", .lingers = true},
    // The transition store's rows: legacy's store also held what its zoom drew after an arrival and the frame its fade
    // ends on, where the digest reads the image the shell's transition moved, which nothing draws over.
    {.run = "qn7_grid_audio_on_automation (playing)", .step = 7, .field = "model", .lingers = true},
    {.run = "qn7_grid_audio_on_automation (stopped)", .step = 7, .field = "model", .lingers = true},
    {.run = "transition_arranger kit automation (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger kit automation (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger kit clip (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger kit clip (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger midi automation (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger midi automation (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger midi clip (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger midi clip (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger synth automation (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger synth automation (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger synth clip (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger synth clip (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_grid kit automation (playing)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid kit automation (stopped)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid midi automation (playing)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid midi automation (stopped)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid synth automation (playing)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid synth automation (stopped)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_arranger midi keyboard (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger midi keyboard (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger synth keyboard (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger synth keyboard (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows kit automation (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows kit automation (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows midi automation (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows midi automation (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows synth automation (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows synth automation (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "qn7_grid_audio_on_automation (playing)", .step = 5, .field = "model", .lingers = true},
    {.run = "qn7_grid_audio_on_automation (stopped)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_arranger audio (playing)", .step = 3, .field = "model", .lingers = true},
    {.run = "transition_arranger audio (stopped)", .step = 3, .field = "model", .lingers = true},
    {.run = "transition_arranger kit automation (playing)", .step = 3, .field = "model", .lingers = true},
    {.run = "transition_arranger kit automation (stopped)", .step = 3, .field = "model", .lingers = true},
    {.run = "transition_arranger kit clip (playing)", .step = 3, .field = "model", .lingers = true},
    {.run = "transition_arranger kit clip (stopped)", .step = 3, .field = "model", .lingers = true},
    {.run = "transition_arranger kit keyboard (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger kit keyboard (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_arranger midi automation (playing)", .step = 3, .field = "model", .lingers = true},
    {.run = "transition_arranger midi automation (stopped)", .step = 3, .field = "model", .lingers = true},
    {.run = "transition_arranger midi clip (playing)", .step = 3, .field = "model", .lingers = true},
    {.run = "transition_arranger midi clip (stopped)", .step = 3, .field = "model", .lingers = true},
    {.run = "transition_arranger synth automation (playing)", .step = 3, .field = "model", .lingers = true},
    {.run = "transition_arranger synth automation (stopped)", .step = 3, .field = "model", .lingers = true},
    {.run = "transition_arranger synth clip (playing)", .step = 3, .field = "model", .lingers = true},
    {.run = "transition_arranger synth clip (stopped)", .step = 3, .field = "model", .lingers = true},
    {.run = "transition_grid kit automation (playing)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_grid kit automation (stopped)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_grid kit clip (playing)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid kit clip (stopped)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid midi automation (playing)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_grid midi automation (stopped)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_grid midi clip (playing)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid midi clip (stopped)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid synth automation (playing)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_grid synth automation (stopped)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_grid synth clip (playing)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid synth clip (stopped)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid audio (playing)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_grid audio (stopped)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_grid kit clip (playing)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_grid kit clip (stopped)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_grid midi clip (playing)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_grid midi clip (stopped)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_grid synth clip (playing)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_grid synth clip (stopped)", .step = 5, .field = "model", .lingers = true},
    {.run = "transition_grid kit keyboard (playing)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid kit keyboard (stopped)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid midi keyboard (playing)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid midi keyboard (stopped)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid synth keyboard (playing)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_grid synth keyboard (stopped)", .step = 8, .field = "model", .lingers = true},
    {.run = "transition_rows audio (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows audio (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows kit clip (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows kit clip (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows midi clip (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows midi clip (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows synth clip (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows synth clip (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows kit keyboard (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows kit keyboard (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows midi keyboard (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows midi keyboard (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows synth keyboard (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "transition_rows synth keyboard (stopped)", .step = 6, .field = "model", .lingers = true},
    // The knob's banner over the note editor, which the frozen frames drew into the panel and kept over the cancel two
    // steps on: the frames compared here leave every banner out, as legacy's display kept it on its popup layer.
    {.run = "walk 3 synth (stopped)", .step = 79, .field = "oled", .lingers = true},
    {.run = "walk 3 synth (playing)", .step = 79, .field = "oled", .lingers = true},
    // The guest's popup legacy raised again as the guest closed, handing it to its own display: the shell keeps it
    // over the root instead, as main's one display keeps it.
    {.run = "walk 3 synth (stopped)", .step = 18, .field = "popups", .legacy = "popup Parameter not applicable"},
    {.run = "walk 3 synth (playing)", .step = 18, .field = "popups", .legacy = "popup Parameter not applicable"},
    // One popup slot, as main has: the frozen frames kept the shell's popup or banner over a cancel that took down
    // only legacy's own slot. It goes with the cancel here, as on main.
    {.run = "audition_with_note kit (stopped)", .step = 5, .field = "oled", .lingers = true},
    {.run = "audition_with_note kit (playing)", .step = 5, .field = "oled", .lingers = true},
    {.run = "audition_with_note synth (stopped)", .step = 5, .field = "oled", .lingers = true},
    {.run = "audition_with_note synth (playing)", .step = 5, .field = "oled", .lingers = true},
    // Two slots' consequences: the knob popup the frozen frames kept after a release's cancel (walk 3); the error popup
    // they kept after one, over which the SHIFT shortcut stacked a second menu that the exit then left open a press
    // longer (walk 7, whose next press then edits a note on one side only). With one slot the cancel takes the popup
    // down, and the shortcut moves within the one menu, as on main.
    {.run = "walk 3 synth (stopped)", .step = 84, .field = "oled", .lingers = true},
    {.run = "walk 3 synth (playing)", .step = 84, .field = "oled", .lingers = true},
    {.run = "walk 3 synth (stopped)", .step = 105, .field = "oled", .lingers = true},
    {.run = "walk 3 synth (playing)", .step = 105, .field = "oled", .lingers = true},
    {.run = "walk 3 synth (stopped)", .step = 192, .field = "oled", .lingers = true},
    {.run = "walk 3 synth (playing)", .step = 192, .field = "oled", .lingers = true},
    // The cancel legacy made with `OLED::removePopup()`, which the frozen frames could not record: the auditions'
    // end (a row's release, a held row scrolled off) takes the note popup down.
    {.run = "audition_empty_row kit (stopped)", .step = 2, .field = "popups", .scene = "cancel"},
    {.run = "audition_empty_row kit (playing)", .step = 2, .field = "popups", .scene = "cancel"},
    {.run = "audition_empty_row kit_affect_entire (stopped)", .step = 2, .field = "popups", .scene = "cancel"},
    {.run = "audition_empty_row kit_affect_entire (playing)", .step = 2, .field = "popups", .scene = "cancel"},
    {.run = "walk 4 kit (stopped)", .step = 16, .field = "popups", .scene = "cancel"},
    {.run = "walk 4 kit (playing)", .step = 87, .field = "popups", .scene = "cancel"},
    {.run = "walk 6 kit (stopped)", .step = 55, .field = "popups", .scene = "cancel"},
    {.run = "walk 6 kit (playing)", .step = 62, .field = "popups", .scene = "cancel"},
    {.run = "walk 8 kit (stopped)", .step = 31, .field = "popups", .scene = "cancel"},
    {.run = "walk 8 kit (playing)", .step = 31, .field = "popups", .scene = "cancel"},
    {.run = "walk 4 kit (stopped)", .step = 87, .field = "popups", .scene = "cancel"},
    {.run = "walk 6 kit (stopped)", .step = 62, .field = "popups", .scene = "cancel"},
    {.run = "walk 8 kit (stopped)", .step = 91, .field = "popups", .scene = "cancel"},
    {.run = "walk 8 kit (playing)", .step = 91, .field = "popups", .scene = "cancel"},
    {.run = "walk 8 kit (stopped)", .step = 94, .field = "popups", .scene = "cancel"},
    {.run = "walk 8 kit (playing)", .step = 94, .field = "popups", .scene = "cancel"},
    // A velocity turn's first detent edits only while the note's own popup is up, not under any popup as main's
    // `display->hasPopup()` read has it: here a knob's popup is up, so the detent shows the velocity.
    {.run = "walk 1 synth (stopped)", .step = 3, .field = "pads", .lasts = true},
    {.run = "walk 1 synth (playing)", .step = 3, .field = "pads", .lasts = true},
    {.run = "walk 6 kit (stopped)", .step = 102, .field = "pads", .lasts = true},
    {.run = "walk 6 kit (playing)", .step = 102, .field = "pads", .lasts = true},
    // A type change, a preset step and a new instrument are undo steps (TRACK_EDIT, 33) where legacy cleared the
    // history (P5-5 2b-ii-b): the history holds the steps before it and the change from there on.
    {.run = "note_editor_iterance_custom synth (stopped)",
	 .step = 13,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "row_editor_iterance synth (stopped)",
	 .step = 14,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "note_editor_iterance_custom kit (stopped)",
	 .step = 13,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "row_editor_iterance kit (stopped)",
	 .step = 14,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "note_editor_iterance_custom kit_affect_entire (stopped)",
	 .step = 13,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "row_editor_iterance kit_affect_entire (stopped)",
	 .step = 14,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "note_editor_iterance_custom midi (stopped)",
	 .step = 13,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "row_editor_iterance midi (stopped)",
	 .step = 14,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "walk 2 kit (stopped)",
	 .step = 40,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=4",
	 .steps_added = 4},
    {.run = "walk 4 kit (stopped)",
	 .step = 5,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "walk 6 kit (stopped)",
	 .step = 86,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=9",
	 .steps_added = 9},
    {.run = "walk 7 synth (stopped)",
	 .step = 78,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=5",
	 .steps_added = 5},
    {.run = "walk 8 kit (stopped)",
	 .step = 70,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "note_editor_iterance_custom synth (playing)",
	 .step = 13,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "row_editor_iterance synth (playing)",
	 .step = 14,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "note_editor_iterance_custom kit (playing)",
	 .step = 13,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "row_editor_iterance kit (playing)",
	 .step = 14,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "note_editor_iterance_custom kit_affect_entire (playing)",
	 .step = 13,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "row_editor_iterance kit_affect_entire (playing)",
	 .step = 14,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "note_editor_iterance_custom midi (playing)",
	 .step = 13,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "row_editor_iterance midi (playing)",
	 .step = 14,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "walk 2 kit (playing)",
	 .step = 40,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=4",
	 .steps_added = 4},
    {.run = "walk 4 kit (playing)",
	 .step = 5,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "walk 6 kit (playing)",
	 .step = 86,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=9",
	 .steps_added = 9},
    {.run = "walk 7 synth (playing)",
	 .step = 78,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=5",
	 .steps_added = 5},
    {.run = "walk 8 kit (playing)",
	 .step = 70,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    // A Back (undo) after such a step undoes one legacy's cleared history did not hold: the histories part for good,
    // and one that
    // undid the added step leaves the counts apart the other way.
    {.run = "walk 4 kit (stopped)", .step = 91, .field = "model", .lasts = true},
    {.run = "walk 7 synth (stopped)", .step = 125, .field = "model", .lasts = true},
    {.run = "walk 8 kit (stopped)", .step = 122, .field = "model", .lasts = true},
    {.run = "walk 4 kit (playing)", .step = 91, .field = "model", .lasts = true},
    {.run = "walk 7 synth (playing)", .step = 125, .field = "model", .lasts = true},
    {.run = "walk 8 kit (playing)", .step = 122, .field = "model", .lasts = true},
    {.run = "note_editor_iterance_custom synth (stopped)", .step = 14, .field = "model", .lasts = true},
    {.run = "row_editor_iterance synth (stopped)", .step = 15, .field = "model", .lasts = true},
    {.run = "note_editor_iterance_custom kit (stopped)", .step = 14, .field = "pads", .lasts = true},
    {.run = "row_editor_iterance kit (stopped)", .step = 15, .field = "model", .lasts = true},
    {.run = "note_editor_iterance_custom kit_affect_entire (stopped)", .step = 14, .field = "pads", .lasts = true},
    {.run = "row_editor_iterance kit_affect_entire (stopped)", .step = 15, .field = "model", .lasts = true},
    {.run = "note_editor_iterance_custom midi (stopped)", .step = 14, .field = "oled", .lasts = true},
    {.run = "row_editor_iterance midi (stopped)", .step = 15, .field = "oled", .lasts = true},
    {.run = "walk 2 kit (stopped)", .step = 46, .field = "pads", .lasts = true},
    {.run = "note_editor_iterance_custom synth (playing)", .step = 14, .field = "model", .lasts = true},
    {.run = "row_editor_iterance synth (playing)", .step = 15, .field = "model", .lasts = true},
    {.run = "note_editor_iterance_custom kit (playing)", .step = 14, .field = "pads", .lasts = true},
    {.run = "row_editor_iterance kit (playing)", .step = 15, .field = "model", .lasts = true},
    {.run = "note_editor_iterance_custom kit_affect_entire (playing)", .step = 14, .field = "pads", .lasts = true},
    {.run = "row_editor_iterance kit_affect_entire (playing)", .step = 15, .field = "model", .lasts = true},
    {.run = "note_editor_iterance_custom midi (playing)", .step = 14, .field = "oled", .lasts = true},
    {.run = "row_editor_iterance midi (playing)", .step = 15, .field = "oled", .lasts = true},
    {.run = "walk 2 kit (playing)", .step = 46, .field = "pads", .lasts = true},
});

// clang-format off
describe note_edit_differential("scenes/note editing: the live clip and automation views against their frozen frames", $ {
	it("records the live views' frames for every case with no file yet, when asked to", _ {
		const char* const out = std::getenv("NOTE_EDIT_ORACLE_OUT");
		if (out == nullptr || *out == '\0') {
			return; // `NOTE_EDIT_ORACLE_OUT=<dir>` writes the files
		}
		ne::Rig rig{ne::SongKind::SYNTH};
		ne::LiveSide live{rig};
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
				std::ofstream{path} << text;
				// Read back as the comparison reads it: every frame decodes to what was recorded.
				const std::optional<std::vector<diff::Frame>> read = diff::frozen_decode(text);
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

	it("holds the frozen frames for every case, one frame before the steps and one after each", _ {
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : all_cases()) {
				const std::string name = run_name(lc.c.name, playing);
				const std::optional<std::vector<diff::Frame>> read = frozen(name);
				expect(read.has_value()).to_be_true(name + " is frozen");
				if (read) {
					expect(read->size()).to_equal(lc.c.steps.size() + 1);
				}
			}
		}
	});

	// The explode is the destination's: the automation view's pads gathered into the clip's grid square, not the
	// one-square waveform explode an audio clip opened in its own view plays.
	it("explodes an audio clip opened on the automation view from the grid out of the automation view's pads", _ {
		// The main pads, top row first, every pad dark but one.
		const auto one_lit = [](int32_t lit_x, int32_t lit_y, std::string_view colour) {
			std::string out;
			for (int32_t y = kDisplayHeight - 1; y >= 0; --y) {
				for (int32_t x = 0; x < kDisplayWidth; ++x) {
					out += std::format("{}{}", x == 0 ? "" : " ", x == lit_x && y == lit_y ? colour : "000000");
				}
				out += '\n';
			}
			return out;
		};
		ne::Rig rig{ne::SongKind::SYNTH};
		ne::LiveSide live{rig};
		rig.start = ne::Start::SESSION_GRID;
		rig.prepare = audio_on_automation;
		live.enter();
		const std::vector<diff::Step> steps = Steps{}.pad(17, 6).pad(1, 7).s;
		uint32_t at = diff::kFirstFrameMs;
		for (const diff::Step& step : steps) {
			at += 1;
			live.feed(step, at);
		}
		using Kind = deluge::ui::scenes::services::ClipTransitionSpec::Kind;
		expect(deluge::ui::scenes::services::clip_transition().spec().kind).to_equal(Kind::Explode);
		// The explode's first frame: the automation view's pads gathered into the clip's square.
		const diff::Frame first = live.frame(at);
		std::string shown;
		for (int32_t y = kDisplayHeight - 1; y >= 0; --y) {
			for (int32_t x = 0; x < kDisplayWidth; ++x) {
				const diff::Frame::Rgb& c = first.pads[y][x];
				shown += std::format("{}{:02x}{:02x}{:02x}", x == 0 ? "" : " ", c.r, c.g, c.b);
			}
			shown += '\n';
		}
		expect(shown).to_equal(one_lit(1, 7, "070707"));
	});

	it("agrees with the frozen frames on every case, stopped and playing", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ne::LiveSide live{rig};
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
				diff::FrozenSide oracle{*frames};
				const std::string report = diff::report_named(c, diff::run_named(c, oracle, live, kNamed));
				if (lc.pending) {
					expect(report).ignore().to_equal(std::string{});
				}
				else {
					expect(report).to_equal(std::string{});
				}
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(note_edit_differential_spec, note_edit_differential)
