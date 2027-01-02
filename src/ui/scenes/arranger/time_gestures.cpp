/// @file
/// @brief The arranger scene's time and navigation: the horizontal turn's scroll, zoom, time insert and delete and the
///        held instance's drag; the clear with X held; CROSS SCREEN's follow mode; the play cursor's follow each frame
///        and at playback's end; the zoom and scroll slides.

#include "project/topology/ids.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/arranger/arranger_state.h"
#include "ui/scenes/arranger/results.h"

#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "project/device_settings.h"
#include "project/song.h"
#include "project/timeline_limits.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/pad_colour.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/transport.h"
#include "ui/scenes/bind/ports/vu_meter.h"
#include "ui/scenes/services/follow.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/timeline/timeline.h"

import std.compat;
import deluge.ui.l10n.id;

import deluge.base.numeric.bits;
import deluge.music.note_length;
import deluge.ui.gfx.color;
import deluge.ui.gfx.grid.pad_grid;
import deluge.base.numeric.divide;
import deluge.base.text.number_format;
import deluge.ui.widgets.core.metrics;
import deluge.ui.widgets.grid.columns;
import deluge.ui.widgets.grid.frame;
import deluge.ui.views.grid.arrangement;
import deluge.ui.views.grid.playhead;
import deluge.ui.views.grid.track_sidebar;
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

/// @brief No zoom in from this many ticks a column or fewer.
constexpr uint32_t kMinZoom = 3;

/// @brief A bar, in the song's ticks at its smallest magnitude.
constexpr int32_t kBarTicks = 96;

} // namespace

bool ArrangerScene::slide_running() const {
	return slides_.running();
}

bool ArrangerScene::no_mode() const {
	return mode() == Mode::None && !x_enc_mode_ && !slide_running();
}

void ArrangerScene::set_scroll(int32_t x_scroll) {
	if (ports_ == nullptr || ports_->arrangement_scroll == nullptr || rows_port() == nullptr) {
		return;
	}
	bind::ArrangementNavigation nav = rows_port()->navigation();
	nav.x_scroll = x_scroll;
	ports_->arrangement_scroll->set_navigation(nav);
}

void ArrangerScene::reassess_follow() {
	if (ports_ == nullptr || ports_->follow == nullptr || rows_port() == nullptr) {
		return;
	}
	const bool on = ports_->arrangement_scroll != nullptr && ports_->arrangement_scroll->follow_mode();
	ports_->follow->reassess(on, on ? rows_port()->play_position() : std::nullopt, rows_port()->navigation());
}

void ArrangerScene::after_hold(bool instance) {
	// A drag's scroll into the time before the start goes back to the start, but not from under X, another mode.
	if (instance && !x_enc_mode_ && rows_port() != nullptr && rows_port()->navigation().x_scroll < 0) {
		set_scroll(0);
	}
	x_enc_mode_ = false;
	blinking_track_.reset();
	blink_due_ms_.reset();
	if (ports_ != nullptr && ports_->follow != nullptr && ports_->follow->following()) {
		reassess_follow(); // the hold may have left the cursor off the screen: following may stop, but not start
	}
}

void ArrangerScene::show_bars_and_beats(int32_t ticks) const {
	if (model_ == nullptr) {
		return;
	}
	// Bars, beats and sixteenths counted from one.
	const int32_t bar = deluge::base::numeric::increase_magnitude(kBarTicks, model_->playing_input_tick_magnitude());
	if (bar < 16) {
		return;
	}
	const base::numeric::Quotient bars = base::numeric::divide(ticks, bar);
	const base::numeric::Quotient beats = base::numeric::divide(bars.remainder, bar >> 2);
	const int64_t sixteenths = base::numeric::trunc_div(beats.remainder, bar >> 4);
	base::notify::Notice n{};
	char* at = n.text;
	char* const end = n.text + sizeof(n.text) - 1;
	for (const int64_t part : {bars.quotient + 1, beats.quotient + 1, sixteenths + 1}) {
		if (at != n.text && end - at >= 3) {
			at = std::copy_n(" : ", 3, at);
		}
		std::array<char, 21> digits{};
		const std::string_view text = base::text::format_int(digits, part);
		at = std::copy_n(text.data(), std::min(text.size(), static_cast<size_t>(end - at)), at);
	}
	(void)base::notify::notices().push(n);
}

void ArrangerScene::show_zoom() const {
	const bind::ArrangementRows* const r = rows_port();
	if (model_ == nullptr || r == nullptr) {
		return;
	}
	// The zoom as a note length a column, up until X is let go.
	const music::NoteLengthName name = music::note_length_name(
	    music::note_magnitude(r->navigation().x_zoom, model_->playing_input_tick_magnitude()), "-notes", true);
	base::notify::Notice n{.kind = base::notify::Notice::Kind::Text, .persistent = true};
	const std::string_view text = name.view();
	std::copy_n(text.data(), std::min(text.size(), sizeof(n.text) - 1), n.text);
	(void)base::notify::notices().push(n);
}

Result ArrangerScene::time_button(const UiEvent& event) {
	const bool on = event.on;
	switch (event.button) {
	case ButtonId::XEnc:
		x_enc_down_ = on;
		if (on) {
			if (no_mode()) {
				show_zoom();
			}
			x_enc_mode_ = true;
		}
		else if (std::exchange(x_enc_mode_, false)) {
			base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
		}
		return Result::unhandled();
	case ButtonId::AffectEntire:
		// From no mode: the song's affect-entire flips, and the knobs take the song again.
		if (on && no_mode() && ports_ != nullptr && ports_->session_edits != nullptr) {
			ports_->session_edits->toggle_affect_entire();
		}
		return handled();
	case ButtonId::CrossScreen:
		// Its release toggles the follow mode, unless another button was pressed while it was held.
		if (!on && mode() == Mode::None && !x_enc_mode_ && !slide_running() && cross_screen_toggles_
		    && ports_ != nullptr && ports_->arrangement_scroll != nullptr) {
			ports_->arrangement_scroll->set_follow_mode(!ports_->arrangement_scroll->follow_mode());
		}
		return repaint();
	case ButtonId::Back:
		// With X held and nothing else: the arrangement cleared.
		if (x_enc_mode_ && mode() == Mode::None && !slide_running()) {
			if (on && edits() != nullptr) {
				base::notify::notice_string(std::to_underlying(l10n::TextId::ArrangementCleared));
				edits()->clear_arrangement();
			}
			return repaint();
		}
		return Result::unhandled();
	default:
		return Result::unhandled();
	}
}

Result ArrangerScene::horizontal_turn(int8_t offset, const UiContext& ctx) {
	const bind::ArrangementRows* const r = rows_port();
	if (r == nullptr || slide_running()) {
		return handled();
	}
	if (x_enc_mode_ && mode() == Mode::None) {
		if (!ctx.shift) {
			zoom(offset);
		}
		return repaint();
	}
	if (ctx.shift) {
		// Time inserted or deleted at the screen's left edge, never while the arrangement plays.
		if (!no_mode()) {
			return handled();
		}
		if (r->play_position()) {
			if (controls_ != nullptr) {
				controls_->alert_play(ctx.now_ms);
			}
			return handled();
		}
		const bind::ArrangementNavigation nav = r->navigation();
		const int32_t amount = offset * static_cast<int32_t>(nav.x_zoom);
		if (edits() == nullptr || !edits()->shift_time(nav.x_scroll, amount)) {
			return handled();
		}
		// The last touched instance moved with the time after the edit point; one before it, or none, stays.
		if (last_.pos && *last_.pos >= nav.x_scroll) {
			*last_.pos += amount;
		}
		return repaint();
	}
	if (x_enc_mode_ || (mode() != Mode::None && mode() != Mode::HoldingInstance)) {
		return handled();
	}
	// A turn takes the held pad's press from its release. A held instance's drag may scroll before the start, as far as
	// the instance reaching 0; the screen itself stops at 0.
	bool drag_left = false;
	if (held_instance_) {
		held_instance_->release_acts = false;
		if (const std::optional<bind::ArrangementInstance> i =
		        instance_now(held_instance_->track, held_instance_->instance)) {
			drag_left = i->pos + (r->navigation().x_scroll - held_instance_->valid_scroll) > 0;
		}
	}
	if (drag_left || r->navigation().x_scroll > 0 || offset > 0) {
		scroll_by(offset);
	}
	return repaint();
}

void ArrangerScene::scroll_by(int32_t squares) {
	const bind::ArrangementRows* const r = rows_port();
	const bind::ArrangementNavigation nav = r->navigation();
	const auto zoom = static_cast<int32_t>(nav.x_zoom);
	const bool dragging = held_instance_.has_value();
	if (held_instance_) {
		held_instance_->release_acts = false;
	}
	int32_t amount = squares * zoom;
	if (!dragging) {
		amount = std::max(amount, -nav.x_scroll);
	}
	// The screen stops a square past the arrangement's end, short of the sequence's limit.
	const int32_t max_scroll =
	    std::clamp(r->length() - 1 + zoom, int32_t{0}, project::kMaxSequenceLength - (zoom << 4));
	int32_t scroll = nav.x_scroll + amount;
	if (scroll > max_scroll && zoom > 0) {
		scroll = static_cast<int32_t>(base::numeric::trunc_div(max_scroll, zoom)) * zoom;
	}
	if (scroll != nav.x_scroll) {
		set_scroll(scroll);
		if (dragging) {
			place_dragged();
		}
		reassess_follow();
	}
	show_bars_and_beats(dragging ? std::max(r->navigation().x_scroll, 0) : r->navigation().x_scroll);
}

void ArrangerScene::place_dragged() {
	HeldInstance& held = *held_instance_;
	bind::ArrangementEdits* const e = edits();
	const std::optional<project::TrackId> to = rows_[held.y_pressed];
	const std::optional<bind::ArrangementInstance> instance = instance_now(held.track, held.instance);
	if (e == nullptr || !to || !instance) {
		return;
	}
	const int32_t scroll = rows_port()->navigation().x_scroll;
	const int32_t moved_by = scroll - held.valid_scroll;
	if (*to == held.track && moved_by == 0) {
		held.valid = true; // back where it last sat validly
		return;
	}
	const std::expected<void, bind::EditRefusal> moved =
	    e->move_instance(held.track, held.instance, {.track = *to, .pos = instance->pos + moved_by});
	if (!moved) {
		held.valid = false;
		// A place it may not go blinks, starting dark; it stays held where it last sat validly.
		if (moved.error() == bind::EditRefusal::Overlaps || moved.error() == bind::EditRefusal::NotAudio) {
			blink_lit_ = false;
			blink_due_ms_ = now_ms_ + widgets::core::kFastFlashTime;
		}
		return;
	}
	const bool changed_track = *to != held.track;
	held.track = *to;
	held.y = held.y_pressed;
	held.valid = true;
	held.valid_scroll = scroll;
	blink_due_ms_.reset();
	if (const std::optional<bind::ArrangementInstance> placed = instance_now(held.track, held.instance)) {
		touch(held.track, *placed);
		if (changed_track && placed->clip) {
			e->focus_instance(held.track, held.instance); // the knobs follow its clip onto the new track
		}
	}
}

void ArrangerScene::zoom(int8_t offset) {
	const bind::ArrangementRows* const r = rows_port();
	if (ports_ == nullptr || ports_->arrangement_scroll == nullptr) {
		return;
	}
	const bind::ArrangementNavigation before = r->navigation();
	// A turn right zooms out (one doubling a detent's turn, whatever its size), left zooms in.
	const int32_t magnitude = -offset;
	if (magnitude < 0 ? before.x_zoom <= kMinZoom : before.x_zoom >= r->max_zoom()) {
		return;
	}
	const uint32_t zoom = magnitude < 0 ? before.x_zoom >> 1 : before.x_zoom << 1;
	// While following, the play cursor stays on its square; otherwise the left edge stays.
	int64_t scroll = before.x_scroll;
	const std::optional<int32_t> play = r->play_position();
	if (play && ports_->follow != nullptr && ports_->follow->following()) {
		scroll =
		    std::max<int64_t>(0, *play - deluge::base::numeric::increase_magnitude(*play - before.x_scroll, magnitude));
	}
	scroll = std::min<int64_t>(scroll, project::kMaxSequenceLength - (int64_t{zoom} << 4));
	scroll = base::numeric::floor_div(scroll + (zoom >> 1), zoom) * zoom;
	bind::ArrangementNavigation after = before;
	after.x_scroll = static_cast<int32_t>(scroll);
	after.x_zoom = zoom;
	ports_->arrangement_scroll->set_navigation(after);
	timeline::ask_zoom_slide(slides_, before.x_scroll, before.x_zoom, after.x_scroll, zoom);
	show_zoom();
}

bool ArrangerScene::slide_scroll_to(int32_t x_scroll) {
	const bind::ArrangementRows* const r = rows_port();
	if (r == nullptr || ports_->arrangement_scroll == nullptr) {
		return false;
	}
	const bind::ArrangementNavigation nav = r->navigation();
	if (nav.x_zoom == 0) {
		return false;
	}
	const int64_t squares = base::numeric::trunc_div(
	    x_scroll > nav.x_scroll ? x_scroll - nav.x_scroll : nav.x_scroll - x_scroll, static_cast<int32_t>(nav.x_zoom));
	if (squares <= 1) {
		return false;
	}
	set_scroll(x_scroll);
	slides_.ask_scroll(static_cast<int8_t>(x_scroll > nav.x_scroll ? 1 : -1),
	                   static_cast<uint8_t>(std::min<int64_t>(squares, kMainColumns)));
	scrolling_ = true;
	return true;
}

void ArrangerScene::slide_zoom_to(int32_t x_scroll, uint32_t zoom_before, bool slide) {
	const bind::ArrangementRows* const r = rows_port();
	if (r == nullptr || ports_->arrangement_scroll == nullptr) {
		return;
	}
	const bind::ArrangementNavigation before = r->navigation();
	bind::ArrangementNavigation after = before;
	after.x_scroll = x_scroll;
	ports_->arrangement_scroll->set_navigation(after);
	if (!slide || after.x_zoom == zoom_before) {
		return;
	}
	timeline::ask_zoom_slide(slides_, before.x_scroll, zoom_before, x_scroll, after.x_zoom);
}

void ArrangerScene::finish_slides() {
	if (!slide_running()) {
		return;
	}
	const bool scrolled = std::exchange(scrolling_, false);
	slides_.finish();
	base::notify::raise(base::notify::Dirty::GridMain); // the settled view drawn in the slide's place
	if (scrolled) {
		reassess_follow(); // following judged again where the scroll ends
	}
}

void ArrangerScene::follow_frame() {
	const bind::ArrangementRows* const r = rows_port();
	services::Follow* const follow = ports_ != nullptr ? ports_->follow : nullptr;
	const std::optional<int32_t> play = r != nullptr ? r->play_position() : std::nullopt;
	if (follow == nullptr || !play || entering_ || (session() != nullptr && session()->transitioning())
	    || (ports_->transport != nullptr && ports_->transport->count_in_visual() != 0)) {
		return;
	}
	// The screen keeps the cursor on its square while nothing but a track's audition, X or a zoom is held, and while a
	// stem export plays the song through.
	const Mode m = mode();
	if (follow->following() && (m == Mode::None || m == Mode::HoldingTrack || m == Mode::StemExport) && !scrolling_) {
		if (const std::optional<int32_t> scroll = follow->scroll_for(*play, r->navigation())) {
			set_scroll(*scroll);
			base::notify::raise(base::notify::Dirty::GridMain); // the screen drawn where it now shows
		}
	}
	const bind::ArrangementNavigation nav = r->navigation();
	if (nav.x_zoom != 0) {
		const int64_t square = base::numeric::floor_div(*play - nav.x_scroll, static_cast<int32_t>(nav.x_zoom));
		if (square < 0 || square >= kMainColumns) {
			follow->stop(); // the cursor has left the screen
		}
	}
}

void ArrangerScene::follow_vu_meter() {
	// The knobs' mode buttons show and hide the VU meter outside the scene's input: its sidebar is drawn again then.
	bind::VuMeter* const vu = ports_ != nullptr ? ports_->vu_meter : nullptr;
	if (const std::optional<std::pair<int32_t, int32_t>> rows = vu != nullptr ? vu->sample() : std::nullopt;
	    rows != vu_rows_) {
		vu_rows_ = rows;
		base::notify::raise(base::notify::Dirty::GridSidebar);
	}
}

void ArrangerScene::frame_ticks(bool follow) {
	if (follow) {
		follow_frame();
	}
	const std::array<widgets::grid::TickSquare, kRows> ticks = present_ticks();
	const auto same = [](const widgets::grid::TickSquare& a, const widgets::grid::TickSquare& b) {
		return a.col == b.col && a.colour == b.colour;
	};
	if (!std::ranges::equal(ticks, shown_ticks_, same)) {
		shown_ticks_ = ticks;
		base::notify::raise(base::notify::Dirty::GridMain); // the squares drawn where they now are
	}
}

void ArrangerScene::playback_ended(bool shown) {
	const bind::ArrangementRows* const r = rows_port();
	services::Follow* const follow = ports_ != nullptr ? ports_->follow : nullptr;
	const bind::Transport* const transport = ports_ != nullptr ? ports_->transport : nullptr;
	const std::optional<int32_t> started =
	    transport != nullptr ? transport->arrangement_playback_start() : std::nullopt;
	const Mode m = mode();
	// Not while restarting with X held.
	if (r == nullptr || follow == nullptr || !started || !follow->following()
	    || (m != Mode::None && m != Mode::HoldingTrack) || x_enc_down_ || slide_running()) {
		return;
	}
	const bind::ArrangementNavigation nav = r->navigation();
	const int32_t scroll = follow->scroll_at_end(*started, nav);
	if (scroll == nav.x_scroll || nav.x_zoom == 0) {
		return;
	}
	set_scroll(scroll);
	// Slid when the view is shown with nothing held and it moves more than a square; otherwise it jumps.
	const int64_t squares = base::numeric::trunc_div(
	    scroll > nav.x_scroll ? scroll - nav.x_scroll : nav.x_scroll - scroll, static_cast<int32_t>(nav.x_zoom));
	if (shown && m == Mode::None && squares > 1) {
		slides_.ask_scroll(static_cast<int8_t>(scroll > nav.x_scroll ? 1 : -1),
		                   static_cast<uint8_t>(std::min<int64_t>(squares, kMainColumns)));
		scrolling_ = true;
	}
}

void ArrangerScene::advance_blink(uint32_t now_ms) {
	// Each step once its time has passed, the next a period on from the step's own time, as legacy's timer re-arms from
	// the moment it falls due.
	if (!blink_due_ms_ || static_cast<int32_t>(now_ms - *blink_due_ms_) <= 0) {
		return;
	}
	// X held over the hold stops the blink where it is: the step that falls due meanwhile takes no turn and sets no
	// next, and only another invalid placing starts it again.
	if (held_instance_ && !held_instance_->valid && !x_enc_mode_) {
		blink_lit_ = !blink_lit_;
		blink_due_ms_ = *blink_due_ms_ + widgets::core::kFastFlashTime;
	}
	else {
		blink_due_ms_.reset();
	}
}

void ArrangerScene::render_grid(widgets::grid::GridFrame& frame) {
	render_pads(frame);
	const project::FlashCursor cursor = flash_cursor();
	// The squares the pad driver paints over the rendered image: last.
	gfx::Color muted{};
	if (const bind::ArrangementRows* const r = rows_port(); r != nullptr) {
		const bind::PadColour c = r->muted_tick_colour();
		muted = gfx::Color{.r = c.r, .g = c.g, .b = c.b};
	}
	views::grid::playhead(frame,
	                      {.per_row = shown_ticks_,
	                       .paint = cursor == project::FlashCursor::SLOW,
	                       .muted = muted,
	                       .flash = cursor != project::FlashCursor::OFF,
	                       .fast = cursor == project::FlashCursor::FAST},
	                      flashed_ticks_);
}

void ArrangerScene::render_pads(widgets::grid::GridFrame& frame) {
	const views::grid::Arrangement d = present_grid();
	constexpr gfx::grid::Rect kMain{0, 0, kMainColumns, kRows};
	// The sidebar always, the main pads once: under a slide's step, or settled as what the next slide starts from.
	views::grid::track_sidebar(frame, d.sidebar);
	// The VU meter over it while it takes the sidebar (`View::potentiallyRenderVUMeter`).
	if (const std::optional<bind::VuLevels> vu =
	        ports_ != nullptr && ports_->vu_meter != nullptr ? ports_->vu_meter->levels() : std::nullopt) {
		widgets::grid::vu_meter(frame, static_cast<int32_t>(kMainColumns), vu->left, vu->right);
	}
	else {
		vu_rows_.reset(); // drawn without the meter: its next showing draws it whatever the level
	}
	const auto paint = [&](widgets::grid::GridFrame& main) { views::grid::arrangement_main(main, d); };
	if (slides_.step(frame, kMain, paint)) {
		return;
	}
	if (std::exchange(scrolling_, false)) {
		reassess_follow(); // the scroll's slide over: following judged again where it ended
	}
	slides_.settle(frame, kMain, paint);
}

} // namespace deluge::ui::scenes::arranger
