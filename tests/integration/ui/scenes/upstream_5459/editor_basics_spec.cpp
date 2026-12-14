/// @file
/// @brief #5459's automation view rows for the editor as its documentation describes it (`main`'s
///        AutomationViewTests at 2516a216c: pads, long presses, the gold knobs, pad selection, shifting, copying and
///        pasting, deleting, the clip's length, choosing the param, cables, kits, MIDI and the arrangement), each a leg
///        named as `main`'s row, checking what the scene then shows (`automation_view::misrendered`) as the row does.

#include "model/clip/instrument_clip.h"
#include "project/interpolation.h"
#include "upstream_5459/main_editor.h"

#include "cppspec.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <variant>
#include <vector>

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

});
// clang-format on

DELUGE_SPEC(upstream_5459_editor_basics_spec, upstream_5459_editor_basics)
