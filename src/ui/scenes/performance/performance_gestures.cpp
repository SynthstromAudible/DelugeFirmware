/// @file
/// @brief `PerformanceScene`'s gestures: the pads, the select encoder and the column presses they make, as
///        `PerformanceView`'s `padAction`, `normalPadAction`, `padPressAction`, `padReleaseAction` and
///        `selectEncoderAction` run them.

#include "ui/scenes/performance/performance_scene.h"

#include "ui/shell/input_lowering.h"

#include <algorithm>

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
		return {}; // the sidebar is session's or arranger's
	}
	if (on && ctx.shift) {
		// SHIFT + a pad: ignored in an editing mode; otherwise the menu's shortcut, which is not the scene's.
		return state_.mode != EditingMode::Off ? Result{.handled = true} : Result{};
	}
	if (state_.mode == EditingMode::Param) {
		return Result{.handled = true}; // the param editor's pads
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
				log_press(i);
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
		log_press(x);
	}
}

void PerformanceScene::press_pad(uint8_t x, uint8_t y, uint32_t now_ms, bool render) {
	const int32_t value = state_.layout[x].row_values[y];
	if (!set_param(x, value, render)) {
		return;
	}
	ColumnPress& press = state_.press[x];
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
	if (state_.mode == EditingMode::Off && is_stutter(param) && press.previous_knob_pos != knob_pos) {
		params.stutter(true);
	}
	if (render) {
		const bool quantized = params.quantized_stutter(param);
		state_.fx_display = FxDisplay{.param = param,
		                              .value = quantized ? knob_pos : params.display_value(param, knob_pos),
		                              .quantized = quantized};
	}
	return true;
}

void PerformanceScene::select_turn(int8_t /*detents*/) {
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

void PerformanceScene::log_press(uint8_t /*x*/) {
	// No undo record carries the columns' press (their lit rows are re-derived from the song after an undo); the
	// param writes made their own. The step they joined ends here, so the next press starts its own.
	if (any_press_changed() && ports_ != nullptr && ports_->performance != nullptr) {
		ports_->performance->close_step();
	}
}

void PerformanceScene::on_model_changed(const deluge::base::notify::DirtySet& /*dirty*/) {
	rederive_presses();
}

void PerformanceScene::rederive_presses() {
	if (ports_ == nullptr || ports_->performance == nullptr) {
		return;
	}
	bool followed = false;
	for (size_t x = 0; x < kColumns; x++) {
		ColumnPress& press = state_.press[x];
		const ColumnLayout& layout = state_.layout[x];
		if (!layout.param || !press.current_knob_pos) {
			continue; // a column with no press has nothing to follow
		}
		const std::optional<int32_t> now = ports_->performance->knob_pos(*layout.param);
		if (!now || *now == *press.current_knob_pos) {
			continue;
		}
		followed = true;
		const auto row = std::ranges::find(layout.row_values, *now);
		if (row == layout.row_values.end()) {
			press = ColumnPress{};
			if (state_.last_press.x == static_cast<int8_t>(x)) {
				state_.last_press = PadPress{};
			}
			continue;
		}
		press = ColumnPress{
		    .row = static_cast<int8_t>(row - layout.row_values.begin()), .latched = true, .current_knob_pos = *now};
	}
	// The song changed under the columns (an undo redraws the whole view): the view's own display again.
	if (followed) {
		state_.fx_display.reset();
	}
}

void PerformanceScene::reset_presses() {
	state_.press = {};
	state_.backup = {};
	state_.backed_up = false;
	state_.first_press = PadPress{};
	state_.last_press = PadPress{};
}

} // namespace deluge::ui::scenes::performance
