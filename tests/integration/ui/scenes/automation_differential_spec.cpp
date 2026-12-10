/// @file
/// @brief `AutomationScene` against legacy `AutomationView`, case by case, through the differential driver.
///
/// Each case names the completeness-ledger row it closes (the ledger is kept beside the branch, not in the tree), the
/// task that ports it, and the context it plays in, and runs with the song stopped and again playing. A case still
/// pending its task plays into legacy alone, opening on the view in its context; the task that ports its row runs it
/// against the scene. A case `main` decides (the velocity fold, and where `next`'s legacy draws what `main` does
/// not) names the parity-script snapshot recorded on `main` that it is compared with on the emulator, not with legacy.
///
/// The examples after the cases pin `main`'s behaviour where a fix was proposed: a learned CC and the menu writing a
/// lane under the param editor, a single pad's write and its undo. With `AUTOMATION_FIXES_OUT` naming a file they write
/// the digests they read there.

#include "support/automation_rig.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"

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
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/automation/velocity.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/arrangement_scroll.h"
#include "ui/scenes/bind/ports/velocity_edits.h"

#include "cppspec.hpp"

#include <algorithm>
#include <array>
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

#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace am = deluge::ui::test::automation;
namespace ne = deluge::ui::test::note_edit;
namespace project = deluge::project;
namespace bind = deluge::ui::scenes::bind;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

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
std::string pending(const LedgerCase& lc) {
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

std::string_view context_name(K k) {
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
uint8_t note_row(K k, size_t i) {
	return k == K::KIT || k == K::KIT_AFFECT_ENTIRE ? ne::kKitRows[i] : ne::kNoteRows[i];
}

/// @brief Into the param editor from the overview: the low-pass filter's shortcut, or on a CV clip (whose expression
///        shortcut's first press selects nothing on legacy) the select encoder's first expression param.
Steps editor(K k) {
	return k == K::CV ? Steps{}.turn(EncoderRole::Select, 1) : Steps{}.pad(kLpfX, kLpfY);
}

/// @brief Into the note editor: the clip's first note row auditioned, the velocity shortcut, the audition let go.
Steps note_editor(K k) {
	const uint8_t row = note_row(k, 0);
	return Steps{}.down(kAudition, row).pad(kVelocityX, kVelocityY).up(kAudition, row);
}

/// @brief SHIFT + CLIP: back to the overview.
Steps to_overview() {
	return Steps{}.chord(ButtonId::Shift, ButtonId::Clip);
}

/// @brief A range: a pad held, a second in another column, both let go.
Steps range() {
	return Steps{}.down(2, 1).down(10, 6).up(10, 6).up(2, 1);
}

/// @brief SHIFT + the interpolation shortcut.
Steps interpolation_toggle() {
	return Steps{}.shift_pad(kInterpolationX, kInterpolationY);
}

/// @brief The menu over the param editor (the "menu view"): CLIP back to the clip view, SHIFT + the low-pass
///        filter's shortcut there opens its menu page, CLIP on the page puts the automation view's editor under it.
Steps menu_view() {
	return Steps{}.tap(ButtonId::Clip).shift_pad(kLpfX, kLpfY).tap(ButtonId::Clip);
}

/// @brief The task a gesture of task @p t is ported in for context @p k: the arrangement context's own task for the
///        overview's, the editor's and the walk's.
uint8_t task_for(K k, uint8_t t) {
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
const std::vector<Gesture>& gestures() {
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
std::vector<LedgerCase> cell_cases() {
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

void automate_lpf();
void select_midi_drum();
void select_gate_drum();

/// @brief The cases a context or a song of their own pins: a kit with no row selected, and a lane automated before
///        the view opens.
std::vector<LedgerCase> own_song_cases() {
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
std::vector<LedgerCase> fix_cases() {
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
void add_kit_note(size_t row, int32_t x, int32_t velocity) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* const stack = currentSong->setupModelStackWithCurrentClip(memory);
	ModelStackWithNoteRow* const on = getCurrentInstrumentClip()->getNoteRowOnScreen(ne::kKitRows[row], stack);
	if (on != nullptr && on->getNoteRowAllowNull() != nullptr) {
		ne::detail::add_note(on, x, velocity);
	}
}

/// @brief The kit's first row given notes on squares 4, 6, 7, 8, 10, 11 and 13, so every square from 2 to 14 has a
///        note starting: a ramp from square 2 to square 14 runs over 13 step columns.
void kit_thirteen_steps() {
	for (const int32_t x : {4, 6, 7, 8, 10, 11, 13}) {
		add_kit_note(0, x, 60);
	}
}

/// @brief The kit's second row given a note on square 2 at 80, where its first row has one at 60: a column of two
///        rows at different velocities.
void kit_shared_column() {
	add_kit_note(1, 2, 80);
}

/// @brief The clip's row @p row (the kit's from the bottom, or the melodic clip's on screen), cleared of its notes.
ModelStackWithNoteRow* cleared_row(K k, size_t row, ModelStackWithTimelineCounter* stack) {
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
void song_of(K k, std::span<const std::vector<std::pair<int32_t, int32_t>>> notes) {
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
void main_kit_song() {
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
void main_synth_song() {
	const std::array<std::vector<std::pair<int32_t, int32_t>>, 3> notes{{
	    {{2, 64}},
	    {{2, 64}, {5, 64}, {9, 64}, {13, 64}},
	    {{5, 64}, {9, 64}},
	}};
	song_of(K::SYNTH, notes);
}

/// @brief `main_kit_song` with square 4 at 55 on the first row and 110 on the second, as the end of
///        `a01-automation-kit-entire` sets it before its scale's tie.
void main_kit_scale_tie() {
	const std::array<std::vector<std::pair<int32_t, int32_t>>, 3> notes{{
	    {{0, 64}, {4, 55}, {8, 64}, {12, 64}},
	    {{2, 64}, {3, 55}, {4, 110}, {6, 64}, {7, 55}, {10, 64}, {11, 55}},
	    {{1, 64}, {5, 64}, {9, 64}},
	}};
	song_of(K::KIT_AFFECT_ENTIRE, notes);
}

/// @brief `main_kit_song` with square 13 at 18 on the first row and 37 on the second, as the end of
///        `a01-automation-kit-entire` adds them before its scale that `main` rounds down.
void main_kit_scale_down() {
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
Steps main_kit_fold(KitFold stage) {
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
Steps main_synth_fold(SynthFold stage) {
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
std::vector<LedgerCase> main_cases() {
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

std::vector<WalkGesture> walk_alphabet(K k) {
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
std::vector<LedgerCase> walks(uint8_t through_task) {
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

/// @brief Every case: the cells, the fixes' cases, the cases `main` decides, and the walks over every gesture.
std::vector<LedgerCase> all_cases() {
	std::vector<LedgerCase> out = cell_cases();
	std::ranges::move(own_song_cases(), std::back_inserter(out));
	std::ranges::move(fix_cases(), std::back_inserter(out));
	std::ranges::move(main_cases(), std::back_inserter(out));
	std::ranges::move(walks(17), std::back_inserter(out));
	return out;
}

/// @brief The context `automation::context_text` reads for a case of @p k.
std::string_view expected_context(K k) {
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

/// @brief Whether a case runs against the scene: its task has landed, it waits on no other lane, and legacy decides it.
bool ported(const LedgerCase& lc) {
	return lc.task <= kPortedThrough && lc.awaits.empty() && !lc.main_decides();
}

/// @brief The ledger row the instrument clip's sidebar stands for while its mute and audition columns wait on the
///        instrument clip lane's `ClipSidebar::rows`: masked in the instrument clip contexts.
constexpr uint16_t kClipSidebarRow = 125;

/// @brief The ledger row a CV clip's param editor screen stands for: `next`'s legacy draws it blank for an expression
///        lane the walk selected, where `main` draws the param's three lines (a01-automation-cv's walk snapshots).
constexpr uint16_t kCvEditorScreenRow = 218;

/// @brief What a case leaves out of the comparison: an instrument clip's sidebar columns, and a CV clip's screen while
///        a param editor its select turn walked into is on it.
diff::Mask mask_of(const LedgerCase& lc) {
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
	// The arrangement's song: an undo from the arranger opens the view on its synth clip, as legacy and `main` do.
	const bool arrangement = lc.song == K::ARRANGEMENT;
	if ((bit(lc.song) & kInstrument) != 0 || lc.song == K::KIT_NO_ROW || arrangement) {
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			mask.mask_pad(kMute, y, kClipSidebarRow);
			mask.mask_pad(kAudition, y, kClipSidebarRow);
		}
		if (arrangement) {
			mask.pads_when = " ctx=synth ";
		}
	}
	return mask;
}

/// @brief A case's name for one run: stopped or playing.
std::string run_name(std::string_view name, bool playing) {
	return std::format("{} ({})", name, playing ? "playing" : "stopped");
}

/// @brief The cases `main` decides whose snapshot the parity scripts do not take yet: the note editor's and the
///        fold's tasks add each one, and any other case must name its snapshot.
constexpr std::array kAwaitingSnapshot{std::string_view{"note_blurred_adjust"}};

/// @brief Whether the parity script @p emulator names (`<script>` or `<script>:<snapshot>`) exists and, when it names
///        a snapshot, takes it.
bool emulator_snapshot_exists(std::string_view emulator) {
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
void note_digest(std::string_view label, const std::string& digest) {
	const char* const out = std::getenv("AUTOMATION_FIXES_OUT");
	if (out == nullptr || *out == '\0') {
		return;
	}
	std::ofstream{out, std::ios::app} << label << '\n' << digest << "\n\n";
}

/// @brief A live run of steps into the legacy view, from the case's start, a frame after each.
struct LegacyRun {
	am::Rig rig;
	am::LegacySide side{rig};
	uint32_t at_ms = diff::kFirstFrameMs;
	diff::Frame last;

	explicit LegacyRun(K kind) : rig(kind) {
		side.enter();
		last = side.frame(at_ms);
	}
	void feed(const Steps& steps) {
		for (const diff::Step& step : steps.s) {
			at_ms += 1;
			side.feed(step, at_ms);
			at_ms += step.wait_ms;
			last = side.frame(at_ms);
		}
	}
	/// @brief Time passing with no input, then a frame.
	void settle(uint16_t ms) { feed(Steps{}.idle(ms)); }
};

/// @brief Where the scene's own frames for the fold's cases are frozen: the fold has no legacy counterpart, so the
///        scene's frames, checked against `main`'s snapshots, are what a later scene is compared with.
std::filesystem::path fold_oracle_dir() {
	return std::filesystem::path{DELUGE_REPO_ROOT} / "tests" / "golden" / "ui" / "automation_oracle" / "fold";
}

/// @brief The fold's cases: those `main` decides that the fold's task ports.
constexpr uint8_t kFoldTask = 16;

/// @brief A live run of steps into the scene, from the case's start on a fresh song of @p kind (made ready by
///        @p prepare), a frame after each; the popups every frame raised are kept in order.
struct SceneRun {
	am::Rig rig;
	am::LegacySide legacy{rig, false};
	am::SceneSide side{rig, legacy.popups()};
	uint32_t at_ms = diff::kFirstFrameMs;
	diff::Frame last;
	std::string popups;

	explicit SceneRun(K kind, void (*prepare)() = nullptr) : rig(kind) {
		rig.prepare = prepare;
		side.enter();
		last = side.frame(at_ms);
	}
	void feed(const Steps& steps) {
		for (const diff::Step& step : steps.s) {
			at_ms += 1;
			side.feed(step, at_ms);
			at_ms += step.wait_ms;
			last = side.frame(at_ms);
			popups += last.popups;
		}
	}
	[[nodiscard]] static const deluge::ui::scenes::automation::AutomationScene& scene() {
		return am::SceneSide::scene();
	}
};

/// @brief The highest velocity of the square at column @p x on the kit's row @p row (from the bottom), or the melodic
///        clip's row @p row; 0 for none.
int square_velocity(K k, size_t row, uint8_t x) {
	const bind::VelocityFacts& facts = deluge::gui::shell_host::velocity_facts();
	const project::ClipAddress clip{.clip_id = currentSong->getCurrentClip()->id()};
	return facts.row_squares(facts.row_at(clip, note_row(k, row))).squares[x].highest;
}

/// @brief Whether a frame's model shows AFFECT ENTIRE's LED lit.
bool affect_entire_lit(const std::string& model) {
	const std::string led = std::format("b{} ", static_cast<int>(ButtonId::AffectEntire));
	return model.find(" " + led) != std::string::npos || model.find("=" + led) != std::string::npos;
}

/// @brief The low-pass filter's lane on the current clip's instrument, as the param editor writes it.
std::optional<project::ParamAddress> lpf_address() {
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
void automate_lpf() {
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

void select_midi_drum() {
	select_drum_of_type<MIDIDrum>();
}

void select_gate_drum() {
	select_drum_of_type<GateDrum>();
}

/// @brief The nodes of the lane @p address names.
std::vector<project::ParamNode> nodes_of(const project::ParamAddress& address) {
	std::vector<project::ParamNode> out;
	if (const project::DocAutoParam* lane = currentSong->project.resolveParam(address)) {
		for (const project::ParamNode& node : lane->nodes) {
			out.push_back(node);
		}
	}
	return out;
}

/// @brief The nodes in @p after that @p before does not hold, as `pos/value` with `~` for a ramped one.
std::string new_nodes(const std::vector<project::ParamNode>& before, const std::vector<project::ParamNode>& after) {
	std::string out;
	for (const project::ParamNode& node : after) {
		if (std::ranges::find(before, node) == before.end()) {
			out += std::format(" {}/{}{}", node.pos, node.value, node.interpolated ? "~" : "");
		}
	}
	return out;
}

/// @brief Every node of @p nodes, as `new_nodes` writes them.
std::string nodes_text(const std::vector<project::ParamNode>& nodes) {
	return new_nodes({}, nodes);
}

/// @brief Whether any of @p after's nodes that @p before does not hold is ramped to.
bool any_new_ramp(const std::vector<project::ParamNode>& before, const std::vector<project::ParamNode>& after) {
	return std::ranges::any_of(after, [&](const project::ParamNode& node) {
		return node.interpolated && std::ranges::find(before, node) == before.end();
	});
}

/// @brief What a write changes: the lane's nodes and current value, the undo depth and the last step's type.
struct Probe {
	std::vector<project::ParamNode> nodes;
	int32_t value = 0;
	int32_t undo = 0;
	int32_t last = -1;
	[[nodiscard]] std::string log() const { return std::format("undo={} last={}", undo, last); }
	[[nodiscard]] std::string text() const {
		return std::format("value={} {} nodes:{}", value, log(), nodes_text(nodes));
	}
};

/// @brief The lane @p address names, and the undo log, as they stand.
Probe probe(const project::ParamAddress& address) {
	Probe out{.nodes = nodes_of(address), .undo = ne::undo_steps()};
	if (const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(*currentSong, address);
	    lane && lane->auto_param != nullptr) {
		out.value = deluge::players::shownValue(*lane);
	}
	if (const Action* last = actionLogger.firstAction[BEFORE]) {
		out.last = static_cast<int32_t>(last->type);
	}
	return out;
}

/// @brief The CC the examples learn onto the low-pass filter, and its channel.
constexpr uint8_t kLearnedCc = 21;
constexpr uint8_t kLearnedChannel = 0;

/// @brief The low-pass filter of the current clip's instrument learned to `kLearnedCc`, as a knob's learn makes it.
void learn_lpf() {
	const Output* const output = getCurrentClip()->output;
	deluge::edits::learnMappingFor(
	    project::MidiCommand{.channel_or_zone = kLearnedChannel, .note_or_cc = kLearnedCc},
	    project::OwnerParamTarget{
	        .owner = {.kind = project::ControlsAddress::Kind::OUTPUT, .id = output->id().value_or(0)},
	        .param = *deluge::modulation::params::kSoundParamShortcuts[kLpfX][kLpfY]});
}

/// @brief `kLearnedCc` at @p value on DIN, as the app's MIDI input hands it over.
void send_learned_cc(uint8_t value) {
	deluge::midi::refreshMappingIndex();
	bool thru = false;
	playbackHandler.midiCCReceived(MIDIDeviceManager::dinMIDIPorts, kLearnedChannel, kLearnedCc, value, &thru);
}

} // namespace

// clang-format off
describe automation_differential("scenes/automation AutomationScene against AutomationView's frames", $ {
	it("lands a select turn where legacy's walk does, wrapping both ways and entering from nothing selected", _ {
		using deluge::ui::scenes::automation::walk_index;
		expect(walk_index(5, 1, 1).value_or(99)).to_equal(size_t{2});
		expect(walk_index(5, 4, 1).value_or(99)).to_equal(size_t{0});
		expect(walk_index(5, 0, -1).value_or(99)).to_equal(size_t{4});
		expect(walk_index(5, 2, -12).value_or(99)).to_equal(size_t{0});
		expect(walk_index(5, 3, 635).value_or(99)).to_equal(size_t{3});
		expect(walk_index(5, std::nullopt, 1).value_or(99)).to_equal(size_t{0});
		expect(walk_index(5, std::nullopt, -1).value_or(99)).to_equal(size_t{4});
		expect(walk_index(5, std::nullopt, 7).value_or(99)).to_equal(size_t{1});
		expect(walk_index(0, 0, 1).has_value()).to_be_false();
		expect(walk_index(5, 2, 0).has_value()).to_be_false();
	});

	it("plays every case into legacy, stopped and playing, each opening on the view in its context", _ {
		am::Rig rig{K::SYNTH};
		am::LegacySide legacy{rig};
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : all_cases()) {
				const diff::Case c{.name = run_name(lc.c.name, playing), .steps = lc.c.steps};
				rig.kind = lc.song;
				rig.playing = playing;
				rig.prepare = lc.prepare;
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
				expect(first).to_contain(std::format(" mode={} ctx={} ", lc.start_mode, expected_context(lc.song)),
				                         c.name);
				expect(first).to_contain(std::string{" root=t "}, c.name);
			}
		}
		rig.playing = false;
		rig.prepare = nullptr;
	});

	it("agrees with legacy's frames on every ported case, stopped and playing, on the scene's own shell", _ {
		am::Rig rig{K::SYNTH};
		am::LegacySide legacy{rig, false, true};
		am::SceneSide scene{rig, legacy.popups()};
		size_t ran = 0;
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : all_cases()) {
				if (!ported(lc) || lc.task == kRootViewTask) {
					continue;
				}
				const diff::Case c{.name = run_name(lc.c.name, playing), .steps = lc.c.steps, .mask = mask_of(lc)};
				rig.kind = lc.song;
				rig.playing = playing;
				rig.prepare = lc.prepare;
				expect(diff::report(c, diff::run(c, legacy, scene))).to_equal(std::string{});
				++ran;
			}
		}
		rig.playing = false;
		rig.prepare = nullptr;
		expect(ran).to_be_greater_than(size_t{0});
	});

	it("agrees with legacy's frames on every ported case, stopped and playing, through the scene's root view", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide shim{rig};
		am::LegacySide legacy{rig, false, true};
		shim.share_popups(legacy.popups());
		size_t ran = 0;
		size_t root_view_cases = 0;
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : all_cases()) {
				if (!ported(lc)) {
					continue;
				}
				const diff::Case c{.name = run_name(lc.c.name, playing), .steps = lc.c.steps, .mask = mask_of(lc)};
				rig.kind = lc.song;
				rig.playing = playing;
				rig.prepare = lc.prepare;
				am::NoCancels legacy_raised{legacy};
				am::NoCancels shim_raised{shim};
				am::detail::g_live_values = lc.c.name == "menu_write_over_editor_steps";
				am::detail::g_knob_levels = std::ranges::contains(kKnobCases, lc.c.name);
				expect(diff::report(c, diff::run(c, legacy_raised, shim_raised))).to_equal(std::string{});
				am::detail::g_live_values = false;
				am::detail::g_knob_levels = false;
				++ran;
				root_view_cases += lc.task == kRootViewTask ? 1 : 0;
			}
		}
		rig.playing = false;
		rig.prepare = nullptr;
		expect(ran).to_be_greater_than(size_t{0});
		expect(root_view_cases).to_be_greater_than(size_t{0});
	});

	// The arranger's scene runs under the automation view on both sides: each case starts it afresh, so the RECORD
	// cases agree alone and in either order.
	it("agrees with legacy's frames on the RECORD cases alone and in either order", _ {
		const std::vector<LedgerCase> cases = all_cases();
		const auto named = [&](std::string_view gesture) -> const LedgerCase* {
			const std::string name = std::format("{} {}", gesture, context_name(K::ARRANGEMENT));
			const auto found = std::ranges::find(cases, name, [](const LedgerCase& lc) { return lc.c.name; });
			return found != cases.end() ? &*found : nullptr;
		};
		const std::vector<std::vector<std::string_view>> orders{
		    {"status_record_hold"},
		    {"status_record_arm", "status_record_hold", "status_record_hold_audition"},
		    {"status_record_hold_audition", "status_record_hold", "status_record_arm", "status_record_hold_leaves"},
		};
		for (const auto& order : orders) {
			am::Rig rig{K::ARRANGEMENT};
			am::LegacySide legacy{rig, false, true};
			am::SceneSide scene{rig, legacy.popups()};
			for (const std::string_view name : order) {
				const LedgerCase* const found = named(name);
				expect(found).not_().to_be_null(std::string{name});
				if (found == nullptr) {
					continue;
				}
				const LedgerCase& lc = *found;
				const diff::Case c{.name = run_name(lc.c.name, false), .steps = lc.c.steps, .mask = mask_of(lc)};
				rig.kind = lc.song;
				rig.playing = false;
				rig.prepare = lc.prepare;
				expect(diff::report(c, diff::run(c, legacy, scene))).to_equal(std::string{});
			}
		}
	});

	// The param editor's lane is the owner's selection in the model: a selection made, then cleared, under the view
	// (as the menu or an undo makes it) moves the scene as it moves legacy.
	it("follows the model's selection made and cleared under it, as legacy does", _ {
		am::Rig rig{K::SYNTH};
		am::LegacySide legacy{rig, false};
		am::SceneSide scene{rig, legacy.popups()};
		const auto run = [](diff::Side& side) {
			std::vector<diff::Frame> frames;
			side.enter();
			uint32_t at = diff::kFirstFrameMs;
			frames.push_back(side.frame(at));
			const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
			const project::ParamTarget pan = *deluge::modulation::params::kSoundParamShortcuts[kPanX][kPanY];
			deluge::gui::shell_host::automation_selection().select_param(owner, pan, std::nullopt);
			frames.push_back(side.frame(at += 10));
			deluge::gui::shell_host::automation_selection().clear_param(owner);
			frames.push_back(side.frame(at += 10));
			return frames;
		};
		const std::vector<diff::Frame> was = run(legacy);
		const std::vector<diff::Frame> got = run(scene);
		expect(got.size()).to_equal(was.size());
		for (size_t i = 0; i < std::min(was.size(), got.size()); ++i) {
			// The instrument clip's sidebar, as every synth case masks it.
			const std::string_view field =
			    diff::first_difference(was[i], got[i], mask_of(LedgerCase{.song = K::SYNTH}));
			expect(std::string{field}).to_equal(std::string{}, std::format("frame {}: {}", i, got[i].model));
		}
		expect(got[1].model).to_contain(std::string{" mode=p "});
		expect(got[2].model).to_contain(std::string{" mode=o "});
	});

	// A colour turn under an audition is a row edit whether or not it moves anything (main's `commandShiftColour`):
	// the audition's release closes the nudge step it began. The audition is the session's here, as the sidebar that
	// begins one is not this scene's yet.
	it("marks the auditioned row edited on a SHIFT colour turn, as main does", _ {
		am::Rig rig{K::SYNTH};
		am::LegacySide legacy{rig, false};
		am::SceneSide scene{rig, legacy.popups()};
		scene.enter();
		auto& session = deluge::gui::ui::shared_note_edit_session();
		session.audition_press(ne::kNoteRows[0], project::PitchRow{.clip = project::ClipId{getCurrentClip()->id()},
		                                                          .pitch = 60});
		expect(session.row_edited()).to_be_false("before the turn");
		uint32_t at = diff::kFirstFrameMs;
		scene.feed(diff::Step::press(ButtonId::Shift, true), ++at);
		scene.feed(diff::Step::turn(EncoderRole::Vertical, 1), ++at);
		scene.feed(diff::Step::press(ButtonId::Shift, false), ++at);
		expect(session.row_edited()).to_be_true("after the turn");
		session.end_auditions();
	});

	// SHIFT + a vertical turn with a kit row auditioned moves that row's own colour, wrapping at 72, and files no undo
	// step (main's `commandShiftColour`). Legacy's audition is its sidebar's; the scene's is the session's, as the
	// sidebar that begins one is not this scene's yet.
	it("moves an auditioned kit row's own colour on a SHIFT turn, wrapping, as main does", _ {
		const uint8_t y = note_row(K::KIT, 0);
		const auto row_colour = [y] {
			const ::NoteRow* const row = getCurrentInstrumentClip()->getNoteRowOnScreen(y, currentSong);
			return row != nullptr ? std::optional<int32_t>{row->colourOffset()} : std::nullopt;
		};
		const auto undo_step_filed = [] { return actionLogger.firstAction[BEFORE] != nullptr; };
		// The row starts at 18 on each side, whatever colour the song's seed gave it, so the second turn passes zero
		// and wraps.
		const auto pin_colour = [y] {
			::NoteRow* const row = getCurrentInstrumentClip()->getNoteRowOnScreen(y, currentSong);
			if (row != nullptr) {
				row->setColourOffset(18);
			}
			return row != nullptr;
		};
		std::optional<int32_t> legacy_after;
		bool legacy_logged = false;
		{
			LegacyRun run{K::KIT};
			expect(pin_colour()).to_be_true("legacy's row pinned");
			run.feed(Steps{}
			             .down(kAudition, y)
			             .hold(ButtonId::Shift)
			             .turn(EncoderRole::Vertical, -10)
			             .turn(EncoderRole::Vertical, -10)
			             .release(ButtonId::Shift)
			             .up(kAudition, y));
			legacy_after = row_colour();
			legacy_logged = undo_step_filed();
		}
		expect(legacy_after).to_equal(std::optional<int32_t>{70}, "legacy moves the row's colour, wrapping at 72");

		am::Rig rig{K::KIT};
		am::LegacySide legacy{rig, false};
		am::SceneSide scene{rig, legacy.popups()};
		scene.enter();
		expect(pin_colour()).to_be_true("the scene's row pinned");
		auto& session = deluge::gui::ui::shared_note_edit_session();
		session.audition_press(y, deluge::gui::views::clip_row_address_at(y));
		uint32_t at = diff::kFirstFrameMs;
		scene.feed(diff::Step::press(ButtonId::Shift, true), ++at);
		scene.feed(diff::Step::turn(EncoderRole::Vertical, -10), ++at);
		scene.feed(diff::Step::turn(EncoderRole::Vertical, -10), ++at);
		scene.feed(diff::Step::press(ButtonId::Shift, false), ++at);
		session.end_auditions();
		expect(row_colour()).to_equal(legacy_after, "the same row's colour after");
		expect(undo_step_filed()).to_equal(legacy_logged, "an undo step filed as legacy files one");
	});

	it("opens SELECT's menu at the clip's root, the song's in the arrangement, or the note editor's with pad selection "
	   "and a pad held",
	   _ {
		const auto menu_after_select = [](const Steps& steps, size_t select_at, K k = K::SYNTH) {
			am::Rig rig{k};
			am::LegacySide legacy{rig, false, true};
			am::SceneSide scene{rig, legacy.popups()};
			scene.enter();
			uint32_t at = diff::kFirstFrameMs;
			std::string model;
			for (size_t i = 0; i < steps.s.size(); ++i) {
				scene.feed(steps.s[i], ++at);
				if (i == select_at) {
					model = scene.frame(++at).model;
				}
			}
			return model;
		};
		const Steps plain = editor(K::SYNTH).tap(ButtonId::SelectEnc).tap(ButtonId::Back);
		const Steps held = editor(K::SYNTH)
		                       .shift_pad(kPadSelectionX, kPadSelectionY)
		                       .down(4, 3)
		                       .tap(ButtonId::SelectEnc)
		                       .up(4, 3)
		                       .tap(ButtonId::Back);
		const auto sound = static_cast<int>(deluge::ui::scenes::menu::MenuContext::Root::Sound);
		const auto note_editor = static_cast<int>(deluge::ui::scenes::menu::MenuContext::Root::NoteEditor);
		// The SELECT tap is a press and a release: the frame after the release shows the menu.
		expect(menu_after_select(plain, editor(K::SYNTH).s.size() + 1))
		    .to_contain(std::format(" menu_root={} depth=0", sound));
		expect(menu_after_select(held, held.s.size() - 4)).to_contain(std::format(" menu_root={} ", note_editor));
		// The arrangement's SELECT opens the song's root, its own params, over the editor and the overview.
		const auto song = static_cast<int>(deluge::ui::scenes::menu::MenuContext::Root::Song);
		const Steps arranged = editor(K::ARRANGEMENT).tap(ButtonId::SelectEnc).tap(ButtonId::Back);
		expect(menu_after_select(arranged, editor(K::ARRANGEMENT).s.size() + 1, K::ARRANGEMENT))
		    .to_contain(std::format(" menu_root={} depth=0", song));
		const Steps overview = Steps{}.tap(ButtonId::SelectEnc).tap(ButtonId::Back);
		expect(menu_after_select(overview, 1, K::ARRANGEMENT)).to_contain(std::format(" menu_root={} depth=0", song));
	});

	// Another drum selected under a kit row's param editor sends the editor back to the overview, the clip's
	// selection cleared: an audition on another row selects it, on both sides. The scene resets on its own input only,
	// so its side auditions too.
	it("goes back to the overview when another drum is selected under the editor, as legacy does", _ {
		const uint8_t other = note_row(K::KIT, 1);
		std::string legacy_after;
		{
			LegacyRun run{K::KIT};
			run.feed(editor(K::KIT));
			expect(run.last.model).to_contain(std::string{" mode=p "}, "legacy's editor");
			run.feed(Steps{}.pad(kAudition, other));
			legacy_after = run.last.model;
		}
		expect(legacy_after).to_contain(std::string{" mode=o "}, "legacy's overview");
		expect(legacy_after).to_contain(std::string{" c0=- "}, "legacy clears the clip's selection");
		// A mute press on another row goes back to the overview too, and selects that row's drum, so the drum the
		// scene follows changes with it.
		{
			LegacyRun run{K::KIT};
			run.feed(editor(K::KIT));
			const ::Drum* const before = static_cast<Kit*>(getCurrentClip()->output)->selected_drum();
			run.feed(Steps{}.pad(kMute, other));
			expect(run.last.model).to_contain(std::string{" mode=o "}, "legacy's overview after the mute press");
			const ::Drum* const after = static_cast<Kit*>(getCurrentClip()->output)->selected_drum();
			expect(after).not_().to_equal(before, "the mute press selects the other drum");
		}

		am::Rig rig{K::KIT};
		am::LegacySide legacy{rig, false};
		am::SceneSide scene{rig, legacy.popups()};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		for (const diff::Step& step : editor(K::KIT).s) {
			scene.feed(step, ++at);
		}
		expect(scene.frame(++at).model).to_contain(std::string{" mode=p "}, "the scene's editor");
		const ::Drum* const before = static_cast<Kit*>(getCurrentClip()->output)->selected_drum();
		for (const diff::Step& step : Steps{}.pad(kAudition, other).s) {
			scene.feed(step, ++at);
		}
		expect(static_cast<Kit*>(getCurrentClip()->output)->selected_drum())
		    .not_()
		    .to_equal(before, "the audition selects the other drum");
		const std::string after = scene.frame(++at).model;
		expect(after).to_contain(std::string{" mode=o "}, "the scene's overview");
		expect(after).to_contain(std::string{" c0=- "}, "the scene clears the clip's selection");
	});

	// Back into the note editor on a pitch with no row (the clip view's rows scrolled under the selected pad row):
	// `main` makes the pitch's row as the view first draws the row's name, before any input; the scene makes it as it
	// opens.
	it("makes the selected pitch's row as it resumes into the note editor, before any input, as main does", _ {
		// CLIP's press opens the view; its release would be the scene's first input, so the case ends before it.
		const Steps steps = note_editor(K::SYNTH).tap(ButtonId::Clip).turn(EncoderRole::Vertical, 5).hold(ButtonId::Clip);
		const auto run = [&](diff::Side& side) {
			side.enter();
			uint32_t at = diff::kFirstFrameMs;
			(void)side.frame(at);
			for (const diff::Step& step : steps.s) {
				side.feed(step, ++at);
				(void)side.frame(++at);
			}
			return ne::model_digest() + " sel=" + std::to_string(InstrumentClipView::selected_row_y());
		};
		am::Rig rig{K::SYNTH};
		am::LegacySide legacy{rig, false};
		const std::string legacy_rows = run(legacy);
		am::SceneSide scene{rig, legacy.popups()};
		const std::string scene_rows = run(scene);
		expect(static_cast<int>(am::SceneSide::scene().mode()))
		    .to_equal(static_cast<int>(deluge::ui::scenes::automation::Mode::Note), "the scene resumed into the note editor");
		expect(scene_rows).to_equal(legacy_rows);
	});

	it("names the ledger row and the task each case waits on", _ {
		for (const LedgerCase& lc : all_cases()) {
			expect(lc.ledger_row).to_be_greater_than(0);
			expect(static_cast<int>(lc.task)).to_be_greater_than(9, lc.c.name + " waits on " + pending(lc));
			// The bound is 19: the CC rename waits on the root view, whose shell carries the scene it pushes.
			expect(static_cast<int>(lc.task)).to_be_less_than(19, lc.c.name + " waits on " + pending(lc));
		}
	});

	it("ties every case main decides to a snapshot recorded on main", _ {
		size_t decided = 0;
		size_t awaiting_seen = 0;
		for (const LedgerCase& lc : all_cases()) {
			if (lc.main_decides()) {
				++decided;
				expect(emulator_snapshot_exists(lc.emulator)).to_be_true(lc.c.name + " -> " + std::string{lc.emulator});
				const bool awaiting = std::ranges::find(kAwaitingSnapshot, lc.c.name) != kAwaitingSnapshot.end();
				const bool names_snapshot = lc.emulator.find(':') != std::string_view::npos;
				expect(names_snapshot).not_().to_equal(awaiting, lc.c.name + " names a snapshot unless it awaits one");
				awaiting_seen += awaiting ? 1 : 0;
			}
		}
		expect(decided).to_equal(main_cases().size() + kDecidedCells.size());
		expect(awaiting_seen).to_equal(kAwaitingSnapshot.size());
	});

	// A learned CC over the param editor, with nothing held and with pads held, after a ramped range: `main` writes no
	// ramped node for it. The view's interpolation flags are reset after each of the editor's own writes, so the
	// region write the model reads them in sees them off. Each CC is checked to have written: the lane's value moves
	// and the undo log takes a step or a different last step.
	it("writes a learned CC over the param editor without a ramp, as main does", _ {
		LegacyRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		expect(automationView.interpolation).to_be_true("interpolation starts on");
		run.feed(range());
		const std::optional<project::ParamAddress> lpf = lpf_address();
		expect(lpf.has_value()).to_be_true("the low-pass filter's lane");
		if (!lpf) {
			return;
		}
		note_digest("learned: after the range", run.last.model);
		const std::vector<project::ParamNode> ranged = nodes_of(*lpf);
		expect(std::ranges::any_of(ranged, [](const project::ParamNode& n) { return n.interpolated; }))
		    .to_be_true("the editor's range ramps");
		learn_lpf();
		// One CC, its write checked: the lane's nodes, value and the undo log before and after.
		const auto cc = [&](std::string_view label, uint8_t value) {
			const Probe before = probe(*lpf);
			send_learned_cc(value);
			run.settle(10);
			const Probe after = probe(*lpf);
			note_digest(std::format("learned: {}: {} -> {}", label, before.text(), after.text()), run.last.model);
			expect(after.value).not_().to_equal(before.value, std::string{label} + ": the value moves");
			expect(after.log()).not_().to_equal(before.log(), std::string{label} + ": the undo log takes it");
			expect(any_new_ramp(before.nodes, after.nodes)).to_be_false(new_nodes(before.nodes, after.nodes));
		};
		// The knob's first CC places it and writes nothing; the next ones write, each after a step of another kind
		// (a further CC with nothing between would join the open step).
		send_learned_cc(0);
		run.settle(10);
		note_digest("learned: CC 0, nothing held, the knob placed", run.last.model);
		cc("CC 127, nothing held", 127);
		// Each held pad writes its own square (the editor's write) before the CC: compare from there.
		run.feed(Steps{}.down(10, 6));
		cc("CC 20 with (10,6) held", 20);
		run.feed(Steps{}.down(12, 2).down(15, 2));
		cc("CC 100 with (10,6), (12,2) and (15,2) held", 100);
		run.feed(Steps{}.up(15, 2).up(12, 2).up(10, 6));
	});

	// The same learned CC in the note editor over a held note: the note's region is the knobs' region, so the write
	// reaches the region path while the automation view is the root. It steps.
	it("writes a learned CC over a held note in the note editor as a step, as main does", _ {
		LegacyRun run{K::SYNTH};
		run.feed(editor(K::SYNTH).then(range()));
		const std::optional<project::ParamAddress> lpf = lpf_address();
		expect(lpf.has_value()).to_be_true("the low-pass filter's lane");
		if (!lpf) {
			return;
		}
		const std::vector<project::ParamNode> ranged = nodes_of(*lpf);
		learn_lpf();
		run.feed(to_overview().then(note_editor(K::SYNTH)).down(2, 6).wait(600));
		expect(run.last.model).to_contain(std::string{" mode=n "});
		send_learned_cc(110);
		run.settle(10);
		const std::vector<project::ParamNode> after = nodes_of(*lpf);
		run.feed(Steps{}.up(2, 6));
		note_digest("learned in the note editor: CC 110 over the held note at square 2", run.last.model);
		note_digest("learned in the note editor: new nodes:" + new_nodes(ranged, after), "");
		expect(new_nodes(ranged, after).empty()).to_be_false("the held note's region is written");
		expect(any_new_ramp(ranged, after)).to_be_false(new_nodes(ranged, after));
	});

	// The menu's value over the param editor (the menu view), with nothing held, a pad held and a range held, after
	// a ramped range: `main` writes no ramped node for it. Each turn is checked to have written (the lane's value
	// moves); the turns go down from the filter's open default, three detents at a time, clear of its floor.
	it("writes the menu's value over the param editor without a ramp, as main does", _ {
		LegacyRun run{K::SYNTH};
		run.feed(editor(K::SYNTH).then(range()));
		const std::optional<project::ParamAddress> lpf = lpf_address();
		expect(lpf.has_value()).to_be_true("the low-pass filter's lane");
		if (!lpf) {
			return;
		}
		run.feed(menu_view());
		expect(automationView.onMenuView).to_be_true(run.last.model);
		const auto turn = [&](std::string_view label) {
			const Probe before = probe(*lpf);
			run.feed(Steps{}.turn(EncoderRole::Select, -3));
			const Probe after = probe(*lpf);
			note_digest(std::format("menu: {}: {} -> {}", label, before.text(), after.text()), run.last.model);
			expect(after.value).not_().to_equal(before.value, std::string{label} + ": the value moves");
			expect(any_new_ramp(before.nodes, after.nodes)).to_be_false(new_nodes(before.nodes, after.nodes));
		};
		turn("Select -3, nothing held");
		// Each held pad writes its own square (the editor's write) before the turn: compare from there.
		run.feed(Steps{}.down(5, 3).wait(600));
		turn("Select -3 with (5,3) held past the hold time");
		run.feed(Steps{}.up(5, 3).down(8, 5).down(12, 5));
		turn("Select -3 with (8,5) and (12,5) held");
		run.feed(Steps{}.up(12, 5).up(8, 5).tap(ButtonId::Back));
	});

	// A range lasts while its first pad is held: the upper knob edits its second end after that pad is let go. Once
	// the hold ends, the range is gone: a knob writes the knobs' region, and no end of the range is edited again.
	it("keeps a range while its hold lasts and no end of it after, as main does", _ {
		LegacyRun run{K::SYNTH};
		run.feed(editor(K::SYNTH).down(2, 1).wait(600).down(10, 6).wait(600).up(10, 6));
		const std::optional<project::ParamAddress> lpf = lpf_address();
		expect(lpf.has_value()).to_be_true("the low-pass filter's lane");
		if (!lpf) {
			return;
		}
		expect(automationView.multiPadPressSelected).to_be_true("the range lasts while (2,1) is held");
		const std::vector<project::ParamNode> ranged = nodes_of(*lpf);
		run.feed(Steps{}.turn(EncoderRole::GoldUpper, 2));
		const std::vector<project::ParamNode> turned = nodes_of(*lpf);
		note_digest("range kept: the upper knob over the released end:" + new_nodes(ranged, turned), run.last.model);
		expect(new_nodes(ranged, turned).empty()).to_be_false("the range's second end is edited");
		run.feed(Steps{}.up(2, 1));
		expect(automationView.multiPadPressSelected).to_be_false("the range ends with its hold");
		expect(automationView.rightPadSelectedX).to_equal(int32_t{kNoSelection});
		const std::vector<project::ParamNode> released = nodes_of(*lpf);
		run.feed(Steps{}.turn(EncoderRole::GoldUpper, 1));
		const std::vector<project::ParamNode> after = nodes_of(*lpf);
		note_digest("range gone: the upper knob after the hold:" + new_nodes(released, after), run.last.model);
		expect(nodes_text(after)).to_equal(nodes_text(released));
	});

	// One pad's write is one undo step, and its lane is what one write of the same region makes: `main` writes the
	// region twice, and the second write changes nothing.
	it("files a single pad's write as one undo step, its lane as one write makes it, as main does", _ {
		LegacyRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		const std::optional<project::ParamAddress> lpf = lpf_address();
		expect(lpf.has_value()).to_be_true("the low-pass filter's lane");
		if (!lpf) {
			return;
		}
		const int32_t undo_before = ne::undo_steps();
		const std::vector<project::ParamNode> before = nodes_of(*lpf);
		note_digest("single pad: before", run.last.model);
		run.feed(Steps{}.pad(4, 3));
		const std::vector<project::ParamNode> written = nodes_of(*lpf);
		const int32_t undo_written = ne::undo_steps();
		note_digest("single pad: after (4,3)", run.last.model);
		run.feed(Steps{}.tap(ButtonId::Back));
		const std::vector<project::ParamNode> undone = nodes_of(*lpf);
		const int32_t undo_undone = ne::undo_steps();
		note_digest("single pad: after BACK 1", run.last.model);
		run.feed(Steps{}.tap(ButtonId::Back));
		const std::vector<project::ParamNode> undone_twice = nodes_of(*lpf);
		note_digest("single pad: after BACK 2", run.last.model);
		expect(undo_written).to_equal(undo_before + 1);
		expect(undo_undone).to_equal(undo_before);
		expect(nodes_text(undone)).to_equal(nodes_text(before));
		expect(nodes_text(undone_twice)).to_equal(nodes_text(before));

		// The same region written once, as the editor's single press writes it: a node on each side at the lane's
		// value there, then the pad's square.
		const auto zoom = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
		const int32_t start = 4 * zoom;
		const auto centre = std::ranges::find_if(written, [&](const project::ParamNode& n) { return n.pos == start; });
		expect(nodes_text(written)).to_contain(std::format(" {}/", start), "the pad's square starts a node");
		if (centre == written.end()) {
			return;
		}
		constexpr int32_t kNodeWidth = 3;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* const stack = currentSong->setupModelStackWithCurrentClip(memory);
		ModelStackWithAutoParam* const param =
		    automationView.getModelStackWithParamForClip(stack, getCurrentClip(), true);
		const int32_t left = deluge::players::valuePossiblyAtPos(*param, start - kNodeWidth);
		const int32_t right = deluge::players::valuePossiblyAtPos(*param, start + kNodeWidth);
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		using Resolve = deluge::edits::SetParamValue::Resolve;
		deluge::edits::SetParamValue left_edit{*lpf, left, start - kNodeWidth, kNodeWidth, Resolve::EXACT};
		deluge::edits::SetParamValue right_edit{*lpf, right, start + kNodeWidth, kNodeWidth, Resolve::EXACT};
		deluge::edits::SetParamValue pad_edit{*lpf, centre->value, start, zoom, Resolve::EXACT};
		(void)deluge::edits::apply(ctx, left_edit);
		(void)deluge::edits::apply(ctx, right_edit);
		(void)deluge::edits::apply(ctx, pad_edit);
		const std::vector<project::ParamNode> once = nodes_of(*lpf);
		run.settle(10);
		note_digest("single pad: the same region written once", run.last.model);
		expect(nodes_text(once)).to_equal(nodes_text(written));
	});

	// The arrangement context's sidebar reads the arrangement's rows as they stand at each frame and press, the context
	// shown throughout: a track added after the others takes a row with its status pad at the next frame, a tap there
	// mutes that track, and the track moved and then removed leaves its rows as the arrangement now has them.
	it("follows the arrangement's tracks as they are added, moved and removed beneath it", _ {
		am::Rig rig{K::ARRANGEMENT};
		am::LegacySide legacy{rig, false};
		am::SceneSide scene{rig, legacy.popups()};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		const bind::ArrangementRows& rows = deluge::gui::shell_host::arrangement_rows();
		const auto lit = [&] {
			const diff::Frame f = scene.frame(++at);
			std::string column;
			for (size_t row = 0; row < diff::Mask::kRows; ++row) {
				column += f.pads[row][kMute] == diff::Frame::Rgb{} ? '.' : '#';
			}
			return column;
		};
		const auto row_of = [&](project::TrackId track) -> std::optional<uint8_t> {
			const auto on_screen = rows.rows_on_screen();
			for (size_t y = 0; y < on_screen.size(); ++y) {
				if (on_screen[y] == track) {
					return static_cast<uint8_t>(y);
				}
			}
			return std::nullopt;
		};
		const auto tap = [&](uint8_t y) {
			for (const diff::Step& step : Steps{}.pad(kMute, y).s) {
				scene.feed(step, ++at);
			}
		};
		// The arrangement's first rows on the screen from the bottom row up.
		currentSong->persistentView.arrangementYScroll = 0;
		const std::string before = lit();

		Instrument* const added = StorageManager::createNewNonAudioInstrument(OutputType::MIDI_OUT, 5, 0);
		currentSong->addOutput(added, false);
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		added->setupWithoutActiveClip(setupModelStackWithSong(memory, currentSong));
		deluge::model::clip_writes::adopt_all(*currentSong);
		deluge::bridge::refresh_topology(*currentSong);
		const project::TrackId track{added->id().value_or(0)};
		const std::string with = lit();
		expect(std::ranges::count(with, '#')).to_equal(std::ranges::count(before, '#') + 1, before + " -> " + with);
		const std::optional<uint8_t> row = row_of(track);
		expect(row.has_value()).to_be_true("the added track has a row");
		if (!row) {
			return;
		}
		tap(*row);
		expect(added->mutedInArrangementMode).to_be_true("its status pad mutes it");

		expect(deluge::gui::shell_host::move_track(track, -1)).to_be_true("the track moves down");
		deluge::bridge::refresh_topology(*currentSong);
		const std::optional<uint8_t> moved = row_of(track);
		expect(moved.has_value()).to_be_true("the moved track has a row");
		if (moved) {
			expect(static_cast<int>(*moved)).not_().to_equal(static_cast<int>(*row), "the moved track's row");
			(void)lit();
			tap(*moved);
		}
		expect(added->mutedInArrangementMode).to_be_false("its new row's status pad unmutes it");

		expect(deluge::gui::shell_host::delete_track(track).has_value()).to_be_true("the track is removed");
		deluge::bridge::refresh_topology(*currentSong);
		expect(lit()).to_equal(before);
	});

	// Legacy's graphics routine runs the arranger's frame once per frame period, playing or stopped; a tick for input
	// between frames runs none.
	it("runs the arrangement's frame once per frame period, stopped, whatever ticks between", _ {
		am::Rig rig{K::ARRANGEMENT};
		am::LegacySide legacy{rig, false};
		am::SceneSide scene{rig, legacy.popups()};
		scene.enter();
		expect(am::SceneSide::scene().frame_driven()).to_be_true("the arrangement context is frame-driven");
		// The entry's tick ran the first frame; ticks every millisecond for ten frame periods run ten more.
		expect(scene.arrangement_frames(1, 10 * deluge::ui::shell::kGraphicsRoutineMs)).to_equal(10u);
	});

	it("runs no arrangement frame in a clip's context", _ {
		am::Rig rig{K::SYNTH};
		am::LegacySide legacy{rig, false};
		am::SceneSide scene{rig, legacy.popups()};
		scene.enter();
		expect(am::SceneSide::scene().frame_driven()).to_be_false("a clip's context is not frame-driven");
		expect(scene.arrangement_frames(1, 10 * deluge::ui::shell::kGraphicsRoutineMs)).to_equal(0u);
	});

	// The song's VU meter on: the arrangement's status and audition pads take no press, the track left as it was.
	it("leaves the arrangement's sidebar alone under the VU meter, as legacy does", _ {
		am::Rig rig{K::ARRANGEMENT};
		am::LegacySide legacy{rig, false, true};
		am::SceneSide scene{rig, legacy.popups()};
		const diff::Case c{.name = "sidebar_under_vu_meter arrangement",
		                   .steps = Steps{}.pad(kMute, 0).down(kAudition, 0).up(kAudition, 0).s};
		view.knobFocus().vu_meter = true;
		const std::string divergence = diff::report(c, diff::run(c, legacy, scene));
		const bool muted_any = std::ranges::any_of(deluge::gui::shell_host::arrangement_rows().tracks(),
		                                           [](const bind::ArrangementTrack& t) { return t.muted; });
		view.knobFocus().vu_meter = false;
		expect(divergence).to_equal(std::string{});
		expect(muted_any).to_be_false("no track muted");
	});

	// A row's audition held through CLIP, SESSION and KEYBOARD: each leave is refused and the hold survives it, its
	// track still on the screen and its audition pad still red, until its own release ends it.
	it("keeps a row's audition held through CLIP, SESSION and KEYBOARD, as main does", _ {
		am::Rig rig{K::ARRANGEMENT};
		am::LegacySide legacy{rig, false};
		am::SceneSide scene{rig, legacy.popups()};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		const auto feed = [&](const Steps& steps) {
			for (const diff::Step& step : steps.s) {
				scene.feed(step, ++at);
			}
			return scene.frame(++at);
		};
		const auto audition_pad = [](const diff::Frame& f) {
			const diff::Frame::Rgb c = f.pads[0][kAudition];
			return std::format("{},{},{}", c.r, c.g, c.b);
		};
		const diff::Frame overview = scene.frame(++at);
		const diff::Frame held = feed(Steps{}.down(kAudition, 0));
		expect(held.oled).not_().to_equal(overview.oled, "the press shows its track");
		expect(audition_pad(held)).to_equal(std::string{"255,0,0"}, "the audition pad lit red");
		const diff::Frame after = feed(Steps{}.tap(ButtonId::Clip).tap(ButtonId::Session).tap(ButtonId::Keyboard));
		expect(after.model).to_contain(std::string{" root=t "}, "the view is still the root");
		expect(after.oled).to_equal(held.oled, "the track still on the screen");
		expect(audition_pad(after)).to_equal(std::string{"255,0,0"}, "the audition pad still red");
		const diff::Frame released = feed(Steps{}.up(kAudition, 0));
		expect(released.oled).to_equal(overview.oled, "the release ends the hold");
		expect(audition_pad(released)).to_equal(std::string{"0,0,0"}, "the audition pad dark again");
	});

	// A press on the square's own velocity row, then a second pad in its column: the midpoint is an edit, so the first
	// press's quick release keeps the note, as main's `setVelocity` clears the press's delete-on-release.
	it("keeps the note a midpoint edited when the first press is let go quickly, as main does", _ {
		am::Rig rig{K::SYNTH};
		am::LegacySide legacy{rig, false};
		am::SceneSide scene{rig, legacy.popups()};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		for (const diff::Step& step : note_editor(K::SYNTH).s) {
			scene.feed(step, ++at);
		}
		const bind::VelocityFacts& facts = deluge::gui::shell_host::velocity_facts();
		const project::ClipAddress clip{.clip_id = currentSong->getCurrentClip()->id()};
		const auto square = [&] { return facts.row_squares(facts.row_at(clip, note_row(K::SYNTH, 0))).squares[2]; };
		expect(static_cast<int>(square().highest)).to_equal(60);
		for (const diff::Step& step : Steps{}.down(2, 3).down(2, 6).up(2, 6).up(2, 3).s) {
			scene.feed(step, ++at);
		}
		(void)scene.frame(++at);
		expect(std::to_underlying(square().kind)).to_equal(std::to_underlying(bind::SquareKind::Head), "the note kept");
		expect(static_cast<int>(square().highest))
		    .to_equal(static_cast<int>(deluge::ui::scenes::automation::velocity_midpoint(6, 3)), "at the midpoint");
		expect(static_cast<int>(deluge::gui::ui::shared_note_edit_session().count())).to_equal(0);
	});

	// The tempo encoder under an audition quantizes until the audition's release, which ends it, as main's
	// `commandStopQuantize` does. The quantize is entered directly: the scene's root leaves the tempo encoder to the host.
	it("ends the tempo encoder's quantize with the audition's release, as main does", _ {
		am::Rig rig{K::SYNTH};
		am::LegacySide legacy{rig, false};
		am::SceneSide scene{rig, legacy.popups()};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		const uint8_t row = note_row(K::SYNTH, 0);
		scene.feed(diff::Step::pad(kAudition, row, true), ++at);
		(void)scene.frame(++at);
		enterUIMode(UI_MODE_QUANTIZE);
		scene.feed(diff::Step::pad(kAudition, row, false), ++at);
		(void)scene.frame(++at);
		expect(isUIModeActive(UI_MODE_QUANTIZE)).to_be_false("the release ends the quantize");
		expect(isUIModeActive(UI_MODE_AUDITIONING)).to_be_false("and the audition");
	});

	// Three detents left under a held audition shorten the synth's first row by three squares, so square 14 is past the
	// row's own loop end. Legacy (`main`'s code here) makes the press's velocity the instrument's default before the
	// clip's pad press refuses a square past the row's end, so no note lands but the default has moved; the scene refuses
	// the press whole, the row and the default as they were.
	it("refuses a note press past a melodic row's own loop end, where legacy takes its velocity as the default", _ {
		const uint8_t row = note_row(K::SYNTH, 0);
		const Steps shortened =
		    note_editor(K::SYNTH).down(kAudition, row).turn(EncoderRole::Horizontal, -3).up(kAudition, row);
		const Steps press = Steps{}.down(14, 6).up(14, 6);
		const uint8_t velocity = deluge::ui::scenes::automation::velocity_for_row(6);

		LegacyRun run{K::SYNTH};
		run.feed(shortened);
		const std::string legacy_before = ne::clip_digest(*getCurrentInstrumentClip());
		const uint8_t legacy_default = getCurrentInstrument()->defaultVelocity;
		expect(legacy_default).not_().to_equal(velocity, "the default differs from the press's velocity");
		run.feed(press);
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(legacy_before, "legacy adds no note");
		expect(getCurrentInstrument()->defaultVelocity).to_equal(velocity, "legacy sets the default");

		am::Rig rig{K::SYNTH};
		am::LegacySide legacy{rig, false};
		am::SceneSide scene{rig, legacy.popups()};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		const auto feed = [&](const Steps& steps) {
			for (const diff::Step& step : steps.s) {
				scene.feed(step, ++at);
				(void)scene.frame(++at);
			}
		};
		feed(shortened);
		const bind::VelocityFacts& facts = deluge::gui::shell_host::velocity_facts();
		const project::ClipAddress clip{.clip_id = currentSong->getCurrentClip()->id()};
		expect(static_cast<bool>(facts.row_squares(facts.row_at(clip, row)).past_end[14]))
		    .to_be_true("square 14 is past the row's end");
		const std::string scene_before = ne::clip_digest(*getCurrentInstrumentClip());
		const uint8_t scene_default = getCurrentInstrument()->defaultVelocity;
		expect(scene_default).not_().to_equal(velocity, "the default differs from the press's velocity");
		feed(press);
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(scene_before, "the scene adds nothing");
		expect(getCurrentInstrument()->defaultVelocity).to_equal(scene_default, "nor sets the default");
		// The scene is in the note editor: a press on an empty square inside the row adds its note.
		feed(Steps{}.down(5, 6).up(5, 6));
		expect(ne::clip_digest(*getCurrentInstrumentClip())).not_().to_equal(scene_before, "a press inside the row adds");
	});

	// The audition pad's strike reaches the scene's audition: a row struck at 100 sounds at 100.
	it("auditions a row at the strike its pad brings, past the rig's usual 64", _ {
		am::Rig rig{K::SYNTH};
		am::LegacySide legacy{rig, false};
		am::SceneSide scene{rig, legacy.popups()};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		const uint8_t row = note_row(K::SYNTH, 0);
		scene.strike_at(100);
		scene.feed(diff::Step::pad(kAudition, row, true), ++at);
		(void)scene.frame(++at);
		expect(deluge::gui::ui::shared_note_edit_session().row_velocity(row)).to_equal(std::optional<uint8_t>{100});
		scene.feed(diff::Step::pad(kAudition, row, false), ++at);
		(void)scene.frame(++at);
	});

	// An audition pressed while the tempo encoder quantizes sounds nothing, as main's `auditioningSilently` makes it.
	it("auditions a row silently while the tempo encoder quantizes, as main does", _ {
		am::Rig rig{K::SYNTH};
		am::LegacySide legacy{rig, false};
		am::SceneSide scene{rig, legacy.popups()};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		const uint8_t row = note_row(K::SYNTH, 0);
		enterUIMode(UI_MODE_QUANTIZE);
		scene.feed(diff::Step::pad(kAudition, row, true), ++at);
		(void)scene.frame(++at);
		expect(deluge::gui::ui::note_edit::silent()).to_be_true("the audition is silent");
		expect(deluge::gui::ui::shared_note_edit_session().row_velocity(row)).to_equal(std::optional<uint8_t>{});
		scene.feed(diff::Step::pad(kAudition, row, false), ++at);
		(void)scene.frame(++at);
		expect(isUIModeActive(UI_MODE_QUANTIZE)).to_be_false("the release ends the quantize");
	});

	// The fold's cases run on the scene and compare with its frozen frames, recorded with `AUTOMATION_FOLD_ORACLE_OUT`
	// naming a directory once the cases' values were checked against `main`'s (the examples below and the snapshots).
	it("agrees with its frozen frames on the fold's cases, which main decides, stopped and playing", _ {
		am::Rig rig{K::SYNTH};
		am::LegacySide legacy{rig, false, true};
		am::SceneSide scene{rig, legacy.popups()};
		const char* const out = std::getenv("AUTOMATION_FOLD_ORACLE_OUT");
		size_t ran = 0;
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : main_cases()) {
				if (lc.task != kFoldTask) {
					continue;
				}
				const diff::Case c{.name = run_name(lc.c.name, playing), .steps = lc.c.steps};
				rig.kind = lc.song;
				rig.playing = playing;
				rig.prepare = lc.prepare;
				if (out != nullptr && *out != '\0') {
					std::ofstream{std::filesystem::path{out} / diff::frozen_file_name(c.name)}
					    << diff::frozen_encode(diff::record(c, scene));
					continue;
				}
				const std::optional<std::string> text = diff::read_file(fold_oracle_dir() / diff::frozen_file_name(c.name));
				expect(text.has_value()).to_be_true(c.name + " is frozen");
				const std::optional<std::vector<diff::Frame>> frames = text ? diff::frozen_decode(*text) : std::nullopt;
				if (!frames) {
					continue;
				}
				diff::FrozenSide oracle{*frames};
				expect(diff::report(c, diff::run(c, oracle, scene))).to_equal(std::string{});
				++ran;
			}
		}
		rig.playing = false;
		rig.prepare = nullptr;
		if (out == nullptr) {
			expect(ran).to_be_greater_than(size_t{0}, "the fold's cases ran");
		}
	});

	// ---- The velocity fold (`main`'s #5365). `main` decides each: the values are its `VelocityFold`'s on the same
	// presses, and the parity scripts' snapshots named in `main_cases` show them on `main`'s image. ----

	// A kit under AFFECT ENTIRE opens the note editor folded, from the automation view's velocity shortcut and from the
	// instrument clip view's, where both refused it before.
	it("opens a kit under AFFECT ENTIRE folded from the velocity shortcut, as main does", _ {
		SceneRun run{K::KIT_AFFECT_ENTIRE};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE));
		expect(run.last.model).to_contain(std::string{" mode=n "}, "the scene's note editor");
		expect(SceneRun::scene().folded()).to_be_true("folded");
		expect(affect_entire_lit(run.last.model)).to_be_true("AFFECT ENTIRE lit while folded");

		LegacyRun legacy{K::KIT_AFFECT_ENTIRE};
		legacy.feed(note_editor(K::KIT_AFFECT_ENTIRE));
		expect(legacy.last.model).to_contain(std::string{" mode=n "}, "legacy's shortcut no longer refuses");

		// The instrument clip view's shortcut, through the host's `NOTE_VELOCITY` entry.
		LegacyRun clip{K::KIT_AFFECT_ENTIRE};
		clip.feed(Steps{}.tap(ButtonId::Clip));
		expect(static_cast<UI*>(getRootUI())).to_equal(static_cast<UI*>(&instrumentClipView), "the instrument clip view");
		clip.feed(note_editor(K::KIT_AFFECT_ENTIRE));
		expect(static_cast<UI*>(getRootUI())).to_equal(static_cast<UI*>(&automationView), "the clip view's shortcut opens the view");
		expect(clip.last.model).to_contain(std::string{" mode=n "}, "on the note editor");
	});

	// Every note starting in the pressed column, in every row, scaled by one ratio so the highest takes the pad's
	// velocity: the second row's 80 becomes 110 (row 6), the first row's 60 becomes 60 * 110 / 80 = 82.5, 83.
	it("scales a fold column's notes across its rows by one ratio, as main does", _ {
		SceneRun run{K::KIT_AFFECT_ENTIRE, kit_shared_column};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(60);
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 1, 2)).to_equal(80);
		const int32_t undo = ne::undo_steps();
		run.feed(Steps{}.down(2, 6));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(83, "the first row keeps its ratio");
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 1, 2)).to_equal(110, "the highest takes the pad's velocity");
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 3)).to_equal(60, "the next column untouched");
		run.feed(Steps{}.up(2, 6));
		expect(ne::undo_steps()).to_equal(undo + 1, "the hold is one undo step");
	});

	it("takes two pads' midpoint for a second press in the held fold column, as main does", _ {
		SceneRun run{K::KIT_AFFECT_ENTIRE};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE).down(2, 7).down(2, 5));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(109, "(127 + 91) / 2");
		run.feed(Steps{}.up(2, 5).up(2, 7));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(109);
	});

	// From the held column's highest (square 2 set to 37 by its press) to the second pad's 110, over the columns with a
	// note starting (2, 3, 5, 9, 12 and 14): 37 + 73 * i / 5, rounded.
	it("ramps the fold's step columns between two presses, as main does", _ {
		SceneRun run{K::KIT_AFFECT_ENTIRE};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE).down(2, 2).down(14, 6));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(37);
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 3)).to_equal(52);
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 1, 5)).to_equal(66);
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 2, 9)).to_equal(81);
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 1, 12)).to_equal(95);
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 14)).to_equal(110);
		run.feed(Steps{}.up(14, 6).up(2, 2));
	});

	// 1 to 55 over 13 step columns: step 7 is 54 * 7 / 12 = 31.5 exactly, rounded up to 33. `main`'s formula in plain
	// single precision lands on 31.499998 and gives 32; its device build (fast-math: the fraction a reciprocal product)
	// lands just over the tie and gives 33, as `fold_ramp13_step7` shows on a 37-to-91 ramp's tie (69).
	it("rounds the fold ramp's true tie half up, as main's device build does", _ {
		SceneRun run{K::KIT_AFFECT_ENTIRE, kit_thirteen_steps};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE).down(2, 0).down(14, 3).up(14, 3).up(2, 0));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(1);
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 2, 9)).to_equal(33, "step 7 of 13");
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 14)).to_equal(55);
	});

	// `a01-automation-kit-entire`'s fold replayed on its song: each stage reads the value `main`'s OLED shows at the
	// snapshot, but one: two pads in one column fine-tuned move once, 101 where `main` shows 102.
	it("replays main's recorded kit fold to the values main shows", _ {
		const K k = K::KIT_AFFECT_ENTIRE;
		SceneRun run{k, main_kit_song};
		Steps done = main_kit_fold(KitFold::Folded);
		run.feed(done);
		expect(SceneRun::scene().folded()).to_be_true("fold_kit_folded: folded");
		const auto to = [&](KitFold stage) {
			const Steps all = main_kit_fold(stage);
			run.feed(Steps{.s = {all.s.begin() + static_cast<std::ptrdiff_t>(done.s.size()), all.s.end()}});
			done = all;
		};
		to(KitFold::ScaleHeld);
		expect(square_velocity(k, 1, 4)).to_equal(91, "fold_scale_held: 91");
		expect(square_velocity(k, 0, 4)).to_equal(53, "64 * 91 / 110, by the same ratio");
		to(KitFold::ScaleReleased);
		const std::string scaled = ne::clip_digest(*getCurrentInstrumentClip());
		to(KitFold::EmptyColumn);
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(scaled, "fold_empty_column: nothing written");
		to(KitFold::TwoPadsHeld);
		expect(square_velocity(k, 0, 8)).to_equal(109, "fold_two_pads_held: 109");
		to(KitFold::TwoPadsFine);
		expect(square_velocity(k, 1, 6)).to_equal(101, "fold_two_pads_fine: `main` 102, moving the column twice");
		to(KitFold::ToggleAuditionHeld);
		expect(SceneRun::scene().folded()).to_be_true("fold_toggle_audition_held: still folded");
		to(KitFold::RampHeld);
		expect(square_velocity(k, 0, 0)).to_equal(37, "fold_ramp13_held: L 37");
		expect(square_velocity(k, 0, 12)).to_equal(91, "R 91");
		expect(square_velocity(k, 1, 7)).to_equal(69, "step 7 of 13 on its tie");
		to(KitFold::Unfolded);
		expect(SceneRun::scene().folded()).to_be_false("fold_kit_unfolded: unfolded");
		to(KitFold::Step7);
		expect(square_velocity(k, 1, 7)).to_equal(69, "fold_ramp13_step7: 69");
	});

	// 55 and 110 in one column pressed to 55: the first row's 55 * 55 / 110 is 27.5 exactly, rounded up to 28, which
	// `main` shows at `scale_tie_row0_velocity` (its scale 55 / 110 is exact in single precision too).
	it("rounds a fold scale's true tie up, as main shows", _ {
		const K k = K::KIT_AFFECT_ENTIRE;
		SceneRun run{k, main_kit_scale_tie};
		run.feed(main_kit_fold(KitFold::Folded).down(4, 3).up(4, 3));
		expect(square_velocity(k, 1, 4)).to_equal(55);
		expect(square_velocity(k, 0, 4)).to_equal(28, "27.5, rounded up");
	});

	// 18 and 37 in one column fine-tuned to 19 and 38, then pressed to 127: the first row's 19 * 127 / 38 is 63.5
	// exactly, rounded up to 64. `main` shows 63 at `scale_div_row0_velocity`: its scale 127 / 38 in single
	// precision lands below the tie. The scripts' differences list it.
	it("rounds a fold scale's true tie up where main's single precision rounds it down", _ {
		const K k = K::KIT_AFFECT_ENTIRE;
		SceneRun run{k, main_kit_scale_down};
		run.feed(main_kit_fold(KitFold::Folded).down(13, 2).turn(EncoderRole::Horizontal, 1).up(13, 2));
		expect(square_velocity(k, 0, 13)).to_equal(19);
		expect(square_velocity(k, 1, 13)).to_equal(38);
		run.feed(Steps{}.down(13, 7).up(13, 7));
		expect(square_velocity(k, 1, 13)).to_equal(127);
		expect(square_velocity(k, 0, 13)).to_equal(64, "63.5, rounded up; `main` 63");
	});

	it("replays main's recorded synth fold to the values main shows", _ {
		const K k = K::SYNTH;
		SceneRun run{k, main_synth_song};
		run.feed(main_synth_fold(SynthFold::Unfolded));
		expect(SceneRun::scene().folded()).to_be_false("synth_unfolded_editor");
		run.feed(Steps{}.tap(ButtonId::AffectEntire));
		expect(SceneRun::scene().folded()).to_be_true("synth_folded");
		run.feed(Steps{}.down(5, 4));
		expect(square_velocity(k, 1, 5)).to_equal(73, "synth_fold_press: 73");
		run.feed(Steps{}.turn(EncoderRole::Horizontal, 1));
		expect(square_velocity(k, 1, 5)).to_equal(74, "synth_fold_fine: 74");
		run.feed(Steps{}.up(5, 4));
	});

	// A press there holds nothing: a press in another column after it sets that column alone, with no ramp from it.
	it("ignores a fold press on a column where no note starts, holding nothing, as main does", _ {
		SceneRun run{K::KIT_AFFECT_ENTIRE};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE));
		const std::string before = ne::clip_digest(*getCurrentInstrumentClip());
		const int32_t undo = ne::undo_steps();
		run.feed(Steps{}.pad(7, 5));
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(before, "nothing written");
		expect(ne::undo_steps()).to_equal(undo, "no undo step");
		run.feed(Steps{}.down(7, 5).down(2, 5));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(91, "a single press: the pad's velocity");
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 3)).to_equal(60, "no ramp");
		run.feed(Steps{}.up(2, 5).up(7, 5));
	});

	// The horizontal encoder with a fold press held moves each held column's notes a step a detent. Two pads held in
	// one column move it once a detent: `main` walks the presses, moving it twice.
	it("fine-tunes each held fold column once a detent, two pads in one column included", _ {
		SceneRun run{K::KIT_AFFECT_ENTIRE};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE).down(2, 5));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(91);
		run.feed(Steps{}.turn(EncoderRole::Horizontal, 1));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(92);
		run.feed(Steps{}.turn(EncoderRole::Horizontal, -2));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(90);
		run.feed(Steps{}.down(2, 6));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(100, "the midpoint of 91 and 110");
		run.feed(Steps{}.turn(EncoderRole::Horizontal, 1));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(101, "once for the column, not once a pad");
		run.feed(Steps{}.up(2, 6).up(2, 5));
	});

	// AFFECT ENTIRE in a synth's note editor folds it and pops up "Fold", its LED lit; again unfolds it ("Unfold").
	// With an audition or the horizontal encoder's button held it does nothing: `main` toggles only with no UI mode
	// active.
	it("toggles a synth's fold with AFFECT ENTIRE, Fold and Unfold, the LED following, as main does", _ {
		SceneRun run{K::SYNTH};
		run.feed(note_editor(K::SYNTH));
		expect(SceneRun::scene().folded()).to_be_false();
		expect(affect_entire_lit(run.last.model)).to_be_false("unfolded: AFFECT ENTIRE dark");
		const int32_t undo = ne::undo_steps();
		run.feed(Steps{}.tap(ButtonId::AffectEntire));
		expect(SceneRun::scene().folded()).to_be_true("folded");
		expect(run.last.model).to_contain(std::string{" mode=n "}, "the editor kept");
		expect(affect_entire_lit(run.last.model)).to_be_true("folded: AFFECT ENTIRE lit");
		expect(run.popups).to_contain(std::string{"Fold"});
		run.popups.clear();
		run.feed(Steps{}.tap(ButtonId::AffectEntire));
		expect(SceneRun::scene().folded()).to_be_false("unfolded");
		expect(run.popups).to_contain(std::string{"Unfold"});
		expect(ne::undo_steps()).to_equal(undo, "a toggle files no undo step");
		const uint8_t row = note_row(K::SYNTH, 0);
		run.feed(Steps{}.down(kAudition, row).tap(ButtonId::AffectEntire).up(kAudition, row));
		expect(SceneRun::scene().folded()).to_be_false("an audition held refuses the toggle");
		run.feed(Steps{}.hold(ButtonId::XEnc).tap(ButtonId::AffectEntire).release(ButtonId::XEnc));
		expect(SceneRun::scene().folded()).to_be_false("the horizontal encoder's button held refuses the toggle");
	});

	// A kit's fold is its affect-entire: AFFECT ENTIRE in the folded editor turns it off and unfolds onto the selected
	// row, as the clip's own toggle does.
	it("unfolds a kit by turning its affect-entire off, the editor kept, as main does", _ {
		SceneRun run{K::KIT_AFFECT_ENTIRE};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE).tap(ButtonId::AffectEntire));
		expect(getCurrentInstrumentClip()->affectEntire).to_be_false("the kit's affect-entire off");
		expect(SceneRun::scene().folded()).to_be_false();
		expect(run.last.model).to_contain(std::string{" mode=n "});
		expect(run.popups).to_contain(std::string{"Unfold"});
		run.feed(Steps{}.tap(ButtonId::AffectEntire));
		expect(getCurrentInstrumentClip()->affectEntire).to_be_true("on again");
		expect(SceneRun::scene().folded()).to_be_true();
	});

	// The melodic flag is the scene's, one for every non-kit clip, unsaved: it outlives leaving the editor, and a fresh
	// scene (a boot) starts unfolded.
	it("keeps a synth's fold through leaving the editor and loses it on a fresh start, as main does", _ {
		{
			SceneRun run{K::SYNTH};
			run.feed(note_editor(K::SYNTH).tap(ButtonId::AffectEntire).then(to_overview()));
			expect(run.last.model).to_contain(std::string{" mode=o "}, "the overview");
			expect(SceneRun::scene().folded()).to_be_false("off the editor");
			run.feed(note_editor(K::SYNTH));
			expect(SceneRun::scene().folded()).to_be_true("back in the editor, folded");
		}
		SceneRun fresh{K::SYNTH};
		fresh.feed(note_editor(K::SYNTH));
		expect(SceneRun::scene().folded()).to_be_false("a fresh start");
	});

	// A fold ramp and a fine-tune in one hold file one undo step.
	it("files a fold hold's ramp and fine-tune as one undo step, as main does", _ {
		SceneRun run{K::KIT_AFFECT_ENTIRE};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE));
		const int32_t undo = ne::undo_steps();
		run.feed(Steps{}.down(2, 2).down(14, 6).turn(EncoderRole::Horizontal, 1).up(14, 6).up(2, 2));
		expect(ne::undo_steps()).to_equal(undo + 1);
	});

	// `main`'s AFFECT ENTIRE LED in the note editor shows the fold, not the clip's affect-entire: legacy's view, which
	// has no melodic fold, lights it for a kit under affect-entire only.
	it("lights AFFECT ENTIRE in legacy's note editor for a kit under affect-entire only, as main does", _ {
		const auto lit = [] { return indicator_leds::ledStates[static_cast<int32_t>(IndicatorLED::AFFECT_ENTIRE)]; };
		LegacyRun synth{K::SYNTH};
		synth.feed(note_editor(K::SYNTH));
		expect(synth.last.model).to_contain(std::string{" mode=n "});
		expect(static_cast<bool>(lit())).to_be_false("a synth's editor, unfolded");
		LegacyRun kit{K::KIT_AFFECT_ENTIRE};
		kit.feed(note_editor(K::KIT_AFFECT_ENTIRE));
		expect(static_cast<bool>(lit())).to_be_true("a kit under affect-entire");
	});

	// CROSS_SCREEN alone toggles the arrangement's follow mode, which keeps the screen on the play cursor as playback
	// leaves it; CROSS_SCREEN held over another button's press leaves the mode as it is. The live side never runs the
	// arranger's frame or its CROSS_SCREEN release, so the scene's are checked here on their own.
	it("follows the play cursor in the arrangement's follow mode, CROSS_SCREEN alone toggling it", _ {
		am::Rig rig{K::ARRANGEMENT};
		am::LegacySide legacy{rig, false};
		am::SceneSide scene{rig, legacy.popups()};
		scene.enter();
		// The arrangement played from its start, as PLAY in the arranger plays it.
		currentSong->persistentView.lastClipInstanceEnteredStartPos = 0;
		am::Rig::play();
		expect(arrangement.hasPlaybackActive()).to_be_true("the arrangement plays");
		uint32_t at = diff::kFirstFrameMs;
		const auto feed = [&](const Steps& steps) {
			for (const diff::Step& step : steps.s) {
				scene.feed(step, ++at);
			}
		};
		bind::ArrangementScroll& scroll = deluge::gui::shell_host::arrangement_scroll();
		const bind::ArrangementRows& rows = deluge::gui::shell_host::arrangement_rows();
		const bool was = scroll.follow_mode();
		feed(Steps{}.hold(ButtonId::CrossScreen).tap(ButtonId::Shift).release(ButtonId::CrossScreen));
		expect(scroll.follow_mode()).to_equal(was, "another press under CROSS_SCREEN");
		feed(Steps{}.tap(ButtonId::CrossScreen));
		expect(scroll.follow_mode()).to_equal(!was, "CROSS_SCREEN alone");
		if (was) {
			feed(Steps{}.tap(ButtonId::CrossScreen));
		}
		expect(scroll.follow_mode()).to_be_true("the follow mode on");
		const int32_t start = rows.navigation().x_scroll;
		const auto zoom = static_cast<int32_t>(rows.navigation().x_zoom);
		arrangement.lastProcessedPos = start + zoom * 20;
		(void)scene.frame(++at);
		expect(rows.navigation().x_scroll).to_be_greater_than(start, "the screen follows the play cursor");
		playbackHandler.endPlayback();
	});
});
// clang-format on

DELUGE_SPEC(automation_differential_spec, automation_differential)
