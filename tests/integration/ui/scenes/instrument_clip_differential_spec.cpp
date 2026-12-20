/// @file
/// @brief `InstrumentClipScene` against the legacy `InstrumentClipView`, case by case, through the differential driver.
///
/// Each case (`support/instrument_clip_ledger.h`) names the completeness-ledger row it closed and the song it plays on,
/// and runs with the song stopped and again playing against the legacy view's frames, frozen in
/// `tests/golden/ui/instrument_clip_oracle/` from upstream `main`'s view.

#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/instrument_clip_ledger.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::test::instrument_clip_ledger;

namespace {

/// @brief The cases the scene does not match yet, each with the port task that owes the match. An owed case must still
///        differ, so the task that makes it agree takes it off.
constexpr std::array<std::pair<std::string_view, std::string_view>, 0> kOwed{};

/// @brief The differences from the frozen frames the runs show for a named reason, each passed over as it is met.
constexpr auto kNamed = std::to_array<diff::NamedDifference>({
    // The guest's popup legacy raised again as the guest closed, handing it to its own display: the shell keeps it
    // over the root instead, as main's one display keeps it.
    {.run = "walk 1 (stopped)", .step = 50, .field = "popups", .legacy = "popup Select Note"},
    {.run = "walk 1 (playing)", .step = 50, .field = "popups", .legacy = "popup Select Note"},
    // One popup slot, as main has: the frozen frames kept the shell's popup over a cancel that took down only legacy's
    // own slot. The shortcut's message goes with the audition's release here, as on main.
    {.run = "walk 6 (stopped)", .step = 19, .field = "popups", .legacy = "popup Feature not (yet?) implemented"},
    {.run = "walk 6 (playing)", .step = 19, .field = "popups", .legacy = "popup Feature not (yet?) implemented"},
    // The cancel legacy made with `OLED::removePopup()`, which the frozen frames could not record: the auditions'
    // end (an empty row's release, a held row scrolled off) and the drum creator's release take the note popup down.
    {.run = "drum_creator_choose (stopped)", .step = 6, .field = "popups", .scene = "cancel"},
    {.run = "drum_creator_choose (playing)", .step = 6, .field = "popups", .scene = "cancel"},
    {.run = "kit_audition_empty_row (stopped)", .step = 2, .field = "popups", .scene = "cancel"},
    {.run = "kit_audition_empty_row (playing)", .step = 2, .field = "popups", .scene = "cancel"},
    {.run = "walk 3 (stopped)", .step = 21, .field = "popups", .scene = "cancel"},
    // A velocity turn's first detent edits only while the note's own popup is up, not under any popup as main's
    // `display->hasPopup()` read has it: here another popup is up, so the detent shows the velocity.
    {.run = "walk 5 (stopped)", .step = 11, .field = "pads", .lasts = true},
    {.run = "walk 5 (playing)", .step = 11, .field = "pads", .lasts = true},
    {.run = "walk 7 (stopped)", .step = 84, .field = "pads", .lasts = true},
    {.run = "walk 7 (playing)", .step = 84, .field = "pads", .lasts = true},
    // A type change, a preset step and a new instrument are undo steps (TRACK_EDIT, 33) where legacy cleared the
    // history (P5-5 2b-ii-b): the history holds the steps before it and the change from there on.
    {.run = "output_to_midi_then_cv (stopped)",
	 .step = 1,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "walk 2 (stopped)", .step = 78, .field = "model", .legacy = "undo=0", .scene = "undo=7", .steps_added = 7},
    {.run = "walk 3 (stopped)", .step = 100, .field = "model", .legacy = "undo=0", .scene = "undo=8", .steps_added = 8},
    {.run = "output_to_midi_then_cv (playing)",
	 .step = 1,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=1",
	 .steps_added = 1},
    {.run = "walk 2 (playing)", .step = 78, .field = "model", .legacy = "undo=0", .scene = "undo=7", .steps_added = 7},
    {.run = "walk 3 (playing)", .step = 100, .field = "model", .legacy = "undo=0", .scene = "undo=8", .steps_added = 8},
    {.run = "output_to_midi_then_cv (stopped)",
	 .step = 4,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=2",
	 .steps_added = 1},
    {.run = "walk 2 (stopped)", .step = 81, .field = "model", .legacy = "undo=0", .scene = "undo=8", .steps_added = 1},
    {.run = "output_to_midi_then_cv (playing)",
	 .step = 4,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=2",
	 .steps_added = 1},
    {.run = "walk 2 (playing)", .step = 81, .field = "model", .legacy = "undo=0", .scene = "undo=8", .steps_added = 1},
    {.run = "walk 2 (stopped)",
	 .step = 135,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=15",
	 .steps_added = 7},
    {.run = "walk 2 (playing)",
	 .step = 135,
	 .field = "model",
	 .legacy = "undo=0",
	 .scene = "undo=15",
	 .steps_added = 7},
    // A preset step back to where the run started is the run's undo here (spec decision 7), where legacy read the
    // preset again and cleared the history: the histories part for good.
    {.run = "walk 2 (stopped)", .step = 166, .field = "model", .lasts = true},
    {.run = "walk 2 (playing)", .step = 166, .field = "model", .lasts = true},
});

/// @brief Expect @p report, a run of @p lc, empty; for an owed case, not empty. @p self is the example's.
void expect_agrees(auto& self, const LedgerCase& lc, const std::string& report) {
	const auto* owed =
	    std::ranges::find(kOwed, std::string_view{lc.c.name}, &std::pair<std::string_view, std::string_view>::first);
	if (owed != kOwed.end()) {
		expect(report).not_().to_equal(std::string{}, std::format("{} is owed by {}", lc.c.name, owed->second));
		return;
	}
	expect(report).to_equal(std::string{});
}

/// @brief Every case of the ledger, stopped and playing, as the runs name them.
template <typename Each>
void each_run(Each each) {
	for (const bool playing : {false, true}) {
		for (const LedgerCase& lc : cases()) {
			each(lc, playing, diff::Case{.name = run_name(lc.c.name, playing), .steps = lc.c.steps, .mask = lc.c.mask});
		}
	}
}

} // namespace

// clang-format off
describe instrument_clip_differential("scenes/instrument_clip InstrumentClipScene against InstrumentClipView", $ {
	it("names a ledger row for every case, each from 1 to 21", _ {
		for (const LedgerCase& lc : cases()) {
			expect(lc.ledger_row).to_be_between(1, 21, CppSpec::Matchers::RangeMode::inclusive, lc.c.name);
		}
	});

	it("has every case frozen, stopped and playing, a frame before the first step and one after each", _ {
		each_run([&](const LedgerCase&, bool, const diff::Case& c) {
			const std::optional<std::vector<diff::Frame>> read = frozen(diff::frozen_file_name(c.name));
			expect(read.has_value()).to_be_true(c.name + " is frozen");
			if (read) {
				expect(read->size()).to_equal(c.steps.size() + 1, c.name);
			}
		});
	});

	it("pulses, blinks and flashes as legacy's frozen timer frames do, through the root view on the firmware's shell", _ {
		const QuantizeSettingGuard quantize;
		ic::RunPopups popups;
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::ShimSide shim{rig, popups};
		shim.keep_pads_under_ui();
		for (const TimerCase& tc : timer_cases()) {
			const std::optional<std::vector<diff::Frame>> frames = frozen(diff::frozen_file_name(tc.name));
			if (!frames) {
				continue; // reported by the example before
			}
			ic::configure(rig, tc.song, false);
			diff::FrozenSide legacy{*frames};
			const diff::Case c = timer_run(tc);
			expect(diff::report(c, diff::run(c, legacy, shim))).to_equal(std::string{}, tc.name);
		}
	});

	it("agrees with legacy's frozen frames on every case through the root view on the firmware's shell", _ {
		const QuantizeSettingGuard quantize;
		ic::RunPopups popups;
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::ShimSide shim{rig, popups};
		each_run([&](const LedgerCase& lc, bool playing, const diff::Case& c) {
			const std::optional<std::vector<diff::Frame>> frames = frozen(diff::frozen_file_name(c.name));
			if (!frames) {
				return; // reported by the example before
			}
			ic::configure(rig, lc.song, playing);
			diff::FrozenSide legacy{*frames};
			expect_agrees(self, lc, diff::report_named(c, diff::run_named(c, legacy, shim, kNamed)));
		});
	});
});
// clang-format on

DELUGE_SPEC(instrument_clip_differential_spec, instrument_clip_differential)
