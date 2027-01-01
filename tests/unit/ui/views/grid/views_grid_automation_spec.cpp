/// @file
/// @brief The automation view's pads from literal structs, each against the frame main's renderers draw for the same
///        state (`origin/main:src/deluge/gui/views/automation_view.cpp` `performActualRender`,
///        `renderAutomationOverview` and `renderUndefinedArea`;
///        `origin/main:src/deluge/gui/views/automation/editor_layout/mod_controllable.cpp`
///        `renderAutomationBipolarSquare` and `renderAutomationUnipolarSquare`;
///        `origin/main:src/deluge/gui/views/automation/editor_layout/note/velocity.cpp` `renderNoteSquare`), written
///        out pad by pad with main's colour tables, then pinned as goldens.

#include "unit/ui/widgets/support/frames.h"

#include "support/printers/color_printer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.columns;
import deluge.ui.widgets.grid.param_shortcut_overview;
import deluge.ui.views.grid.automation;
import deluge.ui.views.grid.clip_sidebar;
import deluge.ui.views.grid.track_sidebar;

using deluge::ui::gfx::Color;

using namespace deluge::ui::views::grid;
using deluge::ui::widgets::grid::AutomationData;
using deluge::ui::widgets::grid::NoteSquare;
using deluge::ui::widgets::grid::ShortcutMark;
using deluge::ui::widgets::grid::VelocityData;
namespace uitest = deluge::ui::test;

namespace {

/// @brief A main-pad picture, `[x][y]`, row 0 at the bottom; black where not set.
using Pads = std::array<std::array<Color, 8>, 16>;

constexpr Color kBlack{};
constexpr Color kGrey{.r = 7, .g = 7, .b = 7}; // main's `colors::grey`

/// @brief Sets column @p x's rows @p from, @p from + 1, ... to @p colours.
template <size_t N>
void set_column(Pads& p, int32_t x, int32_t from, const std::array<Color, N>& colours) {
	for (size_t i = 0; i < N; ++i) {
		p[static_cast<size_t>(x)][static_cast<size_t>(from) + i] = colours[i];
	}
}

void grey_column(Pads& p, int32_t x) {
	p[static_cast<size_t>(x)].fill(kGrey);
}

/// @brief Every main pad of @p r against @p want, a mismatch named by its pad.
template <typename Self>
void expect_pads(Self& self, uitest::GridRig& r, const Pads& want) {
	for (uint8_t x = 0; x < 16; ++x) {
		for (uint8_t y = 0; y < 8; ++y) {
			expect(r.grid.at(x, y)).to_equal(want[x][y], "pad (" + std::to_string(x) + "," + std::to_string(y) + ")");
		}
	}
}

constexpr ClipSidebar kNoMacros{.macros = false, .cells = {}};

/// @brief An undefined area from column @p from to the right edge.
UndefinedArea undefined_from(size_t from) {
	UndefinedArea area;
	for (size_t x = from; x < kAutomationColumns; ++x) {
		area.columns.set(x);
	}
	return area;
}

/// @brief The rig's synth overview with its low-pass filter automated: the pads a synth's shortcuts name, the filter
///        (8, 7) automated.
AutomationGrid synth_overview() {
	AutomationGrid::Overview o;
	for (const auto& [x, y] :
	     std::array<std::array<uint8_t, 2>, 6>{{{8, 6}, {6, 3}, {6, 2}, {0, 7}, {11, 7}, {14, 7}}}) {
		o.pads.marks[x][y] = ShortcutMark::Present;
	}
	o.pads.marks[8][7] = ShortcutMark::Automated;
	return {.body = o, .sidebar = kNoMacros};
}

/// @brief Pan, automated, with the pad-selection cursor on columns 5 and 9: up to 96 over columns 0 to 3, at its
///        middle over 4 to 7, down to 20 over 8 to 11, and the clip ending before column 12.
AutomationGrid pan_editor() {
	AutomationGrid::Editor e;
	for (size_t x = 0; x < 12; ++x) {
		const int32_t knob = x < 4 ? 96 : x < 8 ? 64 : 20;
		e.columns[x] = AutomationData{.knob_pos = knob,
		                              .patch_cable = false,
		                              .bipolar = true,
		                              .automated = true,
		                              .pad_selected = x == 5 || x == 9};
	}
	e.undefined = undefined_from(12);
	return {.body = e, .sidebar = kNoMacros};
}

/// @brief A note row's velocity: a head at 60 on column 2, a tail at 100 on 3, a blurred square at 127 on 4, nothing
///        on 5, no row to read on 6, and the row ending before column 8.
AutomationGrid note_editor() {
	AutomationGrid::Notes n;
	n.columns[0] = VelocityData{.velocity = 0, .square = NoteSquare::None};
	n.columns[1] = VelocityData{.velocity = 0, .square = NoteSquare::None};
	n.columns[2] = VelocityData{.velocity = 60, .square = NoteSquare::Head};
	n.columns[3] = VelocityData{.velocity = 100, .square = NoteSquare::Tail};
	n.columns[4] = VelocityData{.velocity = 127, .square = NoteSquare::Blurred};
	n.columns[5] = VelocityData{.velocity = 0, .square = NoteSquare::None};
	n.columns[7] = VelocityData{.velocity = 1, .square = NoteSquare::Head};
	n.undefined = undefined_from(8);
	return {.body = n, .sidebar = kNoMacros};
}

} // namespace

// clang-format off
describe automation_grid_v("ui::views::grid::automation", $ {
	it("draws the overview's marks and a clip's black sidebar", _ {
		uitest::GridRig r;
		automation(r.frame, synth_overview());
		Pads want{};
		for (const auto& [x, y] : std::array<std::array<uint8_t, 2>, 6>{{{8, 6}, {6, 3}, {6, 2}, {0, 7}, {11, 7}, {14, 7}}}) {
			want[x][y] = kGrey;
		}
		want[8][7] = Color{.r = 130, .g = 120, .b = 130};
		expect_pads(self, r, want);
		for (uint8_t y = 0; y < 8; ++y) {
			expect(r.grid.at(16, y)).to_equal(kBlack);
			expect(r.grid.at(17, y)).to_equal(kBlack);
		}
		expect_golden(self, "ui/views/grid/automation_overview.state", r.state());
	});

	it("draws a MIDI clip's overview in main's CC gradient, an automated CC white", _ {
		uitest::GridRig r;
		AutomationGrid::Overview o;
		o.pads.marks[0][0] = ShortcutMark::Present;
		o.pads.cc[0][0] = 0;
		o.pads.marks[11][7] = ShortcutMark::Present;
		o.pads.cc[11][7] = 119;
		o.pads.marks[3][2] = ShortcutMark::Automated;
		o.pads.cc[3][2] = 19;
		o.pads.marks[14][7] = ShortcutMark::Present; // pitch bend
		o.pads.cc[14][7] = 120;
		automation(r.frame, {.body = o, .sidebar = kNoMacros});
		Pads want{};
		want[0][0] = Color{.r = 2, .g = 53, .b = 2};
		want[11][7] = Color{.r = 53, .g = 2, .b = 2};
		want[3][2] = Color{.r = 130, .g = 120, .b = 130};
		want[14][7] = kGrey;
		expect_pads(self, r, want);
	});

	it("draws a bipolar lane outward from the middle, the cursor in its blur colours and grey, then the undefined "
	   "area", _ {
		uitest::GridRig r;
		automation(r.frame, pan_editor());
		Pads want{};
		for (int32_t x = 0; x < 4; ++x) { // 96: rows 4 and 5 reach it, bright from the middle out
			set_column(want, x, 4, std::array<Color, 2>{{{0, 255, 0}, {73, 182, 0}}});
		}
		grey_column(want, 5); // at the middle nothing is lit, so the cursor greys the whole column
		for (int32_t x = 8; x < 12; ++x) { // 20: rows 3 to 1 reach it
			set_column(want, x, 1, std::array<Color, 3>{{{182, 73, 0}, {73, 182, 0}, {0, 255, 0}}});
		}
		// the cursor on column 9: the lit rows in blur, row 0 grey, the upper half black
		set_column(want, 9, 0, std::array<Color, 4>{{{7, 7, 7}, {77, 60, 48}, {73, 90, 62}, {71, 111, 71}}});
		for (int32_t x = 12; x < 16; ++x) {
			grey_column(want, x);
		}
		expect_pads(self, r, want);
		expect_golden(self, "ui/views/grid/automation_editor_bipolar.state", r.state());
	});

	it("draws an unautomated unipolar lane in its tail colours, nothing at zero, the cursor in blur and grey", _ {
		uitest::GridRig r;
		AutomationGrid::Editor e;
		e.columns[0] = AutomationData{.knob_pos = 0, .patch_cable = false, .bipolar = false, .automated = false,
		                              .pad_selected = false};
		e.columns[1] = AutomationData{.knob_pos = 70, .patch_cable = false, .bipolar = false, .automated = false,
		                              .pad_selected = false};
		e.columns[2] = AutomationData{.knob_pos = 70, .patch_cable = false, .bipolar = false, .automated = false,
		                              .pad_selected = true};
		automation(r.frame, {.body = e, .sidebar = kNoMacros});
		Pads want{};
		set_column(want, 1, 0, std::array<Color, 5>{{{2, 53, 2}, {9, 46, 2}, {17, 38, 2}, {24, 31, 2}, {31, 24, 2}}});
		set_column(want, 2, 0,
		           std::array<Color, 8>{{{71, 111, 71}, {72, 101, 66}, {73, 90, 62}, {74, 80, 57}, {76, 70, 53},
		                               {7, 7, 7}, {7, 7, 7}, {7, 7, 7}}});
		expect_pads(self, r, want);
	});

	it("draws a cable's depth below its middle of 0 in the bipolar tail colours", _ {
		uitest::GridRig r;
		AutomationGrid::Editor e;
		e.columns[6] = AutomationData{.knob_pos = -40, .patch_cable = true, .bipolar = true, .automated = false,
		                              .pad_selected = false};
		automation(r.frame, {.body = e, .sidebar = kNoMacros});
		Pads want{};
		set_column(want, 6, 2, std::array<Color, 2>{{{17, 38, 2}, {2, 53, 2}}});
		expect_pads(self, r, want);
	});

	it("draws the note editor's head, tail and blurred squares to their velocity, then the undefined area", _ {
		uitest::GridRig r;
		automation(r.frame, note_editor());
		Pads want{};
		set_column(want, 2, 0, std::array<Color, 4>{{{0, 0, 255}, {36, 0, 219}, {73, 0, 182}, {109, 0, 146}}});
		set_column(want, 3, 0,
		           std::array<Color, 7>{
		               {{2, 2, 53}, {9, 2, 46}, {17, 2, 38}, {24, 2, 31}, {31, 2, 24}, {38, 2, 17}, {46, 2, 9}}});
		set_column(want, 4, 0,
		           std::array<Color, 8>{{{71, 71, 111}, {72, 66, 101}, {73, 62, 90}, {74, 57, 80}, {76, 53, 70},
		                               {77, 48, 60}, {78, 44, 49}, {79, 39, 39}}});
		want[7][0] = Color{.r = 0, .g = 0, .b = 255}; // any velocity lights the bottom pad
		for (int32_t x = 8; x < 16; ++x) {
			grey_column(want, x);
		}
		expect_pads(self, r, want);
		expect_golden(self, "ui/views/grid/automation_note_editor.state", r.state());
	});

	it("draws the fold's resolved pads as given, then the undefined area", _ {
		uitest::GridRig r;
		AutomationGrid::Fold fold;
		fold.pads[1][0] = Color{.r = 10, .g = 20, .b = 30};
		fold.pads[1][3] = Color{.r = 40, .g = 50, .b = 60};
		fold.pads[14][2] = Color{.r = 1, .g = 2, .b = 3};
		fold.undefined.columns.set(14);
		automation(r.frame, {.body = fold, .sidebar = kNoMacros});
		Pads want{};
		want[1][0] = Color{.r = 10, .g = 20, .b = 30};
		want[1][3] = Color{.r = 40, .g = 50, .b = 60};
		grey_column(want, 14);
		expect_pads(self, r, want);
	});

	it("draws the arrangement's tracks' sidebar", _ {
		uitest::GridRig r;
		TrackSidebar side;
		side.left[2] = Color{.r = 9, .g = 8, .b = 7};
		side.right[5] = Color{.r = 1, .g = 2, .b = 3};
		automation(r.frame, {.body = AutomationGrid::Overview{}, .sidebar = side});
		expect(r.grid.at(16, 2)).to_equal(Color{.r = 9, .g = 8, .b = 7});
		expect(r.grid.at(17, 5)).to_equal(Color{.r = 1, .g = 2, .b = 3});
		expect(r.grid.at(16, 0)).to_equal(kBlack);
	});
});
// clang-format on

DELUGE_SPEC(views_grid_automation_spec, automation_grid_v)
