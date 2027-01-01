/// @file
/// @brief `session::SessionScene`'s playheads against fake facts (the grid's launch countdown, the rows' tick squares
/// and
///        the follow of a linear recording): legacy hands its tick squares to the PIC beside the pad
///        image, so the differential's frames never carry it.

#include "project/clip_address.h"
#include "project/launch_style.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "support/fake_song_ports.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/launch_actions.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/preset_load.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/services/peak_retry.h"
#include "ui/scenes/session/session_scene.h"

#include "fakes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.widgets.core.frame_context;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.repaint_gate;
import deluge.ui.widgets.grid.columns;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.waveform;
import deluge.ui.views.grid.playhead;
import deluge.ui.shell.profile;
import deluge.ui.shell.profiles.deluge;
import deluge.ui.shell.scene;

using deluge::project::ClipAddress;
using deluge::project::TrackKind;
namespace bind = deluge::ui::scenes::bind;
namespace grid = deluge::ui::widgets::grid;

namespace {

/// @brief A grid session whose queued launch is @p countdown sixteenths away, the playhead setting @p enabled.
/// @brief Launch actions that count `cancel_arming`, and do nothing else.
struct CancelCountingLaunch final : bind::LaunchActions {
	int cancels = 0;
	void toggle(ClipAddress, bool) override {}
	void solo(ClipAddress, bool) override {}
	void toggle_record_arm(ClipAddress) override {}
	bool arming_view_press(ClipAddress) override { return false; }
	void arm_section(uint8_t) override {}
	void start_section(uint8_t, bool) override {}
	bool cycle_clip_section(ClipAddress) override { return true; }
	void set_section_repeats(uint8_t, int32_t) override {}
	void next_section_command(int8_t) override {}
	void cancel_arming() override { ++cancels; }
	void set_launch_style(ClipAddress, deluge::project::LaunchStyle) override {}
	void loop_command(bool) override {}
	void disarm(ClipAddress) override {}
	void switch_to_session() override {}
	void mute_in_arrangement(deluge::project::TrackId) override {}
	void solo_in_arrangement(deluge::project::TrackId) override {}
	void arm_track(deluge::project::TrackId) override {}
};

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
	[[nodiscard]] bool any_armed() const override { return false; }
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
	mutable int clips_asked = 0; ///< how many times `clips` was asked
	[[nodiscard]] std::vector<bind::SessionClipFact> clips() const override {
		++clips_asked;
		std::vector<bind::SessionClipFact> out;
		for (uint32_t i = 0; i < plays.size(); ++i) {
			out.push_back(bind::SessionClipFact{.clip = ClipAddress{.clip_id = i + 1}, .output_id = i + 1});
		}
		return out;
	}
	[[nodiscard]] std::vector<uint32_t> grid_tracks() const override { return {}; }
	[[nodiscard]] std::optional<bind::SessionClipFact> clip_at(uint32_t, uint8_t) const override { return {}; }
	[[nodiscard]] bind::SectionFact section(uint8_t) const override { return {}; }
	bool loading = false;                      ///< every row's samples still loading
	std::optional<bind::RowWaveform> waveform; ///< every row's waveform, when set
	[[nodiscard]] bind::RowImage row_image(ClipAddress) const override {
		return {.complete = !loading, .waveform = waveform};
	}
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
	[[nodiscard]] bool any_armed() const override { return false; }
	[[nodiscard]] bool arm_flash_on() const override { return false; }
	[[nodiscard]] std::optional<deluge::project::ClipAddress> current_clip() const override { return std::nullopt; }
	bool is_frontmost = true; ///< what `frontmost` answers
	[[nodiscard]] bool frontmost() const override { return is_frontmost; }
	[[nodiscard]] TrackKind new_clip_kind(std::optional<TrackKind>) const override { return TrackKind::SYNTH; }
	[[nodiscard]] TrackKind new_track_kind(std::optional<TrackKind>) const override { return TrackKind::SYNTH; }
};

/// @brief A rows session whose clips a spec changes as loads land.
struct LandingFacts final : bind::SessionFacts {
	std::vector<bind::SessionClipFact> list;
	[[nodiscard]] std::vector<bind::SessionClipFact> clips() const override { return list; }
	[[nodiscard]] std::vector<uint32_t> grid_tracks() const override { return {}; }
	[[nodiscard]] std::optional<bind::SessionClipFact> clip_at(uint32_t, uint8_t) const override { return {}; }
	[[nodiscard]] bind::SectionFact section(uint8_t) const override { return {}; }
	[[nodiscard]] bind::RowImage row_image(ClipAddress) const override { return {}; }
	[[nodiscard]] bind::SessionScreen screen() const override { return {}; }
	[[nodiscard]] std::optional<int32_t> launch_countdown() const override { return {}; }
	[[nodiscard]] bool arrangement_playing() const override { return false; }
	[[nodiscard]] bool session_playing() const override { return false; }
	[[nodiscard]] bool any_soloing() const override { return false; }
	[[nodiscard]] int32_t rows_scroll() const override { return 0; }
	[[nodiscard]] bool grid_layout() const override { return false; }
	[[nodiscard]] bind::GridSettings grid_settings() const override { return {}; }
	[[nodiscard]] int32_t grid_scroll_x() const override { return 0; }
	[[nodiscard]] int32_t grid_scroll_y() const override { return 0; }
	[[nodiscard]] bind::SessionNavigation navigation() const override { return {}; }
	[[nodiscard]] bool transitioning() const override { return false; }
	[[nodiscard]] bind::RowPlay row_play(ClipAddress) const override { return {}; }
	[[nodiscard]] bool any_armed() const override { return false; }
	[[nodiscard]] bool arm_flash_on() const override { return false; }
	[[nodiscard]] std::optional<deluge::project::ClipAddress> current_clip() const override { return std::nullopt; }
	[[nodiscard]] bool frontmost() const override { return true; }
	[[nodiscard]] TrackKind new_clip_kind(std::optional<TrackKind>) const override { return TrackKind::SYNTH; }
	[[nodiscard]] TrackKind new_track_kind(std::optional<TrackKind>) const override { return TrackKind::SYNTH; }
};

/// @brief Session edits whose every new clip waits on a preset read (`EditRefusal::Pending`), as a synth's does.
struct PendingEdits final : bind::SessionEdits {
	using Made = std::expected<ClipAddress, bind::EditRefusal>;
	Made create_clip(TrackKind, bind::ClipPlace) override { return std::unexpected(bind::EditRefusal::Pending); }
	Made clone_clip(ClipAddress, bind::ClipPlace) override { return std::unexpected(bind::EditRefusal::Pending); }
	Made create_grid_track(TrackKind, uint8_t) override { return std::unexpected(bind::EditRefusal::Pending); }
	Made create_clip_in_track(uint32_t, uint8_t) override { return std::unexpected(bind::EditRefusal::Pending); }
	std::expected<void, bind::EditRefusal> remove_clip(ClipAddress) override { return {}; }
	std::expected<void, bind::EditRefusal> delete_clip(ClipAddress) override { return {}; }
	Made convert_to_audio(ClipAddress) override { return std::unexpected(bind::EditRefusal::Pending); }
	Made pending_overdub(ClipAddress, int32_t, bool) override { return std::unexpected(bind::EditRefusal::Pending); }
	std::expected<bind::ArrangementPlacement, bind::EditRefusal> insert_into_arrangement(ClipAddress, int32_t,
	                                                                                     int32_t) override {
		return std::unexpected(bind::EditRefusal::Pending);
	}
	void show_layout(bool) override {}
	void focus_clip(std::optional<ClipAddress>) override {}
	bool record_arrangement() override { return false; }
	bool end_arrangement_record() override { return false; }
	void toggle_affect_entire() override {}
	bool transpose(int8_t, bool) override { return true; }
	void shift_clip_colour(ClipAddress, int8_t) override {}
	bool move_clip(ClipAddress, int8_t) override { return false; }
	void set_layout(bool) override {}
	void scroll_grid(int32_t, int32_t) override {}
	void set_rows_scroll(int32_t) override {}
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
describe session_scene_landing("scenes/session SessionScene's rows new track", $ {
	it("gives the press up once the load ends with no clip where it was pressed, though another new track's clip exists", _ {
		LandingFacts facts;
		facts.list = {bind::SessionClipFact{.clip = ClipAddress{.clip_id = 1}, .output_id = 1},
		              bind::SessionClipFact{.clip = ClipAddress{.clip_id = 2}, .output_id = 2}};
		PendingEdits edits;
		deluge::ui::scenes::spec::FakePresetLoad load;
		bind::Ports ports{};
		ports.session = &facts;
		ports.session_edits = &edits;
		ports.preset_load = &load;
		auto& scene = deluge::ui::scenes::session::session_scene();
		scene.set_ports(&ports);
		(void)scene.on_enter(deluge::ui::shell::SceneId{});
		// An empty row (index 2) pressed: a synth whose preset is being read.
		load.running = bind::PresetLoadOutcome{};
		const deluge::ui::shell::UiContext ctx{{}, {}, false, false, 100, deluge::ui::shell::deluge_profile()};
		(void)scene.handle(deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Pad, .x = 0, .y = 2,
		                                              .velocity = 64, .on = true},
		                   ctx);
		expect(scene.next_timer().has_value()).to_be_true(); // it waits on the load
		// The load over with nothing made where it was pressed (`completeNewTrack`'s refusal), while a clip on another
		// new track sits higher up: the clip at index 2 is an old track's.
		load.running.reset();
		facts.list.insert(facts.list.begin(), bind::SessionClipFact{.clip = ClipAddress{.clip_id = 9}, .output_id = 9});
		scene.tick(50);
		expect(scene.next_timer().has_value()).to_be_false(); // nothing left to wait for
		scene.set_ports(nullptr);
	});
});

describe session_scene_select("scenes/session SessionScene's select press", $ {
	it("cancels a queued launch without opening the song's menu, which the next press opens (main #5422)", _ {
		CountdownFacts facts;
		CancelCountingLaunch launch;
		bind::test::RecordingRootViews views;
		bind::Ports ports{};
		ports.session = &facts;
		ports.launch = &launch;
		ports.root_views = &views;
		auto& scene = deluge::ui::scenes::session::session_scene();
		scene.set_ports(&ports);
		const deluge::ui::shell::UiContext ctx{{}, {}, false, false, 100, deluge::ui::shell::deluge_profile()};
		const deluge::ui::shell::UiEvent select{.kind = deluge::ui::shell::UiEvent::Kind::Button, .on = true,
		                                        .button = deluge::ui::shell::ButtonId::SelectEnc};

		facts.countdown = 5;
		(void)scene.handle(select, ctx);
		expect(launch.cancels).to_equal(1);
		expect(views.calls).to_equal(std::vector<std::string>{});

		facts.countdown = std::nullopt;
		(void)scene.handle(select, ctx);
		expect(launch.cancels).to_equal(1);
		expect(views.calls).to_equal(std::vector<std::string>{"song menu"});
		scene.set_ports(nullptr);
	});
});

describe session_scene_stem_export("scenes/session SessionScene during a clip stem export", $ {
	// `origin/main:src/deluge/gui/views/session_view.cpp` `SessionView::buttonAction`: every button but BACK is taken
	// and does nothing while the export runs, and BACK offers its cancel.
	it("offers the export's cancel on BACK and takes every other button, doing nothing, while one runs", _ {
		CountdownFacts facts;
		bind::test::RecordingRootViews views;
		bind::test::FakeAudioFacts audio;
		bind::Ports ports{};
		ports.session = &facts;
		ports.root_views = &views;
		ports.audio = &audio;
		auto& scene = deluge::ui::scenes::session::session_scene();
		scene.set_ports(&ports);
		const deluge::ui::shell::UiContext ctx{{}, {}, false, false, 100, deluge::ui::shell::deluge_profile()};
		const auto press = [](deluge::ui::shell::ButtonId b) {
			return deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Button, .on = true, .button = b};
		};

		audio.export_progress = bind::StemExportProgress{.done = 0, .total = 4};
		for (const deluge::ui::shell::ButtonId b :
		     {deluge::ui::shell::ButtonId::Keyboard, deluge::ui::shell::ButtonId::Clip,
		      deluge::ui::shell::ButtonId::SelectEnc, deluge::ui::shell::ButtonId::Play}) {
			expect(scene.handle(press(b), ctx).handled).to_equal(true, "taken while exporting");
		}
		expect(views.calls).to_equal(std::vector<std::string>{}, "no view opened");
		(void)scene.handle(press(deluge::ui::shell::ButtonId::Back), ctx);
		expect(views.calls).to_equal(std::vector<std::string>{"stem export cancel"});

		// Cancelled: the buttons act again, as `main`'s cleared `processStarted` let them.
		audio.export_progress->running = false;
		(void)scene.handle(press(deluge::ui::shell::ButtonId::Keyboard), ctx);
		expect(views.calls).to_equal(std::vector<std::string>{"stem export cancel", "performance"});
		scene.set_ports(nullptr);
	});

	// `UI_MODE_RECORD_COUNT_IN` (`origin/main:src/deluge/playback/playback_handler.cpp`
	// `setupPlaybackUsingInternalClock`) closed every arm of `SessionView::buttonAction` asking for no mode.
	it("leaves for no other view on KEYBOARD during a record count-in, as it does from rest", _ {
		CountdownFacts facts;
		bind::test::RecordingRootViews views;
		bind::test::FakeTransport transport;
		bind::Ports ports{};
		ports.session = &facts;
		ports.root_views = &views;
		ports.transport = &transport;
		auto& scene = deluge::ui::scenes::session::session_scene();
		scene.set_ports(&ports);
		const deluge::ui::shell::UiContext ctx{{}, {}, false, false, 100, deluge::ui::shell::deluge_profile()};
		const deluge::ui::shell::UiEvent keyboard{.kind = deluge::ui::shell::UiEvent::Kind::Button, .on = true,
		                                          .button = deluge::ui::shell::ButtonId::Keyboard};
		transport.count_in = 4;
		(void)scene.handle(keyboard, ctx);
		expect(views.calls).to_equal(std::vector<std::string>{}, "none during the count-in");
		transport.count_in = 0;
		(void)scene.handle(keyboard, ctx);
		expect(views.calls).to_equal(std::vector<std::string>{"performance"}, "the control: from rest");
		scene.set_ports(nullptr);
	});
});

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

	it("draws the rows again while a clip's row is still loading, until it is whole", _ {
		// `SessionView::renderMainPads` (`origin/main:src/deluge/gui/views/session_view.cpp`) hands a row whose
		// samples are still loading to `retryMainPadRendering`, which draws it again on the next pass of the loop.
		RowsFacts facts;
		facts.loading = true;
		bind::Ports ports{};
		ports.session = &facts;
		auto& scene = deluge::ui::scenes::session::session_scene();
		scene.set_ports(&ports);
		const auto render_at = [&scene](uint32_t now_ms) {
			deluge::ui::gfx::grid::PadGrid pads{
			    deluge::ui::gfx::grid::GridDimensions{.main_cols = 16, .sidebar_cols = 2, .rows = 8}};
			deluge::ui::widgets::core::InputSnapshot input{};
			input.now_ms = now_ms;
			deluge::ui::widgets::core::RepaintGate gate{};
			deluge::ui::widgets::core::FrameContext ctx{input, gate};
			grid::GridFrame frame = grid::root_grid_frame(pads, ctx, deluge::ui::widgets::core::InputMask::none(),
			                                              nullptr, nullptr, true);
			scene.render_grid(frame);
			return gate.next_deadline();
		};
		expect(render_at(1000)).to_equal(std::optional<uint32_t>{1000 + deluge::ui::scenes::services::kPeakRetryPollMs});
		facts.loading = false;
		expect(render_at(1010)).to_equal(std::optional<uint32_t>{});
		scene.set_ports(nullptr);
	});

	it("draws an audio clip's row from its peaks' brightness in the clip's colour, mirrored when reversed", _ {
		// `WaveformRenderer::renderAsSingleRow` (`origin/main:src/deluge/gui/waveform/waveform_renderer.cpp`).
		RowsFacts facts;
		bind::RowWaveform wave{.colour = {.r = 200, .g = 100, .b = 50}};
		wave.brightness = {0, 64, 128, 256, 0, 32, 96, 160, 192, 224, 250, 16, 8, 4, 2, 1};
		bind::Ports ports{};
		ports.session = &facts;
		auto& scene = deluge::ui::scenes::session::session_scene();
		scene.set_ports(&ports);
		const deluge::ui::gfx::Color base{200, 100, 50};
		const auto rows_showing = [&](bool reversed) {
			wave.reversed = reversed;
			facts.waveform = wave;
			deluge::ui::gfx::grid::PadGrid pads{
			    deluge::ui::gfx::grid::GridDimensions{.main_cols = 16, .sidebar_cols = 2, .rows = 8}};
			deluge::ui::widgets::core::InputSnapshot input{};
			deluge::ui::widgets::core::RepaintGate gate{};
			deluge::ui::widgets::core::FrameContext ctx{input, gate};
			grid::GridFrame frame = grid::root_grid_frame(pads, ctx, deluge::ui::widgets::core::InputMask::none(),
			                                              nullptr, nullptr, true);
			scene.render_grid(frame);
			int32_t rows = 0;
			for (uint8_t y = 0; y < 8; ++y) {
				bool all = true;
				for (uint8_t x = 0; x < 16; ++x) {
					const int32_t source = reversed ? 15 - x : x;
					all = all && pads.at(x, y) == grid::waveform_col_colour(wave.brightness[source], base);
				}
				rows += all ? 1 : 0;
			}
			return rows;
		};
		expect(rows_showing(false)).to_equal(4);
		expect(rows_showing(true)).to_equal(4);
		scene.set_ports(nullptr);
	});

	it("names the rows not showing a track, for the audio input selector's greyout", _ {
		// `SessionView::getGreyedOutRowsNotRepresentingOutput` (`origin/main:src/deluge/gui/views/session_view.cpp`):
		// every row but those whose clip plays the track.
		RowsFacts facts;
		bind::Ports ports{};
		ports.session = &facts;
		auto& scene = deluge::ui::scenes::session::session_scene();
		scene.set_ports(&ports);
		expect(scene.rows_not_showing(deluge::project::TrackId{2})).to_equal(uint32_t{0xFFFFFFFFu & ~(1u << 1)});
		expect(scene.rows_not_showing(deluge::project::TrackId{9})).to_equal(uint32_t{0xFFFFFFFFu});
		scene.set_ports(nullptr);
	});

	it("reads the session's clips once for a whole render of the pads", _ {
		// Each fact carries the track's and the clip's names: one list per frame, not one per part of it.
		RowsFacts facts;
		bind::Ports ports{};
		ports.session = &facts;
		auto& scene = deluge::ui::scenes::session::session_scene();
		scene.set_ports(&ports);
		facts.clips_asked = 0;
		(void)scene.transition_pads();
		expect(facts.clips_asked).to_equal(1);
		scene.set_ports(nullptr);
	});

	it("follows no recording while another view is current, as legacy's graphics routine ran only for the session", _ {
		RowsFacts facts;
		facts.is_frontmost = false; // the performance view over the session
		deluge::ui::scenes::bind::test::RecordingClipWrites writes;
		bind::Ports ports{};
		ports.session = &facts;
		ports.clip_writes = &writes;
		auto& scene = deluge::ui::scenes::session::session_scene();
		scene.set_ports(&ports);
		facts.plays[0] = {.shown = true, .live_pos = 48 * 16, .recording_linearly = true};
		scene.tick(10);
		expect(writes.calls.size()).to_equal(size_t{0});
		scene.set_ports(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(session_scene_spec, session_scene, session_scene_select, session_scene_landing, session_scene_stem_export)
