/// @file
/// @brief The arranger, its scene hosted as the root, against legacy's frozen frames, case by case through the
///        differential driver; a case whose quirk the scene does not share is pending.
///
/// Each case names its group (the eight `a02-arranger-*` parity scripts, a fixed quirk's driver, a seeded walk), the
/// completeness-ledger row it pins (the ledger is kept beside the branch, not in the tree) and the song it plays on,
/// and runs with the song stopped and again playing from the arrangement's start. The frozen frames
/// (`tests/golden/ui/arranger_oracle/`) carry each step's pads, OLED and popups, and as the model the arrangement, the
/// arranger's interaction memory, the view, the tick squares and the LEDs. What legacy answered outside the frames (a
/// transition's state, the transport's flags tick by tick, a stem export's screen) is in the frozen facts beside them
/// (`support/arranger_facts.h`).

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/arrangement_rows.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/track_edits.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_root.h"
#include "gui/views/session_root.h"
#include "hid/matrix/matrix_driver.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "support/arranger_facts.h"
#include "support/arranger_rig.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/learn_cable.h"
#include "support/midi_live_group.h"
#include "support/note_edit_rig.h"
#include "support/preset_card.h"

#include "gui/views/arranger_root.h"
#include "hid/display/oled.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/instrument/non_audio_instrument.h"
#include "processing/stem_export/stem_export.h"
#include "project/topology/topology.h"
#include "ui/controls/knob_focus.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/services/clip_transition.h"
#include "ui/shell/profile.h"
#include "ui/views/oled/clip_name.h"
#include "ui/views/oled/session_main.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/state.h"
#include "unit/ui/widgets/support/frames.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

/// @brief The global MIDI command waiting for the playback's slow routine (`playback/playback_handler.cpp`, no header).
extern GlobalMIDICommand pendingGlobalMIDICommand;

namespace diff = deluge::ui::test::differential;
namespace ar = deluge::ui::test::arranger;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief What a case covers.
enum class Group : uint8_t {
	INSTANCES,   ///< `a02-arranger-instances`: create, hold, resize, delete, enter, clone, the section cycle, drags
	TIME,        ///< `a02-arranger-time`: scroll, time insert and delete, zoom, clear, undo
	TRACKS,      ///< `a02-arranger-tracks`: auditions, new tracks, type, preset, conversion, deletion, rename, moves
	STATUS,      ///< `a02-arranger-status`: mute, solo, the arming view, stem export
	LEARN,       ///< `a02-arranger-learn`: MIDI learn on the audition pads
	FOLLOW,      ///< `a02-arranger-follow`: the play cursor's follow
	TRANSITIONS, ///< `a02-arranger-transitions`: into each clip kind and the other roots, and back
	OLED,        ///< `a02-arranger-oled`: the screens and the refusals' popups
	QA,          ///< a quirk's driver case, recording what legacy does
	WALK,        ///< a seeded walk over the whole input
};

/// @name The completeness-ledger rows the quirk cases pin.
/// @{
constexpr int kLedgerCloneWhite = 34;
constexpr int kLedgerTypeChange = 66;
constexpr int kLedgerYEnc = 69;
constexpr int kLedgerTimeShift = 77;
constexpr int kLedgerDrag = 93;
constexpr int kLedgerFollowEnd = 117;
constexpr int kLedgerLastTouched = 25;
constexpr int kLedgerWalk = 0; ///< a walk pins no one row
/// @}

/// @brief Two things of one kind, as two indices, that trade places.
struct Swap {
	uint8_t a = 0;
	uint8_t b = 0;
};

/// @brief One pad that shows another colour: legacy's @p was, the scene's @p now.
struct PadChange {
	uint8_t x = 0;
	uint8_t y = 0;
	diff::Frame::Rgb was{};
	diff::Frame::Rgb now{};
};

/// @brief A fixed quirk's mark on a case's frozen frames: in frames [@p from, @p to) of one run, the model's @p was
///        reads @p now on the scene's side, and with @p pads_from (@p oled_from) the pads (the screen) are that
///        frame's, as for a redraw legacy's rig frames show a frame later than the scene's. The scene is checked
///        against legacy's frames so changed, and each change must still find legacy's text where it says, so a frozen
///        frame that moves shows.
struct Fix {
	/// The case's label for the difference it pins, "oracle gap" (what the frames lack), or "rig frame" (a redraw
	/// legacy's rig frames show a frame late).
	std::string_view q;
	bool playing = false;
	size_t from = 0;
	size_t to = 0;
	std::string was{};
	std::string now{};
	std::optional<size_t> pads_from{};
	std::optional<size_t> oled_from{};   ///< the screen is that frame's
	bool oled_left_out = false;          ///< the screen is not compared: no frozen frame holds the scene's
	std::optional<std::string> popups{}; ///< the popups the frames hold instead
	/// Two tracks, by their places, that trade places in the model's track list, the places keeping their numbers.
	std::optional<Swap> places_swapped{};
	/// Two pad rows that trade their main and status pads (the audition column stays) and their tick squares in the
	/// model: two tracks traded rows.
	std::optional<Swap> rows_swapped{};
	/// One pad that shows another colour, legacy's colour checked first.
	std::optional<PadChange> pad_changed{};
	/// Under a root that draws its own playhead (not the arranger's, not an instrument clip's), the tick squares the
	/// arranger left in legacy's pad driver are gone: the pads they lit are left out, and the model's squares are none.
	bool ticks_gone = false;
};

/// @brief A case, the song it plays on and the completeness-ledger row it pins; pending on the scene side until that
///        row's task ports it.
struct LedgerCase {
	diff::Case c;
	Group group;
	int ledger_row;
	ar::SongKind song = ar::SongKind::ARRANGED;
	bool loads = false;          ///< a preset read off the card lands across the case's waits
	void (*prepare)() = nullptr; ///< run on the fresh song before the case begins
	/// Run while playing only: stopped, its steps would start a stem export, whose render is an app-loop job nothing
	/// here runs, and which would hold every later case's input.
	bool playing_only = false;
	std::vector<Fix> fixes{}; ///< the fixed quirks the scene's frames carry over legacy's
	/// The steps the scene is compared over, when a quirk the scene does not share sends it another way at the next:
	/// the frozen frames past it are legacy's alone.
	std::optional<size_t> until{};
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
	/// @brief A pad pressed and held @p ms before it is let go: past a tap.
	Steps& long_pad(uint8_t x, uint8_t y, uint16_t ms) { return wait_down(x, y, ms).up(x, y); }
	/// @brief A pad pressed and still held @p ms later.
	Steps& wait_down(uint8_t x, uint8_t y, uint16_t ms) {
		s.push_back(diff::Step::pad(x, y, true).then_wait(ms));
		return *this;
	}
	/// @brief A button pressed and held @p ms: RECORD's arming view.
	Steps& hold_for(ButtonId b, uint16_t ms) {
		s.push_back(diff::Step::press(b, true).then_wait(ms));
		return *this;
	}
	Steps& turn(EncoderRole role, int8_t detents) {
		s.push_back(diff::Step::turn(role, detents));
		return *this;
	}
	/// @brief The last step's frame read @p ms later: a hold's timer, a blink, an animation's end, a load.
	Steps& wait(uint16_t ms) {
		s.back() = s.back().then_wait(ms);
		return *this;
	}
};

/// @brief The pad columns: the status pads and the audition pads.
constexpr uint8_t kStatus = 16;
constexpr uint8_t kAudition = 17;

/// @brief The synth's first clip opening in the keyboard, or in the automation view.
void synth_on_keyboard() {
	static_cast<InstrumentClip*>(currentSong->live.clips.session_clips[0])->onKeyboardScreen = true;
}
void synth_on_automation() {
	currentSong->live.clips.session_clips[0]->onAutomationClipView = true;
}
/// @brief A case whose steps open a browser or the rename keyboard over the view: their keys, which `main` and the
///        scene's shell draw on the pads (emulator `a02-arranger-tracks` `load_browser`, `rename_open`), are not in
///        the frozen frames, whose legacy root under the guest is drawn without them: an oracle gap, not a
///        difference from `main`. Every pad is left out.
diff::Mask guest_keys() {
	diff::Mask m;
	for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			m.mask_pad(x, y, 0);
		}
	}
	return m;
}

/// @brief The song's record naming each track as the engine names it, as a loaded song's record does: the rename
///        scene reads the name it edits from the record.
void records_named() {
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		const deluge::project::LaneWriteScope seed1{deluge::project::LaneWrite::Fresh}; // the spec's seed
		if (deluge::project::DocOutput* const record =
		        output->id() ? currentSong->project.output_structure.writable(*output->id()) : nullptr) {
			record->identity.write().name = output->name.c_str();
		}
	}
}
/// @brief The arrangement zoomed in a step from the song's zoom: a column half as long.
void zoomed_in() {
	currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT] >>= 1;
}

/// @brief The session in its grid layout.
void session_grid() {
	currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
}

std::vector<LedgerCase> cases() {
	using G = Group;
	using H = ButtonId;
	constexpr EncoderRole kX = EncoderRole::Horizontal;
	constexpr EncoderRole kY = EncoderRole::Vertical;
	constexpr EncoderRole kSel = EncoderRole::Select;
	std::vector<LedgerCase> out;
	auto add = [&](std::string name, Group g, int row, Steps steps) {
		out.push_back({.c = {.name = std::move(name), .steps = std::move(steps.s)}, .group = g, .ledger_row = row});
	};
	auto add_with = [&](std::string name, Group g, int row, Steps steps, void (*prepare)()) {
		out.push_back({.c = {.name = std::move(name), .steps = std::move(steps.s)},
		               .group = g,
		               .ledger_row = row,
		               .prepare = prepare});
	};
	auto add_loading = [&](std::string name, Group g, int row, Steps steps) {
		out.push_back({.c = {.name = std::move(name), .steps = std::move(steps.s)},
		               .group = g,
		               .ledger_row = row,
		               .loads = true});
	};

	// Instances: create, the clip a new instance takes, hold, resize, delete, enter, clone, the section cycle, drags.
	add("create_after_instance", G::INSTANCES, 20, Steps{}.pad(5, 0));
	add("create_from_last_touched", G::INSTANCES, 25, Steps{}.long_pad(1, 0, 600).pad(5, 0));
	add("create_from_last_section", G::INSTANCES, 27, Steps{}.long_pad(0, 0, 600).pad(4, 1));
	add("create_from_white", G::INSTANCES, 26, Steps{}.long_pad(8, 0, 600).pad(4, 0).pad(3, 1));
	add("create_on_empty_tracks", G::INSTANCES, 21, Steps{}.pad(2, 2).pad(2, 3).pad(3, 5));
	add("create_on_empty_row", G::INSTANCES, 8, Steps{}.pad(2, 7));
	add("hold_instance", G::INSTANCES, 19, Steps{}.long_pad(0, 0, 600));
	add("resize_lengthen", G::INSTANCES, 32, Steps{}.down(0, 1).pad(3, 1).up(0, 1));
	add("resize_shorten", G::INSTANCES, 31, Steps{}.down(0, 0).pad(1, 0).up(0, 0));
	add("resize_lengthen_then_shorten", G::INSTANCES, 31, Steps{}.down(0, 1).pad(3, 1).pad(1, 1).up(0, 1));
	add("resize_capped_by_next", G::INSTANCES, 32, Steps{}.down(0, 0).pad(10, 0).up(0, 0));
	add("resize_left_of_held", G::INSTANCES, 12, Steps{}.down(1, 0).pad(0, 0).pad(5, 1).up(1, 0));
	add("head_tap_deletes", G::INSTANCES, 15, Steps{}.pad(0, 1));
	add("head_tap_deletes_white", G::INSTANCES, 15, Steps{}.pad(8, 0));
	add("body_tap_enters", G::INSTANCES, 16, Steps{}.pad(1, 0).wait(400));
	add("empty_release_gives_clip", G::INSTANCES, 13, Steps{}.long_pad(12, 0, 600));
	add("empty_tap_deletes", G::INSTANCES, 15, Steps{}.pad(12, 0));
	add("shift_clone_white", G::INSTANCES, 33, Steps{}.hold(H::Shift).wait_down(0, 0, 600).up(0, 0).release(H::Shift));
	add("shift_clone_kit", G::INSTANCES, 33, Steps{}.hold(H::Shift).down(0, 1).release(H::Shift).up(0, 1));
	add("shift_on_white_nothing", G::INSTANCES, 34, Steps{}.hold(H::Shift).pad(8, 0).pad(12, 0).release(H::Shift));
	add("section_cycle", G::INSTANCES, 88,
	    Steps{}.wait_down(0, 0, 100).turn(kSel, 1).turn(kSel, 1).turn(kSel, -1).turn(kSel, -1).up(0, 0));
	add("section_cycle_white_refused", G::INSTANCES, 88, Steps{}.wait_down(8, 0, 100).turn(kSel, 1).up(8, 0));
	add("section_cycle_empty", G::INSTANCES, 88,
	    Steps{}.wait_down(12, 0, 100).turn(kSel, 1).turn(kSel, -1).turn(kSel, -1).up(12, 0));
	add("drag_right", G::INSTANCES, 98, Steps{}.wait_down(0, 1, 100).turn(kX, 2).up(0, 1));
	add("drag_left_into_negative", G::INSTANCES, 78,
	    Steps{}.wait_down(0, 4, 100).turn(kX, 2).turn(kX, -1).turn(kX, -1).turn(kX, -1).up(0, 4));
	add("drag_onto_next_invalid", G::INSTANCES, 97, Steps{}.wait_down(0, 0, 100).turn(kX, 7).wait(300).up(0, 0));
	add("drag_vertical_nothing", G::INSTANCES, 85, Steps{}.wait_down(0, 1, 100).turn(kY, 1).turn(kY, -1).up(0, 1));
	// The synth's two-square instance dragged onto the next (refused), its ghost read through its blink by vertical
	// turns (which move nothing while it is held).
	add("drag_ghost_blink", G::INSTANCES, 107,
	    Steps{}.wait_down(0, 0, 100).turn(kX, 7).wait(30).turn(kY, 1).wait(60).turn(kY, -1).wait(60).up(0, 0));
	// An instance made off the squares (at an eighth with the screen zoomed in), held at the zoom back out and dragged
	// left of the start: the screen scrolls before it, the instance refused there (its ghost blinking over the grey
	// negative time), then dragged back where it sat, left again, and let go there, the screen back at 0.
	add("drag_negative_and_back", G::INSTANCES, 173,
	    Steps{}
	        .hold(H::XEnc)
	        .turn(kX, -1)
	        .release(H::XEnc)
	        .pad(1, 2)
	        .hold(H::XEnc)
	        .turn(kX, 1)
	        .release(H::XEnc)
	        .wait_down(0, 2, 100)
	        .turn(kX, -1)
	        .wait(200)
	        .turn(kX, 1)
	        .turn(kX, -1)
	        .up(0, 2));
	// The audio track's instance dragged through a second one made after it (refused there, blinking) and past it,
	// where it lands; a tap on its head there then deletes the moved instance, found by its id.
	add("drag_audio_through_invalid", G::INSTANCES, 97,
	    Steps{}.pad(2, 4).wait_down(0, 4, 100).turn(kX, 1).turn(kX, 1).wait(200).turn(kX, 1).up(0, 4).pad(3, 4));
	// An instance held while BACK is pressed for the undo of another track's new instance, then its head let go
	// within a tap; and the same with a body held past a tap.
	add("held_through_undo", G::INSTANCES, 15, Steps{}.pad(5, 1).down(0, 0).tap(H::Back).up(0, 0));
	add("held_through_undo_long", G::INSTANCES, 19, Steps{}.pad(5, 1).wait_down(1, 0, 600).tap(H::Back).up(1, 0));
	// Two new kit instances, at bar 6 and then bar 3, the bar-6 one held: the undo BACK asks for would remove the bar-3
	// one before it, renumbering the held instance; it is refused, and the tap on the held head deletes it.
	add("held_through_renumbering_undo", G::INSTANCES, 15,
	    Steps{}.pad(6, 1).pad(3, 1).down(6, 1).tap(H::Back).up(6, 1));
	add("session_with_clip_held", G::INSTANCES, 72, Steps{}.down(0, 1).tap(H::Session).up(0, 1));
	add("session_with_white_held", G::INSTANCES, 73, Steps{}.down(8, 0).tap(H::Session).up(8, 0));
	add_with("session_with_white_held_grid", G::INSTANCES, 74, Steps{}.down(8, 0).tap(H::Session).up(8, 0),
	         session_grid);
	add("session_with_empty_held", G::INSTANCES, 71, Steps{}.down(12, 0).tap(H::Session).up(12, 0));

	// Time: scroll, time insert and delete, zoom, clear, undo.
	add("scroll_right", G::TIME, 79, Steps{}.turn(kX, 1).turn(kX, 1));
	add("scroll_home", G::TIME, 79, Steps{}.turn(kX, 3).turn(kX, -3).turn(kX, -1));
	add("scroll_to_end", G::TIME, 79, Steps{}.turn(kX, 16).turn(kX, 1));
	add("insert_time", G::TIME, 77, Steps{}.turn(kX, 1).hold(H::Shift).turn(kX, 1).turn(kX, 1).release(H::Shift));
	add("delete_time", G::TIME, 77, Steps{}.turn(kX, 1).hold(H::Shift).turn(kX, -1).release(H::Shift));
	add("delete_time_eats_tail", G::TIME, 81,
	    Steps{}.turn(kX, 1).hold(H::Shift).turn(kX, -1).turn(kX, -1).release(H::Shift));
	add("zoom", G::TIME, 75, Steps{}.hold(H::XEnc).turn(kX, 1).turn(kX, -1).turn(kX, -1).turn(kX, 1).release(H::XEnc));
	add("zoom_in_far", G::TIME, 75,
	    Steps{}.hold(H::XEnc).turn(kX, -1).turn(kX, -1).turn(kX, -1).turn(kX, -1).turn(kX, -1).release(H::XEnc));
	add("clear_arrangement", G::TIME, 99, Steps{}.hold(H::XEnc).tap(H::Back).release(H::XEnc));
	add("clear_undo_redo", G::TIME, 146,
	    Steps{}.hold(H::XEnc).tap(H::Back).release(H::XEnc).tap(H::Back).hold(H::Shift).tap(H::Back).release(H::Shift));
	add("time_edit_undo", G::TIME, 146,
	    Steps{}.turn(kX, 2).hold(H::Shift).turn(kX, 1).release(H::Shift).turn(kX, -2).tap(H::Back));
	// A time edit, a zoom out, then undo: the zoom slides back in.
	add("zoom_undo", G::TIME, 146,
	    Steps{}.hold(H::Shift).turn(kX, 1).release(H::Shift).hold(H::XEnc).turn(kX, -1).release(H::XEnc).tap(H::Back));

	// Tracks: auditions, new tracks, type, preset, conversion, deletion, rename, moves.
	for (uint8_t y = 0; y < 6; ++y) {
		add(std::format("audition_{}", y), G::TRACKS, 52, Steps{}.wait_down(kAudition, y, 300).up(kAudition, y));
	}
	add("audition_two_rows", G::TRACKS, 50,
	    Steps{}.down(kAudition, 0).down(kAudition, 1).up(kAudition, 1).up(kAudition, 0));
	add_loading("new_track_above", G::TRACKS, 105, Steps{}.down(kAudition, 7).wait(400).up(kAudition, 7));
	add_loading("new_track_below", G::TRACKS, 105,
	            Steps{}.turn(kY, -1).down(kAudition, 0).wait(400).up(kAudition, 0).pad(kAudition, 1));
	add_loading("new_track_let_go", G::TRACKS, 105, Steps{}.pad(kAudition, 6).wait(400));
	add_loading("new_track_let_go_other_row", G::TRACKS, 105,
	            Steps{}.pad(kAudition, 6).down(kAudition, 2).wait(400).up(kAudition, 2));
	add("type_midi_cv", G::TRACKS, 100, Steps{}.down(kAudition, 1).tap(H::Midi).tap(H::Cv).up(kAudition, 1));
	add_loading("type_synth_on_kit", G::TRACKS, 100,
	            Steps{}.down(kAudition, 1).tap(H::Synth).wait(400).up(kAudition, 1));
	add_loading("type_kit_on_cv", G::TRACKS, 100, Steps{}.down(kAudition, 3).tap(H::Kit).wait(400).up(kAudition, 3));
	add_loading("type_synth_let_go", G::TRACKS, 100,
	            Steps{}.down(kAudition, 1).tap(H::Synth).up(kAudition, 1).wait(400));
	add_loading("type_let_go_other_row", G::TRACKS, 100,
	            Steps{}.down(kAudition, 3).tap(H::Kit).up(kAudition, 3).down(kAudition, 2).wait(400).up(kAudition, 2));
	add("type_same_nothing", G::TRACKS, 66, Steps{}.down(kAudition, 2).tap(H::Midi).up(kAudition, 2));
	add("type_on_audio_refused", G::TRACKS, 66, Steps{}.down(kAudition, 4).tap(H::Synth).up(kAudition, 4));
	add("type_shift_nothing", G::TRACKS, 66,
	    Steps{}.down(kAudition, 2).hold(H::Shift).tap(H::Cv).release(H::Shift).up(kAudition, 2));
	add_loading("preset_step_kit", G::TRACKS, 102,
	            Steps{}.down(kAudition, 1).turn(kSel, 1).wait(400).turn(kSel, -1).wait(400).up(kAudition, 1));
	add_loading("preset_step_synth", G::TRACKS, 102,
	            Steps{}.down(kAudition, 0).turn(kSel, 1).wait(400).up(kAudition, 0));
	add_loading("preset_step_let_go", G::TRACKS, 102,
	            Steps{}.down(kAudition, 0).turn(kSel, 1).up(kAudition, 0).wait(400));
	add("preset_step_midi", G::TRACKS, 102, Steps{}.down(kAudition, 2).turn(kSel, 1).turn(kSel, 1).up(kAudition, 2));
	add("preset_step_audio", G::TRACKS, 102, Steps{}.down(kAudition, 5).turn(kSel, 1).up(kAudition, 5));
	add_loading("load_synth_browser", G::TRACKS, 66,
	            Steps{}
	                .down(kAudition, 0)
	                .hold(H::Load)
	                .tap(H::Synth)
	                .wait(400)
	                .release(H::Load)
	                .tap(H::Back)
	                .wait(300)
	                .up(kAudition, 0));
	out.back().c.mask = guest_keys();
	add("convert_cv_to_audio", G::TRACKS, 101, Steps{}.down(kAudition, 3).tap(H::SelectEnc).up(kAudition, 3));
	// The CV track's audio track keeps the CV track's place, where `main` puts it first in the song's order (its drawn
	// rows, which it leaves as they were, then jump at the next refill): the model's order only.
	for (const bool playing : {false, true}) {
		for (const uint8_t place : {0, 1, 2}) {
			out.back().fixes.push_back(Fix{.q = "QA7",
			                               .playing = playing,
			                               .from = 2,
			                               .to = 5,
			                               .places_swapped = Swap{place, static_cast<uint8_t>(place + 1)}});
		}
	}
	add("convert_synth_refused", G::TRACKS, 101, Steps{}.down(kAudition, 0).tap(H::SelectEnc).up(kAudition, 0));
	add_loading("new_track_convert_delete", G::TRACKS, 103,
	            Steps{}.down(kAudition, 7).wait(400).tap(H::SelectEnc).tap(H::Save).up(kAudition, 7));
	add("delete_refused_instances", G::TRACKS, 103, Steps{}.down(kAudition, 0).tap(H::Save).up(kAudition, 0));
	add("delete_refused_session_clips", G::TRACKS, 103, Steps{}.down(kAudition, 2).tap(H::Save).up(kAudition, 2));
	add("delete_with_instance_held", G::TRACKS, 63, Steps{}.down(0, 1).tap(H::Save).up(0, 1));
	add_with("rename", G::TRACKS, 5, Steps{}.down(kAudition, 1).pad(11, 5).up(kAudition, 1).tap(H::Back),
	         records_named);
	out.back().c.mask = guest_keys();
	add("rename_cv_nothing", G::TRACKS, 6, Steps{}.down(kAudition, 3).pad(11, 5).pad(4, 4).up(kAudition, 3));
	add("move_track", G::TRACKS, 86, Steps{}.down(kAudition, 5).turn(kY, 1).turn(kY, 1).turn(kY, -1).up(kAudition, 5));
	// A two-detent turn moves the held MIDI track one place and scrolls the rows two, so the audio track below shows
	// on the held row; SELECT then steps that track, as main does.
	add("move_track_fast_turn", G::TRACKS, 86, Steps{}.down(kAudition, 2).turn(kY, 2).turn(kSel, 1).up(kAudition, 2));
	// The MIDI track moves two places, past the audio track too, and stays on the held row, the audio track on the
	// row below it. SELECT then steps the MIDI track, where legacy's steps the audio track: its screen and the
	// frames after are legacy's alone.
	out.back().fixes = {
	    {.q = "QA10", .from = 2, .to = 3, .places_swapped = Swap{3, 4}, .rows_swapped = Swap{1, 2}},
	    {.q = "QA10", .playing = true, .from = 2, .to = 3, .places_swapped = Swap{3, 4}, .rows_swapped = Swap{1, 2}}};
	out.back().until = 2;
	add("row_scroll", G::TRACKS, 87, Steps{}.turn(kY, 1).turn(kY, 1).turn(kY, -3).turn(kY, -8));

	// Status pads: mute, solo, the arming view.
	add("mute_unmute", G::STATUS, 46, Steps{}.pad(kStatus, 0).pad(kStatus, 0));
	add("mute_two", G::STATUS, 46, Steps{}.pad(kStatus, 1).pad(kStatus, 4));
	add("mute_empty_row", G::STATUS, 41, Steps{}.pad(kStatus, 7));
	add("solo", G::STATUS, 43,
	    Steps{}
	        .hold(H::XEnc)
	        .pad(kStatus, 0)
	        .pad(kStatus, 1)
	        .release(H::XEnc)
	        .pad(kStatus, 0)
	        .hold(H::XEnc)
	        .pad(kStatus, 1)
	        .pad(kStatus, 0)
	        .release(H::XEnc));
	add("mute_with_audition_held", G::STATUS, 44,
	    Steps{}.down(kAudition, 0).pad(kStatus, 0).pad(kStatus, 1).up(kAudition, 0));
	add("mute_with_instance_held", G::STATUS, 46, Steps{}.down(0, 1).pad(kStatus, 1).up(0, 1));
	add("arming_view", G::STATUS, 42,
	    Steps{}
	        .hold_for(H::Record, 1300)
	        .pad(kStatus, 0)
	        .pad(kStatus, 1)
	        .pad(kStatus, 0)
	        .release(H::Record)
	        .wait(1000));
	add("arm_before_view", G::STATUS, 45, Steps{}.hold(H::Record).pad(kStatus, 2).wait(300).release(H::Record));
	// SELECT turned back with X held and nothing else: nothing (the song's playback takes no turn under X).
	add("select_with_x_held", G::TIME, 91, Steps{}.hold(H::XEnc).turn(kSel, -1).turn(kSel, 1).release(H::XEnc));
	add("affect_entire", G::STATUS, 58, Steps{}.tap(H::AffectEntire).tap(H::AffectEntire));
	add("transpose", G::STATUS, 82, Steps{}.hold(H::YEnc).turn(kY, 1).release(H::YEnc));
	// The gold knobs with an instance held (its clip's), and with a track held (its output's).
	add("gold_knobs_instance_held", G::STATUS, 92,
	    Steps{}.wait_down(1, 0, 600).turn(EncoderRole::GoldLower, 1).turn(EncoderRole::GoldUpper, -1).up(1, 0));
	add("gold_knobs_track_held", G::STATUS, 139,
	    Steps{}.down(kAudition, 1).turn(EncoderRole::GoldLower, 2).turn(EncoderRole::GoldUpper, 1).up(kAudition, 1));
	// AFFECT ENTIRE puts the knobs on the song: the gold knobs at rest move its level and pan.
	add("gold_knobs_at_rest", G::STATUS, 92,
	    Steps{}.tap(H::AffectEntire).turn(EncoderRole::GoldLower, 2).turn(EncoderRole::GoldUpper, -1));
	// The knobs on the song, level and pan: the first mod button shows the VU meter in the sidebar, whose pads then do
	// nothing; a second press hides it.
	add("vu_meter", G::STATUS, 144,
	    Steps{}.tap(H::AffectEntire).tap(H::Mod0).pad(kStatus, 0).pad(kAudition, 1).tap(H::Mod0).pad(kStatus, 0));
	// The tempo encoder turned and pressed: the tempo changes, and its press shows no popup in the arranger.
	add("tempo_turn", G::STATUS, 164,
	    Steps{}.turn(EncoderRole::Tempo, 1).turn(EncoderRole::Tempo, -2).tap(H::TempoEnc));
	// The tempo turned with an instance held: the tempo at the pressed column, in a popup. With X held as well the turn
	// nudges the clock instead.
	add("tempo_turn_instance_held", G::STATUS, 164,
	    Steps{}.wait_down(1, 0, 600).turn(EncoderRole::Tempo, 1).turn(EncoderRole::Tempo, -2).up(1, 0));
	add("tempo_turn_instance_held_x", G::STATUS, 164,
	    Steps{}
	        .wait_down(1, 0, 600)
	        .hold(H::XEnc)
	        .turn(EncoderRole::Tempo, 1)
	        .turn(EncoderRole::Tempo, -2)
	        .release(H::XEnc)
	        .up(1, 0));
	// The tempo set at the held instance's column (automation from there), then the instance held again with X: the
	// hold's mode is not the instance's alone, so the tempo shown is the song's, not the column's, and is drawn again
	// only when that moves.
	add("tempo_shown_instance_held_x", G::STATUS, 164,
	    Steps{}
	        .wait_down(1, 0, 600)
	        .turn(EncoderRole::Tempo, 1)
	        .turn(EncoderRole::Tempo, 1)
	        .up(1, 0)
	        .wait_down(1, 0, 600)
	        .hold(H::XEnc)
	        .wait(300)
	        .release(H::XEnc)
	        .up(1, 0));

	// MIDI learn on the audition pads.
	add("learn_flash", G::LEARN, 142, Steps{}.hold_for(H::Learn, 700).release(H::Learn));
	add("learn_hold_synth", G::LEARN, 49,
	    Steps{}.hold(H::Learn).wait_down(kAudition, 0, 300).up(kAudition, 0).release(H::Learn));
	add("learn_midi_cv", G::LEARN, 49, Steps{}.hold(H::Learn).pad(kAudition, 2).pad(kAudition, 3).release(H::Learn));
	add("learn_audio_selector", G::LEARN, 48,
	    Steps{}.hold(H::Learn).pad(kAudition, 4).release(H::Learn).turn(kSel, 1).tap(H::Back));

	// Follow.
	add("follow_toggle", G::FOLLOW, 59, Steps{}.tap(H::CrossScreen).tap(H::CrossScreen));
	add("follow_used_up", G::FOLLOW, 59, Steps{}.hold(H::CrossScreen).tap(H::AffectEntire).release(H::CrossScreen));
	add("follow_play_stop", G::FOLLOW, 114, Steps{}.tap(H::CrossScreen).tap(H::Play).wait(1000).tap(H::Play));
	add("follow_zoomed_in", G::FOLLOW, 114,
	    Steps{}
	        .tap(H::CrossScreen)
	        .hold(H::XEnc)
	        .turn(EncoderRole::Horizontal, -1)
	        .turn(EncoderRole::Horizontal, -1)
	        .release(H::XEnc)
	        .tap(H::Play)
	        .wait(3000)
	        .tap(H::Play));
	add("follow_off_while_playing", G::FOLLOW, 116,
	    Steps{}.tap(H::CrossScreen).tap(H::Play).wait(500).tap(H::CrossScreen).wait(500).tap(H::Play));
	// A scroll by hand while following, a zoom while following, and follow turned on mid-play.
	add("follow_scroll_by_hand", G::FOLLOW, 114,
	    Steps{}.tap(H::CrossScreen).tap(H::Play).wait(500).turn(kX, 2).wait(1000).tap(H::Play));
	add("follow_zoom_while_following", G::FOLLOW, 75,
	    Steps{}
	        .tap(H::CrossScreen)
	        .tap(H::Play)
	        .wait(1000)
	        .hold(H::XEnc)
	        .turn(kX, -1)
	        .release(H::XEnc)
	        .wait(1000)
	        .tap(H::Play));
	// The synth soloing and the kit muted, follow on, PLAY: the tick squares only on the soloing row, the muted
	// row's colour sent with it.
	add("follow_ticks_solo_mute", G::FOLLOW, 115,
	    Steps{}
	        .hold(H::XEnc)
	        .pad(kStatus, 0)
	        .release(H::XEnc)
	        .pad(kStatus, 1)
	        .tap(H::CrossScreen)
	        .tap(H::Play)
	        .wait(1500)
	        .tap(H::Play));
	add("follow_on_while_playing", G::FOLLOW, 116,
	    Steps{}.tap(H::Play).wait(500).tap(H::CrossScreen).wait(1500).tap(H::Play));
	add("play_from_held_pad", G::FOLLOW, 147, Steps{}.down(8, 0).tap(H::Play).wait(300).up(8, 0).tap(H::Play));
	// The CV track armed in the arming view, record mode on, PLAY: the arrangement records it linearly from the
	// screen's start; two presses left of the cursor on its row, each finding the recording's instance and doing
	// nothing; PLAY stops.
	add("record_into_arrangement", G::FOLLOW, 22,
	    Steps{}
	        .hold_for(H::Record, 1300)
	        .pad(kStatus, 3)
	        .release(H::Record)
	        .wait(300)
	        .tap(H::Record)
	        .tap(H::Play)
	        .wait(2500)
	        .pad(0, 3)
	        .wait(300)
	        .pad(0, 3)
	        .wait(300)
	        .tap(H::Play)
	        .wait(300));
	// The session played from the session view, the arranger opened again, X_ENC + PLAY arming the switch, a wait past
	// the launch: the session switches into the arrangement under the arranger; PLAY stops.
	add("switch_to_arrangement", G::FOLLOW, 149,
	    Steps{}
	        .tap(H::Session)
	        .wait(300)
	        .tap(H::Play)
	        .wait(300)
	        .tap(H::Session)
	        .wait(300)
	        .hold(H::XEnc)
	        .tap(H::Play)
	        .release(H::XEnc)
	        .wait(2500)
	        .tap(H::Play));

	// Transitions: into each clip kind and the other roots, and back by SESSION.
	add("enter_synth", G::TRANSITIONS, 119, Steps{}.pad(1, 0).wait(400).tap(H::Session).wait(400));
	add("enter_kit", G::TRANSITIONS, 119,
	    Steps{}.down(0, 1).pad(2, 1).up(0, 1).pad(1, 1).wait(400).tap(H::Session).wait(400));
	// Following: the way back lights CROSS SCREEN again and the type LEDs the clip's view lit go out, as main's
	// `focusRegained` sets them (`setLedStates`).
	add("enter_kit_following", G::TRANSITIONS, 119,
	    Steps{}.tap(H::CrossScreen).down(0, 1).pad(2, 1).up(0, 1).pad(1, 1).wait(400).tap(H::Session).wait(400));
	add("enter_midi", G::TRANSITIONS, 119,
	    Steps{}.down(0, 2).pad(2, 2).up(0, 2).pad(1, 2).wait(400).tap(H::Session).wait(400));
	add("enter_cv", G::TRANSITIONS, 119,
	    Steps{}.down(0, 3).pad(2, 3).up(0, 3).pad(1, 3).wait(400).tap(H::Session).wait(400));
	add("enter_audio", G::TRANSITIONS, 119,
	    Steps{}.down(0, 4).pad(2, 4).up(0, 4).pad(1, 4).wait(400).tap(H::Session).wait(400));
	add("enter_white", G::TRANSITIONS, 119,
	    Steps{}.down(8, 0).pad(9, 0).up(8, 0).pad(9, 0).wait(400).tap(H::Session).wait(400));
	add("enter_empty", G::TRANSITIONS, 16,
	    Steps{}.down(12, 0).pad(13, 0).up(12, 0).pad(13, 0).wait(400).tap(H::Session).wait(400));
	add_with("enter_keyboard", G::TRANSITIONS, 119, Steps{}.pad(1, 0).wait(400).tap(H::Session).wait(400),
	         synth_on_keyboard);
	add_with("enter_automation", G::TRANSITIONS, 119, Steps{}.pad(1, 0).wait(400).tap(H::Session).wait(400),
	         synth_on_automation);
	// Entered with the rows and the time scrolled, zoomed in, and an audio clip with the rows scrolled: the way back
	// lands on the instance's row at the scroll and zoom it was entered from.
	add("enter_rows_scrolled", G::TRANSITIONS, 119,
	    Steps{}.turn(kY, -1).turn(kX, 1).pad(0, 1).wait(400).tap(H::Session).wait(400));
	add_with("enter_zoomed_in", G::TRANSITIONS, 119, Steps{}.pad(2, 0).wait(400).tap(H::Session).wait(400), zoomed_in);
	add("enter_audio_rows_scrolled", G::TRANSITIONS, 119,
	    Steps{}.turn(kY, 2).down(0, 2).pad(2, 2).up(0, 2).pad(1, 2).wait(400).tap(H::Session).wait(400));
	add("session_and_back", G::TRANSITIONS, 55, Steps{}.tap(H::Session).wait(400).tap(H::Session).wait(400));
	// The session's clip held into the arranger: its instance placed under the pad and held there, its release doing
	// nothing more.
	add("session_clip_held_to_arranger", G::TRANSITIONS, 55,
	    Steps{}.tap(H::Session).wait(400).down(0, 1).tap(H::Session).wait(400).up(0, 1).wait(300));
	add("clip_automation_and_back", G::TRANSITIONS, 57, Steps{}.tap(H::Clip).wait(300).tap(H::Session).wait(300));
	add("keyboard_performance_and_back", G::TRANSITIONS, 68,
	    Steps{}.tap(H::Keyboard).wait(300).tap(H::Keyboard).wait(300));

	// The screens and the refusals' popups.
	add("oled_resting", G::OLED, 112, Steps{});
	add("oled_track_held", G::OLED, 112, Steps{}.wait_down(kAudition, 1, 300).up(kAudition, 1));
	add("oled_instance_held", G::OLED, 112, Steps{}.wait_down(1, 0, 600).up(1, 0));
	add("oled_zoom_popup", G::OLED, 137, Steps{}.hold(H::XEnc).turn(kX, -1).wait(100).release(H::XEnc));
	add("oled_scroll_popup", G::OLED, 137, Steps{}.turn(kX, 1).wait(100));
	out.push_back(
	    {.c = {.name = "oled_save_record", .steps = Steps{}.hold(H::Save).tap(H::Record).release(H::Save).wait(300).s},
		 .group = G::OLED,
		 .ledger_row = 60,
		 .playing_only = true});
	out.back().c.mask = guest_keys();

	// The quirks' drivers, recording what legacy does.
	// Follow on, the screen turned to the arrangement's end, PLAY, a wait, PLAY: the scroll stops at the end (the
	// arrangement's length), and playback from the screen there ends as it starts.
	add("qa1_follow_end_far", G::QA, kLedgerFollowEnd,
	    Steps{}.tap(H::CrossScreen).turn(kX, 20).tap(H::Play).wait(4000).tap(H::Play));
	// Follow on, playback started from the screen at bar 2, the screen turned home while it plays (the cursor two
	// squares in, so follow keeps it there), then stopped: the screen goes back to bar 2, where playback began, though
	// the cursor's start square is two squares from there.
	add("qa1_follow_end_scrolled", G::QA, kLedgerFollowEnd,
	    Steps{}.tap(H::CrossScreen).turn(kX, 2).tap(H::Play).wait(500).turn(kX, -2).wait(500).tap(H::Play).wait(300));
	// The arrangement-only instance at bar 8 held past a tap (so the last touched position is bar 8), the screen at bar
	// 10, a bar inserted there, then a press on empty time on the kit's row: the last touched position moves to bar 9,
	// though it lies before the insert.
	add("qa2_time_edit_before_last_pos", G::QA, kLedgerTimeShift,
	    Steps{}.long_pad(8, 0, 600).turn(kX, 10).hold(H::Shift).turn(kX, 1).release(H::Shift).pad(3, 1));
	// Nothing touched yet (no last touched position, -1), a bar inserted, then the same press: the position becomes a
	// bar less one.
	add("qa2_time_edit_none_stays_none", G::QA, kLedgerTimeShift,
	    Steps{}.hold(H::Shift).turn(kX, 1).release(H::Shift).pad(3, 1));
	// KIT pressed with the synth's audition pad held, its clips holding notes: refused, with "Clip not empty".
	add("qa3_kit_on_full_synth", G::QA, kLedgerTypeChange, Steps{}.down(kAudition, 0).tap(H::Kit).up(kAudition, 0));
	// The synth's bar-0 instance dragged onto the arrangement-only one (an invalid place, its blink running), RECORD
	// pressed mid-drag: RECORD's 500 ms timer takes the blink's place, then the blink resumes.
	add("qa4_record_mid_drag", G::QA, kLedgerDrag,
	    Steps{}.wait_down(0, 0, 100).turn(kX, 8).hold_for(H::Record, 300).release(H::Record).wait(600).up(0, 0));
	// The same with RECORD held 270 ms.
	add("qa4_record_mid_drag_270", G::QA, kLedgerDrag,
	    Steps{}.wait_down(0, 0, 100).turn(kX, 8).hold_for(H::Record, 270).release(H::Record).wait(600).up(0, 0));
	// Y_ENC pressed in the arranger: nothing changes.
	add("qa5_y_enc_root_scale", G::QA, kLedgerYEnc, Steps{}.tap(H::YEnc));
	// The kit's instance held past a tap (the last touched track, by its place in the song's order: second), then a
	// new track made below the first: the synth takes the second place, and a press on its empty time, and one on
	// the kit's, take their clips from what the place now names.
	add_loading(
	    "qa9_track_made_below", G::QA, kLedgerLastTouched,
	    Steps{}.long_pad(1, 1, 600).turn(kY, -1).down(kAudition, 0).wait(400).up(kAudition, 0).pad(5, 1).pad(6, 2));
	// A new track made below the first, the kit's instance (third place) held past a tap, then the new track deleted:
	// the MIDI track takes the third place, and a press on the kit's and the MIDI track's empty time take their clips
	// from what the place now names.
	add_loading("qa9_track_deleted_below", G::QA, kLedgerLastTouched,
	            Steps{}
	                .turn(kY, -1)
	                .down(kAudition, 0)
	                .wait(400)
	                .up(kAudition, 0)
	                .long_pad(1, 2, 600)
	                .down(kAudition, 0)
	                .tap(H::Save)
	                .up(kAudition, 0)
	                .pad(5, 1)
	                .pad(6, 2));
	// SHIFT and a quick tap clone the kit's instance white after a head held past a tap on the synth: the clone records
	// no press of its own, so its release reads the press the synth's left, finds that instance on no track of its
	// own, and does nothing.
	add("qa6_white_clone_quick_tap", G::QA, kLedgerCloneWhite,
	    Steps{}.long_pad(0, 0, 600).hold(H::Shift).pad(0, 1).release(H::Shift));

	// The fixed quirks, on every case whose frozen frames show them.
	const auto fix = [&](std::string_view name, std::vector<Fix> fixes) {
		const auto c = std::ranges::find(out, name, [](const LedgerCase& lc) { return std::string_view{lc.c.name}; });
		if (c == out.end()) {
			ar::fixture_failure(std::format("no case {} to fix", name));
		}
		c->fixes = std::move(fixes);
	};
	// A time edit moves the last touched position only when it lies at or after the edit point; none stays none.
	const auto none_moved = [](size_t from, size_t to, std::string legacy) {
		return Fix{.q = "QA2", .from = from, .to = to, .was = std::move(legacy), .now = "last=0/-1/0"};
	};
	fix("insert_time", {none_moved(3, 4, "last=0/383/0"), none_moved(4, 6, "last=0/767/0")});
	fix("delete_time", {none_moved(3, 5, "last=0/-385/0")});
	fix("delete_time_eats_tail", {none_moved(3, 4, "last=0/-385/0"), none_moved(4, 6, "last=0/-769/0")});
	fix("time_edit_undo", {none_moved(3, 8, "last=0/383/0")});
	fix("zoom_undo", {none_moved(2, 9, "last=0/383/0")});
	fix("qa2_time_edit_none_stays_none", {none_moved(2, 4, "last=0/383/0")});
	fix("qa2_time_edit_before_last_pos",
	    {{.q = "QA2", .from = 5, .to = 7, .was = "last=0/3456/255", .now = "last=0/3072/255"}});
	// Playback's end goes back to the start scroll only from near it; from two squares off, the screen follows
	// to the cursor's start square, where it already is (the pads as the stopped frame at that scroll shows them).
	fix("qa1_follow_end_scrolled",
	    {{.q = "QA1", .from = 7, .to = 9, .was = "x=768 zoom", .now = "x=0 zoom", .pads_from = 2}});
	// The NAME pad opens the ported rename (`main`'s QwertyUI), where the frozen frames hold legacy's own rename UI, an
	// oracle gap: the guest is the current UI, BACK's blink is the guest's, and the guest's open cancels a popup.
	const auto renamed = [](bool playing) {
		return Fix{.q = "oracle gap", .playing = playing, .from = 2, .to = 5, .was = "ui=? ", .now = "ui=m "};
	};
	const auto rename_cancel = [](bool playing) {
		return Fix{.q = "oracle gap", .playing = playing, .from = 2, .to = 3, .popups = "cancel\n"};
	};
	// The NAME pad ends the held kit's audition, and its type LED stops blinking as the rename opens: BACK's blinks
	// alone under the rename.
	const auto kit_out = [](bool playing) {
		return Fix{.q = "QA12", .playing = playing, .from = 2, .to = 5, .was = "b5* b11*", .now = "b11*"};
	};
	fix("rename",
	    {renamed(false), rename_cancel(false), kit_out(false), renamed(true), rename_cancel(true), kit_out(true)});
	// LEARN on an audio track's audition pad opens the ported audio input selector, the context-menu scene, which the
	// arranger pushes on its own stack, where the frozen frames hold legacy's `AudioInputSelector` UI: an oracle gap,
	// the arranger staying the current UI under it.
	const auto selector = [](bool playing) {
		return Fix{.q = "oracle gap", .playing = playing, .from = 2, .to = 6, .was = "ui=? ", .now = "ui=a "};
	};
	// The selector's turn is a menu's setting write, an undo step here (P5-5 2a), where main's wrote none.
	const auto input_step = [](bool playing) {
		return Fix{
		    .q = "P5-5 2a", .playing = playing, .from = 5, .to = 8, .was = "undo=0 last=-", .now = "undo=1 last=32"};
	};
	fix("learn_audio_selector", {selector(false), selector(true), input_step(false), input_step(true)});
	// The last touched track is the track itself, wherever the song's order puts it: the kit, touched at the second
	// place, holds the third once a track is made at the first; touched at the third, it holds the second once the
	// track at the first is deleted.
	const auto kit_moved = [](bool playing, size_t from, size_t to, std::string legacy, std::string now) {
		return Fix{
		    .q = "QA9", .playing = playing, .from = from, .to = to, .was = std::move(legacy), .now = std::move(now)};
	};
	// A lit ghost puts its tail shade only inside its end: the two-square ghost at the screen's first square leaves the
	// fourth dark, where legacy's tail shade lands.
	const auto no_tail_past_end = [](bool playing, size_t from, size_t to) {
		return Fix{.q = "QA8",
		           .playing = playing,
		           .from = from,
		           .to = to,
		           .pad_changed = PadChange{.x = 3, .y = 0, .was = {0x01, 0x0f, 0x1b}, .now = {}}};
	};
	fix("drag_ghost_blink", {no_tail_past_end(false, 3, 4), no_tail_past_end(true, 3, 4)});
	// RECORD's press leaves the drag's blink on its own clock. Held 300 ms: lit at RECORD's frame on both, and 600 ms
	// after RECORD's release lit still, where legacy's blink, restarted by RECORD's timer, is dark. Held 270 ms: dark
	// at RECORD's frame, as at the turn's frame, where legacy's RECORD lit it (stopped and playing). The lit ghost
	// there is the two-square one at the screen's first square, its tail shade inside its end.
	fix("qa4_record_mid_drag", {{.q = "QA4", .from = 4, .to = 5, .pads_from = 3},
	                            {.q = "QA4", .playing = true, .from = 4, .to = 5, .pads_from = 3},
	                            no_tail_past_end(false, 3, 5),
	                            no_tail_past_end(true, 3, 5)});
	fix("qa4_record_mid_drag_270", {{.q = "QA4", .from = 3, .to = 4, .pads_from = 2},
	                                {.q = "QA4", .playing = true, .from = 3, .to = 4, .pads_from = 2}});
	fix("qa9_track_made_below", {kit_moved(false, 4, 6, "last=1/384/0", "last=2/384/0"),
	                             kit_moved(true, 4, 6, "last=1/384/0", "last=2/384/0")});
	fix("qa9_track_deleted_below", {kit_moved(false, 7, 10, "last=2/384/0", "last=1/384/0"),
	                                kit_moved(true, 7, 10, "last=2/384/0", "last=1/384/0")});
	// A new track, a track delete and a held track's moves are undo steps of their own (TRACK_EDIT, 33) where legacy's
	// history had none or was cleared: legacy's count after them is short by the steps it never kept. A convert to
	// audio is one too (P5-5 2b-ii-b). P5-5 2b.
	const auto track_step = [&](std::string_view name,
	                            std::vector<std::tuple<size_t, size_t, std::string, std::string>> spans) {
		const auto c = std::ranges::find(out, name, [](const LedgerCase& lc) { return std::string_view{lc.c.name}; });
		if (c == out.end()) {
			ar::fixture_failure(std::format("no case {} to fix", name));
		}
		for (const auto& [from, until, legacy, now] : spans) {
			const size_t to = until != 0 ? until : c->c.steps.size() + 1; // 0: to the last frame
			for (const bool playing : {false, true}) {
				c->fixes.push_back(
				    Fix{.q = "P5-5 2b", .playing = playing, .from = from, .to = to, .was = legacy, .now = now});
			}
		}
	};
	const std::string none = "undo=0 last=-";
	const std::string made = "undo=1 last=33";
	track_step("new_track_above", {{1, 0, none, made}});
	track_step("new_track_below", {{2, 0, none, made}});
	track_step("new_track_let_go", {{2, 0, none, made}});
	track_step("new_track_let_go_other_row", {{3, 0, none, made}});
	track_step("new_track_convert_delete",
	           {{1, 2, none, made}, {2, 4, none, "undo=2 last=33"}, {4, 0, none, "undo=3 last=33"}});
	track_step("convert_cv_to_audio", {{2, 0, none, made}});
	track_step("qa9_track_made_below", {{4, 6, "undo=1 last=16", "undo=2 last=33"},
	                                    {6, 8, "undo=2 last=16", "undo=3 last=16"},
	                                    {8, 10, "undo=3 last=16", "undo=4 last=16"}});
	// QA13: legacy's arranger sent its squares to the pad driver, which kept them under the next root until a view
	// sent its own; the scene draws its playhead in its own frame, so under the session, the keyboard, an audio clip
	// and the automation view they are gone (`main`'s views send their own every frame).
	for (const std::string_view name :
	     {"session_with_clip_held", "session_with_white_held", "session_with_white_held_grid", "switch_to_arrangement",
	      "enter_audio", "enter_keyboard", "enter_automation", "enter_audio_rows_scrolled", "session_and_back",
	      "session_clip_held_to_arranger", "keyboard_performance_and_back"}) {
		const auto c = std::ranges::find(out, name, [](const LedgerCase& lc) { return std::string_view{lc.c.name}; });
		if (c == out.end()) {
			ar::fixture_failure(std::format("no case {} to fix", name));
		}
		c->fixes.push_back(
		    Fix{.q = "QA13", .playing = true, .from = 0, .to = c->c.steps.size() + 1, .ticks_gone = true});
	}
	track_step("qa9_track_deleted_below", {{2, 4, none, made},
	                                       {4, 7, "undo=1 last=16", "undo=2 last=16"},
	                                       {7, 10, none, "undo=3 last=33"},
	                                       {10, 12, "undo=1 last=16", "undo=4 last=16"},
	                                       {12, 0, "undo=2 last=16", "undo=5 last=16"}});
	track_step("move_track", {{4, 0, none, made}}); // the two turns up refused: the track is already last
	track_step("move_track_fast_turn", {{2, 0, none, made}});
	// A type change and a preset step are undo steps (TRACK_EDIT, 33) where legacy cleared the history; a replace with
	// a kit on either side swaps the kit track's clips for copies, so its instance plays the copy (c9, the song's next
	// clip id). P5-5 2b-ii-b.
	const auto copied = [&](std::string_view name, size_t from) {
		const auto c = std::ranges::find(out, name, [](const LedgerCase& lc) { return std::string_view{lc.c.name}; });
		if (c == out.end()) {
			ar::fixture_failure(std::format("no case {} to fix", name));
		}
		for (const bool playing : {false, true}) {
			c->fixes.push_back(Fix{.q = "P5-5 2b",
			                       .playing = playing,
			                       .from = from,
			                       .to = c->c.steps.size() + 1,
			                       .was = "i4@0+384c3s",
			                       .now = "i4@0+384c9s"});
		}
	};
	for (const auto& [name, from, kit] :
	     std::initializer_list<std::tuple<std::string_view, size_t, bool>>{{"type_midi_cv", 2, true},
	                                                                       {"type_synth_on_kit", 3, true},
	                                                                       {"type_kit_on_cv", 3, false},
	                                                                       {"type_synth_let_go", 4, true},
	                                                                       {"type_let_go_other_row", 5, false},
	                                                                       {"preset_step_kit", 2, true},
	                                                                       {"preset_step_synth", 2, false},
	                                                                       {"preset_step_let_go", 3, false},
	                                                                       {"preset_step_midi", 2, false}}) {
		if (name == "type_midi_cv") {
			track_step(name, {{from, 4, none, made}, {4, 0, none, "undo=2 last=33"}}); // MIDI, then CV: two steps
		}
		else {
			track_step(name, {{from, 0, none, made}});
		}
		if (kit) {
			copied(name, from);
		}
	}
	return out;
}

/// @brief A seeded walk over the arranger's whole input: every pad (main, status and audition), the buttons the
///        arranger and its services take, the three scroll encoders (with @p knobs, the gold knobs and the tempo
///        encoder too), and waits past a hold's timers, but no gesture that
///        starts a card job (a stem export, an output recording). Every pad and button pressed is let go later in the
///        walk or at its end. A step that leaves the arranger is followed by the arranger reopened
///        (`ar::ShimSide::stay_in_arranger`), so the walk stays on the view it walks; the transitions have their
///        own cases.
std::vector<diff::Step> walk(uint32_t seed, size_t length, bool knobs) {
	uint32_t state = seed * 2654435761u + 1;
	auto next = [&](uint32_t n) {
		state = state * 1664525u + 1013904223u;
		return (state >> 8) % n;
	};
	constexpr std::array kButtons{ButtonId::Shift,    ButtonId::XEnc,      ButtonId::YEnc,         ButtonId::Record,
	                              ButtonId::Session,  ButtonId::SelectEnc, ButtonId::Save,         ButtonId::Synth,
	                              ButtonId::Kit,      ButtonId::Midi,      ButtonId::Cv,           ButtonId::Clip,
	                              ButtonId::Keyboard, ButtonId::Learn,     ButtonId::AffectEntire, ButtonId::Load,
	                              ButtonId::Play,     ButtonId::Back,      ButtonId::CrossScreen};
	constexpr std::array kEncoders{EncoderRole::Select, EncoderRole::Horizontal, EncoderRole::Vertical};
	constexpr std::array kAllEncoders{EncoderRole::Select,    EncoderRole::Horizontal, EncoderRole::Vertical,
	                                  EncoderRole::GoldUpper, EncoderRole::GoldLower,  EncoderRole::Tempo};
	const std::span<const EncoderRole> encoders =
	    knobs ? std::span<const EncoderRole>{kAllEncoders} : std::span<const EncoderRole>{kEncoders};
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
			const auto x = static_cast<uint8_t>(next(18));
			const auto y = static_cast<uint8_t>(next(8));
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
			// RECORD with SAVE held starts a stem export when stopped (see `LedgerCase::playing_only`), and with SHIFT
			// held, or PLAY with RECORD held, an output recording: each a card job nothing here runs, which would hold
			// the input or the record LED of every later case.
			const auto held = [&](ButtonId h) { return std::ranges::find(buttons_down, h) != buttons_down.end(); };
			if ((b == ButtonId::Record && (held(ButtonId::Save) || held(ButtonId::Shift)))
			    || (b == ButtonId::Play && held(ButtonId::Record))) {
				break;
			}
			diff::Step step = diff::Step::press(b, true);
			if (b == ButtonId::Record && next(3) == 0) {
				step = step.then_wait(600);
			}
			out.push_back(step);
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
			const EncoderRole role = encoders[next(static_cast<uint32_t>(encoders.size()))];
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

/// @brief The seeded walks, 200 steps each on the arranged song: seeds 1-8 over the scroll encoders, seeds 9-12 with
///        the gold knobs and the tempo encoder too.
std::vector<LedgerCase> walks() {
	std::vector<LedgerCase> out;
	for (uint32_t seed = 1; seed <= 12; ++seed) {
		const bool knobs = seed > 8;
		out.push_back(
		    {.c = {.name = std::format("walk {}{}", seed, knobs ? " knobs" : ""), .steps = walk(seed, 200, knobs)},
			 .group = Group::WALK,
			 .ledger_row = kLedgerWalk});
	}
	// Seed 9: a tempo change the graphics routine sees is drawn by the shell's tick in that frame, by legacy's drain
	// only on the next. Compared up to RECORD's hold after it: the frozen frames open the arming view at once there, as
	// the shell's tick, asked for by that redraw, takes the timer legacy's RECORD hold counts its 500 ms on (an oracle
	// gap).
	out[8].fixes = {{.q = "rig frame", .from = 163, .to = 164, .oled_from = 164},
	                {.q = "rig frame", .playing = true, .from = 163, .to = 164, .oled_from = 164}};
	out[8].until = 164;
	// Seed 8: SELECT on the held synth at 187 steps its preset, an undo step (TRACK_EDIT, 33) where legacy cleared the
	// history, the walk's 23 older steps beneath it; UNDO at 188 undoes it, where legacy's empty history did nothing.
	// The song differs from there, so the walk is compared up to the undo (P5-5 2b-ii-b). Its fast turn's frames
	// (QA9, QA10) are past it; move_track_fast_turn holds that gesture.
	out[7].until = 187;
	// Seed 11: a held track's moves are an undo step (TRACK_EDIT, 33) where legacy cleared the history; its ten older
	// steps stay beneath it, so its later counts are eleven above legacy's. P5-5 2b.
	const auto moved = [](LedgerCase& lc, size_t from, size_t to, std::string was, std::string now) {
		for (const bool playing : {false, true}) {
			const size_t end = to != 0 ? to : lc.c.steps.size() + 1; // 0: to the last frame
			lc.fixes.push_back(
			    Fix{.q = "P5-5 2b", .playing = playing, .from = from, .to = end, .was = was, .now = now});
		}
	};
	const std::string cleared = "undo=0 last=-";
	moved(out[7], 187, 188, cleared, "undo=24 last=33");
	moved(out[10], 141, 166, cleared, "undo=11 last=33");
	moved(out[10], 166, 172, "undo=1 last=17", "undo=12 last=17");
	moved(out[10], 172, 180, "undo=2 last=8", "undo=13 last=8");
	moved(out[10], 180, 0, "undo=3 last=16", "undo=14 last=16");
	return out;
}

/// @return The topology's track ids, in the song's order.
std::vector<uint32_t> track_ids() {
	std::vector<uint32_t> out;
	for (const deluge::project::Track& track : currentSong->project.topology.tracks()) {
		out.push_back(std::to_underlying(track.id));
	}
	return out;
}

/// @brief What plays, read straight after an input and after each frame: per track its arrangement mute and solo, its
///        arming, its wish to record the arrangement and whether it records it now, its active clip, and whether each
///        of its session clips plays when nothing solos; then the transport.
std::string playback_state() {
	std::string out;
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		const Clip* const active = output->getActiveClip();
		out += std::format("[{}{}{}{}{} a{}", output->mutedInArrangementMode ? 'M' : '-',
		                   output->soloingInArrangementMode ? 'S' : '-', output->armedForRecording ? 'A' : '-',
		                   output->wantsToBeginArrangementRecording() ? 'W' : '-',
		                   output->recordingInArrangement ? 'R' : '-', active != nullptr ? active->id() : 0);
		for (const Clip* clip : currentSong->live.clips.session_clips) {
			if (clip->output == output) {
				out += std::format(" c{}{}", clip->id(), clip->activeIfNoSolo ? '+' : '-');
			}
		}
		out += "] ";
	}
	out += std::format("play={}", playbackHandler.playbackState);
	return out;
}

/// @brief The set-up of the transitions a run has started, as legacy's pad driver kept it between them: every
///        transition sets its column, width and direction, one that moves the view's image its origin row, one that
///        moves the audio clip's waveform its row.
struct TransitionSetUp {
	int32_t origin_row = 0;
	int32_t x_start_big = 0;
	int32_t x_width_big = 0;
	int32_t direction = 0;
	int32_t audio_row = 0;
};
TransitionSetUp g_set_up;

/// @brief The playing transition's set-up taken into `g_set_up`.
void take_set_up() {
	const deluge::ui::scenes::services::ClipTransition& player = deluge::ui::scenes::services::clip_transition();
	if (!player.running()) {
		return;
	}
	using K = deluge::ui::scenes::services::ClipTransitionSpec::Kind;
	const deluge::ui::scenes::services::ClipTransitionSpec& spec = player.spec();
	const bool waveform = spec.kind == K::WaveformExplode || spec.kind == K::WaveformImplode;
	g_set_up.x_start_big = spec.x_start_big;
	g_set_up.x_width_big = spec.x_width_big;
	g_set_up.direction = spec.kind == K::Explode || spec.kind == K::WaveformExplode ? 1 : -1;
	if (waveform) {
		g_set_up.audio_row = spec.waveform.to_row;
	}
	else {
		g_set_up.origin_row = spec.y_origin_big >> 16;
	}
}

/// @brief What a transition leaves, read straight after an input and after each frame: the root and current UI, the
///        current clip, the clip it was entered from (`lastClipInstanceEnteredStartPos`), the clip's and the
///        arrangement's scroll and zoom and the rows, an instance held, and the animation under way with its origin
///        row and column and its width (an audio clip's row too).
std::string transition_state() {
	take_set_up();
	const auto letter = [](const UI* ui) { return deluge::ui::test::note_edit::ui_letter(ui); };
	const auto& persistent = currentSong->persistentView;
	const Clip* const clip = currentSong->getCurrentClip();
	uint32_t animation = 0;
	for (const uint32_t mode : {UI_MODE_EXPLODE_ANIMATION, UI_MODE_IMPLODE_ANIMATION, UI_MODE_AUDIO_CLIP_EXPANDING,
	                            UI_MODE_AUDIO_CLIP_COLLAPSING, UI_MODE_ANIMATION_FADE}) {
		if (isUIModeActive(mode)) {
			animation = mode;
		}
	}
	return std::format("root={} ui={} clip={} entered={} clipnav={}/{} nav={}/{}/{} held={} anim={:x} origin={}/{}+{} "
	                   "dir={} audio_row={}",
	                   letter(getRootUI()), letter(getCurrentUI()), clip != nullptr ? clip->id() : 0,
	                   persistent.lastClipInstanceEnteredStartPos, persistent.xScroll[NAVIGATION_CLIP],
	                   persistent.xZoom[NAVIGATION_CLIP], persistent.xScroll[NAVIGATION_ARRANGEMENT],
	                   persistent.xZoom[NAVIGATION_ARRANGEMENT], persistent.arrangementYScroll,
	                   arrangerHoldingInstance(), animation, g_set_up.origin_row, g_set_up.x_start_big,
	                   g_set_up.x_width_big, g_set_up.direction, g_set_up.audio_row);
}

/// @brief Every case and every walk.
std::vector<LedgerCase> all_cases() {
	std::vector<LedgerCase> out = cases();
	std::ranges::move(walks(), std::back_inserter(out));
	return out;
}

/// @brief A case's name for one run: stopped or playing.
std::string run_name(std::string_view name, bool playing) {
	return std::format("{} ({})", name, playing ? "playing" : "stopped");
}

/// @brief Where legacy's frozen frames are (`tests/golden/README.md`).
std::filesystem::path oracle_dir() {
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "arranger_oracle";
}

/// @brief The frozen frames for @p name, or none when there is no such file or it does not decode.
std::optional<std::vector<diff::Frame>> frozen(std::string_view name) {
	const std::optional<std::string> text = diff::read_file(oracle_dir() / diff::frozen_file_name(name));
	return text ? diff::frozen_decode(*text) : std::nullopt;
}

/// @brief The cases the scene is checked on besides the tracks, status, learn and walk groups: its task has ported
///        their ledger rows.
constexpr std::array kPorted = std::to_array<std::string_view>({
    "create_after_instance",
    "create_from_last_touched",
    "create_from_last_section",
    "create_from_white",
    "create_on_empty_tracks",
    "create_on_empty_row",
    "hold_instance",
    "resize_lengthen",
    "resize_shorten",
    "resize_lengthen_then_shorten",
    "resize_capped_by_next",
    "resize_left_of_held",
    "head_tap_deletes",
    "head_tap_deletes_white",
    "body_tap_enters",
    "empty_release_gives_clip",
    "empty_tap_deletes",
    "shift_clone_white",
    "shift_clone_kit",
    "shift_on_white_nothing",
    "section_cycle",
    "section_cycle_white_refused",
    "section_cycle_empty",
    "held_through_undo",
    "held_through_undo_long",
    "held_through_renumbering_undo",
    "oled_resting",
    "oled_track_held",
    "oled_instance_held",
    "qa6_white_clone_quick_tap",
    "drag_right",
    "drag_left_into_negative",
    "drag_onto_next_invalid",
    "drag_vertical_nothing",
    "drag_negative_and_back",
    "drag_ghost_blink",
    "drag_audio_through_invalid",
    "scroll_right",
    "scroll_home",
    "scroll_to_end",
    "insert_time",
    "delete_time",
    "delete_time_eats_tail",
    "zoom",
    "zoom_in_far",
    "clear_arrangement",
    "clear_undo_redo",
    "time_edit_undo",
    "zoom_undo",
    "follow_toggle",
    "follow_used_up",
    "follow_play_stop",
    "follow_zoomed_in",
    "follow_off_while_playing",
    "follow_scroll_by_hand",
    "follow_zoom_while_following",
    "follow_on_while_playing",
    "follow_ticks_solo_mute",
    "affect_entire",
    "oled_zoom_popup",
    "oled_scroll_popup",
    "qa1_follow_end_far",
    "qa1_follow_end_scrolled",
    "qa2_time_edit_before_last_pos",
    "qa2_time_edit_none_stays_none",
    "qa4_record_mid_drag",
    "qa4_record_mid_drag_270",
    "qa3_kit_on_full_synth",
    "qa9_track_made_below",
    "qa9_track_deleted_below",
    "select_with_x_held",
    "record_into_arrangement",
    "oled_save_record",
    "session_with_clip_held",
    "session_with_white_held",
    "session_with_white_held_grid",
    "session_with_empty_held",
    "play_from_held_pad",
    "switch_to_arrangement",
});

/// @brief Whether the scene is checked on @p lc.
bool ported(const LedgerCase& lc) {
	if (lc.group == Group::TRACKS || lc.group == Group::STATUS || lc.group == Group::LEARN || lc.group == Group::WALK
	    || lc.group == Group::TRANSITIONS) {
		return true;
	}
	return std::ranges::find(kPorted, std::string_view{lc.c.name}) != kPorted.end();
}

/// @brief The scene's side with its screen taken as the frozen frame's wherever a fixed quirk leaves the screen out
///        of @p lc's comparison: frames whose screen no frozen frame holds.
class ScreenLeftOut final : public diff::Side {
public:
	ScreenLeftOut(diff::Side& scene, const std::vector<diff::Frame>& want, const LedgerCase& lc, bool playing)
	    : scene_(scene), want_(want), lc_(lc), playing_(playing) {}
	void enter() override {
		scene_.enter();
		at_ = 0;
	}
	void feed(const diff::Step& step, uint32_t at_ms) override {
		scene_.feed(step, at_ms);
		++at_;
	}
	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		diff::Frame got = scene_.frame(at_ms);
		const bool left_out = std::ranges::any_of(lc_.fixes, [&](const Fix& f) {
			return f.oled_left_out && f.playing == playing_ && at_ >= f.from && at_ < f.to;
		});
		if (left_out && at_ < want_.size()) {
			got.oled = want_[at_].oled;
		}
		return got;
	}

private:
	diff::Side& scene_;
	const std::vector<diff::Frame>& want_;
	const LedgerCase& lc_;
	bool playing_;
	size_t at_ = 0;
};

/// @brief The entries of places @p swap.a and @p swap.b in @p model's track list (`[place tId ...]`) trade their
///        tracks, each place keeping its number.
/// @return Whether both entries were found.
bool swap_places(std::string& model, Swap swap) {
	const auto span_of = [&](uint8_t place) -> std::optional<std::pair<size_t, size_t>> {
		const std::string key = std::format("[{} t", place);
		const size_t at = model.find(key);
		const size_t end = at == std::string::npos ? at : model.find(']', at);
		if (end == std::string::npos) {
			return std::nullopt;
		}
		const size_t from = at + key.size() - 1; // the track's own text, from its id on
		return std::pair{from, end};
	};
	const auto first = span_of(std::min(swap.a, swap.b));
	const auto second = span_of(std::max(swap.a, swap.b));
	if (!first || !second) {
		return false;
	}
	const std::string a = model.substr(first->first, first->second - first->first);
	const std::string b = model.substr(second->first, second->second - second->first);
	model.replace(second->first, b.size(), a);
	model.replace(first->first, a.size(), b);
	return true;
}

/// @brief The tick squares of rows @p swap.a and @p swap.b in @p model's `ticks=` list trade places.
/// @return Whether the list holds both rows.
bool swap_ticks(std::string& model, Swap swap) {
	const size_t at = model.find("ticks=");
	if (at == std::string::npos) {
		return false;
	}
	std::array<std::pair<size_t, size_t>, deluge::ui::scenes::arranger::kRows> squares{};
	size_t from = at + std::string_view{"ticks="}.size();
	for (auto& square : squares) {
		const size_t end = model.find_first_of(" |", from);
		if (end == std::string::npos) {
			return false;
		}
		square = {from, end};
		from = end + 1;
	}
	const auto [lo, hi] = std::minmax(swap.a, swap.b);
	const std::string low = model.substr(squares[lo].first, squares[lo].second - squares[lo].first);
	const std::string high = model.substr(squares[hi].first, squares[hi].second - squares[hi].first);
	model.replace(squares[hi].first, high.size(), low);
	model.replace(squares[lo].first, low.size(), high);
	return true;
}

/// @brief @p lc's frozen frames for the @p playing run as the scene must show them: legacy's, with each fixed quirk's
///        change.
/// @return The frames, or the first change that no longer finds legacy's text.
/// @brief @p frame with the arranger's squares left in legacy's pad driver taken out, under a root other than the
///        arranger and an instrument clip (`Fix::ticks_gone`).
/// @return Whether the frame's model holds its squares.
bool ticks_gone(diff::Frame& frame) {
	const size_t root = frame.model.find("root=");
	if (root == std::string::npos) {
		return false;
	}
	const char letter = frame.model[root + 5];
	if (letter == 'a' || letter == 'i') {
		return true; // the root's own squares
	}
	const size_t at = frame.model.find("ticks=");
	if (at == std::string::npos) {
		return false;
	}
	size_t from = at + 6;
	std::string none;
	for (size_t y = 0; y < diff::Mask::kRows; ++y) {
		const size_t slash = frame.model.find('/', from);
		if (slash == std::string::npos) {
			return false;
		}
		const int32_t col = std::stoi(frame.model.substr(from, slash - from));
		if (col >= 0 && col < 16) { // a main column: 255 is none
			frame.pads_left_out.set(y * diff::Mask::kColumns + static_cast<size_t>(col));
		}
		const size_t end = frame.model.find_first_of(" |", slash);
		from = end == std::string::npos ? frame.model.size() : end + 1;
		none += y == 0 ? "255/0" : " 255/0";
	}
	frame.model.replace(at + 6, from - (at + 6) - 1, none);
	return true;
}

std::expected<std::vector<diff::Frame>, std::string> fixed(const LedgerCase& lc, bool playing,
                                                           std::vector<diff::Frame> frames) {
	for (const Fix& f : lc.fixes) {
		if (f.playing != playing) {
			continue;
		}
		for (size_t i = f.from; i < f.to; ++i) {
			if (i >= frames.size() || (f.pads_from && *f.pads_from >= frames.size())
			    || (f.oled_from && *f.oled_from >= frames.size())) {
				return std::unexpected(std::format("{}: no frame {}", f.q, i));
			}
			if (f.pads_from) {
				frames[i].pads = frames[*f.pads_from].pads;
			}
			if (f.oled_from) {
				frames[i].oled = frames[*f.oled_from].oled;
			}
			if (f.popups) {
				frames[i].popups = *f.popups;
			}
			if (f.rows_swapped) {
				auto& pads = frames[i].pads;
				std::swap_ranges(pads[f.rows_swapped->a].begin(), pads[f.rows_swapped->a].begin() + kAudition,
				                 pads[f.rows_swapped->b].begin());
				if (!swap_ticks(frames[i].model, *f.rows_swapped)) {
					return std::unexpected(std::format("{}: frame {} lacks its ticks", f.q, i));
				}
			}
			if (f.pad_changed) {
				diff::Frame::Rgb& pad = frames[i].pads[f.pad_changed->y][f.pad_changed->x];
				if (pad != f.pad_changed->was) {
					return std::unexpected(std::format("{}: frame {} pad ({},{}) is not legacy's", f.q, i,
					                                   f.pad_changed->x, f.pad_changed->y));
				}
				pad = f.pad_changed->now;
			}
			if (f.ticks_gone && !ticks_gone(frames[i])) {
				return std::unexpected(std::format("{}: frame {} lacks its ticks", f.q, i));
			}
			if (f.places_swapped && !swap_places(frames[i].model, *f.places_swapped)) {
				return std::unexpected(std::format("{}: frame {} lacks places {} and {}", f.q, i, f.places_swapped->a,
				                                   f.places_swapped->b));
			}
			if (f.was.empty()) {
				continue;
			}
			const size_t at = frames[i].model.find(f.was);
			if (at == std::string::npos) {
				return std::unexpected(std::format("{}: frame {} lacks '{}'", f.q, i, f.was));
			}
			frames[i].model.replace(at, f.was.size(), f.now);
		}
	}
	return frames;
}

/// @brief A number in @p model after @p key (up to the next space or slash).
std::optional<int64_t> model_number(const std::string& model, std::string_view key) {
	const size_t at = model.find(key);
	if (at == std::string::npos) {
		return std::nullopt;
	}
	const size_t from = at + key.size();
	const size_t to = model.find_first_of(" /", from);
	int64_t value = 0;
	const std::string_view text{model.data() + from, (to == std::string::npos ? model.size() : to) - from};
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (error != std::errc{} || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return value;
}

/// @brief The last touched instance's entry in @p model: its track, position and section.
std::optional<std::string> last_touched(const std::string& model) {
	const size_t at = model.find("last=");
	if (at == std::string::npos) {
		return std::nullopt;
	}
	return model.substr(at, model.find(' ', at) - at);
}

/// @brief @p frames of a walk over @p steps with the last-touched-position difference applied: legacy moves the last
///        touched position by every time edit, the scene only one at or after the edit point, none staying none. A time
///        edit is a SHIFT-held horizontal turn after which legacy's position moved by exactly the turn's time, at the
///        scroll its frame shows; the scene's position then follows legacy's again at the next touch that changes
///        legacy's entry.
std::vector<diff::Frame> qa2_walk(const std::vector<diff::Step>& steps, std::vector<diff::Frame> frames) {
	if (frames.empty()) {
		return frames;
	}
	const auto pos_of = [](const std::optional<std::string>& entry) -> std::optional<int64_t> {
		if (!entry) {
			return std::nullopt;
		}
		const size_t from = entry->find('/') + 1;
		int64_t value = 0;
		const auto [end, error] = std::from_chars(entry->data() + from, entry->data() + entry->find('/', from), value);
		return error == std::errc{} ? std::optional{value} : std::nullopt;
	};
	bool shift = false;
	std::optional<std::string> legacy_before = last_touched(frames[0].model);
	std::optional<int64_t> scene_pos = pos_of(legacy_before);
	for (size_t i = 1; i < frames.size() && i - 1 < steps.size(); ++i) {
		const diff::Step& step = steps[i - 1];
		std::string& model = frames[i].model;
		const std::optional<std::string> legacy_now = last_touched(model);
		const size_t at = model.find("last=");
		const size_t pos_from = at == std::string::npos ? at : model.find('/', at) + 1;
		const size_t pos_to = at == std::string::npos ? at : model.find('/', pos_from);
		const std::optional<int64_t> before = pos_of(legacy_before);
		const std::optional<int64_t> now = pos_of(legacy_now);
		const std::optional<int64_t> point = model_number(frames[i - 1].model, " x=");
		const std::optional<int64_t> zoom = model_number(frames[i - 1].model, " zoom=");
		const bool edit = shift && step.kind == diff::Step::Kind::Encoder && step.encoder == EncoderRole::Horizontal
		                  && before && now && point && zoom && *now - *before == int64_t{step.detents} * *zoom
		                  && step.detents != 0;
		if (edit) {
			if (scene_pos && *scene_pos != -1 && *scene_pos >= *point) {
				*scene_pos += int64_t{step.detents} * *zoom;
			}
		}
		else if (legacy_now != legacy_before) {
			scene_pos = now;
		}
		if (scene_pos && pos_to != std::string::npos) {
			model.replace(pos_from, pos_to - pos_from, std::to_string(*scene_pos));
		}
		legacy_before = legacy_now;
		if (step.kind == diff::Step::Kind::Button && step.button == ButtonId::Shift) {
			shift = step.down;
		}
	}
	return frames;
}

/// @brief The differences from the fixed frozen frames the runs show for a named reason, each passed over as it is met.
constexpr auto kNamed = std::to_array<diff::NamedDifference>({
    // The pads show the shell's clip transition from its start, as the board's do: legacy's frame at the input still
    // shows the view it leaves, before its pad driver's first animation frame.
    {.run = "enter_automation (playing)", .step = 3, .field = "pads", .lingers = true},
    {.run = "enter_automation (stopped)", .step = 3, .field = "pads", .lingers = true},
    {.run = "enter_keyboard (playing)", .step = 3, .field = "pads", .lingers = true},
    {.run = "enter_keyboard (stopped)", .step = 3, .field = "pads", .lingers = true},
    {.run = "resize_left_of_held (playing)", .step = 6, .field = "pads", .lingers = true},
    {.run = "resize_left_of_held (stopped)", .step = 6, .field = "pads", .lingers = true},
    // The transition store's rows: legacy's store also held what its zoom drew after an arrival, where the digest reads
    // the image the shell's transition moved, which nothing draws over.
    {.run = "enter_automation (playing)", .step = 4, .field = "model", .lingers = true},
    {.run = "enter_automation (stopped)", .step = 4, .field = "model", .lingers = true},
    {.run = "enter_keyboard (playing)", .step = 4, .field = "model", .lingers = true},
    {.run = "enter_keyboard (stopped)", .step = 4, .field = "model", .lingers = true},
    {.run = "enter_automation (playing)", .step = 2, .field = "model", .lingers = true},
    {.run = "enter_automation (stopped)", .step = 2, .field = "model", .lingers = true},
    {.run = "enter_cv (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "enter_cv (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "enter_empty (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "enter_empty (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "enter_kit_following (playing)", .step = 10, .field = "model", .lingers = true},
    {.run = "enter_kit_following (stopped)", .step = 10, .field = "model", .lingers = true},
    {.run = "enter_kit (playing)", .step = 8, .field = "model", .lingers = true},
    {.run = "enter_kit (stopped)", .step = 8, .field = "model", .lingers = true},
    {.run = "enter_midi (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "enter_midi (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "enter_rows_scrolled (playing)", .step = 4, .field = "model", .lingers = true},
    {.run = "enter_rows_scrolled (stopped)", .step = 4, .field = "model", .lingers = true},
    {.run = "enter_synth (playing)", .step = 2, .field = "model", .lingers = true},
    {.run = "enter_synth (stopped)", .step = 2, .field = "model", .lingers = true},
    {.run = "enter_white (playing)", .step = 6, .field = "model", .lingers = true},
    {.run = "enter_white (stopped)", .step = 6, .field = "model", .lingers = true},
    {.run = "enter_zoomed_in (playing)", .step = 2, .field = "model", .lingers = true},
    {.run = "enter_zoomed_in (stopped)", .step = 2, .field = "model", .lingers = true},
});

/// @brief Set @p side up for @p lc's run.
void configure(ar::ShimSide& side, const LedgerCase& lc, bool playing) {
	side.song = lc.song;
	side.playing = playing;
	side.prepare = lc.prepare;
	side.settle = lc.loads;
	side.record_store = lc.group == Group::TRANSITIONS;
	side.stay_in_arranger = lc.group == Group::WALK;
}

/// @brief The presets a new track or a type change reads (`card-preset-load.card`'s SYNTHS, KITS and MIDI), written
///        once.
void write_presets_once() {
	static bool written = false;
	if (!written) {
		deluge::ui::scenes::spec::write_load_presets();
		written = true;
	}
}

} // namespace

// clang-format off
describe arranger_differential("scenes/arranger: the arranger against legacy's frozen frames", $ {
	write_presets_once();

	it("holds the frozen frames for every case, one frame before the steps and one after each", _ {
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : all_cases()) {
				if (lc.playing_only && !playing) {
					continue;
				}
				const std::string name = run_name(lc.c.name, playing);
				const std::optional<std::vector<diff::Frame>> read = frozen(name);
				expect(read.has_value()).to_be_true(name + " is frozen");
				if (read) {
					expect(read->size()).to_equal(lc.c.steps.size() + 1);
				}
			}
		}
	});

	it("agrees with the frozen frames on every case the scene shares legacy's answer in, stopped and playing", _ {
		ar::Rig rig;
		ar::ShimSide scene{rig};
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : all_cases()) {
				if (lc.playing_only && !playing) {
					continue;
				}
				const diff::Case c{.name = run_name(lc.c.name, playing), .steps = lc.c.steps, .mask = lc.c.mask};
				if (!ported(lc)) {
					expect(std::format("{}: pending ledger row {}", c.name, lc.ledger_row)).ignore().to_equal(std::string{});
					continue;
				}
				const std::optional<std::vector<diff::Frame>> frames = frozen(c.name);
				if (!frames) {
					continue; // reported by the frozen-frames example
				}
				const std::expected<std::vector<diff::Frame>, std::string> expected = fixed(lc, playing, *frames);
				expect(expected.has_value() ? std::string{} : c.name + " " + expected.error()).to_equal(std::string{});
				if (!expected) {
					continue;
				}
				configure(scene, lc, playing);
				std::vector<diff::Frame> want = lc.group == Group::WALK ? qa2_walk(lc.c.steps, *expected) : *expected;
				diff::Case compared = c;
				if (lc.until && *lc.until < compared.steps.size()) {
					compared.steps.resize(*lc.until);
					want.resize(*lc.until + 1);
				}
				diff::FrozenSide oracle{want};
				ScreenLeftOut checked{scene, want, lc, playing};
				expect(diff::report_named(compared, diff::run_named(compared, oracle, checked, kNamed)))
				    .to_equal(std::string{});
			}
		}
	});

	it("claims the status column for the same-moment path, and no main or audition pad", _ {
		const auto& scene = deluge::ui::scenes::arranger::arranger_scene();
		for (uint8_t y = 0; y < 8; ++y) {
			expect(scene.claims_live_pad(kStatus, y)).to_equal(true);
			expect(scene.claims_live_pad(kAudition, y)).to_equal(false);
			expect(scene.claims_live_pad(0, y)).to_equal(false);
			expect(scene.claims_live_pad(15, y)).to_equal(false);
		}
	});

	it("makes a held track's moves one undo step, and a second hold of it a step of its own", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		const deluge::project::TrackId held = ar::track(1);
		uint32_t at = diff::kFirstFrameMs;
		const auto hold_and_turn = [&](int8_t detents) {
			for (const diff::Step& step : Steps{}.down(kAudition, 1).turn(EncoderRole::Vertical, detents).s) {
				side.feed(step, ++at);
				(void)side.frame(at += 10);
			}
			// The rows scrolled with the track, so it is still under the finger: the pad let go is the one pressed
			for (const diff::Step& step : Steps{}.up(kAudition, 1).s) {
				side.feed(step, ++at);
				(void)side.frame(at += 10);
			}
		};
		hold_and_turn(2);
		const std::vector<uint32_t> first = track_ids();
		hold_and_turn(1);
		expect(std::to_underlying(ar::track(4))).to_equal(std::to_underlying(held)); // moved two places, then one
		expect(ar::undo_depth()).to_equal(2);
		pendingGlobalMIDICommand = GlobalMIDICommand::UNDO;
		playbackHandler.slowRoutine();
		(void)side.frame(at += 10);
		expect(ar::undo_depth()).to_equal(1);
		expect(track_ids()).to_equal(first);
	});

	it("closes a held track's moves when the view ends the hold, so its next hold is a step of its own", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		const auto feed = [&](const Steps& steps) {
			for (const diff::Step& step : steps.s) {
				side.feed(step, ++at);
				(void)side.frame(at += 10);
			}
		};
		feed(Steps{}.down(kAudition, 1).turn(EncoderRole::Vertical, 1));
		const std::vector<uint32_t> first = track_ids();
		// What leaving the view does to the hold, the view staying the root: the press it ended is let go after
		deluge::ui::scenes::arranger::arranger_scene().on_exit();
		feed(Steps{}.up(kAudition, 1).down(kAudition, 1).turn(EncoderRole::Vertical, 1).up(kAudition, 1));
		expect(ar::undo_depth()).to_equal(2);
		pendingGlobalMIDICommand = GlobalMIDICommand::UNDO;
		playbackHandler.slowRoutine();
		(void)side.frame(at += 10);
		expect(track_ids()).to_equal(first);
	});

	it("refuses a MIDI undo while an instance is held, and takes one once let go", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		for (const diff::Step& step : Steps{}.pad(6, 1).pad(3, 1).wait_down(6, 1, 600).s) {
			side.feed(step, ++at);
		}
		(void)side.frame(at += 600);
		const size_t made = ar::instances(1).size();
		const int32_t steps = ar::undo_depth();
		pendingGlobalMIDICommand = GlobalMIDICommand::UNDO;
		playbackHandler.slowRoutine();
		(void)side.frame(++at);
		expect(ar::instances(1).size()).to_equal(made);
		expect(ar::undo_depth()).to_equal(steps);
		side.feed(diff::Step::pad(6, 1, false), ++at);
		pendingGlobalMIDICommand = GlobalMIDICommand::UNDO;
		playbackHandler.slowRoutine();
		(void)side.frame(++at);
		expect(ar::undo_depth()).to_equal(steps - 1);
	});

	it("lands a status pad's mute at the press, before the shell ticks, and leaves a main pad's instance to the tick", _ {
		ar::Rig rig;
		ar::ShimSide scene{rig};
		scene.enter();
		(void)matrixDriver.padAction(kStatus, 1, 64);
		expect(currentSong->getOutputFromIndex(1)->mutedInArrangementMode).to_be_true("muted at the press");
		(void)matrixDriver.padAction(kStatus, 1, 0);
		(void)matrixDriver.padAction(5, 1, 64);
		expect(ar::instances(1).size()).to_equal(size_t{1});
		(void)arrangerView.timerCallback();
		expect(ar::instances(1).size()).to_equal(size_t{2});
		(void)matrixDriver.padAction(5, 1, 0);
		(void)arrangerView.timerCallback();
	});

	it("mutes, solos and arms on the tick legacy's view did while the arrangement plays, frame by frame", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		const std::vector<diff::Step> steps = Steps{}
		                                          .pad(kStatus, 1)
		                                          .hold(ButtonId::XEnc)
		                                          .pad(kStatus, 0)
		                                          .pad(kStatus, 2)
		                                          .release(ButtonId::XEnc)
		                                          .pad(kStatus, 0)
		                                          .down(kAudition, 3)
		                                          .pad(kStatus, 1)
		                                          .up(kAudition, 3)
		                                          .hold_for(ButtonId::Record, 600)
		                                          .pad(kStatus, 4)
		                                          .release(ButtonId::Record)
		                                          .pad(kStatus, 1)
		                                          .s;
		std::vector<std::string> seen;
		side.song = ar::SongKind::ARRANGED;
		side.playing = true;
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		for (const diff::Step& step : steps) {
			side.feed(step, ++at);
			seen.push_back("input: " + playback_state());
			for (int frame = 0; frame < 3; ++frame) {
				(void)side.frame(at += 10);
				seen.push_back("frame: " + playback_state());
			}
			at += step.wait_ms;
		}
		const std::vector<std::string> legacy = ar::frozen_fact_list("mute_solo_arm");
		expect(legacy.size()).to_equal(seen.size());
		expect(seen).to_equal(legacy);
		expect(legacy.front()).not_().to_equal(legacy.back());
	});

	it("leaves each transition out of the arranger and back as legacy's view left it, input by input and frame by "
	   "frame", _ {
		// Into each clip kind from a session clip's, an arrangement-only and an empty instance, entered scrolled and
		// zoomed; the session, the automation view's arranger context and the performance view and back; the session
		// with an instance held, in both layouts; an undo of a time edit, which slides the arrangement back.
		constexpr std::array kTransitions = std::to_array<std::string_view>({
		    "enter_synth",
		    "enter_kit",
		    "enter_midi",
		    "enter_cv",
		    "enter_audio",
		    "enter_white",
		    "enter_empty",
		    "enter_keyboard",
		    "enter_automation",
		    "enter_rows_scrolled",
		    "enter_zoomed_in",
		    "enter_audio_rows_scrolled",
		    "session_and_back",
		    "session_clip_held_to_arranger",
		    "clip_automation_and_back",
		    "keyboard_performance_and_back",
		    "session_with_clip_held",
		    "session_with_white_held",
		    "session_with_white_held_grid",
		    "session_with_empty_held",
		    "time_edit_undo",
		    "zoom_undo",
		});
		ar::Rig rig;
		ar::ShimSide side{rig};
		const std::vector<LedgerCase> every = cases();
		for (const std::string_view name : kTransitions) {
			const auto found = std::ranges::find(every, name, [](const LedgerCase& lc) { return std::string_view{lc.c.name}; });
			expect(found == every.end() ? std::string{name} + " is no case" : std::string{}).to_equal(std::string{});
			if (found == every.end()) {
				continue;
			}
			for (const bool playing : {false, true}) {
				std::vector<std::string> seen;
				configure(side, *found, playing);
				// The animation's set-up as a fresh start leaves it, not as the last run left it.
				g_set_up = {};
				side.enter();
				uint32_t at = diff::kFirstFrameMs;
				(void)side.frame(at);
				seen.push_back("start: " + transition_state());
				for (const diff::Step& step : found->c.steps) {
					side.feed(step, ++at);
					seen.push_back("input: " + transition_state());
					(void)side.frame(at += step.wait_ms);
					seen.push_back("frame: " + transition_state());
				}
				const std::vector<std::string> legacy =
				    ar::frozen_fact_list(std::format("transitions/{} ({})", name, playing ? "playing" : "stopped"));
				expect(legacy.empty() ? std::string{name} + " has no frozen states" : std::string{})
				    .to_equal(std::string{});
				expect(seen).to_equal(legacy);
			}
		}
	});

	it("ends a held track's audition when the view is left", _ {
		ar::Rig rig;
		ar::ShimSide scene{rig};
		scene.song = ar::SongKind::ARRANGED;
		scene.enter();
		(void)scene.frame(diff::kFirstFrameMs);
		// The kit's row: its audition drum's flag shows the note.
		scene.feed(diff::Step::pad(kAudition, 1, true), diff::kFirstFrameMs + 1);
		(void)scene.frame(diff::kFirstFrameMs + 2);
		const auto auditioning = [] {
			const auto* const kit = static_cast<const Kit*>(currentSong->getOutputFromIndex(1));
			bool any = false;
			for (int32_t i = 0; const Drum* drum = kit->drum_at(i); ++i) {
				any = any || drum->auditioned;
			}
			return std::format("{}", any);
		};
		expect("held: " + auditioning()).to_equal(std::string{"held: true"});
		// Left with the pad still down, as a song load or another root opened from outside the view leaves it.
		changeRootUI(&sessionView);
		ar::ShimSide::drain();
		expect("left: " + auditioning()).to_equal(std::string{"left: false"});
	});

	it("gives a new instance its clip from the last touched instance's own track after a track made below that track "
	   "takes its place",
	   _ {
		   ar::Rig rig;
		   ar::ShimSide scene{rig};
		   scene.song = ar::SongKind::ARRANGED;
		   scene.enter();
		   uint32_t at = diff::kFirstFrameMs;
		   (void)scene.frame(at);
		   Output* const kit = currentSong->getOutputFromIndex(1);
		   const auto row_of = [](Output* output) {
			   return static_cast<uint8_t>(currentSong->getOutputIndex(output)
			                               - currentSong->persistentView.arrangementYScroll);
		   };
		   const auto tap = [&](uint8_t x, uint8_t y, uint32_t hold_ms) {
			   scene.feed(diff::Step::pad(x, y, true), ++at);
			   (void)scene.frame(++at);
			   at += hold_ms;
			   scene.feed(diff::Step::pad(x, y, false), ++at);
			   (void)scene.frame(++at);
		   };
		   // The kit's empty time at square 8, where the synth holds an arrangement-only instance, held past a tap:
		   // the kit's new instance there, with its own clip, is the last touched.
		   tap(8, row_of(kit), 600);
		   // A track made at the first place: the synth now holds the place the kit held.
		   scene.feed(diff::Step::turn(EncoderRole::Vertical, -1), ++at);
		   (void)scene.frame(++at);
		   tap(kAudition, 0, 400);
		   ar::settle_loads();
		   (void)scene.frame(++at);
		   expect(currentSong->getOutputIndex(kit)).to_equal(2);
		   // The kit's empty time at square 10: its clip comes from the kit's touched instance, not from the synth's
		   // arrangement-only one (which would leave it empty, given an arrangement-only clip of its own).
		   tap(10, row_of(kit), 0);
		   const std::string tracks = ar::model_digest();
		   const size_t from = tracks.find("[2 t2 ");
		   const std::string kit_entry = tracks.substr(from, tracks.find(']', from) - from);
		   expect(kit_entry.find("@3840+384c3s") != std::string::npos ? std::string{}
		                                                               : kit_entry)
		       .to_equal(std::string{});
	   });

	it("moves a held track as many places as a vertical turn's detents, under the finger: SELECT, a type button, "
	   "its status pad and its pad's release act on it, and the track it passed is left alone",
	   _ {
		   enum class Then : uint8_t { RELEASE, SELECT, TYPE };
		   for (const Then then : {Then::RELEASE, Then::SELECT, Then::TYPE}) {
			   ar::Rig rig;
			   ar::ShimSide scene{rig};
			   scene.song = ar::SongKind::ARRANGED;
			   scene.enter();
			   uint32_t at = diff::kFirstFrameMs;
			   (void)scene.frame(at);
			   const auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
			   auto* const midi = static_cast<NonAudioInstrument*>(currentSong->getOutputFromIndex(2));
			   auto* const cv = static_cast<NonAudioInstrument*>(currentSong->getOutputFromIndex(3));
			   auto* const audio = static_cast<AudioOutput*>(currentSong->getOutputFromIndex(4));
			   const deluge::project::TrackId midi_id{*midi->id()};
			   const int32_t cv_channel = cv->getChannel();
			   const auto audio_input = audio->inputChannel;
			   // The tracks the MIDI track passes, the CV and the audio track: neither auditioned, nor changed.
			   const auto passed = [&] {
				   return std::format("cv {} ch {}, audio input {}", cv->isAnyAuditioningHappening(),
				                      cv->getChannel() == cv_channel, audio->inputChannel == audio_input);
			   };
			   const std::string untouched = "cv false ch true, audio input true";
			   const int32_t channel = midi->getChannel();
			   const auto screen_text = [] {
				   const deluge::ui::views::oled::SessionMain screen =
				       deluge::ui::scenes::arranger::arranger_scene().present_oled();
				   const auto* const names = std::get_if<deluge::ui::views::oled::ClipNameScreen>(&screen);
				   return names == nullptr ? std::string{"not the names"}
				                           : std::format("{} / {} / {}", names->type_text, names->name, names->info);
			   };
			   const auto hold = [&] {
				   const auto& held = arranger.held_track();
				   if (!held) {
					   return std::string{"none"};
				   }
				   const std::optional<uint8_t> row = held->y;
				   return std::format("{} row {}", held->track == midi_id ? "midi" : "other", row ? int{*row} : -1);
			   };
			   scene.feed(diff::Step::pad(kAudition, 2, true), ++at);
			   (void)scene.frame(++at);
			   // Two detents: the MIDI track moves two places, past the CV and the audio track, and the rows scroll
			   // two, so it stays on the pressed row, the audio track on the row below.
			   scene.feed(diff::Step::turn(EncoderRole::Vertical, 2), ++at);
			   (void)scene.frame(++at);
			   const int32_t scroll = currentSong->persistentView.arrangementYScroll;
			   expect(std::format("{}; midi at {} on row {}, audio on row {}", hold(), currentSong->getOutputIndex(midi),
			                      currentSong->getOutputIndex(midi) - scroll, currentSong->getOutputIndex(audio) - scroll))
			       .to_equal(std::string{"midi row 2; midi at 4 on row 2, audio on row 1"});
			   expect(passed()).to_equal(untouched);
			   switch (then) {
			   case Then::RELEASE: {
				   expect(midi->isAnyAuditioningHappening()).to_equal(true);
				   // The held row's own status pad does nothing; the row below's mutes the audio track there.
				   for (const uint8_t y : {uint8_t{2}, uint8_t{1}}) {
					   scene.feed(diff::Step::pad(kStatus, y, true), ++at);
					   scene.feed(diff::Step::pad(kStatus, y, false), ++at);
					   (void)scene.frame(++at);
				   }
				   expect(std::format("midi {} audio {}", midi->mutedInArrangementMode, audio->mutedInArrangementMode))
				       .to_equal(std::string{"midi false audio true"});
				   break;
			   }
			   case Then::SELECT:
				   scene.feed(diff::Step::turn(EncoderRole::Select, 1), ++at);
				   (void)scene.frame(++at);
				   expect(midi->getChannel()).not_().to_equal(channel);
				   expect(passed()).to_equal(untouched);
				   // The held MIDI track's names with its new channel, the second: the screen walk 8's frames 194-196
				   // leave out, where SELECT steps the held MIDI track's channel.
				   expect(screen_text()).to_equal(std::string{"MIDI / 2 / "});
				   break;
			   case Then::TYPE:
				   scene.feed(diff::Step::press(ButtonId::Cv, true), ++at);
				   scene.feed(diff::Step::press(ButtonId::Cv, false), ++at);
				   (void)scene.frame(++at);
				   expect(std::format("{} at 4", static_cast<int>(currentSong->getOutputFromIndex(4)->type)))
				       .to_equal(std::format("{} at 4", static_cast<int>(OutputType::CV)));
				   break;
			   }
			   // The audio track the MIDI track passed: still audio, still at the place below it.
			   expect(std::format("{} {}", static_cast<int>(audio->type), currentSong->getOutputIndex(audio)))
			       .to_equal(std::format("{} 3", static_cast<int>(OutputType::AUDIO)));
			   scene.feed(diff::Step::pad(kAudition, 2, false), ++at);
			   (void)scene.frame(++at);
			   expect(arranger.held_track().has_value()).to_equal(false);
			   if (then != Then::TYPE) {
				   expect(midi->isAnyAuditioningHappening()).to_equal(false);
			   }
			   expect(passed()).to_equal(untouched);
		   }
	   });

	it("keeps a converted track's place and row, so a vertical turn after the conversion moves the audio track under "
	   "the finger",
	   _ {
		   ar::Rig rig;
		   ar::ShimSide scene{rig};
		   scene.song = ar::SongKind::ARRANGED;
		   scene.enter();
		   uint32_t at = diff::kFirstFrameMs;
		   (void)scene.frame(at);
		   const auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		   // The CV track, with its empty session clip, held on row 3 and converted.
		   scene.feed(diff::Step::pad(kAudition, 3, true), ++at);
		   (void)scene.frame(++at);
		   scene.feed(diff::Step::press(ButtonId::SelectEnc, true), ++at);
		   scene.feed(diff::Step::press(ButtonId::SelectEnc, false), ++at);
		   (void)scene.frame(++at);
		   Output* const audio = currentSong->getOutputFromIndex(3);
		   const auto where = [&] {
			   const int32_t place = currentSong->getOutputIndex(audio);
			   const auto& held = arranger.held_track();
			   const bool on_it = held && held->track == deluge::project::TrackId{*audio->id()};
			   return std::format("{} at {} on row {}, held {} row {}", static_cast<int>(audio->type), place,
			                      place - currentSong->persistentView.arrangementYScroll, on_it,
			                      held ? int{held->y} : -1);
		   };
		   const int kAudio = static_cast<int>(OutputType::AUDIO);
		   expect(where()).to_equal(std::format("{} at 3 on row 3, held true row 3", kAudio));
		   // One detent: the audio track moves a place, the rows scroll one, and it stays on the held row.
		   scene.feed(diff::Step::turn(EncoderRole::Vertical, 1), ++at);
		   (void)scene.frame(++at);
		   expect(where()).to_equal(std::format("{} at 4 on row 3, held true row 3", kAudio));
		   scene.feed(diff::Step::pad(kAudition, 3, false), ++at);
		   (void)scene.frame(++at);
		   expect(arranger.held_track().has_value()).to_equal(false);
	   });

	it("carries a track held under the performance view into the arranger, its pad's release there ending it", _ {
		ar::Rig rig;
		ar::ShimSide scene{rig};
		scene.song = ar::SongKind::ARRANGED;
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)scene.frame(at);
		const auto auditioning = [] {
			const auto* const kit = static_cast<const Kit*>(currentSong->getOutputFromIndex(1));
			bool any = false;
			for (int32_t i = 0; const Drum* drum = kit->drum_at(i); ++i) {
				any = any || drum->auditioned;
			}
			return std::format("{}", any);
		};
		const auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		// KEYBOARD to the performance view, the kit's audition pad held there, KEYBOARD back: main's mode stays the
		// audition's.
		scene.feed(diff::Step::press(ButtonId::Keyboard, true), ++at);
		scene.feed(diff::Step::press(ButtonId::Keyboard, false), ++at);
		(void)scene.frame(at += 300);
		expect(static_cast<int>(getRootUI()->getUIType())).to_equal(static_cast<int>(UIType::PERFORMANCE));
		scene.feed(diff::Step::pad(kAudition, 1, true), ++at);
		(void)scene.frame(++at);
		expect("held: " + auditioning()).to_equal(std::string{"held: true"});
		scene.feed(diff::Step::press(ButtonId::Keyboard, true), ++at);
		scene.feed(diff::Step::press(ButtonId::Keyboard, false), ++at);
		const diff::Frame back = scene.frame(at += 300);
		expect(static_cast<int>(getRootUI()->getUIType())).to_equal(static_cast<int>(UIType::ARRANGER));
		expect("back: " + auditioning()).to_equal(std::string{"back: true"});
		expect(arranger.held_track().has_value()).to_equal(true);
		// The view's focus puts the knobs on the song under a track's audition, as main's arranger does.
		expect(std::holds_alternative<deluge::ui::controls::SongFocus>(deluge::gui::shell_host::knob_focus().owner))
		    .to_be_true("the knobs on the song under the carried hold");
		// Back on the arranger, the hold's screen as legacy's arranger drew it for that hold: the kit's names, and its
		// row's sidebar (status and audition pads).
		const std::optional<std::vector<diff::Frame>> oracle = frozen("audition_1_(stopped)");
		expect(oracle.has_value()).to_equal(true);
		if (oracle) {
			expect(oracle->size()).to_be_greater_than(size_t{1});
		}
		if (oracle && oracle->size() > 1) {
			const diff::Frame& held = (*oracle)[1];
			expect(back.oled).to_equal(held.oled);
			for (const size_t x : {size_t{16}, size_t{17}}) {
				const auto hex = [x](const diff::Frame& f) {
					const diff::Frame::Rgb& c = f.pads[1][x];
					return std::format("{}: {:02x}{:02x}{:02x}", x, c.r, c.g, c.b);
				};
				expect(hex(back)).to_equal(hex(held));
			}
		}
		// The release under the arranger ends it.
		scene.feed(diff::Step::pad(kAudition, 1, false), ++at);
		(void)scene.frame(++at);
		expect("released: " + auditioning()).to_equal(std::string{"released: false"});
		expect(arranger.held_track().has_value()).to_equal(false);
	});

	it("ends a track held under the performance view when another root opens from outside the view", _ {
		ar::Rig rig;
		ar::ShimSide scene{rig};
		scene.song = ar::SongKind::ARRANGED;
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)scene.frame(at);
		const auto auditioning = [] {
			const auto* const kit = static_cast<const Kit*>(currentSong->getOutputFromIndex(1));
			bool any = false;
			for (int32_t i = 0; const Drum* drum = kit->drum_at(i); ++i) {
				any = any || drum->auditioned;
			}
			return std::format("{}", any);
		};
		const auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		scene.feed(diff::Step::press(ButtonId::Keyboard, true), ++at);
		scene.feed(diff::Step::press(ButtonId::Keyboard, false), ++at);
		(void)scene.frame(at += 300);
		expect(static_cast<int>(getRootUI()->getUIType())).to_equal(static_cast<int>(UIType::PERFORMANCE));
		scene.feed(diff::Step::pad(kAudition, 1, true), ++at);
		(void)scene.frame(++at);
		expect("held: " + auditioning()).to_equal(std::string{"held: true"});
		// Not the view's LEAVE (a song load, say): nothing carries the hold, so the view's exit ends it.
		changeRootUI(&sessionView);
		ar::ShimSide::drain();
		expect("left: " + auditioning()).to_equal(std::string{"left: false"});
		expect(arranger.held_track().has_value()).to_equal(false);
	});

	it("lands a track made from an empty row's audition pad with no hold once its pad was let go under the song's "
	   "menu, the track landing under the menu or after it closed", _ {
		for (const bool lands_under_menu : {true, false}) {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.song = ar::SongKind::ARRANGED;
			side.enter();
			uint32_t at = diff::kFirstFrameMs;
			(void)side.frame(at);
			const auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
			const int32_t tracks = currentSong->getNumOutputs();
			const auto row = static_cast<uint8_t>(tracks - currentSong->persistentView.arrangementYScroll);
			side.feed(diff::Step::pad(kAudition, row, true), ++at);
			// SELECT while the track acquires its preset: nothing is held yet, so the song's menu opens.
			side.feed(diff::Step::press(ButtonId::SelectEnc, true), ++at);
			side.feed(diff::Step::press(ButtonId::SelectEnc, false), ++at);
			(void)side.frame(++at);
			expect(getCurrentUI()).not_().to_equal(static_cast<UI*>(getRootUI()));
			side.feed(diff::Step::pad(kAudition, row, false), ++at);
			if (!lands_under_menu) {
				side.feed(diff::Step::press(ButtonId::Back, true), ++at);
				side.feed(diff::Step::press(ButtonId::Back, false), ++at);
				(void)side.frame(++at);
			}
			ar::settle_loads();
			(void)side.frame(++at);
			if (lands_under_menu) {
				side.feed(diff::Step::press(ButtonId::Back, true), ++at);
				side.feed(diff::Step::press(ButtonId::Back, false), ++at);
				(void)side.frame(++at);
			}
			expect(getCurrentUI()).to_equal(static_cast<UI*>(getRootUI()));
			expect(currentSong->getNumOutputs()).to_equal(tracks + 1);
			expect(std::format("held {} mode {}", arranger.held_track().has_value(), static_cast<int>(currentUIMode)))
			    .to_equal(std::format("held false mode {}", static_cast<int>(UI_MODE_NONE)));
		}
	});

	it("begins no hold on a track that lands after a new track's landing was read with the rows, its pad still down", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.song = ar::SongKind::ARRANGED;
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)side.frame(at);
		const auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		const int32_t tracks = currentSong->getNumOutputs();
		const auto row = static_cast<uint8_t>(tracks - currentSong->persistentView.arrangementYScroll);
		side.feed(diff::Step::pad(kAudition, row, true), ++at);
		// The track lands and the rows are read again from outside the scene (an undo's, a linear take's) before the
		// scene hears of the change: the landing is over, unheld.
		ar::settle_loads();
		arrangerRefreshRows(false);
		(void)side.frame(++at);
		expect(currentSong->getNumOutputs()).to_equal(tracks + 1);
		const bool held_after_refresh = arranger.held_track().has_value();
		// Another track, made by no pad, lands while that pad is still down.
		(void)deluge::gui::shell_host::track_edits().create_track(currentSong->getNumOutputs());
		ar::settle_loads();
		(void)side.frame(++at);
		expect(currentSong->getNumOutputs()).to_equal(tracks + 2);
		expect(std::format("held {} then {}", held_after_refresh, arranger.held_track().has_value()))
		    .to_equal(std::string{"held false then false"});
		side.feed(diff::Step::pad(kAudition, row, false), ++at);
		(void)side.frame(++at);
	});

	it("lands a track made from an empty row's audition pad under the automation view's arranger context: held, its "
	   "names shown, while its pad is down, and not held once let go before it landed", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.song = ar::SongKind::ARRANGED;
		side.settle = true;
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)side.frame(at);
		const auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		for (const bool let_go_first : {false, true}) {
			side.feed(diff::Step::press(ButtonId::Clip, true), ++at);
			side.feed(diff::Step::press(ButtonId::Clip, false), ++at);
			expect(static_cast<int>(getRootUI()->getUIType())).to_equal(static_cast<int>(UIType::AUTOMATION));
			expect(automation_on_arranger_view()).to_be_true("the arranger context");
			const int32_t tracks = currentSong->getNumOutputs();
			const auto screen = [] {
				doAnyPendingOLEDRendering();
				const auto bytes = deluge::hid::display::OLED::main.bytes();
				return std::vector<uint8_t>(bytes.begin(), bytes.end());
			};
			const std::vector<uint8_t> before = screen();
			// The row past the last track: a new track at the song's end.
			const auto row = static_cast<uint8_t>(tracks - currentSong->persistentView.arrangementYScroll);
			(void)matrixDriver.padAction(kAudition, row, 64); // the automation view hands it to the arranger
			if (let_go_first) {
				(void)matrixDriver.padAction(kAudition, row, 0);
			}
			expect(arranger.held_track().has_value()).to_be_false("nothing held before it lands");
			ar::settle_loads();
			expect(currentSong->getNumOutputs()).to_equal(tracks + 1);
			const std::string held = arranger.held_track() ? std::format("held t{}", std::to_underlying(arranger.held_track()->track))
			                                               : std::string{"not held"};
			expect(held).to_equal(let_go_first ? std::string{"not held"}
			                                   : std::format("held t{}", std::to_underlying(ar::track(tracks))));
			expect(static_cast<int>(currentUIMode))
			    .to_equal(static_cast<int>(let_go_first ? UI_MODE_NONE : UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION));
			(void)side.frame(++at); // the held track's names, drawn at the shell's tick
			expect(screen() != before).to_equal(!let_go_first);
			if (!let_go_first) {
				(void)matrixDriver.padAction(kAudition, row, 0);
				expect(arranger.held_track().has_value()).to_be_false("let go");
				expect(static_cast<int>(currentUIMode)).to_equal(static_cast<int>(UI_MODE_NONE));
				// The automation view draws its own screen again on the shell's next frame.
				(void)side.frame(++at);
				expect(screen()).to_equal(before);
			}
			side.feed(diff::Step::press(ButtonId::Session, true), ++at);
			side.feed(diff::Step::press(ButtonId::Session, false), ++at);
			ar::ShimSide::back_to_arranger(arrangerView);
		}
	});

	// A press the arranger took on an empty row ended under the arranger: the automation view's next open does not take
	// that row's release as its own, so the audition the row's track now gets from the view is let go with it.
	it("drops a row press the arranger took under the automation view and ended elsewhere, as the view opens", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.song = ar::SongKind::ARRANGED;
		side.settle = true;
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)side.frame(at);
		const auto tap = [&](ButtonId b) {
			side.feed(diff::Step::press(b, true), ++at);
			side.feed(diff::Step::press(b, false), ++at);
		};
		tap(ButtonId::Clip);
		expect(automation_on_arranger_view()).to_be_true("the arranger context");
		const auto row = static_cast<uint8_t>(currentSong->getNumOutputs() - currentSong->persistentView.arrangementYScroll);
		(void)matrixDriver.padAction(kAudition, row, 64); // the automation view hands it to the arranger
		ar::settle_loads();
		expect(static_cast<int>(currentUIMode)).to_equal(static_cast<int>(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION),
		                                                 "the arranger holds the track it made");
		// The hold ends as the view is left with the pad down: the release lands under the arranger.
		currentUIMode = UI_MODE_NONE;
		tap(ButtonId::Session);
		ar::ShimSide::back_to_arranger(arrangerView);
		(void)matrixDriver.padAction(kAudition, row, 0);
		tap(ButtonId::Clip);
		expect(automation_on_arranger_view()).to_be_true("the view again");
		// The row is a track's now: its press is the view's own audition, and its release must reach the view, which
		// then lets the view be left.
		(void)matrixDriver.padAction(kAudition, row, 64);
		(void)matrixDriver.padAction(kAudition, row, 0);
		tap(ButtonId::Session);
		expect(static_cast<int>(getRootUI()->getUIType())).not_().to_equal(static_cast<int>(UIType::AUTOMATION));
	});

	it("learns a track's input from a note while LEARN and its audition pad are held, the note reaching the learn "
	   "through the root view", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.song = ar::SongKind::ARRANGED;
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)side.frame(at);
		const auto learned = [] { return deluge::gui::shell_host::arrangement_rows().tracks()[0].input_learned; };
		expect(learned()).to_be_false("nothing learned yet");
		side.feed(diff::Step::press(ButtonId::Learn, true), ++at);
		side.feed(diff::Step::pad(kAudition, 0, true), ++at);
		(void)side.frame(at += 100);
		expect(arrangerView.noteOnReceivedForMidiLearn(deluge::test::group_of(deluge::ui::test::learn_cable()), 1, 60, 100)).to_be_true("the learn took it");
		expect(learned()).to_be_true("the synth's input learned");
		side.feed(diff::Step::pad(kAudition, 0, false), ++at);
		side.feed(diff::Step::press(ButtonId::Learn, false), ++at);
		(void)side.frame(at += 100);
	});

	it("draws the render a UI's closing brings after a track changed under that UI", _ {
		ar::Rig rig;
		ar::ShimSide scene{rig};
		scene.song = ar::SongKind::ARRANGED;
		scene.enter();
		(void)scene.frame(diff::kFirstFrameMs);
		auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		(void)arranger.take_song_screen_rendered();
		// A track changed while a UI is open over the view (the MIDI track converted to audio): the scene redraws for
		// it, asking for a render of its own, which the UI over it takes.
		expect(deluge::gui::shell_host::track_edits().convert_track_to_audio(ar::track(2)).has_value()).to_be_true();
		arranger.on_model_changed({});
		// The UI closes: the view's input is back, and the render its closing brings is the root's own.
		arranger.on_resume();
		(void)arranger.whole_screen_rendered();
		expect(arranger.take_song_screen_rendered()).to_be_true();
	});

	it("shows a running stem export's progress as legacy's view showed it", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.song = ar::SongKind::ARRANGED;
		side.playing = false;
		side.enter();
		const std::string resting = side.frame(diff::kFirstFrameMs + 1).oled;
		// The export's flag alone: its render is an app-loop job nothing here runs.
		stemExport.processStarted = true;
		renderUIsForOled(); // as the export's start asks, drawn by the graphics routine
		doAnyPendingOLEDRendering();
		const std::string exporting = side.frame(diff::kFirstFrameMs + 2).oled;
		const auto shown = deluge::ui::scenes::arranger::arranger_scene().present_oled();
		expect(std::holds_alternative<deluge::ui::views::oled::SessionNotice>(shown)).to_equal(true);
		stemExport.processStarted = false;
		renderUIsForOled();
		doAnyPendingOLEDRendering();
		expect(ar::fact_hex(exporting)).to_equal(ar::frozen_fact("stem_export/exporting"));
		expect(exporting).not_().to_equal(resting);
	});

	it("shows a running stem export's progress ahead of a held track's names, as legacy's view did", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.song = ar::SongKind::ARRANGED;
		side.playing = false;
		side.enter();
		side.feed(diff::Step::pad(kAudition, 1, true), diff::kFirstFrameMs + 1);
		const std::string names = side.frame(diff::kFirstFrameMs + 2).oled;
		stemExport.processStarted = true;
		renderUIsForOled();
		doAnyPendingOLEDRendering();
		const std::string exporting = side.frame(diff::kFirstFrameMs + 3).oled;
		const auto shown = deluge::ui::scenes::arranger::arranger_scene().present_oled();
		expect(std::holds_alternative<deluge::ui::views::oled::SessionNotice>(shown)).to_equal(true);
		stemExport.processStarted = false;
		side.feed(diff::Step::pad(kAudition, 1, false), diff::kFirstFrameMs + 4);
		renderUIsForOled();
		doAnyPendingOLEDRendering();
		expect(ar::fact_hex(names)).to_equal(ar::frozen_fact("stem_export_names/names"));
		expect(ar::fact_hex(exporting)).to_equal(ar::frozen_fact("stem_export_names/exporting"));
		expect(exporting).not_().to_equal(names);
	});

	it("draws main's resting screen and a held track's names as the frozen frames show them, from the same facts at "
	   "48 and 64 rows", _ {
		using deluge::ui::test::Rig48;
		using deluge::ui::test::Rig64;
		namespace oled = deluge::ui::views::oled;
		auto& scene = deluge::ui::scenes::arranger::arranger_scene();
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		const auto draw = [](auto& r, const oled::SessionMain& facts) {
			deluge::ui::widgets::core::ScrollText name{};
			deluge::ui::widgets::core::ScrollText info{};
			oled::session_main(r.frame, facts, name, info);
			return r.pbm();
		};

		const std::optional<std::vector<diff::Frame>> resting = frozen(run_name("oled_resting", false));
		expect(resting.has_value()).to_be_true("oled_resting is frozen");
		const oled::SessionMain rest = scene.present_oled();
		const deluge::ui::scenes::bind::SessionScreen screen =
		    deluge::gui::shell_host::host_ports().session->screen();
		expect(std::holds_alternative<oled::SessionResting>(rest)).to_be_true("resting");
		if (resting && std::holds_alternative<oled::SessionResting>(rest)) {
			Rig48 r48;
			expect(draw(r48, rest)).to_equal((*resting)[0].oled);
			const auto& facts = std::get<oled::SessionResting>(rest);
			expect(std::string{facts.tempo}).to_equal(screen.tempo);
			expect(std::string{facts.song_name}).to_equal(screen.song_name);
			expect(std::string{facts.root_and_scale}).to_equal(screen.root_and_scale);
			Rig64 scene64;
			Rig64 facts64;
			expect(draw(scene64, rest))
			    .to_equal(draw(facts64, oled::SessionResting{.tempo = screen.tempo,
			                                                  .song_name = screen.song_name,
			                                                  .root_and_scale = screen.root_and_scale}));
		}

		const std::optional<std::vector<diff::Frame>> held = frozen(run_name("oled_track_held", false));
		expect(held.has_value()).to_be_true("oled_track_held is frozen");
		side.feed(diff::Step::pad(kAudition, 1, true), diff::kFirstFrameMs + 1);
		const oled::SessionMain names = scene.present_oled();
		expect(std::holds_alternative<oled::ClipNameScreen>(names)).to_be_true("the held track's names");
		if (held && std::holds_alternative<oled::ClipNameScreen>(names)) {
			Rig48 r48;
			expect(draw(r48, names)).to_equal((*held)[1].oled);
			const auto& facts = std::get<oled::ClipNameScreen>(names);
			expect(std::string{facts.type_text}).to_equal(std::string{"Kit"});
			expect(std::string{facts.name}).to_equal(std::string{ar::kTrackNames[1]});
			expect(std::string{facts.info}).to_equal(std::string{});
			Rig64 scene64;
			Rig64 facts64;
			expect(draw(scene64, names))
			    .to_equal(draw(facts64, oled::ClipNameScreen{.type_text = "Kit", .name = ar::kTrackNames[1]}));
		}
		side.feed(diff::Step::pad(kAudition, 1, false), diff::kFirstFrameMs + 2);
	});
});
// clang-format on

DELUGE_SPEC(arranger_differential_spec, arranger_differential)
