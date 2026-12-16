/// @file
/// @brief #5459's automation view rows for a clip longer than a page and for undo (`main`'s AutomationViewTests at
///        2516a216c): each page drawn and shown apart, zooming out, pad selection's cursor through a scroll, a page
///        copied onto another, and each edit and length change undone and redone.

#include "definitions_cxx.hpp"
#include "model/song/song.h"
#include "support/automation_view_check.h"
#include "support/popup_capture.h"
#include "ui/scenes/automation/automation_scene.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "support/automation_ledger.h"
#include "upstream_5459/main_editor.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::test::upstream_5459;
namespace spec = deluge::ui::scenes::spec;

namespace {

/// @brief The synth's editor on the low-pass filter, the clip @p length ticks long, as `main`'s `ParamEditor` opens it.
void on_lpf(RootRun& run, int32_t length = 192) {
	main_clip(length);
	run.feed(deluge::ui::test::automation_ledger::editor(K::SYNTH));
	run.settle();
}

std::string misrendered(RootRun& run, const std::vector<int32_t>& shown = {},
                        const std::vector<int32_t>& cursors = {}) {
	run.settle();
	return av::misrendered(run.last, shown, cursors);
}

/// @brief The lane at each column's start from tick @p from on, at the rows' zoom (`main`'s `editor.steps(from)`).
std::array<int32_t, 16> steps_from(int32_t from) {
	std::array<int32_t, 16> out{};
	for (int32_t x = 0; x < 16; ++x) {
		out.at(x) = Shown::at(from + (x * 12));
	}
	return out;
}

/// @brief The horizontal encoder turned @p detents, the scroll's animation let finish (`main`'s `scroll`).
void scroll(RootRun& run, int8_t detents) {
	run.feed(Steps{}.turn(EncoderRole::Horizontal, detents));
	run.settle(1000);
}

/// @brief The horizontal encoder held and turned @p detents, the zoom's animation let finish (`main`'s `zoom`).
void zoom(RootRun& run, int8_t detents) {
	run.feed(Steps{}.hold(ButtonId::XEnc).turn(EncoderRole::Horizontal, detents).release(ButtonId::XEnc));
	run.settle(1000);
}

/// @brief BACK, or SHIFT and BACK, the console's text after it (`main`'s `undo` and `redo`).
std::string back(RootRun& run, bool shift) {
	const spec::PopupCapture consoles; // the capture in force, the last made
	run.feed(shift ? Steps{}.chord(ButtonId::Shift, ButtonId::Back) : Steps{}.tap(ButtonId::Back));
	run.settle(1000);
	std::string shown;
	for (const auto& event : consoles.events()) {
		if (event.kind == spec::PopupEvent::Kind::CONSOLE) {
			shown = event.text;
		}
	}
	return shown;
}

int32_t scroll_now() {
	return currentSong->persistentView.xScroll[NAVIGATION_CLIP];
}

int32_t zoom_now() {
	return static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
}

} // namespace

// clang-format off
describe upstream_5459_paging_undo("scenes/automation #5459's rows for a clip's pages and for undo", $ {
	it("ATwoPageClipsPagesAreDrawnAndShownApart", _ {
		RootRun run{K::SYNTH};
		on_lpf(run, 384);
		Steps first;
		for (uint8_t x = 0; x < 16; ++x) {
			first.pad(x, x % 8);
		}
		run.feed(first);
		const std::array<int32_t, 16> first_page = steps_from(0);
		scroll(run, 1);
		const int32_t scrolled = scroll_now();
		const std::string second_shown = misrendered(run);
		Steps second;
		for (uint8_t x = 0; x < 16; ++x) {
			second.pad(x, 7 - (x % 8));
		}
		run.feed(second);
		const std::array<int32_t, 16> second_page = steps_from(192);
		const std::string second_drawn = misrendered(run);
		scroll(run, 1);
		const int32_t past_end = scroll_now();
		scroll(run, -1);

		expect(scrolled).to_equal(192);
		expect(past_end).to_equal(192);
		expect(scroll_now()).to_equal(0);
		for (size_t x = 0; x < 16; ++x) {
			expect(first_page.at(x)).to_equal(av::kRowValues.at(x % 8));
			expect(second_page.at(x)).to_equal(av::kRowValues.at(7 - (x % 8)));
		}
		expect(steps_from(0)).to_equal(first_page);
		expect(second_shown).to_equal(std::string{});
		expect(second_drawn).to_equal(std::string{});
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("ZoomingOutShowsBothPagesOnOne", _ {
		RootRun run{K::SYNTH};
		on_lpf(run, 384);
		Steps first;
		for (uint8_t x = 0; x < 16; ++x) {
			first.pad(x, 2);
		}
		run.feed(first);
		scroll(run, 1);
		Steps second;
		for (uint8_t x = 0; x < 16; ++x) {
			second.pad(x, 6);
		}
		run.feed(second);
		scroll(run, -1);
		zoom(run, -1);
		const int32_t zoomed_out = zoom_now();
		const std::string out_shown = misrendered(run);
		zoom(run, 1);

		expect(zoomed_out).to_equal(24);
		expect(out_shown).to_equal(std::string{});
		expect(zoom_now()).to_equal(12);
		expect(scroll_now()).to_equal(0);
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("PadSelectionsCursorStaysOnItsColumnThroughAScroll", _ {
		RootRun run{K::SYNTH};
		on_lpf(run, 384);
		run.feed(pad_selection_toggle());
		run.feed(Steps{}.pad(5, 0));
		const int32_t first_page_step = Shown::at(60);
		scroll(run, 1);
		const int32_t second_page_step = Shown::at(192 + 60);
		run.feed(turns(EncoderRole::GoldLower, 6));
		run.settle();

		const sa::PadSelection chosen = selection();
		const auto* column = std::get_if<sa::Column>(&chosen);
		expect(column != nullptr ? int32_t{column->x} : -1).to_equal(5);
		expect(Shown::at(60)).to_equal(first_page_step);
		expect(Shown::at(192 + 60)).to_equal(second_page_step + 6);
		expect(misrendered(run, {5}, {5})).to_equal(std::string{});
	});

	it("APageCopiedPastesOntoAnother", _ {
		RootRun run{K::SYNTH};
		on_lpf(run, 384);
		Steps pads;
		for (uint8_t x = 0; x < 16; ++x) {
			pads.pad(x, (x * 3) % 8);
		}
		run.feed(pads);
		const std::array<int32_t, 16> first_page = steps_from(0);
		run.feed(Steps{}.chord(ButtonId::Learn, ButtonId::ModEnc0));
		scroll(run, 1);
		run.feed(Steps{}.hold(ButtonId::Shift).chord(ButtonId::Learn, ButtonId::ModEnc0).release(ButtonId::Shift));
		run.settle();

		expect(steps_from(192)).to_equal(first_page);
		expect(steps_from(0)).to_equal(first_page);
		expect(misrendered(run)).to_equal(std::string{});
	});

	it("EachEditIsUndoneAndRedone", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		std::array<std::array<int32_t, 16>, 5> states{};
		std::array<bool, 5> automated{};
		auto record = [&](size_t i) {
			run.settle();
			states.at(i) = Shown::steps();
			automated.at(i) = Shown::automated();
		};
		record(0);
		run.feed(Steps{}.pad(3, 5));
		record(1);
		run.feed(Steps{}.down(0, 0).down(15, 7).up(15, 7).up(0, 0));
		record(2);
		run.feed(Steps{}.down(6, 2).wait(kHoldMs).then(turns(EncoderRole::GoldLower, 9)).up(6, 2));
		record(3);
		run.feed(Steps{}.chord(ButtonId::Shift, ButtonId::ModEnc0));
		record(4);

		expect(automated[0]).to_be_false();
		expect(automated[3]).to_be_true();
		expect(automated[4]).to_be_false();
		for (size_t i = 4; i-- > 0;) {
			expect(back(run, false)).to_equal(std::string{"Undo"});
			expect(Shown::steps()).to_equal(states.at(i));
			expect(Shown::automated()).to_equal(automated.at(i));
			expect(misrendered(run)).to_equal(std::string{});
		}
		for (size_t i = 1; i <= 4; ++i) {
			expect(back(run, true)).to_equal(std::string{"Redo"});
			expect(Shown::steps()).to_equal(states.at(i));
			expect(Shown::automated()).to_equal(automated.at(i));
			expect(misrendered(run)).to_equal(std::string{});
		}
	});

	it("LengthChangesAreUndoneAndRedone", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		Steps pads;
		for (uint8_t x = 0; x < 16; ++x) {
			pads.pad(x, (x * 5) % 8);
		}
		run.feed(pads);
		const std::array<int32_t, 16> drawn = Shown::steps();
		run.feed(Steps{}.hold(ButtonId::Shift).turn(EncoderRole::Horizontal, -1).release(ButtonId::Shift));
		run.settle(1000);
		const int32_t shortened = getCurrentClip()->loopLength();
		run.feed(Steps{}.chord(ButtonId::Shift, ButtonId::XEnc));
		run.settle(1000);
		const int32_t doubled = getCurrentClip()->loopLength();
		(void)back(run, false);
		const int32_t undone_double = getCurrentClip()->loopLength();
		const std::string undone_double_shown = misrendered(run);
		(void)back(run, false);
		const int32_t undone_shorten = getCurrentClip()->loopLength();
		const std::array<int32_t, 16> drawn_again = Shown::steps();
		const std::string undone_shorten_shown = misrendered(run);
		(void)back(run, true);
		(void)back(run, true);

		expect(shortened).to_equal(180);
		expect(doubled).to_equal(360);
		expect(undone_double).to_equal(180);
		expect(undone_double_shown).to_equal(std::string{});
		expect(undone_shorten).to_equal(192);
		expect(drawn_again).to_equal(drawn);
		expect(undone_shorten_shown).to_equal(std::string{});
		expect(getCurrentClip()->loopLength()).to_equal(360);
		expect(misrendered(run)).to_equal(std::string{});
	});
	it("UndoInPadSelectionModeShowsTheSelectedPadsValue", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		run.feed(pad_selection_toggle());
		run.feed(Steps{}.pad(5, 0));
		const int32_t before = Shown::at(60);
		run.feed(turns(EncoderRole::GoldLower, 7));
		(void)back(run, false);
		const int32_t undone = Shown::at(60);
		const std::string undone_shown = misrendered(run, {5}, {5});
		(void)back(run, true);
		const int32_t redone = Shown::at(60);
		const std::string redone_shown = misrendered(run, {5}, {5});
		run.feed(Steps{}.down(2, 0).down(9, 0).up(9, 0).up(2, 0));
		run.settle();
		const int32_t two_before = Shown::at(24);
		run.feed(turns(EncoderRole::GoldLower, 6));
		(void)back(run, false);
		const int32_t two_undone = Shown::at(24);
		const std::string two_undone_shown = misrendered(run, {2, 9}, {2, 9});
		(void)back(run, true);

		expect(undone).to_equal(before);
		expect(undone_shown).to_equal(std::string{});
		expect(redone).to_equal(before + 7);
		expect(redone_shown).to_equal(std::string{});
		expect(two_undone).to_equal(two_before);
		expect(two_undone_shown).to_equal(std::string{});
		expect(Shown::at(24)).to_equal(two_before + 6);
		expect(misrendered(run, {2, 9}, {2, 9})).to_equal(std::string{});
	});
});
// clang-format on

DELUGE_SPEC(upstream_5459_paging_undo_spec, upstream_5459_paging_undo)
