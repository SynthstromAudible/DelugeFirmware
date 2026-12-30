#pragma once

/// @file
/// @brief What the automation scene's param editor shows wrongly of the lane it edits, every place it shows it: the
///        port of `main`'s `misrendered` (tests/unit/instruments/automation_editor.cpp at 2516a216c), which #5459's
///        automation view rows check after each gesture.
///
/// Values are display positions, as `main`'s are knob positions with the offset added: 0..128 for a param, -128..128
/// for a cable's depth (`bind::AutomationFacts`' knob position plus 64). A column shows the lane at its middle, dimly
/// while the lane holds no automation, and a column past the lane's end is grey; the knob indicators and the screen's
/// value line show the lane's value now with nothing selected, a selected or held pad's value at its middle, or two
/// pads' range from the left one's start to the right one's last node in the lane.

#include "board_config.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "model/song/song.h"
#include "ports/automation_facts.h"
#include "project/param_address.h"
#include "support/automation_rig.h"
#include "support/knob_indicators.h"
#include "support/scene_steps.h"
#include "support/shell_frame.h"
#include "ui/controls/knob_math.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/automation/context.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

import deluge.ui.gfx.oled.canvas;

namespace deluge::ui::test::automation_view {

namespace bind = deluge::ui::scenes::bind;
namespace script = deluge::ui::test::scene_steps;

/// @brief The knob positions at which a row lights, from the bottom row up, for a param and a cable's depth
///        (`main`'s editor_layout/mod_controllable.cpp tables).
/// @{
inline constexpr std::array<int32_t, 8> kRowMin{0, 17, 33, 49, 65, 81, 97, 113};
inline constexpr std::array<int32_t, 8> kRowMax{16, 32, 48, 64, 80, 96, 112, 128};
inline constexpr std::array<int32_t, 8> kCableRowMin{-128, -96, -64, -32, 1, 33, 65, 97};
inline constexpr std::array<int32_t, 8> kCableRowMax{-97, -65, -33, -1, 32, 64, 96, 128};
/// @}

/// @brief The values a pad's row writes, from the bottom row up: a param's and a cable's depth's.
/// @{
inline constexpr std::array<int32_t, 8> kRowValues{0, 18, 37, 55, 73, 91, 110, 128};
inline constexpr std::array<int32_t, 8> kCableRowValues{-128, -90, -60, -30, 30, 60, 90, 128};
/// @}

/// @brief The lane the param editor shows, the window it is read over and what the facts port answers of it.
struct ShownLane {
	project::ParamAddress address;
	bind::LaneWindow window;
	bind::LaneFacts facts;
	bool arrangement = false;
	bool midi = false; ///< a MIDI clip's: its screen shows a CC's knob position, not the menu's number

	/// @brief Column @p x's first tick.
	[[nodiscard]] int32_t start(int32_t x) const {
		return static_cast<int32_t>(window.x_scroll) + (x * static_cast<int32_t>(window.x_zoom));
	}
	/// @brief Column @p x's middle, or its start for a node-wide column.
	[[nodiscard]] int32_t middle(int32_t x) const {
		return bind::column_middle(start(x), std::min(facts.effective_length, start(x + 1)) - start(x));
	}
	[[nodiscard]] bool cable() const { return facts.shape == bind::LaneShape::CableDepth; }
	/// @brief The lane's value at @p pos.
	[[nodiscard]] int32_t at(int32_t pos) const {
		return deluge::ports::automation_facts().knob_at(address, pos).value_or(-999) + kKnobPosOffset;
	}
};

/// @brief The lane the scene's param editor shows; none off the param editor.
inline std::optional<ShownLane> shown_lane() {
	using scenes::automation::ParamEditor;
	const auto* editor = std::get_if<ParamEditor>(&automation::RootRun::scene().editor());
	if (editor == nullptr) {
		return std::nullopt;
	}
	ShownLane out;
	out.address = editor->address;
	out.arrangement =
	    automation::RootRun::scene().automation_context().caps().timeline == scenes::automation::Timeline::Arrangement;
	const int32_t nav = out.arrangement ? NAVIGATION_ARRANGEMENT : NAVIGATION_CLIP;
	out.window = {.x_scroll = currentSong->persistentView.xScroll[nav],
	              .x_zoom = static_cast<uint32_t>(currentSong->persistentView.xZoom[nav]),
	              .triplets_on = !out.arrangement && currentSong->persistentView.tripletsOn,
	              .triplets_level = currentSong->persistentView.tripletsLevel};
	const std::optional<bind::LaneFacts> facts = deluge::ports::automation_facts().lane(out.address, out.window);
	if (!facts) {
		return std::nullopt;
	}
	out.facts = *facts;
	out.midi = facts->midi_range && !out.arrangement;
	return out;
}

/// @brief The shown lane's value at each column's start (`main`'s `steps`), from @p page_start's column on.
inline std::array<int32_t, 16> steps(const ShownLane& lane, int32_t first_column = 0) {
	std::array<int32_t, 16> out{};
	for (int32_t x = 0; x < 16; ++x) {
		out.at(x) = lane.at(lane.start(first_column + x));
	}
	return out;
}

/// @brief How a pad looks: off, greyed, lit dimly (no automation) or brightly, lit through pad selection's cursor, or
///        the overview's white.
enum class PadLook : uint8_t { Off, Grey, Dim, Bright, Cursor, White };

inline PadLook look_of(script::Frame::Rgb c) {
	if (c == script::Frame::Rgb{0, 0, 0}) {
		return PadLook::Off;
	}
	if (c == script::Frame::Rgb{7, 7, 7}) {
		return PadLook::Grey;
	}
	if (c == script::Frame::Rgb{130, 120, 130}) {
		return PadLook::White;
	}
	// The tail colours peak at 53, the cursor's at 111 and the bright ones at 146 or more.
	const uint8_t brightest = std::max({c.r, c.g, c.b});
	if (brightest <= 53) {
		return PadLook::Dim;
	}
	return brightest > 111 ? PadLook::Bright : PadLook::Cursor;
}

enum class Row : uint8_t { Lit, Unlit, Blanked };

/// @brief How @p value lights row @p y: a unipolar lane's rows from the bottom, a bipolar one's out from its middle,
///        the other half blanked.
inline Row row_for(const ShownLane& lane, int32_t value, int32_t y) {
	const auto lit = [](bool on) { return on ? Row::Lit : Row::Unlit; };
	if (lane.facts.shape == bind::LaneShape::Unipolar) {
		return lit(value != 0 && value >= kRowMin.at(y));
	}
	const bool cable = lane.cable();
	const int32_t middle = cable ? 0 : 64;
	const bool upper = y >= 4;
	if (value > middle) {
		return upper ? lit(value >= (cable ? kCableRowMin : kRowMin).at(y)) : Row::Blanked;
	}
	if (value < middle) {
		return upper ? Row::Blanked : lit(value <= (cable ? kCableRowMax : kRowMax).at(y));
	}
	return Row::Unlit;
}

inline PadLook expected_look(Row row, bool cursor, bool automated) {
	if (row == Row::Blanked) {
		return PadLook::Off;
	}
	if (cursor) {
		return row == Row::Lit ? PadLook::Cursor : PadLook::Grey;
	}
	if (row == Row::Unlit) {
		return PadLook::Off;
	}
	return automated ? PadLook::Bright : PadLook::Dim;
}

inline std::string grid_misrendered(const ShownLane& lane, const script::Frame& frame,
                                    const std::vector<int32_t>& cursors) {
	std::string wrong;
	for (int32_t x = 0; x < 16; ++x) {
		const bool in_lane = lane.start(x) < lane.facts.effective_length;
		const bool cursor = std::ranges::find(cursors, x) != cursors.end();
		const int32_t value = in_lane ? lane.at(lane.middle(x)) : 0;
		for (int32_t y = 0; y < 8; ++y) {
			const PadLook want =
			    in_lane ? expected_look(row_for(lane, value, y), cursor, lane.facts.automated) : PadLook::Grey;
			if (look_of(frame.pads.at(y).at(x)) != want) {
				wrong += std::format("pad ({}, {}); ", x, y);
			}
		}
	}
	return wrong;
}

/// @brief The value, or the range's two, the screen and the rings show.
inline std::array<int32_t, 2> shown_values(const ShownLane& lane, const std::vector<int32_t>& shown) {
	if (shown.empty()) {
		const int32_t now =
		    deluge::ports::automation_facts().followed_knob(lane.address).value_or(-999) + kKnobPosOffset;
		return {now, now};
	}
	if (shown.size() == 1) {
		const int32_t one = lane.at(lane.middle(shown[0]));
		return {one, one};
	}
	return {lane.at(lane.start(shown[0])),
	        lane.at(std::min(lane.facts.effective_length, lane.start(shown[1] + 1)) - bind::kNodeWidth)};
}

inline std::string rings_misrendered(const ShownLane& lane, const std::array<int32_t, 2>& values) {
	std::string wrong;
	for (size_t knob = 0; knob < 2; ++knob) {
		const int32_t level = lane.cable() ? deluge::ui::controls::fold_cable(values.at(knob)) : values.at(knob);
		const int32_t indicator = deluge::ui::test::indicator_level(knob);
		if (indicator != level) {
			wrong += std::format("knob indicator {} at {}, not {}; ", knob, indicator, level);
		}
	}
	return wrong;
}

/// @brief Whether the panel shows pixel (@p column, @p row) lit, in the frame the shell last drew.
inline bool shown_pixel(int32_t column, int32_t row) {
	const std::span<const uint8_t> frame = deluge::ui::scenes::spec::shell_oled();
	const size_t at = static_cast<size_t>((row >> 3) * OLED_MAIN_WIDTH_PIXELS + column);
	return at < frame.size() && (frame[at] & (1 << (row & 7))) != 0;
}

/// @brief A whole panel's expected screen, drawn as the screen's text lines are.
using ExpectedScreen = gfx::oled::OwnedCanvas<gfx::oled::kDelugeOled>;
/// @brief The font the screen's text lines are drawn in.
inline constexpr gfx::oled::FontId kLineFont = gfx::oled::FontId::Apple7Padded;

/// @brief Whether @p expected has pixel (@p column, @p row) lit.
inline bool expected_pixel(const ExpectedScreen& expected, int32_t column, int32_t row) {
	const std::span<const uint8_t> bytes = expected.bytes();
	return (bytes[static_cast<size_t>((row >> 3) * OLED_MAIN_WIDTH_PIXELS + column)] & (1 << (row & 7))) != 0;
}

/// @brief Whether the screen from row @p from down is @p expected's.
inline bool screen_matches(const ExpectedScreen& expected, int32_t from) {
	for (int32_t row = from; row < OLED_MAIN_HEIGHT_PIXELS; ++row) {
		for (int32_t column = 0; column < OLED_MAIN_WIDTH_PIXELS; ++column) {
			const bool want = expected_pixel(expected, column, row);
			if (shown_pixel(column, row) != want) {
				return false;
			}
		}
	}
	return true;
}

/// @brief The one number the screen shows instead, centred under the status, if it is one from -200 to 200.
inline std::string shown_instead(bool automated, int32_t status_y) {
	static ExpectedScreen candidate;
	for (int32_t n = -200; n <= 200; ++n) {
		candidate.clear();
		candidate.draw_string_centred(
		    l10n::get(automated ? l10n::String::STRING_FOR_AUTOMATION_ON : l10n::String::STRING_FOR_AUTOMATION_OFF),
		    status_y, kLineFont);
		candidate.draw_string_centred(std::to_string(n), status_y + 12, kLineFont);
		if (screen_matches(candidate, status_y)) {
			return std::format(" (it shows {})", n);
		}
	}
	return {};
}

/// @brief The screen's automation status and value lines, below the param's name (`main`'s
///        `renderAutomationEditorDisplayOLED`): a MIDI clip's CC as its knob position, else the menu's number.
inline std::string screen_misrendered(const ShownLane& lane, const std::array<int32_t, 2>& values, bool two) {
	static ExpectedScreen expected;
	expected.clear();
	int32_t y = OLED_MAIN_TOPMOST_PIXEL + (OLED_MAIN_HEIGHT_PIXELS == 64 ? 12 : 3) + 12;
	const int32_t status_y = y;
	expected.draw_string_centred(l10n::get(lane.facts.automated ? l10n::String::STRING_FOR_AUTOMATION_ON
	                                                            : l10n::String::STRING_FOR_AUTOMATION_OFF),
	                             y, kLineFont);
	y += 12;
	// The numbers as the host formats a knob position for this lane (`main`'s `calculateKnobPosForDisplay`, a MIDI
	// clip's position as it is); the legs pin the formatting on its own.
	const bind::ValueText numbers = deluge::ports::automation_facts().value_text(
	    lane.address, values[0] - kKnobPosOffset, two ? std::optional{values[1] - kKnobPosOffset} : std::nullopt);
	std::string text;
	if (!two) {
		text = numbers.left;
		expected.draw_string_centred(text, y, kLineFont);
	}
	else {
		const std::string right = numbers.right.value_or(std::string{});
		expected.draw_string(numbers.left, 0, y, kLineFont);
		expected.draw_string_align_right(right, y, kLineFont);
		text = numbers.left + "  " + right;
	}
	if (screen_matches(expected, status_y)) {
		return {};
	}
	return std::string("display not showing ") + (lane.facts.automated ? "automated, " : "not automated, ") + text
	       + shown_instead(lane.facts.automated, status_y) + "; ";
}

/// @brief Whether the screen's name line fails to name @p name (`main`'s `nameMisrendered`): the line drawn centred,
///        shrunk if it must be, at the name's place, compared down to the automation status below it.
inline std::string name_misrendered(const char* name) {
	static ExpectedScreen expected;
	expected.clear();
	const int32_t name_y = OLED_MAIN_TOPMOST_PIXEL + (OLED_MAIN_HEIGHT_PIXELS == 64 ? 12 : 3);
	expected.draw_string_centred_shrink_if_necessary(name, name_y, kLineFont);
	for (int32_t row = name_y; row < name_y + 12; ++row) {
		for (int32_t column = 0; column < OLED_MAIN_WIDTH_PIXELS; ++column) {
			const bool want = expected_pixel(expected, column, row);
			if (shown_pixel(column, row) != want) {
				return std::string("display not naming ") + name + "; ";
			}
		}
	}
	return {};
}

/// @brief What the param editor shows wrongly of its lane in @p frame, the last frame read: empty if nothing. @p shown
///        the pads whose value the screen and the rings show (none for the value now, one at its middle, two as a
///        range); @p cursors the pads pad selection's cursor is on.
inline std::string misrendered(const script::Frame& frame, const std::vector<int32_t>& shown,
                               const std::vector<int32_t>& cursors) {
	const std::optional<ShownLane> lane = shown_lane();
	if (!lane) {
		return "no param editor; ";
	}
	const std::array<int32_t, 2> values = shown_values(*lane, shown);
	return grid_misrendered(*lane, frame, cursors) + rings_misrendered(*lane, values)
	       + screen_misrendered(*lane, values, shown.size() == 2);
}

/// @brief What the overview shows wrongly of which params hold automation: each of @p automated's pads, and no other,
///        white (`main`'s `overviewMisrendered`).
inline std::string overview_misrendered(const script::Frame& frame,
                                        const std::vector<std::array<int32_t, 2>>& automated) {
	std::string wrong;
	for (int32_t x = 0; x < 16; ++x) {
		for (int32_t y = 0; y < 8; ++y) {
			const bool listed = std::ranges::find(automated, std::array<int32_t, 2>{x, y}) != automated.end();
			if ((look_of(frame.pads.at(y).at(x)) == PadLook::White) != listed) {
				wrong += std::format("pad ({}, {}) {}white; ", x, y, listed ? "not " : "");
			}
		}
	}
	return wrong;
}

} // namespace deluge::ui::test::automation_view
