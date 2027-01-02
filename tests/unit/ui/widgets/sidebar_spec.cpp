#include "support/frames.h"

#include "support/printers/color_printer.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.response;
import deluge.ui.widgets.grid.sidebar;

using deluge::ui::gfx::Color;

using namespace deluge::ui;
using namespace deluge::ui::widgets::grid;
using deluge::ui::gfx::grid::Rect;
namespace uitest = deluge::ui::test;
namespace palette = deluge::ui::gfx::colors;

// `status_pad` / `audition_pad` / `sidebar_columns`. The first two are ports of
// `View::getClipMuteSquareColour` and `InstrumentClipView::drawAuditionSquare`, so both tables
// below have one row per branch of the legacy routine, in source order, each row's name carrying
// the legacy line it stands for.

namespace {
/// Ten mutually distinguishable colours in place of the five colour menus and the five palette
/// entries, so a wrong branch cannot accidentally produce the right colour.
constexpr StatusColours kC{
    .active = Color{100, 0, 0},
    .stopped = Color{0, 100, 0},
    .solo = Color{0, 0, 100},
    .fill = Color{100, 100, 0},
    .once = Color{100, 0, 100},
    .midi_command = Color{0, 100, 100},
    .magenta = Color{200, 0, 200},
    .magenta_dull = Color{60, 15, 60},
    .red = Color{200, 0, 0},
    .red_dull = Color{60, 15, 15},
};
constexpr Color kBlack{0, 0, 0};
constexpr Color kRow{200, 100, 50};

std::string tag(const char* name, Color c) {
	return std::string(name) + " -> " + std::to_string(c.r) + "," + std::to_string(c.g) + "," + std::to_string(c.b);
}

struct StatusCase {
	const char* name;
	StatusPad pad;
	Color want;
};

struct AuditionCase {
	const char* name;
	AuditionPad pad;
	Color want;
};
} // namespace

// clang-format off
describe sidebar("ui::widgets::grid sidebar", $ {
	it("ports every branch of View::getClipMuteSquareColour", _ {
		const StatusCase cases[] = {
		    // record arming, armed, blinking, can begin linear recording.
		    {"2607 bright red", {.armed_for_recording = true, .wants_linear_record = true,
		                         .viewing_record_arming = true, .blink_on = true}, kC.red},
		    // ditto, an audio clip whose overdubs clone the output.
		    {"2605 bright magenta", {.armed_for_recording = true, .wants_linear_record = true, .overdub_clone = true,
		                             .viewing_record_arming = true, .blink_on = true}, kC.magenta},
		    // armed, but cannot actually begin linear recording.
		    {"2613 dull red", {.armed_for_recording = true, .viewing_record_arming = true, .blink_on = true},
		     kC.red_dull},
		    // the same, purple.
		    {"2611 dull magenta", {.armed_for_recording = true, .overdub_clone = true,
		                           .viewing_record_arming = true, .blink_on = true}, kC.magenta_dull},
		    // the off half of the blink.
		    {"2615 blink off", {.armed_for_recording = true, .wants_linear_record = true,
		                        .viewing_record_arming = true, .blink_on = false}, kBlack},
		    // the branch needs BOTH the mode and the clip's own record arming.
		    {"2598 arming mode, clip not armed", {.active = true, .viewing_record_arming = true, .blink_on = true},
		     kC.active},
		    // MIDI learn flash, clip has a mute command.
		    {"2620 midi command", {.active = true, .midi_flash_on = true, .has_midi_command = true}, kC.midi_command},
		    // allowMIDIFlash false: the caller (e.g. the arranger) suppresses the flash.
		    {"2619 flash not allowed", {.active = true, .midi_flash_on = true, .allow_midi_flash = false,
		                                .has_midi_command = true}, kC.active},
		    // arm flash, clip armed: black, and it beats solo and the active colour.
		    {"2624 arm flash", {.active = true, .soloing_or_armed_solo = true, .armed = true, .arm_flash_on = true},
		     kBlack},
		    {"2623 arm flash but not armed", {.active = true, .arm_flash_on = true}, kC.active},
		    // soloed or armed to solo.
		    {"2629 solo", {.soloing_or_armed_solo = true}, kC.solo},
		    // the dull() is nested inside the not-soloing arm, so a soloed clip is never dulled.
		    {"2629 solo is not dulled", {.soloing_or_armed_solo = true, .any_soloing = true}, kC.solo},
		    // stopped, by launch style.
		    {"2637 stopped fill", {.launch = LaunchStyle::Fill}, kC.fill},
		    {"2640 stopped once", {.launch = LaunchStyle::Once}, kC.once},
		    {"2644 stopped default", {.launch = LaunchStyle::Default}, kC.stopped},
		    // active.
		    {"2649 active", {.active = true}, kC.active},
		    // something in the song is soloing: dull whatever the arm above chose.
		    {"2653 active dulled", {.active = true, .any_soloing = true}, kC.active.dull()},
		    {"2653 stopped dulled", {.any_soloing = true}, kC.stopped.dull()},
		    // this clip's mute command is the one being learned: half brightness.
		    {"2659 learned dim", {.active = true, .midi_flash_on = true, .midi_learn_selected = true},
		     kC.active.dim()},
		    // the dim applies to black too, and is not gated on allowMIDIFlash.
		    {"2659 dim over arm flash", {.armed = true, .arm_flash_on = true, .midi_flash_on = true,
		                                 .allow_midi_flash = false, .midi_learn_selected = true}, kBlack.dim()},
		    // record arming wins over the MIDI flash.
		    {"2598 beats 2619", {.armed_for_recording = true, .wants_linear_record = true, .midi_flash_on = true,
		                         .viewing_record_arming = true, .blink_on = true, .has_midi_command = true}, kC.red},
		};
		for (const StatusCase& c : cases) {
			expect(tag(c.name, status_colour(c.pad, kC))).to_equal(tag(c.name, c.want));
		}
	});
	it("takes the shipped colour menus' defaults when the caller has no settings", _ {
		// The shipped colour menus' defaults, through menu_item::Colour::getRGB().
		expect(kDefaultStatusColours.active).to_equal(palette::enabled);
		expect(kDefaultStatusColours.stopped).to_equal(palette::red);
		expect(kDefaultStatusColours.solo).to_equal(palette::blue);
		expect(kDefaultStatusColours.fill).to_equal(palette::amber);
		expect(kDefaultStatusColours.once).to_equal(palette::magenta);
		expect(kDefaultStatusColours.midi_command).to_equal(palette::midi_command);
		expect(kDefaultStatusColours.red_dull).to_equal(palette::red_dull);
		expect(kDefaultStatusColours.magenta_dull).to_equal(palette::magenta_dull);
		expect(status_colour(StatusPad{.active = true}, kDefaultStatusColours)).to_equal(palette::enabled);
	});
	it("ports every branch of InstrumentClipView::drawAuditionSquare", _ {
		// Legacy's arithmetic, transcribed here rather than borrowed from the port.
		Color drum = kRow;
		Color base = kRow; // Color::operator[] is non-const, so the source needs a mutable copy too
		const int32_t total = int32_t(uint16_t(kRow.r) + kRow.g + kRow.b);
		for (size_t i = 0; i < 3; i++) {
			drum[i] = Color::channel_type((int32_t(base[i]) * (8421504 - 6500000) + (total * (6500000 >> 5))) >> 23);
		}
		const Color boosted = kRow.transform([](Color::channel_type ch) {
			return std::clamp<uint32_t>(uint32_t(ch) + 30, 0, Color::kChannelMax);
		});

		const AuditionCase cases[] = {
		    // MIDI learn flash and a command already assigned.
		    {"6021 midi command", {.row_colour = kRow, .midi_flash_on = true, .midi_assigned = true},
		     palette::midi_command},
		    // unassigned but held down for learning.
		    {"6035 holding for learn", {.row_colour = kRow, .midi_flash_on = true, .holding_for_learn = true},
		     kRow.dim()},
		    // flashing, unassigned, not held: draw normally (here: the root note).
		    {"6038 falls through to normal", {.row_colour = kRow, .midi_flash_on = true, .root_note = true}, kRow},
		    // in the note editor, this row flashing.
		    {"6046 note row flash", {.row_colour = kRow, .note_row_flash = true, .in_note_editor = true},
		     kRow.for_blur()},
		    // in the note editor, not flashing: draw normally, NOT the pressed colour.
		    {"6049 note editor beats pressed", {.row_colour = kRow, .pressed = true, .in_note_editor = true}, kBlack},
		    // audition pad pressed.
		    {"6056 pressed", {.row_colour = kRow, .pressed = true}, kRow},
		    // the pressed case jumps into the not-kit arm, so the range boost
		    // applies to it, on a kit as much as anywhere.
		    {"6057 pressed, in range", {.row_colour = kRow, .pressed = true, .selecting_ranges = true,
		                                .within_range = true}, boosted},
		    {"6057 pressed on a kit, in range", {.row_colour = kRow, .pressed = true, .kit = true,
		                                         .selecting_ranges = true, .within_range = true}, boosted},
		    {"6120 out of range is not boosted", {.row_colour = kRow, .pressed = true, .selecting_ranges = true},
		     kRow},
		    // kit, affect entire, not in the clip view: the selected drum is hidden.
		    {"6072 affect entire", {.row_colour = kRow, .selected_drum = true, .kit = true,
		                            .affect_entire_hidden = true}, kBlack},
		    // kit, this row's drum is the selected one.
		    {"6085 selected drum", {.row_colour = kRow, .selected_drum = true, .kit = true}, drum},
		    // kit, any other row.
		    {"6130 kit, not selected", {.row_colour = kRow, .kit = true}, kBlack},
		    // not kit, scale-mode button held, the default root note flashing.
		    {"6098 default root flash", {.row_colour = kRow, .scale_mode_button = true, .default_root_flash = true},
		     kRow},
		    // scale mode without the flash, root note or not.
		    {"6130 scale mode, no flash", {.row_colour = kRow, .scale_mode_button = true, .root_note = true},
		     kBlack},
		    // the root note, and everything else.
		    {"6108 root note", {.row_colour = kRow, .root_note = true}, kRow},
		    {"6111 not the root note", {.row_colour = kRow}, kBlack},
		    // the range boost on the normal path.
		    {"6123 root note in range", {.row_colour = kRow, .root_note = true, .selecting_ranges = true,
		                                 .within_range = true}, boosted},
		};
		for (const AuditionCase& c : cases) {
			expect(tag(c.name, audition_colour(c.pad))).to_equal(tag(c.name, c.want));
		}
	});
	it("paints and hit-tests a status square", _ {
		uitest::GridRig r;
		widgets::core::PadEvent ev[] = {{16, 3, 120, true}};
		r.input.pads = ev;
		const widgets::core::Response resp = status_pad(r.frame, 16, 3, StatusPad{.active = true}, kC);
		expect(resp.pressed).to_be_true();
		expect(int(resp.velocity)).to_equal(120);
		expect(r.grid.at(16, 3)).to_equal(kC.active);
	});
	it("paints and hit-tests an audition square", _ {
		uitest::GridRig r;
		widgets::core::PadEvent ev[] = {{17, 5, 90, true}};
		r.input.pads = ev;
		const widgets::core::Response resp = audition_pad(r.frame, 17, 5, AuditionPad{.row_colour = kRow, .pressed = true});
		expect(resp.pressed).to_be_true();
		expect(r.grid.at(17, 5)).to_equal(kRow);
	});
	it("paints the two rightmost columns and nothing else", _ {
		uitest::GridRig r;
		r.frame.pad(15, 0, Color{9, 9, 9});   // the last main column stays put
		const std::array<Color, 8> left{Color{1, 0, 0}, Color{2, 0, 0}, Color{3, 0, 0}, Color{4, 0, 0},
		                              Color{5, 0, 0}, Color{6, 0, 0}, Color{7, 0, 0}, Color{8, 0, 0}};
		const std::array<Color, 8> right{Color{0, 1, 0}, Color{0, 2, 0}, Color{0, 3, 0}, Color{0, 4, 0},
		                               Color{0, 5, 0}, Color{0, 6, 0}, Color{0, 7, 0}, Color{0, 8, 0}};
		sidebar_columns(r.frame, left, right);
		expect(r.grid.at(16, 0)).to_equal(Color{1, 0, 0});
		expect(r.grid.at(17, 0)).to_equal(Color{0, 1, 0});
		expect(r.grid.at(16, 7)).to_equal(Color{8, 0, 0});
		expect(r.grid.at(17, 7)).to_equal(Color{0, 8, 0});
		expect(r.grid.at(15, 0)).to_equal(Color{9, 9, 9});
	});
	it("leaves rows a short span does not reach", _ {
		uitest::GridRig r;
		r.frame.pad(16, 6, Color{4, 4, 4});
		r.frame.pad(17, 6, Color{5, 5, 5});
		const std::array<Color, 2> left{Color{1, 1, 1}, Color{2, 2, 2}};
		sidebar_columns(r.frame, left, std::span<const Color>{});
		expect(r.grid.at(16, 0)).to_equal(Color{1, 1, 1});
		expect(r.grid.at(16, 6)).to_equal(Color{4, 4, 4});   // past the left span
		expect(r.grid.at(17, 0)).to_equal(Color{0, 0, 0});   // an empty right span paints nothing
		expect(r.grid.at(17, 6)).to_equal(Color{5, 5, 5});
	});
	// `track_status_colour` is the arranger's mute square: each case is one branch of its rules, spelled in the
	// palette's own expressions (the mute, solo and active slots at their defaults, `dull()`), the arming blink's
	// two colours as the arranger draws them.
	it("gives a track's mute square the arranger's colours", _ {
		constexpr TrackStatusColours kT{};
		struct Case {
			const char* name;
			TrackStatusPad pad;
			Color want;
		};
		const Case cases[] = {
		    {"active", {}, palette::enabled},
		    {"muted", {.muted = true}, palette::muted},
		    {"soloing", {.soloing = true}, palette::blue},
		    {"soloing beats muted", {.soloing = true, .muted = true}, palette::blue},
		    {"active while another solos", {.any_soloing = true}, palette::enabled.dull()},
		    {"muted while another solos", {.muted = true, .any_soloing = true}, palette::muted.dull()},
		    {"soloing is not dulled", {.soloing = true, .any_soloing = true}, palette::blue},
		    {"arming, blink on, can record", {.viewing_record_arming = true, .armed_for_recording = true,
		                                      .wants_arrangement_recording = true, .blink_on = true},
		     Color{255, 1, 0}},
		    {"arming, blink on, cannot record yet", {.viewing_record_arming = true, .armed_for_recording = true,
		                                             .blink_on = true},
		     Color{60, 25, 15}},
		    {"arming, blink off", {.viewing_record_arming = true, .armed_for_recording = true}, palette::black},
		    {"arming beats solo, blink on",
		     {.soloing = true, .viewing_record_arming = true, .armed_for_recording = true, .blink_on = true},
		     Color{60, 25, 15}},
		    {"arming beats solo, blink off", {.soloing = true, .viewing_record_arming = true, .armed_for_recording = true},
		     palette::black},
		    {"arming view, track not armed", {.muted = true, .viewing_record_arming = true}, palette::muted},
		    {"armed but not in the arming view", {.armed_for_recording = true, .blink_on = true}, palette::enabled},
		};
		for (const Case& c : cases) {
			expect(tag(c.name, track_status_colour(c.pad, kT))).to_equal(tag(c.name, c.want));
		}
	});
	// `track_audition_colour` is the arranger's audition square. Where `audition_colour` agrees with it the two are
	// pinned together; a held square under an idle MIDI flash is where they part (the clip view's fall-through
	// ignores the held state).
	it("gives an arranger track's audition square its own answers", _ {
		struct Case {
			const char* name;
			TrackAuditionPad pad;
			Color want;
		};
		const Case cases[] = {
		    {"idle", {}, palette::black},
		    {"held", {.pressed = true}, palette::red},
		    {"flash, assigned", {.midi_flash_on = true, .midi_assigned = true}, palette::midi_command},
		    {"flash, assigned, held", {.pressed = true, .midi_flash_on = true, .midi_assigned = true},
		     palette::midi_command},
		    {"flash, learning", {.midi_flash_on = true, .holding_for_learn = true}, palette::red.dim()},
		    {"flash, idle", {.midi_flash_on = true}, palette::black},
		    {"flash, idle, held", {.pressed = true, .midi_flash_on = true}, palette::red},
		    {"learning without the flash", {.holding_for_learn = true}, palette::black},
		};
		for (const Case& c : cases) {
			expect(tag(c.name, track_audition_colour(c.pad))).to_equal(tag(c.name, c.want));
		}
		const AuditionPad base{.row_colour = palette::red};
		AuditionPad clip_held_flashing = base;
		clip_held_flashing.midi_flash_on = true;
		clip_held_flashing.pressed = true;
		expect(audition_colour(clip_held_flashing)).to_equal(palette::black);
	});
	it("matches the recorded pad state", _ {
		uitest::GridRig r;
		// One session-view sidebar: eight clips in eight states, with the audition column beside it.
		const StatusPad pads[] = {
		    {.active = true},
		    {.launch = LaunchStyle::Fill},
		    {.launch = LaunchStyle::Once},
		    {.soloing_or_armed_solo = true},
		    {.active = true, .any_soloing = true},
		    {.armed = true, .arm_flash_on = true},
		    {.active = true, .midi_flash_on = true, .has_midi_command = true},
		    {.armed_for_recording = true, .wants_linear_record = true, .viewing_record_arming = true,
		     .blink_on = true},
		};
		const AuditionPad auditions[] = {
		    {.row_colour = kRow, .root_note = true},
		    {.row_colour = kRow},
		    {.row_colour = kRow, .pressed = true},
		    {.row_colour = kRow, .note_row_flash = true, .in_note_editor = true},
		    {.row_colour = kRow, .midi_flash_on = true, .midi_assigned = true},
		    {.row_colour = kRow, .midi_flash_on = true, .holding_for_learn = true},
		    {.row_colour = kRow, .selected_drum = true, .kit = true},
		    {.row_colour = kRow, .root_note = true, .selecting_ranges = true, .within_range = true},
		};
		std::array<Color, 8> left{};
		std::array<Color, 8> right{};
		for (size_t i = 0; i < 8; i++) {
			left[i] = status_colour(pads[i], kDefaultStatusColours);
			right[i] = audition_colour(auditions[i]);
		}
		sidebar_columns(r.frame, left, right);
		expect_golden(self, "ui/widgets/sidebar_columns.state", r.state());
	});
});
DELUGE_SPEC(sidebar_spec, sidebar)
