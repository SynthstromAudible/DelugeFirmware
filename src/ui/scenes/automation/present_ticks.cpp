/// @file
/// @brief The automation view's playhead: an instrument clip's tick squares and an audio clip's play cursor, as
///        `main`'s clip views send them beside each frame (`origin/main:src/deluge/gui/views/automation_view.cpp`'s
///        graphics routine, through `InstrumentClipView::graphicsRoutine` and `AudioClipView::graphicsRoutine`), and
///        the arranger's squares under the arrangement context.

#include "base/notify/dirty_set.h"
#include "project/clip_address.h"
#include "project/device_settings.h"
#include "project/note_address.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/automation/context.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/pad_colour.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/bind/ports/transport.h"
#include "ui/scenes/bind/ports/ui_facts.h"
#include "ui/scenes/services/note_edit_session.h"

import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.widgets.grid.columns;
import deluge.ui.widgets.grid.frame;
import deluge.ui.views.grid.automation;
import deluge.ui.views.grid.playhead;

namespace deluge::ui::scenes::automation {

namespace grid = widgets::grid;

project::FlashCursor AutomationScene::flash_cursor() const {
	return bind::read_device<project::FlashCursor>(ports_ != nullptr ? ports_->device : nullptr,
	                                               project::device_path::kPlayCursor);
}

gfx::Color AutomationScene::muted_tick_colour() const {
	if (ports_ == nullptr) {
		return gfx::Color{};
	}
	if (context_.caps().timeline == Timeline::Arrangement) {
		if (ports_->arrangement == nullptr) {
			return gfx::Color{};
		}
		const bind::PadColour c = ports_->arrangement->muted_tick_colour();
		return gfx::Color{.r = c.r, .g = c.g, .b = c.b};
	}
	const std::optional<project::ClipAddress> c = clip();
	const std::optional<bind::ClipSidebarFact> sidebar =
	    c && ports_->clips != nullptr ? ports_->clips->clip_sidebar(*c) : std::nullopt;
	if (!sidebar) {
		return gfx::Color{};
	}
	return gfx::Color{.r = sidebar->muted.r, .g = sidebar->muted.g, .b = sidebar->muted.b};
}

namespace {

/// @return The column @p square names on the editor's pads, none off them.
uint8_t on_pads(int32_t square) {
	return square >= 0 && square < static_cast<int32_t>(views::grid::kAutomationColumns) ? static_cast<uint8_t>(square)
	                                                                                     : grid::kNoTickSquare;
}

/// @return How a row shows its square: muted, else red while @p recording.
grid::TickColour row_colour(bool muted, bool recording) {
	if (muted) {
		return grid::TickColour::Muted;
	}
	return recording ? grid::TickColour::Red : grid::TickColour::Normal;
}

} // namespace

bool AutomationScene::frame_driven() const {
	if (context_.caps().timeline == Timeline::Arrangement) {
		return true;
	}
	const std::optional<project::ClipAddress> c = clip();
	return c && ports_ != nullptr && ports_->clips != nullptr && ports_->clips->clip_playing(*c);
}

uint8_t AutomationScene::audio_tick_column(project::ClipAddress clip, bool recording, bool counting_in) {
	const bind::ClipFacts& facts = *ports_->clips;
	if (!facts.clip_playing(clip) || counting_in) {
		return grid::kNoTickSquare;
	}
	const bool clocks = ports_->transport != nullptr && ports_->transport->clocks_active();
	const bool arrangement = ports_->transport != nullptr && ports_->transport->arrangement_mode();
	if (!clocks || (arrangement && recording)) {
		return views::grid::kAutomationColumns - 1;
	}
	const bool idle = idle_but_auditions() && (ports_->ui == nullptr || ports_->ui->root_current());
	const int32_t before = timeline_.x_scroll;
	const timeline::TimelineState::TickSquare t = timeline_.tick_square(
	    facts.clip_live_pos(clip), {.recording_linearly = recording,
		                            .ui_idle = idle,
		                            .clip_unarmed = facts.audio_clip(clip).value_or(bind::AudioClipFact{}).unarmed,
		                            .max_length = timeline_limits().max_length});
	if (t.scrolled && timeline_.x_scroll != before) {
		// A linear recording grown past the screen: the view follows it, as `main`'s graphics routine scrolls it.
		publish_timeline();
		base::notify::raise(base::notify::Dirty::GridMain);
	}
	return on_pads(t.square);
}

std::array<grid::TickSquare, 8> AutomationScene::arrangement_ticks() const {
	// `main`'s view showed the arranger's squares under this context.
	std::array<grid::TickSquare, 8> ticks{};
	if (ports_ == nullptr || ports_->automation_arrangement == nullptr || flash_cursor() == project::FlashCursor::OFF) {
		return ticks;
	}
	const std::array<bind::ArrangementTick, 8> arranged = ports_->automation_arrangement->ticks();
	for (size_t y = 0; y < ticks.size(); ++y) {
		ticks[y] = {.col = arranged[y].col, .colour = row_colour(arranged[y].muted, arranged[y].recording)};
	}
	return ticks;
}

std::array<grid::TickSquare, 8> AutomationScene::shown_ticks() const {
	return context_.caps().timeline == Timeline::Arrangement ? arrangement_ticks() : shown_ticks_;
}

std::array<grid::TickSquare, 8> AutomationScene::present_ticks() {
	std::array<grid::TickSquare, 8> ticks{};
	if (ports_ == nullptr) {
		return ticks;
	}
	if (context_.caps().timeline == Timeline::Arrangement) {
		return arrangement_ticks();
	}
	const std::optional<project::ClipAddress> c = clip();
	if (!c) {
		return ticks;
	}
	// No square while a count-in plays, nor while the way into a clip or back animates.
	const bool counting_in = (ports_->transport != nullptr && ports_->transport->count_in_visual() != 0)
	                         || (ports_->session != nullptr && ports_->session->transitioning());
	if (context_.kind == ContextKind::AudioClip) {
		if (ports_->clips == nullptr) {
			return ticks;
		}
		// The audio clip's cursor moves the view whether the flash cursor shows or not.
		const bool recording = ports_->clips->clip_recording_linearly(*c);
		const uint8_t col = audio_tick_column(*c, recording, counting_in);
		if (recording) {
			base::notify::raise(base::notify::Dirty::GridMain); // the take grows under the cursor
		}
		if (flash_cursor() == project::FlashCursor::OFF) {
			return ticks;
		}
		ticks.fill({.col = col, .colour = recording ? grid::TickColour::Red : grid::TickColour::Normal});
		return ticks;
	}
	return instrument_ticks(*c, counting_in);
}

std::array<grid::TickSquare, 8> AutomationScene::instrument_ticks(project::ClipAddress c, bool counting_in) const {
	std::array<grid::TickSquare, 8> ticks{};
	const bind::ClipRowFacts* rows = ports_->clip_rows;
	if (rows == nullptr || flash_cursor() == project::FlashCursor::OFF) {
		return ticks;
	}
	const std::optional<bind::ClipScreenFacts> screen = rows->screen(c);
	if (!screen) {
		return ticks;
	}
	const auto column = [&](int32_t pos) { return on_pads(timeline_.square_from_pos(pos)); };
	const bool none = !screen->playing || counting_in;
	const std::array<std::optional<bind::RowFact>, 8> on_screen = rows->rows_on_screen(c, screen->y_scroll);
	// The note editor shows its one row's square on every row.
	const std::optional<uint8_t> editor_y =
	    mode() == Mode::Note ? std::optional<uint8_t>{selected_row()
		                                                  .transform([](const services::SelectedRow& r) { return r.y; })
		                                                  .value_or(0)}
		                     : std::nullopt;
	for (uint8_t y = 0; y < 8; ++y) {
		const std::optional<bind::RowFact>& row = on_screen[editor_y.value_or(y)];
		ticks[y].colour = row_colour(row && row->muted, screen->recording);
		if (none || !row) {
			continue;
		}
		ticks[y].col = column(screen->live_pos);
		if (const auto* named = std::get_if<project::NoteRowAddress>(&row->row); named != nullptr) {
			if (const std::optional<int32_t> own = rows->row_live_pos(*named)) {
				ticks[y].col = column(*own);
			}
		}
	}
	return ticks;
}

void AutomationScene::frame_ticks() {
	if (context_.caps().timeline == Timeline::Arrangement) {
		return; // the arranger's frame chose them
	}
	const std::array<grid::TickSquare, 8> ticks = present_ticks();
	const auto same = [](const grid::TickSquare& a, const grid::TickSquare& b) {
		return a.col == b.col && a.colour == b.colour;
	};
	if (!std::ranges::equal(ticks, shown_ticks_, same)) {
		shown_ticks_ = ticks;
		base::notify::raise(base::notify::Dirty::GridMain); // the squares drawn where they now are
	}
}

void AutomationScene::draw_playhead(grid::GridFrame& frame) {
	const project::FlashCursor cursor = flash_cursor();
	views::grid::playhead(frame,
	                      {.per_row = shown_ticks(),
	                       .paint = cursor == project::FlashCursor::SLOW,
	                       .muted = muted_tick_colour(),
	                       .flash = cursor != project::FlashCursor::OFF,
	                       .fast = cursor == project::FlashCursor::FAST},
	                      flashed_ticks_);
}

} // namespace deluge::ui::scenes::automation
