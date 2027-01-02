/// @file
/// @brief The arranger scene's state and routing: its rows, its holds, the status and audition pads, the LEDs and the
///        timers.

#include "ui/scenes/arranger/arranger_scene.h"
#include "base/notify/dirty_set.h"
#include "project/clip_address.h"
#include "project/device_settings.h"
#include "project/topology/ids.h"
#include "ui/scenes/arranger/arranger_state.h"
#include "ui/scenes/arranger/results.h"

#include "project/song.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_steps.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/bind/ports/track_edits.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/follow.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/playback_edges.h"

import std.compat;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.widgets.core.metrics;
import deluge.ui.widgets.grid.effects;
import deluge.ui.widgets.oled.frame;
import deluge.ui.views.oled.session_main;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace deluge::ui::scenes::arranger {

namespace {

using detail::handled;
using detail::repaint;
using shell::ButtonId;
using shell::Result;
using shell::UiContext;
using shell::UiEvent;

} // namespace

void ArrangerScene::open(std::optional<project::ClipAddress> clip, const project::Song* model) {
	clip_ = clip;
	model_ = model;
}

void ArrangerScene::reset() {
	launch_.release_all();
	held_instance_.reset();
	entering_ = false;
	hold_carries_ = false;
	drop_held_track();
	x_enc_mode_ = false;
	blink_due_ms_.reset();
	blink_clock_stale_ = false;
}

void ArrangerScene::refresh_rows() {
	tracks_now_.reset();
	// The rows read past a new track's landing: it lands unheld (`reconcile_tracks` takes the pending track before
	// reading them), and no later track takes its place.
	pending_track_.reset();
	if (const bind::ArrangementRows* r = rows_port()) {
		rows_ = r->rows_on_screen();
	}
	known_tracks_.clear();
	for (const bind::ArrangementTrack& t : tracks_now()) {
		known_tracks_.push_back(t.track);
	}
}

const std::vector<bind::ArrangementTrack>& ArrangerScene::tracks_now() const {
	if (!tracks_now_) {
		tracks_now_ = rows_port() != nullptr ? rows_port()->tracks() : std::vector<bind::ArrangementTrack>{};
	}
	return *tracks_now_;
}

const bind::ArrangementTrack* ArrangerScene::track_facts(project::TrackId track) const {
	const std::vector<bind::ArrangementTrack>& tracks = tracks_now();
	const auto it = std::ranges::find(tracks, track, &bind::ArrangementTrack::track);
	return it != tracks.end() ? &*it : nullptr;
}

void ArrangerScene::on_model_changed(const base::notify::DirtySet& dirty) {
	tracks_now_.reset();
	// A stem export puts the arrangement's scroll back at the top left as it ends: the rows are read again from there.
	if (const bool exporting = stem_export_running(); std::exchange(export_seen_, exporting) && !exporting) {
		refresh_rows();
	}
	reconcile_tracks(dirty.has(base::notify::Dirty::OutputChanged));
	// The held track's row may now play another clip: the knobs follow it. Neither fact carries an output identity,
	// so the held row's own track is read again.
	if (dirty.has(base::notify::Dirty::OutputChanged) || dirty.has(base::notify::Dirty::ActiveClipChanged)) {
		refresh_held_track_knobs();
	}
	// The rows the arrangement's row scroll puts on screen: an undo puts the scroll back under the view.
	if (const bind::ArrangementRows* const rows = rows_port(); rows != nullptr && rows->rows_on_screen() != rows_) {
		refresh_rows();
	}
	// The squares go at once when the pad driver's are cleared (a keyboard or a waveform over the view), and when
	// playback stops, as `PlaybackHandler::endPlayback` clears them.
	if (dirty.has(base::notify::Dirty::TickSquares)
	    || (dirty.has(base::notify::Dirty::PlaybackState)
	        && (rows_port() == nullptr || !rows_port()->play_position()))) {
		shown_ticks_ = {};
	}
	// `ArrangerView::playbackEnded`, whether or not the view is the current UI.
	if (dirty.has(base::notify::Dirty::PlaybackState) && ports_ != nullptr && ports_->transport != nullptr
	    && edges_.observe(ports_->transport->playing()) == services::PlaybackEdge::Ended) {
		playback_ended(ports_->ui == nullptr || ports_->ui->root_current());
	}
}

bool ArrangerScene::on_enter(const shell::SceneId& /*id*/) {
	// A hold handed over before the view opened (the session's held clip) stays held; one that went into its clip is
	// over.
	if (std::exchange(entering_, false)) {
		held_instance_.reset();
	}
	own_render_pending_ = false;
	refresh_rows();
	// Back on the view, the screen may begin following the play cursor (never stop).
	if (ports_ != nullptr && ports_->follow != nullptr && !ports_->follow->following()) {
		reassess_follow();
	}
	name_scroll_ = {};
	info_scroll_ = {};
	// An edge while the view was away was not this view's: the next one counts from here.
	if (ports_ != nullptr && ports_->transport != nullptr) {
		(void)edges_.observe(ports_->transport->playing());
	}
	return true;
}

void ArrangerScene::on_exit() {
	// The next view sets PLAY's LED, which ends an alert on it.
	if (controls_ != nullptr) {
		controls_->end_play_alert();
	}
	// The way into a clip keeps its hold for the view's return (`on_enter` ends it).
	if (!entering_) {
		held_instance_.reset();
	}
	// A held track's audition note ends with the view.
	if (held_track_ && ports_ != nullptr && ports_->track_audition != nullptr) {
		ports_->track_audition->end_audition(held_track_->track);
	}
	drop_held_track();
	pending_track_.reset();
	x_enc_mode_ = false;
	launch_.release_all();
}

void ArrangerScene::on_resume() {
	// The redraw the scene asked for under that UI drew the UI, not the view: the render its closing brings is
	// legacy's.
	own_render_pending_ = false;
	// A new track's pad let go under that UI never reached the view: it lands unheld (`refresh_rows` forgets it).
	refresh_rows();
}

Mode ArrangerScene::mode() const {
	if (stem_export_running()) {
		return Mode::StemExport;
	}
	// A record count-in was a mode of its own in `main`, which every arm asking for no mode refused.
	if (const bind::Transport* const transport = bind::port_of(ports_, &bind::Ports::transport);
	    transport != nullptr && transport->count_in_active()) {
		return Mode::Other;
	}
	if (held_instance_) {
		return Mode::HoldingInstance;
	}
	if (held_track_) {
		return Mode::HoldingTrack;
	}
	if (launch_.arming_view()) {
		return Mode::ArmingView;
	}
	// LOAD or SAVE held are the global controls' own holds; MIDI learn is a mode of its own.
	if ((controls_ != nullptr && (controls_->holding_load() || controls_->holding_save()))
	    || (learn_ != nullptr && learn_->active())) {
		return Mode::Other;
	}
	return Mode::None;
}

RootFacts ArrangerScene::root_facts() const {
	// The scene's own modes only: LOAD or SAVE held and MIDI learn are the services' own, which they track.
	const Mode m = mode();
	return {.mode = m == Mode::None || m == Mode::Other ? RootMode::None : RootMode::Other,
	        .view = RootContext::Arranger,
	        .timeline = true,
	        .song_or_arranger = true,
	        .song_screen = !holding_instance_alone() || entering_clip()};
}

void ArrangerScene::root_focus_regained() {
	if (ports_ != nullptr && ports_->root_steps != nullptr) {
		ports_->root_steps->arranger_focus(held_instance_.has_value());
	}
}

void ArrangerScene::frame_following(bool follow) {
	bind::RootSteps* const steps = ports_ != nullptr ? ports_->root_steps : nullptr;
	const bool rendered = take_song_screen_rendered();
	if (steps != nullptr) {
		steps->arranger_frame_begin(rendered);
	}
	follow_vu_meter();
	if (flash_cursor() != project::FlashCursor::OFF) {
		frame_ticks(follow);
	}
	if (steps != nullptr) {
		steps->arranger_tempo_readout(holding_instance_alone());
	}
}

Result ArrangerScene::handle(const UiEvent& event, const UiContext& ctx) {
	const Result r = dispatch(event, ctx);
	// A track the event changed, made or deleted takes its rows and hold before the frame draws.
	tracks_now_.reset();
	reconcile_tracks();
	return r;
}

Result ArrangerScene::performance_sidebar_pad(uint8_t x, uint8_t y, bool on, const UiContext& ctx) {
	if (x < kMainColumns) {
		return Result::unhandled();
	}
	return handle(
	    UiEvent{.kind = UiEvent::Kind::Pad, .x = x, .y = y, .velocity = static_cast<uint8_t>(on ? 64 : 0), .on = on},
	    ctx);
}

Result ArrangerScene::performance_turn(const UiEvent& event, const UiContext& ctx) {
	if (event.kind != UiEvent::Kind::Encoder
	    || (event.encoder != widgets::core::EncoderRole::Select
	        && event.encoder != widgets::core::EncoderRole::Vertical)) {
		return Result::unhandled();
	}
	return handle(event, ctx);
}

bool ArrangerScene::render_names_under_performance(widgets::oled::OledFrame& frame) {
	if (!names_under_performance()) {
		return false;
	}
	views::oled::session_main(frame, present_oled(), name_scroll_, info_scroll_);
	return true;
}

bool ArrangerScene::names_end_under_performance() {
	if (std::exchange(own_render_pending_, false)) {
		return false;
	}
	return std::exchange(names_drawn_, false) && held_track_.has_value();
}

ArrangerScene::TypeLeds ArrangerScene::type_leds_under_performance() const {
	// As `leds` picks the track: one that landed after its pad was let go, else the one held.
	const std::optional<project::TrackId> lit = blinking_track_ ? blinking_track_
	                                            : held_track_   ? std::optional{held_track_->lit}
	                                                            : std::nullopt;
	if (!lit) {
		return {};
	}
	const bind::ArrangementTrack* const t = track_facts(*lit);
	return {.shown = true,
	        .blinking = t != nullptr && t->kind != project::TrackKind::AUDIO ? std::optional{t->kind} : std::nullopt};
}

void ArrangerScene::performance_entered() {
	refresh_rows();
	// The view opens with no track held: one still held was left by a view that could not end it.
	end_held_track();
	hold_carries_ = false;
	// The view's focus sets the LEDs (`setCentralLEDStates`): no type blinks, and X goes down again under it.
	blinking_track_.reset();
	x_enc_mode_ = false;
}

void ArrangerScene::performance_left() {
	// A held track's hold and audition go on only into this scene, whose pad release ends them, as main's mode does;
	// any other view could never end them.
	if (!std::exchange(hold_carries_, false)) {
		end_held_track();
	}
	blinking_track_.reset();
	x_enc_mode_ = false;
	held_instance_.reset();
	pending_track_.reset();
	// A carried hold opens the arranger on its track's names, as main's screen under the mode draws them.
	names_drawn_ = held_track_.has_value();
}

bool ArrangerScene::refuses_reversion() const {
	// A track's audition allows an undo; every other mode refuses one (LOAD or SAVE held and MIDI learn too).
	const Mode m = mode();
	return entering_ || (m != Mode::None && m != Mode::HoldingTrack);
}

Result ArrangerScene::dispatch(const UiEvent& event, const UiContext& ctx) {
	now_ms_ = ctx.now_ms;
	tracks_now_.reset();
	if (entering_) {
		return handled(); // on the way into the held instance's clip: the transition takes no input
	}
	if (learn_ != nullptr) {
		learn_->set_other_mode_active(!learn_->active() && mode() != Mode::None);
	}
	switch (event.kind) {
	case UiEvent::Kind::Pad:
		if (event.x >= kMainColumns && ports_ != nullptr && ports_->vu_meter != nullptr
		    && ports_->vu_meter->takes_pads()) {
			return handled(); // the sidebar shows the VU meter: its pads do nothing
		}
		if (event.x == kStatusColumn) {
			return status_pad(event.y, event.on, ctx);
		}
		if (event.x == kAuditionColumn) {
			return audition_pad(event.y, event.on);
		}
		return main_pad(event.x, event.y, event.on, ctx);
	case UiEvent::Kind::Button:
	case UiEvent::Kind::EncoderButton:
		return button(event, ctx);
	case UiEvent::Kind::Encoder:
		return turn(event, ctx);
	default:
		return Result::unhandled();
	}
}

Result ArrangerScene::button(const UiEvent& event, const UiContext& ctx) {
	if (event.on) {
		cross_screen_toggles_ = event.button == ButtonId::CrossScreen;
	}
	if (std::optional<Result> r = track_button(event, ctx)) {
		return *r;
	}
	// BACK's undo is the global controls', refused while an instance is held (`refuses_reversion`).
	return time_button(event);
}

Result ArrangerScene::turn(const UiEvent& event, const UiContext& ctx) {
	switch (event.encoder) {
	case widgets::core::EncoderRole::Select:
		// X held is a mode of its own: the turn does nothing meanwhile.
		if (x_enc_mode_) {
			return handled();
		}
		if (held_instance_) {
			cycle_held(event.delta);
			return repaint();
		}
		if (held_track_) {
			(void)track_ops_.select_turn(held_track_->track, event.delta);
			return repaint();
		}
		// With nothing held: the song's playback takes the turn.
		if (mode() == Mode::None && ports_ != nullptr && ports_->transport_actions != nullptr) {
			ports_->transport_actions->select_turn_while_playing(event.delta);
		}
		return handled();
	case widgets::core::EncoderRole::Horizontal:
		return horizontal_turn(event.delta, ctx);
	case widgets::core::EncoderRole::Vertical:
		return vertical_turn(event.delta, ctx);
	default:
		return Result::unhandled();
	}
}

services::ClipLaunch::Around ArrangerScene::around(uint8_t y, const UiContext& /*ctx*/) const {
	using Hold = services::ClipLaunch::ArrangerHold;
	// X held over a hold is neither: the pad does nothing.
	Hold hold = Hold::NOTHING;
	if (held_instance_) {
		hold = x_enc_mode_ ? Hold::OTHER : Hold::INSTANCE;
	}
	else if (held_track_) {
		hold = x_enc_mode_ ? Hold::OTHER : held_track_->y == y ? Hold::OWN_AUDITION : Hold::AUDITION;
	}
	else if (mode() == Mode::Other) {
		hold = Hold::OTHER;
	}
	else if (x_enc_mode_) {
		hold = Hold::SOLO_BUTTON;
	}
	return services::ClipLaunch::Around{.learning = learn_ != nullptr && learn_->active(), .arranger = hold};
}

Result ArrangerScene::status_pad(uint8_t y, bool on, const UiContext& ctx) {
	if (y >= kRows || !rows_[y]) {
		return handled();
	}
	(void)launch_.track_status_pad(*rows_[y], on, ctx, around(y, ctx));
	return repaint();
}

void ArrangerScene::drop_held_track() {
	if (!held_track_) {
		return;
	}
	if (bind::TrackEdits* edits = ports_ != nullptr ? ports_->track_edits : nullptr) {
		edits->end_track_moves(held_track_->track); // the next hold's moves are a step of their own
	}
	held_track_.reset();
}

void ArrangerScene::end_held_track() {
	if (!held_track_) {
		return;
	}
	const project::TrackId track = held_track_->track;
	drop_held_track();
	after_hold(false);
	if (bind::TrackAudition* audition = ports_ != nullptr ? ports_->track_audition : nullptr) {
		audition->end_audition(track);
	}
	if (bind::SessionEdits* session_edits = ports_ != nullptr ? ports_->session_edits : nullptr) {
		session_edits->focus_clip(std::nullopt);
	}
}

void ArrangerScene::end_held_instance() {
	if (!held_instance_) {
		return;
	}
	held_instance_.reset();
	after_hold(true);
	if (bind::SessionEdits* session_edits = ports_ != nullptr ? ports_->session_edits : nullptr) {
		session_edits->focus_clip(std::nullopt);
	}
	if (edits() != nullptr) {
		edits()->end_hold();
	}
}

void ArrangerScene::clip_entry_refused() {
	if (std::exchange(entering_, false)) {
		end_held_instance();
	}
}

void ArrangerScene::refresh_held_track_knobs() {
	if (mode() != Mode::HoldingTrack || x_enc_mode_ || ports_ == nullptr || ports_->track_audition == nullptr) {
		return;
	}
	ports_->track_audition->point_knobs(held_track_->track);
}

void ArrangerScene::exit_sub_mode() {
	end_held_track();
	end_held_instance();
}

void ArrangerScene::take_held_instance(project::TrackId track, project::InstanceId instance, uint8_t x, uint8_t y,
                                       const bind::ArrangementPlacement& placed) {
	const int32_t scroll = rows_port() != nullptr ? rows_port()->navigation().x_scroll : 0;
	held_instance_ = HeldInstance{.track = track,
	                              .instance = instance,
	                              .x = x,
	                              .y = y,
	                              .y_pressed = y,
	                              .since_ms = now_ms_,
	                              .desired_length = placed.length,
	                              .valid_scroll = scroll + placed.later_by,
	                              .valid = true,
	                              .on_head = false,
	                              .release_acts = false,
	                              .type_blinks = false};
	// The rows as the arrangement's row scroll now puts them, the instance under the pressed row.
	refresh_rows();
	place_dragged();
	// The scene's clock stood still while the session was the view: a blink it began runs from the next tick.
	blink_clock_stale_ = blink_due_ms_.has_value();
}

std::optional<project::ClipAddress> ArrangerScene::clip_for_selection() const {
	if (held_instance_ && last_.track && last_.instance) {
		const std::optional<bind::ArrangementInstance> touched = instance_now(*last_.track, *last_.instance);
		if (touched && touched->clip) {
			return project::ClipAddress{.clip_id = std::to_underlying(*touched->clip)};
		}
		return std::nullopt;
	}
	if (held_track_ && session() != nullptr) {
		for (const bind::SessionClipFact& c : session()->clips()) {
			if (c.output_id == std::to_underlying(held_track_->track)) {
				return c.clip;
			}
		}
	}
	return std::nullopt;
}

std::optional<uint8_t> ArrangerScene::pressed_x() const {
	return holding_instance_alone() ? std::optional{held_instance_->x} : std::nullopt;
}

uint32_t ArrangerScene::rows_not_showing(std::optional<project::TrackId> track) const {
	uint32_t rows = 0xFFFFFFFFu;
	if (!track) {
		return rows; // a track with no name greys every row
	}
	for (uint8_t y = 0; y < kRows; ++y) {
		if (rows_[y] == *track) {
			rows &= ~(1u << y);
			break;
		}
	}
	return rows;
}

bool ArrangerScene::draws_song_readout(shell::SongReadout what) const {
	if (what == shell::SongReadout::KeyAndScale || !holding_instance_alone() || entering_clip()) {
		return true;
	}
	const bind::TrackAudition* const audition = ports_ != nullptr ? ports_->track_audition : nullptr;
	return audition != nullptr && audition->knobs_stuttering();
}

bool ArrangerScene::claims_live_pad(uint8_t x, uint8_t /*y*/) const {
	return x == kStatusColumn;
}

widgets::grid::GreyoutMask ArrangerScene::greyout_mask() const {
	if (!launch_.arming_view()) {
		return {};
	}
	widgets::grid::GreyoutMask mask{.cols = 0xFFFFFFFDu, .rows = 0};
	for (uint8_t y = 0; y < kRows; ++y) {
		if (const bind::ArrangementTrack* t = rows_[y] ? track_facts(*rows_[y]) : nullptr;
		    t != nullptr && !t->armed_for_recording) {
			mask.rows |= 1u << y;
		}
	}
	return mask;
}

std::optional<uint32_t> ArrangerScene::next_timer() const {
	std::optional<uint32_t> due = launch_.next_due_ms();
	// The drag's blink steps once its time has passed: woken a millisecond after it.
	if (blink_due_ms_ && (!due || static_cast<int32_t>(*blink_due_ms_ + 1 - *due) < 0)) {
		due = *blink_due_ms_ + 1;
	}
	if (!due) {
		return std::nullopt;
	}
	return static_cast<uint32_t>(std::max(static_cast<int32_t>(*due - now_ms_), 0));
}

bool ArrangerScene::frame_driven() const {
	// Main's graphics routine runs whether or not the song plays: the VU meter moves with the audio in either.
	return rows_port() != nullptr
	       && (rows_port()->play_position().has_value() || (ports_->vu_meter != nullptr && ports_->vu_meter->shows()));
}

void ArrangerScene::tick_at(uint32_t now_ms, uint32_t /*dt_ms*/) {
	now_ms_ = now_ms;
	tracks_now_.reset();
	(void)launch_.tick(now_ms_, launch_.arming().record_down() && mode() == Mode::None && !x_enc_mode_);
	// RECORD's 500 ms come once: held into another mode, they open no arming view later.
	if (const std::optional<uint32_t> due = launch_.next_due_ms();
	    due && !launch_.arming_view() && static_cast<int32_t>(now_ms_ - *due) >= 0) {
		launch_.end_arming_view();
	}
	if (std::exchange(blink_clock_stale_, false) && blink_due_ms_) {
		blink_due_ms_ = now_ms_ + widgets::core::kFastFlashTime;
	}
	advance_blink(now_ms_);
}

void ArrangerScene::tick(uint32_t dt_ms) {
	tick_at(now_ms_ + dt_ms, dt_ms);
}

void ArrangerScene::leds(widgets::core::LedFrame& frame) {
	using widgets::core::LedId;
	using widgets::core::LedState;
	constexpr LedState kOff{LedState::Kind::Off, 0, 0};
	constexpr LedState kOn{LedState::Kind::On, 0, 0};
	constexpr LedState kBlink = LedState::shared(widgets::core::BlinkRate::Normal);
	// The arrangement has no triplets view (`ArrangerView::supportsTriplets`).
	(void)frame.set(static_cast<LedId>(ButtonId::Triplets), kOff);
	// The held track's type blinks (an audio track's none), the held instance's track's likewise; with nothing held the
	// type LEDs are out and CROSS SCREEN shows the follow mode. A hold's name screen puts CROSS SCREEN, KEYBOARD and
	// SCALE out, whatever the clip's own state.
	std::optional<project::TrackId> held;
	if (held_instance_ && held_instance_->type_blinks) {
		held = held_instance_->track;
	}
	else if (held_track_) {
		held = held_track_->lit;
	}
	// A track let go before its new type or preset landed keeps its type blinking, over another row's hold too.
	const std::optional<project::TrackId> blinking = blinking_track_ && !held_instance_ ? blinking_track_ : held;
	std::optional<project::TrackKind> kind;
	if (const bind::ArrangementTrack* t = blinking ? track_facts(*blinking) : nullptr) {
		kind = t->kind;
	}
	for (const auto& [b, k] :
	     {std::pair{ButtonId::Synth, project::TrackKind::SYNTH}, std::pair{ButtonId::Kit, project::TrackKind::KIT},
	      std::pair{ButtonId::Midi, project::TrackKind::MIDI_OUT}, std::pair{ButtonId::Cv, project::TrackKind::CV}}) {
		(void)frame.set(static_cast<LedId>(b), kind == k ? kBlink : kOff);
	}
	const bool follow =
	    ports_ != nullptr && ports_->arrangement_scroll != nullptr && ports_->arrangement_scroll->follow_mode();
	(void)frame.set(static_cast<LedId>(ButtonId::CrossScreen), !held && follow ? kOn : kOff);
	for (const ButtonId b : {ButtonId::Keyboard, ButtonId::Scale}) {
		(void)frame.set(static_cast<LedId>(b), kOff);
	}
	if (blink_restart_) {
		frame.restart(widgets::core::BlinkRate::Normal);
		blink_restart_ = false;
	}
}

ArrangerScene& arranger_scene() {
	static ArrangerScene scene;
	return scene;
}

} // namespace deluge::ui::scenes::arranger
