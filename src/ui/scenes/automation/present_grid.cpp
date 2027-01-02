/// @file
/// @brief What the automation view's pads show, as the plain structs `views::grid::automation` draws: the overview's
///        marks, the param editor's columns, the note editor's velocities (`note_gestures.cpp`), and the context's
///        sidebar.

#include "project/param_address.h"
#include "ui/scenes/automation/automation_scene.h"

#include "ui/scenes/automation/context.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/services/clip_sidebar_rows.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/row_blink.h"
#include "ui/scenes/timeline/timeline.h"

import std.compat;

import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.core.frame_context;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.grid.columns;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.param_shortcut_overview;
import deluge.ui.widgets.grid.shortcut_blink;
import deluge.ui.widgets.grid.sidebar;
import deluge.ui.views.grid.automation;
import deluge.ui.views.grid.blink;
import deluge.ui.views.grid.clip_sidebar;
import deluge.ui.views.grid.track_sidebar;

namespace deluge::ui::scenes::automation {

namespace {

using bind::ParamSource;

/// @brief The blink frequency legacy's `blinkShortcuts` sets a param's shortcut up with: the pad flashes on a cycle
///        whose second and fourth bits are clear.
constexpr uint8_t kParamBlinkFrequency = 10;

/// @brief A track row's status pad: green while it plays, the muted colour while muted, blue soloing (the others dulled
///        then); armed in the arming view, bright red when it would begin recording into the arrangement, else dull.
constexpr widgets::grid::StatusColours kTrackStatusColours = [] {
	widgets::grid::StatusColours c = widgets::grid::kDefaultStatusColours;
	c.stopped = gfx::colors::muted;
	c.red = gfx::Color(255, 1, 0);
	c.red_dull = gfx::Color(60, 25, 15);
	return c;
}();

/// @brief Flash pad (@p x, @p y) at once and then every `kToggleFlashMs` while @p on, as legacy's 3 s blink timer
///        does; @p next is when it flashes next, none while it is off.
void flash_every(widgets::grid::GridFrame& frame, bool on, std::optional<uint32_t>& next, uint8_t x, uint8_t y) {
	if (!on) {
		next.reset();
		return;
	}
	const uint32_t now = frame.now_ms();
	// Each flash timed from when the one before it was due, so how often the grid renders moves none; a render far
	// behind carries on from now.
	if (!next || static_cast<int32_t>(now - *next) >= 0) {
		frame.flash(x, y, widgets::grid::FlashColour::Default);
		next = next && static_cast<int32_t>(now - *next) < static_cast<int32_t>(kToggleFlashMs) ? *next + kToggleFlashMs
		                                                                                        : now + kToggleFlashMs;
	}
	frame.grid_gate().request_repaint_after(*next - now, now);
}

/// @brief The widget's mark for the facts' mark.
constexpr widgets::grid::ShortcutMark widget_mark(bind::ShortcutMark mark) {
	switch (mark) {
	case bind::ShortcutMark::Absent:
		return widgets::grid::ShortcutMark::Absent;
	case bind::ShortcutMark::Present:
		return widgets::grid::ShortcutMark::Present;
	case bind::ShortcutMark::Automated:
		return widgets::grid::ShortcutMark::Automated;
	}
	return widgets::grid::ShortcutMark::Absent;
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
	// A MIDI clip's unautomated CCs show their gradient.
	const bool gradient = context_.owner.source == ParamSource::Midi;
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
		std::optional<bind::LaneColumn> column = lane->columns[x];
		if (!column) {
			// Past the lane's length, or a triplets square that holds no time: grey over its value, which a
			// transition's frames, drawing no grey, show.
			d.undefined.columns.set(x);
			column = lane->under_grey[x];
			if (!column) {
				continue;
			}
		}
		d.columns[x] = widgets::grid::AutomationData{
		    .knob_pos = column->display,
		    .patch_cable = lane->shape == bind::LaneShape::CableDepth,
		    .bipolar = lane->shape != bind::LaneShape::Unipolar,
		    .automated = lane->automated,
		    .pad_selected = x == left || x == right,
		};
	}
	return d;
}

views::grid::TrackSidebar AutomationScene::present_tracks() const {
	views::grid::TrackSidebar d{.status = kTrackStatusColours};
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
		    .armed_for_recording = track->armed_for_recording,
		    .wants_linear_record = track->wants_arrangement_record,
		    .any_soloing = any_soloing,
		    .viewing_record_arming = launch_.arming_view(),
		    .blink_on = launch_.arming_blink_on(),
		};
		// The auditioned row's audition pad is red.
		d.right[y] = track_audition_ && track_audition_->y == y ? gfx::colors::red : gfx::colors::black;
	}
	return d;
}

views::grid::ClipSidebar AutomationScene::present_clip_sidebar() const {
	const bind::ClipFacts* clips = ports_ != nullptr ? ports_->clips : nullptr;
	const services::NoteEditSession* s = session();
	if (!context_.clip || clips == nullptr || s == nullptr) {
		return views::grid::ClipSidebar{.macros = false, .cells = {}, .rows = std::nullopt};
	}
	// An audio clip has no rows: both columns stay black.
	const std::optional<bind::ClipSidebarFact> fact = clips->clip_sidebar(*context_.clip);
	return fact ? services::clip_sidebar_of(*fact, *s, in_note_editor(), row_blink_.on(),
	                                        learn_ != nullptr && learn_->flash_on(), root_flash_.on())
	            : views::grid::ClipSidebar{.macros = false, .cells = {}, .rows = std::nullopt};
}

views::grid::AutomationGrid AutomationScene::present_grid() const {
	views::grid::AutomationGrid d{.body = views::grid::AutomationGrid::Overview{},
	                              .sidebar =
	                                  views::grid::ClipSidebar{.macros = false, .cells = {}, .rows = std::nullopt}};
	if (mode() == Mode::Param) {
		d.body = present_editor();
	}
	else if (folded()) {
		d.body = present_fold();
	}
	else if (mode() == Mode::Note) {
		d.body = present_notes();
	}
	else {
		d.body = present_overview();
	}
	if (context_.caps().sidebar == SidebarKind::Tracks) {
		d.sidebar = present_tracks();
	}
	else {
		d.sidebar = present_clip_sidebar();
	}
	return d;
}

void AutomationScene::blink_selected_row(widgets::grid::GridFrame& frame) {
	if (!in_note_editor()) {
		row_blink_.stop();
		return;
	}
	const uint32_t now = frame.now_ms();
	if (!row_blink_.blinking()) {
		row_blink_.start(now);
	}
	else {
		(void)row_blink_.tick(now);
	}
	frame.grid_gate().request_repaint_after(row_blink_.next(now).value_or(services::kRowBlinkMs), now);
}

void AutomationScene::flash_root(widgets::grid::GridFrame& frame) {
	if (!root_flash_.blinking()) {
		return;
	}
	const uint32_t now = frame.now_ms();
	(void)root_flash_.tick(now);
	frame.grid_gate().request_repaint_after(root_flash_.next(now).value_or(0), now);
}

void AutomationScene::render_grid(widgets::grid::GridFrame& frame) {
	render_pads(frame);
	draw_playhead(frame);
}

void AutomationScene::render_pads(widgets::grid::GridFrame& frame) {
	refresh();
	blink_selected_row(frame);
	flash_root(frame);
	const views::grid::AutomationGrid grid = present_grid();
	// A slide a restored navigation asked for starts from the last settled pads and slides to the new view, painted
	// into a grid of its own (`renderMainPads` into `imageStore`, as `TimelineView::setupScroll` and `initiateXZoom`
	// do); the pads the view draws once it ends are what the next slide starts from.
	const gfx::grid::Rect main_rect{.x = 0, .y = 0, .w = views::grid::kAutomationColumns, .h = frame.bounds().h};
	const auto paint = [&](widgets::grid::GridFrame& main) { views::grid::automation_main(main, grid); };
	const bool slid = slides_.step(frame, main_rect, paint);
	if (!slid) {
		slides_.settle(frame, main_rect, paint);
	}
	views::grid::automation_sidebar(frame, grid);
	if (slid) {
		// The shortcut blinks wait for the settled view.
		return;
	}

	// The toggles' shortcuts, as legacy's `blinkShortcuts`: interpolation's while it is on, outside the note editor;
	// pad selection's while the editor is in it.
	flash_every(frame, !interpolation_blink_off_ && interpolation_ && mode() != Mode::Note, interpolation_flash_ms_,
	            kInterpolationX, kInterpolationY);
	flash_every(frame, pad_selection_mode_ && mode() == Mode::Param, pad_selection_flash_ms_, kPadSelectionX,
	            kPadSelectionY);

	// The selected param's shortcut blinks while its lane shows.
	const bind::AutomationFacts* f = facts();
	if (f == nullptr || (!lane_address() && mode() != Mode::Note)) {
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

gfx::grid::PadGrid AutomationScene::transition_pads(const TransitionDraw& how) {
	gfx::grid::PadGrid grid{gfx::grid::kDelugeGrid};
	const bind::AutomationFacts* f = facts();
	if (f == nullptr) {
		return grid;
	}
	const AutomationContext context = context_;
	const Editor editor = editor_;
	const timeline::TimelineState timeline = timeline_;
	const bool pad_selection = pad_selection_mode_;
	if (how.opening) {
		// As `open` sets the context up, the entry asked for left waiting for it.
		const bool arrangement = next_from() == bind::AutomationEntry::From::ARRANGEMENT;
		context_.clip = arrangement ? std::nullopt : how.clip;
		context_.kind = arrangement ? ContextKind::Arrangement : ContextKind::InstrumentClip;
		editor_ = Overview{};
		pad_selection_mode_ = false;
	}
	follow_facts(*f);
	views::grid::AutomationGrid d = present_grid();
	std::visit(
	    [&how](auto& body) {
		    if constexpr (requires { body.undefined; }) {
			    if (!how.draw_undefined) {
				    body.undefined = {};
			    }
		    }
	    },
	    d.body);
	widgets::core::InputSnapshot input{};
	widgets::core::RepaintGate gate{};
	widgets::core::FrameContext ctx{input, gate};
	// A frame of its own, taking no input: the pads as the scene's tick would draw them.
	widgets::grid::GridFrame frame =
	    widgets::grid::root_grid_frame(grid, ctx, widgets::core::InputMask::none(), nullptr, nullptr, true);
	views::grid::automation(frame, d);
	context_ = context;
	editor_ = editor;
	timeline_ = timeline;
	pad_selection_mode_ = pad_selection;
	return grid;
}

} // namespace deluge::ui::scenes::automation
