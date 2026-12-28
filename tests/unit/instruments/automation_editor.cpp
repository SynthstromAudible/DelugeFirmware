#include "automation_editor.h"
#include "definitions_cxx.hpp"
#include "gui/colour/palette.h"
#include "gui/l10n/l10n.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/view.h"
#include "hid/display/oled.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include <algorithm>

namespace params = deluge::modulation::params;

namespace {
// The knob positions at which a row of the automation editor's grid lights, from the bottom row up, for a parameter
// and a route (the min and max tables in gui/views/automation/editor_layout/mod_controllable.cpp).
constexpr std::array<int32_t, kDisplayHeight> kRowMin{0, 17, 33, 49, 65, 81, 97, 113};
constexpr std::array<int32_t, kDisplayHeight> kRowMax{16, 32, 48, 64, 80, 96, 112, 128};
constexpr std::array<int32_t, kDisplayHeight> kRouteRowMin{-128, -96, -64, -32, 1, 33, 65, 97};
constexpr std::array<int32_t, kDisplayHeight> kRouteRowMax{-97, -65, -33, -1, 32, 64, 96, 128};

// How a value lights a row of the grid: a unipolar parameter's rows from the bottom, a bipolar one's out from the
// middle, a row lit once the value reaches its range. A bipolar value's other half is blanked, pad selection mode's
// cursor with it. The value is the knob position, 0 to 128, or -128 to 128 for a route.
enum class Row : uint8_t { LIT, UNLIT, BLANKED };
Row rowFor(params::Kind kind, bool bipolar, int32_t knob_pos, int32_t y) {
	auto lit = [](bool on) { return on ? Row::LIT : Row::UNLIT; };
	if (!bipolar) {
		return lit(knob_pos != 0 && knob_pos >= kRowMin.at(y));
	}
	const bool route = kind == params::Kind::PATCH_CABLE;
	const int32_t middle = route ? 0 : 64;
	const bool upper = y >= kDisplayHeight / 2;
	if (knob_pos > middle) {
		return upper ? lit(knob_pos >= (route ? kRouteRowMin : kRowMin).at(y)) : Row::BLANKED;
	}
	if (knob_pos < middle) {
		return upper ? Row::BLANKED : lit(knob_pos <= (route ? kRouteRowMax : kRowMax).at(y));
	}
	return Row::UNLIT;
}

// How a pad of the automation view's grid looks: off, greyed, lit dimly for a value which isn't automated or brightly
// for one which is, lit through pad selection mode's cursor, or white for an automated parameter on the overview.
enum class PadLook : uint8_t { OFF, GREY, DIM, BRIGHT, CURSOR, WHITE };
constexpr RGB kOverviewWhite{.r = 130, .g = 120, .b = 130};
PadLook lookOf(RGB colour) {
	auto is = [&](RGB other) { return colour.r == other.r && colour.g == other.g && colour.b == other.b; };
	if (is(deluge::gui::colours::black)) {
		return PadLook::OFF;
	}
	if (is(deluge::gui::colours::grey)) {
		return PadLook::GREY;
	}
	if (is(kOverviewWhite)) {
		return PadLook::WHITE;
	}
	// The tail colours peak at 53, the cursor's at 111 and the bright ones at 146 or more (rowColour and the rest, in
	// gui/views/automation/editor_layout/mod_controllable.cpp).
	const uint8_t brightest = std::max({colour.r, colour.g, colour.b});
	if (brightest <= 53) {
		return PadLook::DIM;
	}
	return brightest > 111 ? PadLook::BRIGHT : PadLook::CURSOR;
}

// How a pad in the clip should look: its row lit so, under the cursor or not, its parameter automated or not.
PadLook expectedLook(Row row, bool cursor, bool automated) {
	if (row == Row::BLANKED) {
		return PadLook::OFF;
	}
	if (cursor) {
		return row == Row::LIT ? PadLook::CURSOR : PadLook::GREY;
	}
	if (row == Row::UNLIT) {
		return PadLook::OFF;
	}
	return automated ? PadLook::BRIGHT : PadLook::DIM;
}

// The grid, as the automation view renders it.
struct Grid {
	// NOLINTBEGIN(cppcoreguidelines-avoid-c-arrays): the image and occupancy the firmware renders into.
	RGB image[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
	uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
	// NOLINTEND(cppcoreguidelines-avoid-c-arrays)
	Grid() { automationView.renderMainPads(0xFFFFFFFF, image, occupancy, true); }
	[[nodiscard]] PadLook at(int32_t x, int32_t y) const { return lookOf(image[y][x]); }
};

// The parameter the automation editor shows, in the clip or the arrangement, and the length its grid spans.
struct Lane {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	std::array<char, MODEL_STACK_MAX_SIZE> row_memory{};
	Clip* clip = nullptr;
	ModelStackWithAutoParam* param = nullptr;
	params::Kind kind = params::Kind::NONE;
	int32_t id = 0;
	int32_t length = 0;
	int32_t nav = NAVIGATION_CLIP;
	bool bipolar = false;
	bool automated = false;
};
void setUp(Lane& lane) {
	lane.clip = getCurrentClip();
	if (automationView.onArrangerView) {
		ModelStackWithThreeMainThings* song_stack =
		    currentSong->setupModelStackWithSongAsTimelineCounter(lane.memory.data());
		lane.param = currentSong->getModelStackWithParam(song_stack, currentSong->lastSelectedParamID);
		lane.kind = currentSong->lastSelectedParamKind;
		lane.id = currentSong->lastSelectedParamID;
		lane.length = static_cast<int32_t>(arrangerView.getMaxLength());
		lane.nav = NAVIGATION_ARRANGEMENT;
	}
	else {
		ModelStackWithTimelineCounter* clip_stack = currentSong->setupModelStackWithCurrentClip(lane.memory.data());
		lane.param = automationView.getModelStackWithParamForClip(clip_stack, lane.clip);
		lane.kind = lane.clip->lastSelectedParamKind;
		lane.id = lane.clip->lastSelectedParamID;
		lane.length = lane.clip->loopLength;
		// A kit's row has a length of its own, which the grid spans (the clip's getEffectiveLength() is private).
		if (lane.clip->output->type == OutputType::KIT) {
			auto* instrument_clip = static_cast<InstrumentClip*>(lane.clip);
			if (!instrument_clip->affectEntire) {
				ModelStackWithTimelineCounter* row_stack =
				    currentSong->setupModelStackWithCurrentClip(lane.row_memory.data());
				lane.length = instrument_clip->getNoteRowForSelectedDrum(row_stack)->getLoopLength();
			}
		}
	}
	// As the grid draws it, by the kind of the collection holding it: a MIDI clip's pitch bend is held as an
	// expression, bipolar (AutomationView::performActualRender()).
	lane.bipolar = params::isParamBipolar(lane.param->paramCollection->getParamKind(), lane.param->paramId);
	lane.automated = lane.param->autoParam != nullptr && lane.param->autoParam->isAutomated();
}

// A pad's step: its start, and its middle, or its start if it's a node wide.
int32_t stepStart(const Lane& lane, int32_t pad) {
	return currentSong->xScroll[lane.nav] + (pad * static_cast<int32_t>(currentSong->xZoom[lane.nav]));
}
int32_t stepMiddle(const Lane& lane, int32_t pad) {
	const int32_t width = std::min(lane.length, stepStart(lane, pad + 1)) - stepStart(lane, pad);
	return width == 3 ? stepStart(lane, pad) : stepStart(lane, pad) + (width / 2);
}
// The knob position the parameter's automation has at a position.
int32_t knobPosAt(const Lane& lane, int32_t pos) {
	return automationView.getAutomationParameterKnobPos(lane.param, static_cast<uint32_t>(pos)) + kKnobPosOffset;
}

// Each of the grid's columns in the clip, or the arrangement, shows the value at its middle, and each past its end is
// greyed.
std::string gridMisrendered(const Lane& lane, const std::vector<int32_t>& cursors) {
	std::string wrong;
	const Grid grid;
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		const bool in_clip = stepStart(lane, x) < lane.length;
		const bool cursor = std::ranges::find(cursors, x) != cursors.end();
		const int32_t column_pos = in_clip ? knobPosAt(lane, stepMiddle(lane, x)) : 0;
		for (int32_t y = 0; y < kDisplayHeight; ++y) {
			const PadLook expected =
			    in_clip ? expectedLook(rowFor(lane.kind, lane.bipolar, column_pos, y), cursor, lane.automated)
			            : PadLook::GREY;
			if (grid.at(x, y) != expected) {
				wrong += "pad (" + std::to_string(x) + ", " + std::to_string(y) + "); ";
			}
		}
	}
	return wrong;
}

// The value, or the two, which the display and the gold knobs' indicators show. With no pad shown, it's the value the
// controls follow (ParamCollection::getValueForFollow()): the value playing while the clip plays its automation,
// otherwise the clip value a turn edits.
std::array<int32_t, 2> shownValues(const Lane& lane, const std::vector<int32_t>& shown) {
	std::array<int32_t, 2> values{};
	if (shown.empty()) {
		ParamCollection* collection = lane.param->paramCollection;
		values.fill(collection->paramValueToKnobPos(collection->getValueForFollow(lane.param), lane.param)
		            + kKnobPosOffset);
	}
	else if (shown.size() == 1) {
		values.fill(knobPosAt(lane, stepMiddle(lane, shown[0])));
	}
	else {
		values = {knobPosAt(lane, stepStart(lane, shown[0])),
		          knobPosAt(lane, std::min(lane.length, stepStart(lane, shown[1] + 1)) - 3)};
	}
	return values;
}

std::string indicatorsMisrendered(const Lane& lane, const std::array<int32_t, 2>& values) {
	std::string wrong;
	for (int32_t knob = 0; knob < 2; ++knob) {
		const int32_t level = lane.kind == params::Kind::PATCH_CABLE
		                          ? View::convertPatchCableKnobPosToIndicatorLevel(values.at(knob))
		                          : values.at(knob);
		if (indicator_leds::knobIndicatorLevels[knob] != level) {
			wrong += "knob indicator " + std::to_string(knob) + " at "
			         + std::to_string(indicator_leds::knobIndicatorLevels[knob]) + ", not " + std::to_string(level)
			         + "; ";
		}
	}
	return wrong;
}

// The display's automation status and value lines, below the parameter's name
// (AutomationEditorLayoutModControllable::renderAutomationEditorDisplayOLED()). A MIDI clip shows a CC's knob
// position, and everything else the value as its menu does (AutomationView::renderDisplay()).
std::string displayMisrendered(const Lane& lane, const std::array<int32_t, 2>& values, bool two) {
	static deluge::hid::display::oled_canvas::Canvas expected;
	expected.clear();
	int32_t y = OLED_MAIN_TOPMOST_PIXEL + (OLED_MAIN_HEIGHT_PIXELS == 64 ? 12 : 3) + 12;
	const int32_t status_y = y;
	expected.drawStringCentred(
	    l10n::get(lane.automated ? l10n::String::STRING_FOR_AUTOMATION_ON : l10n::String::STRING_FOR_AUTOMATION_OFF), y,
	    kTextSpacingX, kTextSpacingY);
	y += 12;
	const bool midi = !automationView.onArrangerView && lane.clip->output->type == OutputType::MIDI_OUT
	                  && lane.kind == params::Kind::MIDI;
	auto number = [&](int32_t knob) {
		return std::to_string(midi ? values.at(knob)
		                           : view.calculateKnobPosForDisplay(lane.kind, lane.id, values.at(knob)));
	};
	std::string text;
	if (!two) {
		text = number(0);
		expected.drawStringCentred(text.c_str(), y, kTextSpacingX, kTextSpacingY);
	}
	else {
		const std::string left = "L: " + number(0);
		const std::string right = "R: " + number(1);
		expected.drawString(left, 0, y, kTextSpacingX, kTextSpacingY);
		expected.drawStringAlignRight(right.c_str(), y, kTextSpacingX, kTextSpacingY);
		text = left + "  " + right;
	}
	auto& actual_image = deluge::hid::display::OLED::main.hackGetImageStore();
	auto& expected_image = expected.hackGetImageStore();
	for (int32_t row = status_y; row < OLED_MAIN_HEIGHT_PIXELS; ++row) {
		for (int32_t column = 0; column < OLED_MAIN_WIDTH_PIXELS; ++column) {
			const uint8_t bit = 1 << (row & 7);
			if ((actual_image[row >> 3][column] & bit) != (expected_image[row >> 3][column] & bit)) {
				return std::string("display not showing ") + (lane.automated ? "automated, " : "not automated, ") + text
				       + "; ";
			}
		}
	}
	return "";
}
} // namespace

std::string nameMisrendered(const char* name) {
	static deluge::hid::display::oled_canvas::Canvas expected;
	expected.clear();
	const int32_t name_y = OLED_MAIN_TOPMOST_PIXEL + (OLED_MAIN_HEIGHT_PIXELS == 64 ? 12 : 3);
	expected.drawStringCentredShrinkIfNecessary(name, name_y, kTextSpacingX, kTextSpacingY);
	auto& actual_image = deluge::hid::display::OLED::main.hackGetImageStore();
	auto& expected_image = expected.hackGetImageStore();
	// The name's line, down to the automation status below it.
	for (int32_t row = name_y; row < name_y + 12; ++row) {
		for (int32_t column = 0; column < OLED_MAIN_WIDTH_PIXELS; ++column) {
			const uint8_t bit = 1 << (row & 7);
			if ((actual_image[row >> 3][column] & bit) != (expected_image[row >> 3][column] & bit)) {
				return std::string("display not naming ") + name + "; ";
			}
		}
	}
	return "";
}

std::string misrendered(const std::vector<int32_t>& shown, const std::vector<int32_t>& cursors) {
	Lane lane;
	setUp(lane);
	const std::array<int32_t, 2> values = shownValues(lane, shown);
	return gridMisrendered(lane, cursors) + indicatorsMisrendered(lane, values)
	       + displayMisrendered(lane, values, shown.size() == 2);
}

std::string overviewMisrendered(const std::vector<std::array<int32_t, 2>>& automated) {
	std::string wrong;
	const Grid grid;
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		for (int32_t y = 0; y < kDisplayHeight; ++y) {
			const bool listed = std::ranges::find(automated, std::array<int32_t, 2>{x, y}) != automated.end();
			if ((grid.at(x, y) == PadLook::WHITE) != listed) {
				wrong +=
				    "pad (" + std::to_string(x) + ", " + std::to_string(y) + ") " + (listed ? "not " : "") + "white; ";
			}
		}
	}
	return wrong;
}
