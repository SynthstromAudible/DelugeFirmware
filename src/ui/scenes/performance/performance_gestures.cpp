/// @file
/// @brief `PerformanceScene`'s gestures: the pads, the select encoder and the column presses they make, as
///        `PerformanceView`'s `padAction`, `normalPadAction`, `padPressAction`, `padReleaseAction` and
///        `selectEncoderAction` run them.

#include "base/notify/dirty_set.h"
#include "host/chains/params.h"
#include "plugin/types/param.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/bind/ports/performance_params.h"
#include "ui/scenes/bind/ports/performance_root.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/performance/performance_state.h"
#include "ui/scenes/session/session_scene.h"

#include "ui/scenes/services/global_controls.h"
#include "ui/shell/input_lowering.h"

#include "gui/l10n/strings.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

namespace deluge::ui::scenes::performance {

namespace {

using deluge::ui::shell::Action;
using deluge::ui::shell::Result;

/// @brief Handled, with the whole frame asked for again.
Result repainted() {
	Result r;
	r.handled = true;
	(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
	return r;
}

/// @brief The song's stutter rate, the one param whose column stutters while pressed.
bool is_stutter(const std::optional<deluge::plugin::ParamId>& param) {
	return param == deluge::host::chains::param::kStutterRate;
}

} // namespace

Result PerformanceScene::pad(uint8_t x, uint8_t y, bool on, const deluge::ui::shell::UiContext& ctx) {
	if (x >= kColumns) {
		// The sidebar: the session's or the arranger's (its scene takes it), outside the editing modes, while the VU
		// meter or a menu has not taken it; the session grid's mode pads leave for the session, which takes the press.
		bind::PerformanceRoot* const root = ports_ != nullptr ? ports_->performance_root : nullptr;
		if (state_.mode != EditingMode::Off || root == nullptr || !root->sidebar_taken()) {
			return repainted();
		}
		if (on && root->sidebar_pad_leaves(x, y)) {
			release_view_on_exit();
			root->to_session_with_pad(x, y, on);
			return repainted();
		}
		if (over_session()) {
			(void)deluge::ui::scenes::session::session_scene().performance_sidebar_pad(x, y, on, ctx);
		}
		else if (over_arranger()) {
			auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
			const bool held = arranger.held_track().has_value();
			(void)arranger.performance_sidebar_pad(x, y, on, ctx);
			// A held track's release draws the whole screen (`auditionEnded`): an FX display under its names goes too.
			if (held && !arranger.held_track()) {
				state_.fx_display.reset();
			}
		}
		return repainted();
	}
	if (on && ctx.shift) {
		// SHIFT + a pad: ignored in an editing mode; otherwise the menu at that pad's shortcut.
		if (state_.mode == EditingMode::Off && ports_ != nullptr && ports_->root_views != nullptr) {
			(void)ports_->root_views->menu_shortcut_pad(x, y, on);
		}
		return Result{.handled = true};
	}
	if (state_.mode == EditingMode::Param) {
		param_editor_pad(x, y, on);
		return repainted();
	}
	const bool other_column = state_.mode == EditingMode::Value && state_.last_press.active && state_.last_press.x != x;
	if (other_column || !state_.layout[x].param) {
		return Result{.handled = true};
	}
	const uint32_t hold_ms = ctx.lowering != nullptr ? ctx.lowering->hold_time_ms() : 100;
	normal_pad(x, y, on, ctx.now_ms, hold_ms);
	return repainted();
}

void PerformanceScene::normal_pad(uint8_t x, uint8_t y, bool on, uint32_t now_ms, uint32_t hold_ms) {
	const std::optional<deluge::plugin::ParamId> param = state_.layout[x].param;
	ColumnPress& press = state_.press[x];
	if (on) {
		if (press.row == static_cast<int8_t>(y)) {
			return;
		}
		backup_presses();
		// Another column on the same param gives up its press to this one.
		for (uint8_t i = 0; i < kColumns; i++) {
			if (i == x || state_.layout[i].param != param) {
				continue;
			}
			if ((state_.last_press.active && state_.last_press.x == i) || state_.press[i].latched) {
				if (state_.press[i].latched) {
					state_.first_press.x = static_cast<int8_t>(i);
				}
				press.previous_knob_pos = state_.press[i].previous_knob_pos;
				state_.press[i] = ColumnPress{};
				// Legacy logged this column without closing the step (`logPerformanceViewPress(i, false)`); with no
				// press record that is nothing, and the step stays open for this press's write.
			}
		}
		press_pad(x, y, now_ms);
		return;
	}
	const bool previous_active = press.previous_knob_pos && press.row == static_cast<int8_t>(y);
	const bool short_press = now_ms - press.pressed_at_ms < hold_ms;
	if ((press.latched && short_press) || (previous_active && (is_stutter(param) || !short_press))) {
		if (restore_latched(x)) {
			press.previous_knob_pos = state_.backup[x].current_knob_pos;
		}
		else if (state_.first_press.x && restore_latched(static_cast<uint8_t>(*state_.first_press.x))) {
			press.previous_knob_pos = state_.backup[static_cast<size_t>(*state_.first_press.x)].current_knob_pos;
		}
		release_pad(x);
	}
	else if (!is_stutter(param) && previous_active && short_press) {
		press.latched = true;
	}
	if (state_.mode == EditingMode::Off) {
		log_press();
	}
	update_change_status();
}

void PerformanceScene::press_pad(uint8_t x, uint8_t y, uint32_t now_ms, bool render) {
	const int32_t value = state_.layout[x].row_values[y];
	if (!set_param(x, value, render)) {
		return;
	}
	ColumnPress& press = state_.press[x];
	state_.undone[x].reset(); // a new press is the column's now
	press.latched = false;
	press.row = static_cast<int8_t>(y);
	press.pressed_at_ms = now_ms;
	press.current_knob_pos = value;
	state_.last_press = PadPress{
	    .active = true, .x = static_cast<int8_t>(x), .y = static_cast<int8_t>(y), .param = state_.layout[x].param};
}

void PerformanceScene::release_pad(uint8_t x, bool render) {
	const std::optional<int32_t> previous = state_.press[x].previous_knob_pos;
	if (!previous || !set_param(x, *previous, render)) {
		return;
	}
	if (restore_latched(x)) {
		restore_latched_press(x);
	}
	else if (state_.first_press.x && restore_latched(static_cast<uint8_t>(*state_.first_press.x))) {
		state_.press[x] = ColumnPress{};
		restore_latched_press(static_cast<uint8_t>(*state_.first_press.x));
		state_.first_press.x.reset();
	}
	else {
		state_.press[x] = ColumnPress{};
		state_.last_press = PadPress{};
	}
}

bool PerformanceScene::set_param(uint8_t x, int32_t knob_pos, bool render) {
	if (ports_ == nullptr || ports_->performance == nullptr || !state_.layout[x].param) {
		return false;
	}
	bind::PerformanceParams& params = *ports_->performance;
	const deluge::plugin::ParamId param = *state_.layout[x].param;
	const std::optional<int32_t> now = params.knob_pos(param);
	if (!now) {
		return false;
	}
	// A press moving to another pad of the stutter column ends the stutter the earlier one began.
	if (is_stutter(param) && params.stuttering()) {
		params.stutter(false);
	}
	ColumnPress& press = state_.press[x];
	if (!press.previous_knob_pos) {
		press.previous_knob_pos = now;
	}
	(void)params.set_knob_pos(param, knob_pos);
	state_.written[x] = knob_pos;
	if (state_.mode == EditingMode::Off && is_stutter(param) && press.previous_knob_pos != knob_pos) {
		params.stutter(true);
	}
	if (render) {
		const bool quantized = params.quantized_stutter(param);
		draw_fx(FxDisplay{.param = param,
		                  .value = quantized ? knob_pos : params.display_value(param, knob_pos),
		                  .quantized = quantized});
	}
	return true;
}

void PerformanceScene::select_turn(int8_t detents) {
	// `selectEncoderAction`: in value editing, the picked row's value follows the turn, from the param's own value.
	if (!state_.last_press.active || state_.mode != EditingMode::Value || !state_.last_press.x || !state_.last_press.y
	    || ports_ == nullptr || ports_->performance == nullptr) {
		return;
	}
	const auto x = static_cast<uint8_t>(*state_.last_press.x);
	const auto y = static_cast<size_t>(*state_.last_press.y);
	const std::optional<deluge::plugin::ParamId> param = state_.layout[x].param;
	if (!param) {
		return;
	}
	if (const std::optional<int32_t> now = ports_->performance->knob_pos(*param)) {
		state_.press[x].current_knob_pos = now;
	}
	const int32_t from = state_.press[x].current_knob_pos.value_or(0) + kKnobPosOffset;
	const int32_t to = from + detents < 0 ? from : std::min<int32_t>(from + detents, kMaxKnobPos);
	state_.layout[x].row_values[y] = to - kKnobPosOffset;
	if (set_param(x, state_.layout[x].row_values[y], true)) {
		update_change_status();
	}
}

Result PerformanceScene::button(const deluge::ui::shell::UiEvent& event, const deluge::ui::shell::UiContext& ctx) {
	using deluge::ui::shell::ButtonId;
	// SAVE's and LOAD's holds: the shell's own, or legacy's where its button tail runs them (`View::buttonAction`).
	const bind::PerformanceRoot* host_root = ports_ != nullptr ? ports_->performance_root : nullptr;
	const bool holding_save = ctx.held.has(ButtonId::Save) || (host_root != nullptr && host_root->holding_save());
	const bool holding_load = ctx.held.has(ButtonId::Load) || (host_root != nullptr && host_root->holding_load());
	// `buttonAction`'s first statement: any KEYBOARD press ends the peek of the press that opened the view (its
	// release no longer leaves), whichever arm then takes it.
	if (event.button == ButtonId::Keyboard && event.on) {
		keyboard_peek_from_.reset();
	}
	if (event.button == ButtonId::Keyboard && event.on && holding_save) {
		// SAVE + KEYBOARD: the layout to the card, and SAVE's hold over, so its release opens nothing.
		save_layout();
		if (global_controls_ != nullptr) {
			global_controls_->end_load_save_hold();
		}
		if (ports_ != nullptr && ports_->performance_root != nullptr) {
			ports_->performance_root->end_save_load_hold();
		}
		Result r = repainted();
		(void)r.actions.push_back(
		    Action{.kind = Action::Kind::Popup,
		           .popup_string = static_cast<uint16_t>(deluge::l10n::String::STRING_FOR_PERFORM_DEFAULTS_SAVED)});
		return r;
	}
	if (event.button == ButtonId::Keyboard && event.on && holding_load) {
		// LOAD + KEYBOARD: the layout from the card, and LOAD's hold over.
		load_layout();
		if (global_controls_ != nullptr) {
			global_controls_->end_load_save_hold();
		}
		if (ports_ != nullptr && ports_->performance_root != nullptr) {
			ports_->performance_root->end_save_load_hold();
		}
		state_.fx_display.reset();
		Result r = repainted();
		(void)r.actions.push_back(
		    Action{.kind = Action::Kind::Popup,
		           .popup_string = static_cast<uint16_t>(deluge::l10n::String::STRING_FOR_PERFORM_DEFAULTS_LOADED)});
		return r;
	}
	// The peek's release goes back whatever else is held (`buttonAction`'s KEYBOARD release arm tests no SHIFT).
	if (event.button == ButtonId::Keyboard && !event.on && keyboard_peek_from_ && ctx.lowering != nullptr
	    && ctx.now_ms - *keyboard_peek_from_ >= ctx.lowering->hold_time_ms()) {
		if (ports_ != nullptr && ports_->performance_root != nullptr) {
			release_view_on_exit();
			ports_->performance_root->leave();
		}
		return repainted();
	}
	if (event.button == ButtonId::Keyboard && ctx.shift) {
		if (event.on) {
			walk_editing_mode();
		}
		return repainted();
	}
	if (event.button == ButtonId::Back && ctx.held.has(ButtonId::XEnc)) {
		// BACK with the horizontal encoder held: every press let go.
		if (event.on) {
			reset_view();
		}
		return repainted();
	}
	if (event.button == ButtonId::Back && state_.mode != EditingMode::Off) {
		if (event.on) {
			state_.mode = EditingMode::Off;
			state_.fx_display.reset();
		}
		return repainted();
	}
	bind::PerformanceRoot* root = ports_ != nullptr ? ports_->performance_root : nullptr;
	switch (event.button) {
	case ButtonId::Keyboard: {
		// KEYBOARD: back where the song came from; its release too, when the press that opened the view was held past
		// the hold time (the peek).
		const bool peeked = !event.on && keyboard_peek_from_ && ctx.lowering != nullptr
		                    && ctx.now_ms - *keyboard_peek_from_ >= ctx.lowering->hold_time_ms();
		if (root != nullptr && (event.on || peeked)) {
			release_view_on_exit();
			root->leave();
		}
		return repainted();
	}
	case ButtonId::Clip:
		if (event.on && root != nullptr && root->clip_may_leave()) {
			release_view_on_exit();
			root->to_view_for_clip();
		}
		return repainted();
	case ButtonId::Session:
		if (ctx.shift) {
			return {};
		}
		if (root != nullptr) {
			root->session_button(event.on, ctx.held.has(ButtonId::Record),
			                     over_session() && deluge::ui::scenes::session::session_scene().grid_pad_held());
		}
		return Result{.handled = true};
	case ButtonId::SelectEnc:
		if (ctx.shift) {
			return {};
		}
		if (event.on && state_.mode == EditingMode::Off && root != nullptr) {
			root->open_menu();
		}
		return Result{.handled = true};
	case ButtonId::XEnc:
		// The hold BACK reads, and over the arranger its X hold.
		if (over_arranger()) {
			deluge::ui::scenes::arranger::arranger_scene().performance_x_button(event.on);
			return repainted();
		}
		return Result{.handled = true};
	case ButtonId::YEnc:
		if (event.on && !ctx.shift && root != nullptr) {
			root->show_root_note_and_scale();
		}
		return Result{.handled = true};
	case ButtonId::Play:
		// PLAY: the transport's, after the stutter column lets go.
		if (event.on) {
			release_stutter();
		}
		return {};
	case ButtonId::Back:
		// BACK: the undo's, after the presses are forgotten and the view's own display is back.
		if (event.on) {
			state_.first_press = PadPress{};
			state_.last_press = PadPress{};
			update_change_status();
			state_.fx_display.reset();
		}
		return {};
	default:
		return {};
	}
}

void PerformanceScene::release_stutter() {
	// `releaseStutter`: the stutter column a press holds lets go, when the stutter came from it.
	if (ports_ == nullptr || ports_->performance == nullptr || !ports_->performance->stuttering()
	    || !state_.last_press.x) {
		return;
	}
	release_pad(static_cast<uint8_t>(*state_.last_press.x), false);
}

void PerformanceScene::release_view_on_exit() {
	// `releaseViewOnExit`: the stutter released, the presses forgotten, the editing modes off.
	release_stutter();
	state_.first_press = PadPress{};
	state_.last_press = PadPress{};
	state_.mode = EditingMode::Off;
}

void PerformanceScene::walk_editing_mode() {
	// SHIFT + KEYBOARD: off, then value editing, then param editing, then off again.
	if (state_.mode == EditingMode::Param) {
		state_.mode = EditingMode::Off;
		state_.fx_display.reset();
		return;
	}
	const bool entering = state_.mode == EditingMode::Off;
	state_.mode = entering ? EditingMode::Value : EditingMode::Param;
	blink_restart_ = true; // the mode's `setCentralLEDStates` (legacy reopens the view: `focusRegained`)
	if (state_.mode == EditingMode::Value) {
		reset_view();
	}
	update_change_status();
	state_.fx_display.reset();
}

bool PerformanceScene::showing_param(deluge::plugin::ParamId param, int32_t knob_pos) {
	if (state_.mode == EditingMode::Off && state_.last_press.active) {
		if (state_.last_press.param != param || ports_ == nullptr || ports_->performance == nullptr) {
			return false;
		}
		// `possiblyRefreshPerformanceViewDisplay` shows the number, a quantized stutter's too (its length words are the
		// pads' own display).
		draw_fx(FxDisplay{.param = param, .value = ports_->performance->display_value(param, knob_pos)});
		return true;
	}
	if (!state_.last_press.active && state_.mode != EditingMode::Param) {
		// With an FX display up, even under a held track's names, the view's own display (`renderViewDisplay`) over
		// both.
		if (std::exchange(state_.fx_display, std::nullopt) && over_arranger()) {
			(void)deluge::ui::scenes::arranger::arranger_scene().hide_names_under_performance();
		}
	}
	return false;
}

bool PerformanceScene::mod_knob_turned() {
	if (state_.mode != EditingMode::Off || ports_ == nullptr || ports_->performance == nullptr) {
		return false;
	}
	if (!state_.last_press.active || !state_.last_press.param || !state_.last_press.x) {
		// With an FX display up, even under a held track's names, the view's own display (`renderViewDisplay`) over
		// both.
		const bool had = state_.fx_display.has_value();
		state_.fx_display.reset();
		if (had && over_arranger()) {
			(void)deluge::ui::scenes::arranger::arranger_scene().hide_names_under_performance();
		}
		return had;
	}
	// `getParameterValue` for the held column: drawn only when its param's value moved since the press last read it.
	bind::PerformanceParams& params = *ports_->performance;
	const deluge::plugin::ParamId param = *state_.last_press.param;
	const std::optional<int32_t> knob_pos = params.knob_pos(param);
	ColumnPress& press = state_.press[static_cast<size_t>(*state_.last_press.x)];
	if (!knob_pos || press.current_knob_pos == knob_pos) {
		return false;
	}
	press.current_knob_pos = knob_pos;
	const bool quantized = params.quantized_stutter(param);
	draw_fx(FxDisplay{.param = param,
	                  .value = quantized ? *knob_pos : params.display_value(param, *knob_pos),
	                  .quantized = quantized});
	return true;
}

bool PerformanceScene::mod_knob_pushed(bool on, bool stutter_knob) {
	if (on && stutter_knob) {
		release_stutter();
		state_.fx_display.reset();
	}
	return ports_ != nullptr && ports_->performance != nullptr && ports_->performance->stuttering()
	       && state_.last_press.active && is_stutter(state_.last_press.param);
}

void PerformanceScene::set_editing_mode(EditingMode mode) {
	if (mode == EditingMode::Off) {
		return;
	}
	state_.mode = mode;
	blink_restart_ = true;
	if (mode == EditingMode::Value) {
		reset_view();
	}
	// The view's own display: legacy's route opens the view again, and its `focusRegained` draws it.
	state_.fx_display.reset();
}

void PerformanceScene::reset_view() {
	// `resetPerformanceView`: every press forgotten; in value editing a latched column lets its param go.
	state_.first_press = PadPress{};
	state_.last_press = PadPress{};
	for (uint8_t x = 0; x < kColumns; x++) {
		if (state_.mode == EditingMode::Param) {
			state_.layout[x] = ColumnLayout{};
		}
		else if (state_.press[x].latched && state_.layout[x].param) {
			release_pad(x, false);
		}
	}
	update_change_status();
	state_.fx_display.reset();
}

void PerformanceScene::param_editor_pad(uint8_t x, uint8_t y, bool on) {
	// `paramEditorPadAction`: a shortcut pad picks a song param, then a column's pad gives the column that param (or
	// clears it, when it already has it).
	if (on) {
		if (!state_.first_press.active) {
			if (const SongParam* p = shortcut_at(x, y)) {
				state_.first_press = PadPress{
				    .active = true, .x = static_cast<int8_t>(x), .y = static_cast<int8_t>(y), .param = p->param};
				draw_fx(FxDisplay{.param = p->param});
			}
			return;
		}
		ColumnLayout& column = state_.layout[x];
		const bool same = column.param == state_.first_press.param && column.shortcut_x == state_.first_press.x
		                  && column.shortcut_y == state_.first_press.y;
		reset_column(x);
		if (same) {
			column = ColumnLayout{};
		}
		else {
			column.param = state_.first_press.param;
			column.shortcut_x = state_.first_press.x;
			column.shortcut_y = state_.first_press.y;
			for (const SongParam& p : song_params()) {
				if (p.param == state_.first_press.param) {
					column.colour = p.colour;
					column.tail = p.tail;
					break;
				}
			}
		}
		update_change_status();
		return;
	}
	if (state_.first_press.x == static_cast<int8_t>(x) && state_.first_press.y == static_cast<int8_t>(y)) {
		state_.first_press = PadPress{};
		state_.fx_display.reset();
	}
}

void PerformanceScene::reset_column(uint8_t x) {
	// `resetFXColumn`: a latched column lets its param go (and an undone press of the param it had is gone).
	state_.undone[x].reset();
	if (state_.press[x].latched && state_.layout[x].param) {
		release_pad(x, false);
	}
	update_change_status();
}

void PerformanceScene::update_change_status() {
	// `updateLayoutChangeStatus`: the layout, the latches and the rows' values against the card's.
	state_.any_changes_to_save = false;
	for (size_t x = 0; x < kColumns; x++) {
		const ColumnLayout& now = state_.layout[x];
		const ColumnLayout& saved = state_.saved.layout[x];
		const ColumnPress& press = state_.press[x];
		const ColumnPress& saved_press = state_.saved.press[x];
		if (now.param != saved.param || press.latched != saved_press.latched || press.row != saved_press.row
		    || press.previous_knob_pos != saved_press.previous_knob_pos || now.row_values != saved.row_values) {
			state_.any_changes_to_save = true;
			break;
		}
	}
	// `blinkLed(SAVE)` while editing with changes, which restarts the shared blink phase.
	if (state_.mode != EditingMode::Off && state_.any_changes_to_save) {
		blink_restart_ = true;
	}
}

bool PerformanceScene::param_assigned(deluge::plugin::ParamId param) const {
	return std::ranges::any_of(state_.layout, [&](const ColumnLayout& c) { return c.param == param; });
}

void PerformanceScene::backup_presses() {
	state_.backup = state_.press;
	state_.backed_up = true;
}

bool PerformanceScene::restore_latched(uint8_t x) const {
	return !state_.press[x].latched && state_.backup[x].latched;
}

void PerformanceScene::restore_latched_press(uint8_t x) {
	state_.press[x] = state_.backup[x];
	state_.last_press.y = state_.backup[x].row;
}

bool PerformanceScene::any_press_changed() const {
	return state_.backed_up && state_.backup != state_.press;
}

void PerformanceScene::log_press() {
	// No undo record carries the columns' press (their lit rows are re-derived from the song after an undo); the
	// param writes made their own. The step they joined ends here, so the next press starts its own.
	if (any_press_changed() && ports_ != nullptr && ports_->performance != nullptr) {
		ports_->performance->close_step();
	}
}

void PerformanceScene::draw_fx(const FxDisplay& fx) {
	state_.fx_display = fx;
	// Drawn over a held track's names, which it ends.
	if (over_arranger()) {
		(void)deluge::ui::scenes::arranger::arranger_scene().hide_names_under_performance();
	}
}

void PerformanceScene::on_model_changed(const deluge::base::notify::DirtySet& dirty) {
	rederive_presses();
	// A track landing under the view (an empty row's new track, a held track's new preset) takes its rows and hold.
	if (over_arranger()) {
		deluge::ui::scenes::arranger::arranger_scene().on_model_changed(dirty);
	}
}

void PerformanceScene::rederive_presses() {
	if (ports_ == nullptr || ports_->performance == nullptr) {
		return;
	}
	// Only an undo or a redo: any other write to a column's param (a gold knob, MIDI, automation) leaves its press, as
	// legacy's presses are left, and is taken as the value the column now holds, so a later undo of something else
	// leaves the column alone.
	const uint32_t generation = ports_->performance->undo_generation();
	if (generation == seen_undo_generation_) {
		for (size_t x = 0; x < kColumns; x++) {
			if (state_.layout[x].param && state_.press[x].current_knob_pos) {
				if (const std::optional<int32_t> now = ports_->performance->knob_pos(*state_.layout[x].param)) {
					state_.written[x] = *now;
				}
			}
		}
		return;
	}
	seen_undo_generation_ = generation;
	bool followed = false;
	for (size_t x = 0; x < kColumns; x++) {
		ColumnPress& press = state_.press[x];
		const ColumnLayout& layout = state_.layout[x];
		if (layout.param && !press.current_knob_pos && state_.undone[x]) {
			// A press an undo left on no row: back when the song's value is its value again (a redo).
			const std::optional<int32_t> now = ports_->performance->knob_pos(*layout.param);
			if (now && *now == state_.undone[x]->current_knob_pos) {
				press = *state_.undone[x];
				state_.undone[x].reset();
				state_.written[x] = *now;
				followed = true;
			}
			continue;
		}
		if (!layout.param || !press.current_knob_pos) {
			continue; // a column with no press has nothing to follow
		}
		const std::optional<int32_t> now = ports_->performance->knob_pos(*layout.param);
		const int32_t expected = state_.written[x].value_or(*press.current_knob_pos);
		if (!now || *now == expected) {
			continue;
		}
		followed = true;
		const auto row = std::ranges::find(layout.row_values, *now);
		if (row == layout.row_values.end()) {
			state_.undone[x] = press;
			press = ColumnPress{};
			state_.written[x].reset();
			if (state_.last_press.x == static_cast<int8_t>(x)) {
				state_.last_press = PadPress{};
			}
			continue;
		}
		// Latched on the row it now lights, its reset value the value it holds: a tap or a reset lets it go (a write of
		// the value it already has, which records nothing).
		press = ColumnPress{.row = static_cast<int8_t>(row - layout.row_values.begin()),
		                    .latched = true,
		                    .previous_knob_pos = *now,
		                    .current_knob_pos = *now};
		state_.written[x] = *now;
	}
	// The song changed under the columns (an undo redraws the whole view): the view's own display again.
	if (followed) {
		state_.fx_display.reset();
	}
}

} // namespace deluge::ui::scenes::performance
