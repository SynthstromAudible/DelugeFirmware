/// @file
/// @brief The automation view's grid view and screens against the legacy automation view's own frames, where `main`
///        and `next`'s legacy draw alike: the same state on the automation rig rendered through legacy and through
///        `views::grid::automation` and `views::oled::value_editor`.
///
/// The views' unit goldens are literal frames transcribed from `main`'s renderers
/// (`tests/unit/ui/views/grid/views_grid_automation_spec.cpp`, `tests/unit/ui/views/oled/value_editor_spec.cpp`); this
/// captures each kind once from the live legacy view. The view's data is filled from what the legacy view shows (the
/// facts port's marks and lanes, which `automation_facts_spec` holds to legacy, and the note row's squares), and its
/// words are the ones legacy's screen draws. The pads compared are the main pads: the sidebar is the context's clip
/// or arrangement sidebar, drawn by its own view. Legacy's screen is drawn by its `renderDisplay`, which writes the
/// panel directly (its `renderOLED` is the clip minder's).

#include "support/automation_rig.h"
#include "unit/ui/gfx/support/pbm.h"
#include "unit/ui/widgets/support/frames.h"

#include "gui/l10n/l10n.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_helpers.h"
#include "hid/display/oled.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/param_address_for.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/note_spelling.h"
#include "model/song/song.h"
#include "modulation/params/param_targets.h"
#include "project/owner_plugin.h"
#include "ui/views/grid/automation.h"
#include "ui/views/oled/value_editor.h"
#include "util/string.h"

#include "cppspec.hpp"

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

#include "support/spec_main.h"

namespace am = deluge::ui::test::automation;
namespace diff = deluge::ui::test::differential;
namespace bind = deluge::ui::scenes::bind;
namespace project = deluge::project;
namespace params = deluge::modulation::params;
namespace vgrid = deluge::ui::views::grid;
namespace voled = deluge::ui::views::oled;
namespace wgrid = deluge::ui::widgets::grid;
namespace rigs = deluge::ui::test;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

using K = am::SongKind;

/// @brief The low-pass filter's frequency: a sound's shortcut, CC 119 on a MIDI clip.
constexpr uint8_t kLpfX = 8;
constexpr uint8_t kLpfY = 7;
/// @brief Pan, a bipolar param.
constexpr uint8_t kPanX = 6;
constexpr uint8_t kPanY = 3;
/// @brief SHIFT + this: pad-selection mode.
constexpr uint8_t kPadSelectionX = 0;
constexpr uint8_t kPadSelectionY = 7;
/// @brief The velocity shortcut: the note editor, from an audition.
constexpr uint8_t kVelocityX = 15;
constexpr uint8_t kVelocityY = 1;
constexpr uint8_t kAudition = 17;

/// @brief A live run into the legacy view, opened on the overview in its context.
struct LegacyRun {
	am::Rig rig;
	am::LegacySide side{rig};
	uint32_t at_ms = diff::kFirstFrameMs;
	diff::Frame last;

	explicit LegacyRun(K kind) : rig(kind) {
		side.enter();
		last = side.frame(at_ms);
	}
	void step(const diff::Step& step) {
		at_ms += 1;
		side.feed(step, at_ms);
		at_ms += step.wait_ms;
		last = side.frame(at_ms);
	}
	void pad(uint8_t x, uint8_t y) {
		step(diff::Step::pad(x, y, true));
		step(diff::Step::pad(x, y, false));
	}
	void shift_pad(uint8_t x, uint8_t y) {
		step(diff::Step::press(ButtonId::Shift, true));
		pad(x, y);
		step(diff::Step::press(ButtonId::Shift, false));
	}
	void to_overview() {
		step(diff::Step::press(ButtonId::Shift, true));
		step(diff::Step::press(ButtonId::Clip, true));
		step(diff::Step::press(ButtonId::Clip, false));
		step(diff::Step::press(ButtonId::Shift, false));
	}
	/// @brief The frame again, after a change to the model made outside a gesture.
	void refresh() { last = side.frame(at_ms); }
};

const bind::AutomationFacts& facts() {
	return deluge::gui::shell_host::automation_facts();
}

/// @brief The address of @p target on the view's lane owner in the current clip, as the view's stack names it.
std::optional<project::ParamAddress> legacy_address(project::OwnerPlugin plugin, project::ParamTarget target) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	const project::PluginParam param{.plugin = plugin, .target = target};
	ModelStackWithAutoParam* const stack = automationView.getModelStackWithParamForClip(
	    currentSong->setupModelStackWithCurrentClip(memory), getCurrentClip(), false, param);
	if (stack == nullptr) {
		return std::nullopt;
	}
	const std::optional<project::ParamAddress> owner = deluge::edits::ownerAddressFor(*stack);
	return owner ? std::optional{project::ParamAddress::of(owner->owner, param.target, owner->clip_id)} : std::nullopt;
}

/// @brief The clip view's navigation window.
bind::LaneWindow clip_window() {
	return {.x_scroll = currentSong->persistentView.xScroll[NAVIGATION_CLIP],
	        .x_zoom = static_cast<uint32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]),
	        .triplets_on = currentSong->persistentView.tripletsOn,
	        .triplets_level = currentSong->persistentView.tripletsLevel};
}

/// @brief The columns legacy's `renderUndefinedArea` greys for a length of @p length ticks.
vgrid::UndefinedArea legacy_undefined(int32_t length) {
	const bind::LaneWindow w = clip_window();
	const int32_t grey_start =
	    std::max(0, automationView.getSquareFromPos(length - 1, nullptr, w.x_scroll, w.x_zoom) + 1);
	vgrid::UndefinedArea area;
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		if (x >= grey_start || !automationView.isSquareDefined(x, w.x_scroll, w.x_zoom)) {
			area.columns.set(static_cast<size_t>(x));
		}
	}
	return area;
}

/// @brief Every main pad where the view's drawing of @p grid differs from @p legacy, a line each; and the main pads
///        legacy lit, through @p lit.
std::string pad_differences(const diff::Frame& legacy, const vgrid::AutomationGrid& grid, int32_t& lit) {
	rigs::GridRig r;
	vgrid::automation(r.frame, grid);
	std::string bad;
	lit = 0;
	for (uint8_t x = 0; x < kDisplayWidth; ++x) {
		for (uint8_t y = 0; y < kDisplayHeight; ++y) {
			const diff::Frame::Rgb want = legacy.pads[y][x];
			const RGB got = r.grid.at(x, y);
			lit += want == diff::Frame::Rgb{} ? 0 : 1;
			if (want.r != got.r || want.g != got.g || want.b != got.b) {
				bad += std::format("({},{}) legacy {},{},{} view {},{},{}\n", x, y, want.r, want.g, want.b, got.r,
				                   got.g, got.b);
			}
		}
	}
	return bad;
}

/// @brief The panel as legacy's `renderDisplay` leaves it.
std::string legacy_screen(int32_t knob_left = kNoSelection, int32_t knob_right = kNoSelection) {
	deluge::hid::display::OLED::clearMainImage();
	automationView.renderDisplay(knob_left, knob_right);
	return page_major_to_pbm(deluge::hid::display::OLED::main.bytes().data(), 128, 48);
}

/// @brief The view's screen on the shipped panel.
std::string view_screen(const voled::ValueEditor& screen) {
	rigs::Rig48 r;
	voled::value_editor(r.frame, screen);
	return r.pbm();
}

/// @brief The overview of @p kind's owner as the facts port marks it, a MIDI clip's CCs given.
vgrid::AutomationGrid overview_of(K kind) {
	const bind::LaneOwner owner = facts().owner_of(std::nullopt, kind == K::ARRANGEMENT);
	const bind::ShortcutMarks marks = facts().overview(owner);
	vgrid::AutomationGrid::Overview o;
	for (uint8_t x = 0; x < kDisplayWidth; ++x) {
		for (uint8_t y = 0; y < kDisplayHeight; ++y) {
			o.pads.marks[x][y] = static_cast<wgrid::ShortcutMark>(std::to_underlying(marks[x][y]));
			if (kind == K::MIDI) {
				o.pads.cc[x][y] = facts().midi_cc_at(x, y);
			}
		}
	}
	return {.body = o, .sidebar = vgrid::ClipSidebar{.macros = false, .cells = {}}};
}

/// @brief The note editor's row, the one last auditioned.
ModelStackWithNoteRow* editor_row(char* memory) {
	ModelStackWithTimelineCounter* const stack = currentSong->setupModelStackWithCurrentClip(memory);
	return static_cast<InstrumentClip*>(getCurrentClip())
	    ->getNoteRowOnScreen(deluge::gui::views::clip_selected_row_y(), stack);
}

/// @brief A note on the editor's row at @p pos, @p length long, at @p velocity.
void add_note(int32_t pos, int32_t length, int32_t velocity) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* const row = editor_row(memory);
	(void)row->getNoteRow()->attemptNoteAdd(pos, length, velocity, project::kProbabilityValueCount, project::Iterance{},
	                                        std::to_underlying(project::FillMode::OFF), row, nullptr);
}

} // namespace

// clang-format off
describe automation_views("scenes/automation the automation views against the legacy view's frames", ${
	it("draws a synth's overview, its low-pass filter automated, and the overview's line as legacy does", _ {
		LegacyRun run{K::SYNTH};
		run.pad(kLpfX, kLpfY);
		run.pad(4, 3);
		run.to_overview();
		expect(run.last.model).to_contain(std::string{" mode=o "});
		int32_t lit = 0;
		expect(pad_differences(run.last, overview_of(K::SYNTH), lit)).to_equal(std::string{});
		expect(lit).to_be_greater_than(1);
		expect(view_screen({voled::ValueEditor::Overview{
		           .text = deluge::l10n::get(deluge::l10n::String::STRING_FOR_AUTOMATION_OVERVIEW)}}))
		    .to_equal(legacy_screen());
	});

	it("draws a MIDI clip's overview in the CC gradient as legacy does", _ {
		LegacyRun run{K::MIDI};
		run.pad(kLpfX, kLpfY);
		run.pad(4, 3);
		run.to_overview();
		expect(run.last.model).to_contain(std::string{" mode=o "});
		int32_t lit = 0;
		expect(pad_differences(run.last, overview_of(K::MIDI), lit)).to_equal(std::string{});
		expect(lit).to_be_greater_than(100);
	});

	it("draws a kit with no row selected black, under the select-a-row popup, as legacy does", _ {
		LegacyRun run{K::KIT};
		static_cast<Kit*>(getCurrentClip()->output)->select_drum(nullptr);
		static_cast<InstrumentClip*>(getCurrentClip())->affectEntire = false;
		run.refresh();
		int32_t lit = 0;
		expect(pad_differences(run.last, overview_of(K::KIT), lit)).to_equal(std::string{});
		expect(lit).to_equal(0);
		expect(view_screen({voled::ValueEditor::SelectRow{
		           .text = deluge::l10n::get(deluge::l10n::String::STRING_FOR_SELECT_A_ROW_OR_AFFECT_ENTIRE)}}))
		    .to_equal(legacy_screen());
	});

	it("draws the editor at a bipolar param with the pad-selection cursor, and its three lines, as legacy does", _ {
		LegacyRun run{K::SYNTH};
		run.pad(kPanX, kPanY);
		run.pad(2, 6);
		run.pad(10, 1);
		run.shift_pad(kPadSelectionX, kPadSelectionY);
		run.pad(10, 4);
		expect(run.last.model).to_contain(std::string{" mode=p "}, std::string{" padsel=1 "});
		const project::ParamTarget pan = *params::kSoundParamShortcuts[kPanX][kPanY];
		const std::optional<project::ParamAddress> address = legacy_address(project::OwnerPlugin::INSTRUMENT, pan);
		expect(address.has_value()).to_be_true();
		if (!address) {
			return;
		}
		const std::optional<bind::LaneFacts> lane = facts().lane(*address, clip_window());
		expect(lane.has_value()).to_be_true();
		if (!lane) {
			return;
		}
		vgrid::AutomationGrid::Editor editor;
		for (size_t x = 0; x < vgrid::kAutomationColumns; ++x) {
			if (!lane->columns[x]) {
				editor.undefined.columns.set(x);
				continue;
			}
			const auto column = static_cast<int32_t>(x);
			editor.columns[x] = wgrid::AutomationData{
			    .knob_pos = lane->columns[x]->display,
			    .patch_cable = lane->shape == bind::LaneShape::CABLE_DEPTH,
			    .bipolar = lane->shape != bind::LaneShape::UNIPOLAR,
			    .automated = lane->automated,
			    .pad_selected = automationView.padSelectionOn
			                    && (column == automationView.leftPadSelectedX || column == automationView.rightPadSelectedX)};
		}
		int32_t lit = 0;
		expect(pad_differences(run.last, {.body = editor, .sidebar = vgrid::ClipSidebar{.macros = false, .cells = {}}},
		                       lit))
		    .to_equal(std::string{});
		expect(lit).to_be_greater_than(4);
		expect(automationView.leftPadSelectedX).to_equal(10, "the cursor's column");

		const std::string name = facts().label(*address).name;
		const char* const status = deluge::l10n::get(lane->automated ? deluge::l10n::String::STRING_FOR_AUTOMATION_ON
		                                                             : deluge::l10n::String::STRING_FOR_AUTOMATION_OFF);
		const bind::ValueText one = facts().value_text(*address, 20, std::nullopt);
		expect(view_screen({voled::ValueEditor::Param{.name = name, .status = status, .value = {.left = one.left, .right = {}}}}))
		    .to_equal(legacy_screen(20 + kKnobPosOffset));
		const bind::ValueText range = facts().value_text(*address, -40, 30);
		expect(view_screen({voled::ValueEditor::Param{
		           .name = name, .status = status, .value = {.left = range.left, .right = range.right.value_or("")}}}))
		    .to_equal(legacy_screen(-40 + kKnobPosOffset, 30 + kKnobPosOffset));
	});

	it("draws the note editor's head, tail and blurred squares, the undefined area and its three lines, as legacy "
	   "does", _ {
		LegacyRun run{K::SYNTH};
		const uint8_t row = am::ne::kNoteRows[0];
		run.step(diff::Step::pad(kAudition, row, true));
		run.pad(kVelocityX, kVelocityY);
		run.step(diff::Step::pad(kAudition, row, false));
		expect(run.last.model).to_contain(std::string{" mode=n "});
		const int32_t zoom = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
		// a tail: a note over squares 6 and 7; a blurred square: two notes in square 11, at the row's velocity
		add_note(6 * zoom, 2 * zoom, 60);
		add_note(11 * zoom, zoom / 2, 60);
		add_note(11 * zoom + zoom / 2, zoom / 2, 60);
		run.refresh();

		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* const stack = editor_row(memory);
		expect(stack->getNoteRowAllowNull()).not_().to_be_null();
		if (stack->getNoteRowAllowNull() == nullptr) {
			return;
		}
		SquareInfo squares[kDisplayWidth];
		stack->getNoteRow()->getRowSquareInfo(stack->getLoopLength(), squares);
		vgrid::AutomationGrid::Notes notes;
		int32_t heads = 0;
		int32_t tails = 0;
		int32_t blurred = 0;
		for (size_t x = 0; x < static_cast<size_t>(kDisplayWidth); ++x) {
			// every square's notes share one velocity, so legacy's average is main's highest
			const SquareInfo& s = squares[x];
			const wgrid::NoteSquare square = s.squareType == SQUARE_NOTE_HEAD ? wgrid::NoteSquare::Head
			                                 : s.squareType == SQUARE_NOTE_TAIL ? wgrid::NoteSquare::Tail
			                                 : s.squareType == SQUARE_BLURRED   ? wgrid::NoteSquare::Blurred
			                                                                    : wgrid::NoteSquare::None;
			heads += square == wgrid::NoteSquare::Head ? 1 : 0;
			tails += square == wgrid::NoteSquare::Tail ? 1 : 0;
			blurred += square == wgrid::NoteSquare::Blurred ? 1 : 0;
			notes.columns[x] = wgrid::VelocityData{.velocity = static_cast<uint8_t>(s.averageVelocity), .square = square};
		}
		notes.undefined = legacy_undefined(stack->getLoopLength());
		expect(heads).to_be_greater_than(0);
		expect(tails).to_be_greater_than(0);
		expect(blurred).to_be_greater_than(0);
		int32_t lit = 0;
		expect(pad_differences(run.last, {.body = notes, .sidebar = vgrid::ClipSidebar{.macros = false, .cells = {}}}, lit))
		    .to_equal(std::string{});
		expect(lit).to_be_greater_than(4);

		const std::string note = deluge::string::fromNoteCode(stack->getNoteRow()->getNoteCode(), nullptr, true, songSpelling());
		expect(view_screen({voled::ValueEditor::Note{.param = "Velocity", .note = note, .value = {.left = "80", .right = {}}}}))
		    .to_equal(legacy_screen(80));
		expect(view_screen({voled::ValueEditor::Note{.param = "Velocity", .note = note, .value = {.left = "L: 20", .right = "R: 100"}}}))
		    .to_equal(legacy_screen(20, 100));
	});
});
// clang-format on

DELUGE_SPEC(automation_views_spec, automation_views)
