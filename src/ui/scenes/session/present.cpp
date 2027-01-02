/// @file
/// @brief The session scene's present step: the rows and grid layouts, the grid's launch playhead and main's screens,
///        from the facts.

#include "project/launch_style.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/pad_colour.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/bind/ports/session_macros.h"
#include "ui/scenes/bind/ports/vu_meter.h"
#include "ui/scenes/session/session_scene.h"

#include "project/device_settings.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/services/clip_composite.h"
#include "ui/scenes/services/macro_cell.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/peak_retry.h"
#include "ui/scenes/timeline/timeline.h"

import std.compat;

import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.gfx.palette;
import deluge.base.text.number_format;
import deluge.ui.widgets.core.frame_context;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.repaint_gate;
import deluge.ui.widgets.grid.columns;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.grid_cell;
import deluge.ui.widgets.grid.launch_countdown;
import deluge.ui.widgets.grid.mode_column;
import deluge.ui.widgets.grid.section_pad;
import deluge.ui.widgets.grid.sidebar;
import deluge.ui.widgets.grid.waveform;
import deluge.ui.widgets.oled.frame;
import deluge.ui.views.grid.playhead;
import deluge.ui.views.grid.row_composite;
import deluge.ui.views.grid.session_grid;
import deluge.ui.views.grid.session_rows;
import deluge.ui.views.grid.track_sidebar;
import deluge.ui.views.oled.clip_name;
import deluge.ui.views.oled.context_menu;
import deluge.ui.views.oled.session_main;
import deluge.ui.shell.profile;

namespace deluge::ui::scenes::session {

namespace {

gfx::Color rgb(bind::PadColour c) {
	return gfx::Color{.r = c.r, .g = c.g, .b = c.b};
}

/// @brief Grey each of @p pads' columns @p columns marks.
void grey(std::array<gfx::Color, kMainColumns>& pads, std::bitset<kMainColumns> columns) {
	for (size_t x = 0; x < kMainColumns; ++x) {
		if (columns.test(x)) {
			pads[x] = gfx::colors::grey;
		}
	}
}

widgets::grid::LaunchStyle launch_style(project::LaunchStyle style) {
	switch (style) {
	case project::LaunchStyle::FILL:
		return widgets::grid::LaunchStyle::Fill;
	case project::LaunchStyle::ONCE:
		return widgets::grid::LaunchStyle::Once;
	default:
		return widgets::grid::LaunchStyle::Default;
	}
}

/// @brief The texts the present step words, which a view only borrows: they live until the next present.
struct Words {
	std::string tempo;
	std::string song_name;
	std::string root_and_scale;
	std::string track_name;
	std::string info;
	std::string notice;
};

Words& words() {
	static Words w;
	return w;
}

/// @brief Whether the macro @p m acts on @p c: its clip, its track, or its section.
bool macro_targets(const bind::MacroFact& m, const bind::SessionClipFact& c) {
	switch (m.kind) {
	case bind::MacroKind::CLIP_LAUNCH:
		return m.clip == c.clip;
	case bind::MacroKind::OUTPUT_CYCLE:
		return m.output_id == c.output_id;
	case bind::MacroKind::SECTION:
		return m.section == c.section;
	case bind::MacroKind::NONE:
		break;
	}
	return false;
}

} // namespace

views::grid::TrackSidebar SessionScene::present_rows_sidebar() const {
	views::grid::TrackSidebar d{};
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return d;
	}
	const auto& clips = clips_now();
	const bool any_soloing = f->any_soloing();
	const bool arm_flash = f->arm_flash_on();
	const bool flash = learn_flash();
	const int32_t scroll = f->rows_scroll();
	for (int32_t y = 0; y < kRows; ++y) {
		const int32_t index = y + scroll;
		if (index < 0 || index >= std::ssize(clips)) {
			continue;
		}
		const bind::SessionClipFact& c = clips[index];
		d.left[y] = widgets::grid::StatusPad{
		    .active = c.active,
		    .soloing_or_armed_solo = c.soloing || c.armed_to_solo,
		    .armed = c.armed,
		    .armed_for_recording = c.armed_for_recording,
		    .wants_linear_record = c.wants_linear_record,
		    .overdub_clone = c.overdub_clone,
		    .any_soloing = any_soloing,
		    .arm_flash_on = arm_flash,
		    .midi_flash_on = flash,
		    .viewing_record_arming = launch_.arming_view(),
		    .blink_on = launch_.arming_blink_on(),
		    .has_midi_command = c.has_mute_command,
		    .midi_learn_selected = learning(services::LearnTarget::clip(c.clip)),
		    .launch = launch_style(c.launch_style),
		};
		const bind::SectionFact section = f->section(c.section);
		d.right[y] = widgets::grid::SectionPad{
		    .colour = rgb(section.colour),
		    .learn_flash = flash,
		    .learned = section.learned,
		    .learning = learning(services::LearnTarget::section(c.section)),
		};
	}
	return d;
}

std::array<gfx::Color, kMainColumns> SessionScene::clip_row_pads(const bind::SessionClipFact& c, bool& loading) const {
	std::array<gfx::Color, kMainColumns> out{};
	const bind::SessionFacts* const f = facts();
	// The clip at the song's zoom and its own scroll, its columns measured as the clip screen measures them
	timeline::TimelineState at{};
	at.adopt(f->navigation().clip);
	at.x_scroll = at.clip_local_scroll(c.loop_length);
	const bind::ClipRowFacts* const rows = bind::port_of(ports_, &bind::Ports::clip_rows);
	if (c.audio || c.pending_overdub || rows == nullptr) {
		const bind::RowImage image = f->row_image(c.clip);
		loading = loading || !image.complete;
		if (image.waveform) {
			const gfx::Color base = rgb(image.waveform->colour);
			for (int32_t x = 0; x < kMainColumns; ++x) {
				const int32_t source = image.waveform->reversed ? kMainColumns - 1 - x : x;
				out[x] = widgets::grid::waveform_col_colour(image.waveform->brightness[source], base);
			}
		}
		else {
			std::ranges::transform(image.pads, out.begin(), rgb);
		}
		if (c.audio && !c.pending_overdub) {
			grey(out, at.columns_past(c.loop_length));
		}
		return out;
	}
	if (const std::optional<std::array<bind::PadColour, kMainColumns>> gradient = rows->keyboard_gradient(c.clip)) {
		std::ranges::transform(*gradient, out.begin(), rgb);
		return out;
	}
	const std::optional<bind::ClipScreenFacts> screen = rows->screen(c.clip);
	views::grid::RowComposite composite =
	    services::clip_composite(*rows, c.clip, bind::RowSpan::All, at, screen && screen->fill_mode);
	composite.grey(at.undefined_columns(c.loop_length));
	return composite.pads();
}

views::grid::SessionRows SessionScene::present_rows(bool& loading) const {
	loading = false;
	views::grid::SessionRows d{};
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return d;
	}
	d.sidebar = present_rows_sidebar();
	const auto& clips = clips_now();
	const bool flash = learn_flash();
	const int32_t scroll = f->rows_scroll();
	for (int32_t y = 0; y < kRows; ++y) {
		const int32_t index = y + scroll;
		if (index < 0 || index >= std::ssize(clips)) {
			continue;
		}
		const bind::SessionClipFact& c = clips[index];
		views::grid::SessionRow row{};
		row.pads = clip_row_pads(c, loading);
		// Learn's on phase: a track whose input is learned at half pink, the one being learned at half.
		row.input_learned_flash = flash && !c.audio && c.input_learned;
		row.input_learning_dim = flash && !c.audio && learning(services::LearnTarget::instrument_input(c.output_id));
		d.rows[y] = row;
	}
	return d;
}

views::oled::SessionMain SessionScene::present_oled() const {
	Words& w = words();
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return views::oled::SessionResting{};
	}
	const bind::SessionScreen screen = f->screen();
	// A queued launch's countdown takes the screen while the session plays: in bars or beats with nothing held, as
	// the repeats left with a hold up.
	if (const std::optional<int32_t> remaining = f->launch_countdown(); remaining) {
		const bool holding =
		    held_ || launch_.held_section() || launch_.status_held() || launch_.arming_view() || x_enc_held_;
		if (holding) {
			w.notice = views::oled::loops_remaining_text(screen.repeats_til_launch);
			return views::oled::SessionNotice{.text = w.notice};
		}
		if (*remaining > 0) {
			w.notice = views::oled::launch_countdown_text(*remaining);
			return views::oled::SessionNotice{.text = w.notice};
		}
	}
	if (screen.resampling_at_loop_end) {
		return views::oled::SessionNotice{.text = "Resampling will end..."};
	}
	// The held clip's screen only while the hold is the one mode up: X held over it shows the resting screen, as
	// legacy's exact test of its mode does.
	if (held_ && !x_enc_held_) {
		for (const bind::SessionClipFact& c : clips_now()) {
			if (c.clip != held_->clip) {
				continue;
			}
			w.track_name = c.track_name;
			w.info = c.clip_name.empty() ? "Section " + base::text::int_text(c.section + 1)
			                             : base::text::int_text(c.section + 1) + ": " + c.clip_name;
			return views::oled::ClipNameScreen{
			    .type_text = project::track_kind_name(c.audio ? project::TrackKind::AUDIO : c.kind, c.kind_detail),
			    .name = w.track_name,
			    .info = w.info,
			    .still = ports_ != nullptr && ports_->transport != nullptr && ports_->transport->clocks_active()};
		}
	}
	w.tempo = screen.tempo;
	w.song_name = screen.song_name;
	w.root_and_scale = screen.root_and_scale;
	return views::oled::SessionResting{.tempo = w.tempo, .song_name = w.song_name, .root_and_scale = w.root_and_scale};
}

const std::vector<bind::SessionClipFact>& SessionScene::clips_now() const {
	if (!rendering_) {
		const bind::SessionFacts* const f = facts();
		clips_now_ = f != nullptr ? f->clips() : std::vector<bind::SessionClipFact>{};
	}
	return clips_now_;
}

views::grid::SessionGrid SessionScene::present_grid(bool with_cells) const {
	views::grid::SessionGrid d{};
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return d;
	}
	const auto tracks = f->grid_tracks();
	const bool any_soloing = f->any_soloing();
	const bool arm_flash = f->arm_flash_on();
	const int32_t scroll_x = f->grid_scroll_x();
	const int32_t scroll_y = f->grid_scroll_y();
	const bool flash = learn_flash();
	const bool macros_mode = grid_mode_ == widgets::grid::GridMode::Macros;
	bind::SessionMacros* const macros = ports_ != nullptr ? ports_->macros : nullptr;
	// The slot being configured, whose target clips show white.
	std::optional<bind::MacroFact> selected;
	if (macros_mode && selected_macro_ >= 0 && macros != nullptr) {
		selected = macros->macro(static_cast<uint8_t>(selected_macro_));
	}
	// Each cell's clip, the first on its track and section in the session's order (`clip_at`'s), found in one pass.
	std::array<std::array<const bind::SessionClipFact*, kMainColumns>, kRows> cells{};
	if (with_cells) {
		for (const bind::SessionClipFact& c : clips_now()) {
			const auto column = std::ranges::find(tracks, c.output_id);
			if (column == tracks.end()) {
				continue;
			}
			const auto x = static_cast<int32_t>(column - tracks.begin()) - scroll_x;
			const int32_t y = (kRows - 1) - (static_cast<int32_t>(c.section) - scroll_y);
			if (x >= 0 && x < kMainColumns && y >= 0 && y < kRows && cells[y][x] == nullptr) {
				cells[y][x] = &c;
			}
		}
	}
	for (int32_t y = 0; y < kRows; ++y) {
		const int32_t section = (kRows - 1 - y) + scroll_y;
		if (macros_mode) {
			// The macros column: slot y at row y.
			const bind::MacroFact fact = macros != nullptr ? macros->macro(static_cast<uint8_t>(y)) : bind::MacroFact{};
			const bool here = selected_macro_ == y;
			d.sections[y] = widgets::grid::macro_colour(services::macro_cell(fact, arm_flash, macro_pads_held_[y]),
			                                            here, selected_macro_ >= 0 && !here);
		}
		else {
			const bind::SectionFact fact = f->section(static_cast<uint8_t>(section));
			d.sections[y] = widgets::grid::SectionPad{
			    .colour = rgb(fact.colour),
			    .learn_flash = flash && grid_mode_ == widgets::grid::GridMode::Launch,
			    .learned = fact.learned,
			    .learning = learning(services::LearnTarget::section(static_cast<uint8_t>(section))),
			};
		}
		for (int32_t x = 0; with_cells && x < kMainColumns; ++x) {
			const bind::SessionClipFact* const c = cells[y][x];
			if (c == nullptr) {
				continue;
			}
			// The pulse's clip is drawn in its colour (legacy's `gridSelectedClipRenderedColour`), which holds still
			// while a mode the pulse does not step in is up.
			const bool pulsing = pulse_clip_ && *pulse_clip_ == c->clip && !launch_.arming_view();
			d.cells[y][x] = widgets::grid::GridCell{
			    .track_hue = c->output_hue,
			    .active = c->active,
			    .soloing = c->soloing || c->armed_to_solo,
			    .armed = c->armed,
			    .arm_flash_on = arm_flash,
			    .arming_view = launch_.arming_view(),
			    .armed_for_recording = c->armed_for_recording,
			    .blink_on = launch_.arming_blink_on(),
			    .wants_linear_record = c->wants_linear_record,
			    .overdub_clone = c->overdub_clone,
			    .any_soloing = any_soloing,
			    .learn_flash = flash,
			    .learning_from_menu = learning_from_menu_,
			    .mute_learned = c->has_mute_command,
			    .mute_being_learned = learning(services::LearnTarget::clip(c->clip)),
			    .input_learnable = !c->audio,
			    .input_learned = c->input_learned,
			    .input_being_learned = learning(services::LearnTarget::instrument_input(c->output_id)),
			    .pulse = pulsing ? std::optional{pulse_colour_} : std::nullopt,
			    .macros = selected.has_value(),
			    .macro_target = selected && macro_targets(*selected, *c),
			};
		}
	}
	const bind::GridSettings settings = f->grid_settings();
	d.modes = widgets::grid::ModeColumn{.active = grid_mode_, .loop_pads = settings.loop_pads};
	return d;
}

views::grid::Playhead SessionScene::present_launch_playhead() const {
	const auto cursor = bind::read_device<project::FlashCursor>(ports_ != nullptr ? ports_->device : nullptr,
	                                                            project::device_path::kPlayCursor);
	views::grid::Playhead d{
	    .per_row = {},
	    .paint = false,
	    .muted = gfx::Color{},
	    .flash = true, // legacy hands the squares over every frame; the latch flashes only a moved one
	    .fast = cursor == project::FlashCursor::FAST,
	};
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return d;
	}
	if (const std::optional<int32_t> remaining = f->launch_countdown(); remaining) {
		if (const std::optional<uint8_t> col =
		        widgets::grid::launch_countdown_column(*remaining, f->grid_settings().launch_playhead)) {
			d.per_row[kRows - 1] = widgets::grid::TickSquare{.col = *col};
			d.paint = cursor == project::FlashCursor::SLOW;
		}
	}
	return d;
}

views::grid::Playhead SessionScene::present_playhead() const {
	const auto cursor = bind::read_device<project::FlashCursor>(ports_ != nullptr ? ports_->device : nullptr,
	                                                            project::device_path::kPlayCursor);
	views::grid::Playhead d{
	    .per_row = {},
	    .paint = false,
	    .muted = gfx::Color{},
	    .flash = true, // legacy hands the squares over every frame; the latch flashes only a moved one
	    .fast = cursor == project::FlashCursor::FAST,
	};
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return d;
	}
	if (f->grid_layout()) {
		return present_launch_playhead();
	}
	// The rows: each clip's square where it plays, at the song's zoom and the clip's own scroll; a record with no clock
	// at the last column; red while it records linearly.
	const auto& clips = clips_now();
	const int32_t scroll = f->rows_scroll();
	const bind::SessionNavigation nav = f->navigation();
	timeline::TimelineState at{};
	at.adopt(nav.clip);
	for (int32_t y = 0; y < kRows; ++y) {
		const int32_t index = y + scroll;
		if (index < 0 || index >= std::ssize(clips)) {
			continue;
		}
		const bind::RowPlay play = f->row_play(clips[index].clip);
		if (!play.shown) {
			continue;
		}
		const int32_t square = play.tempoless
		                           ? kMainColumns - 1
		                           : at.square_from_pos(play.live_pos, nullptr, play.local_scroll, at.x_zoom);
		if (square < 0 || square >= kMainColumns) {
			continue;
		}
		d.per_row[y] = widgets::grid::TickSquare{.col = static_cast<uint8_t>(square),
		                                         .colour = play.recording_linearly ? widgets::grid::TickColour::Red
		                                                                           : widgets::grid::TickColour::Normal};
		d.paint = cursor == project::FlashCursor::SLOW;
	}
	return d;
}

gfx::grid::PadGrid SessionScene::transition_pads() {
	gfx::grid::PadGrid grid{gfx::grid::GridDimensions{.main_cols = kMainColumns, .sidebar_cols = 2, .rows = kRows}};
	widgets::core::InputSnapshot input{};
	widgets::core::RepaintGate gate{};
	widgets::core::FrameContext ctx{input, gate};
	// A frame of its own, taking no input: the scene draws as its tick would.
	widgets::grid::GridFrame frame =
	    widgets::grid::root_grid_frame(grid, ctx, widgets::core::InputMask::none(), nullptr, nullptr, true);
	render_grid(frame);
	return grid;
}

namespace {
/// @brief The session's clips fetched once for the render it spans.
class RenderClips {
public:
	RenderClips(bool& rendering, std::vector<bind::SessionClipFact>& clips, const bind::SessionFacts* f)
	    : rendering_(rendering) {
		clips = f != nullptr ? f->clips() : std::vector<bind::SessionClipFact>{};
		rendering_ = true;
	}
	~RenderClips() { rendering_ = false; }
	RenderClips(const RenderClips&) = delete;
	RenderClips& operator=(const RenderClips&) = delete;

private:
	bool& rendering_;
};
} // namespace

void SessionScene::render_grid(widgets::grid::GridFrame& frame) {
	const RenderClips render{rendering_, clips_now_, facts()};
	if (const bind::SessionFacts* f = facts(); f != nullptr && f->grid_layout()) {
		views::grid::session_grid(frame, present_grid());
		render_vu_meter(frame);
		// Last, over the whole image, as the driver applies legacy's tick squares on the way out.
		views::grid::playhead(frame, present_playhead(), flashed_ticks_);
		return;
	}
	bool loading = false;
	views::grid::session_rows(frame, present_rows(loading));
	render_vu_meter(frame);
	views::grid::playhead(frame, present_playhead(), flashed_ticks_);
	// A row still loading is drawn again until it is whole, as `SessionView::renderMainPads` hands it to
	// `retryMainPadRendering` (`origin/main:src/deluge/gui/views/session_view.cpp`).
	if (loading) {
		frame.grid_gate().request_repaint_after(services::kPeakRetryPollMs, frame.now_ms());
	}
}

void SessionScene::render_vu_meter(widgets::grid::GridFrame& frame) {
	// `SessionView::renderSidebar`: the meter in place of the sidebar's pads while it shows.
	if (const std::optional<bind::VuLevels> vu = vu_port() != nullptr ? vu_port()->levels() : std::nullopt) {
		widgets::grid::vu_meter(frame, static_cast<int32_t>(kMainColumns), vu->left, vu->right);
		return;
	}
	vu_rows_.reset();
}

void SessionScene::render_under_performance(widgets::grid::GridFrame& frame) {
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return;
	}
	const RenderClips render{rendering_, clips_now_, f};
	if (f->grid_layout()) {
		// The grid's two columns as its own render draws them; the cells are the performance view's.
		const views::grid::SessionGrid sidebar = present_grid(false);
		widgets::grid::GridFrame& side = frame;
		for (int32_t y = 0; y < kRows; ++y) {
			if (const auto* pad = std::get_if<widgets::grid::SectionPad>(&sidebar.sections[y])) {
				widgets::grid::section_pad(side, kStatusColumn, y, *pad);
			}
			else {
				(void)side.pad(kStatusColumn, y, std::get<gfx::Color>(sidebar.sections[y]));
			}
		}
		widgets::grid::mode_column(side, kSectionColumn, sidebar.modes);
	}
	else {
		views::grid::track_sidebar(frame, present_rows_sidebar());
	}
	// The launch playhead over the top row, as the view's graphics routine drew the session's (never the rows' squares:
	// the main pads are the view's).
	views::grid::playhead(frame, present_launch_playhead(), flashed_ticks_);
}

void SessionScene::render_oled(shell::SurfaceRole role, widgets::oled::OledFrame& frame) {
	if (role != shell::SurfaceRole::Main) {
		return;
	}
	views::oled::session_main(frame, present_oled(), name_scroll_, info_scroll_);
	// New Clip Type's window over the screen, while its pad is held (legacy's context menu over the view, which shows
	// the view beneath).
	if (picker_) {
		static constexpr std::array<std::string_view, 5> kOptions{"Audio", "Synth", "Kit", "MIDI", "CV"};
		(void)views::oled::context_menu(
		    frame,
		    views::oled::ContextMenuWindow{
		        .heading = "New Clip Type", .options = kOptions, .selected = picker_->option, .first = picker_->first},
		    picker_row_, picker_footer_);
	}
}

} // namespace deluge::ui::scenes::session
