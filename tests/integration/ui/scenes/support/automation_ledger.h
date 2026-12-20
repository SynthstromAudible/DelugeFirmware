#pragma once
/// @file
/// @brief The automation differential's case ledger and its leg: the automation view, the scene's root view, against
///        each case's frozen frames, case by case, through the differential driver.
///
/// Each case names the completeness-ledger row it closes (the ledger is kept beside the branch, not in the tree), the
/// task that ports it, and the context it plays in, and runs with the song stopped and again playing. A case `main`
/// decides (the velocity fold, and where `next`'s legacy drew what `main` does not) names the parity-script
/// snapshot recorded on `main` that decides it on the emulator.
///
/// The frozen frames (`tests/golden/ui/automation_oracle/cases/`) are the reference: the legacy automation view's,
/// recorded while it stood, where it was the reference, and the scene's own where `main` decides or where the scene
/// draws what an open ledger row says `main` draws (`frozen_reference`). The freezer
/// (`freeze/automation_oracles_spec.cpp`) records the scene's.
///
/// The leg runs apart, the written cases in two spec files and the walks in a third, so each file stays well inside
/// the scenes-spec timeout: `automation_differential_root_view_spec` and `automation_differential_root_view_2_spec`
/// (the written cases' two halves, `ledger_cases_half`) and `automation_differential_walks_spec` (the seeded walks);
/// `automation_differential_spec` holds the examples.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/automation_facts.h"
#include "io/midi/mapping_index.h"
#include "model/action/action_logger.h"
#include "model/clip/clip_writes.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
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
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "storage/storage_manager.h"
#include "support/automation_rig.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/note_edit_rig.h"
#include "support/popup_capture.h"
#include "ui/scenes/bind/ports/automation_types.h"

#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "definitions_cxx.hpp"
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

namespace deluge::ui::test::automation_ledger {

namespace diff = deluge::ui::test::differential;
namespace am = deluge::ui::test::automation;
namespace ne = deluge::ui::test::note_edit;
namespace project = deluge::project;
namespace bind = deluge::ui::scenes::bind;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

using K = am::SongKind;

/// @brief A case, the context it plays in, the completeness-ledger row it closes and the task that ports it; for a
///        case `main` decides, the parity script (and snapshot, after a colon) recorded on `main` it is compared with.
struct LedgerCase {
	diff::Case c;
	K song = K::SYNTH;
	int ledger_row = 0;
	uint8_t task = 0;
	std::string_view emulator{};
	/// Run on each fresh song before the case begins, when the case needs a song the context's does not hold.
	void (*prepare)() = nullptr;
	/// The mode the view opens in: the overview, or the editor of a param the prepared song leaves selected.
	char start_mode = 'o';
	[[nodiscard]] bool main_decides() const { return !emulator.empty(); }
};

/// @brief What a case waits on before it runs against the scene: its ledger row and the task that ports it.
inline std::string pending(const LedgerCase& lc) {
	return std::format("ledger row {} (Task {})", lc.ledger_row, lc.task);
}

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

/// @brief A bit per context, and the sets of contexts the gestures apply to.
constexpr uint8_t bit(K k) {
	return static_cast<uint8_t>(1u << std::to_underlying(k));
}
constexpr uint8_t kAll = 0x7F;
constexpr uint8_t kClips = kAll & ~bit(K::ARRANGEMENT);
constexpr uint8_t kInstrument = bit(K::SYNTH) | bit(K::KIT) | bit(K::KIT_AFFECT_ENTIRE) | bit(K::MIDI) | bit(K::CV);
constexpr uint8_t kNoteEditor = bit(K::SYNTH) | bit(K::KIT) | bit(K::MIDI) | bit(K::CV);
constexpr uint8_t kSound = bit(K::SYNTH) | bit(K::KIT);
constexpr uint8_t kGlobal = bit(K::KIT_AFFECT_ENTIRE) | bit(K::AUDIO) | bit(K::ARRANGEMENT);
constexpr uint8_t kBipolar = kAll & ~bit(K::CV);

constexpr std::array kContexts{K::SYNTH, K::KIT, K::KIT_AFFECT_ENTIRE, K::MIDI, K::CV, K::AUDIO, K::ARRANGEMENT};

inline std::string_view context_name(K k) {
	switch (k) {
	case K::SYNTH:
		return "synth";
	case K::KIT:
		return "kit_row";
	case K::KIT_AFFECT_ENTIRE:
		return "kit_entire";
	case K::MIDI:
		return "midi";
	case K::CV:
		return "cv";
	case K::AUDIO:
		return "audio";
	case K::ARRANGEMENT:
		return "arrangement";
	case K::KIT_NO_ROW:
		return "kit_no_row";
	}
	return "";
}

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

/// @brief The task a gesture of task @p t is ported in for context @p k: the arrangement context's own task for the
///        overview's, the editor's and the walk's.
inline uint8_t task_for(K k, uint8_t t) {
	return k == K::ARRANGEMENT && t >= 11 && t <= 13 ? 14 : t;
}

/// @brief One gesture of the context × mode cells: its name, the ledger row and task, the contexts it applies to, and
///        its steps in a context.
struct Gesture {
	std::string_view name;
	int row;
	uint8_t task;
	uint8_t contexts;
	Steps (*steps)(K);
};

/// @brief The cells' gestures: the overview, the param editor, the walk and the menu, the note editor, the entries
///        and exits.
inline const std::vector<Gesture>& gestures() {
	static const std::vector<Gesture> g{
	    // The overview.
	    {"overview", 1, 11, kAll, [](K) { return Steps{}.idle(100); }},
	    {"overview_shortcut_in_and_out", 59, 11, kAll, [](K k) { return editor(k).then(to_overview()); }},
	    {"overview_absent_shortcut", 66, 11, kAll, [](K) { return Steps{}.pad(1, 0); }},
	    {"overview_refused_global", 63, 11, bit(K::AUDIO) | bit(K::ARRANGEMENT),
		 [](K k) { return k == K::AUDIO ? Steps{}.pad(11, 0) : Steps{}.pad(6, 1); }},
	    {"expression_shortcut", 65, 11, bit(K::SYNTH) | bit(K::KIT) | bit(K::MIDI) | bit(K::CV),
		 [](K) { return Steps{}.pad(kBendX, kBendY).then(to_overview()); }},
	    {"overview_audition", 74, 11, kAll,
		 [](K k) { return Steps{}.pad(kAudition, k == K::AUDIO || k == K::ARRANGEMENT ? 0 : note_row(k, 1)); }},
	    {"overview_mute", 70, 11, kAll,
		 [](K k) { return Steps{}.pad(kMute, k == K::AUDIO || k == K::ARRANGEMENT ? 0 : note_row(k, 1)); }},
	    // A sidebar press on another drum's row under a kit row's param editor selects that drum and goes back to the
	    // overview; the scene follows the drum the kit selects.
	    {"editor_mute_other_drum", 219, 13, bit(K::KIT), [](K k) { return editor(k).pad(kMute, note_row(k, 1)); }},
	    {"editor_audition_other_drum", 219, 13, bit(K::KIT),
		 [](K k) { return editor(k).pad(kAudition, note_row(k, 1)); }},
	    {"overview_knob_turn", 95, 11, kAll,
		 [](K) { return Steps{}.turn(EncoderRole::GoldUpper, 3).turn(EncoderRole::GoldLower, -2); }},
	    {"overview_gold_push", 99, 11, kAll, [](K) { return Steps{}.tap(ButtonId::ModEnc1); }},
	    // The select turn under a held gold knob walks the params (a MIDI clip's chooses a CC).
	    {"overview_gold_push_select", 103, 13, kAll,
		 [](K) { return Steps{}.hold(ButtonId::ModEnc1).turn(EncoderRole::Select, 1).release(ButtonId::ModEnc1); }},
	    {"overview_horizontal", 83, 11, kAll, [](K) { return Steps{}.turn(EncoderRole::Horizontal, 1); }},
	    {"refused_buttons", 20, 11, bit(K::AUDIO) | bit(K::ARRANGEMENT),
		 [](K) {
		     return Steps{}
			     .tap(ButtonId::Scale)
			     .tap(ButtonId::Kit)
			     .tap(ButtonId::Synth)
			     .tap(ButtonId::Midi)
			     .tap(ButtonId::Cv);
	     }},
	    {"type_buttons", 30, 11, kInstrument, [](K) { return Steps{}.tap(ButtonId::Midi).tap(ButtonId::Cv); }},
	    {"scale_toggle", 21, 11, kInstrument, [](K) { return Steps{}.tap(ButtonId::Scale).tap(ButtonId::Scale); }},
	    {"affect_entire_toggle", 43, 11, kInstrument,
		 [](K k) { return editor(k).tap(ButtonId::AffectEntire).tap(ButtonId::AffectEntire); }},
	    {"vertical_scroll", 93, 11, kAll,
		 [](K) { return Steps{}.turn(EncoderRole::Vertical, 1).turn(EncoderRole::Vertical, -2); }},
	    {"transpose", 91, 11, kAll,
		 [](K) { return Steps{}.hold(ButtonId::YEnc).turn(EncoderRole::Vertical, 1).release(ButtonId::YEnc); }},
	    {"colour", 92, 11, kInstrument,
		 [](K) { return Steps{}.hold(ButtonId::Shift).turn(EncoderRole::Vertical, 2).release(ButtonId::Shift); }},
	    // The param editor.
	    {"single_write", 153, 12, kAll, [](K k) { return editor(k).pad(4, 3); }},
	    {"single_write_interp_off", 57, 12, kAll,
		 [](K k) { return editor(k).then(interpolation_toggle()).pad(4, 3).then(interpolation_toggle()); }},
	    {"range_write", 154, 12, kAll, [](K k) { return editor(k).then(range()); }},
	    {"range_write_interp_off", 154, 12, kAll,
		 [](K k) { return editor(k).then(interpolation_toggle()).then(range()).then(interpolation_toggle()); }},
	    {"middle_press", 155, 12, kAll, [](K k) { return editor(k).down(5, 2).down(5, 6).up(5, 6).up(5, 2); }},
	    {"range_then_knobs", 97, 12, kAll,
		 [](K k) {
		     return editor(k)
			     .down(2, 1)
			     .down(10, 6)
			     .turn(EncoderRole::GoldLower, 3)
			     .turn(EncoderRole::GoldUpper, -2)
			     .up(10, 6)
			     .up(2, 1);
	     }},
	    {"range_then_scroll", 80, 12, kAll,
		 [](K k) { return editor(k).down(2, 1).down(10, 6).turn(EncoderRole::Horizontal, 1).up(10, 6).up(2, 1); }},
	    {"held_pad_knob", 162, 12, kAll,
		 [](K k) { return editor(k).down(6, 4).wait(600).turn(EncoderRole::GoldUpper, 2).up(6, 4); }},
	    {"knob_no_pad", 163, 12, kAll, [](K k) { return editor(k).turn(EncoderRole::GoldUpper, 3); }},
	    {"knob_no_pad_interp_off", 163, 12, kAll,
		 [](K k) {
		     return editor(k).then(interpolation_toggle()).turn(EncoderRole::GoldUpper, 3).then(interpolation_toggle());
	     }},
	    {"held_pad_knob_interp_off", 162, 12, kAll,
		 [](K k) {
		     return editor(k)
			     .then(interpolation_toggle())
			     .down(6, 4)
			     .wait(600)
			     .turn(EncoderRole::GoldUpper, 2)
			     .up(6, 4)
			     .then(interpolation_toggle());
	     }},
	    {"range_then_knobs_interp_off", 97, 12, kAll,
		 [](K k) {
		     return editor(k)
			     .then(interpolation_toggle())
			     .down(2, 1)
			     .down(10, 6)
			     .turn(EncoderRole::GoldLower, 3)
			     .turn(EncoderRole::GoldUpper, -2)
			     .up(10, 6)
			     .up(2, 1)
			     .then(interpolation_toggle());
	     }},
	    {"pad_selection_mode", 156, 12, kAll,
		 [](K k) {
		     return editor(k)
			     .shift_pad(kPadSelectionX, kPadSelectionY)
			     .pad(5, 3)
			     .turn(EncoderRole::GoldUpper, 2)
			     .pad(9, 5)
			     .shift_pad(kPadSelectionX, kPadSelectionY);
	     }},
	    {"bipolar_write", 158, 12, kBipolar, [](K) { return Steps{}.pad(kPanX, kPanY).pad(4, 5).pad(9, 1); }},
	    {"cable_lane", 62, 12, kSound, [](K) { return Steps{}.pad(kCableX, kCableY).pad(4, 5).then(to_overview()); }},
	    {"shift_lane", 81, 12, kAll,
		 [](K k) {
		     return editor(k)
			     .pad(4, 3)
			     .hold(ButtonId::YEnc)
			     .turn(EncoderRole::Horizontal, 1)
			     .turn(EncoderRole::Horizontal, -2)
			     .release(ButtonId::YEnc);
	     }},
	    {"clear_lane", 37, 12, kAll, [](K k) { return editor(k).pad(4, 3).chord(ButtonId::XEnc, ButtonId::Back); }},
	    {"clear_all_from_overview", 36, 12, kAll,
		 [](K k) { return editor(k).pad(4, 3).then(to_overview()).chord(ButtonId::XEnc, ButtonId::Back); }},
	    // The select turn between the copy and the paste is the walk's.
	    {"copy_paste_x_enc", 32, 13, kAll,
		 [](K k) {
		     return editor(k)
			     .pad(4, 3)
			     .chord(ButtonId::Learn, ButtonId::XEnc)
			     .turn(EncoderRole::Select, 1)
			     .hold(ButtonId::Learn)
			     .chord(ButtonId::Shift, ButtonId::XEnc)
			     .release(ButtonId::Learn);
	     }},
	    // The select turn between the copy and the paste is the walk's.
	    {"copy_paste_gold", 101, 13, kAll,
		 [](K k) {
		     return editor(k)
			     .pad(4, 3)
			     .chord(ButtonId::Learn, ButtonId::ModEnc1)
			     .turn(EncoderRole::Select, 1)
			     .hold(ButtonId::Learn)
			     .chord(ButtonId::Shift, ButtonId::ModEnc1)
			     .release(ButtonId::Learn);
	     }},
	    {"copy_paste_x_enc_same_lane", 32, 12, kAll,
		 [](K k) {
		     return editor(k)
			     .pad(4, 3)
			     .chord(ButtonId::Learn, ButtonId::XEnc)
			     .pad(9, 6)
			     .hold(ButtonId::Learn)
			     .chord(ButtonId::Shift, ButtonId::XEnc)
			     .release(ButtonId::Learn);
	     }},
	    {"copy_paste_gold_same_lane", 101, 12, kAll,
		 [](K k) {
		     return editor(k)
			     .pad(4, 3)
			     .chord(ButtonId::Learn, ButtonId::ModEnc1)
			     .pad(9, 6)
			     .hold(ButtonId::Learn)
			     .chord(ButtonId::Shift, ButtonId::ModEnc1)
			     .release(ButtonId::Learn);
	     }},
	    {"delete_gold", 101, 12, kAll,
		 [](K k) { return editor(k).pad(4, 3).chord(ButtonId::Shift, ButtonId::ModEnc1); }},
	    {"gold_push_release", 100, 12, kAll,
		 [](K k) { return editor(k).hold(ButtonId::ModEnc0).wait(300).release(ButtonId::ModEnc0); }},
	    {"scroll_zoom", 87, 12, kAll,
		 [](K k) {
		     return editor(k)
			     .pad(4, 3)
			     .turn(EncoderRole::Horizontal, 1)
			     .turn(EncoderRole::Horizontal, -1)
			     .hold(ButtonId::XEnc)
			     .turn(EncoderRole::Horizontal, 1)
			     .turn(EncoderRole::Horizontal, -2)
			     .release(ButtonId::XEnc);
	     }},
	    {"shift_x_enc_double", 35, 12, kInstrument,
		 [](K k) { return editor(k).pad(4, 3).chord(ButtonId::Shift, ButtonId::XEnc); }},
	    {"cross_screen", 29, 12, kAll, [](K k) { return editor(k).tap(ButtonId::CrossScreen); }},
	    {"audio_length_arms", 34, 12, bit(K::AUDIO),
		 [](K k) {
		     return editor(k)
			     .hold(ButtonId::Shift)
			     .hold(ButtonId::XEnc)
			     .turn(EncoderRole::Horizontal, 1)
			     .release(ButtonId::XEnc)
			     .release(ButtonId::Shift)
			     .hold(ButtonId::YEnc)
			     .tap(ButtonId::XEnc)
			     .release(ButtonId::YEnc);
	     }},
	    // A select turn over a hold is the walk's.
	    {"held_pad_through_select", 110, 13, kAll,
		 [](K k) { return editor(k).down(4, 3).turn(EncoderRole::Select, 1).up(4, 3); }},
	    // A select turn over a hold is the walk's.
	    {"range_held_through_select", 110, 13, kAll,
		 [](K k) {
		     return editor(k)
			     .down(2, 1)
			     .down(10, 6)
			     .turn(EncoderRole::Select, 1)
			     .up(10, 6)
			     .up(2, 1)
			     .turn(EncoderRole::GoldUpper, 1);
	     }},
	    // The walk and the menu.
	    {"walk_forward", 106, 13, kAll,
		 [](K) {
		     Steps s;
		     for (int i = 0; i < 8; ++i) {
			     s.turn(EncoderRole::Select, 1);
		     }
		     return s;
	     }},
	    {"walk_backward", 111, 13, kAll,
		 [](K k) {
		     Steps s = editor(k);
		     for (int i = 0; i < 6; ++i) {
			     s.turn(EncoderRole::Select, -1);
		     }
		     return s;
	     }},
	    {"walk_shift_accelerated", 102, 13, kAll,
		 [](K k) { return editor(k).hold(ButtonId::Shift).turn(EncoderRole::Select, 2).release(ButtonId::Shift); }},
	    {"walk_cables", 108, 13, kSound,
		 [](K) {
		     Steps s = Steps{}.pad(kCableX, kCableY);
		     for (int i = 0; i < 4; ++i) {
			     s.turn(EncoderRole::Select, 1);
		     }
		     return s;
	     }},
	    {"walk_over_range", 110, 13, kAll,
		 [](K k) {
		     return editor(k)
			     .shift_pad(kPadSelectionX, kPadSelectionY)
			     .down(2, 1)
			     .down(10, 6)
			     .up(10, 6)
			     .up(2, 1)
			     .turn(EncoderRole::Select, 1);
	     }},
	    // SELECT opens the menu at the context's root (the frames name the root and depth while it is up)...
	    {"select_push_menu", 40, 13, kAll, [](K k) { return editor(k).tap(ButtonId::SelectEnc).tap(ButtonId::Back); }},
	    // ... and with pad selection on and a pad held, an instrument clip's note editor root.
	    {"select_push_note_editor", 40, 13, kAll,
		 [](K k) {
		     return editor(k)
			     .shift_pad(kPadSelectionX, kPadSelectionY)
			     .down(4, 3)
			     .tap(ButtonId::SelectEnc)
			     .up(4, 3)
			     .tap(ButtonId::Back);
	     }},
	    // The settings the global controls push land on the shell the scene is the root of, which the root view's shell
	    // carries.
	    {"shift_select_push", 41, 18, kAll,
		 [](K k) { return editor(k).chord(ButtonId::Shift, ButtonId::SelectEnc).tap(ButtonId::Back); }},
	    // CLIP on the menu's param seats the view under the menu through the menu's glue, which reaches the scene
	    // through the root view's members.
	    {"menu_view", 11, 18, kClips,
		 [](K) { return menu_view().turn(EncoderRole::Select, 2).pad(4, 3).tap(ButtonId::Back); }},
	    // CLIP out to the clip view and back is the exits' and entries'.
	    {"cable_lane_reentry", 8, 17, kSound,
		 [](K) { return Steps{}.pad(kCableX, kCableY).tap(ButtonId::Clip).tap(ButtonId::Clip); }},
	    // The rename scene is pushed on the shell the scene is the root of, which the root view's shell carries.
	    {"rename_midi_cc", 180, 18, bit(K::MIDI), [](K k) { return editor(k).shift_pad(11, 5).tap(ButtonId::Back); }},
	    // The note editor.
	    {"note_entry", 56, 15, kNoteEditor, [](K k) { return note_editor(k); }},
	    {"note_velocity_set", 166, 15, kNoteEditor, [](K k) { return note_editor(k).pad(2, 6); }},
	    {"note_add_empty", 172, 15, kNoteEditor, [](K k) { return note_editor(k).pad(7, 4); }},
	    {"note_short_release_delete", 173, 15, kNoteEditor, [](K k) { return note_editor(k).pad(2, 3); }},
	    // The row-length turn leaves the row one square long: the note pad is pressed on that square.
	    {"note_held_audition_encoders", 84, 15, kNoteEditor,
		 [](K k) {
		     const uint8_t row = note_row(k, 0);
		     return note_editor(k)
			     .down(kAudition, row)
			     .turn(EncoderRole::Horizontal, 1)
			     .hold(ButtonId::XEnc)
			     .turn(EncoderRole::Horizontal, 1)
			     .release(ButtonId::XEnc)
			     .hold(ButtonId::YEnc)
			     .turn(EncoderRole::Vertical, 1)
			     .release(ButtonId::YEnc)
			     .up(kAudition, row)
			     .down(0, 6)
			     .hold(ButtonId::YEnc)
			     .turn(EncoderRole::Vertical, 1)
			     .release(ButtonId::YEnc)
			     .up(0, 6);
	     }},
	    {"note_velocity_nudge", 85, 15, kNoteEditor,
		 [](K k) { return note_editor(k).down(2, 6).turn(EncoderRole::Horizontal, 1).up(2, 6); }},
	    {"note_probability", 105, 15, kNoteEditor,
		 [](K k) {
		     const uint8_t row = note_row(k, 0);
		     return note_editor(k)
			     .down(2, 6)
			     .turn(EncoderRole::Select, 1)
			     .up(2, 6)
			     .down(kAudition, row)
			     .turn(EncoderRole::Select, -1)
			     .up(kAudition, row)
			     .idle(600);
	     }},
	    {"note_to_param_editor", 67, 15, kNoteEditor, [](K k) { return note_editor(k).shift_pad(kLpfX, kLpfY); }},
	    {"note_cross_screen", 28, 15, kNoteEditor, [](K k) { return note_editor(k).tap(ButtonId::CrossScreen); }},
	    {"note_clear_row", 38, 15, kNoteEditor,
		 [](K k) { return note_editor(k).chord(ButtonId::XEnc, ButtonId::Back); }},
	    {"note_empty_row", 53, 15, kNoteEditor,
		 [](K) { return Steps{}.down(kAudition, 4).pad(kVelocityX, kVelocityY).up(kAudition, 4).pad(4, 5); }},
	    {"note_audition_other_row", 74, 15, kNoteEditor,
		 [](K k) { return note_editor(k).pad(kAudition, note_row(k, 1)); }},
	    {"note_held_audition_switch", 73, 15, kNoteEditor,
		 [](K k) {
		     const uint8_t row = note_row(k, 1);
		     return note_editor(k).down(2, 6).down(kAudition, row).up(kAudition, row).up(2, 6);
	     }},
	    {"note_pad_held_through_clip", 54, 15, kNoteEditor,
		 [](K k) { return note_editor(k).down(2, 6).tap(ButtonId::Clip).up(2, 6); }},
	    {"note_scale", 21, 15, kNoteEditor,
		 [](K k) { return note_editor(k).tap(ButtonId::Scale).tap(ButtonId::Scale); }},
	    {"learn_mute_and_audition", 69, 15, kNoteEditor & ~bit(K::KIT),
		 [](K k) {
		     const uint8_t row = note_row(k, 1);
		     return Steps{}.hold(ButtonId::Learn).pad(kMute, row).pad(kAudition, row).release(ButtonId::Learn);
	     }},
	    // A kit's audition pad held under LEARN is left out: the clip view's learn flash reads the drum of each row on
	    // screen, and the kit's rows above its drums have none (`InstrumentClipView::drawAuditionSquare`).
	    {"learn_mute", 69, 15, bit(K::KIT),
		 [](K k) { return Steps{}.hold(ButtonId::Learn).pad(kMute, note_row(k, 1)).release(ButtonId::Learn); }},
	    // LEARN held in the note editor while its row blinks: the learn flash's arm comes first, so the edited row's
	    // audition pad draws as learn draws it, not blinking.
	    {"learn_in_note_editor", 69, 15, bit(K::SYNTH) | bit(K::KIT),
		 [](K k) { return note_editor(k).hold(ButtonId::Learn).release(ButtonId::Learn); }},
	    // SCALE held on the overview: the default root note's row flashes on its audition pad.
	    {"scale_held_root_flash", 21, 15, bit(K::SYNTH) | bit(K::MIDI) | bit(K::CV),
		 [](K) { return Steps{}.hold(ButtonId::Scale).release(ButtonId::Scale); }},
	    {"save_kit_row", 72, 15, bit(K::KIT),
		 [](K k) { return Steps{}.hold(ButtonId::Save).pad(kAudition, note_row(k, 1)).release(ButtonId::Save); }},
	    // The arrangement's sidebar: a status pad tapped twice mutes and unmutes its track, X_ENC held over it solos
	    // and unsolos, RECORD held over it arms it (the arming view until RECORD's release), and another's tap.
	    {"status_mute", 68, 14, bit(K::ARRANGEMENT), [](K) { return Steps{}.pad(kMute, 0).pad(kMute, 0); }},
	    {"status_solo", 68, 14, bit(K::ARRANGEMENT),
		 [](K) {
		     return Steps{}
			     .hold(ButtonId::XEnc)
			     .pad(kMute, 0)
			     .release(ButtonId::XEnc)
			     .hold(ButtonId::XEnc)
			     .pad(kMute, 0)
			     .release(ButtonId::XEnc);
	     }},
	    {"status_record_arm", 68, 14, bit(K::ARRANGEMENT),
		 [](K) { return Steps{}.hold(ButtonId::Record).pad(kMute, 0).release(ButtonId::Record).pad(kMute, 0); }},
	    // RECORD held past its 500 ms opens the record-arming view: an audition pad waits while it is open, the
	    // overview's shortcut still selects, and RECORD's release ends it, the audition pad sounding its track again.
	    {"status_record_hold", 68, 14, bit(K::ARRANGEMENT),
		 [](K) {
		     return Steps{}
			     .hold(ButtonId::Record)
			     .wait(600)
			     .pad(kAudition, 0)
			     .idle(130)
			     .release(ButtonId::Record)
			     .pad(kAudition, 0)
			     .pad(kLpfX, kLpfY);
	     }},
	    // The record-arming view open over the param editor: the editor's pads wait, then write after RECORD's release.
	    {"status_record_hold_editor", 68, 14, bit(K::ARRANGEMENT),
		 [](K k) { return editor(k).hold(ButtonId::Record).wait(600).pad(3, 3).release(ButtonId::Record).pad(3, 3); }},
	    // The record-arming view open: CLIP, SESSION and KEYBOARD wait for RECORD's release. A regression pin: it
	    // passes on a scene that never ran the arming view too, both sides leaving nothing while RECORD is held.
	    {"status_record_hold_leaves", 68, 14, bit(K::ARRANGEMENT),
		 [](K) {
		     return Steps{}
			     .hold(ButtonId::Record)
			     .wait(600)
			     .tap(ButtonId::Clip)
			     .tap(ButtonId::Session)
			     .tap(ButtonId::Keyboard)
			     .release(ButtonId::Record);
	     }},
	    // A row auditioned before RECORD's 500 ms: they open no arming view, then or after the audition ends (they come
	    // once), so the next audition sounds. A regression pin: it passes on a scene that never ran the arming view
	    // too.
	    {"status_record_hold_audition", 68, 14, bit(K::ARRANGEMENT),
		 [](K) {
		     return Steps{}
			     .hold(ButtonId::Record)
			     .wait(200)
			     .down(kAudition, 0)
			     .wait(500)
			     .up(kAudition, 0)
			     .idle(200)
			     .pad(kAudition, 1)
			     .release(ButtonId::Record);
	     }},
	    {"status_in_editor", 68, 14, bit(K::ARRANGEMENT), [](K k) { return editor(k).pad(kMute, 0); }},
	    // A row's audition held: the main pads, the velocity shortcut and the select encoder do nothing; its own status
	    // pad does nothing, another's mutes.
	    {"audition_held_main_pads", 55, 14, bit(K::ARRANGEMENT),
		 [](K) {
		     return Steps{}
			     .down(kAudition, 0)
			     .pad(kLpfX, kLpfY)
			     .pad(kVelocityX, kVelocityY)
			     .turn(EncoderRole::Select, 1)
			     .up(kAudition, 0);
	     }},
	    {"audition_held_status", 104, 14, bit(K::ARRANGEMENT),
		 [](K) { return Steps{}.down(kAudition, 0).pad(kMute, 0).pad(kMute, 1).up(kAudition, 0); }},
	    // A row's audition held: CLIP, SESSION and KEYBOARD leave nothing, the audition still held after them.
	    {"audition_held_leaves", 71, 14, bit(K::ARRANGEMENT),
		 [](K) {
		     return Steps{}
			     .down(kAudition, 0)
			     .tap(ButtonId::Clip)
			     .tap(ButtonId::Session)
			     .tap(ButtonId::Keyboard)
			     .up(kAudition, 0);
	     }},
	    {"audition_in_editor", 71, 14, bit(K::ARRANGEMENT), [](K k) { return editor(k).pad(kAudition, 0); }},
	    // An empty row's audition press: the arranger's own path takes it, as on `main`.
	    {"audition_empty_row", 71, 14, bit(K::ARRANGEMENT), [](K) { return Steps{}.pad(kAudition, 7); }},
	    // The editor scrolled past the arrangement's length and zoomed out past its widest zoom.
	    {"scroll_zoom_limits", 87, 14, bit(K::ARRANGEMENT),
		 [](K k) {
		     Steps s = editor(k).hold(ButtonId::XEnc);
		     for (int i = 0; i < 12; ++i) {
			     s.turn(EncoderRole::Horizontal, -1);
		     }
		     s.release(ButtonId::XEnc);
		     for (int i = 0; i < 6; ++i) {
			     s.turn(EncoderRole::Horizontal, 1);
		     }
		     return s;
	     }},
	    // Entries, exits and undo.
	    {"exit_clip", 26, 17, kAll, [](K) { return Steps{}.tap(ButtonId::Clip).idle(600); }},
	    {"exit_session", 23, 17, kAll, [](K) { return Steps{}.tap(ButtonId::Session).idle(600); }},
	    {"exit_session_and_back", 10, 17, kClips,
		 [](K) { return Steps{}.tap(ButtonId::Session).idle(600).tap(ButtonId::Clip).idle(600); }},
	    {"exit_keyboard", 24, 17, kAll & ~bit(K::AUDIO), [](K) { return Steps{}.tap(ButtonId::Keyboard).idle(100); }},
	    {"shift_clip_to_overview", 25, 17, kAll, [](K k) { return editor(k).then(to_overview()); }},
	    {"shift_session_to_overview", 22, 17, kAll,
		 [](K k) { return editor(k).chord(ButtonId::Shift, ButtonId::Session); }},
	    {"held_pad_through_exit", 23, 17, kAll,
		 [](K k) { return editor(k).down(4, 3).tap(ButtonId::Clip).tap(ButtonId::Session).up(4, 3); }},
	    {"held_pad_to_overview", 54, 17, kAll, [](K k) { return editor(k).down(4, 3).then(to_overview()).up(4, 3); }},
	    {"undo_reentry", 42, 17, kClips,
		 [](K k) { return editor(k).pad(4, 3).tap(ButtonId::Clip).idle(600).tap(ButtonId::Back).idle(600); }},
	    {"undo_from_overview", 42, 17, kAll,
		 [](K k) { return editor(k).pad(4, 3).then(to_overview()).tap(ButtonId::Back); }},
	    {"entry_from_clip_view", 18, 17, kClips,
		 [](K) { return Steps{}.tap(ButtonId::Clip).idle(600).tap(ButtonId::Clip).idle(600); }},
	    {"entry_from_keyboard", 18, 17, kAll & ~bit(K::AUDIO),
		 [](K) { return Steps{}.tap(ButtonId::Keyboard).idle(100).tap(ButtonId::Keyboard).idle(600); }},
	    {"type_changed_away", 2, 17, bit(K::SYNTH),
		 [](K k) { return editor(k).tap(ButtonId::Clip).tap(ButtonId::Midi).tap(ButtonId::Clip); }},
	    // Another drum auditioned in the clip view while a kit row's param editor waits under it: the view, back, keeps
	    // the param and the drum the clip view selected, as legacy resets only while it is the UI in use.
	    {"drum_changed_away", 2, 17, bit(K::KIT),
		 [](K k) {
		     return editor(k).tap(ButtonId::Clip).pad(kAudition, note_row(k, 1)).tap(ButtonId::Clip).idle(600);
	     }},
	    {"kit_selection_sets_affect_entire", 3, 17, bit(K::KIT_AFFECT_ENTIRE),
		 [](K k) { return editor(k).tap(ButtonId::Clip).tap(ButtonId::AffectEntire).tap(ButtonId::Clip); }},
	    {"playback_begun", 16, 15, kNoteEditor,
		 [](K k) { return note_editor(k).tap(ButtonId::Play).idle(300).tap(ButtonId::Play); }},
	};
	return g;
}

/// @brief The cells `main` decides where `next`'s legacy differs, each tied to its snapshot on `main`.
struct DecidedCell {
	std::string_view gesture;
	K in;
	std::string_view emulator;
};
constexpr std::array kDecidedCells{
    // The first expression-pad press selects PITCH BEND's lane on `main`; legacy selects nothing.
    DecidedCell{"expression_shortcut", K::CV, "a01-automation-cv:shortcut_14_7"},
};

/// @brief Every gesture in every context it applies to, named `<gesture> <context>`.
inline std::vector<LedgerCase> cell_cases() {
	std::vector<LedgerCase> out;
	for (const Gesture& g : gestures()) {
		for (const K k : kContexts) {
			if ((g.contexts & bit(k)) == 0) {
				continue;
			}
			const Steps steps = g.steps(k);
			uint8_t task = task_for(k, g.task);
			// A CV clip's param editor is entered by the select walk, which its task ports.
			if (k == K::CV && !steps.s.empty() && steps.s.front() == editor(K::CV).s.front()) {
				task = std::max<uint8_t>(task, 13);
			}
			LedgerCase lc{.c = {.name = std::format("{} {}", g.name, context_name(k)), .steps = steps.s},
			              .song = k,
			              .ledger_row = g.row,
			              .task = task};
			for (const DecidedCell& d : kDecidedCells) {
				if (d.gesture == g.name && d.in == k) {
					lc.emulator = d.emulator;
				}
			}
			out.push_back(std::move(lc));
		}
	}
	return out;
}

inline void automate_lpf();
inline void select_midi_drum();
inline void select_gate_drum();

/// @brief The cases a context or a song of their own pins: a kit with no row selected, and a lane automated before
///        the view opens.
inline std::vector<LedgerCase> own_song_cases() {
	std::vector<LedgerCase> out;
	// A kit with neither a row selected nor affect-entire on: every pad absent, the permanent popup, a pad selecting
	// nothing.
	out.push_back({.c = {.name = "overview kit_no_row", .steps = Steps{}.idle(100).s},
	               .song = K::KIT_NO_ROW,
	               .ledger_row = 121,
	               .task = 11});
	out.push_back({.c = {.name = "overview_absent_shortcut kit_no_row", .steps = Steps{}.pad(kLpfX, kLpfY).s},
	               .song = K::KIT_NO_ROW,
	               .ledger_row = 121,
	               .task = 11});
	// An automated lane's editor: its bars, and the value its screen shows (the knobs' position stopped, the lane's
	// value now playing).
	out.push_back({.c = {.name = "automated_lane_value synth",
	                     .steps = Steps{}.pad(kLpfX, kLpfY).idle(300).then(to_overview()).s},
	               .song = K::SYNTH,
	               .ledger_row = 126,
	               .task = 11,
	               .prepare = automate_lpf});
	// A kit's MIDI or gate drum has no lanes: the param the clip had selected stays selected, its lane drawn black and
	// its screen clear.
	out.push_back({.c = {.name = "midi_drum_selected kit_row", .steps = Steps{}.idle(100).pad(4, 3).s},
	               .song = K::KIT,
	               .ledger_row = 121,
	               .task = 12,
	               .prepare = select_midi_drum,
	               .start_mode = 'p'});
	out.push_back({.c = {.name = "gate_drum_selected kit_row", .steps = Steps{}.idle(100).pad(kLpfX, kLpfY).s},
	               .song = K::KIT,
	               .ledger_row = 121,
	               .task = 12,
	               .prepare = select_gate_drum,
	               .start_mode = 'p'});
	return out;
}

/// @brief The cases pinned for the fixes the lane proposed, by behaviour; the completeness ledger maps each to its
///        Q-row.
inline std::vector<LedgerCase> fix_cases() {
	std::vector<LedgerCase> out;
	auto add = [&](std::string name, K song, int row, uint8_t task, Steps steps) {
		out.push_back({.c = {.name = std::move(name), .steps = std::move(steps.s)},
		               .song = song,
		               .ledger_row = row,
		               .task = task});
	};
	// The menu's value write over the param editor after a ramped range: the lane's nodes after each write, and the
	// value each lane plays (a select turn over a held pad is the editor's gold turn, not the menu's scalar write).
	// The menu view reaches the scene through the root view's members.
	add("menu_write_over_editor_steps", K::SYNTH, 300, 18,
	    editor(K::SYNTH)
	        .then(range())
	        .then(menu_view())
	        .turn(EncoderRole::Select, 3)
	        .down(5, 3)
	        .turn(EncoderRole::Select, -2)
	        .up(5, 3)
	        .down(8, 5)
	        .down(12, 5)
	        .turn(EncoderRole::Select, 2)
	        .up(12, 5)
	        .up(8, 5)
	        .tap(ButtonId::Back));
	// The gold knobs under the menu view, the editor's own: a turn with nothing held (the value at the play position),
	// then one over a pad held past the hold time (its column's step). The knobs' indicator levels after each.
	add("menu_view_gold_turns_are_the_editors", K::SYNTH, 300, 18,
	    editor(K::SYNTH)
	        .then(menu_view())
	        .turn(EncoderRole::GoldUpper, 3)
	        .down(4, 3)
	        .wait(600)
	        .turn(EncoderRole::GoldLower, -2)
	        .up(4, 3)
	        .turn(EncoderRole::GoldUpper, -1)
	        .tap(ButtonId::Back));
	// The same turns with the view current: the knobs' indicator levels after each, as legacy's editor sets them.
	add("editor_gold_turns_show_the_knobs", K::SYNTH, 300, 18,
	    editor(K::SYNTH)
	        .turn(EncoderRole::GoldUpper, 3)
	        .down(4, 3)
	        .wait(600)
	        .turn(EncoderRole::GoldLower, -2)
	        .up(4, 3)
	        .turn(EncoderRole::GoldUpper, -1));
	// A range held: its fill, then each gold knob on its own end. The left ring on the first end, the right on the
	// last, after each.
	add("range_gold_turns_show_both_ends", K::SYNTH, 300, 18,
	    editor(K::SYNTH)
	        .down(2, 2)
	        .down(9, 6)
	        .wait(600)
	        .turn(EncoderRole::GoldUpper, 2)
	        .turn(EncoderRole::GoldLower, -3)
	        .up(9, 6)
	        .up(2, 2));
	// The same range under the menu view, whose screen never draws the lane: the two ends stay on the rings.
	add("menu_view_range_shows_both_ends", K::SYNTH, 300, 18,
	    editor(K::SYNTH)
	        .then(menu_view())
	        .down(2, 2)
	        .down(9, 6)
	        .wait(600)
	        .turn(EncoderRole::GoldUpper, 2)
	        .up(9, 6)
	        .up(2, 2)
	        .tap(ButtonId::Back));
	// A pad held past the hold time and turned, then the note editor entered over it from its row's audition: the
	// editor's presses end with the entry, out of the param editor before the selection's refresh, so the rings go to
	// the knobs' own params.
	add("note_editor_entry_ends_a_held_pad", K::SYNTH, 300, 18,
	    editor(K::SYNTH)
	        .pad(3, 1)
	        .down(4, 3)
	        .wait(600)
	        .turn(EncoderRole::GoldLower, -2)
	        .down(kAudition, note_row(K::SYNTH, 0))
	        .pad(kVelocityX, kVelocityY)
	        .up(kAudition, note_row(K::SYNTH, 0))
	        .up(4, 3));
	// Pad selection: on (the first column's middle), a column, a turn on it, a range of two columns and a turn on its
	// first end, then off (the knobs' own position). The rings after each.
	add("pad_selection_shows_the_column_and_range", K::SYNTH, 300, 18,
	    editor(K::SYNTH)
	        .pad(3, 1)
	        .pad(10, 6)
	        .shift_pad(kPadSelectionX, kPadSelectionY)
	        .pad(5, 4)
	        .turn(EncoderRole::GoldUpper, 2)
	        .down(3, 1)
	        .down(10, 1)
	        .up(10, 1)
	        .up(3, 1)
	        .turn(EncoderRole::GoldLower, -2)
	        .shift_pad(kPadSelectionX, kPadSelectionY));
	// A ramp under the menu view, then taps on columns away from the playhead: while the song plays each write arms
	// the automation timer, whose run under the menu puts the rings back on the knobs' value, as `main`'s does.
	add("menu_view_timer_puts_the_rings_back", K::SYNTH, 300, 18,
	    editor(K::SYNTH)
	        .down(0, 0)
	        .down(15, 7)
	        .up(15, 7)
	        .up(0, 0)
	        .then(menu_view())
	        .pad(4, 3)
	        .wait(100)
	        .pad(9, 5)
	        .wait(100)
	        .tap(ButtonId::Back));
	// A gold knob over a held note in the note editor: a region write while the automation view is the root.
	add("knob_write_in_note_editor_over_held_note_steps", K::SYNTH, 300, 15,
	    note_editor(K::SYNTH).down(2, 6).wait(600).turn(EncoderRole::GoldUpper, 3).up(2, 6));
	// One pad's write, then two undos: the undo depth and the lane after each.
	add("single_pad_write_undoes_in_one_step", K::SYNTH, 301, 12,
	    editor(K::SYNTH).pad(4, 3).tap(ButtonId::Back).tap(ButtonId::Back));
	// A range held past the hold time, its second pad let go, the knobs turned: no stale end edited.
	add("range_release_then_knob_leaves_no_stale_end", K::SYNTH, 302, 12,
	    editor(K::SYNTH)
	        .down(2, 1)
	        .wait(600)
	        .down(10, 6)
	        .wait(600)
	        .up(10, 6)
	        .turn(EncoderRole::GoldUpper, 2)
	        .turn(EncoderRole::GoldLower, -2)
	        .up(2, 1)
	        .turn(EncoderRole::GoldUpper, 1));
	return out;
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
	on->getNoteRow()->notes.clear();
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

/// @brief The cases `main` decides, each tied to the snapshot recorded on `main` that decides it: the velocity fold
///        and the unfolded note editor's changes, and where `next`'s legacy draws what `main` does not.
inline std::vector<LedgerCase> main_cases() {
	std::vector<LedgerCase> out;
	auto add = [&](std::string name, K song, int row, uint8_t task, std::string_view emulator, Steps steps,
	               void (*prepare)() = nullptr) {
		out.push_back({.c = {.name = std::move(name), .steps = std::move(steps.s)},
		               .song = song,
		               .ledger_row = row,
		               .task = task,
		               .emulator = emulator,
		               .prepare = prepare});
	};
	// The unfolded note editor where `main` changed it.
	add("note_ramp", K::SYNTH, 171, 15, "a01-automation-notes:ramp",
	    note_editor(K::SYNTH).down(2, 2).down(14, 6).up(14, 6).up(2, 2));
	add("note_midpoint_stale_default", K::SYNTH, 170, 15, "a01-automation-notes:midpoint",
	    note_editor(K::SYNTH).down(2, 7).down(2, 6).up(2, 6).up(2, 7));
	add("note_blurred_adjust", K::SYNTH, 174, 15, "a01-automation-notes",
	    note_editor(K::SYNTH).hold(ButtonId::XEnc).turn(EncoderRole::Horizontal, 1).release(ButtonId::XEnc).pad(1, 6));
	add("note_square_highest_velocity", K::KIT, 177, 15, "a01-automation-notes:editor", note_editor(K::KIT));
	// The fold.
	// The fold cases replay the scripts' own presses on their songs (`main_kit_song`, `main_synth_song`), so the
	// frames show the values `main` shows at each snapshot on the same pads.
	add("fold_toggle_synth", K::SYNTH, 191, 16, "a01-automation-fold:synth_folded", main_synth_fold(SynthFold::Folded),
	    main_synth_song);
	// The script's first part: row 3's velocity shortcut with its audition held, AFFECT ENTIRE.
	add("fold_toggle_with_audition", K::SYNTH, 191, 16, "a01-automation-fold:synth_toggled",
	    Steps{}
	        .down(kAudition, note_row(K::SYNTH, 1))
	        .pad(kVelocityX, kVelocityY)
	        .tap(ButtonId::AffectEntire)
	        .up(kAudition, note_row(K::SYNTH, 1)),
	    main_synth_song);
	add("fold_fine_tune", K::SYNTH, 202, 16, "a01-automation-fold:synth_fold_fine", main_synth_fold(SynthFold::Fine),
	    main_synth_song);
	add("fold_entry_kit", K::KIT_AFFECT_ENTIRE, 192, 16, "a01-automation-kit-entire:fold_kit_folded",
	    main_kit_fold(KitFold::Folded), main_kit_song);
	add("fold_step_press", K::KIT_AFFECT_ENTIRE, 200, 16, "a01-automation-kit-entire:fold_scale_held",
	    main_kit_fold(KitFold::ScaleHeld), main_kit_song);
	add("fold_cross_row_scale", K::KIT_AFFECT_ENTIRE, 200, 16, "a01-automation-kit-entire:fold_scale_row1_value",
	    main_kit_fold(KitFold::ScaleReleased), main_kit_song);
	add("fold_empty_column", K::KIT_AFFECT_ENTIRE, 197, 16, "a01-automation-kit-entire:fold_empty_column",
	    main_kit_fold(KitFold::EmptyColumn), main_kit_song);
	add("fold_column_midpoint", K::KIT_AFFECT_ENTIRE, 199, 16, "a01-automation-kit-entire:fold_two_pads_held",
	    main_kit_fold(KitFold::TwoPadsHeld), main_kit_song);
	// Ours moves the column once (the scripts' differences list it): the frame shows 101 where `main`'s snapshot shows
	// 102.
	add("fold_two_pads_one_column_fine_tune", K::KIT_AFFECT_ENTIRE, 202, 16,
	    "a01-automation-kit-entire:fold_two_pads_fine", main_kit_fold(KitFold::TwoPadsFine), main_kit_song);
	add("fold_toggle_kit_audition_held", K::KIT_AFFECT_ENTIRE, 191, 16,
	    "a01-automation-kit-entire:fold_toggle_audition_held", main_kit_fold(KitFold::ToggleAuditionHeld),
	    main_kit_song);
	add("fold_ramp", K::KIT_AFFECT_ENTIRE, 198, 16, "a01-automation-kit-entire:fold_ramp13_held",
	    main_kit_fold(KitFold::RampHeld), main_kit_song);
	add("fold_unfold_in_editor", K::KIT_AFFECT_ENTIRE, 191, 16, "a01-automation-kit-entire:fold_kit_unfolded",
	    main_kit_fold(KitFold::Unfolded), main_kit_song);
	add("fold_ramp_rounding", K::KIT_AFFECT_ENTIRE, 205, 16, "a01-automation-kit-entire:fold_ramp13_step7",
	    main_kit_fold(KitFold::Step7), main_kit_song);
	// Where `next`'s legacy draws what `main` does not.
	add("cv_first_expression_press_selects_lane", K::CV, 210, 11, "a01-automation-cv:shortcut_14_7",
	    Steps{}.pad(kBendX, kBendY));
	add("cv_lane_range_value_line", K::CV, 211, 12, "a01-automation-cv:lane0_range", editor(K::CV).then(range()));
	add("cv_select_push_opens_cv_menu", K::CV, 212, 13, "a01-automation-cv:menu",
	    Steps{}.tap(ButtonId::SelectEnc).tap(ButtonId::Back));
	add("cleared_lane_draws_nothing", K::SYNTH, 213, 12, "a01-automation-synth:cleared",
	    editor(K::SYNTH).pad(4, 3).chord(ButtonId::XEnc, ButtonId::Back));
	add("kit_entire_unautomated_param_bars", K::KIT_AFFECT_ENTIRE, 214, 11, "a01-automation-kit-entire:entire_res",
	    Steps{}.pad(kLpfX, 6));
	add("arrangement_cross_screen_led", K::ARRANGEMENT, 215, 14, "a01-automation-arrangement:cleared",
	    editor(K::ARRANGEMENT).tap(ButtonId::CrossScreen).then(to_overview()));
	add("note_editor_title_and_leds", K::SYNTH, 216, 15, "sm31-automation-note-editor:note_editor",
	    note_editor(K::SYNTH));
	add("audio_first_windows", K::AUDIO, 217, 11, "a01-automation-audio:song", Steps{}.idle(900));
	return out;
}

/// @brief A seeded walk's gestures, each the task that ports it: a walk runs over the gestures of every task up to
///        the one it is run for, so its alphabet grows as the tasks land.
struct WalkGesture {
	uint8_t task;
	diff::Gesture steps;
};

inline std::vector<WalkGesture> walk_alphabet(K k) {
	std::vector<WalkGesture> out;
	auto add = [&](uint8_t task, Steps s) { out.push_back({task_for(k, task), std::move(s.s)}); };
	add(11, Steps{}.pad(kLpfX, kLpfY));
	add(11, Steps{}.pad(kPanX, kPanY));
	add(11, to_overview());
	add(11, Steps{}.turn(EncoderRole::GoldUpper, 1));
	add(11, Steps{}.turn(EncoderRole::Vertical, 1));
	add(12, Steps{}.pad(3, 2));
	add(12, Steps{}.pad(11, 6));
	// Where the note editor is reachable the walk holds no second pad: there a second pad is the ramp (another column)
	// or the midpoint (the same column), which `main` decides and this tree's legacy computes otherwise (ledger rows
	// 171 and 170), so every frame after either would differ. Their own cases and the parity sweep cover them.
	const bool note_editor_reachable = k != K::AUDIO && k != K::ARRANGEMENT && k != K::KIT_AFFECT_ENTIRE;
	if (!note_editor_reachable) {
		add(12, range());
	}
	add(12, Steps{}.down(7, 4).wait(600).turn(EncoderRole::GoldLower, -2).up(7, 4));
	add(12, interpolation_toggle());
	add(12, Steps{}.shift_pad(kPadSelectionX, kPadSelectionY));
	add(12, Steps{}.turn(EncoderRole::Horizontal, 1));
	add(12, Steps{}.turn(EncoderRole::Horizontal, -1));
	add(12, Steps{}.hold(ButtonId::YEnc).turn(EncoderRole::Horizontal, 1).release(ButtonId::YEnc));
	add(13, Steps{}.turn(EncoderRole::Select, 1));
	add(13, Steps{}.turn(EncoderRole::Select, -1));
	if (note_editor_reachable) {
		add(15, note_editor(k));
		add(15, Steps{}.pad(2, 5));
	}
	add(17, Steps{}.tap(ButtonId::Back));
	add(17, Steps{}.tap(ButtonId::Clip).idle(600));
	return out;
}

/// @brief The seeded walks: seeds 1-8, 200 gestures each, the contexts in turn, over the gestures of every task up to
///        @p through_task.
inline std::vector<LedgerCase> walks(uint8_t through_task) {
	std::vector<LedgerCase> out;
	for (uint64_t seed = 1; seed <= 8; ++seed) {
		const K k = kContexts[(seed - 1) % kContexts.size()];
		std::vector<diff::Gesture> alphabet;
		for (WalkGesture& g : walk_alphabet(k)) {
			if (g.task <= through_task) {
				alphabet.push_back(std::move(g.steps));
			}
		}
		diff::Case c = diff::random_walk(std::format("walk {}", context_name(k)), seed, alphabet, 200);
		out.push_back({.c = std::move(c), .song = k, .ledger_row = 400, .task = 17});
	}
	return out;
}

/// @brief The written cases: the cells, the fixes' cases and the cases `main` decides.
inline std::vector<LedgerCase> ledger_cases() {
	std::vector<LedgerCase> out = cell_cases();
	std::ranges::move(own_song_cases(), std::back_inserter(out));
	std::ranges::move(fix_cases(), std::back_inserter(out));
	std::ranges::move(main_cases(), std::back_inserter(out));
	return out;
}

/// @brief The written cases in two halves, @p half 0 or 1, each run in a spec file of its own: together they are
///        `ledger_cases()`, in its order.
inline std::vector<LedgerCase> ledger_cases_half(size_t half) {
	std::vector<LedgerCase> all = ledger_cases();
	const size_t mid = all.size() / 2;
	if (half == 0) {
		all.erase(all.begin() + static_cast<std::ptrdiff_t>(mid), all.end());
	}
	else {
		all.erase(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(mid));
	}
	return all;
}

/// @return How many of @p cases are the root view's own (`kRootViewTask`).
inline size_t root_view_case_count(std::span<const LedgerCase> cases);

/// @brief The seeded walks over every ported gesture.
inline std::vector<LedgerCase> walk_cases() {
	return walks(17);
}

/// @brief Every case: the written cases and the walks.
inline std::vector<LedgerCase> all_cases() {
	std::vector<LedgerCase> out = ledger_cases();
	std::ranges::move(walk_cases(), std::back_inserter(out));
	return out;
}

/// @brief The context `automation::context_text` reads for a case of @p k.
inline std::string_view expected_context(K k) {
	switch (k) {
	case K::SYNTH:
		return "synth";
	case K::KIT:
		return "kit";
	case K::KIT_AFFECT_ENTIRE:
		return "kit_entire";
	case K::MIDI:
		return "midi";
	case K::CV:
		return "cv";
	case K::AUDIO:
		return "audio";
	case K::ARRANGEMENT:
		return "arr";
	case K::KIT_NO_ROW:
		return "kit";
	}
	return "";
}

/// @brief The ledger's rows for the fixes' cases.
constexpr int kFirstFixRow = 300;
constexpr int kLastFixRow = 305;

/// @brief The last task whose cases run against the scene.
constexpr uint8_t kPortedThrough = 18;

/// @brief The task whose cases needed the root view's shell (the menu over the view, the settings the global controls
///        push, the rename scene pushed on it): their frozen frames are the root view's own.
constexpr uint8_t kRootViewTask = 18;
/// The root-view cases whose digest carries the knobs' indicator levels.
constexpr std::array<std::string_view, 7> kKnobCases{
    "note_editor_entry_ends_a_held_pad",  "menu_view_gold_turns_are_the_editors",
    "editor_gold_turns_show_the_knobs",   "range_gold_turns_show_both_ends",
    "menu_view_range_shows_both_ends",    "pad_selection_shows_the_column_and_range",
    "menu_view_timer_puts_the_rings_back"};

/// @brief Whether a case runs against the scene: its task has landed.
inline bool ported(const LedgerCase& lc) {
	return lc.task <= kPortedThrough;
}

/// @brief The ledger row a CV clip's param editor screen stands for: `next`'s legacy draws it blank for an expression
///        lane the walk selected, where `main` draws the param's three lines (a01-automation-cv's walk snapshots).
constexpr uint16_t kCvEditorScreenRow = 218;

/// @brief The D-row of the MIDI walk's editor screen on CC 119 after a pad held in another CC's editor, stopped: a
///        player fix gives CC 119 the value `main` shows, which legacy's frozen frames lacked (`refrozen`).
constexpr uint16_t kHeldCcValueRow = 301;

/// @brief What a case leaves out of the comparison: a CV clip's screen while a param editor its select turn walked into
///        is on it.
inline diff::Mask mask_of(const LedgerCase& lc) {
	diff::Mask mask = lc.c.mask;
	// A walk that leaves the view leaves it for another root, legacy's on both sides, which that root's own specs
	// compare: a walk compares the view, its exits and its returns.
	if (lc.c.name.starts_with("walk ")) {
		mask.skip_when = " mode=- ";
	}
	const diff::Step walk_step = editor(K::CV).s.front();
	// The menu view seats the editor on the menu's param, an expression lane on a CV clip.
	if (lc.song == K::CV
	    && (std::ranges::find(lc.c.steps, walk_step) != lc.c.steps.end() || lc.c.name.starts_with("menu_view"))) {
		mask.oled_d_row = kCvEditorScreenRow;
		mask.oled_when = " mode=p ";
	}
	return mask;
}

/// @brief A case's name for one run: stopped or playing.
inline std::string run_name(std::string_view name, bool playing) {
	return std::format("{} ({})", name, playing ? "playing" : "stopped");
}

// ---- The frozen frames: each case's reference, legacy's or the scene's ----

/// @brief Where every case's frozen frames are, one file a run (`tests/golden/README.md`).
inline std::filesystem::path oracle_dir() {
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "automation_oracle" / "cases";
}

/// @brief The file in `oracle_dir` that names each frozen file's side and, for the scene's, its evidence.
inline constexpr std::string_view kReferenceFile = "reference.tsv";

/// @brief The frozen frames of the run @p name, or none when there is no such file or it does not decode.
inline std::optional<std::vector<diff::Frame>> frozen(std::string_view name) {
	const std::optional<std::string> text = diff::read_file(oracle_dir() / diff::frozen_file_name(name));
	return text ? diff::frozen_decode(*text) : std::nullopt;
}

/// @brief The side a case's frames are frozen from.
enum class FrozenFrom : uint8_t {
	Legacy,   ///< legacy's view, recorded while it stood: it is the reference
	Scene,    ///< the scene, recorded on its own shell before it was the root
	RootView, ///< the scene through its root view
};

/// @brief Where a case's frozen frames come from, and what makes them the reference.
struct FrozenReference {
	FrozenFrom from = FrozenFrom::Legacy;
	/// For the scene's: the snapshot recorded on `main` that decides the case, or the ledger row the scene's frames
	/// stand for where `next`'s legacy draws what `main` does not; for legacy's, the fix row a fixes' case pins.
	std::string evidence;
};

/// @brief The upstream `main` the emulator snapshots that decide a case were recorded on.
inline constexpr std::string_view kMainImage = "main b6d9dafcd";

/// @brief Whether @p lc's model is the scene's because a display makes no lane: `main`'s and legacy's overview make a
///        kit row's expression set as they draw its pads, so a note added after it writes the note's expression nodes;
///        the scene's display makes nothing, so its add writes none (the saved song differs, nothing audible).
inline bool display_makes_nothing(const LedgerCase& lc) {
	return lc.c.name == "note_add_empty kit_row" || lc.c.name == "note_held_audition_encoders kit_row"
	       || lc.c.name == "walk kit_row seed 2";
}

/// @brief Whether @p lc's frozen frames are the scene's alone, which legacy's live run is not checked against: a case
///        `main` decides, or one whose model the scene's pure display decides.
inline bool scene_decides(const LedgerCase& lc) {
	return lc.main_decides() || display_makes_nothing(lc);
}

/// @brief Where @p lc's frozen frames come from: the scene's where `main` decides the case, sidebar and all (`next`'s
///        legacy draws an audition held through the velocity fold pressed, where `main` and the scene keep the note
///        editor's blink); the root view's where it draws a CV clip's walked param editor as `main` does and legacy
///        draws it blank (row 218); legacy's otherwise.
inline FrozenReference frozen_reference(const LedgerCase& lc) {
	const FrozenFrom scene = lc.task == kRootViewTask ? FrozenFrom::RootView : FrozenFrom::Scene;
	FrozenReference ref;
	if (lc.main_decides()) {
		ref = {.from = scene,
		       .evidence = std::format("emulator {} on {}, to confirm at the flip", lc.emulator, kMainImage)};
		if (lc.song == K::KIT_AFFECT_ENTIRE && lc.c.name.starts_with("fold_")) {
			// The script's kit row draws its audition pad (1,1,1) on both images, so it shows no blink.
			ref.evidence += "; the selected row's blink rests on a01-automation-fold's synth snapshots and main's "
			                "drawAuditionSquare order (the note editor's arm before the pressed one)";
		}
		return ref;
	}
	if (display_makes_nothing(lc)) {
		return {.from = scene,
		        .evidence = "fixed: a display makes no lane; main's overview makes the kit row's expression set, "
		                    "which the note's add then writes"};
	}
	if (mask_of(lc).oled_d_row == kCvEditorScreenRow) {
		return {.from = FrozenFrom::RootView,
		        .evidence =
		            std::format("ledger row {}, closed: the root view draws main's CV param editor and its gold "
		                        "knobs write the lane, as emulator a01-automation-cv on {} shows",
		                        kCvEditorScreenRow, kMainImage)};
	}
	if (lc.ledger_row >= kFirstFixRow && lc.ledger_row <= kLastFixRow) {
		ref.evidence = std::format("ledger row {}, fixed; legacy's frames carry it", lc.ledger_row);
	}
	return ref;
}

/// @brief The run whose legacy frames showed CC 119 at the value a player bug left it (`kHeldCcValueRow`): the root
///        view's frames of it are legacy's but for that screen.
constexpr std::string_view kHeldCcValueRun = "walk midi seed 4 (stopped)";

/// @brief A run frozen again from the root view where an emulator probe on `main` showed its frozen frames wrong.
struct ProbedRun {
	std::string_view run;
	std::string_view evidence;
};

/// @brief A CV clip's range: `main`'s press grabs the clip's params at the range's end, which its screen shows after
///        the release.
constexpr std::string_view kCvRangeGrab =
    "fixed: a range's press points a CV clip's params at its end, as main's updateAutomationModPosition grabs them; "
    "emulator probe of range_write cv's steps on main b6d9dafcd shows the range's end (43) after the release";

/// @brief A held press's rings: `main` draws its screen straight, so the rings stay as the press set them.
constexpr std::string_view kHeldRings =
    "ledger row 300, fixed: a held press's rings stay as it set them, a range's on its two ends, as emulator probes of "
    "a held pad and a held range on main b6d9dafcd show, stopped and playing";

/// @brief A press while the song plays: `main` draws its value straight and keeps it, the rings too, until the
///        playhead changes the lane, where legacy's frames showed the playhead's value.
constexpr std::string_view kHeldPlaying =
    "ledger row 227, fixed: a press while the song plays shows its own value, held and after the release, its rings "
    "with it, until the playhead changes the lane, as the emulator probe t20d2/synth-play.txt on main b6d9dafcd shows";

/// @brief #5425's routes made only where something writes: a press, selection or release in the editor makes none,
///        and the route's lane shows at depth 0 until a write makes it.
constexpr std::string_view kRouteMadeByWrite =
    "#5425 (upstream-pr/5425 9bdd98940): the automation editor makes a route only where it writes "
    "(AutomationEditorLayoutModControllable::createParamForWrite); a press, a selection or a release makes none, and "
    "a route the clip lacks shows its name and depth 0 (ParamCollection::getValueToShow)";
/// @brief A press while the song plays (kHeldPlaying), and #5425's routes made only by a write (kRouteMadeByWrite).
constexpr std::string_view kHeldPlayingRouteMadeByWrite =
    "ledger row 227, fixed: a press while the song plays shows its own value, held and after the release, its rings "
    "with it, until the playhead changes the lane, as the emulator probe t20d2/synth-play.txt on main b6d9dafcd shows; "
    "then #5425 (upstream-pr/5425 9bdd98940): the automation editor makes a route only where it writes "
    "(AutomationEditorLayoutModControllable::createParamForWrite); a press, a selection or a release makes none, and "
    "a route the clip lacks shows its name and depth 0 (ParamCollection::getValueToShow)";

/// @brief #5425's layered editing, which `main` does not have: a control over automation edits the clip value and the
///        curve moves with it, and a stopped knob shows the clip value it edits.
constexpr std::string_view kLayeredEditing =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: a control over automation edits the clip value and the "
    "curve moves with it (ParamCollection::setValueFromControl, controlLayer CLIP); a stopped knob shows the clip "
    "value "
    "(View::setKnobIndicatorLevels)";

/// @brief A held press's rings (kHeldRings), then #5425's layered editing (kLayeredEditing).
constexpr std::string_view kHeldRingsLayered =
    "ledger row 300, fixed: a held press's rings stay as it set them, a range's on its two ends, as emulator probes of "
    "a held pad and a held range on main b6d9dafcd show, stopped and playing; then #5425 (upstream-pr/5425 "
    "9bdd98940), layered editing: a stopped knob shows the clip value it edits (View::setKnobIndicatorLevels)";

/// @brief A press while the song plays (kHeldPlaying), then #5425's layered editing (kLayeredEditing).
constexpr std::string_view kHeldPlayingLayered =
    "ledger row 227, fixed: a press while the song plays shows its own value, held and after the release, its rings "
    "with it, until the playhead changes the lane, as the emulator probe t20d2/synth-play.txt on main b6d9dafcd shows; "
    "then #5425 (upstream-pr/5425 9bdd98940), layered editing: a control over automation edits the clip value and the "
    "curve moves with it (ParamCollection::setValueFromControl, controlLayer CLIP)";

/// @brief #5425's layered editing in the automation editor: its encoders with no pad held edit as a gold knob.
constexpr std::string_view kLayeredEditor =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad held edit the "
    "clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)";

/// @brief #5425's layered editing (kLayeredEditing), the automation editor's encoders with it (kLayeredEditor).
constexpr std::string_view kLayeredEditingAndEditor =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: a control over automation edits the clip value and the "
    "curve moves with it (ParamCollection::setValueFromControl, controlLayer CLIP); a stopped knob shows the clip "
    "value "
    "(View::setKnobIndicatorLevels); the automation editor's encoders with no pad held edit the clip value as a gold "
    "knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)";

/// @brief kLayeredEditingAndEditor, and the editor's pins holding the whole value a curve has past the range.
constexpr std::string_view kLayeredEditingEditorAndPins =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: a control over automation edits the clip value and the "
    "curve moves with it (ParamCollection::setValueFromControl, controlLayer CLIP); a stopped knob shows the clip "
    "value (View::setKnobIndicatorLevels); the automation editor's encoders with no pad held edit the clip value as a "
    "gold knob (AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad); a pad's pins hold "
    "the whole value the curve has there, past the param's range (ParamCollection::holdRegionValue, "
    "AutoParam::holdValueForRegion)";

/// @brief A press while the song plays (kHeldPlaying), then #5425's editor encoders (kLayeredEditor).
constexpr std::string_view kHeldPlayingEditor =
    "ledger row 227, fixed: a press while the song plays shows its own value, held and after the release, its rings "
    "with it, until the playhead changes the lane, as the emulator probe t20d2/synth-play.txt on main b6d9dafcd shows; "
    "then #5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad held edit "
    "the clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)";

/// @brief kHeldPlayingLayered, then #5425's editor encoders (kLayeredEditor).
constexpr std::string_view kHeldPlayingLayeredEditor =
    "ledger row 227, fixed: a press while the song plays shows its own value, held and after the release, its rings "
    "with it, until the playhead changes the lane, as the emulator probe t20d2/synth-play.txt on main b6d9dafcd shows; "
    "then #5425 (upstream-pr/5425 9bdd98940), layered editing: a control over automation edits the clip value and the "
    "curve moves with it (ParamCollection::setValueFromControl, controlLayer CLIP); the automation editor's encoders "
    "with no pad held edit the clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)";

/// @brief #5425's region write keeping the clip value under the curve it automates.
constexpr std::string_view kRegionKeepsClipValue =
    "#5425 (upstream-pr/5425 9bdd98940): a region write leaving the lane automated plays its value as the "
    "curve's and keeps the clip value under it (AutoParam::setValueForRegion, "
    "setCurrentValueBasicForSetup), so a delete reveals the clip value and a stopped knob reads it";

/// @brief kLayeredEditor, then #5425's region write keeping the clip value (kRegionKeepsClipValue).
constexpr std::string_view kLayeredEditorRegion =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad "
    "held edit the clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, "
    "setValueFromControl); then #5425 (upstream-pr/5425 9bdd98940): a region write leaving the lane "
    "automated plays its value as the curve's and keeps the clip value under it "
    "(AutoParam::setValueForRegion, setCurrentValueBasicForSetup), so a delete reveals the clip value and "
    "a stopped knob reads it";

/// @brief kLayeredEditing, then #5425's region write keeping the clip value (kRegionKeepsClipValue).
constexpr std::string_view kLayeredEditingRegion =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: a control over automation edits the clip value "
    "and the curve moves with it (ParamCollection::setValueFromControl, controlLayer CLIP); a stopped "
    "knob shows the clip value (View::setKnobIndicatorLevels); then #5425 (upstream-pr/5425 9bdd98940): a "
    "region write leaving the lane automated plays its value as the curve's and keeps the clip value "
    "under it (AutoParam::setValueForRegion, setCurrentValueBasicForSetup), so a delete reveals the clip "
    "value and a stopped knob reads it";

/// @brief kLayeredEditingEditorAndPins, then #5425's region write keeping the clip value (kRegionKeepsClipValue).
constexpr std::string_view kLayeredEditingEditorAndPinsRegion =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: a control over automation edits the clip value "
    "and the curve moves with it (ParamCollection::setValueFromControl, controlLayer CLIP); a stopped "
    "knob shows the clip value (View::setKnobIndicatorLevels); the automation editor's encoders with no "
    "pad held edit the clip value as a gold knob "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad); a pad's pins "
    "hold the whole value the curve has there, past the param's range (ParamCollection::holdRegionValue, "
    "AutoParam::holdValueForRegion); then #5425 (upstream-pr/5425 9bdd98940): a region write leaving the "
    "lane automated plays its value as the curve's and keeps the clip value under it "
    "(AutoParam::setValueForRegion, setCurrentValueBasicForSetup), so a delete reveals the clip value and "
    "a stopped knob reads it";

/// @brief kHeldRingsLayered, then #5425's region write keeping the clip value (kRegionKeepsClipValue).
constexpr std::string_view kHeldRingsLayeredRegion =
    "ledger row 300, fixed: a held press's rings stay as it set them, a range's on its two ends, as "
    "emulator probes of a held pad and a held range on main b6d9dafcd show, stopped and playing; then "
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: a stopped knob shows the clip value it edits "
    "(View::setKnobIndicatorLevels); then #5425 (upstream-pr/5425 9bdd98940): a region write leaving the "
    "lane automated plays its value as the curve's and keeps the clip value under it "
    "(AutoParam::setValueForRegion, setCurrentValueBasicForSetup), so a delete reveals the clip value and "
    "a stopped knob reads it";

/// @brief Ledger row 300, fixed, then #5425's region write keeping the clip value (kRegionKeepsClipValue).
constexpr std::string_view kRow300Region =
    "ledger row 300, fixed; then #5425 (upstream-pr/5425 9bdd98940): a region write leaving the lane "
    "automated plays its value as the curve's and keeps the clip value under it "
    "(AutoParam::setValueForRegion, setCurrentValueBasicForSetup), so a delete reveals the clip value and "
    "a stopped knob reads it";

/// @brief The scene's cleared lane (emulator a01-automation-synth:cleared), then #5425's region write keeping the clip
/// value.
constexpr std::string_view kClearedSnapshotRegion =
    "emulator a01-automation-synth:cleared on main b6d9dafcd, to confirm at the flip; then #5425 "
    "(upstream-pr/5425 9bdd98940): a region write leaving the lane automated plays its value as the "
    "curve's and keeps the clip value under it (AutoParam::setValueForRegion, "
    "setCurrentValueBasicForSetup), so a delete reveals the clip value and a stopped knob reads it";

/// @brief #5425's stopped editor showing the clip value (79a4fd966, 84bb5bf7f).
constexpr std::string_view kStoppedShowsClipValue =
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)";

/// @brief kClearedSnapshotRegion, then #5425's stopped editor showing the clip value (kStoppedShowsClipValue).
constexpr std::string_view kClearedSnapshotRegionStopped =
    "emulator a01-automation-synth:cleared on main b6d9dafcd, to confirm at the flip; then #5425 "
    "(upstream-pr/5425 9bdd98940): a region write leaving the lane automated plays its value as the "
    "curve's and keeps the clip value under it (AutoParam::setValueForRegion, "
    "setCurrentValueBasicForSetup), so a delete reveals the clip value and a stopped knob reads it"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)";

/// @brief kHeldPlayingEditor, then #5425's final display rule (7b9b75b53, getValueToShow).
constexpr std::string_view kHeldPlayingEditorFollowed =
    "ledger row 227, fixed: a press while the song plays shows its own value, held and after the release, its rings "
    "with it, until the playhead changes the lane, as the emulator probe t20d2/synth-play.txt on main b6d9dafcd shows; "
    "then #5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad held edit "
    "the clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)"
    "; then #5425 (upstream-pr/5425 fc11877e8: 7b9b75b53): with no position selected a control shows the value "
    "playing only while the lane's clip plays its automation, else the clip value a turn edits, an unautomated "
    "lane its value (ParamCollection::getValueToShow, getValueForFollow); a param chosen from a menu shows it too "
    "(AutomationView::displayAutomation)";

/// @brief kHeldRingsLayeredRegionStopped, then #5425's final display rule (7b9b75b53, getValueToShow).
constexpr std::string_view kHeldRingsLayeredRegionStoppedFollowed =
    "ledger row 300, fixed: a held press's rings stay as it set them, a range's on its two ends, as "
    "emulator probes of a held pad and a held range on main b6d9dafcd show, stopped and playing; then "
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: a stopped knob shows the clip value it edits "
    "(View::setKnobIndicatorLevels); then #5425 (upstream-pr/5425 9bdd98940): a region write leaving the "
    "lane automated plays its value as the curve's and keeps the clip value under it "
    "(AutoParam::setValueForRegion, setCurrentValueBasicForSetup), so a delete reveals the clip value and "
    "a stopped knob reads it"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)"
    "; then #5425 (upstream-pr/5425 fc11877e8: 7b9b75b53): with no position selected a control shows the value "
    "playing only while the lane's clip plays its automation, else the clip value a turn edits, an unautomated "
    "lane its value (ParamCollection::getValueToShow, getValueForFollow); a param chosen from a menu shows it too "
    "(AutomationView::displayAutomation)";

/// @brief kHeldRings, then #5425's stopped editor showing the clip value (kStoppedShowsClipValue).
constexpr std::string_view kHeldRingsStopped =
    "ledger row 300, fixed: a held press's rings stay as it set them, a range's on its two ends, as emulator probes of "
    "a held pad and a held range on main b6d9dafcd show, stopped and playing"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)";

/// @brief kHeldRingsLayeredRegion, then #5425's stopped editor showing the clip value (kStoppedShowsClipValue).
constexpr std::string_view kHeldRingsLayeredRegionStopped =
    "ledger row 300, fixed: a held press's rings stay as it set them, a range's on its two ends, as "
    "emulator probes of a held pad and a held range on main b6d9dafcd show, stopped and playing; then "
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: a stopped knob shows the clip value it edits "
    "(View::setKnobIndicatorLevels); then #5425 (upstream-pr/5425 9bdd98940): a region write leaving the "
    "lane automated plays its value as the curve's and keeps the clip value under it "
    "(AutoParam::setValueForRegion, setCurrentValueBasicForSetup), so a delete reveals the clip value and "
    "a stopped knob reads it"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)";

/// @brief kLayeredEditing, then #5425's stopped editor showing the clip value (kStoppedShowsClipValue).
constexpr std::string_view kLayeredEditingStopped =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: a control over automation edits the clip value and the "
    "curve moves with it (ParamCollection::setValueFromControl, controlLayer CLIP); a stopped knob shows the clip "
    "value "
    "(View::setKnobIndicatorLevels)"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)";

/// @brief kLayeredEditingAndEditor, then #5425's stopped editor showing the clip value (kStoppedShowsClipValue).
constexpr std::string_view kLayeredEditingAndEditorStopped =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: a control over automation edits the clip value and the "
    "curve moves with it (ParamCollection::setValueFromControl, controlLayer CLIP); a stopped knob shows the clip "
    "value "
    "(View::setKnobIndicatorLevels); the automation editor's encoders with no pad held edit the clip value as a gold "
    "knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)";

/// @brief kLayeredEditingEditorAndPinsRegion, then #5425's stopped editor showing the clip value
/// (kStoppedShowsClipValue).
constexpr std::string_view kLayeredEditingEditorAndPinsRegionStopped =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: a control over automation edits the clip value "
    "and the curve moves with it (ParamCollection::setValueFromControl, controlLayer CLIP); a stopped "
    "knob shows the clip value (View::setKnobIndicatorLevels); the automation editor's encoders with no "
    "pad held edit the clip value as a gold knob "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad); a pad's pins "
    "hold the whole value the curve has there, past the param's range (ParamCollection::holdRegionValue, "
    "AutoParam::holdValueForRegion); then #5425 (upstream-pr/5425 9bdd98940): a region write leaving the "
    "lane automated plays its value as the curve's and keeps the clip value under it "
    "(AutoParam::setValueForRegion, setCurrentValueBasicForSetup), so a delete reveals the clip value and "
    "a stopped knob reads it"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)";

/// @brief kLayeredEditingRegion, then #5425's stopped editor showing the clip value (kStoppedShowsClipValue).
constexpr std::string_view kLayeredEditingRegionStopped =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: a control over automation edits the clip value "
    "and the curve moves with it (ParamCollection::setValueFromControl, controlLayer CLIP); a stopped "
    "knob shows the clip value (View::setKnobIndicatorLevels); then #5425 (upstream-pr/5425 9bdd98940): a "
    "region write leaving the lane automated plays its value as the curve's and keeps the clip value "
    "under it (AutoParam::setValueForRegion, setCurrentValueBasicForSetup), so a delete reveals the clip "
    "value and a stopped knob reads it"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)";

/// @brief kLayeredEditor, then #5425's stopped editor showing the clip value (kStoppedShowsClipValue).
constexpr std::string_view kLayeredEditorStopped =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad held edit the "
    "clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)";

/// @brief kLayeredEditorRegion, then #5425's stopped editor showing the clip value (kStoppedShowsClipValue).
constexpr std::string_view kLayeredEditorRegionStopped =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad "
    "held edit the clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, "
    "setValueFromControl); then #5425 (upstream-pr/5425 9bdd98940): a region write leaving the lane "
    "automated plays its value as the curve's and keeps the clip value under it "
    "(AutoParam::setValueForRegion, setCurrentValueBasicForSetup), so a delete reveals the clip value and "
    "a stopped knob reads it"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)";

/// @brief kRegionKeepsClipValue, then #5425's stopped editor showing the clip value (kStoppedShowsClipValue).
constexpr std::string_view kRegionKeepsClipValueStopped =
    "#5425 (upstream-pr/5425 9bdd98940): a region write leaving the lane automated plays its value as the "
    "curve's and keeps the clip value under it (AutoParam::setValueForRegion, "
    "setCurrentValueBasicForSetup), so a delete reveals the clip value and a stopped knob reads it"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)";

/// @brief kRow300Region, then #5425's stopped editor showing the clip value (kStoppedShowsClipValue).
constexpr std::string_view kRow300RegionStopped =
    "ledger row 300, fixed; then #5425 (upstream-pr/5425 9bdd98940): a region write leaving the lane "
    "automated plays its value as the curve's and keeps the clip value under it "
    "(AutoParam::setValueForRegion, setCurrentValueBasicForSetup), so a delete reveals the clip value and "
    "a stopped knob reads it"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)";

/// @brief #5459's pad selection kept through a horizontal turn and shown on the rings.
constexpr std::string_view kSelectionKept5459 =
    "main 2516a216c (#5459 f5d832929): a horizontal turn keeps two selected pads, held or in pad selection, unless it "
    "scrolls or zooms the steps or leaves the right pad past the clip's end; a shift keeps them and shows the values "
    "shifted under them; pad selection shows a range's ends each on its own ring and a column from its middle, a "
    "tapped pad of two included (updatePadSelectionAfterHorizontalTurn, updatePadSelectionAfterShift, "
    "displaySelectedAutomation; its InstrumentInputTests and AutomationViewTests rows, ported to "
    "automation_edits_spec)";

/// @brief kLayeredEditorStopped, then #5459's selection kept through a turn (kSelectionKept5459).
constexpr std::string_view kLayeredEditorStoppedThen5459 =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad held edit the "
    "clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)"
    "; then "
    "main 2516a216c (#5459 f5d832929): a horizontal turn keeps two selected pads, held or in pad selection, unless it "
    "scrolls or zooms the steps or leaves the right pad past the clip's end; a shift keeps them and shows the values "
    "shifted under them; pad selection shows a range's ends each on its own ring and a column from its middle, a "
    "tapped pad of two included (updatePadSelectionAfterHorizontalTurn, updatePadSelectionAfterShift, "
    "displaySelectedAutomation; its InstrumentInputTests and AutomationViewTests rows, ported to "
    "automation_edits_spec)";

/// @brief kLayeredEditorRegionStopped, then #5459's selection kept through a turn (kSelectionKept5459).
constexpr std::string_view kLayeredEditorRegionStoppedThen5459 =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad "
    "held edit the clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, "
    "setValueFromControl); then #5425 (upstream-pr/5425 9bdd98940): a region write leaving the lane "
    "automated plays its value as the curve's and keeps the clip value under it "
    "(AutoParam::setValueForRegion, setCurrentValueBasicForSetup), so a delete reveals the clip value and "
    "a stopped knob reads it"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)"
    "; then "
    "main 2516a216c (#5459 f5d832929): a horizontal turn keeps two selected pads, held or in pad selection, unless it "
    "scrolls or zooms the steps or leaves the right pad past the clip's end; a shift keeps them and shows the values "
    "shifted under them; pad selection shows a range's ends each on its own ring and a column from its middle, a "
    "tapped pad of two included (updatePadSelectionAfterHorizontalTurn, updatePadSelectionAfterShift, "
    "displaySelectedAutomation; its InstrumentInputTests and AutomationViewTests rows, ported to "
    "automation_edits_spec)";

/// @brief kHeldPlayingEditorFollowed, then #5459's selection kept through a turn (kSelectionKept5459).
constexpr std::string_view kHeldPlayingEditorFollowedThen5459 =
    "ledger row 227, fixed: a press while the song plays shows its own value, held and after the release, its rings "
    "with it, until the playhead changes the lane, as the emulator probe t20d2/synth-play.txt on main b6d9dafcd shows; "
    "then #5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad held edit "
    "the clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)"
    "; then #5425 (upstream-pr/5425 fc11877e8: 7b9b75b53): with no position selected a control shows the value "
    "playing only while the lane's clip plays its automation, else the clip value a turn edits, an unautomated "
    "lane its value (ParamCollection::getValueToShow, getValueForFollow); a param chosen from a menu shows it too "
    "(AutomationView::displayAutomation)"
    "; then "
    "main 2516a216c (#5459 f5d832929): a horizontal turn keeps two selected pads, held or in pad selection, unless it "
    "scrolls or zooms the steps or leaves the right pad past the clip's end; a shift keeps them and shows the values "
    "shifted under them; pad selection shows a range's ends each on its own ring and a column from its middle, a "
    "tapped pad of two included (updatePadSelectionAfterHorizontalTurn, updatePadSelectionAfterShift, "
    "displaySelectedAutomation; its InstrumentInputTests and AutomationViewTests rows, ported to "
    "automation_edits_spec)";

/// @brief kHeldPlayingEditor, then #5459's selection kept through a turn (kSelectionKept5459).
constexpr std::string_view kHeldPlayingEditorThen5459 =
    "ledger row 227, fixed: a press while the song plays shows its own value, held and after the release, its rings "
    "with it, until the playhead changes the lane, as the emulator probe t20d2/synth-play.txt on main b6d9dafcd shows; "
    "then #5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad held edit "
    "the clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)"
    "; then "
    "main 2516a216c (#5459 f5d832929): a horizontal turn keeps two selected pads, held or in pad selection, unless it "
    "scrolls or zooms the steps or leaves the right pad past the clip's end; a shift keeps them and shows the values "
    "shifted under them; pad selection shows a range's ends each on its own ring and a column from its middle, a "
    "tapped pad of two included (updatePadSelectionAfterHorizontalTurn, updatePadSelectionAfterShift, "
    "displaySelectedAutomation; its InstrumentInputTests and AutomationViewTests rows, ported to "
    "automation_edits_spec)";

/// @brief kCvRangeGrab, then #5459's selection kept through a turn (kSelectionKept5459).
constexpr std::string_view kCvRangeGrabThen5459 =
    "fixed: a range's press points a CV clip's params at its end, as main's updateAutomationModPosition grabs them; "
    "emulator probe of range_write cv's steps on main b6d9dafcd shows the range's end (43) after the release"
    "; then "
    "main 2516a216c (#5459 f5d832929): a horizontal turn keeps two selected pads, held or in pad selection, unless it "
    "scrolls or zooms the steps or leaves the right pad past the clip's end; a shift keeps them and shows the values "
    "shifted under them; pad selection shows a range's ends each on its own ring and a column from its middle, a "
    "tapped pad of two included (updatePadSelectionAfterHorizontalTurn, updatePadSelectionAfterShift, "
    "displaySelectedAutomation; its InstrumentInputTests and AutomationViewTests rows, ported to "
    "automation_edits_spec)";

/// @brief kHeldPlaying, then #5459's selection kept through a turn (kSelectionKept5459).
constexpr std::string_view kHeldPlayingThen5459 =
    "ledger row 227, fixed: a press while the song plays shows its own value, held and after the release, its rings "
    "with it, until the playhead changes the lane, as the emulator probe t20d2/synth-play.txt on main b6d9dafcd shows"
    "; then "
    "main 2516a216c (#5459 f5d832929): a horizontal turn keeps two selected pads, held or in pad selection, unless it "
    "scrolls or zooms the steps or leaves the right pad past the clip's end; a shift keeps them and shows the values "
    "shifted under them; pad selection shows a range's ends each on its own ring and a column from its middle, a "
    "tapped pad of two included (updatePadSelectionAfterHorizontalTurn, updatePadSelectionAfterShift, "
    "displaySelectedAutomation; its InstrumentInputTests and AutomationViewTests rows, ported to "
    "automation_edits_spec)";

/// @brief kHeldRingsStopped, then #5459's selection kept through a turn (kSelectionKept5459).
constexpr std::string_view kHeldRingsStoppedThen5459 =
    "ledger row 300, fixed: a held press's rings stay as it set them, a range's on its two ends, as emulator probes of "
    "a held pad and a held range on main b6d9dafcd show, stopped and playing"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)"
    "; then "
    "main 2516a216c (#5459 f5d832929): a horizontal turn keeps two selected pads, held or in pad selection, unless it "
    "scrolls or zooms the steps or leaves the right pad past the clip's end; a shift keeps them and shows the values "
    "shifted under them; pad selection shows a range's ends each on its own ring and a column from its middle, a "
    "tapped pad of two included (updatePadSelectionAfterHorizontalTurn, updatePadSelectionAfterShift, "
    "displaySelectedAutomation; its InstrumentInputTests and AutomationViewTests rows, ported to "
    "automation_edits_spec)";

/// @brief kStoppedShowsClipValue, then #5459's selection kept through a turn (kSelectionKept5459).
constexpr std::string_view kStoppedShowsClipValueThen5459 =
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)"
    "; then "
    "main 2516a216c (#5459 f5d832929): a horizontal turn keeps two selected pads, held or in pad selection, unless it "
    "scrolls or zooms the steps or leaves the right pad past the clip's end; a shift keeps them and shows the values "
    "shifted under them; pad selection shows a range's ends each on its own ring and a column from its middle, a "
    "tapped pad of two included (updatePadSelectionAfterHorizontalTurn, updatePadSelectionAfterShift, "
    "displaySelectedAutomation; its InstrumentInputTests and AutomationViewTests rows, ported to "
    "automation_edits_spec)";

/// @brief kRouteMadeByWrite, then a held route pad showing the depth it wrote, stopped (#5459's row, the emulator).
constexpr std::string_view kRouteMadeByWriteThen5459 =
    "#5425 (upstream-pr/5425 9bdd98940): the automation editor makes a route only where it writes "
    "(AutomationEditorLayoutModControllable::createParamForWrite); a press, a selection or a release makes none, and "
    "a route the clip lacks shows its name and depth 0 (ParamCollection::getValueToShow)"
    "; then "
    "main 2516a216c (#5459 f5d832929's ARoutesPadsRunFromMinusFiftyToFifty, which passes on main): a pad held on a "
    "route shows its row's depth on the screen, -50 to 50; emulator a01-cable-press (main 2516a216c against "
    "merge/main-2516a21): the held frames match main on both images, the host's stale value being a lane no player "
    "renders there";

/// @brief kLayeredEditorStoppedThen5459, then a pad pressed inside a selected range showing its own value (#5459's row,
/// the emulator).
constexpr std::string_view kLayeredEditorStoppedThen5459ThenMidRange =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad held edit the "
    "clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)"
    "; then "
    "main 2516a216c (#5459 f5d832929): a horizontal turn keeps two selected pads, held or in pad selection, unless it "
    "scrolls or zooms the steps or leaves the right pad past the clip's end; a shift keeps them and shows the values "
    "shifted under them; pad selection shows a range's ends each on its own ring and a column from its middle, a "
    "tapped pad of two included (updatePadSelectionAfterHorizontalTurn, updatePadSelectionAfterShift, "
    "displaySelectedAutomation; its InstrumentInputTests and AutomationViewTests rows, ported to "
    "automation_edits_spec)"
    "; then "
    "main 2516a216c (#5459 f5d832929's ALongPressInPadSelectionModeSelectsTwoPads, which passes on main): in pad "
    "selection a pad pressed between a selected range's ends shows its own value at its middle, the range kept "
    "(handleAutomationParameterChange's updateAutomationModPosition redraws the screen); emulator a01-range-middle "
    "(main 2516a216c against merge/main-2516a21): the pressed and held frames match main with the fix";

/// @brief kHeldPlayingEditorThen5459, then a pad pressed inside a selected range showing its own value (#5459's row,
/// the emulator).
constexpr std::string_view kHeldPlayingEditorThen5459ThenMidRange =
    "ledger row 227, fixed: a press while the song plays shows its own value, held and after the release, its rings "
    "with it, until the playhead changes the lane, as the emulator probe t20d2/synth-play.txt on main b6d9dafcd shows; "
    "then #5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad held edit "
    "the clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)"
    "; then "
    "main 2516a216c (#5459 f5d832929): a horizontal turn keeps two selected pads, held or in pad selection, unless it "
    "scrolls or zooms the steps or leaves the right pad past the clip's end; a shift keeps them and shows the values "
    "shifted under them; pad selection shows a range's ends each on its own ring and a column from its middle, a "
    "tapped pad of two included (updatePadSelectionAfterHorizontalTurn, updatePadSelectionAfterShift, "
    "displaySelectedAutomation; its InstrumentInputTests and AutomationViewTests rows, ported to "
    "automation_edits_spec)"
    "; then "
    "main 2516a216c (#5459 f5d832929's ALongPressInPadSelectionModeSelectsTwoPads, which passes on main): in pad "
    "selection a pad pressed between a selected range's ends shows its own value at its middle, the range kept "
    "(handleAutomationParameterChange's updateAutomationModPosition redraws the screen); emulator a01-range-middle "
    "(main 2516a216c against merge/main-2516a21): the pressed and held frames match main with the fix";

/// @brief kLayeredEditingAndEditorStopped, then a pad pressed inside a selected range showing its own value (#5459's
/// row, the emulator).
constexpr std::string_view kLayeredEditingAndEditorStoppedThenMidRange =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: a control over automation edits the clip value and the "
    "curve moves with it (ParamCollection::setValueFromControl, controlLayer CLIP); a stopped knob shows the clip "
    "value "
    "(View::setKnobIndicatorLevels); the automation editor's encoders with no pad held edit the clip value as a gold "
    "knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)"
    "; then "
    "main 2516a216c (#5459 f5d832929's ALongPressInPadSelectionModeSelectsTwoPads, which passes on main): in pad "
    "selection a pad pressed between a selected range's ends shows its own value at its middle, the range kept "
    "(handleAutomationParameterChange's updateAutomationModPosition redraws the screen); emulator a01-range-middle "
    "(main 2516a216c against merge/main-2516a21): the pressed and held frames match main with the fix";

/// @brief kHeldPlayingEditor, then a pad pressed inside a selected range showing its own value (#5459's row, the
/// emulator).
constexpr std::string_view kHeldPlayingEditorThenMidRange =
    "ledger row 227, fixed: a press while the song plays shows its own value, held and after the release, its rings "
    "with it, until the playhead changes the lane, as the emulator probe t20d2/synth-play.txt on main b6d9dafcd shows; "
    "then #5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad held edit "
    "the clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)"
    "; then "
    "main 2516a216c (#5459 f5d832929's ALongPressInPadSelectionModeSelectsTwoPads, which passes on main): in pad "
    "selection a pad pressed between a selected range's ends shows its own value at its middle, the range kept "
    "(handleAutomationParameterChange's updateAutomationModPosition redraws the screen); emulator a01-range-middle "
    "(main 2516a216c against merge/main-2516a21): the pressed and held frames match main with the fix";

/// @brief kLayeredEditorRegionStoppedThen5459, then a pad pressed inside a selected range showing its own value
/// (#5459's row, the emulator).
constexpr std::string_view kLayeredEditorRegionStoppedThen5459ThenMidRange =
    "#5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad "
    "held edit the clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, "
    "setValueFromControl); then #5425 (upstream-pr/5425 9bdd98940): a region write leaving the lane "
    "automated plays its value as the curve's and keeps the clip value under it "
    "(AutoParam::setValueForRegion, setCurrentValueBasicForSetup), so a delete reveals the clip value and "
    "a stopped knob reads it"
    "; then "
    "#5425 (upstream-pr/5425 fc11877e8: 79a4fd966, 84bb5bf7f): stopped, with no pad held or selected, the "
    "editor shows the clip value a gold knob's turn edits, on the screen and the rings, not the automation at the "
    "knobs' region nor the value last played (AutomationView::displayAutomation's show_control_value, issue #5460)"
    "; then "
    "main 2516a216c (#5459 f5d832929): a horizontal turn keeps two selected pads, held or in pad selection, unless it "
    "scrolls or zooms the steps or leaves the right pad past the clip's end; a shift keeps them and shows the values "
    "shifted under them; pad selection shows a range's ends each on its own ring and a column from its middle, a "
    "tapped pad of two included (updatePadSelectionAfterHorizontalTurn, updatePadSelectionAfterShift, "
    "displaySelectedAutomation; its InstrumentInputTests and AutomationViewTests rows, ported to "
    "automation_edits_spec)"
    "; then "
    "main 2516a216c (#5459 f5d832929's ALongPressInPadSelectionModeSelectsTwoPads, which passes on main): in pad "
    "selection a pad pressed between a selected range's ends shows its own value at its middle, the range kept "
    "(handleAutomationParameterChange's updateAutomationModPosition redraws the screen); emulator a01-range-middle "
    "(main 2516a216c against merge/main-2516a21): the pressed and held frames match main with the fix";

/// @brief kHeldPlayingEditorFollowedThen5459, then a pad pressed inside a selected range showing its own value (#5459's
/// row, the emulator).
constexpr std::string_view kHeldPlayingEditorFollowedThen5459ThenMidRange =
    "ledger row 227, fixed: a press while the song plays shows its own value, held and after the release, its rings "
    "with it, until the playhead changes the lane, as the emulator probe t20d2/synth-play.txt on main b6d9dafcd shows; "
    "then #5425 (upstream-pr/5425 9bdd98940), layered editing: the automation editor's encoders with no pad held edit "
    "the clip value as a gold knob, the curve moving with it "
    "(AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad, setValueFromControl)"
    "; then #5425 (upstream-pr/5425 fc11877e8: 7b9b75b53): with no position selected a control shows the value "
    "playing only while the lane's clip plays its automation, else the clip value a turn edits, an unautomated "
    "lane its value (ParamCollection::getValueToShow, getValueForFollow); a param chosen from a menu shows it too "
    "(AutomationView::displayAutomation)"
    "; then "
    "main 2516a216c (#5459 f5d832929): a horizontal turn keeps two selected pads, held or in pad selection, unless it "
    "scrolls or zooms the steps or leaves the right pad past the clip's end; a shift keeps them and shows the values "
    "shifted under them; pad selection shows a range's ends each on its own ring and a column from its middle, a "
    "tapped pad of two included (updatePadSelectionAfterHorizontalTurn, updatePadSelectionAfterShift, "
    "displaySelectedAutomation; its InstrumentInputTests and AutomationViewTests rows, ported to "
    "automation_edits_spec)"
    "; then "
    "main 2516a216c (#5459 f5d832929's ALongPressInPadSelectionModeSelectsTwoPads, which passes on main): in pad "
    "selection a pad pressed between a selected range's ends shows its own value at its middle, the range kept "
    "(handleAutomationParameterChange's updateAutomationModPosition redraws the screen); emulator a01-range-middle "
    "(main 2516a216c against merge/main-2516a21): the pressed and held frames match main with the fix";

/// @brief The runs frozen again on a probe's evidence.
constexpr std::array kProbedRuns{
    ProbedRun{"clear_lane arrangement (stopped)", kRegionKeepsClipValueStopped},
    ProbedRun{"clear_lane audio (stopped)", kRegionKeepsClipValueStopped},
    ProbedRun{"clear_lane kit_entire (stopped)", kRegionKeepsClipValueStopped},
    ProbedRun{"clear_lane kit_row (stopped)", kRegionKeepsClipValueStopped},
    ProbedRun{"clear_lane synth (stopped)", kRegionKeepsClipValueStopped},
    ProbedRun{"delete_gold arrangement (stopped)", kRegionKeepsClipValueStopped},
    ProbedRun{"delete_gold audio (stopped)", kRegionKeepsClipValueStopped},
    ProbedRun{"delete_gold kit_entire (stopped)", kRegionKeepsClipValueStopped},
    ProbedRun{"delete_gold kit_row (stopped)", kRegionKeepsClipValueStopped},
    ProbedRun{"delete_gold synth (stopped)", kRegionKeepsClipValueStopped},
    ProbedRun{"cleared_lane_draws_nothing (stopped)", kClearedSnapshotRegionStopped},
    ProbedRun{"note_editor_entry_ends_a_held_pad (stopped)", kRow300RegionStopped},
    ProbedRun{"cable_lane kit_row (stopped)", kRouteMadeByWriteThen5459},
    ProbedRun{"cable_lane synth (stopped)", kRouteMadeByWriteThen5459},
    ProbedRun{"cable_lane_reentry kit_row (stopped)", kRouteMadeByWrite},
    ProbedRun{"cable_lane_reentry kit_row (playing)", kRouteMadeByWrite},
    ProbedRun{"cable_lane_reentry synth (stopped)", kRouteMadeByWrite},
    ProbedRun{"cable_lane_reentry synth (playing)", kRouteMadeByWrite},
    ProbedRun{"walk_cables kit_row (stopped)", kRouteMadeByWrite},
    ProbedRun{"walk_cables kit_row (playing)", kRouteMadeByWrite},
    ProbedRun{"walk_cables synth (stopped)", kRouteMadeByWrite},
    ProbedRun{"walk_cables synth (playing)", kRouteMadeByWrite},
    ProbedRun{"menu_view_gold_turns_are_the_editors (stopped)", kLayeredEditorRegionStopped},
    ProbedRun{"editor_gold_turns_show_the_knobs (stopped)", kLayeredEditorStopped},
    ProbedRun{"range_release_then_knob_leaves_no_stale_end (stopped)", kLayeredEditorStopped},
    ProbedRun{"menu_view_gold_turns_are_the_editors (playing)", kLayeredEditor},
    ProbedRun{"walk kit_entire seed 3 (stopped)", kLayeredEditorStoppedThen5459ThenMidRange},
    ProbedRun{"walk midi seed 4 (stopped)", kLayeredEditorStopped},
    ProbedRun{"walk arrangement seed 7 (stopped)", kLayeredEditorRegionStoppedThen5459ThenMidRange},
    ProbedRun{"menu_write_over_editor_steps (stopped)", kLayeredEditingRegionStopped},
    ProbedRun{"walk synth seed 1 (stopped)", kLayeredEditingEditorAndPinsRegionStopped},
    ProbedRun{"walk audio seed 6 (stopped)", kLayeredEditingAndEditorStoppedThenMidRange},
    ProbedRun{"walk synth seed 8 (stopped)", kLayeredEditingStopped},
    ProbedRun{"range_write cv (stopped)", kCvRangeGrab},
    ProbedRun{"range_write_interp_off cv (stopped)", kCvRangeGrab},
    ProbedRun{"range_then_knobs cv (stopped)", kCvRangeGrab},
    ProbedRun{"range_then_knobs_interp_off cv (stopped)", kCvRangeGrab},
    ProbedRun{"range_then_scroll cv (stopped)", kCvRangeGrabThen5459},
    ProbedRun{"pad_selection_mode cv (stopped)", kCvRangeGrab},
    ProbedRun{"cv_lane_range_value_line (stopped)", kCvRangeGrab},
    ProbedRun{"walk cv seed 5 (stopped)", kCvRangeGrab},
    ProbedRun{"range_gold_turns_show_both_ends (stopped)", kHeldRingsStopped},
    ProbedRun{"pad_selection_shows_the_column_and_range (stopped)", kHeldRingsStoppedThen5459},
    ProbedRun{"menu_view_timer_puts_the_rings_back (stopped)", kHeldRingsLayeredRegionStoppedFollowed},
    ProbedRun{"menu_view_timer_puts_the_rings_back (playing)", kHeldRings},
    ProbedRun{"bipolar_write arrangement (playing)", kHeldPlaying},
    ProbedRun{"bipolar_write audio (playing)", kHeldPlaying},
    ProbedRun{"bipolar_write kit_entire (playing)", kHeldPlaying},
    ProbedRun{"bipolar_write kit_row (playing)", kHeldPlaying},
    ProbedRun{"bipolar_write midi (playing)", kHeldPlaying},
    ProbedRun{"bipolar_write synth (playing)", kHeldPlaying},
    ProbedRun{"cable_lane kit_row (playing)", kHeldPlayingRouteMadeByWrite},
    ProbedRun{"cable_lane synth (playing)", kHeldPlayingRouteMadeByWrite},
    ProbedRun{"clear_all_from_overview arrangement (playing)", kHeldPlaying},
    ProbedRun{"clear_all_from_overview audio (playing)", kHeldPlaying},
    ProbedRun{"clear_all_from_overview cv (playing)", kHeldPlaying},
    ProbedRun{"clear_all_from_overview kit_entire (playing)", kHeldPlaying},
    ProbedRun{"clear_all_from_overview kit_row (playing)", kHeldPlaying},
    ProbedRun{"clear_all_from_overview midi (playing)", kHeldPlaying},
    ProbedRun{"clear_all_from_overview synth (playing)", kHeldPlaying},
    ProbedRun{"cleared_lane_draws_nothing (playing)", kHeldPlaying},
    ProbedRun{"clear_lane arrangement (playing)", kHeldPlaying},
    ProbedRun{"clear_lane audio (playing)", kHeldPlaying},
    ProbedRun{"clear_lane cv (playing)", kHeldPlaying},
    ProbedRun{"clear_lane kit_entire (playing)", kHeldPlaying},
    ProbedRun{"clear_lane kit_row (playing)", kHeldPlaying},
    ProbedRun{"clear_lane midi (playing)", kHeldPlaying},
    ProbedRun{"clear_lane synth (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_gold arrangement (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_gold audio (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_gold cv (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_gold kit_entire (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_gold kit_row (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_gold midi (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_gold_same_lane arrangement (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_gold_same_lane audio (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_gold_same_lane cv (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_gold_same_lane kit_entire (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_gold_same_lane kit_row (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_gold_same_lane midi (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_gold_same_lane synth (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_gold synth (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_x_enc arrangement (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_x_enc audio (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_x_enc cv (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_x_enc kit_entire (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_x_enc kit_row (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_x_enc midi (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_x_enc_same_lane arrangement (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_x_enc_same_lane audio (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_x_enc_same_lane cv (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_x_enc_same_lane kit_entire (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_x_enc_same_lane kit_row (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_x_enc_same_lane midi (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_x_enc_same_lane synth (playing)", kHeldPlaying},
    ProbedRun{"copy_paste_x_enc synth (playing)", kHeldPlaying},
    ProbedRun{"cv_lane_range_value_line (playing)", kHeldPlaying},
    ProbedRun{"delete_gold arrangement (playing)", kHeldPlaying},
    ProbedRun{"delete_gold audio (playing)", kHeldPlaying},
    ProbedRun{"delete_gold cv (playing)", kHeldPlaying},
    ProbedRun{"delete_gold kit_entire (playing)", kHeldPlaying},
    ProbedRun{"delete_gold kit_row (playing)", kHeldPlaying},
    ProbedRun{"delete_gold midi (playing)", kHeldPlaying},
    ProbedRun{"delete_gold synth (playing)", kHeldPlaying},
    ProbedRun{"editor_gold_turns_show_the_knobs (playing)", kHeldPlayingEditor},
    ProbedRun{"held_pad_knob arrangement (playing)", kHeldPlaying},
    ProbedRun{"held_pad_knob audio (playing)", kHeldPlaying},
    ProbedRun{"held_pad_knob cv (playing)", kHeldPlaying},
    ProbedRun{"held_pad_knob_interp_off arrangement (playing)", kHeldPlaying},
    ProbedRun{"held_pad_knob_interp_off audio (playing)", kHeldPlaying},
    ProbedRun{"held_pad_knob_interp_off cv (playing)", kHeldPlaying},
    ProbedRun{"held_pad_knob_interp_off kit_entire (playing)", kHeldPlaying},
    ProbedRun{"held_pad_knob_interp_off kit_row (playing)", kHeldPlaying},
    ProbedRun{"held_pad_knob_interp_off midi (playing)", kHeldPlaying},
    ProbedRun{"held_pad_knob_interp_off synth (playing)", kHeldPlaying},
    ProbedRun{"held_pad_knob kit_entire (playing)", kHeldPlaying},
    ProbedRun{"held_pad_knob kit_row (playing)", kHeldPlaying},
    ProbedRun{"held_pad_knob midi (playing)", kHeldPlaying},
    ProbedRun{"held_pad_knob synth (playing)", kHeldPlaying},
    ProbedRun{"held_pad_through_exit arrangement (playing)", kHeldPlaying},
    ProbedRun{"held_pad_through_exit audio (playing)", kHeldPlaying},
    ProbedRun{"held_pad_through_exit cv (playing)", kHeldPlaying},
    ProbedRun{"held_pad_through_exit kit_entire (playing)", kHeldPlaying},
    ProbedRun{"held_pad_through_exit kit_row (playing)", kHeldPlaying},
    ProbedRun{"held_pad_through_exit midi (playing)", kHeldPlaying},
    ProbedRun{"held_pad_through_exit synth (playing)", kHeldPlaying},
    ProbedRun{"held_pad_through_select arrangement (playing)", kHeldPlaying},
    ProbedRun{"held_pad_through_select audio (playing)", kHeldPlaying},
    ProbedRun{"held_pad_through_select cv (playing)", kHeldPlaying},
    ProbedRun{"held_pad_through_select kit_entire (playing)", kHeldPlaying},
    ProbedRun{"held_pad_through_select kit_row (playing)", kHeldPlaying},
    ProbedRun{"held_pad_through_select midi (playing)", kHeldPlaying},
    ProbedRun{"held_pad_through_select synth (playing)", kHeldPlaying},
    ProbedRun{"held_pad_to_overview arrangement (playing)", kHeldPlaying},
    ProbedRun{"held_pad_to_overview audio (playing)", kHeldPlaying},
    ProbedRun{"held_pad_to_overview cv (playing)", kHeldPlaying},
    ProbedRun{"held_pad_to_overview kit_entire (playing)", kHeldPlaying},
    ProbedRun{"held_pad_to_overview kit_row (playing)", kHeldPlaying},
    ProbedRun{"held_pad_to_overview midi (playing)", kHeldPlaying},
    ProbedRun{"held_pad_to_overview synth (playing)", kHeldPlaying},
    ProbedRun{"menu_view audio (playing)", kHeldPlaying},
    ProbedRun{"menu_view cv (playing)", kHeldPlaying},
    ProbedRun{"menu_view midi (playing)", kHeldPlaying},
    ProbedRun{"menu_write_over_editor_steps (playing)", kHeldPlayingLayered},
    ProbedRun{"middle_press arrangement (playing)", kHeldPlaying},
    ProbedRun{"middle_press audio (playing)", kHeldPlaying},
    ProbedRun{"middle_press cv (playing)", kHeldPlaying},
    ProbedRun{"middle_press kit_entire (playing)", kHeldPlaying},
    ProbedRun{"middle_press kit_row (playing)", kHeldPlaying},
    ProbedRun{"middle_press midi (playing)", kHeldPlaying},
    ProbedRun{"middle_press synth (playing)", kHeldPlaying},
    ProbedRun{"note_editor_entry_ends_a_held_pad (playing)", kHeldPlaying},
    ProbedRun{"note_empty_row kit_row (playing)", kHeldPlaying},
    ProbedRun{"pad_selection_mode cv (playing)", kHeldPlaying},
    ProbedRun{"pad_selection_mode midi (playing)", kHeldPlaying},
    ProbedRun{"pad_selection_mode synth (playing)", kHeldPlaying},
    ProbedRun{"pad_selection_shows_the_column_and_range (playing)", kHeldPlayingThen5459},
    ProbedRun{"range_gold_turns_show_both_ends (playing)", kHeldPlaying},
    ProbedRun{"range_held_through_select arrangement (playing)", kHeldPlaying},
    ProbedRun{"range_held_through_select audio (playing)", kHeldPlaying},
    ProbedRun{"range_held_through_select cv (playing)", kHeldPlaying},
    ProbedRun{"range_held_through_select kit_entire (playing)", kHeldPlaying},
    ProbedRun{"range_held_through_select kit_row (playing)", kHeldPlaying},
    ProbedRun{"range_held_through_select midi (playing)", kHeldPlaying},
    ProbedRun{"range_held_through_select synth (playing)", kHeldPlaying},
    ProbedRun{"range_release_then_knob_leaves_no_stale_end (playing)", kHeldPlayingEditor},
    ProbedRun{"range_then_knobs arrangement (playing)", kHeldPlaying},
    ProbedRun{"range_then_knobs audio (playing)", kHeldPlaying},
    ProbedRun{"range_then_knobs cv (playing)", kHeldPlaying},
    ProbedRun{"range_then_knobs_interp_off arrangement (playing)", kHeldPlaying},
    ProbedRun{"range_then_knobs_interp_off audio (playing)", kHeldPlaying},
    ProbedRun{"range_then_knobs_interp_off cv (playing)", kHeldPlaying},
    ProbedRun{"range_then_knobs_interp_off kit_entire (playing)", kHeldPlaying},
    ProbedRun{"range_then_knobs_interp_off kit_row (playing)", kHeldPlaying},
    ProbedRun{"range_then_knobs_interp_off midi (playing)", kHeldPlaying},
    ProbedRun{"range_then_knobs_interp_off synth (playing)", kHeldPlaying},
    ProbedRun{"range_then_knobs kit_entire (playing)", kHeldPlaying},
    ProbedRun{"range_then_knobs kit_row (playing)", kHeldPlaying},
    ProbedRun{"range_then_knobs midi (playing)", kHeldPlaying},
    ProbedRun{"range_then_knobs synth (playing)", kHeldPlaying},
    ProbedRun{"range_then_scroll arrangement (playing)", kHeldPlayingThen5459},
    ProbedRun{"range_then_scroll audio (playing)", kHeldPlayingThen5459},
    ProbedRun{"range_then_scroll cv (playing)", kHeldPlayingThen5459},
    ProbedRun{"range_then_scroll kit_entire (playing)", kHeldPlayingThen5459},
    ProbedRun{"range_then_scroll kit_row (playing)", kHeldPlayingThen5459},
    ProbedRun{"range_then_scroll midi (playing)", kHeldPlayingThen5459},
    ProbedRun{"range_then_scroll synth (playing)", kHeldPlayingThen5459},
    ProbedRun{"range_write arrangement (playing)", kHeldPlaying},
    ProbedRun{"range_write audio (playing)", kHeldPlaying},
    ProbedRun{"range_write cv (playing)", kHeldPlaying},
    ProbedRun{"range_write_interp_off arrangement (playing)", kHeldPlaying},
    ProbedRun{"range_write_interp_off audio (playing)", kHeldPlaying},
    ProbedRun{"range_write_interp_off cv (playing)", kHeldPlaying},
    ProbedRun{"range_write_interp_off kit_entire (playing)", kHeldPlaying},
    ProbedRun{"range_write_interp_off kit_row (playing)", kHeldPlaying},
    ProbedRun{"range_write_interp_off midi (playing)", kHeldPlaying},
    ProbedRun{"range_write_interp_off synth (playing)", kHeldPlaying},
    ProbedRun{"range_write kit_entire (playing)", kHeldPlaying},
    ProbedRun{"range_write kit_row (playing)", kHeldPlaying},
    ProbedRun{"range_write midi (playing)", kHeldPlaying},
    ProbedRun{"range_write synth (playing)", kHeldPlaying},
    ProbedRun{"scroll_zoom arrangement (playing)", kHeldPlaying},
    ProbedRun{"scroll_zoom audio (playing)", kHeldPlaying},
    ProbedRun{"scroll_zoom cv (playing)", kHeldPlaying},
    ProbedRun{"scroll_zoom kit_entire (playing)", kHeldPlaying},
    ProbedRun{"scroll_zoom kit_row (playing)", kHeldPlaying},
    ProbedRun{"scroll_zoom midi (playing)", kHeldPlaying},
    ProbedRun{"scroll_zoom synth (playing)", kHeldPlaying},
    ProbedRun{"shift_lane arrangement (playing)", kHeldPlaying},
    ProbedRun{"shift_lane audio (playing)", kHeldPlaying},
    ProbedRun{"shift_lane cv (playing)", kHeldPlaying},
    ProbedRun{"shift_lane kit_entire (playing)", kHeldPlaying},
    ProbedRun{"shift_lane kit_row (playing)", kHeldPlaying},
    ProbedRun{"shift_lane midi (playing)", kHeldPlaying},
    ProbedRun{"shift_lane synth (playing)", kHeldPlaying},
    ProbedRun{"shift_x_enc_double cv (playing)", kHeldPlaying},
    ProbedRun{"shift_x_enc_double kit_entire (playing)", kHeldPlaying},
    ProbedRun{"shift_x_enc_double kit_row (playing)", kHeldPlaying},
    ProbedRun{"shift_x_enc_double midi (playing)", kHeldPlaying},
    ProbedRun{"shift_x_enc_double synth (playing)", kHeldPlaying},
    ProbedRun{"single_pad_write_undoes_in_one_step (playing)", kHeldPlaying},
    ProbedRun{"single_write arrangement (playing)", kHeldPlaying},
    ProbedRun{"single_write audio (playing)", kHeldPlaying},
    ProbedRun{"single_write cv (playing)", kHeldPlaying},
    ProbedRun{"single_write_interp_off arrangement (playing)", kHeldPlaying},
    ProbedRun{"single_write_interp_off audio (playing)", kHeldPlaying},
    ProbedRun{"single_write_interp_off cv (playing)", kHeldPlaying},
    ProbedRun{"single_write_interp_off kit_entire (playing)", kHeldPlaying},
    ProbedRun{"single_write_interp_off kit_row (playing)", kHeldPlaying},
    ProbedRun{"single_write_interp_off midi (playing)", kHeldPlaying},
    ProbedRun{"single_write_interp_off synth (playing)", kHeldPlaying},
    ProbedRun{"single_write kit_entire (playing)", kHeldPlaying},
    ProbedRun{"single_write kit_row (playing)", kHeldPlaying},
    ProbedRun{"single_write midi (playing)", kHeldPlaying},
    ProbedRun{"single_write synth (playing)", kHeldPlaying},
    ProbedRun{"status_record_hold_editor arrangement (playing)", kHeldPlaying},
    ProbedRun{"undo_from_overview arrangement (playing)", kHeldPlaying},
    ProbedRun{"undo_from_overview audio (playing)", kHeldPlaying},
    ProbedRun{"undo_from_overview cv (playing)", kHeldPlaying},
    ProbedRun{"undo_from_overview kit_entire (playing)", kHeldPlaying},
    ProbedRun{"undo_from_overview kit_row (playing)", kHeldPlaying},
    ProbedRun{"undo_from_overview midi (playing)", kHeldPlaying},
    ProbedRun{"undo_from_overview synth (playing)", kHeldPlaying},
    ProbedRun{"undo_reentry audio (playing)", kHeldPlaying},
    ProbedRun{"undo_reentry cv (playing)", kHeldPlaying},
    ProbedRun{"undo_reentry kit_entire (playing)", kHeldPlaying},
    ProbedRun{"undo_reentry kit_row (playing)", kHeldPlaying},
    ProbedRun{"undo_reentry midi (playing)", kHeldPlaying},
    ProbedRun{"undo_reentry synth (playing)", kHeldPlaying},
    ProbedRun{"walk arrangement seed 7 (playing)", kHeldPlayingEditorFollowedThen5459ThenMidRange},
    ProbedRun{"walk audio seed 6 (playing)", kHeldPlayingEditorThenMidRange},
    ProbedRun{"walk cv seed 5 (playing)", kHeldPlaying},
    ProbedRun{"walk kit_entire seed 3 (playing)", kHeldPlayingEditorThen5459ThenMidRange},
    ProbedRun{"walk kit_row seed 2 (playing)", kHeldPlaying},
    ProbedRun{"walk midi seed 4 (playing)", kHeldPlayingEditor},
    ProbedRun{"walk synth seed 1 (playing)", kHeldPlayingLayeredEditor},
    ProbedRun{"walk synth seed 8 (playing)", kHeldPlayingLayered},
    ProbedRun{"automated_lane_value synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"bipolar_write arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"bipolar_write audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"bipolar_write kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"bipolar_write kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"bipolar_write midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"bipolar_write synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"clear_all_from_overview arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"clear_all_from_overview audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"clear_all_from_overview kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"clear_all_from_overview kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"clear_all_from_overview midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"clear_all_from_overview synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"clear_lane midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_gold arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_gold audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_gold kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_gold kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_gold midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_gold_same_lane arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_gold_same_lane audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_gold_same_lane kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_gold_same_lane kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_gold_same_lane midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_gold_same_lane synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_gold synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_x_enc arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_x_enc audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_x_enc kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_x_enc kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_x_enc midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_x_enc_same_lane arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_x_enc_same_lane audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_x_enc_same_lane kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_x_enc_same_lane kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_x_enc_same_lane midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_x_enc_same_lane synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"copy_paste_x_enc synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"delete_gold midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_knob arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_knob audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_knob_interp_off arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_knob_interp_off audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_knob_interp_off kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_knob_interp_off kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_knob_interp_off midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_knob_interp_off synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_knob kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_knob kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_knob midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_knob synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_through_exit arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_through_exit audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_through_exit kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_through_exit kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_through_exit midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"held_pad_through_exit synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"menu_view audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"menu_view kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"menu_view kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"menu_view midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"menu_view_range_shows_both_ends (stopped)", kStoppedShowsClipValue},
    ProbedRun{"menu_view synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"middle_press arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"middle_press audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"middle_press kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"middle_press kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"middle_press midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_then_knobs arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_then_knobs audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_then_knobs_interp_off arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_then_knobs_interp_off audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_then_knobs_interp_off kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_then_knobs_interp_off kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_then_knobs_interp_off midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_then_knobs_interp_off synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_then_knobs kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_then_knobs kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_then_knobs midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_then_knobs synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_then_scroll arrangement (stopped)", kStoppedShowsClipValueThen5459},
    ProbedRun{"range_then_scroll audio (stopped)", kStoppedShowsClipValueThen5459},
    ProbedRun{"range_then_scroll kit_entire (stopped)", kStoppedShowsClipValueThen5459},
    ProbedRun{"range_then_scroll kit_row (stopped)", kStoppedShowsClipValueThen5459},
    ProbedRun{"range_then_scroll midi (stopped)", kStoppedShowsClipValueThen5459},
    ProbedRun{"range_then_scroll synth (stopped)", kStoppedShowsClipValueThen5459},
    ProbedRun{"range_write arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_write audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_write_interp_off arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_write_interp_off audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_write_interp_off kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_write_interp_off kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_write_interp_off midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_write_interp_off synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_write kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_write kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_write midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"range_write synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"scroll_zoom arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"scroll_zoom audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"scroll_zoom kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"scroll_zoom kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"scroll_zoom midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"scroll_zoom synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"shift_lane arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"shift_lane audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"shift_lane kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"shift_lane kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"shift_lane midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"shift_lane synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"shift_x_enc_double kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"shift_x_enc_double kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"shift_x_enc_double midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"shift_x_enc_double synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"single_pad_write_undoes_in_one_step (stopped)", kStoppedShowsClipValue},
    ProbedRun{"single_write arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"single_write audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"single_write_interp_off arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"single_write_interp_off audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"single_write_interp_off kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"single_write_interp_off kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"single_write_interp_off midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"single_write_interp_off synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"single_write kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"single_write kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"single_write midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"single_write synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"status_record_hold_editor arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"undo_from_overview arrangement (stopped)", kStoppedShowsClipValue},
    ProbedRun{"undo_from_overview audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"undo_from_overview kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"undo_from_overview kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"undo_from_overview midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"undo_from_overview synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"undo_reentry audio (stopped)", kStoppedShowsClipValue},
    ProbedRun{"undo_reentry kit_entire (stopped)", kStoppedShowsClipValue},
    ProbedRun{"undo_reentry kit_row (stopped)", kStoppedShowsClipValue},
    ProbedRun{"undo_reentry midi (stopped)", kStoppedShowsClipValue},
    ProbedRun{"undo_reentry synth (stopped)", kStoppedShowsClipValue},
    ProbedRun{"walk kit_row seed 2 (stopped)", kStoppedShowsClipValue},
};

/// @brief The evidence @p run was frozen again on, if a probe moved it.
inline std::optional<std::string_view> probed(std::string_view run) {
	const auto* const at = std::ranges::find(kProbedRuns, run, &ProbedRun::run);
	return at != kProbedRuns.end() ? std::optional{at->evidence} : std::nullopt;
}

/// @brief Whether the run @p run is frozen from the root view where its case's reference is another: the held CC's
///        walk, and the runs a probe moved (`probed`).
inline bool refrozen(std::string_view run) {
	return run == kHeldCcValueRun || probed(run).has_value();
}

/// @brief Where @p lc's run, @p playing or stopped, is frozen from: the root view for a run frozen again
///        (`refrozen`), else the case's (`frozen_reference`).
inline FrozenReference run_reference(const LedgerCase& lc, bool playing) {
	const std::string run = run_name(lc.c.name, playing);
	if (run == kHeldCcValueRun) {
		return {.from = FrozenFrom::RootView,
		        .evidence = std::format("ledger row {}, fixed: legacy's frames but CC 119's screen at step 371, where "
		                                "the player's fix shows 64 as main does",
		                                kHeldCcValueRow)};
	}
	if (const std::optional<std::string_view> evidence = probed(run)) {
		return {.from = FrozenFrom::RootView, .evidence = std::string{*evidence}};
	}
	return frozen_reference(lc);
}

/// @brief What a case leaves out of its comparison with its frozen frames: `mask_of`'s, less the CV screen where the
///        frozen frames are the scene's own.
inline diff::Mask frozen_mask(const LedgerCase& lc) {
	diff::Mask mask = mask_of(lc);
	if (frozen_reference(lc).from != FrozenFrom::Legacy && mask.oled_d_row == kCvEditorScreenRow) {
		mask.oled_d_row = 0;
		mask.oled_when = {};
	}
	return mask;
}

/// @brief `kReferenceFile`'s text for @p cases: a line a run, `<file><TAB><side><TAB><evidence>`, the side `legacy`,
///        `scene` or `root_view`, the evidence `-` where there is none.
inline std::string reference_text(std::span<const LedgerCase> cases) {
	std::string out;
	for (const bool playing : {false, true}) {
		for (const LedgerCase& lc : cases) {
			const FrozenReference ref = run_reference(lc, playing);
			const std::string_view side = ref.from == FrozenFrom::Legacy  ? "legacy"
			                              : ref.from == FrozenFrom::Scene ? "scene"
			                                                              : "root_view";
			out += std::format("{}\t{}\t{}\n", diff::frozen_file_name(run_name(lc.c.name, playing)), side,
			                   ref.evidence.empty() ? std::string{"-"} : ref.evidence);
		}
	}
	return out;
}

/// @brief The digest flags a case's frames carry on every side, set for one run: the lanes' played values, and the
///        gold knobs' indicator levels.
class CaseDigest {
public:
	explicit CaseDigest(const LedgerCase& lc) {
		am::detail::g_live_values = lc.c.name == "menu_write_over_editor_steps";
		am::detail::g_knob_levels = std::ranges::contains(kKnobCases, lc.c.name);
	}
	~CaseDigest() {
		am::detail::g_live_values = false;
		am::detail::g_knob_levels = false;
	}
	CaseDigest(const CaseDigest&) = delete;
	CaseDigest& operator=(const CaseDigest&) = delete;
};

/// @brief The one case `main` decides that no parity snapshot takes yet; any other case must name its snapshot.
constexpr std::array kAwaitingSnapshot{std::string_view{"note_blurred_adjust"}};

/// @brief Whether the parity script @p emulator names (`<script>` or `<script>:<snapshot>`) exists and, when it names
///        a snapshot, takes it.
inline bool emulator_snapshot_exists(std::string_view emulator) {
	const size_t colon = emulator.find(':');
	const std::string script{emulator.substr(0, colon)};
	const std::optional<std::string> text =
	    diff::read_file(std::filesystem::path{DELUGE_REPO_ROOT} / "tests" / "ui-scripts" / "flows" / (script + ".txt"));
	if (!text) {
		return false;
	}
	if (colon == std::string_view::npos) {
		return true;
	}
	const std::string snapshot = std::format("snapshot {}\n", emulator.substr(colon + 1));
	return text->find(snapshot) != std::string::npos;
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

/// @brief The low-pass filter's lane automated before the view opens: low over the first four squares, high over the
///        next four, the undo log left empty.
inline void automate_lpf() {
	const std::optional<project::ParamAddress> lpf = lpf_address();
	if (!lpf) {
		return;
	}
	const auto zoom = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	using Resolve = deluge::edits::SetParamValue::Resolve;
	deluge::edits::SetParamValue low{*lpf, -(1 << 29), 0, 4 * zoom, Resolve::EXACT};
	deluge::edits::SetParamValue high{*lpf, 1 << 29, 4 * zoom, 4 * zoom, Resolve::EXACT};
	(void)deluge::edits::apply(ctx, low);
	(void)deluge::edits::apply(ctx, high);
	actionLogger.deleteAllLogs();
}

/// @brief A drum of type @p T added to the kit's clip on a row of its own and selected, the clip's selection left on
///        the low-pass filter it had for the sound drum before.
template <typename T>
void select_drum_of_type() {
	auto* const clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	auto* const kit = static_cast<Kit*>(clip->output);
	clip->selectedParam =
	    project::PluginParam{.plugin = project::OwnerPlugin::INSTRUMENT,
		                     .target = *deluge::modulation::params::kSoundParamShortcuts[kLpfX][kLpfY]};
	clip->lastSelectedParamShortcutX = kLpfX;
	clip->lastSelectedParamShortcutY = kLpfY;
	// The view last opened on this kit, so its opening keeps the selection.
	clip->lastSelectedOutputType = OutputType::KIT;
	T* const drum = deluge::ui::scenes::spec::detail::place<T>();
	kit->addDrum(drum);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* const stack = setupModelStackWithTimelineCounter(memory, currentSong, clip);
	int32_t index = 0;
	NoteRow* const row = clip->createNewNoteRowForKit(stack, /*atStart=*/false, &index);
	row->setDrum(drum, kit, stack->addNoteRow(index, row));
	kit->select_drum(drum);
}

inline void select_midi_drum() {
	select_drum_of_type<MIDIDrum>();
}

inline void select_gate_drum() {
	select_drum_of_type<GateDrum>();
}

/// @brief How many runs a scene leg must make of @p cases (each case stopped and playing), and how many of them are
///        against the scene's own frozen frames (the cases `main` decides and the open rows'), counted from the ledger
///        apart from the leg's loop.
struct ExpectedRuns {
	size_t runs = 0;
	size_t scenes = 0;
};
template <typename Ran>
ExpectedRuns expected_runs(std::span<const LedgerCase> cases, Ran ran) {
	ExpectedRuns out;
	for (const LedgerCase& lc : cases) {
		if (!ran(lc)) {
			continue;
		}
		out.runs += 2;
		for (const bool playing : {false, true}) {
			out.scenes += scene_decides(lc) || mask_of(lc).oled_d_row == kCvEditorScreenRow
			                      || refrozen(run_name(lc.c.name, playing))
			                  ? 1
							  : 0;
		}
	}
	return out;
}

// ---- The leg: the root view against each case's frozen frames ----
// It takes the example's `self`, which CppSpec's `expect` names.

/// @brief The differences from the frozen frames the root view's runs show for a named reason.
inline constexpr auto kRootViewNamed = std::to_array<diff::NamedDifference>({
    // A gold knob's push at the root view that changes a setting is the user's setting write, an undo step here
    // (P5-5 2a): main recorded none, so the history holds one more from it on. A push that only moves the page the
    // knobs show (a chain's filter or mod FX page) is selection, which folds, as on main.
    {.run = "overview_gold_push_select midi (stopped)",
	 .step = 2,
	 .field = "model",
	 .legacy = "undo=0 redo=0",
	 .scene = "undo=1 redo=0",
	 .steps_added = 1},
    {.run = "overview_gold_push_select midi (playing)",
	 .step = 2,
	 .field = "model",
	 .legacy = "undo=0 redo=0",
	 .scene = "undo=1 redo=0",
	 .steps_added = 1},
    // The select encoder's turn of the audio track's mode is the user's setting write, an undo step here (P5-5 2a):
    // main recorded none, so the history holds one more from it on.
    {.run = "walk audio seed 6 (stopped)",
	 .step = 27,
	 .field = "model",
	 .legacy = "undo=1 redo=0",
	 .scene = "undo=2 redo=0",
	 .steps_added = 1},
    {.run = "walk audio seed 6 (playing)",
	 .step = 27,
	 .field = "model",
	 .legacy = "undo=1 redo=0",
	 .scene = "undo=2 redo=0",
	 .steps_added = 1},
    // The marker editor's moves are a menu's setting writes, each run of them an undo step here (P5-5 2a), and so are
    // the mode's later turns, each a run of its own after the edits between: main recorded none, so the step an undo
    // took back was the marker's, and the scene's history holds three more from then than the turn above left it.
    {.run = "walk audio seed 6 (stopped)",
	 .step = 90,
	 .field = "model",
	 .legacy = "undo=1 redo=1",
	 .scene = "undo=5 redo=1",
	 .steps_added = 3},
    {.run = "walk audio seed 6 (playing)",
	 .step = 90,
	 .field = "model",
	 .legacy = "undo=1 redo=1",
	 .scene = "undo=5 redo=1",
	 .steps_added = 3},
    // Their next undo takes back the marker's step, where main's took back the edit before it: the sides part for good.
    {.run = "walk audio seed 6 (stopped)", .step = 105, .field = "oled", .lasts = true},
    {.run = "walk audio seed 6 (playing)", .step = 105, .field = "oled", .lasts = true},
    // A type change, a preset step and a new instrument are undo steps (TRACK_EDIT, 33) where legacy cleared the
    // history (P5-5 2b-ii-b): the history holds the steps before it and the change from there on.
    // A walk's UNDO that undoes such a step, where legacy's cleared history had none, parts the histories for good.
    {.run = "type_changed_away synth (stopped)",
	 .step = 5,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "type_changed_away synth (playing)",
	 .step = 5,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "type_buttons synth (stopped)",
	 .step = 1,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "type_buttons midi (stopped)",
	 .step = 3,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "type_buttons cv (stopped)",
	 .step = 1,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "type_buttons synth (playing)",
	 .step = 1,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "type_buttons midi (playing)",
	 .step = 3,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "type_buttons cv (playing)",
	 .step = 1,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "walk synth seed 1 (stopped)",
	 .step = 44,
	 .field = "model",
	 .legacy = "undo=2",
	 .scene = "undo=7",
	 .steps_added = 5},
    {.run = "walk kit_row seed 2 (stopped)",
	 .step = 201,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=30",
	 .steps_added = 30},
    {.run = "walk kit_entire seed 3 (stopped)",
	 .step = 379,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=29",
	 .steps_added = 29},
    {.run = "walk midi seed 4 (stopped)",
	 .step = 59,
	 .field = "model",
	 .legacy = "undo=6",
	 .scene = "undo=13",
	 .steps_added = 7},
    {.run = "walk cv seed 5 (stopped)",
	 .step = 110,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=7",
	 .steps_added = 7},
    {.run = "walk arrangement seed 7 (stopped)",
	 .step = 407,
	 .field = "model",
	 .legacy = "undo=1",
	 .scene = "undo=26",
	 .steps_added = 25},
    {.run = "walk synth seed 8 (stopped)",
	 .step = 27,
	 .field = "model",
	 .legacy = "undo=0 redo=0",
	 .scene = "undo=1 redo=1",
	 .lasts = true},
    {.run = "walk synth seed 1 (playing)",
	 .step = 44,
	 .field = "model",
	 .legacy = "undo=2",
	 .scene = "undo=7",
	 .steps_added = 5},
    {.run = "walk kit_row seed 2 (playing)",
	 .step = 201,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=30",
	 .steps_added = 30},
    {.run = "walk kit_entire seed 3 (playing)",
	 .step = 379,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=29",
	 .steps_added = 29},
    {.run = "walk midi seed 4 (playing)",
	 .step = 59,
	 .field = "model",
	 .legacy = "undo=3",
	 .scene = "undo=10",
	 .steps_added = 7},
    {.run = "walk cv seed 5 (playing)",
	 .step = 110,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=7",
	 .steps_added = 7},
    {.run = "walk arrangement seed 7 (playing)",
	 .step = 407,
	 .field = "model",
	 .legacy = "undo=1",
	 .scene = "undo=26",
	 .steps_added = 25},
    {.run = "walk synth seed 8 (playing)",
	 .step = 27,
	 .field = "model",
	 .legacy = "undo=0 redo=0",
	 .scene = "undo=1 redo=1",
	 .lasts = true},
    // A Back (undo) after such a step undoes one legacy's cleared history did not hold: the histories part for good.
    {.run = "type_buttons synth (stopped)", .step = 3, .field = "model", .lasts = true},
    {.run = "type_buttons cv (stopped)", .step = 3, .field = "model", .lasts = true},
    {.run = "type_buttons synth (playing)", .step = 3, .field = "model", .lasts = true},
    {.run = "type_buttons cv (playing)", .step = 3, .field = "model", .lasts = true},
    {.run = "walk synth seed 1 (stopped)", .step = 233, .field = "model", .lasts = true},
    {.run = "walk kit_row seed 2 (stopped)", .step = 225, .field = "model", .lasts = true},
    {.run = "walk kit_entire seed 3 (stopped)", .step = 387, .field = "model", .lasts = true},
    {.run = "walk midi seed 4 (stopped)", .step = 210, .field = "model", .lasts = true},
    {.run = "walk cv seed 5 (stopped)", .step = 214, .field = "model", .lasts = true},
    {.run = "walk synth seed 1 (playing)", .step = 233, .field = "model", .lasts = true},
    {.run = "walk kit_row seed 2 (playing)", .step = 225, .field = "model", .lasts = true},
    {.run = "walk kit_entire seed 3 (playing)", .step = 387, .field = "model", .lasts = true},
    {.run = "walk midi seed 4 (playing)", .step = 210, .field = "model", .lasts = true},
    {.run = "walk cv seed 5 (playing)", .step = 214, .field = "model", .lasts = true},
});

/// @brief What the root view's leg ran: every run, and those of the root view's own cases.
struct RootViewRuns {
	size_t ran = 0;
	size_t root_view_cases = 0;
};

/// @brief Every case of @p cases, stopped and playing: its frozen frames against the automation view's, the cancelled
///        popups left out on both sides (`NoCancels`), the frame before the first step included. Every case must
///        be ported and agree: no case goes compared by nothing.
template <typename Self>
RootViewRuns agrees_through_root_view(Self& self, std::span<const LedgerCase> cases) {
	am::Rig rig{K::SYNTH};
	am::ShimSide shim{rig};
	// Made after the side's own, so it is the capture in force.
	deluge::ui::scenes::spec::PopupCapture popups;
	shim.share_popups(popups);
	RootViewRuns runs;
	size_t scenes = 0;
	for (const bool playing : {false, true}) {
		for (const LedgerCase& lc : cases) {
			expect(ported(lc)).to_be_true(lc.c.name + " is ported");
			if (!ported(lc)) {
				continue;
			}
			const diff::Case c{.name = run_name(lc.c.name, playing), .steps = lc.c.steps, .mask = frozen_mask(lc)};
			const std::optional<std::vector<diff::Frame>> want = frozen(c.name);
			expect(want.has_value()).to_be_true(c.name + " is frozen");
			if (!want) {
				continue;
			}
			rig.kind = lc.song;
			rig.playing = playing;
			rig.prepare = lc.prepare;
			const CaseDigest digest{lc};
			diff::FrozenSide oracle{*want};
			am::NoCancels oracle_raised{oracle};
			am::NoCancels shim_raised{shim};
			const std::string differs =
			    diff::report_named(c, diff::run_named(c, oracle_raised, shim_raised, kRootViewNamed));
			expect(differs).to_equal(std::string{});
			++runs.ran;
			runs.root_view_cases += lc.task == kRootViewTask ? 1 : 0;
			scenes += run_reference(lc, playing).from != FrozenFrom::Legacy ? 1 : 0;
		}
	}
	rig.playing = false;
	rig.prepare = nullptr;
	const ExpectedRuns expected = expected_runs(cases, [](const LedgerCase& lc) { return ported(lc); });
	expect(runs.ran).to_equal(expected.runs, "every run the leg owes");
	expect(scenes).to_equal(expected.scenes, "every run against the scene's own frozen frames");
	return runs;
}

inline size_t root_view_case_count(std::span<const LedgerCase> cases) {
	return static_cast<size_t>(std::ranges::count(cases, kRootViewTask, &LedgerCase::task));
}

} // namespace deluge::ui::test::automation_ledger
