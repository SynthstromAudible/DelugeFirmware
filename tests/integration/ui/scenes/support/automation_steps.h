#pragma once
/// @file
/// @brief The automation view's spec vocabulary: the contexts (`K`), the steps a parity script writes (`Steps`), the
///        pads the shortcuts sit on, the editor and note editor openings, and the songs and velocity folds `main`'s
///        behaviour is checked on.

#include "gui/ui/shell_host/automation_facts.h"
#include "io/midi/mapping_index.h"
#include "model/clip/clip_writes.h"
#include "model/drum/gate_drum.h"
#include "model/edits/edit.h"
#include "model/edits/learn_mapping.h"
#include "model/edits/param_address_for.h"
#include "model/edits/set_param_value.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/params/param_targets.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "processing/players/playing_value.h"
#include "project/clip_address.h"
#include "project/param_address.h"
#include "storage/storage_manager.h"
#include "support/automation_rig.h"
#include "support/note_edit_rig.h"
#include "support/scene_steps.h"
#include "ui/scenes/bind/ports/automation_types.h"

#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "project/clip_address.h"
#include "project/param_address.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cppspec.hpp"

namespace deluge::ui::test::automation_steps {

namespace diff = deluge::ui::test::differential;
namespace am = deluge::ui::test::automation;
namespace ne = deluge::ui::test::note_edit;
namespace project = deluge::project;
namespace bind = deluge::ui::scenes::bind;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

using K = am::SongKind;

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
	/// @brief @p held down, @p b tapped, @p held up.
	Steps& chord(ButtonId held, ButtonId b) { return hold(held).tap(b).release(held); }
	Steps& pad(uint8_t x, uint8_t y) { return down(x, y).up(x, y); }
	Steps& down(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		return *this;
	}
	Steps& up(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, false));
		return *this;
	}
	/// @brief SHIFT held while pad (@p x, @p y) is tapped.
	Steps& shift_pad(uint8_t x, uint8_t y) { return hold(ButtonId::Shift).pad(x, y).release(ButtonId::Shift); }
	Steps& turn(EncoderRole role, int8_t detents) {
		s.push_back(diff::Step::turn(role, detents));
		return *this;
	}
	/// @brief The last step's frame read @p ms later: a hold's timer, an animation's end.
	Steps& wait(uint16_t ms) {
		s.back() = s.back().then_wait(ms);
		return *this;
	}
	/// @brief A step that presses nothing (`note_edit::kIdle`), its frame read @p ms later.
	Steps& idle(uint16_t ms) {
		s.push_back(diff::Step::turn(ne::kIdle, 0).then_wait(ms));
		return *this;
	}
	Steps& then(const Steps& more) {
		s.insert(s.end(), more.s.begin(), more.s.end());
		return *this;
	}
};

/// @brief The sidebar's columns.
constexpr uint8_t kMute = 16;
constexpr uint8_t kAudition = 17;
/// @brief The low-pass filter's frequency: a sound's and a global effectable's shortcut, and CC 119 in a MIDI clip's
///        overview.
constexpr uint8_t kLpfX = 8;
constexpr uint8_t kLpfY = 7;
/// @brief Pan: a bipolar param, a sound's and a global effectable's shortcut.
constexpr uint8_t kPanX = 6;
constexpr uint8_t kPanY = 3;
/// @brief The shortcut cable from the first global LFO onto pitch, a sound's.
constexpr uint8_t kCableX = 6;
constexpr uint8_t kCableY = 2;
/// @brief Pitch bend's expression shortcut.
constexpr uint8_t kBendX = 14;
constexpr uint8_t kBendY = 7;
/// @brief The velocity shortcut: the note editor, from an audition.
constexpr uint8_t kVelocityX = 15;
constexpr uint8_t kVelocityY = 1;
/// @brief SHIFT + these: interpolation, and pad-selection mode.
constexpr uint8_t kInterpolationX = 0;
constexpr uint8_t kInterpolationY = 6;
constexpr uint8_t kPadSelectionX = 0;
constexpr uint8_t kPadSelectionY = 7;

constexpr std::array kContexts{K::SYNTH, K::KIT, K::KIT_AFFECT_ENTIRE, K::MIDI, K::CV, K::AUDIO, K::ARRANGEMENT};

/// @brief The rows the clip's notes are on: the kit's drums from the bottom, or the melodic rows.
inline uint8_t note_row(K k, size_t i) {
	return k == K::KIT || k == K::KIT_AFFECT_ENTIRE ? ne::kKitRows[i] : ne::kNoteRows[i];
}

/// @brief Into the param editor from the overview: the low-pass filter's shortcut, or on a CV clip (whose expression
///        shortcut's first press selects nothing on legacy) the select encoder's first expression param.
inline Steps editor(K k) {
	return k == K::CV ? Steps{}.turn(EncoderRole::Select, 1) : Steps{}.pad(kLpfX, kLpfY);
}

/// @brief Into the note editor: the clip's first note row auditioned, the velocity shortcut, the audition let go.
inline Steps note_editor(K k) {
	const uint8_t row = note_row(k, 0);
	return Steps{}.down(kAudition, row).pad(kVelocityX, kVelocityY).up(kAudition, row);
}

/// @brief SHIFT + CLIP: back to the overview.
inline Steps to_overview() {
	return Steps{}.chord(ButtonId::Shift, ButtonId::Clip);
}

/// @brief A range: a pad held, a second in another column, both let go.
inline Steps range() {
	return Steps{}.down(2, 1).down(10, 6).up(10, 6).up(2, 1);
}

/// @brief SHIFT + the interpolation shortcut.
inline Steps interpolation_toggle() {
	return Steps{}.shift_pad(kInterpolationX, kInterpolationY);
}

/// @brief The menu over the param editor (the "menu view"): CLIP back to the clip view, SHIFT + the low-pass
///        filter's shortcut there opens its menu page, CLIP on the page puts the automation view's editor under it.
inline Steps menu_view() {
	return Steps{}.tap(ButtonId::Clip).shift_pad(kLpfX, kLpfY).tap(ButtonId::Clip);
}

/// @brief A note on the kit's row @p row (from the bottom) at square @p x, at @p velocity.
inline void add_kit_note(size_t row, int32_t x, int32_t velocity) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* const stack = currentSong->setupModelStackWithCurrentClip(memory);
	ModelStackWithNoteRow* const on = getCurrentInstrumentClip()->getNoteRowOnScreen(ne::kKitRows[row], stack);
	if (on != nullptr && on->getNoteRowAllowNull() != nullptr) {
		ne::detail::add_note(on, x, velocity);
	}
}

/// @brief The kit's first row given notes on squares 4, 6, 7, 8, 10, 11 and 13, so every square from 2 to 14 has a
///        note starting: a ramp from square 2 to square 14 runs over 13 step columns.
inline void kit_thirteen_steps() {
	for (const int32_t x : {4, 6, 7, 8, 10, 11, 13}) {
		add_kit_note(0, x, 60);
	}
}

/// @brief The kit's second row given a note on square 2 at 80, where its first row has one at 60: a column of two
///        rows at different velocities.
inline void kit_shared_column() {
	add_kit_note(1, 2, 80);
}

/// @brief The clip's row @p row (the kit's from the bottom, or the melodic clip's on screen), cleared of its notes.
inline ModelStackWithNoteRow* cleared_row(K k, size_t row, ModelStackWithTimelineCounter* stack) {
	InstrumentClip& clip = *getCurrentInstrumentClip();
	ModelStackWithNoteRow* on = k == K::KIT_AFFECT_ENTIRE || k == K::KIT
	                                ? clip.getNoteRowOnScreen(ne::kKitRows[row], stack)
	                                : ne::detail::melodic_row_on_screen(stack, clip, ne::kNoteRows[row]);
	if (on == nullptr || on->getNoteRowAllowNull() == nullptr) {
		return nullptr;
	}
	on->getNoteRow()->write_notes().clear();
	return on;
}

/// @brief The rows of @p k's clip given @p notes: per row (as `cleared_row` counts them), each note's square and
///        velocity.
inline void song_of(K k, std::span<const std::vector<std::pair<int32_t, int32_t>>> notes) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* const stack = currentSong->setupModelStackWithCurrentClip(memory);
	for (size_t r = 0; r < notes.size(); ++r) {
		if (ModelStackWithNoteRow* on = cleared_row(k, r, stack); on != nullptr) {
			for (const auto& [x, velocity] : notes[r]) {
				ne::detail::add_note(on, x, velocity);
			}
		}
	}
}

/// @brief `a01-automation-kit-entire`'s kit as its fold begins on `main`: the first three rows' notes the script
///        places at the default 64 (squares 0, 4, 8, 12; 2, 6, 10; 1, 5, 9), and the second row's notes its note
///        editor adds: 55 on squares 3, 7 and 11, 110 on square 4.
inline void main_kit_song() {
	const std::array<std::vector<std::pair<int32_t, int32_t>>, 3> notes{{
	    {{0, 64}, {4, 64}, {8, 64}, {12, 64}},
	    {{2, 64}, {3, 55}, {4, 110}, {6, 64}, {7, 55}, {10, 64}, {11, 55}},
	    {{1, 64}, {5, 64}, {9, 64}},
	}};
	song_of(K::KIT_AFFECT_ENTIRE, notes);
}

/// @brief `a01-automation-fold`'s synth as the script places it, at the default 64: row 3 on squares 2, 5, 9 and 13,
///        row 1 on square 2, row 5 on squares 5 and 9. Its second part may find square 5's row-3 note moved by the
///        script's first unfolded press; the fold's press sets that column's highest whatever it was, so the values
///        `main` shows there do not depend on it.
inline void main_synth_song() {
	const std::array<std::vector<std::pair<int32_t, int32_t>>, 3> notes{{
	    {{2, 64}},
	    {{2, 64}, {5, 64}, {9, 64}, {13, 64}},
	    {{5, 64}, {9, 64}},
	}};
	song_of(K::SYNTH, notes);
}

/// @brief `main_kit_song` with square 4 at 55 on the first row and 110 on the second, as the end of
///        `a01-automation-kit-entire` sets it before its scale's tie.
inline void main_kit_scale_tie() {
	const std::array<std::vector<std::pair<int32_t, int32_t>>, 3> notes{{
	    {{0, 64}, {4, 55}, {8, 64}, {12, 64}},
	    {{2, 64}, {3, 55}, {4, 110}, {6, 64}, {7, 55}, {10, 64}, {11, 55}},
	    {{1, 64}, {5, 64}, {9, 64}},
	}};
	song_of(K::KIT_AFFECT_ENTIRE, notes);
}

/// @brief `main_kit_song` with square 13 at 18 on the first row and 37 on the second, as the end of
///        `a01-automation-kit-entire` adds them before its scale that `main` rounds down.
inline void main_kit_scale_down() {
	const std::array<std::vector<std::pair<int32_t, int32_t>>, 3> notes{{
	    {{0, 64}, {4, 64}, {8, 64}, {12, 64}, {13, 18}},
	    {{2, 64}, {3, 55}, {4, 110}, {6, 64}, {7, 55}, {10, 64}, {11, 55}, {13, 37}},
	    {{1, 64}, {5, 64}, {9, 64}},
	}};
	song_of(K::KIT_AFFECT_ENTIRE, notes);
}

/// @brief Where `a01-automation-kit-entire`'s fold reaches each of its snapshots.
enum class KitFold : uint8_t {
	Folded,             ///< fold_kit_folded
	ScaleHeld,          ///< fold_scale_held
	ScaleReleased,      ///< fold_scale_row1_value
	EmptyColumn,        ///< fold_empty_column
	TwoPadsHeld,        ///< fold_two_pads_held
	TwoPadsFine,        ///< fold_two_pads_fine
	ToggleAuditionHeld, ///< fold_toggle_audition_held
	RampHeld,           ///< fold_ramp13_held
	Unfolded,           ///< fold_kit_unfolded
	Step7,              ///< fold_ramp13_step7
};

/// @brief `a01-automation-kit-entire`'s fold presses from the second row's velocity shortcut up to @p stage, on
///        `main_kit_song`: each stage's steps are the script's between its snapshots.
inline Steps main_kit_fold(KitFold stage) {
	const uint8_t row = note_row(K::KIT_AFFECT_ENTIRE, 1);
	Steps s = Steps{}.down(kAudition, row).pad(kVelocityX, kVelocityY).up(kAudition, row);
	const auto upto = [&](KitFold at) { return std::to_underlying(stage) >= std::to_underlying(at); };
	if (upto(KitFold::ScaleHeld)) {
		s.down(4, 5);
	}
	if (upto(KitFold::ScaleReleased)) {
		s.up(4, 5);
	}
	if (upto(KitFold::EmptyColumn)) {
		s.pad(14, 5);
	}
	if (upto(KitFold::TwoPadsHeld)) {
		s.down(8, 7).down(8, 5);
	}
	if (upto(KitFold::TwoPadsFine)) {
		s.up(8, 5).up(8, 7).down(6, 5).down(6, 6).turn(EncoderRole::Horizontal, 1);
	}
	if (upto(KitFold::ToggleAuditionHeld)) {
		s.up(6, 6).up(6, 5).down(kAudition, row).tap(ButtonId::AffectEntire);
	}
	if (upto(KitFold::RampHeld)) {
		s.up(kAudition, row).down(0, 2).down(12, 5);
	}
	if (upto(KitFold::Unfolded)) {
		s.up(12, 5).up(0, 2).tap(ButtonId::AffectEntire);
	}
	if (upto(KitFold::Step7)) {
		s.down(7, 4);
	}
	return s;
}

/// @brief Where `a01-automation-fold`'s second synth part reaches each of its snapshots.
enum class SynthFold : uint8_t {
	Unfolded, ///< synth_unfolded_editor
	Folded,   ///< synth_folded
	Press,    ///< synth_fold_press
	Fine,     ///< synth_fold_fine
};

/// @brief `a01-automation-fold`'s second synth part on `main_synth_song`: row 3's velocity shortcut with its audition
///        let go, AFFECT ENTIRE, a press on column 5 and a detent right, up to @p stage.
inline Steps main_synth_fold(SynthFold stage) {
	const uint8_t row = note_row(K::SYNTH, 1);
	Steps s = Steps{}.down(kAudition, row).pad(kVelocityX, kVelocityY).up(kAudition, row);
	const auto upto = [&](SynthFold at) { return std::to_underlying(stage) >= std::to_underlying(at); };
	if (upto(SynthFold::Folded)) {
		s.tap(ButtonId::AffectEntire);
	}
	if (upto(SynthFold::Press)) {
		s.down(5, 4);
	}
	if (upto(SynthFold::Fine)) {
		s.turn(EncoderRole::Horizontal, 1);
	}
	return s;
}

// ---- The fixes' examples: what `main`'s behaviour is where a fix was proposed ----

/// @brief The file the fixes' examples write their digests to, when `AUTOMATION_FIXES_OUT` names one.
inline void note_digest(std::string_view label, const std::string& digest) {
	const char* const out = std::getenv("AUTOMATION_FIXES_OUT");
	if (out == nullptr || *out == '\0') {
		return;
	}
	std::ofstream{out, std::ios::app} << label << '\n' << digest << "\n\n";
}

/// @brief The low-pass filter's lane on the current clip's instrument, as the param editor writes it.
inline std::optional<project::ParamAddress> lpf_address() {
	const std::optional<project::ParamTarget> target = deluge::modulation::params::kSoundParamShortcuts[kLpfX][kLpfY];
	const Clip* const clip = getCurrentClip();
	if (!target || clip == nullptr) {
		return std::nullopt;
	}
	const bind::LaneOwner owner =
	    deluge::gui::shell_host::automation_facts().owner_of(project::ClipAddress{.clip_id = clip->id()}, false);
	return project::ParamAddress::of(owner.owner, *target, owner.clip_id);
}

} // namespace deluge::ui::test::automation_steps
