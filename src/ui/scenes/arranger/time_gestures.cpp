/// @file
/// @brief The arranger scene's time and navigation: the horizontal turn's scroll, zoom, time insert and delete and the
///        held instance's drag; the clear with X held; CROSS SCREEN's follow mode; the play cursor's follow each frame
///        and at playback's end; the zoom and scroll slides.

#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/arranger/results.h"

#include "base/divide.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "music/note_length.h"
#include "project/song.h"
#include "project/timeline_limits.h"
#include "ui/gfx/grid/exp_table.h"
#include "ui/scenes/services/follow.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/views/grid/scroll_slide.h"
#include "ui/views/grid/zoom_slide.h"
#include "ui/widgets/core/metrics.h"

#include <algorithm>
#include <utility>

namespace deluge::ui::scenes::arranger {

namespace {

using detail::handled;
using detail::number_text;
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
	return pending_slide_.kind != PendingSlide::Kind::NONE || scroll_.active || zoom_.active;
}

bool ArrangerScene::no_mode() const {
	return mode() == Mode::NONE && !x_enc_mode_ && !slide_running();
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
	// A drag's scroll into the time before the start goes back to the start.
	if (instance && rows_port() != nullptr && rows_port()->navigation().x_scroll < 0) {
		set_scroll(0);
	}
	x_enc_mode_ = false;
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
	const int32_t bar = gfx::grid::increase_magnitude(kBarTicks, model_->transport.input_tick_magnitude());
	if (bar < 16) {
		return;
	}
	const base::Quotient bars = base::divide(ticks, bar);
	const base::Quotient beats = base::divide(bars.remainder, bar >> 2);
	const int64_t sixteenths = base::trunc_div(beats.remainder, bar >> 4);
	base::notify::notice_text(number_text(static_cast<int32_t>(bars.quotient + 1)) + " : "
	                          + number_text(static_cast<int32_t>(beats.quotient + 1)) + " : "
	                          + number_text(static_cast<int32_t>(sixteenths + 1)));
}

void ArrangerScene::show_zoom() const {
	const bind::ArrangementRows* const r = rows_port();
	if (model_ == nullptr || r == nullptr) {
		return;
	}
	// The zoom as a note length a column, up until X is let go.
	const music::NoteLengthName name = music::note_length_name(
	    music::note_magnitude(r->navigation().x_zoom, model_->transport.input_tick_magnitude()), "-notes", true);
	base::notify::Notice n{.kind = base::notify::Notice::Kind::Text, .severity = base::notify::Notice::Severity::Warn};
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
	case ButtonId::CrossScreen:
		// Its release toggles the follow mode, unless another button was pressed while it was held.
		if (!on && mode() == Mode::NONE && !x_enc_mode_ && !slide_running() && cross_screen_toggles_
		    && ports_ != nullptr && ports_->arrangement_scroll != nullptr) {
			ports_->arrangement_scroll->set_follow_mode(!ports_->arrangement_scroll->follow_mode());
		}
		return repaint();
	case ButtonId::Back:
		// With X held and nothing else: the arrangement cleared.
		if (x_enc_mode_ && mode() == Mode::NONE && !slide_running()) {
			if (on && edits() != nullptr) {
				base::notify::notice_string(static_cast<uint16_t>(l10n::String::STRING_FOR_ARRANGEMENT_CLEARED));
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
	if (x_enc_mode_ && mode() == Mode::NONE) {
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
	if (x_enc_mode_ || (mode() != Mode::NONE && mode() != Mode::HOLDING_INSTANCE)) {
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
		scroll = static_cast<int32_t>(base::trunc_div(max_scroll, zoom)) * zoom;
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
		touch(held.y_pressed, *placed);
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
		scroll = std::max<int64_t>(0, *play - gfx::grid::increase_magnitude(*play - before.x_scroll, magnitude));
	}
	scroll = std::min<int64_t>(scroll, project::kMaxSequenceLength - (int64_t{zoom} << 4));
	scroll = base::floor_div(scroll + (zoom >> 1), zoom) * zoom;
	bind::ArrangementNavigation after = before;
	after.x_scroll = static_cast<int32_t>(scroll);
	after.x_zoom = zoom;
	ports_->arrangement_scroll->set_navigation(after);
	// The pin square, where the two views line up through the slide (16.16).
	const int32_t pin =
	    static_cast<int32_t>(base::trunc_div(int64_t{before.x_scroll - after.x_scroll} << 16,
	                                         static_cast<int64_t>(zoom) - static_cast<int64_t>(before.x_zoom)));
	pending_slide_ = PendingSlide{.kind = PendingSlide::Kind::ZOOM,
	                              .zoom = gfx::grid::ZoomParams{.old_zoom = static_cast<int32_t>(before.x_zoom),
	                                                            .new_zoom = static_cast<int32_t>(zoom),
	                                                            .pin_square_from = pin,
	                                                            .pin_square_to = pin,
	                                                            .t = 0}};
	show_zoom();
}

void ArrangerScene::finish_slides() {
	if (!slide_running()) {
		return;
	}
	const bool scrolled = std::exchange(scrolling_, false) || pending_slide_.kind == PendingSlide::Kind::SCROLL;
	pending_slide_ = PendingSlide{};
	scroll_.active = false;
	zoom_.active = false;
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
	// The screen keeps the cursor on its square while nothing but a track's audition, X or a zoom is held.
	const Mode m = mode();
	if (follow->following() && (m == Mode::NONE || m == Mode::HOLDING_TRACK) && !scroll_.active
	    && pending_slide_.kind != PendingSlide::Kind::SCROLL) {
		if (const std::optional<int32_t> scroll = follow->scroll_for(*play, r->navigation())) {
			set_scroll(*scroll);
		}
	}
	const bind::ArrangementNavigation nav = r->navigation();
	if (nav.x_zoom != 0) {
		const int64_t square = base::floor_div(*play - nav.x_scroll, static_cast<int32_t>(nav.x_zoom));
		if (square < 0 || square >= kMainColumns) {
			follow->stop(); // the cursor has left the screen
		}
	}
}

std::array<widgets::grid::TickSquare, kRows> ArrangerScene::frame_ticks() {
	follow_frame();
	return present_ticks();
}

void ArrangerScene::playback_ended() {
	const bind::ArrangementRows* const r = rows_port();
	services::Follow* const follow = ports_ != nullptr ? ports_->follow : nullptr;
	const std::optional<int32_t> started = r != nullptr ? r->arrangement_playback_start() : std::nullopt;
	const Mode m = mode();
	// Not while restarting with X held.
	if (follow == nullptr || !started || !follow->following() || (m != Mode::NONE && m != Mode::HOLDING_TRACK)
	    || x_enc_down_ || slide_running()) {
		return;
	}
	const bind::ArrangementNavigation nav = r->navigation();
	const int32_t scroll = follow->scroll_at_end(*started, nav);
	if (scroll == nav.x_scroll || nav.x_zoom == 0) {
		return;
	}
	set_scroll(scroll);
	// Slid when nothing is held and it moves more than a square; otherwise it jumps.
	const int64_t squares = base::trunc_div(scroll > nav.x_scroll ? scroll - nav.x_scroll : nav.x_scroll - scroll,
	                                        static_cast<int32_t>(nav.x_zoom));
	if (m == Mode::NONE && squares > 1) {
		pending_slide_ = PendingSlide{.kind = PendingSlide::Kind::SCROLL,
		                              .direction = static_cast<int8_t>(scroll > nav.x_scroll ? 1 : -1),
		                              .squares = static_cast<uint8_t>(std::min<int64_t>(squares, kMainColumns))};
	}
}

void ArrangerScene::advance_blink(uint32_t now_ms) {
	// Each step once its time has passed, the next a period on from it, so a late tick does not slow the blink.
	if (!blink_due_ms_ || static_cast<int32_t>(now_ms - *blink_due_ms_) <= 0) {
		return;
	}
	if (held_instance_ && !held_instance_->valid) {
		blink_lit_ = !blink_lit_;
		*blink_due_ms_ += widgets::core::kFastFlashTime;
	}
	else {
		blink_due_ms_.reset();
	}
}

void ArrangerScene::render_grid(widgets::grid::GridFrame& frame) {
	const views::grid::Arrangement d = present_grid();
	const gfx::grid::Rect main_rect{0, 0, kMainColumns, kRows};
	const gfx::grid::GridDimensions main_dims{.main_cols = kMainColumns, .sidebar_cols = 0, .rows = kRows};
	// A slide the last input asked for starts from the pads as they last settled, to the new view.
	if (const PendingSlide p = std::exchange(pending_slide_, PendingSlide{}); p.kind != PendingSlide::Kind::NONE) {
		if (shown_ && shown_->dims() == main_dims) {
			gfx::grid::PadGrid& to =
			    p.kind == PendingSlide::Kind::SCROLL
			        ? widgets::grid::begin_scroll(scroll_, *shown_, p.direction, frame.now_ms(), p.squares)
			        : widgets::grid::begin_zoom(zoom_, *shown_, p.zoom, frame.now_ms());
			widgets::grid::GridFrame bare =
			    widgets::grid::root_grid_frame(to, frame.ctx, widgets::core::InputMask::none(), nullptr, nullptr, true);
			views::grid::arrangement(bare, d);
			scrolling_ = p.kind == PendingSlide::Kind::SCROLL;
		}
		else if (p.kind == PendingSlide::Kind::SCROLL) {
			reassess_follow();
		}
	}
	views::grid::arrangement(frame, d);
	bool slid = false;
	if (scroll_.active || zoom_.active) {
		frame.region(main_rect, [&](widgets::grid::GridFrame& main) {
			slid = scroll_.active ? views::grid::scroll_slide(main, scroll_) : views::grid::zoom_slide(main, zoom_);
		});
	}
	if (slid) {
		return;
	}
	if (std::exchange(scrolling_, false)) {
		reassess_follow(); // the scroll's slide over: following judged again where it ended
	}
	frame.region(main_rect, [&](widgets::grid::GridFrame& main) {
		shown_.emplace(main_dims);
		for (uint8_t y = 0; y < kRows; ++y) {
			for (uint8_t x = 0; x < kMainColumns; ++x) {
				shown_->set(x, y, main.peek(x, y));
			}
		}
	});
}

} // namespace deluge::ui::scenes::arranger
