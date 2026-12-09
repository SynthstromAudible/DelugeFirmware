/// @file
/// @brief What the automation view's pads show, as the plain structs `views::grid::automation` draws: the overview's
///        marks, the param editor's columns, and the context's sidebar.

#include "ui/scenes/automation/automation_scene.h"

#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/views/grid/blink.h"
#include "ui/widgets/grid/param_shortcut_overview.h"
#include "ui/widgets/grid/shortcut_blink.h"

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace deluge::ui::scenes::automation {

namespace {

using bind::ParamSource;

/// @brief The blink frequency legacy's `blinkShortcuts` sets a param's shortcut up with: the pad flashes on a cycle
///        whose second and fourth bits are clear.
constexpr uint8_t kParamBlinkFrequency = 10;

/// @brief The widget's mark for the facts' mark.
constexpr widgets::grid::ShortcutMark widget_mark(bind::ShortcutMark mark) {
	switch (mark) {
	case bind::ShortcutMark::ABSENT:
		return widgets::grid::ShortcutMark::ABSENT;
	case bind::ShortcutMark::PRESENT:
		return widgets::grid::ShortcutMark::PRESENT;
	case bind::ShortcutMark::AUTOMATED:
		return widgets::grid::ShortcutMark::AUTOMATED;
	}
	return widgets::grid::ShortcutMark::ABSENT;
}

static_assert(bind::kLaneColumns == widgets::grid::kOverviewColumns
                  && bind::kShortcutRows == widgets::grid::kOverviewRows,
              "the facts' marks cover the overview, pad for pad");
static_assert(bind::kLaneColumns == views::grid::kAutomationColumns, "a lane column is a main column");

} // namespace

views::grid::AutomationGrid::Overview AutomationScene::present_overview() const {
	views::grid::AutomationGrid::Overview d{};
	const bind::AutomationFacts* f = facts();
	if (f == nullptr) {
		return d;
	}
	const bind::ShortcutMarks marks = f->overview(context_.owner);
	// A MIDI clip's unautomated CCs show their gradient; the arrangement shows the song's own params, never a CC's.
	const bool gradient = context_.owner.source == ParamSource::MIDI && context_.kind != ContextKind::ARRANGEMENT;
	for (uint8_t x = 0; x < bind::kLaneColumns; ++x) {
		for (uint8_t y = 0; y < bind::kShortcutRows; ++y) {
			d.pads.marks[x][y] = widget_mark(marks[x][y]);
			if (gradient) {
				d.pads.cc[x][y] = f->midi_cc_at(x, y);
			}
		}
	}
	return d;
}

views::grid::AutomationGrid::Editor AutomationScene::present_editor() const {
	views::grid::AutomationGrid::Editor d{};
	const bind::AutomationFacts* f = facts();
	const std::optional<project::ParamAddress> address = lane_address();
	if (f == nullptr || !address) {
		return d;
	}
	const std::optional<bind::LaneFacts> lane = f->lane(*address, window());
	if (!lane) {
		return d;
	}
	// Pad selection's cursor: its column, or a range's two ends.
	std::optional<uint8_t> left{};
	std::optional<uint8_t> right{};
	if (const ParamEditor* editor = param_editor(); editor != nullptr && pad_selection_mode_) {
		if (const auto* column = std::get_if<Column>(&editor->selection)) {
			left = column->x;
		}
		else if (const auto* range = std::get_if<Range>(&editor->selection)) {
			left = range->first.x;
			right = range->second.x;
		}
	}
	for (size_t x = 0; x < bind::kLaneColumns; ++x) {
		const std::optional<bind::LaneColumn>& column = lane->columns[x];
		if (!column) {
			// Past the lane's length, or a triplets square that holds no time.
			d.undefined.columns.set(x);
			continue;
		}
		d.columns[x] = widgets::grid::AutomationData{
		    .knob_pos = column->display,
		    .patch_cable = lane->shape == bind::LaneShape::CABLE_DEPTH,
		    .bipolar = lane->shape != bind::LaneShape::UNIPOLAR,
		    .automated = lane->automated,
		    .pad_selected = x == left || x == right,
		};
	}
	return d;
}

views::grid::TrackSidebar AutomationScene::present_tracks() const {
	views::grid::TrackSidebar d{};
	const bind::ArrangementRows* rows = ports_ != nullptr ? ports_->arrangement : nullptr;
	if (rows == nullptr) {
		return d;
	}
	const std::vector<bind::ArrangementTrack> tracks = rows->tracks();
	const bool any_soloing = rows->any_soloing();
	const auto on_screen = rows->rows_on_screen();
	for (size_t y = 0; y < on_screen.size(); ++y) {
		if (!on_screen[y]) {
			continue;
		}
		const auto track = std::ranges::find(tracks, *on_screen[y], &bind::ArrangementTrack::track);
		if (track == tracks.end()) {
			continue;
		}
		d.left[y] = widgets::grid::StatusPad{
		    .active = !track->muted,
		    .soloing_or_armed_solo = track->soloing,
		    .any_soloing = any_soloing,
		};
		d.right[y] = gui::colours::black;
	}
	return d;
}

views::grid::AutomationGrid AutomationScene::present_grid() const {
	views::grid::AutomationGrid d{.body = views::grid::AutomationGrid::Overview{},
	                              .sidebar = views::grid::ClipSidebar{.macros = false, .cells = {}}};
	if (mode() == Mode::PARAM) {
		d.body = present_editor();
	}
	else {
		d.body = present_overview();
	}
	if (context_.caps().sidebar == SidebarKind::TRACKS) {
		d.sidebar = present_tracks();
	}
	return d;
}

void AutomationScene::render_grid(widgets::grid::GridFrame& frame) {
	refresh();
	views::grid::automation(frame, present_grid());

	// The selected param's shortcut blinks while its lane shows.
	const bind::AutomationFacts* f = facts();
	const std::optional<project::ParamAddress> address = lane_address();
	if (f == nullptr || !address) {
		return;
	}
	const std::optional<bind::ShortcutPad> pad = f->selected_shortcut(context_.owner);
	if (!pad) {
		return;
	}
	const uint32_t now = frame.now_ms();
	if (!blink_anchor_ms_) {
		blink_anchor_ms_ = now;
	}
	const uint32_t step = widgets::grid::blink_step(*blink_anchor_ms_, now);
	views::grid::blink(
	    frame, views::grid::BlinkPads{.plan = widgets::grid::exclusive_blink(pad->x, pad->y, kParamBlinkFrequency),
	                                  .step = step,
	                                  .fire = step != blink_fired_step_});
	blink_fired_step_ = step;
	frame.grid_gate().request_repaint_after(widgets::grid::ms_to_next_step(*blink_anchor_ms_, now), now);
}

gfx::grid::PadGrid AutomationScene::transition_pads() {
	gfx::grid::PadGrid grid{gfx::grid::kDelugeGrid};
	widgets::core::InputSnapshot input{};
	widgets::core::RepaintGate gate{};
	widgets::core::FrameContext ctx{input, gate};
	// A frame of its own, taking no input: the pads as the scene's tick would draw them.
	widgets::grid::GridFrame frame =
	    widgets::grid::root_grid_frame(grid, ctx, widgets::core::InputMask::none(), nullptr, nullptr, true);
	refresh();
	views::grid::automation(frame, present_grid());
	return grid;
}

} // namespace deluge::ui::scenes::automation
