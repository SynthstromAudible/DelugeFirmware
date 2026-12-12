/// @file
/// @brief The instrument clip scene's lifecycle, input and drawing.

#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "project/device_settings.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/views/grid/clip_sidebar.h"
#include "ui/views/grid/note_grid.h"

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
	adopt_navigation();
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
	(void)dirty;
	// The facts are read at each draw; a changed clip needs nothing held here dropped.
}

shell::Result InstrumentClipScene::handle(const shell::UiEvent& event, const shell::UiContext& ctx) {
	(void)ctx;
	if (event.kind == shell::UiEvent::Kind::Button && event.button == ButtonId::Session) {
		state_.session_held = event.on;
	}
	return {};
}

project::FlashCursor InstrumentClipScene::flash_cursor() const {
	return bind::read_device<project::FlashCursor>(ports_ != nullptr ? ports_->device : nullptr,
	                                               project::device_path::kPlayCursor);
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
	GridCells cells;
	views::grid::note_grid(frame, present_grid(cells));
	views::grid::clip_sidebar(frame, kMainColumns, present_sidebar());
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
}

} // namespace deluge::ui::scenes::instrument_clip
