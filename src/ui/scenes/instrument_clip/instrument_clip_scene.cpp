/// @file
/// @brief The instrument clip scene's lifecycle, input and drawing.

#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "base/notify/notice_queue.h"

#include "project/device_settings.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/views/grid/clip_sidebar.h"
#include "ui/views/grid/note_grid.h"
#include "ui/widgets/grid/columns.h"

#include <algorithm>
#include <utility>

namespace deluge::ui::scenes::instrument_clip {

using shell::ButtonId;

InstrumentClipScene& instrument_clip_scene() {
	static InstrumentClipScene scene;
	return scene;
}

void InstrumentClipScene::set_ports(const bind::Ports* ports) {
	ports_ = ports;
	clip_controls_.set_ports(ports);
}

void InstrumentClipScene::reset() {
	state_ = {};
	quantize_.reset();
	slides_.finish();
}

void InstrumentClipScene::open(std::optional<project::ClipAddress> clip, const project::Song* model) {
	clip_ = model != nullptr ? clip : std::nullopt;
	model_ = model;
	adopt_navigation();
}

void InstrumentClipScene::adopt_navigation() {
	if (model_ == nullptr || ports_ == nullptr || ports_->clips == nullptr) {
		return;
	}
	if (const std::optional<bind::ClipNavigation> n = ports_->clips->clip_navigation()) {
		timeline_.adopt(*n);
	}
}

void InstrumentClipScene::navigation_restored() {
	const int32_t before_scroll = timeline_.x_scroll;
	const uint32_t before_zoom = timeline_.x_zoom;
	adopt_navigation();
	(void)timeline::slide_to(slides_, before_scroll, before_zoom, timeline_.x_scroll, timeline_.x_zoom);
}

bool InstrumentClipScene::claims_live_pad(uint8_t x, uint8_t y) const {
	(void)y;
	return x < kMainColumns || x == kAuditionColumn;
}

bool InstrumentClipScene::on_enter(const shell::SceneId& id) {
	(void)id;
	// Every way into the view leaves no button latch of the view's own behind.
	reset();
	focus_regained();
	return true;
}

void InstrumentClipScene::on_resume() {
	focus_regained();
}

void InstrumentClipScene::focus_regained() {
	timeline_.focus_regained();
	if (services::NoteEditSession* s = session(); s != nullptr) {
		s->take(services::NoteSurface::CLIP_GRID);
	}
}

void InstrumentClipScene::on_model_changed(const base::notify::DirtySet& dirty) {
	// The facts are read at each draw; a changed clip needs nothing held here dropped. A scroll or zoom an undo put
	// back is the song's, which the timeline takes.
	if (dirty.has(base::notify::Dirty::ClipNavigation)) {
		navigation_restored();
	}
}

shell::Result InstrumentClipScene::handle(const shell::UiEvent& event, const shell::UiContext& ctx) {
	shell::Result r;
	switch (event.kind) {
	case shell::UiEvent::Kind::Button:
	case shell::UiEvent::Kind::EncoderButton:
		// No undo while the rows slide: legacy's collapse mode is not one a reversion runs in
		if (event.button == ButtonId::Back && collapsing(ctx.now_ms)) {
			r.handled = true;
			return r;
		}
		if ((event.button == ButtonId::Scale && scale_button(event.on, ctx))
		    || kit_row_button(event.button, event.on, ctx)) {
			r.handled = true;
			(void)r.actions.push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
			return r;
		}
		if (event.button == ButtonId::TempoEnc && tempo_button()) {
			r.handled = true;
			return r;
		}
		if (event.button == ButtonId::Triplets) {
			if (event.on) {
				triplets_button();
			}
			r.handled = true;
			(void)r.actions.push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
			return r;
		}
		if (event.button == ButtonId::Session) {
			// Held only when pressed from rest, as legacy enters its song-button mode only from none
			if (event.on && navigation_idle(ctx)) {
				state_.session_held = true;
				state_.session_pressed_ms = ctx.now_ms;
			}
			else if (!event.on) {
				state_.session_held = false;
			}
			(void)r.actions.push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
		}
		else if (event.button == ButtonId::XEnc) {
			x_button(event.on, ctx);
		}
		else if (event.button == ButtonId::YEnc) {
			(void)audition_button(event.button, event.on, ctx);
		}
		return r;
	case shell::UiEvent::Kind::Pad:
		// The rows sliding to their scale-mode places take no edit pad and no sidebar press, as legacy's pad modes
		// exclude it; an audition's release still ends it
		if ((event.x < kMainColumns || (event.x <= kAuditionColumn && event.velocity != 0)) && collapsing(ctx.now_ms)) {
			r.handled = true;
			return r;
		}
		// Quantize takes no edit pad and no mute pad, as legacy's pad modes exclude it
		if (quantize_.running() && event.x <= kMuteColumn) {
			r.handled = true;
			return r;
		}
		if (event.x < kMainColumns) {
			return edit_pad(event, ctx);
		}
		if (event.x == kMuteColumn || event.x == kAuditionColumn) {
			return sidebar_pad(event, ctx);
		}
		return r;
	case shell::UiEvent::Kind::Encoder: {
		bool held = false;
		switch (event.encoder) {
		case widgets::core::EncoderRole::Horizontal:
			held = held_horizontal(event.delta, ctx) || audition_horizontal(event.delta, ctx)
			       || nav_horizontal(event.delta, ctx);
			break;
		case widgets::core::EncoderRole::Vertical:
			held = held_vertical(event.delta, ctx) || audition_vertical(event.delta, ctx)
			       || nav_vertical(event.delta, ctx) || scroll_vertical(event.delta, ctx);
			break;
		case widgets::core::EncoderRole::Tempo:
			held = tempo_turn(event.delta, ctx);
			break;
		case widgets::core::EncoderRole::Select:
			held =
			    held_select(event.delta, ctx) || kit_row_select(event.delta, ctx) || audition_select(event.delta, ctx);
			break;
		default:
			break;
		}
		if (held) {
			r.handled = true;
			(void)r.actions.push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
		}
		return r;
	}
	default:
		return r;
	}
}

void InstrumentClipScene::x_button(bool on, const shell::UiContext& ctx) {
	if (on) {
		// X with LEARN copies; otherwise the press shows a held note's nudge and holds the timeline's X mode, which
		// the engine's edits still read as legacy's UI mode.
		if (x_press(ctx)) {
			return;
		}
		(void)held_x_button();
		state_.x_mode = true;
		if (ports_ != nullptr && ports_->automation_edits != nullptr) {
			ports_->automation_edits->x_hold(true);
		}
		return;
	}
	(void)audition_button(ButtonId::XEnc, false, ctx);
	if (std::exchange(state_.x_mode, false)) {
		base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
		if (ports_ != nullptr && ports_->automation_edits != nullptr) {
			ports_->automation_edits->x_hold(false);
		}
	}
}

project::FlashCursor InstrumentClipScene::flash_cursor() const {
	return bind::read_device<project::FlashCursor>(ports_ != nullptr ? ports_->device : nullptr,
	                                               project::device_path::kPlayCursor);
}

std::optional<uint32_t> InstrumentClipScene::next_timer() const {
	std::optional<uint32_t> next;
	const auto consider = [this, &next](uint32_t due_ms) {
		const auto in = static_cast<uint32_t>(std::max(static_cast<int32_t>(due_ms - now_ms_), 0));
		next = next.has_value() ? std::min(*next, in) : in;
	};
	if (state_.kit_alert_from_ms.has_value()) {
		consider(*state_.kit_alert_from_ms + services::GlobalControls::kAlertMs);
	}
	// A collapse draws a step every refresh until it has ended
	if (state_.collapse.active) {
		consider(now_ms_ + widgets::grid::kRowCollapseStepMs);
	}
	return next;
}

void InstrumentClipScene::tick_at(uint32_t now_ms, uint32_t /*dt_ms*/) {
	now_ms_ = now_ms;
	// KIT's alert ends; the LEDs, derived every tick, give the LED back
	if (state_.kit_alert_from_ms.has_value() && !kit_alerting(now_ms)) {
		state_.kit_alert_from_ms.reset();
	}
}

bool InstrumentClipScene::frame_driven() const {
	if (flash_cursor() == project::FlashCursor::OFF || !clip_ || ports_ == nullptr || ports_->clip_rows == nullptr) {
		return false;
	}
	const std::optional<bind::ClipScreenFacts> screen = ports_->clip_rows->screen(*clip_);
	return screen && screen->playing;
}

void InstrumentClipScene::compute_tick_square() {
	tick_square_ = widgets::grid::kNoTickSquare;
	const bind::ClipRowFacts* facts = ports_ != nullptr ? ports_->clip_rows : nullptr;
	const std::optional<bind::ClipScreenFacts> screen =
	    clip_ && facts != nullptr ? facts->screen(*clip_) : std::nullopt;
	if (flash_cursor() == project::FlashCursor::OFF || !screen || !screen->playing) {
		return;
	}
	const timeline::TimelineState::TickSquare t =
	    timeline_.tick_square(screen->live_pos, {.recording_linearly = screen->recording,
	                                             .ui_idle = true,
	                                             .clip_unarmed = true,
	                                             .max_length = screen->max_length});
	if (t.square >= 0 && t.square < kMainColumns) {
		tick_square_ = static_cast<uint8_t>(t.square);
	}
}

void InstrumentClipScene::render_grid(widgets::grid::GridFrame& frame) {
	// `graphicsRoutine` before the render, as the main loop runs it.
	compute_tick_square();
	if (state_.collapse.active) {
		if (!state_.moved_rows_drawn) {
			draw_moved_rows(frame);
		}
		if (widgets::grid::row_collapse(frame, state_.collapse)) {
			// The tick squares stay over the sliding rows, as legacy's graphics routine keeps drawing them
			GridCells cells;
			const views::grid::NoteGrid d = present_grid(cells);
			if (d.show_ticks) {
				frame.region({.x = 0, .y = 0, .w = kMainColumns, .h = kRows}, [&](widgets::grid::GridFrame& main) {
					widgets::grid::tick_squares(main, d.ticks, d.muted_tick);
				});
			}
			return;
		}
	}
	GridCells cells;
	const views::grid::NoteGrid grid = present_grid(cells);
	// A scroll or zoom slides from the pads as they last settled to the new view, as `PadLEDs` slides them
	const gfx::grid::Rect main_rect{.x = 0, .y = 0, .w = kMainColumns, .h = kRows};
	const auto paint = [&](widgets::grid::GridFrame& main) { views::grid::note_grid(main, grid); };
	if (!slides_.step(frame, main_rect, paint)) {
		slides_.settle(frame, main_rect, paint);
	}
	const views::grid::ClipSidebar sidebar = present_sidebar(frame);
	views::grid::clip_sidebar(frame, kMainColumns, sidebar);
	if (sidebar.macros && controls_ != nullptr
	    && std::ranges::any_of(sidebar.cells, widgets::grid::macro_wants_arm_flash)) {
		controls_->flash_play_enable(frame.now_ms());
	}
}

void InstrumentClipScene::render_oled(shell::SurfaceRole role, widgets::oled::OledFrame& frame) {
	if (role != shell::SurfaceRole::Main) {
		return;
	}
	if (const std::optional<views::oled::ClipNameScreen> name = present_name()) {
		views::oled::clip_name_screen(frame, *name, name_scroll_, info_scroll_);
	}
}

void InstrumentClipScene::leds(widgets::core::LedFrame& frame) {
	(void)frame.set(static_cast<widgets::core::LedId>(ButtonId::Keyboard),
	                widgets::core::LedState{.kind = widgets::core::LedState::Kind::Off, .period_ms = 0, .until_ms = 0});
	const bind::KeyboardFacts* facts = ports_ != nullptr ? ports_->keyboard : nullptr;
	if (const std::optional<bind::KeyboardClip> clip = facts != nullptr ? facts->current() : std::nullopt) {
		clip_controls_.leds(frame, *clip);
	}
	if (kit_alerting(frame.now_ms())) {
		// SCALE refused on a kit: KIT blinks fast from the press, its phase starting there
		if (state_.kit_alert_from_ms == frame.now_ms()) {
			frame.restart(widgets::core::BlinkRate::Fast);
		}
		(void)frame.set(static_cast<widgets::core::LedId>(ButtonId::Kit),
		                widgets::core::LedState::shared(widgets::core::BlinkRate::Fast));
	}
}

} // namespace deluge::ui::scenes::instrument_clip
