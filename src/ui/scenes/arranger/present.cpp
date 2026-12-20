/// @file
/// @brief The arranger scene's present step: the instance rows and the track sidebar from the arrangement's facts, the
///        tick squares beside them, and main's screens.

#include "project/doc_clip.h"
#include "project/topology/ids.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/arranger/arranger_state.h"

#include "base/divide.h"
#include "project/device_settings.h"
#include "project/song.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/pad_colour.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/shell/profile.h"
#include "ui/views/grid/arrangement.h"
#include "ui/views/grid/track_sidebar.h"
#include "ui/views/oled/clip_name.h"
#include "ui/views/oled/session_main.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/repaint_gate.h"
#include "ui/widgets/grid/columns.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/instance_row.h"
#include "ui/widgets/grid/sidebar.h"
#include "ui/widgets/oled/detail/int_to_string.h"
#include "ui/widgets/oled/frame.h"

import std.compat;

import deluge.ui.gfx.grid.pad_grid;

namespace deluge::ui::scenes::arranger {

namespace {

using widgets::grid::InstanceFill;
using widgets::grid::InstanceSpan;
using widgets::oled::detail::int_text;

/// @brief The colour an arrangement-only or empty instance is drawn in.
constexpr gfx::Color kWhiteInstance = gfx::Color::monochrome(128);

[[nodiscard]] InstanceFill fill_of(bind::InstanceClip clip) {
	switch (clip) {
	case bind::InstanceClip::SESSION:
		return InstanceFill::Session;
	case bind::InstanceClip::ARRANGEMENT_ONLY:
		return InstanceFill::ArrangementOnly;
	case bind::InstanceClip::EMPTY:
		break;
	}
	return InstanceFill::Empty;
}

/// @brief @p instance in the columns of a screen starting at @p from, @p zoom ticks a column: its head in the column
///        holding its start, its body through every column starting before its end (a recording one's, the play
///        position), each body column starting on a repeat of its clip's loop marked.
[[nodiscard]] InstanceSpan span_of(const bind::ArrangementInstance& instance, int32_t from, int32_t zoom,
                                   std::optional<int32_t> play, gfx::Color colour) {
	const int32_t end_pos = instance.recording && play ? *play : instance.pos + instance.length;
	InstanceSpan span{.head = static_cast<int32_t>(base::floor_div(instance.pos - from, zoom)),
	                  .end = 0,
	                  .colour = colour,
	                  .fill = fill_of(instance.clip_kind)};
	span.end = std::clamp(static_cast<int32_t>(base::ceil_div(end_pos - from, zoom)), span.head + 1,
	                      static_cast<int32_t>(kMainColumns));
	if (instance.clip_length > 0) {
		for (int32_t x = std::max(span.head + 1, 0); x < span.end; ++x) {
			if (base::divide(from + x * zoom - instance.pos, instance.clip_length).remainder == 0) {
				span.loop_starts.set(static_cast<size_t>(x));
			}
		}
	}
	return span;
}

/// @brief The column a position @p rel ticks right of the screen's left edge falls in, @p zoom ticks a column, and
///        whether it starts exactly there (never left of the screen).
struct Square {
	int32_t column;
	bool exact;
};
[[nodiscard]] Square square_of(int32_t rel, int32_t zoom) {
	const auto column = static_cast<int32_t>(base::floor_div(rel, zoom));
	return {.column = column, .exact = rel >= 0 && rel == column * zoom};
}

} // namespace

gfx::Color ArrangerScene::instance_colour(const bind::ArrangementInstance& instance) const {
	if (instance.clip_kind == bind::InstanceClip::SESSION && session() != nullptr) {
		const bind::PadColour c = session()->section(instance.section).colour;
		return gfx::Color{.r = c.r, .g = c.g, .b = c.b};
	}
	return kWhiteInstance;
}

views::grid::Arrangement ArrangerScene::present_grid() const {
	views::grid::Arrangement d{};
	const bind::ArrangementRows* const r = rows_port();
	if (r == nullptr) {
		return d;
	}
	const bind::ArrangementNavigation nav = r->navigation();
	const auto zoom = static_cast<int32_t>(nav.x_zoom);
	const std::optional<int32_t> play = r->play_position();
	const int32_t to = nav.x_scroll + kMainColumns * zoom;
	// An instance dragged where it may not go: drawn at the drag's place over its pressed row, blinking, and not at
	// its own; the time before the start greyed while a drag has scrolled into it.
	// X held over the hold is another mode: the instance shows at its own place (the negative time stays grey).
	const HeldInstance* const dragged =
	    held_instance_ && !held_instance_->valid && !x_enc_mode_ ? &*held_instance_ : nullptr;
	if (held_instance_ && nav.x_scroll < 0 && zoom > 0) {
		d.negative_columns = square_of(-nav.x_scroll, zoom).column;
	}
	for (uint8_t y = 0; y < kRows; ++y) {
		auto& spans = spans_[y];
		spans.clear();
		const bind::ArrangementTrack* const track = row_facts(y);
		if (track == nullptr) {
			continue;
		}
		if (zoom > 0) {
			for (const bind::ArrangementInstance& i : r->instances(track->track, nav.x_scroll, to)) {
				if (dragged != nullptr && dragged->track == track->track && dragged->instance == i.instance) {
					continue;
				}
				const InstanceSpan span = span_of(i, nav.x_scroll, zoom, play, instance_colour(i));
				// One that starts later in the same columns covers it: a row holds at most one span a column.
				if (!spans.empty() && std::max(spans[spans.size() - 1].head, 0) >= std::max(span.head, 0)) {
					spans.pop_back();
				}
				(void)spans.push_back(span);
			}
		}
		d.rows[y].spans = std::span<const InstanceSpan>{spans.begin(), spans.end()};
		if (dragged != nullptr && dragged->y_pressed == y && zoom > 0) {
			if (const std::optional<bind::ArrangementInstance> i = instance_now(dragged->track, dragged->instance)) {
				// Moved by the scroll since it last sat validly: from the screen's left edge, where it last sat.
				const int32_t start = i->pos - dragged->valid_scroll;
				const Square head = square_of(start, zoom);
				const Square end = square_of(start + i->length, zoom);
				d.rows[y].dragged = widgets::grid::DraggedSpan{.head = head.column,
				                                               .end = end.column + (end.exact ? 0 : 1),
				                                               .colour = instance_colour(*i),
				                                               .on_square = head.exact,
				                                               .lit = blink_lit_};
			}
		}
	}
	d.sidebar = present_sidebar();
	return d;
}

views::grid::TrackSidebar ArrangerScene::present_sidebar() const {
	views::grid::TrackSidebar d{};
	const bind::ArrangementRows* const r = rows_port();
	// The VU meter takes the sidebar: dark here, its levels drawn over it by the root view's graphics routine.
	if (r == nullptr || r->vu_meter()) {
		return d;
	}
	const bool any_soloing = r->any_soloing();
	for (uint8_t y = 0; y < kRows; ++y) {
		const bind::ArrangementTrack* const track = row_facts(y);
		const bool learnable = track != nullptr && track->kind != project::TrackKind::AUDIO;
		d.right[y] = widgets::grid::track_audition_colour({
		    .pressed = held_track_ && held_track_->y == y && !x_enc_mode_,
		    .midi_flash_on = learn_ != nullptr && learn_->flash_on(),
		    .midi_assigned = learnable && track->input_learned,
		    .holding_for_learn =
		        learnable && learn_ != nullptr && learn_->pressed().kind == services::LearnKind::INSTRUMENT_INPUT
		        && learn_->pressed().mapping
		               == services::LearnTarget::instrument_input(std::to_underlying(track->track)).mapping,
		});
		if (track == nullptr) {
			continue;
		}
		d.left[y] = widgets::grid::TrackStatusPad{
		    .soloing = track->soloing,
		    .muted = track->muted,
		    .any_soloing = any_soloing,
		    .viewing_record_arming = launch_.arming_view(),
		    .armed_for_recording = track->armed_for_recording,
		    .wants_arrangement_recording = track->wants_arrangement_record,
		    .blink_on = launch_.arming_blink_on(),
		};
	}
	return d;
}

void ArrangerScene::render_under_performance(widgets::grid::GridFrame& frame) {
	views::grid::track_sidebar(frame, present_sidebar());
}

std::array<widgets::grid::TickSquare, kRows> ArrangerScene::present_ticks() const {
	std::array<widgets::grid::TickSquare, kRows> ticks{};
	const bind::ArrangementRows* const r = rows_port();
	if (r == nullptr || flash_cursor() == project::FlashCursor::OFF) {
		return ticks;
	}
	// Read afresh, the status alone: the root view's graphics routine asks between the shell's ticks, every frame.
	std::array<bool, kRows> soloing{};
	for (uint8_t y = 0; y < kRows; ++y) {
		const std::optional<bind::ArrangementTrackStatus> status = rows_[y] ? r->track_status(*rows_[y]) : std::nullopt;
		if (!status) {
			continue;
		}
		soloing[y] = status->soloing;
		ticks[y].colour = status->recording ? widgets::grid::TickColour::Red
		                  : status->muted   ? widgets::grid::TickColour::Muted
		                                    : widgets::grid::TickColour::Normal;
	}
	const std::optional<int32_t> play = r->play_position();
	const bool counting_in =
	    ports_ != nullptr && ports_->transport != nullptr && ports_->transport->count_in_visual() != 0;
	const bool transitioning = session() != nullptr && session()->transitioning();
	const bind::ArrangementNavigation nav = r->navigation();
	if (!play || counting_in || transitioning || nav.x_zoom == 0) {
		return ticks;
	}
	const int64_t square = base::floor_div(*play - nav.x_scroll, static_cast<int32_t>(nav.x_zoom));
	if (square < 0 || square >= kMainColumns) {
		return ticks;
	}
	const bool any_soloing = r->any_soloing();
	for (uint8_t y = 0; y < kRows; ++y) {
		if (!any_soloing || soloing[y]) {
			ticks[y].col = static_cast<uint8_t>(square);
		}
	}
	return ticks;
}

project::FlashCursor ArrangerScene::flash_cursor() const {
	return bind::read_device<project::FlashCursor>(ports_ != nullptr ? ports_->device : nullptr,
	                                               project::device_path::kPlayCursor);
}

bool ArrangerScene::whole_screen_rendered() {
	const bool exporting = stem_export_running();
	if (std::exchange(own_render_pending_, false)) {
		return std::exchange(export_shown_, exporting) != exporting;
	}
	const bool names_go = (names_drawn_ && (held_instance_ || landed_names_ || (held_track_ && x_enc_mode_)))
	                      || (held_track_ && held_track_->named != held_track_->track);
	tempo_due_ = true;
	// What the render left: a held track's own names, but none under X.
	names_drawn_ = held_track_ && !x_enc_mode_;
	song_screen_rendered_ = !exporting && !names_drawn_;
	if (held_track_) {
		held_track_->named = held_track_->track; // drawn with its type LEDs, as main's name screen sets them
		held_track_->lit = held_track_->track;
	}
	landed_names_ = false;
	// A change is drawn through the shell, whose redraw legacy hears as another whole-screen render: that one is the
	// scene's own.
	const bool changed = std::exchange(export_shown_, exporting) != exporting || names_go;
	own_render_pending_ = changed;
	return changed;
}

views::oled::SessionMain ArrangerScene::present_oled() {
	const bind::ArrangementRows* const r = rows_port();
	// A running stem export's count, in main's popup-looking box, ahead of any names.
	if (const std::optional<bind::StemExportProgress> exporting =
	        ports_ != nullptr && ports_->audio != nullptr ? ports_->audio->stem_export() : std::nullopt) {
		info_text_ = "Exported " + int_text(exporting->done) + " of " + int_text(exporting->total)
		             + (exporting->mixdown ? "" : " instruments");
		return views::oled::SessionNotice{.text = info_text_};
	}
	std::optional<project::TrackId> named;
	std::optional<project::ClipId> clip;
	// The names a gesture drew stay until legacy's whole-screen render, which draws a held track's own names (but under
	// X, the resting screen) and the resting screen under a held instance.
	if (held_track_ && names_drawn_) {
		named = blinking_track_ && landed_names_ ? *blinking_track_ : held_track_->named;
	}
	else if (held_instance_ && names_drawn_) {
		named = held_instance_->track;
		if (const std::optional<bind::ArrangementInstance> i =
		        instance_now(held_instance_->track, held_instance_->instance)) {
			clip = i->clip;
		}
	}
	if (named && r != nullptr) {
		for (const bind::ArrangementTrack& t : tracks_now()) {
			if (t.track != *named) {
				continue;
			}
			type_text_ = project::track_kind_name(t.kind, t.kind_detail);
			name_text_ = t.name;
			info_text_.clear();
			const project::DocClip* const record =
			    clip && model_ != nullptr ? model_->resolveClip({.clip_id = std::to_underlying(*clip)}) : nullptr;
			if (record != nullptr) {
				const std::string section = int_text(record->section + 1);
				info_text_ = record->name.empty() ? "Section " + section : section + ": " + record->name;
			}
			return views::oled::ClipNameScreen{.type_text = type_text_,
			                                   .name = name_text_,
			                                   .info = info_text_,
			                                   .still = ports_ != nullptr && ports_->transport != nullptr
			                                            && ports_->transport->clocks_active()};
		}
	}
	const bind::SessionFacts* const f = session();
	if (f == nullptr) {
		return views::oled::SessionResting{};
	}
	const bind::SessionScreen screen = f->screen();
	// A session launch's countdown, while the arrangement waits to take over: the repeats left with a hold up.
	if (const std::optional<int32_t> remaining = f->launch_countdown(); remaining) {
		// X held counts as a mode: any mode shows the loops left.
		if (mode() != Mode::None || x_enc_mode_) {
			info_text_ = views::oled::loops_remaining_text(screen.repeats_til_launch);
			return views::oled::SessionNotice{.text = info_text_};
		}
		if (*remaining > 0) {
			info_text_ = views::oled::launch_countdown_text(*remaining);
			return views::oled::SessionNotice{.text = info_text_};
		}
	}
	if (screen.resampling_at_loop_end) {
		return views::oled::SessionNotice{.text = "Resampling will end..."};
	}
	// Under an instance held alone the tempo stays as the last whole-screen render drew it, as legacy's screen does.
	if (!holding_instance_alone() || tempo_due_) {
		tempo_text_ = screen.tempo;
	}
	tempo_due_ = false;
	song_text_ = screen.song_name;
	scale_text_ = screen.root_and_scale;
	return views::oled::SessionResting{.tempo = tempo_text_, .song_name = song_text_, .root_and_scale = scale_text_};
}

gfx::grid::PadGrid ArrangerScene::transition_pads() {
	gfx::grid::PadGrid grid{gfx::grid::GridDimensions{.main_cols = kMainColumns, .sidebar_cols = 2, .rows = kRows}};
	widgets::core::InputSnapshot input{};
	widgets::core::RepaintGate gate{};
	widgets::core::FrameContext ctx{input, gate};
	// A frame of its own, taking no input: the scene draws as its tick would, with no slide.
	widgets::grid::GridFrame frame =
	    widgets::grid::root_grid_frame(grid, ctx, widgets::core::InputMask::none(), nullptr, nullptr, true);
	views::grid::arrangement(frame, present_grid());
	return grid;
}

gfx::grid::PadGrid ArrangerScene::sidebar_pads() const {
	// Fetched afresh: the root drawing the sidebar asks between edits the scene never sees (its own status pads).
	tracks_now_.reset();
	gfx::grid::PadGrid grid{gfx::grid::GridDimensions{.main_cols = kMainColumns, .sidebar_cols = 2, .rows = kRows}};
	widgets::core::InputSnapshot input{};
	widgets::core::RepaintGate gate{};
	widgets::core::FrameContext ctx{input, gate};
	widgets::grid::GridFrame frame =
	    widgets::grid::root_grid_frame(grid, ctx, widgets::core::InputMask::none(), nullptr, nullptr, true);
	views::grid::track_sidebar(frame, present_sidebar());
	return grid;
}

void ArrangerScene::render_oled(shell::SurfaceRole role, widgets::oled::OledFrame& frame) {
	if (role != shell::SurfaceRole::Main) {
		return;
	}
	views::oled::session_main(frame, present_oled(), name_scroll_, info_scroll_);
}

} // namespace deluge::ui::scenes::arranger
