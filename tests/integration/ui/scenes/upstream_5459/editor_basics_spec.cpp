/// @file
/// @brief #5459's automation view rows for the editor as its documentation describes it (`main`'s
///        AutomationViewTests at 2516a216c: pads, long presses, the gold knobs, pad selection, shifting, copying and
///        pasting, deleting, the clip's length, choosing the param, cables, kits, MIDI and the arrangement), each a leg
///        named as `main`'s row, checking what the scene then shows (`automation_view::misrendered`) as the row does.

#include "gui/ui/shell_host/shell_host.h"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "modulation/params/param_targets.h"
#include "project/interpolation.h"
#include "project/param_address.h"
#include "support/automation_view_check.h"
#include "support/popup_capture.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/automation_edits.h"
#include "ui/scenes/bind/ports/automation_types.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "support/automation_ledger.h"
#include "upstream_5459/main_editor.h"

#include "cppspec.hpp"
#include "gui/ui/shell_host/automation_edits.h"
#include "gui/ui/shell_host/automation_facts.h"
#include "support/spec_main.h"

using namespace deluge::ui::test::upstream_5459;

namespace {

/// @brief The synth's editor on the low-pass filter, as `main`'s `ParamEditor` opens it.
void on_lpf(RootRun& run, K k = K::SYNTH, int32_t length = 192) {
	main_clip(length);
	run.feed(deluge::ui::test::automation_ledger::editor(k));
	run.settle();
}

/// @brief The synth's editor on @p target, chosen as the menu chooses it.
void on_param(RootRun& run, project::ParamTarget target) {
	main_clip();
	choose(target);
	run.settle();
}

std::string misrendered(RootRun& run, const std::vector<int32_t>& shown = {},
                        const std::vector<int32_t>& cursors = {}) {
	run.settle();
	return av::misrendered(run.last, shown, cursors);
}

} // namespace

// clang-format off
describe upstream_5459_editor_basics("scenes/automation #5459's rows for the editor as documented", $ {
	it("AParameterWithoutAutomationShowsDimly", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		expect(misrendered(run)).to_equal(std::string{});
		expect(Shown::automated()).to_be_false();
	});

	it("APadSetsItsStepToItsRowsValue", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		std::array<std::string, 8> held{};
		for (uint8_t y = 0; y < 8; ++y) {
			run.feed(Steps{}.down(2 * y, y));
			held.at(y) = misrendered(run, {2 * y});
			run.feed(Steps{}.up(2 * y, y));
		}
		const std::string released = misrendered(run);
		expect(Shown::automated()).to_be_true();
		for (int32_t y = 0; y < 8; ++y) {
			expect(Shown::at(2 * y * 12)).to_equal(av::kRowValues.at(y));
			expect(Shown::at((2 * y * 12) + 11)).to_equal(av::kRowValues.at(y));
			expect(held.at(y)).to_equal(std::string{});
		}
		expect(deluge::gui::shell_host::automation_facts().value_text(Shown::lane().address, 64, std::nullopt).left).to_equal(std::string{"50"});
		expect(released).to_equal(std::string{});
	});

	it("TwoPadsInAColumnSetItsStepBetweenThem", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		run.feed(Steps{}.down(4, 2).down(4, 6));
		const std::string held = misrendered(run, {4});
		run.feed(Steps{}.up(4, 6).up(4, 2));
		// Row 2's range starts at 33, row 6's ends at 112.
		expect(Shown::at(48)).to_equal((33 + 112) / 2);
		expect(held).to_equal(std::string{});
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("ARoutesPadsRunFromMinusFiftyToFifty", _ {
		RootRun run{K::SYNTH};
		on_param(run, lfo_to_pan());
		std::array<std::string, 8> held{};
		for (uint8_t y = 0; y < 8; ++y) {
			run.feed(Steps{}.down(y, y));
			held.at(y) = misrendered(run, {y});
			run.feed(Steps{}.up(y, y));
		}
		run.feed(Steps{}.down(10, 3).down(10, 4));
		const std::string middle_held = misrendered(run, {10});
		run.feed(Steps{}.up(10, 4).up(10, 3));
		for (int32_t y = 0; y < 8; ++y) {
			expect(Shown::at(y * 12)).to_equal(av::kCableRowValues.at(y));
			expect(held.at(y)).to_equal(std::string{});
		}
		const bind::AutomationFacts& facts = deluge::gui::shell_host::automation_facts();
		expect(facts.value_text(Shown::lane().address, -128 - 64, std::nullopt).left).to_equal(std::string{"-50"});
		expect(facts.value_text(Shown::lane().address, 128 - 64, std::nullopt).left).to_equal(std::string{"50"});
		expect(Shown::at(120)).to_equal(0);
		expect(middle_held).to_equal(std::string{});
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("AGoldKnobTurnsAHeldPadsStep", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		run.feed(Steps{}.pad(2, 3).pad(3, 3).pad(4, 3).down(3, 3).wait(kHoldMs).then(turns(EncoderRole::GoldUpper, 5)));
		const std::string held = misrendered(run, {3});
		run.feed(Steps{}.up(3, 3));
		expect(Shown::at(24)).to_equal(av::kRowValues[3]);
		expect(Shown::at(36)).to_equal(av::kRowValues[3] + 5);
		expect(Shown::at(48)).to_equal(av::kRowValues[3]);
		expect(held).to_equal(std::string{});
		expect(misrendered(run)).to_equal(std::string{});
	});
	it("ALongPressRampsSmoothlyWithInterpolation", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		const bool interpolating = RootRun::scene().interpolation();
		run.feed(Steps{}.down(0, 0).down(15, 7));
		const std::string held = misrendered(run, {0, 15});
		run.feed(Steps{}.up(15, 7).up(0, 0));
		const std::array<int32_t, 16> steps = Shown::steps();
		expect(interpolating).to_be_true();
		expect(Shown::at(0)).to_equal(0);
		expect(Shown::at(189)).to_equal(128);
		for (size_t x = 1; x < 16; ++x) {
			expect(steps.at(x)).to_be_greater_than(steps.at(x - 1));
		}
		// Halfway through a step, between its start and the next's.
		expect(Shown::at(90)).to_be_greater_than(steps.at(7));
		expect(Shown::at(90)).to_be_less_than(steps.at(8));
		expect(held).to_equal(std::string{});
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("ALongPressStepsWithoutInterpolation", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		run.feed(interpolation_toggle());
		const bool interpolating = RootRun::scene().interpolation();
		run.feed(Steps{}.down(0, 0).down(15, 7).up(15, 7).up(0, 0));
		const std::array<int32_t, 16> steps = Shown::steps();
		const int32_t halfway = Shown::at(90);
		run.feed(interpolation_toggle());
		expect(interpolating).to_be_false();
		expect(RootRun::scene().interpolation()).to_be_true();
		for (size_t x = 1; x < 16; ++x) {
			expect(steps.at(x)).to_be_greater_than(steps.at(x - 1));
		}
		expect(halfway).to_equal(steps.at(7));
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("ALongPressesGoldKnobsTurnItsEnds", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		run.feed(Steps{}.down(0, 0).down(15, 7).up(15, 7).wait(kHoldMs));
		run.feed(turns(EncoderRole::GoldLower, 10).then(turns(EncoderRole::GoldUpper, -10)));
		const std::string held = misrendered(run, {0, 15});
		const std::array<int32_t, 16> steps = Shown::steps();
		run.feed(Steps{}.up(0, 0));
		expect(Shown::at(0)).to_equal(10);
		expect(Shown::at(189)).to_equal(118);
		for (size_t x = 1; x < 16; ++x) {
			expect(steps.at(x)).not_().to_be_less_than(steps.at(x - 1));
		}
		expect(held).to_equal(std::string{});
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("AGoldKnobTurnsEveryStepOfAParameterWithoutAutomation", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		const int32_t before = Shown::at(0);
		run.feed(turns(EncoderRole::GoldLower, 8));
		const std::array<int32_t, 16> steps = Shown::steps();
		expect(Shown::automated()).to_be_false();
		for (const int32_t step : steps) {
			expect(step).to_equal(before + 8);
		}
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("PadSelectionModesShortcutEntersAndLeavesIt", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		run.feed(Steps{}.pad(5, 6).then(pad_selection_toggle()));
		const bool entered = RootRun::scene().pad_selection_mode();
		const std::string in_mode = misrendered(run, {0}, {0});
		run.feed(pad_selection_toggle());
		expect(entered).to_be_true();
		expect(RootRun::scene().pad_selection_mode()).to_be_false();
		expect(in_mode).to_equal(std::string{});
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("APadInPadSelectionModeSelectsItsStep", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		const std::array<int32_t, 16> before = Shown::steps();
		run.feed(pad_selection_toggle().pad(5, 7));
		const std::array<int32_t, 16> selected = Shown::steps();
		const std::string shown = misrendered(run, {5}, {5});
		run.feed(turns(EncoderRole::GoldLower, 4));
		expect(selected).to_equal(before);
		expect(Shown::at(60)).to_equal(before[5] + 4);
		expect(Shown::at(48)).to_equal(before[4]);
		expect(shown).to_equal(std::string{});
		expect(misrendered(run, {5}, {5})).to_equal(std::string{});
	});

	it("ALongPressInPadSelectionModeSelectsTwoPads", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		run.feed(Steps{}.down(0, 0).down(15, 7).up(15, 7).up(0, 0).then(pad_selection_toggle()));
		run.feed(Steps{}.down(2, 0).down(9, 0).up(9, 0).up(2, 0));
		const std::string two = misrendered(run, {2, 9}, {2, 9});
		run.feed(Steps{}.down(5, 0).wait(kHoldMs));
		const std::string querying = misrendered(run, {5}, {2, 9});
		run.feed(Steps{}.up(5, 0));
		const std::string queried = misrendered(run, {2, 9}, {2, 9});
		const bool still_two = std::holds_alternative<sa::Range>(selection());
		run.feed(Steps{}.pad(7, 0));
		expect(still_two).to_be_true();
		expect(std::holds_alternative<sa::Range>(selection())).to_be_false();
		expect(two).to_equal(std::string{});
		expect(querying).to_equal(std::string{});
		expect(queried).to_equal(std::string{});
		expect(misrendered(run, {7}, {7})).to_equal(std::string{});
	});

	it("ShiftingMovesOnlyTheShownParametersAutomation", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		Steps pads;
		for (uint8_t x = 0; x < 16; ++x) {
			pads.pad(x, x % 8);
		}
		run.feed(pads);
		const project::ParamAddress hpf = lane_of(*mp::kSoundParamShortcuts[kHpfX][kHpfY]);
		bind::AutomationEdits& edits = deluge::gui::shell_host::automation_edits();
		edits.write_region(hpf, {.pos = 0, .length = 12}, -64, project::Interpolation::step());
		edits.write_region(hpf, {.pos = 96, .length = 12}, 0, project::Interpolation::step());
		const bind::AutomationFacts& facts = deluge::gui::shell_host::automation_facts();
		const int32_t hpf_before = facts.knob_at(hpf, 100).value_or(-999);
		const std::array<int32_t, 16> before = Shown::steps();
		run.feed(shift_lane(1));
		const std::array<int32_t, 16> after = Shown::steps();
		for (size_t x = 0; x < 16; ++x) {
			expect(after.at(x)).to_equal(before.at((x + 15) % 16));
		}
		expect(facts.knob_at(hpf, 100).value_or(-999)).to_equal(hpf_before);
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("LearnAndAGoldKnobsPressCopyAndPasteAutomation", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		Steps pads;
		for (uint8_t x = 0; x < 16; ++x) {
			pads.pad(x, (x * 3) % 8);
		}
		run.feed(pads);
		const std::array<int32_t, 16> lpf = Shown::steps();
		run.feed(Steps{}.chord(ButtonId::Learn, ButtonId::ModEnc0));
		run.feed(Steps{}.hold(ButtonId::Shift).pad(kHpfX, kHpfY));
		const std::optional<project::ParamTarget> chosen = selected();
		run.feed(Steps{}.chord(ButtonId::Learn, ButtonId::ModEnc1).release(ButtonId::Shift));
		const std::array<int32_t, 16> hpf = Shown::steps();
		const std::string pasted = misrendered(run);
		run.feed(Steps{}.tap(ButtonId::AffectEntire));
		run.settle();
		expect(text_of(chosen)).to_equal(text_of(mp::kSoundParamShortcuts[kHpfX][kHpfY]));
		expect(hpf).to_equal(lpf);
		expect(pasted).to_equal(std::string{});
		expect(on_overview()).to_be_true();
		expect(av::overview_misrendered(run.last, {{kLpfX, kLpfY}, {kHpfX, kHpfY}})).to_equal(std::string{});
	});

	it("LearnAndTheHorizontalEncodersPressCopyAndPasteAutomation", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		Steps pads;
		for (uint8_t x = 0; x < 16; ++x) {
			pads.pad(x, (x * 5) % 8);
		}
		run.feed(pads);
		const std::array<int32_t, 16> lpf = Shown::steps();
		run.feed(Steps{}.chord(ButtonId::Learn, ButtonId::XEnc));
		run.feed(Steps{}.hold(ButtonId::Shift).pad(kHpfX, kHpfY).chord(ButtonId::Learn, ButtonId::XEnc).release(ButtonId::Shift));
		expect(Shown::steps()).to_equal(lpf);
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("ShiftAndAGoldKnobsPressDeleteAutomation", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		const int32_t clip_value = Shown::at(0);
		run.feed(Steps{}.pad(1, 2).pad(6, 5));
		const bool was_automated = Shown::automated();
		run.feed(Steps{}.chord(ButtonId::Shift, ButtonId::ModEnc0));
		expect(was_automated).to_be_true();
		expect(Shown::automated()).to_be_false();
		expect(Shown::at(0)).to_equal(clip_value);
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("TheHorizontalEncoderAndBackDeleteAutomation", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		const int32_t clip_value = Shown::at(0);
		run.feed(Steps{}.pad(1, 2).pad(6, 5).chord(ButtonId::XEnc, ButtonId::Back));
		expect(Shown::automated()).to_be_false();
		expect(Shown::at(0)).to_equal(clip_value);
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("ShiftAndTheHorizontalEncoderChangeTheClipsLength", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		run.feed(Steps{}.pad(3, 6).hold(ButtonId::Shift).turn(EncoderRole::Horizontal, -1).release(ButtonId::Shift));
		const int32_t shortened = getCurrentClip()->loopLength();
		const std::string short_shown = misrendered(run);
		run.feed(Steps{}.hold(ButtonId::Shift).turn(EncoderRole::Horizontal, 1).release(ButtonId::Shift));
		expect(shortened).to_equal(180);
		expect(getCurrentClip()->loopLength()).to_equal(192);
		expect(short_shown).to_equal(std::string{});
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("ShiftAndTheHorizontalEncodersPressDoubleTheClip", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		Steps pads;
		for (uint8_t x = 0; x < 16; ++x) {
			pads.pad(x, (x * 3) % 8);
		}
		run.feed(pads);
		const std::array<int32_t, 16> before = Shown::steps();
		const deluge::ui::scenes::spec::PopupCapture consoles; // the capture in force, the last made
		run.feed(Steps{}.chord(ButtonId::Shift, ButtonId::XEnc));
		// The grid zooms out to the doubled clip.
		run.settle(1000);
		const auto& events = consoles.events();
		expect(std::ranges::any_of(events, [](const auto& e) {
			return e.kind == deluge::ui::scenes::spec::PopupEvent::Kind::CONSOLE && e.text == "Clip multiplied";
		})).to_be_true();
		expect(getCurrentClip()->loopLength()).to_equal(384);
		for (int32_t x = 0; x < 16; ++x) {
			expect(Shown::at(x * 12)).to_equal(before.at(x));
			expect(Shown::at(192 + (x * 12))).to_equal(before.at(x));
		}
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("SelectAndShortcutPadsChooseTheParameter", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		const std::optional<project::ParamTarget> lpf = selected();
		run.feed(Steps{}.pad(2, 7).turn(EncoderRole::Select, 1));
		const std::optional<project::ParamTarget> turned_to = selected();
		const std::string turned = misrendered(run);
		run.feed(Steps{}.shift_pad(kLpfX, kLpfY));
		const std::optional<project::ParamTarget> chosen = selected();
		const std::string chosen_shown = misrendered(run);
		run.feed(Steps{}.tap(ButtonId::AffectEntire));
		run.settle();
		expect(text_of(turned_to)).not_().to_equal(text_of(lpf));
		expect(turned).to_equal(std::string{});
		expect(text_of(chosen)).to_equal(text_of(lpf));
		expect(chosen_shown).to_equal(std::string{});
		expect(on_overview()).to_be_true();
		expect(av::overview_misrendered(run.last, {{kLpfX, kLpfY}})).to_equal(std::string{});
	});

	it("AnOverviewPadOpensItsParameter", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		run.feed(Steps{}.tap(ButtonId::AffectEntire));
		run.settle();
		const bool overview = on_overview();
		run.feed(Steps{}.pad(kHpfX, kHpfY));
		expect(overview).to_be_true();
		expect(in_param_editor()).to_be_true();
		expect(text_of(selected())).to_equal(text_of(mp::kSoundParamShortcuts[kHpfX][kHpfY]));
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("AGoldKnobTurnsAHeldRoutesStep", _ {
		RootRun run{K::SYNTH};
		on_param(run, lfo_to_pan());
		run.feed(Steps{}.pad(3, 1).down(3, 1).wait(kHoldMs).then(turns(EncoderRole::GoldLower, -7)));
		const std::string held = misrendered(run, {3});
		run.feed(Steps{}.up(3, 1));
		expect(Shown::at(36)).to_equal(av::kCableRowValues[1] - 7);
		expect(held).to_equal(std::string{});
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("AKitsEditorEditsItsRowOrTheKit", _ {
		RootRun run{K::KIT};
		on_lpf(run, K::KIT);
		run.feed(Steps{}.down(4, 6));
		const std::string row_held = misrendered(run, {4});
		run.feed(Steps{}.up(4, 6));
		const std::string row_released = misrendered(run);
		const project::ParamAddress row_lpf = Shown::lane().address;
		const std::array<int32_t, 2> row_values{Shown::at(48), Shown::at(0)};
		// The kit's own params: its affect-entire on, the kit's low-pass filter chosen.
		static_cast<InstrumentClip*>(getCurrentClip())->affectEntire = true;
		run.settle();
		choose(*mp::kGlobalParamShortcuts[kLpfX][kLpfY]);
		run.settle();
		const bool on_kit = owner().source == bind::ParamSource::KitAffectEntire;
		run.feed(Steps{}.down(7, 2));
		const std::string kit_held = misrendered(run, {7});
		run.feed(Steps{}.up(7, 2));
		const std::string kit_released = misrendered(run);
		const std::array<int32_t, 2> kit_values{Shown::at(84), Shown::at(48)};
		static_cast<InstrumentClip*>(getCurrentClip())->affectEntire = false;
		run.settle();
		const bool row_untouched =
		    deluge::gui::shell_host::automation_facts().knob_at(row_lpf, 84).value_or(-999) + 64 == row_values[1];
		expect(on_kit).to_be_true();
		expect(row_values[0]).to_equal(av::kRowValues[6]);
		expect(row_held).to_equal(std::string{});
		expect(row_released).to_equal(std::string{});
		expect(kit_values[0]).to_equal(av::kRowValues[2]);
		expect(kit_values[1]).not_().to_equal(av::kRowValues[2]);
		expect(row_untouched).to_be_true();
		expect(kit_held).to_equal(std::string{});
		expect(kit_released).to_equal(std::string{});
	});

	it("AMidiClipsCCRunsToOneHundredAndTwentySeven", _ {
		RootRun run{K::MIDI};
		main_clip();
		run.feed(Steps{}.pad(kCc74X, kCc74Y));
		run.settle();
		run.feed(Steps{}.down(5, 7));
		const std::string top = misrendered(run, {5});
		run.feed(Steps{}.up(5, 7).down(6, 3));
		const std::string middle = misrendered(run, {6});
		run.feed(Steps{}.up(6, 3));
		expect(Shown::at(60)).to_equal(127);
		expect(Shown::at(72)).to_equal(av::kRowValues[3]);
		expect(top).to_equal(std::string{});
		expect(middle).to_equal(std::string{});
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("TheArrangementsEditorEditsTheSongsParameters", _ {
		RootRun run{K::ARRANGEMENT};
		main_arrangement(24);
		run.feed(deluge::ui::test::automation_ledger::editor(K::ARRANGEMENT));
		run.settle();
		run.feed(Steps{}.down(2, 5));
		const std::string held = misrendered(run, {2});
		run.feed(Steps{}.up(2, 5).down(0, 0).down(7, 7));
		const std::string long_press = misrendered(run, {0, 7});
		run.feed(Steps{}.up(7, 7).up(0, 0));
		expect(Shown::automated()).to_be_true();
		expect(Shown::at(0)).to_equal(0);
		expect(Shown::at(189)).to_equal(128);
		expect(held).to_equal(std::string{});
		expect(long_press).to_equal(std::string{});
		expect(misrendered(run)).to_equal(std::string{});
	});
	it("ShiftingTheSongsAutomationWrapsRoundTheArrangement", _ {
		RootRun run{K::ARRANGEMENT, false, arrangement_of_192};
		main_arrangement();
		run.feed(deluge::ui::test::automation_ledger::editor(K::ARRANGEMENT));
		run.settle();
		Steps pads;
		for (uint8_t x = 0; x < 16; ++x) {
			pads.pad(x, x % 8);
		}
		run.feed(pads);
		run.settle();
		const int32_t past_end = Shown::at(192);
		const std::array<int32_t, 16> before = Shown::steps();
		run.feed(shift_lane(1));
		const std::array<int32_t, 16> right = Shown::steps();
		const int32_t past_end_right = Shown::at(192);
		const std::string right_shown = misrendered(run);
		run.feed(shift_lane(-1));

		for (size_t x = 0; x < 16; ++x) {
			expect(right.at(x)).to_equal(before.at((x + 15) % 16));
		}
		expect(past_end_right).to_equal(past_end);
		expect(right_shown).to_equal(std::string{});
		expect(Shown::steps()).to_equal(before);
		expect(Shown::at(192)).to_equal(past_end);
		expect(misrendered(run)).to_equal(std::string{});
	});
});
// clang-format on

DELUGE_SPEC(upstream_5459_editor_basics_spec, upstream_5459_editor_basics)
