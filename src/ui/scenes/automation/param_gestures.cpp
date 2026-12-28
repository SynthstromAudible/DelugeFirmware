/// @file
/// @brief The param editor's gestures over a clip: a pad's write, a two-pad range and its line, a pad pressed in a held
///        pad's column, the gold knobs over a held pad, a range's ends or the knobs' region, the interpolation and
///        pad-selection toggles, copy, paste and delete, the lane's shift and clear, the scroll and zoom, and the audio
///        clip's two length arms.
///
/// Positions are ticks; a knob position is the display position less 64 (`ValueScale`'s units, not fixed point). The
/// lane's stored word stays in the hosts. Nothing here divides on the integer unit: a column's middle is a shift.

#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/param_address.h"
#include "ui/scenes/automation/automation_scene.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "project/song.h"
#include "project/timeline_limits.h"
#include "ui/scenes/automation/context.h"
#include "ui/scenes/automation/value_scale.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/arrangement_scroll.h"
#include "ui/scenes/bind/ports/automation_edits.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/clip_writes.h"
#include "ui/scenes/bind/ports/note_clipboard.h"
#include "ui/scenes/bind/ports/note_row_edits.h"
#include "ui/scenes/bind/ports/transport.h"
#include "ui/scenes/services/clip_controls.h"
#include "ui/scenes/services/clip_notices.h"
#include "ui/scenes/services/clipboard_notices.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/row_edit_notices.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/automation.h"
#include "ui/widgets/core/input.h"

import std.compat;

import deluge.music.core;

namespace deluge::ui::scenes::automation {

namespace {

using bind::kNodeWidth;
using shell::ButtonId;
using shell::Result;
using shell::UiContext;
using shell::UiEvent;
using widgets::core::EncoderRole;

Result handled() {
	Result r;
	r.handled = true;
	return r;
}

Result repainted() {
	Result r = handled();
	(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	return r;
}

/// @brief @p r with main's popup @p id raised.
Result& with_popup(Result& r, l10n::String id) {
	(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::Popup,
	                                            .surface = shell::SurfaceRole::Main,
	                                            .popup_string = static_cast<uint16_t>(std::to_underlying(id))});
	return r;
}

/// @brief The held press on pad (@p x, @p y); none when that pad holds none.
std::optional<services::PressSlot> slot_of(const services::NoteEditSession& session, uint8_t x, uint8_t y) {
	const auto presses = session.presses();
	for (size_t i = 0; i < presses.size(); ++i) {
		if (presses[i] && presses[i]->x == x && presses[i]->y == y) {
			return static_cast<services::PressSlot>(i);
		}
	}
	return std::nullopt;
}

/// @brief The held press in the highest slot: the pad a gold knob edits with no range selected.
std::optional<services::EditPress> last_held(const services::NoteEditSession& session) {
	std::optional<services::EditPress> out;
	for (const std::optional<services::EditPress>& press : session.presses()) {
		if (press) {
			out = press;
		}
	}
	return out;
}

} // namespace

// ---- the timeline ----

void AutomationScene::sync_timeline() {
	if (ports_ == nullptr) {
		return;
	}
	if (context_.caps().timeline == Timeline::Arrangement) {
		// The arrangement has no triplets view.
		timeline_.supports_triplets = false;
		if (ports_->arrangement != nullptr) {
			const bind::ArrangementNavigation nav = ports_->arrangement->navigation();
			timeline_.adopt(bind::ClipNavigation{.x_scroll = nav.x_scroll, .x_zoom = nav.x_zoom});
		}
		return;
	}
	timeline_.supports_triplets = true;
	if (ports_->clips == nullptr) {
		return;
	}
	if (const std::optional<bind::ClipNavigation> nav = ports_->clips->clip_navigation()) {
		timeline_.adopt(*nav);
	}
}

void AutomationScene::publish_timeline() {
	if (ports_ == nullptr) {
		return;
	}
	if (context_.caps().timeline == Timeline::Arrangement) {
		if (ports_->arrangement != nullptr && ports_->arrangement_scroll != nullptr) {
			bind::ArrangementNavigation nav = ports_->arrangement->navigation();
			nav.x_scroll = timeline_.x_scroll;
			nav.x_zoom = timeline_.x_zoom;
			ports_->arrangement_scroll->set_navigation(nav);
		}
		return;
	}
	if (ports_->clip_writes != nullptr) {
		ports_->clip_writes->set_clip_navigation(timeline_.x_scroll, timeline_.x_zoom);
	}
}

bind::TimelineLimits AutomationScene::timeline_limits() const {
	if (context_.caps().timeline == Timeline::Arrangement) {
		const bind::ArrangementRows* rows = ports_ != nullptr ? ports_->arrangement : nullptr;
		return rows != nullptr ? bind::TimelineLimits{.max_length = static_cast<uint32_t>(rows->length()),
		                                              .max_zoom = rows->max_zoom(),
		                                              .loop_length = static_cast<uint32_t>(rows->length())}
		                       : bind::TimelineLimits{};
	}
	return facts() != nullptr ? facts()->timeline_limits(context_.clip) : bind::TimelineLimits{};
}

int32_t AutomationScene::column_width(uint8_t x, int32_t length) const {
	return std::min(length, timeline_.pos_from_square(x + 1)) - timeline_.pos_from_square(x);
}

int32_t AutomationScene::column_middle(uint8_t x, int32_t length) const {
	return bind::column_middle(timeline_.pos_from_square(x), column_width(x, length));
}

int32_t AutomationScene::range_end(const Range& range, int32_t length) const {
	return std::min(length, timeline_.pos_from_square(range.second.x + 1)) - kNodeWidth;
}

void AutomationScene::point_knobs_at_range(const project::ParamAddress& address, const bind::LaneFacts& lane,
                                           const Range& range, uint8_t x) {
	const bind::AutomationFacts* f = facts();
	const int32_t length = lane.effective_length;
	if (ports_ == nullptr || ports_->automation_selection == nullptr || f == nullptr || length <= 0
	    || timeline_.pos_from_square(range.second.x) > length) {
		return;
	}
	// The knob indicators on the range's two ends, the left indicator on its first node, the right on its last.
	const int32_t first = timeline_.pos_from_square(range.first.x);
	const int32_t last = range_end(range, length);
	const std::optional<int32_t> left = f->knob_at(address, first);
	const std::optional<int32_t> right = f->knob_at(address, last);
	if (left && right) {
		show_indicators(address, *left, *right, false);
	}
	// The knobs' region stays with the playhead while the song plays, outside pad selection.
	const bool clocks = ports_->transport != nullptr && ports_->transport->clocks_active();
	if (clocks && !pad_selection_mode_) {
		return;
	}
	ports_->automation_selection->point_knobs(address, x == range.first.x ? first : last);
}

void AutomationScene::point_knobs_at(const project::ParamAddress& address, int32_t pos) {
	const bind::AutomationFacts* f = facts();
	if (ports_ == nullptr || ports_->automation_selection == nullptr || f == nullptr) {
		return;
	}
	ports_->automation_selection->point_knobs(address, pos);
	if (const std::optional<int32_t> knob = f->knob_at(address, pos)) {
		show_indicators(address, *knob, *knob, false);
	}
}

void AutomationScene::show_knobs(const project::ParamAddress& address, int32_t knob, bool unless_played) {
	show_indicators(address, knob, knob, unless_played);
}

void AutomationScene::show_indicators(const project::ParamAddress& address, int32_t left, int32_t right,
                                      bool unless_played) {
	if (ports_ == nullptr || ports_->automation_selection == nullptr) {
		return;
	}
	if (const std::optional<bind::KnobIndicators> indicators =
	        ports_->automation_selection->knob_indicators(address, left, right, unless_played)) {
		pending_indicators_ = indicators;
	}
}

void AutomationScene::keep_press_screen(const project::ParamAddress& address, int32_t knob) {
	const bind::AutomationFacts* f = facts();
	const bool clocks = ports_ != nullptr && ports_->transport != nullptr && ports_->transport->clocks_active();
	if (f == nullptr || !clocks) {
		// Stopped, the knobs' region moved to the press: the lane's own value there is the press's.
		press_screen_.reset();
		return;
	}
	press_screen_ = PressScreen{.address = address, .knob = knob, .playing_knob = f->shown_knob(address)};
}

void AutomationScene::show_lane_knobs(bool pad_selected) {
	const ParamEditor* editor = param_editor();
	const bind::AutomationFacts* f = facts();
	const services::NoteEditSession* s = session();
	const bool held = ending_hold_ || (s != nullptr && s->count() != 0);
	if (editor == nullptr || f == nullptr || ((pad_selection_mode_ || held) && !pad_selected)) {
		return;
	}
	// A range in pad selection shows each end on its own knob indicator (#5459's displaySelectedAutomation)
	if (const Range* range = std::get_if<Range>(&editor->selection); range != nullptr && pad_selection_mode_) {
		const std::optional<bind::LaneFacts> lane = f->lane(editor->address, window());
		if (lane && lane->effective_length > 0 && column_in_lane(range->second.x, *lane) && ports_ != nullptr
		    && ports_->automation_selection != nullptr) {
			const std::optional<int32_t> left = f->knob_at(editor->address, timeline_.pos_from_square(range->first.x));
			const std::optional<int32_t> right = f->knob_at(editor->address, range_end(*range, lane->effective_length));
			if (left && right) {
				show_indicators(editor->address, *left, *right, false);
				return;
			}
		}
	}
	if (const std::optional<int32_t> knob = displayed_knob(editor->address)) {
		show_knobs(editor->address, *knob, false);
	}
}

bool AutomationScene::column_in_lane(uint8_t x, const bind::LaneFacts& lane) const {
	return timeline_.pos_from_square(x) < lane.effective_length;
}

std::optional<int32_t> AutomationScene::displayed_knob(const project::ParamAddress& address) const {
	const bind::AutomationFacts* f = facts();
	if (f == nullptr) {
		return std::nullopt;
	}
	const services::NoteEditSession* s = session();
	const ParamEditor* editor = param_editor();
	const bool held = ending_hold_ || (s != nullptr && s->count() != 0);
	const bool selected =
	    pad_selection_mode_ && editor != nullptr && !std::holds_alternative<std::monostate>(editor->selection);
	// #5425's getValueToShow: at a held or selected position its automation there; at none, the value playing while
	// the lane's clip plays its automation, else the clip value a turn edits (7b9b75b53)
	if (!held && !selected) {
		return f->followed_knob(address);
	}
	// A press held while the song is stopped shows the lane at its column's middle, as `main` draws a pad's value from
	// its square: the grab that moves the knobs to the press does not move a lane's value now where no player plays
	// it (a cable's on the host).
	const bool clocks = ports_ != nullptr && ports_->transport != nullptr && ports_->transport->clocks_active();
	const std::optional<services::EditPress> press = s != nullptr && held ? last_held(*s) : std::nullopt;
	if (press && !clocks && !pad_selection_mode_ && editor != nullptr
	    && std::holds_alternative<std::monostate>(editor->selection)) {
		if (const std::optional<bind::LaneFacts> lane = f->lane(address, window());
		    lane && column_in_lane(press->x, *lane)) {
			return f->knob_at(address, column_middle(press->x, lane->effective_length));
		}
	}
	return f->shown_knob(address);
}

// ---- the screen ----

bind::ValueText AutomationScene::shown_value(const project::ParamAddress& address) const {
	const bind::AutomationFacts* f = facts();
	if (f == nullptr) {
		return {};
	}
	const ParamEditor* editor = param_editor();
	if (const Range* range = editor != nullptr ? std::get_if<Range>(&editor->selection) : nullptr) {
		const std::optional<bind::LaneFacts> lane = f->lane(address, window());
		// A pad held between a selected range's ends shows its own value, the range kept (#5459's
		// ALongPressInPadSelectionModeSelectsTwoPads).
		const services::NoteEditSession* s = session();
		const std::optional<services::EditPress> press = s != nullptr ? last_held(*s) : std::nullopt;
		if (pad_selection_mode_ && press && press->x > range->first.x && press->x < range->second.x && lane
		    && column_in_lane(press->x, *lane)) {
			if (const std::optional<int32_t> knob =
			        f->knob_at(address, column_middle(press->x, lane->effective_length))) {
				return f->value_text(address, *knob, std::nullopt);
			}
		}
		if (lane && lane->effective_length > 0 && timeline_.pos_from_square(range->second.x) < lane->effective_length) {
			const std::optional<int32_t> left = f->knob_at(address, timeline_.pos_from_square(range->first.x));
			const std::optional<int32_t> right = f->knob_at(address, range_end(*range, lane->effective_length));
			if (left && right) {
				return f->value_text(address, *left, *right);
			}
		}
	}
	if (const std::optional<int32_t> knob = displayed_knob(address)) {
		return f->value_text(address, *knob, std::nullopt);
	}
	return {};
}

void AutomationScene::show_zoom_level() const {
	if (model_ != nullptr) {
		timeline::show_zoom_level(timeline_.x_zoom, model_->playing_input_tick_magnitude());
	}
}

void AutomationScene::show_bars_and_beats(uint32_t ticks, bool count_from_one) const {
	if (model_ != nullptr) {
		timeline::show_bars_and_beats(ticks, count_from_one, model_->playing_input_tick_magnitude());
	}
}

// ---- the pads ----

std::optional<Result> AutomationScene::toggle_shortcut(uint8_t x, uint8_t y) {
	if (mode() == Mode::Note) {
		return std::nullopt;
	}
	if (x == kInterpolationX && y == kInterpolationY) {
		interpolation_ = !interpolation_;
		// `main`'s `blinkInterpolationShortcut` as it turns on: a flash at once, its timer set again.
		if (interpolation_) {
			interpolation_flash_ms_.reset();
			interpolation_blink_off_ = false;
		}
		Result r = repainted();
		return with_popup(r, interpolation_ ? l10n::String::STRING_FOR_INTERPOLATION_ENABLED
		                                    : l10n::String::STRING_FOR_INTERPOLATION_DISABLED);
	}
	ParamEditor* editor = param_editor();
	if (editor == nullptr || x != kPadSelectionX || y != kPadSelectionY) {
		return std::nullopt;
	}
	Result r = repainted();
	if (pad_selection_mode_) {
		pad_selection_mode_ = false;
		editor->selection = std::monostate{};
		editor->middle_y.reset();
		show_lane_knobs(true);
		return with_popup(r, l10n::String::STRING_FOR_PAD_SELECTION_OFF);
	}
	pad_selection_mode_ = true;
	// `main`'s `blinkPadSelectionShortcut`: a flash at once, its timer set again.
	pad_selection_flash_ms_.reset();
	editor->selection = Column{};
	// The first column selected, the knobs on its middle.
	const bind::AutomationFacts* f = facts();
	if (const std::optional<bind::LaneFacts> lane = f != nullptr ? f->lane(editor->address, window()) : std::nullopt;
	    lane) {
		point_knobs_at(editor->address, column_middle(0, lane->effective_length));
	}
	return with_popup(r, l10n::String::STRING_FOR_PAD_SELECTION_ON);
}

Result AutomationScene::editor_pad(const UiEvent& event, const UiContext& ctx) {
	ParamEditor* editor = param_editor();
	services::NoteEditSession* session = ports_ != nullptr ? ports_->note_session : nullptr;
	const bind::AutomationFacts* f = facts();
	if (editor == nullptr || session == nullptr || f == nullptr) {
		return handled();
	}
	const uint8_t x = event.x;
	const uint8_t y = event.y;
	bind::AutomationEdits* edits = ports_->automation_edits;
	const project::ParamAddress address = editor->address;
	std::optional<bind::LaneFacts> lane = f->lane(address, window());
	// A pad makes the shortcut's cable only where it writes, in its write's own step: a press, a selection or a
	// release makes no route (#5425's createParamForWrite)

	// A pad past the lane's end has no step: its press is ignored, so neither holds nor selects, and its release with
	// it (#5459), unless the press was taken before the clip was shortened
	if (lane && !column_in_lane(x, *lane) && (event.velocity != 0 || !slot_of(*session, x, y))) {
		return handled();
	}

	if (event.velocity == 0) {
		editor->middle_y.reset();
		if (const std::optional<services::PressSlot> slot = slot_of(*session, x, y)) {
			(void)session->release(*slot);
			if (session->count() == 0) {
				end_editor_hold();
			}
		}
		if (session->count() != 0) {
			return repainted();
		}
		const Range* range = std::get_if<Range>(&editor->selection);
		const bool tap = ctx.now_ms - session->last_press_ms().value_or(0) < timeline::kShortPressMs;
		if (pad_selection_mode_ && range != nullptr && (range->from_hold || !tap) && lane) {
			// The range kept: the knobs on the end let go, as its screen points them.
			point_knobs_at_range(address, *lane, *range, x);
		}
		if (!pad_selection_mode_ && range != nullptr) {
			// Out of pad selection, a range lasts while its hold does.
			editor->selection = std::monostate{};
		}
		else if (pad_selection_mode_ && range != nullptr && !range->from_hold && tap) {
			// A tap in pad selection selects its own column in place of the range, shown from its middle as a column
			// selected alone is (#5459)
			editor->selection = Column{.x = x, .y = y};
			if (lane) {
				point_knobs_at(address, column_middle(x, lane->effective_length));
			}
		}
		// The hold over with the song stopped: the knob indicators back on the knobs' value, as `main` shows it again.
		const bool clocks = ports_->transport != nullptr && ports_->transport->clocks_active();
		if (!pad_selection_mode_ && !clocks) {
			show_lane_knobs(false);
		}
		return repainted();
	}

	// A press: none while the zoom is held, nor on a triplets column that holds no time. An owner with no such lane
	// (a kit's MIDI or gate drum) still holds the press, writing nothing.
	if (x_holding_ || !timeline_.square_defined(x)) {
		return handled();
	}
	const int32_t length = lane ? lane->effective_length : 0;
	const services::EditPress press{.x = x, .y = y, .pressed_ms = ctx.now_ms};
	std::optional<uint8_t> held_y = editor->middle_y;
	if (session->count() == 1) {
		const std::optional<services::EditPress> first = last_held(*session);
		if (first && first->x != x) {
			// A second pad in another column: the range between the two, left to right.
			(void)session->press(press);
			const Column a{.x = first->x, .y = first->y};
			const Column b{.x = x, .y = y};
			const Range range = first->x < x ? Range{.first = a, .second = b} : Range{.first = b, .second = a};
			editor->selection = range;
			if (!pad_selection_mode_ && lane) {
				(void)fill_range(address, *lane, range, false);
			}
			// The knobs on the end just pressed, as the range's screen points them.
			if (const std::optional<bind::LaneFacts> now = f->lane(address, window())) {
				point_knobs_at_range(address, *now, range, x);
			}
			return repainted();
		}
		if (first) {
			// A second pad in the held pad's column: the middle of the two rows.
			held_y = first->y;
			editor->middle_y = first->y;
		}
	}
	if (!session->press(press)) {
		return handled();
	}
	if (Range* range = std::get_if<Range>(&editor->selection)) {
		range->from_hold = false;
	}
	if (pad_selection_mode_) {
		// The column selected: the knobs on its value, a range's ends on their own nodes.
		const Range* range = std::get_if<Range>(&editor->selection);
		int32_t pos = column_middle(x, length);
		if (range != nullptr && range->first.x == x) {
			pos = timeline_.pos_from_square(x);
		}
		else if (range != nullptr && range->second.x == x) {
			pos = range_end(*range, length);
		}
		// The clip auditioned at the column, the lane held or not (#5425's updateAutomationModPosition)
		point_knobs_at(address, pos);
		if (range == nullptr) {
			editor->selection = Column{.x = x, .y = y};
		}
		return repainted();
	}
	const int32_t start = timeline_.pos_from_square(x);
	if (lane && start < length && edits != nullptr) {
		const int32_t knob = press_knob(lane->shape, {.y = y, .held_y = held_y}, lane->midi_range);
		const int32_t width = std::holds_alternative<Range>(editor->selection) ? kNodeWidth : column_width(x, length);
		// The pad's own square steps; the nodes pinned beside it keep the lane's joins.
		edits->write_region(address, {.pos = start, .length = width}, knob, Interpolation::step());
		if (!std::holds_alternative<Range>(editor->selection)) {
			show_knobs(address, knob, false);
			keep_press_screen(address, knob);
		}
	}
	return repainted();
}

bool AutomationScene::fill_range(const project::ParamAddress& address, const bind::LaneFacts& lane, const Range& range,
                                 bool from_lane) {
	bind::AutomationEdits* edits = ports_ != nullptr ? ports_->automation_edits : nullptr;
	const bind::AutomationFacts* f = facts();
	const int32_t length = lane.effective_length;
	const int32_t first_pos = timeline_.pos_from_square(range.first.x);
	const int32_t second_pos = timeline_.pos_from_square(range.second.x);
	if (edits == nullptr || f == nullptr || length <= 0 || second_pos >= length) {
		return false;
	}
	int32_t from = 0;
	int32_t to = 0;
	if (from_lane) {
		from = f->knob_at(address, first_pos).value_or(0);
		to = f->knob_at(address, range_end(range, length)).value_or(0);
	}
	else {
		from = press_knob(lane.shape, {.y = range.first.y}, lane.midi_range);
		to = press_knob(lane.shape, {.y = range.second.y}, lane.midi_range);
	}
	edits->fill_linear(address, {.pos = first_pos, .knob = from}, {.pos = second_pos, .knob = to}, window(),
	                   Interpolation::from_toggle(interpolation_));
	return true;
}

// ---- the gold knobs ----

Result AutomationScene::editor_knob(EncoderRole encoder, int8_t offset, const UiContext& ctx) {
	ParamEditor* editor = param_editor();
	const bind::AutomationFacts* f = facts();
	bind::AutomationEdits* edits = ports_ != nullptr ? ports_->automation_edits : nullptr;
	const services::NoteEditSession* s = session();
	if (editor == nullptr || f == nullptr || edits == nullptr || offset == 0) {
		return handled();
	}
	const project::ParamAddress address = editor->address;
	const std::optional<bind::LaneFacts> lane = f->lane(address, window());
	if (!lane) {
		return handled();
	}
	const bool held = s != nullptr && s->count() != 0;
	if (!held && !pad_selection_mode_) {
		// No pad held: as a gold knob turns it, from the value it edits (#5425). A turn past the range's end writes
		// nothing, keeping what lies past it.
		if (const std::optional<int32_t> knob = f->control_knob(address)) {
			const int32_t turned = turned_knob(lane->shape, lane->knob_max, lane->shows_middle, *knob, offset);
			if (turned == *knob) {
				return handled();
			}
			edits->write_at_knobs(address, turned);
			show_knobs(address, turned, true);
		}
		return repainted();
	}
	if (!pad_selection_mode_ && !s->held_long_enough(ctx.now_ms)) {
		return repainted();
	}
	// The selected column: a range's end by the knob turned, pad selection's column, else the pad held last.
	const Range* range = std::get_if<Range>(&editor->selection);
	const bool upper = encoder == EncoderRole::GoldUpper;
	uint8_t x = 0;
	if (range != nullptr) {
		x = upper ? range->second.x : range->first.x;
	}
	else if (pad_selection_mode_) {
		const Column* column = std::get_if<Column>(&editor->selection);
		x = column != nullptr ? column->x : 0;
	}
	else if (const std::optional<services::EditPress> last = last_held(*s)) {
		x = last->x;
	}
	const int32_t length = lane->effective_length;
	// A column past the clip's end has no step of its own, a range's end there included once the clip no longer
	// reaches it: the clip's last step, which its end is clamped to, is not its (#5425, #5459)
	if (timeline_.pos_from_square(x) >= length) {
		return repainted();
	}
	const int32_t start = range != nullptr && upper ? range_end(*range, length) : timeline_.pos_from_square(x);
	if (start >= length) {
		return repainted();
	}
	const int32_t knob =
	    turned_knob(lane->shape, lane->knob_max, lane->shows_middle, f->knob_at(address, start).value_or(0), offset);
	edits->write_region(address, {.pos = start, .length = range != nullptr ? kNodeWidth : column_width(x, length)},
	                    knob, Interpolation::step());
	if (range == nullptr) {
		show_knobs(address, knob, false);
		keep_press_screen(address, knob);
	}
	if (range != nullptr) {
		// The line between the range's ends again, from their new values.
		if (const std::optional<bind::LaneFacts> now = f->lane(address, window())) {
			(void)fill_range(address, *now, *range, true);
			point_knobs_at_range(address, *now, *range, x);
		}
	}
	return repainted();
}

Result AutomationScene::knob_push(bool on, const UiContext& ctx) {
	const ParamEditor* editor = param_editor();
	bind::AutomationEdits* edits = ports_ != nullptr ? ports_->automation_edits : nullptr;
	if (!on) {
		// A release ends a stutter or a CC assignment the knobs began before the param was selected.
		return Result::unhandled();
	}
	if (editor == nullptr || edits == nullptr) {
		return handled();
	}
	const bool learn = ctx.held.has(ButtonId::Learn);
	if (learn && !ctx.shift) {
		services::show_copy(edits->copy(editor->address, window()), services::ClipboardWhat::Automation);
	}
	else if (learn) {
		services::show_paste(edits->paste(editor->address, window()), services::ClipboardWhat::Automation);
	}
	else if (ctx.shift) {
		services::show_lane_cleared(edits->clear(editor->address));
	}
	return repainted();
}

Result AutomationScene::learn_knob_push(uint8_t which, bool on, const UiContext& ctx) {
	if (!on || !ctx.held.has(ButtonId::Learn) || ports_ == nullptr || ports_->note_clipboard == nullptr) {
		return Result::unhandled();
	}
	// The window the grid shows, on the clip's timeline or the arrangement's.
	const bind::ClipWindow shown{.clip = context_.clip.value_or(project::ClipAddress{}),
	                             .start = timeline_.pos_from_square(0),
	                             .end =
	                                 timeline_.pos_from_square(static_cast<int32_t>(views::grid::kAutomationColumns))};
	if (ctx.shift) {
		services::show_paste(ports_->note_clipboard->paste_automation(shown, which),
		                     services::ClipboardWhat::Automation);
	}
	else {
		services::show_copy(ports_->note_clipboard->copy_automation(shown, which), services::ClipboardWhat::Automation);
	}
	return handled();
}

// ---- the horizontal encoder ----

Result AutomationScene::x_enc_button(bool on, const UiContext& ctx) {
	const bool held_x = x_holding_;
	if (!on) {
		x_holding_ = false;
		if (held_x) {
			base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
		}
		return handled();
	}
	const services::NoteEditSession* s = session();
	const bool pressed = s != nullptr && s->count() != 0;
	const bool idle_now = idle() && !held_x;
	if (ctx.held.has(ButtonId::Learn)) {
		// LEARN copies the lane; with SHIFT it pastes.
		if (const ParamEditor* editor = param_editor(); editor != nullptr && ports_->automation_edits != nullptr) {
			if (ctx.shift) {
				services::show_paste(ports_->automation_edits->paste(editor->address, window()),
				                     services::ClipboardWhat::Automation);
			}
			else {
				services::show_copy(ports_->automation_edits->copy(editor->address, window()),
				                    services::ClipboardWhat::Automation);
			}
		}
		return repainted();
	}
	if (context_.caps().length_arms) {
		if (ctx.held.has(ButtonId::YEnc) && idle_now) {
			return audio_length_to_sample();
		}
		if (ctx.shift) {
			return handled();
		}
	}
	else if (context_.kind == ContextKind::InstrumentClip && ctx.shift && mode() != Mode::Overview
	         && !(pressed && !s->auditioning() && !held_x)) {
		// SHIFT: the clip zoomed out to its whole length, or once there, doubled.
		if (idle_now && context_.clip) {
			if (timeline_.zoom_to_max(timeline_limits().max_zoom)) {
				publish_timeline();
				show_zoom_level();
			}
			else if (ports_->clip_commands != nullptr) {
				services::show_double(ports_->clip_commands->double_length(*context_.clip));
			}
		}
		hold_x();
		return repainted();
	}
	// SAVE or LOAD held: the push ends the hold and opens the clip's pattern browser, as the instrument clip screen's
	// does. The hold is the global controls' under this view, the host's under a legacy one.
	if (bind::ClipScreen* screen = ports_ != nullptr ? ports_->clip_screen : nullptr;
	    context_.kind == ContextKind::InstrumentClip && screen != nullptr) {
		const bind::SaveLoadHold hold = save_load_hold();
		if (hold != bind::SaveLoadHold::None) {
			end_save_load_hold();
			services::open_pattern_browser(*screen, hold, ctx,
			                               context_.owner.source == bind::ParamSource::KitAffectEntire);
			return repainted();
		}
	}
	// The zoom held: its level shown while nothing else is held.
	if (idle_now) {
		show_zoom_level();
	}
	hold_x();
	return handled();
}

bind::SaveLoadHold AutomationScene::save_load_hold() const {
	if (const bind::ClipScreen* screen = ports_ != nullptr ? ports_->clip_screen : nullptr; screen != nullptr) {
		if (const bind::SaveLoadHold host = screen->hold(); host != bind::SaveLoadHold::None) {
			return host;
		}
	}
	if (controls_ == nullptr) {
		return bind::SaveLoadHold::None;
	}
	if (controls_->holding_save()) {
		return bind::SaveLoadHold::Save;
	}
	return controls_->holding_load() ? bind::SaveLoadHold::Load : bind::SaveLoadHold::None;
}

void AutomationScene::end_save_load_hold() {
	if (bind::ClipScreen* screen = ports_ != nullptr ? ports_->clip_screen : nullptr;
	    screen != nullptr && screen->hold() != bind::SaveLoadHold::None) {
		screen->end_hold();
	}
	if (controls_ != nullptr) {
		controls_->end_load_save_hold();
	}
}

void AutomationScene::hold_x() {
	x_holding_ = true;
}

Result AutomationScene::clear_button(bool on) {
	bind::AutomationEdits* edits = ports_ != nullptr ? ports_->automation_edits : nullptr;
	if (!on || edits == nullptr) {
		return handled();
	}
	if (mode() == Mode::Overview) {
		services::show_lanes_cleared(edits->clear_all(context_.owner));
	}
	else if (const ParamEditor* editor = param_editor()) {
		services::show_lane_cleared(edits->clear(editor->address));
	}
	else if (const std::optional<services::SelectedRow> selected = selected_row();
	         selected && ports_->velocity_edits != nullptr) {
		// The note editor's row, if it has one.
		if (const auto* row = std::get_if<project::NoteRowAddress>(&selected->row)) {
			if (ports_->velocity_edits->clear_row(*row)) {
				services::show_clip_cleared(bind::ClearedWhat::Notes);
			}
		}
	}
	return repainted();
}

Result AutomationScene::editor_horizontal(int8_t offset, const UiContext& ctx) {
	if (param_editor() == nullptr) {
		return handled();
	}
	const int32_t scroll = timeline_.x_scroll;
	const uint32_t zoom = timeline_.x_zoom;
	Result r = editor_horizontal_turn(offset, ctx);
	keep_selection_after_turn(scroll != timeline_.x_scroll || zoom != timeline_.x_zoom);
	return r;
}

void AutomationScene::keep_selection_after_turn(bool moved_steps) {
	ParamEditor* editor = param_editor();
	const bind::AutomationFacts* f = facts();
	if (editor == nullptr || f == nullptr) {
		return;
	}
	const std::optional<bind::LaneFacts> lane = f->lane(editor->address, window());
	if (const Range* range = std::get_if<Range>(&editor->selection)) {
		if (moved_steps || !lane || !column_in_lane(range->second.x, *lane)) {
			editor->selection = pad_selection_mode_ ? PadSelection{range->first} : PadSelection{std::monostate{}};
		}
	}
	if (auto* column = std::get_if<Column>(&editor->selection);
	    column != nullptr && lane && !column_in_lane(column->x, *lane)) {
		column->x = 0;
	}
	const services::NoteEditSession* s = session();
	if (s == nullptr || s->count() == 0) {
		show_selection();
	}
}

void AutomationScene::show_selection() {
	const ParamEditor* editor = param_editor();
	const bind::AutomationFacts* f = facts();
	if (editor == nullptr || f == nullptr || !pad_selection_mode_) {
		return;
	}
	const std::optional<bind::LaneFacts> lane = f->lane(editor->address, window());
	if (!lane) {
		return;
	}
	if (const Range* range = std::get_if<Range>(&editor->selection)) {
		point_knobs_at_range(editor->address, *lane, *range, range->first.x);
	}
	else if (const Column* column = std::get_if<Column>(&editor->selection)) {
		point_knobs_at(editor->address, column_middle(column->x, lane->effective_length));
	}
}

Result AutomationScene::editor_horizontal_turn(int8_t offset, const UiContext& ctx) {
	ParamEditor* editor = param_editor();
	const services::NoteEditSession* s = session();
	const bool pressed = s != nullptr && s->count() != 0;
	const bool no_mode = !pressed && !x_holding_ && (s == nullptr || !s->auditioning());
	Result r = repainted();
	if ((no_mode && ctx.held.has(ButtonId::YEnc)) || (x_holding_ && !pressed && ctx.held.has(ButtonId::Clip))) {
		// The lane shifted by whole columns.
		const int32_t square = timeline_.pos_from_square(1) - timeline_.pos_from_square(0);
		if (ports_->automation_edits != nullptr) {
			ports_->automation_edits->shift(editor->address, offset * square);
		}
		return with_popup(r, offset < 0 ? l10n::String::STRING_FOR_SHIFT_LEFT : l10n::String::STRING_FOR_SHIFT_RIGHT);
	}
	if (context_.caps().length_arms && no_mode && ctx.held.has(ButtonId::XEnc) && ctx.shift) {
		return clip_length_turn(offset, bind::ResizeKind::NO_STRETCH);
	}
	// A row auditioned with no pad held: the row's length, as the clip view's turn under an audition.
	if (!pressed && !x_holding_ && s != nullptr && s->auditioning() && ports_->note_row_edits != nullptr) {
		if (const std::optional<services::SelectedRow> selected = selected_row()) {
			services::show_row_steps(ports_->note_row_edits->change_length(selected->row, offset, ctx.now_ms));
		}
		return r;
	}
	return timeline_horizontal(offset, ctx);
}

Result AutomationScene::timeline_horizontal(int8_t offset, const UiContext& ctx) {
	const services::NoteEditSession* s = session();
	const bool pressed = s != nullptr && s->count() != 0;
	const bool no_mode = !pressed && !x_holding_ && (s == nullptr || !s->auditioning());
	Result r = repainted();
	const bind::TimelineLimits limits = timeline_limits();
	if (x_holding_) {
		if (!pressed && timeline_.zoom(offset, limits.max_zoom, ctx.now_ms) == timeline::ZoomOutcome::Zoomed) {
			publish_timeline();
			show_zoom_level();
		}
		return r;
	}
	if (no_mode && ctx.shift && !ctx.held.has(ButtonId::YEnc) && context_.caps().timeline == Timeline::Clip) {
		// SHIFT: the clip's length, a square at a time, as the clip views' turn; an audio clip's sample stretches.
		return clip_length_turn(offset, bind::ResizeKind::STRETCH);
	}
	if (no_mode && !ctx.shift) {
		if (timeline_.scroll(offset, limits.max_length)) {
			publish_timeline();
		}
		show_bars_and_beats(static_cast<uint32_t>(timeline_.x_scroll), true);
	}
	return r;
}

// ---- the audio clip's length ----

Result AutomationScene::audio_length_to_sample() {
	bind::ClipWrites* writes = ports_ != nullptr ? ports_->clip_writes : nullptr;
	const bind::AutomationFacts* f = facts();
	Result r = repainted();
	if (!context_.clip || writes == nullptr || f == nullptr) {
		return r;
	}
	const auto length_now = [&] {
		const bind::TimelineLimits limits = f->timeline_limits(context_.clip);
		return static_cast<int32_t>(limits.max_length);
	};
	const int32_t old_length = length_now();
	if (!writes->resize_audio_clip(*context_.clip, bind::ResizeKind::TO_SAMPLE_LENGTH, 0, old_length)) {
		return with_popup(r, l10n::String::STRING_FOR_NO_SAMPLE);
	}
	const int32_t new_length = length_now();
	if (new_length != old_length) {
		sync_timeline();
		if (new_length < old_length && new_length > 0 && !timeline_.scroll_left_if_too_far_right(new_length)) {
			(void)timeline_.zoom_to_max(f->timeline_limits(context_.clip).max_zoom, true);
		}
		publish_timeline();
		show_bars_and_beats(static_cast<uint32_t>(new_length), false);
		writes->set_undo_scroll_after(*context_.clip, timeline_.x_scroll);
	}
	return with_popup(r, l10n::String::STRING_FOR_CLIP_LENGTH_ADJUSTED);
}

void AutomationScene::set_audio_length_to_sample() {
	const Result r = audio_length_to_sample();
	for (const shell::Action& action : r.actions) {
		if (action.kind == shell::Action::Kind::Popup) {
			base::notify::notice_string(action.popup_string);
		}
	}
}

Result AutomationScene::clip_length_turn(int32_t offset, bind::ResizeKind audio_kind) {
	bind::ClipWrites* writes = ports_ != nullptr ? ports_->clip_writes : nullptr;
	const bind::AutomationFacts* f = facts();
	Result r = repainted();
	if (!context_.clip || writes == nullptr || f == nullptr) {
		return r;
	}
	// A take recording without the clock (or into the arrangement) holds the length where it is.
	const bind::Transport* transport = ports_->transport;
	if (ports_->clips != nullptr && ports_->clips->clip_recording_linearly(*context_.clip)
	    && (transport == nullptr || !transport->clocks_active() || transport->arrangement_mode())) {
		return with_popup(r, l10n::String::STRING_FOR_CANT_EDIT_LENGTH);
	}
	const auto old_length = static_cast<int32_t>(f->timeline_limits(context_.clip).loop_length);
	if (timeline_.scroll_right_to_end_of_length_if_necessary(old_length)) {
		publish_timeline();
		return r;
	}
	bool right_on_square = false;
	const int32_t end_square = timeline_.square_from_pos(old_length, &right_on_square);
	int32_t new_length = 0;
	if (offset > 0) {
		new_length = timeline_.pos_from_square(end_square) + timeline_.length_extend_amount(end_square);
		if (new_length > project::kMaxSequenceLength) {
			return r;
		}
	}
	else {
		new_length = right_on_square ? old_length - timeline_.length_chop_amount(end_square)
		                             : timeline_.pos_from_square(end_square);
		if (new_length <= 0) {
			return r;
		}
	}
	if (context_.kind == ContextKind::AudioClip) {
		(void)writes->resize_audio_clip(*context_.clip, audio_kind, new_length, old_length);
	}
	else {
		(void)writes->resize_clip(*context_.clip, new_length);
	}
	if (offset > 0) {
		(void)timeline_.scroll_right_to_end_of_length_if_necessary(new_length);
	}
	else if (!timeline_.scroll_left_if_too_far_right(new_length)) {
		(void)timeline_.zoom_to_max(f->timeline_limits(context_.clip).max_zoom, true);
	}
	publish_timeline();
	show_bars_and_beats(static_cast<uint32_t>(new_length), false);
	writes->set_undo_scroll_after(*context_.clip, timeline_.x_scroll);
	return r;
}

} // namespace deluge::ui::scenes::automation
