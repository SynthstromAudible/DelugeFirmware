/// @file
/// @brief The instrument clip scene's pads: the row facts at the scene's scroll and zoom, as the grid views take them.

#include "project/device_settings.h"
#include "project/note_address.h"
#include "ui/gfx/grid/pad_grid.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/session_macros.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "ui/scenes/instrument_clip/instrument_clip_state.h"
#include "ui/scenes/services/clip_composite.h"
#include "ui/scenes/services/clip_sidebar_rows.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/macro_cell.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/views/grid/clip_sidebar.h"
#include "ui/views/grid/note_grid.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/repaint_gate.h"
#include "ui/widgets/grid/columns.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/row_collapse.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <variant>

namespace deluge::ui::scenes::instrument_clip {

namespace {

namespace grid = widgets::grid;

RGB rgb(bind::PadColour c) {
	return RGB{.r = c.r, .g = c.g, .b = c.b};
}

} // namespace

uint8_t InstrumentClipScene::tick_column(int32_t pos) const {
	const int32_t square = timeline_.square_from_pos(pos);
	return square >= 0 && square < kMainColumns ? static_cast<uint8_t>(square) : grid::kNoTickSquare;
}

grid::TickColour InstrumentClipScene::tick_colour(bool muted, bool recording) {
	if (muted) {
		return grid::TickColour::Muted;
	}
	return recording ? grid::TickColour::Red : grid::TickColour::Normal;
}

void InstrumentClipScene::present_row(const bind::ClipRowFacts& facts, const bind::RowFact& fact,
                                      const bind::ClipScreenFacts& screen, const bind::SquareEdges& edges,
                                      RowCellBuffers& cells, views::grid::NoteGridRow& out,
                                      widgets::grid::TickSquare& tick) const {
	out.row.colour = rgb(fact.colour);
	out.row.tail_colour = rgb(fact.tail);
	out.row.blur_colour = rgb(fact.blur);
	out.row.fill_mode_active = screen.fill_mode;
	// The note editor marks the notes with non-default probability, iterance or fill
	const services::NoteEditSession* const edits = session();
	out.row.note_editor = edits != nullptr && edits->owner() == services::NoteSurface::MENU_NOTE;
	out.hidden_tails = fact.tails;
	if (const auto* named = std::get_if<project::NoteRowAddress>(&fact.row); named != nullptr) {
		out.row.notes = services::note_cells(facts.row_cells(*named, edges), fact.tails, cells.own);
		// A row playing at its own position shows its own tick square.
		const std::optional<int32_t> pos =
		    tick_square_ != grid::kNoTickSquare ? facts.row_live_pos(*named) : std::nullopt;
		if (pos) {
			tick.col = tick_column(*pos);
		}
	}
	if (fact.hidden) {
		size_t n = 0;
		for (const project::NoteRowAddress& hidden : fact.hidden_rows) {
			cells.hidden_spans[n] = services::note_cells(facts.row_cells(hidden, edges), fact.tails, cells.hidden[n]);
			++n;
		}
		out.hidden = {cells.hidden_spans.data(), n};
	}
}

views::grid::NoteGrid InstrumentClipScene::present_grid(GridCells& cells) const {
	views::grid::NoteGrid d{};
	const bind::ClipRowFacts* facts = ports_ != nullptr ? ports_->clip_rows : nullptr;
	const std::optional<bind::ClipScreenFacts> screen =
	    clip_ && facts != nullptr ? facts->screen(*clip_) : std::nullopt;
	if (!screen) {
		return d;
	}
	const bind::SquareEdges edges = timeline_.square_edges();
	const auto rows = facts->rows_on_screen(*clip_, screen->y_scroll);
	const std::optional<bind::ClipSidebarFact> sidebar =
	    ports_->clips != nullptr ? ports_->clips->clip_sidebar(*clip_) : std::nullopt;
	d.muted_tick = sidebar ? rgb(sidebar->muted) : RGB{};
	d.show_ticks = flash_cursor() == project::FlashCursor::SLOW;
	for (uint8_t y = 0; y < kRows; ++y) {
		const std::optional<bind::RowFact>& fact = rows[y];
		d.rows[y].undefined = timeline_.undefined_columns(fact ? fact->loop_length : screen->loop_length);
		d.ticks[y] = {.col = tick_square_, .colour = tick_colour(fact && fact->muted, screen->recording)};
		if (fact) {
			present_row(*facts, *fact, *screen, edges, cells.rows[y], d.rows[y], d.ticks[y]);
		}
	}
	return d;
}

void InstrumentClipScene::draw_moved_rows(widgets::grid::GridFrame& frame) {
	state_.moved_rows_drawn = true;
	const bind::ClipRowFacts* facts = ports_ != nullptr ? ports_->clip_rows : nullptr;
	const std::optional<bind::ClipScreenFacts> screen =
	    clip_ && facts != nullptr ? facts->screen(*clip_) : std::nullopt;
	if (!screen) {
		return;
	}
	const bind::SquareEdges edges = timeline_.square_edges();
	const std::optional<bind::ClipSidebarFact> sidebar =
	    ports_->clips != nullptr ? ports_->clips->clip_sidebar(*clip_) : std::nullopt;
	widgets::grid::RowCollapse& c = state_.collapse;
	// A screen's worth of rows at a time, drawn as the view draws them (no grey, no tick square) and read back
	for (size_t first = 0; first < c.moves.size(); first += kRows) {
		views::grid::NoteGrid d{};
		for (uint8_t y = 0; y < kRows; ++y) {
			d.ticks[y] = {.col = grid::kNoTickSquare, .colour = grid::TickColour::Normal};
			const size_t i = first + y;
			if (i >= c.moves.size() || !c.moves[i].has_value()) {
				continue;
			}
			const MovedRow& m = state_.moved_rows[i];
			views::grid::NoteGridRow& out = d.rows[y];
			out.row.colour = rgb(m.colour);
			out.row.tail_colour = rgb(m.tail);
			out.row.blur_colour = rgb(m.blur);
			out.row.fill_mode_active = screen->fill_mode;
			out.row.notes = services::note_cells(facts->row_cells(m.row, edges), m.tails, cells_.rows[y].own);
		}
		views::grid::note_grid(frame, d);
		store_moved_rows(frame, first, sidebar);
	}
}

void InstrumentClipScene::store_moved_rows(widgets::grid::GridFrame& frame, size_t first,
                                           const std::optional<bind::ClipSidebarFact>& sidebar) {
	widgets::grid::RowCollapse& c = state_.collapse;
	for (uint8_t y = 0; y < kRows; ++y) {
		const size_t i = first + y;
		if (i >= c.moves.size() || !c.moves[i].has_value()) {
			continue;
		}
		for (uint8_t x = 0; x < kMainColumns; ++x) {
			c.rows[i][x] = frame.peek(x, y);
		}
		// The mute pad as the view draws a melodic row's
		bind::PadColour mute{};
		if (sidebar.has_value()) {
			mute = state_.moved_rows[i].muted ? sidebar->muted : sidebar->active;
		}
		c.rows[i][kMainColumns] = rgb(mute);
	}
}

InstrumentClipScene::TransitionImage InstrumentClipScene::transition_image(project::ClipAddress clip, bool sidebar,
                                                                           bool off_screen, bool undefined_area) {
	TransitionImage out{};
	const std::optional<project::ClipAddress> was_clip = clip_;
	const InstrumentClipState was_state = state_;
	const timeline::TimelineState was_timeline = timeline_;
	const uint8_t was_tick = tick_square_;
	clip_ = clip;
	state_ = {};
	adopt_navigation();
	tick_square_ = grid::kNoTickSquare;
	gfx::grid::PadGrid pads{gfx::grid::kDelugeGrid};
	widgets::core::InputSnapshot input{};
	widgets::core::RepaintGate gate{};
	widgets::core::FrameContext ctx{.input = input, .gate = gate};
	// A frame of its own, taking no input
	grid::GridFrame frame = grid::root_grid_frame(pads, ctx, widgets::core::InputMask::none(), nullptr, nullptr, true);
	views::grid::NoteGrid d = present_grid(cells_);
	d.show_ticks = false;
	if (!undefined_area) {
		for (views::grid::NoteGridRow& row : d.rows) {
			row.undefined.reset();
		}
	}
	frame.region({.x = 0, .y = 0, .w = kMainColumns, .h = kRows},
	             [&](grid::GridFrame& main) { views::grid::note_grid(main, d); });
	if (sidebar) {
		views::grid::clip_sidebar(frame, kMainColumns, present_sidebar(frame));
	}
	const bind::ClipRowFacts* facts = ports_ != nullptr ? ports_->clip_rows : nullptr;
	if (off_screen && facts != nullptr) {
		// The clip's rows beyond each edge drawn as one row, at the clip's own scroll and zoom; then the sidebar pads
		// of the pad row just past the edge
		const std::optional<bind::ClipScreenFacts> screen = facts->screen(clip);
		const bool fill_mode = screen && screen->fill_mode;
		const std::optional<std::array<bind::PadColour, kMainColumns>> gradient = facts->keyboard_gradient(clip);
		const bind::OffScreenRows sidebars = facts->off_screen_rows(clip);
		const auto edge_row = [&](bind::RowSpan span, const std::array<bind::PadColour, 2>& pads_past,
		                          std::array<RGB, kMainColumns + 2>& into) {
			if (gradient) {
				std::ranges::transform(*gradient, into.begin(), rgb);
			}
			else {
				std::ranges::copy(services::clip_composite(*facts, clip, span, timeline_, fill_mode).pads(),
				                  into.begin());
			}
			std::ranges::transform(pads_past, into.begin() + kMainColumns, rgb);
		};
		edge_row(bind::RowSpan::BelowScreen, sidebars.below, out[0]);
		edge_row(bind::RowSpan::AboveScreen, sidebars.above, out[kRows + 1]);
	}
	clip_ = was_clip;
	state_ = was_state;
	timeline_ = was_timeline;
	tick_square_ = was_tick;
	for (uint8_t y = 0; y < kRows; ++y) {
		for (uint8_t x = 0; x < kMainColumns + 2; ++x) {
			if (x < kMainColumns || sidebar) {
				const auto c = pads.at(x, y);
				out[y + 1][x] = RGB{.r = c.r, .g = c.g, .b = c.b};
			}
		}
	}
	return out;
}

InstrumentClipScene::TransitionImage InstrumentClipScene::transition_image_on(const bind::Ports& ports,
                                                                              const project::Song& model,
                                                                              project::ClipAddress clip, bool sidebar,
                                                                              bool off_screen, bool undefined_area) {
	const bind::Ports* const was_ports = ports_;
	const project::Song* const was_model = model_;
	ports_ = &ports;
	model_ = &model;
	const TransitionImage out = transition_image(clip, sidebar, off_screen, undefined_area);
	ports_ = was_ports;
	model_ = was_model;
	return out;
}

views::grid::ClipSidebar InstrumentClipScene::present_sidebar(const widgets::grid::GridFrame& frame) const {
	const services::NoteEditSession* s = session();
	const std::optional<bind::ClipSidebarFact> fact =
	    clip_ && ports_ != nullptr && ports_->clips != nullptr ? ports_->clips->clip_sidebar(*clip_) : std::nullopt;
	if (!fact || s == nullptr) {
		return views::grid::ClipSidebar{.macros = false, .cells = {}, .rows = std::nullopt};
	}
	views::grid::ClipSidebar out = services::clip_sidebar_of(*fact, *s, /*note_editor=*/false, row_blink_.on(),
	                                                         learn_ != nullptr && learn_->flash_on());
	// SCALE held: the default root note's row flashes on the scene's own clock
	if (out.rows) {
		for (uint8_t y = 0; y < kRows; y++) {
			(*out.rows)[y].audition.default_root_flash = fact->rows[y].default_root && root_flash_.on();
		}
	}
	// SESSION held past the short press: the song's macros over the mute column, each held pad brightened
	if (state_.session_held && frame.now_ms() - state_.session_pressed_ms >= timeline::kShortPressMs) {
		const bind::SessionMacros* m = bind::port_of(ports_, &bind::Ports::macros);
		const bool flash_on = controls_ != nullptr && controls_->clip_arm_flash_on();
		out.macros = true;
		static_assert(bind::SessionMacros::kSlots == kRows, "one macro per row");
		for (uint8_t y = 0; y < kRows; y++) {
			out.cells[y] = services::macro_cell(m != nullptr ? m->macro(y) : bind::MacroFact{}, flash_on,
			                                    frame.held_pads().test(kMainColumns, y));
		}
	}
	// The drum creator's pad row lights as an audition does, but only in the creator's mode alone, as legacy tests
	// `currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW`: X's press and an audition add their own modes
	const services::NoteEditSession* session_now = session();
	if (state_.new_kit_row.has_value() && !state_.x_mode && (session_now == nullptr || !session_now->auditioning())
	    && out.rows.has_value()) {
		const int32_t y = state_.new_kit_row->y;
		if (y >= 0 && std::cmp_less(y, out.rows->size())) {
			(*out.rows)[static_cast<size_t>(y)].audition.pressed = true;
		}
	}
	return out;
}

} // namespace deluge::ui::scenes::instrument_clip
