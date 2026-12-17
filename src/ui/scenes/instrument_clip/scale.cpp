/// @file
/// @brief The instrument clip scene's SCALE button and the row collapse a scale-mode change draws.
///
/// | Gesture                                   | Effect                                                               |
/// |-------------------------------------------|----------------------------------------------------------------------|
/// | SCALE on a kit                            | refused: KIT's LED blinks                                            |
/// | SCALE pressed (any arm)                   | held notes let go; the undo log emptied, as on its release           |
/// | LEARN + SCALE                             | the scale learned from the notes, scale mode entered first           |
/// | SHIFT + SCALE in scale mode               | the scale list                                                       |
/// | SCALE over one audition                   | that row's pitch the root; out of scale mode, entered on it          |
/// | SCALE alone                               | the key shown in scale mode; the default root flashes while held     |
/// | audition pad while SCALE is held alone    | that row's pitch the root, or scale mode entered on it; no toggle    |
/// | SCALE let go, a short press               | scale mode toggled                                                   |
/// | any entry or exit                         | the moved rows slide to their new pad rows; pads wait it out         |
/// | SCALE with LOAD held                      | not this view's                                                      |

#include "project/clip_address.h"
#include "project/note_address.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/view_actions.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "base/notify/notice_queue.h"
#include "ui/scenes/instrument_clip/instrument_clip_state.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/scale_outcome.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/grid/row_collapse.h"

#include <algorithm>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <variant>

namespace deluge::ui::scenes::instrument_clip {

using shell::ButtonId;
using shell::UiContext;

namespace {

/// @return @p y clamped to a collapse's row positions.
int8_t row_position(int16_t y) {
	return static_cast<int8_t>(std::clamp<int16_t>(y, INT8_MIN, INT8_MAX));
}

} // namespace

std::optional<uint8_t> InstrumentClipScene::sole_auditioned_y(const UiContext& ctx) const {
	// Legacy's oneNoteAuditioning: the auditioning mode exactly, one row auditioned
	const services::NoteEditSession* s = session();
	if (!auditioning_only(ctx) || state_.x_mode || s->auditioned_rows().count() != 1) {
		return std::nullopt;
	}
	const std::bitset<services::kNoteRowsOnScreen> rows = s->auditioned_rows();
	uint8_t y = 0;
	while (!rows[y]) {
		++y;
	}
	return y;
}

void InstrumentClipScene::end_all_presses() {
	services::NoteEditSession* s = session();
	if (s == nullptr) {
		return;
	}
	for (size_t i = 0; i < s->presses().size(); ++i) {
		if (!s->presses()[i].has_value()) {
			continue;
		}
		const std::optional<services::EditPress> released = s->release(static_cast<services::PressSlot>(i));
		state_.press_widths[i] = 0;
		if (released.has_value() && ports_->note_holds != nullptr) {
			ports_->note_holds->end_press(released->y);
		}
	}
}

bool InstrumentClipScene::scale_button(bool on, const UiContext& ctx) {
	// LOAD's hold takes SCALE elsewhere
	if ((controls_ != nullptr && controls_->holding_load()) || !clip_.has_value() || ports_ == nullptr
	    || ports_->clip_rows == nullptr || ports_->clip_edits == nullptr) {
		return false;
	}
	const project::ClipAddress clip = *clip_;
	const std::optional<bind::ClipScreenFacts> screen = ports_->clip_rows->screen(clip);
	if (!screen.has_value()) {
		return true;
	}
	if (screen->kit) {
		if (on) {
			state_.kit_alert_from_ms = ctx.now_ms;
		}
		return true;
	}
	// Held pads are tied to their notes by pad row, which a scale change moves notes across
	if (on && session() != nullptr && session()->count() != 0) {
		end_all_presses();
	}
	// No undo reaches back past a scale change
	if (ports_->device_actions != nullptr) {
		ports_->device_actions->delete_all_logs();
	}
	const int32_t scroll_before = screen->y_scroll;
	// The press's mode ends a collapse still running, as legacy's matrix driver stops drawing it
	if (on) {
		state_.collapse.active = false;
		scale_press(clip, screen->scale_mode, ctx);
	}
	else {
		scale_release(clip, screen->scale_mode, ctx);
	}
	const std::optional<bind::ClipScreenFacts> after = ports_->clip_rows->screen(clip);
	if (after.has_value() && after->scale_mode != screen->scale_mode && !state_.collapse.active) {
		begin_collapse(clip, scroll_before, ctx.now_ms);
	}
	return true;
}

void InstrumentClipScene::scale_press(project::ClipAddress clip, bool in_scale, const UiContext& ctx) {
	bind::ClipEdits& scale = *ports_->clip_edits;
	if (ctx.held.has(ButtonId::Learn)) {
		// Entering scale mode takes the UI's mode from learning
		if (!in_scale && learn_ != nullptr && learn_->active()) {
			learn_->end();
		}
		// The rows slide to the layout of the scale entered, the learned one taking over once they arrive
		if (!in_scale) {
			const std::optional<bind::ClipScreenFacts> screen = ports_->clip_rows->screen(clip);
			services::show_scale_outcome(scale.enter_scale_mode(clip, bind::ScaleEntry::clip_screen_on(std::nullopt)),
			                             ports_->clip_screen);
			if (screen.has_value()) {
				begin_collapse(clip, screen->y_scroll, ctx.now_ms);
			}
		}
		services::show_scale_outcome(scale.learn_user_scale(clip), ports_->clip_screen);
		return;
	}
	if (in_scale && ctx.shift) {
		if (ports_->clip_screen != nullptr) {
			(void)ports_->clip_screen->open_scale_list();
		}
		return;
	}
	if (const std::optional<uint8_t> y = sole_auditioned_y(ctx)) {
		if (in_scale) {
			// The host ends the auditions itself
			services::show_scale_outcome(scale.root_from_row(clip, *y), ports_->clip_screen);
		}
		else {
			if (ports_->view_actions != nullptr) {
				ports_->view_actions->end_audition(bind::AuditionEnd::ClipViewWhenAuditioning);
			}
			services::show_scale_outcome(scale.enter_scale_mode(clip, bind::ScaleEntry::clip_screen_on(y)),
			                             ports_->clip_screen);
		}
		return;
	}
	state_.scale_pressed_ms = ctx.now_ms;
	if (in_scale && ports_->clip_screen != nullptr) {
		ports_->clip_screen->show_key();
	}
	if (scale.hold_scale_button(clip)) {
		root_flash_.start(ctx.now_ms);
	}
}

bool InstrumentClipScene::scale_root_pad(uint8_t y, const UiContext& ctx) {
	if (!state_.scale_pressed_ms.has_value() || !clip_.has_value() || ports_ == nullptr || ports_->clip_rows == nullptr
	    || ports_->clip_edits == nullptr) {
		return false;
	}
	const project::ClipAddress clip = *clip_;
	const std::optional<bind::ClipScreenFacts> screen = ports_->clip_rows->screen(clip);
	if (!screen.has_value() || screen->kit) {
		return false;
	}
	// The press is spent on the root: SCALE's release toggles nothing
	state_.scale_pressed_ms.reset();
	bind::ClipEdits& scale = *ports_->clip_edits;
	scale.release_scale_button();
	root_flash_.stop();
	if (screen->scale_mode) {
		services::show_scale_outcome(scale.root_from_row(clip, y), ports_->clip_screen);
		return true;
	}
	if (ports_->view_actions != nullptr) {
		ports_->view_actions->end_audition(bind::AuditionEnd::ClipViewWhenAuditioning);
	}
	services::show_scale_outcome(scale.enter_scale_mode(clip, bind::ScaleEntry::clip_screen_on(y)),
	                             ports_->clip_screen);
	begin_collapse(clip, screen->y_scroll, ctx.now_ms);
	return true;
}

void InstrumentClipScene::scale_release(project::ClipAddress clip, bool in_scale, const UiContext& ctx) {
	bind::ClipEdits& scale = *ports_->clip_edits;
	scale.release_scale_button();
	root_flash_.stop();
	const uint32_t hold_ms = ctx.lowering != nullptr ? ctx.lowering->hold_time_ms() : 100;
	const std::optional<uint32_t> pressed = std::exchange(state_.scale_pressed_ms, std::nullopt);
	if (!pressed.has_value() || ctx.now_ms - *pressed >= hold_ms) {
		return;
	}
	// A short press toggles scale mode
	if (in_scale) {
		base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
		(void)scale.exit_scale_mode(clip, bind::ScalePresentation::ClipScreen);
	}
	else {
		services::show_scale_outcome(scale.enter_scale_mode(clip, bind::ScaleEntry::clip_screen_on(std::nullopt)),
		                             ports_->clip_screen);
	}
}

void InstrumentClipScene::begin_collapse(project::ClipAddress clip, int32_t scroll_before, uint32_t now_ms) {
	const bind::ClipRowFacts& facts = *ports_->clip_rows;
	const std::optional<bind::ClipScreenFacts> screen = facts.screen(clip);
	if (!screen.has_value()) {
		return;
	}
	widgets::grid::RowCollapse& c = state_.collapse;
	c.moves = {};
	c.rows = {};
	c.grey = timeline_.undefined_columns(screen->loop_length);
	const auto moves = facts.scale_moves(clip, scroll_before);
	size_t n = 0;
	for (const bind::RowMoveFact& move : moves) {
		const auto* row = std::get_if<project::NoteRowAddress>(&move.fact.row);
		if (row == nullptr || n == c.moves.size()) {
			continue;
		}
		c.moves[n] = widgets::grid::RowMove{.from = row_position(move.from), .to = row_position(move.to)};
		state_.moved_rows[n] = MovedRow{.row = *row,
		                                .colour = move.fact.colour,
		                                .tail = move.fact.tail,
		                                .blur = move.fact.blur,
		                                .muted = move.fact.muted,
		                                .tails = move.fact.tails};
		++n;
	}
	state_.moved_rows_drawn = false;
	widgets::grid::begin_row_collapse(c, now_ms);
}

bool InstrumentClipScene::collapsing(uint32_t now_ms) const {
	const widgets::grid::RowCollapse& c = state_.collapse;
	return c.active && widgets::grid::row_collapse_progress(now_ms - c.start_ms) < 65536;
}

bool InstrumentClipScene::kit_alerting(uint32_t now_ms) const {
	return state_.kit_alert_from_ms.has_value()
	       && static_cast<int32_t>(now_ms - *state_.kit_alert_from_ms)
	              < static_cast<int32_t>(services::GlobalControls::kAlertMs);
}

} // namespace deluge::ui::scenes::instrument_clip
