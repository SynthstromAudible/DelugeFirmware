#pragma once
/// @file
/// @brief The automation differential's case ledger and its legs: `AutomationScene` against legacy `AutomationView`,
///        case by case, through the differential driver.
///
/// Each case names the completeness-ledger row it closes (the ledger is kept beside the branch, not in the tree), the
/// task that ports it, and the context it plays in, and runs with the song stopped and again playing. A case still
/// pending its task plays into legacy alone, opening on the view in its context; the task that ports its row runs it
/// against the scene. A case `main` decides (the velocity fold, and where `next`'s legacy draws what `main` does
/// not) names the parity-script snapshot recorded on `main` that it is compared with on the emulator, not with legacy.
///
/// The scene is compared with every case's frozen frames (`tests/golden/ui/automation_oracle/cases/`), never with the
/// live view: legacy's frames where legacy is the reference, the scene's own where `main` decides or where the scene
/// draws what an open ledger row says `main` draws (`frozen_reference`). Legacy's leg checks its live frames against
/// the frozen ones, so the frozen frames stay legacy's until the view is deleted; then they are the only reference.
/// The freezer (`freeze/automation_oracles_spec.cpp`) records them.
///
/// The legs run apart, one spec file each, so each file stays well inside the scenes-spec timeout:
/// `automation_differential_spec` (the cases into legacy and the examples), `automation_differential_scene_spec` (the
/// scene's own shell), `automation_differential_root_view_spec` (the scene's root view) and
/// `automation_differential_walks_spec` (the seeded walks on every leg).

#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/views/instrument_clip_helpers.h"
#include "io/midi/mapping_index.h"
#include "io/midi/midi_device_manager.h"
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
#include "modulation/params/param_targets.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "processing/players/playing_value.h"
#include "project/controller_mapping.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/owner_plugin.h"
#include "project/param_node.h"
#include "project/song.h"
#include "storage/storage_manager.h"
#include "support/automation_rig.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/automation/velocity.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/arrangement_scroll.h"
#include "ui/scenes/bind/ports/velocity_edits.h"

#include "cppspec.hpp"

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
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
	/// What else the case waits on besides its task: a shared port another lane is building.
	std::string_view awaits{};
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
	    // An empty row's audition press: `main` makes a new synth track there, the scene does nothing yet
	    // (`kAwaiting`).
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

/// @brief The cells that wait on another lane's shared port, by gesture and context, and what they wait on.
struct Awaiting {
	std::string_view gesture;
	uint8_t contexts;
	std::string_view on;
};
constexpr std::array kAwaiting{
    Awaiting{"scale_toggle", kInstrument, "the instrument clip screen's scale button, shared with the clip view"},
    Awaiting{"note_scale", kNoteEditor, "the note editor's SCALE, ported with the clip view's scale button (T20)"},
    Awaiting{"scale_held_root_flash", bit(K::SYNTH) | bit(K::MIDI) | bit(K::CV),
             "SCALE held on the overview, ported with the clip view's scale button (T20); the sidebar's default root "
             "flash is checked against legacy in note_grid_legacy_spec"},
    Awaiting{"save_kit_row", bit(K::KIT),
             "the kit LED under a guest the scene opens, ported with the clip view's buttons (T20)"},
    // The rig's legacy side makes no track for the press either, so run now the case would pass without showing the
    // gap: it waits until the new-track path runs there.
    Awaiting{"audition_empty_row", bit(K::ARRANGEMENT),
             "the root-view program's arranger (T21): a new synth track on an empty row's audition press"},
};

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
			for (const Awaiting& a : kAwaiting) {
				if (a.gesture == g.name && (a.contexts & bit(k)) != 0) {
					lc.awaits = a.on;
				}
			}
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
///        row 1 on square 2, row 5 on squares 5 and 9. Its last part, opened after the kit's, may find square 5's
///        row-3 note moved by the script's earlier unfolded press; the fold's press sets that column's highest
///        whatever it was, so the values `main` shows there do not depend on it.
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

/// @brief Where `a01-automation-fold`'s last part reaches each of its snapshots.
enum class SynthFold : uint8_t {
	Unfolded, ///< synth_unfolded_editor
	Folded,   ///< synth_folded
	Press,    ///< synth_fold_press
	Fine,     ///< synth_fold_fine
};

/// @brief `a01-automation-fold`'s last part on `main_synth_song`: row 3's velocity shortcut with its audition let go,
///        AFFECT ENTIRE, a press on column 5 and a detent right, up to @p stage.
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

/// @brief The task whose cases need the root view's shell (the menu over the view, the settings the global controls
///        push, the rename scene pushed on it): they run against the scene through the root view alone.
constexpr uint8_t kRootViewTask = 18;
/// The root-view cases whose digest carries the knobs' indicator levels.
constexpr std::array<std::string_view, 7> kKnobCases{
    "note_editor_entry_ends_a_held_pad",  "menu_view_gold_turns_are_the_editors",
    "editor_gold_turns_show_the_knobs",   "range_gold_turns_show_both_ends",
    "menu_view_range_shows_both_ends",    "pad_selection_shows_the_column_and_range",
    "menu_view_timer_puts_the_rings_back"};

/// @brief Whether a case runs against the scene: its task has landed and it waits on no other lane.
inline bool ported(const LedgerCase& lc) {
	return lc.task <= kPortedThrough && lc.awaits.empty();
}

/// @brief The ledger row of the instrument clip's sidebar: its mute and audition columns, which the frozen frames of
///        the scene's cases in the instrument clip contexts take from legacy's run, and which the scene draws
///        unmasked.
constexpr uint16_t kClipSidebarRow = 125;

/// @brief The ledger row a CV clip's param editor screen stands for: `next`'s legacy draws it blank for an expression
///        lane the walk selected, where `main` draws the param's three lines (a01-automation-cv's walk snapshots).
constexpr uint16_t kCvEditorScreenRow = 218;

/// @brief The D-row a MIDI walk's editor screen on CC 119 stands for: after a pad held in another CC's editor, the
///        stopped view shows CC 119's current value where legacy, whose overview made every CC it drew, shows another.
constexpr uint16_t kHeldCcValueRow = 301;

/// @brief What a case leaves out of the comparison: a CV clip's screen while a param editor its select turn walked into
///        is on it; the MIDI walk's CC 119 editor screen (`kHeldCcValueRow`).
inline diff::Mask mask_of(const LedgerCase& lc) {
	diff::Mask mask = lc.c.mask;
	if (lc.c.name == "walk midi seed 4") {
		mask.oled_d_row = kHeldCcValueRow;
		mask.oled_when = " c0=0:2:119@8,7 ";
	}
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

/// @brief The instrument clip sidebar's pads in @p lc's frames: its mute and audition columns in an instrument clip
///        context, and in the arrangement's song only while the view is on its synth clip (an undo from the arranger
///        opens it there, as legacy and `main` do); none elsewhere.
inline diff::Mask clip_sidebar_pads(const LedgerCase& lc) {
	diff::Mask pads;
	const bool arrangement = lc.song == K::ARRANGEMENT;
	if ((bit(lc.song) & kInstrument) != 0 || lc.song == K::KIT_NO_ROW || arrangement) {
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			pads.mask_pad(kMute, y, kClipSidebarRow);
			pads.mask_pad(kAudition, y, kClipSidebarRow);
		}
		if (arrangement) {
			pads.pads_when = " ctx=synth ";
		}
	}
	return pads;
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
	Legacy,   ///< legacy's view: it is the reference
	Scene,    ///< the scene on its own shell
	RootView, ///< the scene through its root view, for a case only the root view runs
};

/// @brief Where a case's frozen frames come from, and what makes them the reference.
struct FrozenReference {
	FrozenFrom from = FrozenFrom::Legacy;
	/// For the scene's: the snapshot recorded on `main` that decides the case, or the ledger row the scene's frames
	/// stand for where `next`'s legacy draws what `main` does not; for legacy's, the fix row a fixes' case pins.
	std::string evidence;
	/// Whether the scene's frames carry legacy's sidebar columns: the instrument clip's mute and audition columns,
	/// whose reference is legacy's until the instrument clip lane's sidebar lands.
	bool sidebar_from_legacy = false;
};

/// @brief The upstream `main` the emulator snapshots that decide a case were recorded on.
inline constexpr std::string_view kMainImage = "main b6d9dafcd";

/// @brief Whether @p lc's frames show the instrument clip's sidebar columns (`kClipSidebarRow`).
inline bool shows_clip_sidebar(const LedgerCase& lc) {
	return clip_sidebar_pads(lc).pads.any();
}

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
///        editor's blink); the scene's where it draws a CV clip's walked param editor as `main` does and legacy draws
///        it blank, with legacy's sidebar columns where the case shows them; legacy's otherwise.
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
		ref = {.from = scene,
		       .evidence = std::format("ledger row {}, open: the CV param editor's screen after the select walk, blank "
		                               "on next's legacy; emulator a01-automation-cv on {}, to confirm at the flip",
		                               kCvEditorScreenRow, kMainImage)};
	}
	else {
		if (lc.ledger_row >= kFirstFixRow && lc.ledger_row <= kLastFixRow) {
			ref.evidence = std::format("ledger row {}, fixed; legacy's frames carry it", lc.ledger_row);
		}
		return ref;
	}
	if (shows_clip_sidebar(lc)) {
		ref.sidebar_from_legacy = true;
		ref.evidence += std::format("; sidebar from legacy (row {})", kClipSidebarRow);
	}
	return ref;
}

/// @brief @p scene's frames with legacy's sidebar columns from @p legacy, in each frame showing @p lc's
///        `clip_sidebar_pads` (the frame's model holding their `pads_when`, when they have one).
inline std::vector<diff::Frame> with_legacy_sidebar(const LedgerCase& lc, std::vector<diff::Frame> scene,
                                                    const std::vector<diff::Frame>& legacy) {
	const diff::Mask mask = clip_sidebar_pads(lc);
	for (size_t i = 0; i < std::min(scene.size(), legacy.size()); ++i) {
		if (!mask.pads_when.empty() && scene[i].model.find(mask.pads_when) == std::string::npos) {
			continue;
		}
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			for (const uint8_t x : {kMute, kAudition}) {
				if (mask.pads.test(y * diff::Mask::kColumns + x)) {
					scene[i].pads[y][x] = legacy[i].pads[y][x];
				}
			}
		}
	}
	return scene;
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

/// @brief What legacy's live frames leave out against a case's frozen frames: nothing where they are legacy's, and
///        `mask_of`'s where they are the scene's.
inline diff::Mask legacy_check_mask(const LedgerCase& lc) {
	return frozen_reference(lc).from == FrozenFrom::Legacy ? diff::Mask{} : mask_of(lc);
}

/// @brief `kReferenceFile`'s text for @p cases: a line a run, `<file><TAB><side><TAB><evidence>`, the side `legacy`,
///        `scene` or `root_view`, the evidence `-` where there is none.
inline std::string reference_text(std::span<const LedgerCase> cases) {
	std::string out;
	for (const bool playing : {false, true}) {
		for (const LedgerCase& lc : cases) {
			const FrozenReference ref = frozen_reference(lc);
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

/// @brief The cases `main` decides whose snapshot the parity scripts do not take yet: the note editor's and the
///        fold's tasks add each one, and any other case must name its snapshot.
constexpr std::array kAwaitingSnapshot{std::string_view{"note_blurred_adjust"}};

/// @brief Whether the parity script @p emulator names (`<script>` or `<script>:<snapshot>`) exists and, when it names
///        a snapshot, takes it.
inline bool emulator_snapshot_exists(std::string_view emulator) {
	const size_t colon = emulator.find(':');
	const std::string script{emulator.substr(0, colon)};
	const std::optional<std::string> text = diff::read_file(std::filesystem::path{DELUGE_REPO_ROOT} / "tests"
	                                                        / "ui-scripts" / "parity" / (script + ".txt"));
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
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* const stack = currentSong->setupModelStackWithCurrentClip(memory);
	const std::optional<project::ParamTarget> target = deluge::modulation::params::kSoundParamShortcuts[kLpfX][kLpfY];
	if (!target) {
		return std::nullopt;
	}
	ModelStackWithAutoParam* const param = automationView.getModelStackWithParamForClip(
	    stack, getCurrentClip(), false,
	    project::PluginParam{.plugin = project::OwnerPlugin::INSTRUMENT, .target = *target});
	return param != nullptr && param->autoParam != nullptr ? deluge::edits::addressFor(*param) : std::nullopt;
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
		out.scenes += scene_decides(lc) || mask_of(lc).oled_d_row == kCvEditorScreenRow ? 2 : 0;
	}
	return out;
}

// ---- The legs: each case played into legacy against its frozen frames, and the scene against them on each host ----
// Each takes the example's `self`, which CppSpec's `expect` names.

/// @brief Every case of @p cases played into legacy, stopped and playing, each opening on the view in its context,
///        its frames checked against the frozen ones: exactly where legacy's are frozen, under the case's mask where
///        the scene's are; a case `main` decides is the scene's alone. The fixes' rows write their digests
///        (`note_digest`).
template <typename Self>
void plays_into_legacy(Self& self, std::span<const LedgerCase> cases) {
	am::Rig rig{K::SYNTH};
	am::LegacySide legacy{rig, false, true};
	for (const bool playing : {false, true}) {
		for (const LedgerCase& lc : cases) {
			const diff::Case c{.name = run_name(lc.c.name, playing), .steps = lc.c.steps};
			rig.kind = lc.song;
			rig.playing = playing;
			rig.prepare = lc.prepare;
			const CaseDigest digest{lc};
			const std::vector<diff::Frame> frames = diff::record(c, legacy);
			expect(frames.size()).to_equal(c.steps.size() + 1);
			if (lc.ledger_row >= kFirstFixRow && lc.ledger_row <= kLastFixRow && !playing) {
				for (size_t i = 0; i < frames.size(); ++i) {
					note_digest(std::format("{} frame {}{}", c.name, i,
					                        i == 0 ? std::string{} : " after " + diff::describe(c.steps[i - 1])),
					            frames[i].model);
				}
			}
			// The case starts on the automation view's overview, in its context, as the root; a case whose song
			// leaves a param selected starts on its editor.
			const std::string& first = frames.front().model;
			expect(first).to_contain(std::format(" mode={} ctx={} ", lc.start_mode, expected_context(lc.song)), c.name);
			expect(first).to_contain(std::string{" root=t "}, c.name);
			const std::optional<std::vector<diff::Frame>> want = frozen(c.name);
			if (!want) {
				continue; // reported by the example that holds every case's file
			}
			if (frozen_reference(lc).sidebar_from_legacy) {
				// The sidebar columns the scene's frames took from legacy are legacy's live ones, frame by frame.
				const std::vector<diff::Frame> lent = with_legacy_sidebar(lc, *want, frames);
				for (size_t i = 0; i < std::min(lent.size(), want->size()); ++i) {
					expect(diff::describe_pads(lent[i], {}))
					    .to_equal(diff::describe_pads((*want)[i], {}), std::format("{} frame {}'s sidebar", c.name, i));
				}
			}
			if (scene_decides(lc)) {
				continue;
			}
			const FrozenFrom from = frozen_reference(lc).from;
			const diff::Case compared{.name = c.name, .steps = c.steps, .mask = legacy_check_mask(lc)};
			diff::FrozenSide oracle{*want};
			diff::FrozenSide live{frames};
			// The root view's frames hold no cancels (the shared shell records none): compared as its leg compares
			// them.
			am::NoCancels oracle_raised{oracle};
			am::NoCancels live_raised{live};
			const bool root_view = from == FrozenFrom::RootView;
			expect(diff::report(compared, root_view ? diff::run(compared, oracle_raised, live_raised)
			                                        : diff::run(compared, oracle, live)))
			    .to_equal(std::string{});
		}
	}
	rig.playing = false;
	rig.prepare = nullptr;
}

/// @brief Every ported case of @p cases but the root view's own, stopped and playing: its frozen frames against the
///        scene's on its own shell.
/// @return How many runs agreed or not (each case twice).
template <typename Self>
size_t agrees_on_scene_shell(Self& self, std::span<const LedgerCase> cases) {
	am::Rig rig{K::SYNTH};
	deluge::ui::scenes::spec::PopupCapture popups;
	am::SceneSide scene{rig, popups};
	const auto runs_here = [](const LedgerCase& lc) { return ported(lc) && lc.task != kRootViewTask; };
	size_t ran = 0;
	size_t scenes = 0;
	for (const bool playing : {false, true}) {
		for (const LedgerCase& lc : cases) {
			if (!runs_here(lc)) {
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
			expect(diff::report(c, diff::run(c, oracle, scene))).to_equal(std::string{});
			++ran;
			scenes += frozen_reference(lc).from != FrozenFrom::Legacy ? 1 : 0;
		}
	}
	rig.playing = false;
	rig.prepare = nullptr;
	const ExpectedRuns expected = expected_runs(cases, runs_here);
	expect(ran).to_equal(expected.runs, "every run the leg owes");
	expect(scenes).to_equal(expected.scenes, "every run against the scene's own frozen frames");
	return ran;
}

/// @brief What the root view's leg ran: every run, and those of the root view's own cases.
struct RootViewRuns {
	size_t ran = 0;
	size_t root_view_cases = 0;
};

/// @brief Every ported case of @p cases, stopped and playing: its frozen frames against the scene's through its root
///        view, each side's cancelled popups refused. No legacy side is made: the frozen frames are the reference.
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
			expect(diff::report(c, diff::run(c, oracle_raised, shim_raised))).to_equal(std::string{});
			++runs.ran;
			runs.root_view_cases += lc.task == kRootViewTask ? 1 : 0;
			scenes += frozen_reference(lc).from != FrozenFrom::Legacy ? 1 : 0;
		}
	}
	rig.playing = false;
	rig.prepare = nullptr;
	const ExpectedRuns expected = expected_runs(cases, [](const LedgerCase& lc) { return ported(lc); });
	expect(runs.ran).to_equal(expected.runs, "every run the leg owes");
	expect(scenes).to_equal(expected.scenes, "every run against the scene's own frozen frames");
	return runs;
}

} // namespace deluge::ui::test::automation_ledger
