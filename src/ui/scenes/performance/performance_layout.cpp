/// @file
/// @brief `PerformanceScene`'s layout file: read once a visit asks for it, applied as `PerformanceView` applied its
///        defaults, saved on SAVE + KEYBOARD and reloaded on LOAD + KEYBOARD.

#include "ui/scenes/performance/performance_scene.h"

namespace deluge::ui::scenes::performance {

void PerformanceScene::poll_layout() {
	if (!layout_pending_ || ports_ == nullptr || ports_->performance_layouts == nullptr) {
		return;
	}
	bind::PerformanceLayout read{};
	switch (ports_->performance_layouts->poll(read)) {
	case bind::LayoutRead::Pending:
		return;
	case bind::LayoutRead::Absent:
	case bind::LayoutRead::Malformed:
		layout_pending_ = false; // the default layout, already in place
		return;
	case bind::LayoutRead::Ready:
		layout_pending_ = false;
		apply_layout(read);
		// `focusRegained`: the read's own undo steps are not the user's.
		if (ports_->device_actions != nullptr) {
			ports_->device_actions->delete_all_logs();
		}
		return;
	}
}

void PerformanceScene::apply_layout(const bind::PerformanceLayout& read) {
	for (size_t x = 0; x < kColumns; x++) {
		const bind::PerformanceLayout::Column& c = read.columns[x];
		ColumnLayout column{};
		for (const SongParam& p : song_params()) {
			if (c.param == p.param) {
				column = ColumnLayout{
				    .param = p.param, .shortcut_x = p.x, .shortcut_y = p.y, .colour = p.colour, .tail = p.tail};
				break;
			}
		}
		column.row_values = c.row_values;
		if (column.param && ports_ != nullptr && ports_->performance != nullptr
		    && ports_->performance->quantized_stutter(*column.param)) {
			column.row_values = kQuantizedStutterRowValues;
		}
		state_.layout[x] = column;
		ColumnPress press{};
		// The hold status: a latched press, except on the stutter column, which never latches.
		if (c.held && column.param != deluge::host::chains::param::kStutterRate) {
			press.latched = true;
		}
		if (c.held_row) {
			press.row = c.held_row;
			press.current_knob_pos = column.row_values[static_cast<size_t>(*c.held_row)];
		}
		press.previous_knob_pos = c.previous_knob_pos;
		state_.press[x] = press;
		// `initializeHeldFX`: a latched column sets its param to its row's value; any other forgets its press.
		if (press.latched && press.current_knob_pos && press.previous_knob_pos && column.param) {
			(void)set_param(static_cast<uint8_t>(x), *press.current_knob_pos, false);
		}
		else if (!press.latched) {
			state_.press[x] = ColumnPress{};
		}
	}
	state_.saved = SavedLayout{.layout = state_.layout, .press = state_.press};
	state_.backup = state_.press;
	update_change_status();
}

void PerformanceScene::save_layout() {
	bind::PerformanceLayout out{};
	for (size_t x = 0; x < kColumns; x++) {
		const ColumnLayout& column = state_.layout[x];
		const ColumnPress& press = state_.press[x];
		out.columns[x] = bind::PerformanceLayout::Column{.param = column.param,
		                                                 .row_values = column.row_values,
		                                                 .held = press.latched,
		                                                 .held_row = press.row,
		                                                 .previous_knob_pos = press.previous_knob_pos};
		state_.saved.layout[x] = column;
		state_.saved.press[x] = press.latched ? press : ColumnPress{};
	}
	if (ports_ != nullptr && ports_->performance_layouts != nullptr) {
		(void)ports_->performance_layouts->write(out);
	}
	update_change_status();
}

void PerformanceScene::load_layout() {
	// `loadPerformanceViewLayout`: the view reset, then the layout last read or written, its latches set again.
	reset_view();
	bind::PerformanceLayout from{};
	for (size_t x = 0; x < kColumns; x++) {
		const ColumnLayout& column = state_.saved.layout[x];
		const ColumnPress& press = state_.saved.press[x];
		from.columns[x] = bind::PerformanceLayout::Column{.param = column.param,
		                                                  .row_values = column.row_values,
		                                                  .held = press.latched,
		                                                  .held_row = press.row,
		                                                  .previous_knob_pos = press.previous_knob_pos};
	}
	apply_layout(from);
	if (ports_ != nullptr && ports_->device_actions != nullptr) {
		ports_->device_actions->delete_all_logs();
	}
}

} // namespace deluge::ui::scenes::performance
