/// @file
/// @brief The instrument clip scene's lifecycle, input and drawing.

#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "project/clip_address.h"
#include "project/device_settings.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/instrument_clip_root.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/follow_current_clip.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/auditions.h"
#include "ui/scenes/services/clip_transition.h"
#include "ui/scenes/services/clipboard_notices.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/playback_edges.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/clip_sidebar.h"
#include "ui/views/grid/note_grid.h"
#include "ui/views/oled/clip_name.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/grid/columns.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/row_collapse.h"
#include "ui/widgets/oled/frame.h"

import std.compat;

import deluge.ui.gfx.grid.pad_grid;

namespace deluge::ui::scenes::instrument_clip {

using shell::ButtonId;

InstrumentClipScene& instrument_clip_scene() {
	static InstrumentClipScene scene;
	return scene;
}

void InstrumentClipScene::set_ports(const bind::Ports* ports) {
	ports_ = ports;
	clip_controls_.set_ports(ports);
	// The clip's navigation, which the scene reads through them, is read as they are wired.
	adopt_navigation();
}

void InstrumentClipScene::reset() {
	state_ = {};
	mode_ = RootMode::None;
	quantize_.reset();
	slides_.finish();
	pulse_ = {};
	row_blink_.stop();
	root_flash_.stop();
}

void InstrumentClipScene::open(std::optional<project::ClipAddress> clip, const project::Song* model) {
	clip_ = model != nullptr ? clip : std::nullopt;
	model_ = model;
	// The clip name's scrollers start over, as main's `displayOutputName` sets them up on each opening.
	name_scroll_ = {};
	info_scroll_ = {};
	shown_name_.clear();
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

void InstrumentClipScene::gold_knob_turned() {
	if (services::NoteEditSession* s = session(); s != nullptr) {
		s->mark_turned();
	}
}

bool InstrumentClipScene::on_enter(const shell::SceneId& id) {
	(void)id;
	// Every way into the view leaves no button latch of the view's own behind.
	reset();
	focus_regained();
	// An edge while the view was away was not this view's: the next one counts from here.
	if (ports_ != nullptr && ports_->transport != nullptr) {
		(void)edges_.observe(ports_->transport->playing());
	}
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
	if (dirty.has(base::notify::Dirty::CurrentClip)) {
		(void)follow_current_clip(*this, ports_, model_);
	}
	if (dirty.has(base::notify::Dirty::ClipNavigation)) {
		navigation_restored();
	}
	if (dirty.has(base::notify::Dirty::PlaybackState) && ports_ != nullptr && ports_->transport != nullptr) {
		playback_edge(edges_.observe(ports_->transport->playing()));
	}
}

void InstrumentClipScene::playback_edge(std::optional<services::PlaybackEdge> edge) {
	services::NoteEditSession* const s = session();
	if (!edge || !clip_ || s == nullptr || ports_->audition_voices == nullptr) {
		return;
	}
	// A start counts while the view is on screen, or under the note or note-row editor so note edits stay audible; a
	// stop always.
	const bool in_editor =
	    s->owner() == services::NoteSurface::MENU_NOTE || s->owner() == services::NoteSurface::MENU_NOTE_ROW;
	const bool shown = ports_->ui == nullptr || ports_->ui->root_current() || in_editor;
	if (*edge == services::PlaybackEdge::Ended || shown) {
		// `InstrumentClipView::notifyPlaybackBegun` / `playbackEnded`: the held auditions are judged again.
		services::Auditions{*s, *ports_->audition_voices}.reassess_all(*clip_);
	}
}

shell::Result InstrumentClipScene::handle(const shell::UiEvent& event, const shell::UiContext& ctx) {
	// An event's clock is newer than the last tick's when the scene sat idle, and a blink it starts runs from it
	now_ms_ = ctx.now_ms;
	// Under a clip transition into the view or out of it, the view takes no press or turn, as legacy's modes made it.
	if (services::transition_refuses(ports_, event)) {
		shell::Result taken;
		taken.handled = true;
		return taken;
	}
	const shell::Result r = handle_input(event, ctx);
	// What the services after the scene read of its mode, the event having been taken
	publish_mode(ctx);
	return r;
}

void InstrumentClipScene::publish_mode(const shell::UiContext& ctx) {
	// `main`'s view holds a mode while a note or audition pad is held or one of its own holds runs: LEARN starts no
	// learn then (`View::startMIDILearn`), and SAVE and LOAD open nothing
	const services::NoteEditSession* s = session();
	const bool auditioning = s != nullptr && s->auditioning();
	const bool other = (s != nullptr && s->count() != 0) || state_.x_mode || state_.session_held
	                   || state_.new_kit_row.has_value() || state_.dragging_kit_row
	                   || state_.scale_pressed_ms.has_value() || quantize_.running() || collapsing(ctx.now_ms)
	                   || (ports_ != nullptr && ports_->drum_creator != nullptr && ports_->drum_creator->loading());
	if (learn_ != nullptr) {
		learn_->set_other_mode_active((other || auditioning) && !learn_->active());
	}
	mode_ = RootMode::None;
	if (other) {
		mode_ = RootMode::Other;
	}
	else if (auditioning) {
		mode_ = RootMode::Auditioning;
	}
}

bind::InstrumentClipRoot* InstrumentClipScene::host() const {
	return ports_ != nullptr ? ports_->instrument_clip_root : nullptr;
}

void InstrumentClipScene::root_opening() {
	if (bind::InstrumentClipRoot* const h = host()) {
		h->opening();
	}
}

void InstrumentClipScene::root_focus_regained() {
	if (bind::InstrumentClipRoot* const h = host()) {
		h->focus();
	}
}

void InstrumentClipScene::root_frame() {
	if (bind::InstrumentClipRoot* const h = host()) {
		h->frame();
	}
}

bool InstrumentClipScene::root_pad_claimed(int32_t /*x*/, int32_t /*y*/, int32_t /*velocity*/) {
	const bind::InstrumentClipRoot* const h = host();
	return h != nullptr && h->pads_refused();
}

void InstrumentClipScene::root_playback_changed() {
	if (bind::InstrumentClipRoot* const h = host()) {
		h->playback_changed();
	}
}

bool InstrumentClipScene::root_button_claimed(shell::ButtonId b, bool on) {
	if (!on) {
		return false;
	}
	if (b == shell::ButtonId::Record) {
		// RECORD over an auditioned kit row or a new one opens the drum recorder, and the transport never sees the
		// press; with the recorder or a take already going, or a count-in, the press is the transport's.
		const bind::InstrumentClipRoot* const h = host();
		return h != nullptr && h->record_opens_drum_recorder();
	}
	// The tempo press over an audition is the quantize-all hint: the tempo's own popup does not show.
	return b == shell::ButtonId::TempoEnc && takes_tempo_press();
}

bool InstrumentClipScene::root_knob_turn_claimed(int32_t which, int32_t offset) {
	// A kit's MIDI or gate drum turns its own channel or note; the knobs' half follows, as `main`'s view calls both.
	if (bind::InstrumentClipRoot* const h = host()) {
		h->drum_knob_turned(which, offset);
	}
	return false;
}

RootFacts InstrumentClipScene::root_facts() const {
	return {.mode = mode_,
	        .view = RootContext::InstrumentClip,
	        .knobs = KnobsOn::Clip,
	        .affect_entire = AffectEntireFrom::Clip,
	        .clip_minder = true,
	        .timeline = true,
	        .greyout = menu::MenuContext::RootGreyout::InstrumentClip};
}

shell::Result InstrumentClipScene::handle_input(const shell::UiEvent& event, const shell::UiContext& ctx) {
	switch (event.kind) {
	case shell::UiEvent::Kind::EncoderButton:
		if (std::optional<shell::Result> taken = learn_knob_push(event, ctx)) {
			return *taken;
		}
		return button_input(event, ctx);
	case shell::UiEvent::Kind::Button:
		return button_input(event, ctx);
	case shell::UiEvent::Kind::Pad:
		return pad_input(event, ctx);
	case shell::UiEvent::Kind::Encoder:
		return encoder_input(event, ctx);
	default:
		return {};
	}
}

std::optional<shell::Result> InstrumentClipScene::learn_knob_push(const shell::UiEvent& event,
                                                                  const shell::UiContext& ctx) {
	// LEARN and a gold knob's press: that knob's automation over the shown window copied, or with SHIFT pasted. Its
	// release, and every push without LEARN, is the knobs' (a release ends a stutter the press began).
	if ((event.button != shell::ButtonId::ModEnc0 && event.button != shell::ButtonId::ModEnc1) || !event.on
	    || !ctx.held.has(shell::ButtonId::Learn) || ports_ == nullptr || ports_->note_clipboard == nullptr) {
		return std::nullopt;
	}
	const uint8_t which = event.button == shell::ButtonId::ModEnc0 ? 0 : 1;
	if (ctx.shift) {
		services::show_paste(ports_->note_clipboard->paste_automation(shown_window(), which),
		                     services::ClipboardWhat::Automation);
	}
	else {
		services::show_copy(ports_->note_clipboard->copy_automation(shown_window(), which),
		                    services::ClipboardWhat::Automation);
	}
	return shell::Result{.handled = true};
}

shell::Result InstrumentClipScene::button_input(const shell::UiEvent& event, const shell::UiContext& ctx) {
	if (const services::NoteEditSession* s = session();
	    s != nullptr
	    && (s->owner() == services::NoteSurface::MENU_NOTE || s->owner() == services::NoteSurface::MENU_NOTE_ROW)) {
		if (std::optional<shell::Result> taken = note_editor_button(event)) {
			return *taken;
		}
	}
	shell::Result r;
	// No undo while the rows slide: legacy's collapse mode is not one a reversion runs in
	if (event.button == ButtonId::Back && collapsing(ctx.now_ms)) {
		r.handled = true;
		return r;
	}
	if ((event.button == ButtonId::Scale && scale_button(event.on, ctx))
	    || kit_row_button(event.button, event.on, ctx)) {
		r.handled = true;
		(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
		return r;
	}
	if (stem_export_button(event.button, event.on)) {
		r.handled = true;
		return r;
	}
	if (event.button == ButtonId::TempoEnc && tempo_button()) {
		r.handled = true;
		return r;
	}
	if (event.button == ButtonId::CrossScreen) {
		cross_screen_button(event.on, ctx);
		r.handled = true;
		(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
		return r;
	}
	if (event.button == ButtonId::SyncScaling && sync_scaling_fill(event.on, ctx)) {
		r.handled = true;
		return r;
	}
	if (event.button == ButtonId::Triplets) {
		if (event.on) {
			triplets_button();
		}
		r.handled = true;
		(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
		return r;
	}
	if (event.button == ButtonId::XEnc) {
		x_button(event.on, ctx);
	}
	else if (event.button == ButtonId::YEnc) {
		(void)(held_y_button(event.on) || audition_button(event.button, event.on, ctx));
	}
	else if (mode_button(event.button, event.on, ctx)) {
		r.handled = true;
		(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	}
	return r;
}

shell::Result InstrumentClipScene::pad_input(const shell::UiEvent& event, const shell::UiContext& ctx) {
	// Under the note-row editor every pad is the editor's
	if (const services::NoteEditSession* s = session();
	    s != nullptr && s->owner() == services::NoteSurface::MENU_NOTE_ROW) {
		return note_row_editor_pad(event, ctx);
	}
	shell::Result r;
	// A sidebar pad's release under the note editor (the press began before the menu opened, so this scene has it) is
	// the menu's, as `SoundEditor::padAction` has every sidebar pad: it leaves the editor, and the audition goes on.
	if (const services::NoteEditSession* s = session(); s != nullptr && s->owner() == services::NoteSurface::MENU_NOTE
	                                                    && event.x >= kMainColumns && event.velocity == 0) {
		r.handled = true;
		(void)r.actions.try_push_back(
		    shell::Action{.kind = shell::Action::Kind::Remove, .pop_to = shell::SceneKind::FirstApp});
		return r;
	}
	// The rows sliding to their scale-mode places take no edit pad and no sidebar press, as legacy's pad modes
	// exclude it; an audition's release still ends it
	if ((event.x < kMainColumns || (event.x <= kAuditionColumn && event.velocity != 0)) && collapsing(ctx.now_ms)) {
		r.handled = true;
		return r;
	}
	// Quantize takes no mute pad; its main pads reach the shortcut checks (a held audition's velocity shortcut) and
	// then no edit, as main's pad modes exclude it
	if (quantize_.running() && event.x == kMuteColumn) {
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
}

shell::Result InstrumentClipScene::encoder_input(const shell::UiEvent& event, const shell::UiContext& ctx) {
	const services::NoteEditSession* editing = session();
	const bool row_editor = editing != nullptr && editing->owner() == services::NoteSurface::MENU_NOTE_ROW;
	if (row_editor) {
		if (std::optional<shell::Result> taken = note_row_editor_turn(event, ctx)) {
			return *taken;
		}
	}
	shell::Result r;
	bool held = false;
	switch (event.encoder) {
	case widgets::core::EncoderRole::Horizontal:
		held = held_horizontal(event.delta, ctx) || audition_horizontal(event.delta, ctx)
		       || nav_horizontal(event.delta, ctx);
		break;
	case widgets::core::EncoderRole::Vertical: {
		// `main`'s SHIFT arm is the clip view's alone: in the note-row editor a SHIFT turn scrolls as any turn does
		shell::ButtonSet held_buttons = ctx.held;
		held_buttons.set(ButtonId::Shift, !row_editor && ctx.held.has(ButtonId::Shift));
		const shell::UiContext vertical{.held = held_buttons,
		                                .held_pads = ctx.held_pads,
		                                .shift = ctx.shift && !row_editor,
		                                .sticky = ctx.sticky && !row_editor,
		                                .now_ms = ctx.now_ms,
		                                .profile = ctx.profile,
		                                .lowering = ctx.lowering,
		                                .acceleration_clock_ms = ctx.acceleration_clock_ms};
		held = held_vertical(event.delta, vertical) || audition_vertical(event.delta, vertical)
		       || nav_vertical(event.delta, vertical) || scroll_vertical(event.delta, vertical);
		break;
	}
	case widgets::core::EncoderRole::Tempo:
		held = tempo_turn(event.delta, ctx);
		break;
	case widgets::core::EncoderRole::GoldUpper:
	case widgets::core::EncoderRole::GoldLower:
		// The knobs take the turn
		gold_knob_turned();
		break;
	case widgets::core::EncoderRole::Select:
		held = held_select(event.delta) || kit_row_select(event.delta, ctx) || audition_select(event.delta, ctx)
		       || preset_select(event.delta, ctx);
		break;
	default:
		break;
	}
	// The rows scrolled under the note-row editor: the menu shows the row now selected
	if (row_editor && event.encoder == widgets::core::EncoderRole::Vertical && !ctx.held.has(ButtonId::YEnc)
	    && ports_->clip_commands != nullptr) {
		ports_->clip_commands->refresh_note_menu(bind::NoteMenuRefresh::ReadAgainOffRoot);
	}
	if (held) {
		r.handled = true;
		(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	}
	return r;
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
		return;
	}
	(void)audition_button(ButtonId::XEnc, false, ctx);
	if (std::exchange(state_.x_mode, false)) {
		base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
	}
	else if (const services::NoteEditSession* s = session();
	         s != nullptr && s->count() != 0 && !s->auditioning() && !state_.session_held) {
		// Notes held alone (the X pressed under a menu): the release still takes the nudge's popup down
		base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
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

void InstrumentClipScene::compute_tick_square(uint32_t now_ms) {
	tick_square_ = widgets::grid::kNoTickSquare;
	const bind::ClipRowFacts* facts = ports_ != nullptr ? ports_->clip_rows : nullptr;
	const std::optional<bind::ClipScreenFacts> screen =
	    clip_ && facts != nullptr ? facts->screen(*clip_) : std::nullopt;
	if (flash_cursor() == project::FlashCursor::OFF || !screen || !screen->playing) {
		return;
	}
	// `ClipView::getTickSquare`'s gates: no mode but an audition's, and nothing open over the view
	const bool idle = idle_but_auditions(now_ms) && (ports_->ui == nullptr || ports_->ui->root_current());
	const int32_t before_scroll = timeline_.x_scroll;
	const timeline::TimelineState::TickSquare t =
	    timeline_.tick_square(screen->live_pos, {.recording_linearly = screen->recording,
		                                         .ui_idle = idle,
		                                         .clip_unarmed = screen->unarmed,
		                                         .max_length = screen->max_length});
	if (t.scrolled) {
		follow_linear_recording(before_scroll, idle);
	}
	if (t.square >= 0 && t.square < kMainColumns) {
		tick_square_ = static_cast<uint8_t>(t.square);
	}
}

void InstrumentClipScene::follow_linear_recording(int32_t before_scroll, bool idle) {
	// `ClipNavigationTimelineView::horizontalScrollForLinearRecording`: the pads slide only with nothing else going
	// on, and the scroll position shows unless a popup is up
	if (idle) {
		publish_timeline(before_scroll, timeline_.x_zoom);
	}
	else if (ports_->clip_writes != nullptr) {
		ports_->clip_writes->set_clip_navigation(timeline_.x_scroll, timeline_.x_zoom);
	}
	if (ports_->ui == nullptr || !ports_->ui->popup_showing()) {
		show_bars_and_beats(static_cast<uint32_t>(timeline_.x_scroll), true);
	}
}

void InstrumentClipScene::render_grid(widgets::grid::GridFrame& frame) {
	// `graphicsRoutine` before the render, as the main loop runs it.
	compute_tick_square(frame.now_ms());
	advance_timers(frame);
	if (state_.collapse.active) {
		if (!state_.moved_rows_drawn) {
			draw_moved_rows(frame);
		}
		if (widgets::grid::row_collapse(frame, state_.collapse)) {
			// The tick squares stay over the sliding rows, as legacy's graphics routine keeps drawing them
			const views::grid::NoteGrid d = present_grid(cells_);
			if (d.show_ticks) {
				frame.region({.x = 0, .y = 0, .w = kMainColumns, .h = kRows}, [&](widgets::grid::GridFrame& main) {
					widgets::grid::tick_squares(main, d.ticks, d.muted_tick);
				});
			}
			return;
		}
	}
	const views::grid::NoteGrid grid = present_grid(cells_);
	// A scroll or zoom slides from the pads as they last settled to the new view, as
	// `PadLEDs` (`origin/main:src/deluge/hid/led/pad_leds.h`) slides them
	const gfx::grid::Rect main_rect{.x = 0, .y = 0, .w = kMainColumns, .h = kRows};
	const auto paint = [&](widgets::grid::GridFrame& main) {
		views::grid::note_grid(main, grid);
		draw_note_pulse(main, grid);
	};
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
	const std::optional<views::oled::ClipNameScreen> name = present_name();
	shown_name_ = name_key(name);
	if (name) {
		views::oled::clip_name_screen(frame, *name, name_scroll_, info_scroll_);
	}
}

void InstrumentClipScene::leds(widgets::core::LedFrame& frame) {
	(void)frame.set(static_cast<widgets::core::LedId>(ButtonId::Keyboard),
	                widgets::core::LedState{.kind = widgets::core::LedState::Kind::Off, .period_ms = 0, .until_ms = 0});
	// The song's triplets view, read live so an undo that puts it back shows (`TimelineView::setTripletsLEDState`).
	const std::optional<bind::ClipNavigation> navigation =
	    ports_ != nullptr && ports_->clips != nullptr ? ports_->clips->clip_navigation() : std::nullopt;
	(void)frame.set(static_cast<widgets::core::LedId>(ButtonId::Triplets),
	                widgets::core::LedState{.kind = navigation.has_value() && navigation->triplets_on
	                                                    ? widgets::core::LedState::Kind::On
	                                                    : widgets::core::LedState::Kind::Off,
	                                        .period_ms = 0,
	                                        .until_ms = 0});
	// The song button held from rest lights its LED for the hold
	if (state_.session_held) {
		(void)frame.set(
		    static_cast<widgets::core::LedId>(ButtonId::Session),
		    widgets::core::LedState{.kind = widgets::core::LedState::Kind::On, .period_ms = 0, .until_ms = 0});
	}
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

shell::Gestures InstrumentClipScene::gestures() const {
	shell::Gestures held;
	held.set(shell::Gesture::Quantizing, quantize_.running());
	held.set(shell::Gesture::XEncoderHeld, state_.x_mode);
	held.set(shell::Gesture::ScaleButtonHeld, root_flash_.blinking());
	held.set(shell::Gesture::DraggingKitRow, state_.dragging_kit_row);
	held.set(shell::Gesture::AddingDrumRow, state_.new_kit_row.has_value());
	return held;
}

} // namespace deluge::ui::scenes::instrument_clip
