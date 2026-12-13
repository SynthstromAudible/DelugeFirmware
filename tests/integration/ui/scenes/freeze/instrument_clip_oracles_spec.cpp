/// @file
/// @brief The instrument clip view's frozen frames: every case of the instrument clip differential, stopped and
///        playing; each transition case's image and its occupancy; each timer case's frames, the timer fired directly
///        as the harness never fires it; and a row's `renderRow` and `drawUndefinedArea` at two zooms. Recorded from
///        the legacy view when `INSTRUMENT_CLIP_ORACLE_OUT` names a directory.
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
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"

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
#include <tuple>
#include <utility>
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

/// @brief The transition image's occupancy beside it: its ten rows of eighteen, each pad's occupancy in hex.
std::string legacy_transition_occupancy_text() {
	std::string out;
	for (size_t y = 0; y < kDisplayHeight + 2; ++y) {
		for (size_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			out += std::format("{}{:02x}", x == 0 ? "" : " ", PadLEDs::occupancyMaskStore[y][x]);
		}
		out += '\n';
	}
	return out;
}

/// @brief Timer case @p tc's frames: its steps', then one after each firing of its timer.
std::vector<diff::Frame> record_timer(const TimerCase& tc, diff::Side& legacy) {
	std::vector<diff::Frame> frames = diff::record(tc.c, legacy);
	uint32_t at = diff::kFirstFrameMs + static_cast<uint32_t>(tc.c.steps.size());
	for (const diff::Step& step : tc.c.steps) {
		at += step.wait_ms;
	}
	for (int32_t i = 0; i < tc.fires; ++i) {
		switch (tc.timer) {
		case deluge::ui::test::instrument_clip_ledger::Timer::NotePulse:
			instrumentClipView.pulseSelectedNote();
			break;
		case deluge::ui::test::instrument_clip_ledger::Timer::RowBlink:
			instrumentClipView.blinkSelectedNoteRow();
			break;
		case deluge::ui::test::instrument_clip_ledger::Timer::RootFlash:
			instrumentClipView.flashDefaultRootNote();
			break;
		}
		at += 1;
		frames.push_back(legacy.frame(at));
	}
	return frames;
}

/// @brief A row's colours as `rrggbb`, a space between, and its occupancy in hex the same way.
std::string row_text(std::string_view label, const RGB* image, const uint8_t* occupancy) {
	std::string colours;
	std::string occupied;
	for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
		colours += std::format("{}{:02x}{:02x}{:02x}", x == 0 ? "" : " ", image[x].r, image[x].g, image[x].b);
		occupied += std::format("{}{:02x}", x == 0 ? "" : " ", occupancy[x]);
	}
	return std::format("{}: {}\n{} occupancy: {}\n", label, colours, label, occupied);
}

/// @brief The legacy row drawing at @p zoom (triplets at @p triplets_level when not 0) for a row with notes at ticks 0,
///        24 and 30, twelve long: `NoteRow::renderRow` alone and `Clip::drawUndefinedArea` alone, each into a clear
///        row, through the legacy view.
std::string legacy_render_text(uint32_t zoom, uint32_t triplets_level) {
	ne::Rig rig{ne::SongKind::SYNTH};
	auto& clip = *static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 0;
	currentSong->persistentView.xZoom[NAVIGATION_CLIP] = zoom;
	currentSong->persistentView.tripletsOn = triplets_level != 0;
	currentSong->persistentView.tripletsLevel = triplets_level;
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, &clip);
	ModelStackWithNoteRow* with_row = clip.getNoteRowOnScreen(ne::kNoteRows[0], stack);
	NoteRow& row = *with_row->getNoteRow();
	row.notes.clear();
	for (const int32_t pos : {0, 24, 30}) {
		(void)row.attemptNoteAdd(pos, 12, 100, project::kProbabilityValueCount, project::Iterance{},
		                         std::to_underlying(project::FillMode::OFF), with_row);
	}
	constexpr RGB kColour{200, 40, 120};
	const int32_t length = clip.loopLength();
	const bool triplets = triplets_level != 0;
	std::string out = std::format("length={} zoom={} triplets={}\n", length, zoom, triplets_level);
	RGB image[kDisplayWidth + kSideBarWidth]{};
	uint8_t occupancy[kDisplayWidth + kSideBarWidth]{};
	row.renderRow(&instrumentClipView, kColour, kColour.forTail(), kColour.forBlur(), image, occupancy, true,
	              static_cast<uint32_t>(length), true, kDisplayWidth, 0, zoom, 0, kDisplayWidth, false);
	out += row_text("row", image, occupancy);
	std::ranges::fill(image, RGB{});
	std::ranges::fill(occupancy, uint8_t{0});
	clip.drawUndefinedArea(0, zoom, length, image, occupancy, kDisplayWidth, &instrumentClipView, triplets);
	out += row_text("undefined area", image, occupancy);
	return out;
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
				const std::string occupancy = std::format("transition_occupancy_{}.txt", tc.name);
				expect(files.insert(occupancy).second).to_be_true(occupancy + " has a file of its own");
				expect(write_frozen(dir / occupancy, {diff::Frame{.model = legacy_transition_occupancy_text()}}))
				    .to_equal(std::string{}, occupancy);
			});
		}
		// The timers draw on the grid under the note editors, which the cases' frames leave out
		ic::LegacySide under_editors{rig, &popups};
		under_editors.keep_pads_under_ui();
		for (const TimerCase& tc : timer_cases()) {
			const std::string file = diff::frozen_file_name(tc.name);
			expect(files.insert(file).second).to_be_true(file + " has a file of its own");
			ic::configure(rig, tc.song, false);
			expect(write_frozen(dir / file, record_timer(tc, under_editors))).to_equal(std::string{}, file);
		}
		for (const auto& [name, zoom, level] : {std::tuple{"render_rows_zoom_24", 24U, 0U},
		                                        std::tuple{"render_rows_zoom_8_triplets_16", 8U, 16U}}) {
			const std::string file = std::format("{}.txt", name);
			expect(files.insert(file).second).to_be_true(file + " has a file of its own");
			expect(write_frozen(dir / file, {diff::Frame{.model = legacy_render_text(zoom, level)}})).to_equal(std::string{}, file);
		}
	});
});
// clang-format on

DELUGE_SPEC(freeze_instrument_clip_oracles_spec, instrument_clip_oracles)
