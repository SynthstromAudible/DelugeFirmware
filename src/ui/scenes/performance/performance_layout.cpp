/// @file
/// @brief `PerformanceScene`'s layout file: read once a visit asks for it, applied as `PerformanceView` applied its
///        defaults, saved on SAVE + KEYBOARD and reloaded on LOAD + KEYBOARD.

#include "host/chains/params.h"
#include "ui/scenes/bind/ports/performance_layouts.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/performance/performance_state.h"
import std.compat;

namespace deluge::ui::scenes::performance {

namespace {

/// Every row of a column, as a layout the scene hands over gives them all.
constexpr std::array<bool, kRows> all_rows_read() {
	std::array<bool, kRows> rows{};
	rows.fill(true);
	return rows;
}

} // namespace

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
		// Legacy laid the defaults out after its focus put the knobs on the song (`focusRegained`'s read): the
		// stutter's quantizing reads true only then, which `open`, before the focus, may not have seen.
		quantize_stutter_rows();
		return;
	case bind::LayoutRead::Ready:
		layout_pending_ = false;
		// `focusRegained`'s read: its writes are no gesture's, folded into the newest step
		if (ports_->performance != nullptr) {
			ports_->performance->fold_writes(true);
		}
		apply_layout(read);
		if (ports_->performance != nullptr) {
			ports_->performance->fold_writes(false);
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
		// A row the file does not give keeps the value it had, as legacy's reader left `defaultFXValues` alone.
		for (size_t y = 0; y < kRows; y++) {
			column.row_values[y] = c.rows_read[y] ? c.row_values[y] : state_.layout[x].row_values[y];
		}
		if (column.param && ports_ != nullptr && ports_->performance != nullptr
		    && ports_->performance->quantized_stutter(*column.param)) {
			column.row_values = kQuantizedStutterRowValues;
		}
		state_.layout[x] = column;
		state_.undone[x].reset();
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
	}
	// The card's copy is what was written: a refused write leaves the changes to save, as legacy's did.
	if (ports_ == nullptr || ports_->performance_layouts == nullptr || !ports_->performance_layouts->write(out)) {
		return;
	}
	for (size_t x = 0; x < kColumns; x++) {
		state_.saved.layout[x] = state_.layout[x];
		state_.saved.press[x] = state_.press[x].latched ? state_.press[x] : ColumnPress{};
	}
	update_change_status();
}

void PerformanceScene::load_layout() {
	// `loadPerformanceViewLayout`: the view reset, then the layout last read or written, its latches set again, in one
	// step of their own
	if (ports_ != nullptr && ports_->performance != nullptr) {
		ports_->performance->close_step();
	}
	reset_view();
	bind::PerformanceLayout from{};
	for (size_t x = 0; x < kColumns; x++) {
		const ColumnLayout& column = state_.saved.layout[x];
		const ColumnPress& press = state_.saved.press[x];
		// The saved copy holds every row, so every row is put back, edited or not.
		from.columns[x] = bind::PerformanceLayout::Column{.param = column.param,
		                                                  .row_values = column.row_values,
		                                                  .rows_read = all_rows_read(),
		                                                  .held = press.latched,
		                                                  .held_row = press.row,
		                                                  .previous_knob_pos = press.previous_knob_pos};
	}
	apply_layout(from);
	if (ports_ != nullptr && ports_->performance != nullptr) {
		ports_->performance->close_step();
	}
}

} // namespace deluge::ui::scenes::performance
