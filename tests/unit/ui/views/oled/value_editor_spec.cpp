/// @file
/// @brief The automation view's screens on both panels, each against main's renderer transcribed onto the rig's
///        reference canvas, then pinned as goldens.
///
/// `namespace main_screens` re-transcribes main's `AutomationView::renderAutomationOverviewDisplayOLED`,
/// `AutomationEditorLayoutModControllable::renderAutomationEditorDisplayOLED` and
/// `AutomationEditorLayoutNote::renderNoteEditorDisplayOLED` with `displayParameterValueOLED`
/// (`origin/main:src/deluge/gui/views/automation_view.cpp` and its `automation/editor_layout/`), drawing through the
/// raw gfx canvas in canvas coordinates with main's numbers spelled as literals, its value buffers formatted from the
/// knob positions as main formats them. `OLED_MAIN_TOPMOST_PIXEL` is the panel's hidden top: 5 on the 48-row panel, 0
/// on the 64-row one. The "select a row" screen is `drawPermanentPopupLookingText`, whose port `popup_text` with
/// `PopupStyle::Permanent` is checked against it byte for byte in `tests/unit/ui/widgets/popup_spec.cpp`; the screen is
/// checked against that port here.

#include "unit/ui/views/oled/support/fixtures.h"

#include "unit/ui/widgets/support/frames.h"

#include <cstdint>
#include <optional>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.oled.canvas;
import deluge.ui.widgets.oled.popup;
import deluge.ui.views.oled.value_editor;

using namespace deluge::ui;
using namespace deluge::ui::views::oled;
using namespace deluge::ui::views::oled::test;
using deluge::ui::gfx::oled::Canvas;

namespace {

namespace main_screens {

constexpr int32_t kTextSpacingX = 6;
constexpr int32_t kTextSpacingY = 9;

/// `renderAutomationOverviewDisplayOLED`'s overview arm.
void overview(Canvas& canvas, int32_t height, int32_t topmost, const char* overviewText) {
	const int32_t yPos = height == 64 ? topmost + 24 : topmost + 15;
	canvas.draw_string_centred(overviewText, yPos, deluge::ui::gfx::oled::FontId::Apple7Padded);
}

/// The value line both editors draw: `knobPosRight` set draws the range.
void value(Canvas& canvas, int32_t yPos, int32_t knobPosLeft, std::optional<int32_t> knobPosRight) {
	if (knobPosRight.has_value()) {
		const std::string bufferLeft = "L: " + std::to_string(knobPosLeft);
		canvas.draw_string(bufferLeft, 0, yPos, deluge::ui::gfx::oled::FontId::Apple7Padded);
		const std::string bufferRight = "R: " + std::to_string(*knobPosRight);
		canvas.draw_string_align_right(bufferRight.c_str(), yPos, deluge::ui::gfx::oled::FontId::Apple7Padded);
	}
	else {
		const std::string buffer = std::to_string(knobPosLeft);
		canvas.draw_string_centred(buffer.c_str(), yPos, deluge::ui::gfx::oled::FontId::Apple7Padded);
	}
}

/// `renderAutomationEditorDisplayOLED` and `renderNoteEditorDisplayOLED`: the same three lines, the first shrunk to
/// fit.
void editor(Canvas& canvas, int32_t height, int32_t topmost, const char* parameterName, const char* second,
            int32_t knobPosLeft, std::optional<int32_t> knobPosRight) {
	int32_t yPos = height == 64 ? topmost + 12 : topmost + 3;
	canvas.draw_string_centred_shrink_if_necessary(parameterName, yPos, deluge::ui::gfx::oled::FontId::Apple7Padded);
	yPos = yPos + 12;
	canvas.draw_string_centred(second, yPos, deluge::ui::gfx::oled::FontId::Apple7Padded);
	yPos = yPos + 12;
	value(canvas, yPos, knobPosLeft, knobPosRight);
}

} // namespace main_screens

/// @brief A screen and main's drawing of the same state, on a rig of geometry @p R.
struct Case {
	const char* golden;
	ValueEditor screen;
	void (*main)(Canvas&, int32_t height, int32_t topmost);
};

const Case kCases[] = {
    {"overview",
	 {ValueEditor::Overview{.text = "Automation Overview"}},
	 [](Canvas& c, int32_t h, int32_t t) { main_screens::overview(c, h, t, "Automation Overview"); }},
    {"param",
	 {ValueEditor::Param{.name = "Pan", .status = "(Automated)", .value = {.left = "-12", .right = {}}}},
	 [](Canvas& c, int32_t h, int32_t t) { main_screens::editor(c, h, t, "Pan", "(Automated)", -12, std::nullopt); }},
    {"param_range",
	 {ValueEditor::Param{
         .name = "LPF frequency", .status = "(Not Automated)", .value = {.left = "L: 7", .right = "R: 43"}}},
	 [](Canvas& c, int32_t h, int32_t t) { main_screens::editor(c, h, t, "LPF frequency", "(Not Automated)", 7, 43); }},
    {"param_shrunk",
	 {ValueEditor::Param{
         .name = "Envelope 2 -> LPF resonance", .status = "(Automated)", .value = {.left = "50", .right = {}}}},
	 [](Canvas& c, int32_t h, int32_t t) {
	     main_screens::editor(c, h, t, "Envelope 2 -> LPF resonance", "(Automated)", 50, std::nullopt);
     }},
    {"note",
	 {ValueEditor::Note{.param = "Velocity", .note = "C3", .value = {.left = "64", .right = {}}}},
	 [](Canvas& c, int32_t h, int32_t t) { main_screens::editor(c, h, t, "Velocity", "C3", 64, std::nullopt); }},
    {"note_range",
	 {ValueEditor::Note{.param = "Velocity", .note = "KICK", .value = {.left = "L: 20", .right = "R: 127"}}},
	 [](Canvas& c, int32_t h, int32_t t) { main_screens::editor(c, h, t, "Velocity", "KICK", 20, 127); }},
};

/// @brief The screen against main's on @p R's panel, then against its golden.
template <typename R, typename Self>
void check(Self& self, const Case& c, int32_t height, int32_t topmost) {
	R r;
	value_editor(r.frame, c.screen);
	c.main(r.reference, height, topmost);
	expect(r.pbm()).to_equal(r.reference_pbm(), std::string{c.golden} + " " + std::to_string(height));
	expect_golden(self, "ui/views/oled/value_editor_" + std::string{c.golden} + "_" + std::to_string(height) + ".pbm",
	              r.pbm());
}

} // namespace

// clang-format off
describe value_editor_v("ui::views::oled::value_editor", $ {
	it("draws each screen as main draws it, on both panels", _ {
		for (const Case& c : kCases) {
			check<uitest::Rig48>(self, c, 48, kTop);
			check<uitest::Rig64>(self, c, 64, 0);
		}
	});

	it("draws one value centred with no range marks, and a range's ends at the two edges", _ {
		uitest::Rig48 one;
		value_editor(one.frame, {ValueEditor::Param{.name = "Pan", .status = "(Automated)", .value = {.left = "36", .right = {}}}});
		const int32_t value_y = kValueEditorFirstY48 + 2 * kValueEditorLinePitch;
		expect(lit_in(one, 0, value_y, 50, 9)).to_equal(0);
		expect(lit_in(one, 78, value_y, 50, 9)).to_equal(0);
		expect(lit_in(one, 50, value_y, 28, 9)).to_be_greater_than(0);
		uitest::Rig48 range;
		value_editor(range.frame, {ValueEditor::Param{.name = "Pan", .status = "(Automated)", .value = {.left = "L: 36", .right = "R: 36"}}});
		expect(lit_in(range, 0, value_y, 6, 9)).to_be_greater_than(0);
		expect(lit_in(range, 122, value_y, 6, 9)).to_be_greater_than(0);
	});

	it("dispatches the select-row screen to the permanent popup with its text", _ {
		const ValueEditor screen{ValueEditor::SelectRow{.text = "Select row / affect-entire"}};
		uitest::Rig48 r48;
		value_editor(r48.frame, screen);
		uitest::Rig48 popup48;
		widgets::oled::popup_text(popup48.frame, "Select row / affect-entire", widgets::oled::PopupStyle::Permanent);
		expect(r48.pbm()).to_equal(popup48.pbm());
		expect_golden(self, "ui/views/oled/value_editor_select_row_48.pbm", r48.pbm());
		uitest::Rig64 r64;
		value_editor(r64.frame, screen);
		uitest::Rig64 popup64;
		widgets::oled::popup_text(popup64.frame, "Select row / affect-entire", widgets::oled::PopupStyle::Permanent);
		expect(r64.pbm()).to_equal(popup64.pbm());
		expect_golden(self, "ui/views/oled/value_editor_select_row_64.pbm", r64.pbm());
	});
});
// clang-format on

DELUGE_SPEC(value_editor_spec, value_editor_v)
