/// @file
/// @brief `InstrumentClipScene` against the legacy `InstrumentClipView`, case by case, through the differential driver.
///
/// Each case (`support/instrument_clip_ledger.h`) names the completeness-ledger row it closed and the song it plays on,
/// and runs with the song stopped and again playing: against the live legacy view, and against its frames frozen in
/// `tests/golden/ui/instrument_clip_oracle/` (`freeze/instrument_clip_oracles_spec.cpp` writes them).

#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/instrument_clip_ledger.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"

#include "cppspec.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/spec_main.h"

using namespace deluge::ui::test::instrument_clip_ledger;

namespace {

/// @brief The cases the scene does not match yet, each with the port task that owes the match. An owed case must still
///        differ, so the task that makes it agree takes it off.
constexpr std::array<std::pair<std::string_view, std::string_view>, 0> kOwed{};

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

	it("matches the legacy view on every case, stopped and playing", _ {
		const QuantizeSettingGuard quantize;
		ic::RunPopups popups;
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::LegacySide legacy{rig, &popups};
		ic::SceneSide scene{rig, popups};
		each_run([&](const LedgerCase& lc, bool playing, const diff::Case& c) {
			ic::configure(rig, lc.song, playing);
			expect_agrees(self, lc, diff::report(c, diff::run(c, legacy, scene)));
		});
	});

	it("matches the legacy view on every case through the root view on the firmware's shell", _ {
		const QuantizeSettingGuard quantize;
		ic::RunPopups popups;
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::LegacySide legacy{rig, &popups};
		ic::ShimSide shim{rig, popups};
		each_run([&](const LedgerCase& lc, bool playing, const diff::Case& c) {
			ic::configure(rig, lc.song, playing);
			expect_agrees(self, lc, diff::report(c, diff::run(c, legacy, shim)));
		});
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

	it("agrees with legacy's frozen frames on every case on the scene's own shell", _ {
		const QuantizeSettingGuard quantize;
		ic::RunPopups popups;
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::SceneSide scene{rig, popups};
		each_run([&](const LedgerCase& lc, bool playing, const diff::Case& c) {
			const std::optional<std::vector<diff::Frame>> frames = frozen(diff::frozen_file_name(c.name));
			if (!frames) {
				return; // reported by the example before
			}
			ic::configure(rig, lc.song, playing);
			diff::FrozenSide legacy{*frames};
			expect_agrees(self, lc, diff::report(c, diff::run(c, legacy, scene)));
		});
	});

	it("pulses, blinks and flashes as legacy's frozen timer frames do, on the scene's own shell", _ {
		const QuantizeSettingGuard quantize;
		ic::RunPopups popups;
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::SceneSide scene{rig, popups};
		scene.keep_pads_under_ui();
		for (const TimerCase& tc : timer_cases()) {
			const std::optional<std::vector<diff::Frame>> frames = frozen(diff::frozen_file_name(tc.name));
			expect(frames.has_value()).to_be_true(tc.name + " is frozen");
			if (!frames) {
				continue;
			}
			ic::configure(rig, tc.song, false);
			diff::FrozenSide legacy{*frames};
			const diff::Case c = timer_run(tc);
			expect(diff::report(c, diff::run(c, legacy, scene))).to_equal(std::string{}, tc.name);
		}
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
			expect_agrees(self, lc, diff::report(c, diff::run(c, legacy, shim)));
		});
	});
});
// clang-format on

DELUGE_SPEC(instrument_clip_differential_spec, instrument_clip_differential)
