/// @file
/// @brief The instrument clip view's frozen frames: every case of the instrument clip differential, stopped and
/// playing,
///        and each transition case's image, recorded from the legacy view when `INSTRUMENT_CLIP_ORACLE_OUT` names a
///        directory.
///
/// With the variable unset the spec does nothing; the differential's frozen legs and `clip_rows_spec` read the files
/// from `tests/golden/ui/instrument_clip_oracle/`. Every file is written again on each run.

#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/instrument_clip_ledger.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"

#include "gui/views/instrument_clip_view.h"
#include "hid/led/pad_leds.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "support/spec_main.h"

using namespace deluge::ui::test::instrument_clip_ledger;

namespace {

/// @brief Write @p frames to @p path, read them back as the frozen legs do, and answer the first way they do not read
///        back as recorded; empty when they do.
std::string write_frozen(const std::filesystem::path& path, const std::vector<diff::Frame>& frames) {
	const std::string text = diff::frozen_encode(frames);
	std::ofstream{path, std::ios::binary} << text;
	const std::optional<std::vector<diff::Frame>> read = diff::frozen_decode(text);
	if (!read) {
		return "does not decode";
	}
	if (read->size() != frames.size()) {
		return std::format("reads back {} frames of {}", read->size(), frames.size());
	}
	for (size_t i = 0; i < frames.size(); ++i) {
		if (const std::string_view d = diff::first_difference((*read)[i], frames[i], {}); !d.empty()) {
			return std::format("frame {} reads back with {}", i, d);
		}
	}
	return {};
}

/// @brief The legacy view's transition image of the current clip: its pads and sidebar, and the rows off the screen.
std::string legacy_transition_text() {
	for (auto& row : PadLEDs::imageStore) {
		std::ranges::fill(row, RGB{});
	}
	instrumentClipView.recalculateColours();
	(void)instrumentClipView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1],
	                                        false);
	(void)instrumentClipView.renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1]);
	instrumentClipView.fillOffScreenImageStores();
	return transition_text([](size_t y, size_t x) { return PadLEDs::imageStore[y][x]; });
}

} // namespace

// clang-format off
describe instrument_clip_oracles("scenes/instrument_clip the frozen frames of every case, from the legacy view", $ {
	it("records every case's frames and each transition case's image from the legacy view, when asked to", _ {
		const char* const out = std::getenv("INSTRUMENT_CLIP_ORACLE_OUT");
		if (out == nullptr || *out == '\0') {
			return; // `INSTRUMENT_CLIP_ORACLE_OUT=<dir>` writes the files
		}
		const std::filesystem::path dir{out};
		std::set<std::string> files;
		const QuantizeSettingGuard quantize;
		ic::RunPopups popups;
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::LegacySide legacy{rig, &popups};
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : cases()) {
				const diff::Case c{.name = run_name(lc.c.name, playing), .steps = lc.c.steps};
				const std::string file = diff::frozen_file_name(c.name);
				expect(files.insert(file).second).to_be_true(c.name + " has a file of its own");
				ic::configure(rig, lc.song, playing);
				expect(write_frozen(dir / file, diff::record(c, legacy))).to_equal(std::string{}, c.name);
			}
		}
		for (const TransitionCase& tc : kTransitionCases) {
			with_transition_case(tc, [&](InstrumentClip&) {
				const std::string file = transition_file_name(tc.name);
				expect(files.insert(file).second).to_be_true(file + " has a file of its own");
				expect(write_frozen(dir / file, {diff::Frame{.model = legacy_transition_text()}})).to_equal(std::string{}, file);
			});
		}
	});
});
// clang-format on

DELUGE_SPEC(freeze_instrument_clip_oracles_spec, instrument_clip_oracles)
