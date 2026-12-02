/// @file
/// @brief `session::SessionScene`'s playheads against fake facts (the grid's launch countdown, the rows' tick squares
/// and
///        the follow of a linear recording): legacy hands its tick squares to the PIC beside the pad
///        image, so the differential's frames never carry it.

#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/widgets/grid/columns.h"

#include "fakes.h"

#include "cppspec.hpp"

#include <optional>
#include <vector>

#include "support/spec_main.h"

using deluge::project::ClipAddress;
using deluge::project::TrackKind;
namespace bind = deluge::ui::scenes::bind;
namespace grid = deluge::ui::widgets::grid;

namespace {

/// @brief A grid session whose queued launch is @p countdown sixteenths away, the playhead setting @p enabled.
struct CountdownFacts final : bind::SessionFacts {
	std::optional<int32_t> countdown;
	bool enabled = true;
	[[nodiscard]] std::vector<bind::SessionClipFact> clips() const override { return {}; }
	[[nodiscard]] std::vector<uint32_t> grid_tracks() const override { return {}; }
	[[nodiscard]] std::optional<bind::SessionClipFact> clip_at(uint32_t, uint8_t) const override { return {}; }
	[[nodiscard]] bind::SectionFact section(uint8_t) const override { return {}; }
	[[nodiscard]] bind::RowImage row_image(ClipAddress) const override { return {}; }
	[[nodiscard]] bind::SessionScreen screen() const override { return {}; }
	[[nodiscard]] std::optional<int32_t> launch_countdown() const override { return countdown; }
	[[nodiscard]] bool arrangement_playing() const override { return false; }
	[[nodiscard]] bool session_playing() const override { return true; }
	[[nodiscard]] bool any_soloing() const override { return false; }
	[[nodiscard]] int32_t rows_scroll() const override { return 0; }
	[[nodiscard]] bool grid_layout() const override { return true; }
	[[nodiscard]] bind::GridSettings grid_settings() const override { return {.launch_playhead = enabled}; }
	[[nodiscard]] int32_t grid_scroll_x() const override { return 0; }
	[[nodiscard]] int32_t grid_scroll_y() const override { return 0; }
	[[nodiscard]] bind::SessionNavigation navigation() const override { return {}; }
	[[nodiscard]] bool transitioning() const override { return false; }
	[[nodiscard]] bind::RowPlay row_play(ClipAddress) const override { return {}; }
	[[nodiscard]] bool arm_flash_on() const override { return false; }
	[[nodiscard]] std::optional<deluge::project::ClipAddress> current_clip() const override { return std::nullopt; }
	[[nodiscard]] bool frontmost() const override { return true; }
	[[nodiscard]] TrackKind new_clip_kind(std::optional<TrackKind>) const override { return TrackKind::SYNTH; }
	[[nodiscard]] TrackKind new_track_kind(std::optional<TrackKind>) const override { return TrackKind::SYNTH; }
};

/// @brief Four clips on the rows, rows 0 to 3: one playing at the song's zoom, one recording without a clock, one
///        stopped, one whose position is off the screen's right edge; @p playhead_row says what each plays as.
struct RowsFacts final : bind::SessionFacts {
	std::array<bind::RowPlay, 4> plays{};
	bind::SessionNavigation nav{.clip = {.x_scroll = 0, .x_zoom = 48}, .max_zoom = 1 << 20, .max_length = 1 << 20};
	[[nodiscard]] std::vector<bind::SessionClipFact> clips() const override {
		std::vector<bind::SessionClipFact> out;
		for (uint32_t i = 0; i < plays.size(); ++i) {
			out.push_back(bind::SessionClipFact{.clip = ClipAddress{.clip_id = i + 1}, .output_id = i + 1});
		}
		return out;
	}
	[[nodiscard]] std::vector<uint32_t> grid_tracks() const override { return {}; }
	[[nodiscard]] std::optional<bind::SessionClipFact> clip_at(uint32_t, uint8_t) const override { return {}; }
	[[nodiscard]] bind::SectionFact section(uint8_t) const override { return {}; }
	[[nodiscard]] bind::RowImage row_image(ClipAddress) const override { return {}; }
	[[nodiscard]] bind::SessionScreen screen() const override { return {}; }
	[[nodiscard]] std::optional<int32_t> launch_countdown() const override { return {}; }
	[[nodiscard]] bool arrangement_playing() const override { return false; }
	[[nodiscard]] bool session_playing() const override { return true; }
	[[nodiscard]] bool any_soloing() const override { return false; }
	[[nodiscard]] int32_t rows_scroll() const override { return 0; }
	[[nodiscard]] bool grid_layout() const override { return false; }
	[[nodiscard]] bind::GridSettings grid_settings() const override { return {}; }
	[[nodiscard]] int32_t grid_scroll_x() const override { return 0; }
	[[nodiscard]] int32_t grid_scroll_y() const override { return 0; }
	[[nodiscard]] bind::SessionNavigation navigation() const override { return nav; }
	[[nodiscard]] bool transitioning() const override { return false; }
	[[nodiscard]] bind::RowPlay row_play(ClipAddress clip) const override { return plays.at(clip.clip_id - 1); }
	[[nodiscard]] bool arm_flash_on() const override { return false; }
	[[nodiscard]] std::optional<deluge::project::ClipAddress> current_clip() const override { return std::nullopt; }
	[[nodiscard]] bool frontmost() const override { return true; }
	[[nodiscard]] TrackKind new_clip_kind(std::optional<TrackKind>) const override { return TrackKind::SYNTH; }
	[[nodiscard]] TrackKind new_track_kind(std::optional<TrackKind>) const override { return TrackKind::SYNTH; }
};

/// @brief Each row's playhead column, bottom row first.
std::vector<int> columns(const deluge::ui::views::grid::Playhead& d) {
	std::vector<int> out;
	for (const grid::TickSquare& t : d.per_row) {
		out.push_back(t.col);
	}
	return out;
}

constexpr int kNone = grid::kNoTickSquare;

/// @brief Each row's playhead colour, bottom row first.
std::vector<int> colours(const deluge::ui::views::grid::Playhead& d) {
	std::vector<int> out;
	for (const grid::TickSquare& t : d.per_row) {
		out.push_back(static_cast<int>(t.colour));
	}
	return out;
}

} // namespace

// clang-format off
describe session_scene("scenes/session SessionScene's playheads", $ {
	it("counts down the top row over a queued launch's last sixteen sixteenths, and nowhere else", _ {
		CountdownFacts facts;
		bind::Ports ports{};
		ports.session = &facts;
		auto& scene = deluge::ui::scenes::session::session_scene();
		scene.set_ports(&ports);

		facts.countdown = 5;
		expect(columns(scene.present_playhead()))
		    .to_equal(std::vector<int>{kNone, kNone, kNone, kNone, kNone, kNone, kNone, 11});
		facts.countdown = 16;
		expect(columns(scene.present_playhead()))
		    .to_equal(std::vector<int>{kNone, kNone, kNone, kNone, kNone, kNone, kNone, 0});
		facts.countdown = 17;
		expect(columns(scene.present_playhead())).to_equal(std::vector<int>(8, kNone));
		facts.countdown = std::nullopt;
		expect(columns(scene.present_playhead())).to_equal(std::vector<int>(8, kNone));
		facts.countdown = 5;
		facts.enabled = false;
		expect(columns(scene.present_playhead())).to_equal(std::vector<int>(8, kNone));
		scene.set_ports(nullptr);
	});

	it("puts each row's tick square where its clip plays: a column of the song's zoom, the last column in red for a record with no clock, none stopped or off screen", _ {
		RowsFacts facts;
		facts.plays[0] = {.shown = true, .live_pos = 96};                                  // 96 / 48: column 2
		facts.plays[1] = {.shown = true, .tempoless = true, .recording_linearly = true}; // no clock: column 15, red
		facts.plays[2] = {};                                                               // stopped
		facts.plays[3] = {.shown = true, .live_pos = 48 * 20};                             // column 20: off screen
		bind::Ports ports{};
		ports.session = &facts;
		auto& scene = deluge::ui::scenes::session::session_scene();
		scene.set_ports(&ports);
		const deluge::ui::views::grid::Playhead d = scene.present_playhead();
		expect(columns(d)).to_equal(std::vector<int>{2, 15, kNone, kNone, kNone, kNone, kNone, kNone});
		expect(colours(d)[1]).to_equal(static_cast<int>(grid::TickColour::Red));
		expect(colours(d)[0]).to_equal(static_cast<int>(grid::TickColour::Normal));
		scene.set_ports(nullptr);
	});

	it("follows a linear recording onto the next screen, and goes back where it was when the recording ends", _ {
		RowsFacts facts;
		deluge::ui::scenes::bind::test::RecordingClipWrites writes;
		bind::Ports ports{};
		ports.session = &facts;
		ports.clip_writes = &writes;
		auto& scene = deluge::ui::scenes::session::session_scene();
		scene.set_ports(&ports);
		// Recording, its position just past the screen (column 16): the screen moves on a screen's width.
		facts.plays[0] = {.shown = true, .live_pos = 48 * 16, .recording_linearly = true};
		scene.tick(10);
		expect(writes.calls.size()).to_equal(size_t{1});
		expect(writes.calls.empty() ? int64_t{-1} : writes.calls.back().value).to_equal(int64_t{48 * 16});
		// The recording over: the screen goes back to where it started.
		facts.nav.clip.x_scroll = 48 * 16;
		facts.plays[0] = {.shown = true, .live_pos = 48 * 17};
		scene.tick(10);
		expect(writes.calls.size()).to_equal(size_t{2});
		expect(writes.calls.empty() ? int64_t{-1} : writes.calls.back().value).to_equal(int64_t{0});
		scene.set_ports(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(session_scene_spec, session_scene)
