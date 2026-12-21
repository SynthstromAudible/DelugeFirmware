/// @file
/// @brief The instrument clip scene under the menu's note and note-row editors: SELECT opens them, the pads and turns
///        under them choose what they edit, and their close lets go of what they held.
///
/// The note editor (notes held, then SELECT):
///
/// | Input | Arm |
/// |---|---|
/// | pad down on a square with notes | the press held, as an edit pad holds it; the first press of a new selection
///   forgets the remembered notes |
/// | pad down on a square with none, or a pad row with no row | nothing |
/// | a press's release | its square remembered while a note lies at or after it, so the editor's turns edit it after |
/// | a turn | the clip screen's own |
///
/// Every press and release there leaves the held notes undeleted (the editor selects notes, it does not delete them)
/// and the menu reads its value again.
///
/// The note-row editor (one row auditioned, then SELECT), its row held silently:
///
/// | Input | Arm |
/// |---|---|
/// | main pad | the edit pad's press or release; the pressed row becomes the selected one; a note held or let go opens
/// or
///   leaves the row param's note param, else the menu reads its value again |
/// | mute pad down | the row muted or unmuted |
/// | audition pad down | that row chosen, its audition silent in place of the selected row's |
/// | horizontal turn, X held | notes held: they nudge; else (the row's audition pad up) the row rotates |
/// | horizontal turn | notes held: their velocity; the row's audition pad held: the row's length; else the screen's |
/// | vertical turn | the screen's own, Y held only with a row auditioned; then the menu reads its value again |

#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "project/clip_address.h"
#include "project/note_params.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/services/auditions.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_turns.h"
#include "ui/scenes/services/row_edit_notices.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/note_grid.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/grid/frame.h"

import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;

namespace deluge::ui::scenes::instrument_clip {

using shell::ButtonId;
using shell::Result;
using shell::UiContext;
using shell::UiEvent;

namespace {

Result repainted() {
	Result r;
	r.handled = true;
	(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	return r;
}

/// @brief A pad under a note editor taken: the pads are drawn again and the menu keeps its own screen, which the editor
///        redraws when what it shows changes (a navigation of the menu draws no frame of its own).
Result pads_repainted() {
	Result r;
	r.handled = true;
	base::notify::raise(base::notify::Dirty::GridMain);
	base::notify::raise(base::notify::Dirty::GridSidebar);
	return r;
}

/// ms between the pulse's steps (legacy's `SELECTED_NOTE_PULSE` timer).
constexpr uint32_t kPulseMs = 50;
/// How far the pulse moves at a step, out of 65536.
constexpr int32_t kPulseStep = 3000;
/// The pulse's far end: 60% of the way to the blur colour, as `main` computes it.
constexpr int32_t kPulseMax = (65535 / 100) * 60;

/// @brief Legacy's refusal popups, in the words `main` shows.
void popup(const char* text) {
	base::notify::notice_text(text);
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Opening and closing

bool InstrumentClipScene::open_note_editor(project::ClipAddress clip) {
	services::NoteEditSession* s = session();
	if (s == nullptr || ports_->clip_commands == nullptr || ports_->note_holds == nullptr) {
		return false;
	}
	// A held press on a note: the editor's first target
	bool on_note = false;
	for (const std::optional<services::EditPress>& held : s->presses()) {
		on_note = on_note || (held && ports_->note_holds->note_from(held->row, held->pos));
	}
	if (s->count() == 0 || !on_note) {
		popup("Select Note");
		return false;
	}
	s->mark_turned();
	if (!ports_->clip_commands->open_note_editor(clip)) {
		return false;
	}
	// Nothing is remembered yet while notes are held
	s->forget_remembered();
	pulse_.since_ms.reset();
	return true;
}

bool InstrumentClipScene::open_note_row_editor(project::ClipAddress clip, bool play_direction) {
	services::NoteEditSession* s = session();
	if (s == nullptr || ports_->clip_commands == nullptr) {
		return false;
	}
	const std::optional<services::SelectedRow> selected = s->selected_row();
	if (s->auditioned_rows().count() != 1 || !selected.has_value()) {
		popup("Please select only one row");
		return false;
	}
	// A melodic pitch with no row yet is edited as it is: its first change makes the row
	if (!editable_row_at(selected->y)) {
		popup("Select valid row");
		return false;
	}
	if (!ports_->clip_commands->open_note_row_editor(clip, play_direction)) {
		return false;
	}
	// The row is held silently from here: an audition that sounds is taken up again silently
	if (!s->silent()) {
		silent_audition(clip, selected->y, false);
		silent_audition(clip, selected->y, true);
	}
	blink_selected_row();
	return true;
}

void InstrumentClipScene::note_editor_closed() {
	if (services::NoteEditSession* s = session(); s != nullptr) {
		s->forget_remembered();
	}
	end_all_presses();
	pulse_.since_ms.reset();
}

void InstrumentClipScene::note_row_editor_closed() {
	services::NoteEditSession* s = session();
	if (s == nullptr) {
		return;
	}
	if (const std::optional<services::SelectedRow> selected = s->selected_row();
	    clip_ && s->auditioning() && selected) {
		silent_audition(*clip_, selected->y, false);
	}
	row_blink_.stop();
}

// ---------------------------------------------------------------------------------------------
// Buttons under either editor

std::optional<Result> InstrumentClipScene::note_editor_button(const UiEvent& event) {
	switch (event.button) {
	case ButtonId::XEnc:
	case ButtonId::SyncScaling:
		return std::nullopt; // zoom and fill as the screen has them
	case ButtonId::Play:
	case ButtonId::Shift:
	case ButtonId::ModEnc0:
	case ButtonId::ModEnc1:
		return Result{}; // the menu's own
	default:
		break;
	}
	// AFFECT_ENTIRE toggles a kit's in the note-row editor; every other button is swallowed
	const services::NoteEditSession* s = session();
	if (event.button == ButtonId::AffectEntire && event.on && s != nullptr
	    && s->owner() == services::NoteSurface::MENU_NOTE_ROW && clip_ && ports_->clip_rows != nullptr
	    && ports_->clip_edits != nullptr) {
		if (const std::optional<bind::ClipScreenFacts> screen = ports_->clip_rows->screen(*clip_);
		    screen && screen->kit) {
			ports_->clip_edits->set_affect_entire(*clip_, !screen->affect_entire);
			return pads_repainted();
		}
	}
	return Result{.handled = true, .actions = {}}; // swallowed: the menu and the pads stay as they are
}

// ---------------------------------------------------------------------------------------------
// The note editor

Result InstrumentClipScene::note_editor_pad(const UiEvent& event, const UiContext& ctx) {
	services::NoteEditSession* s = session();
	if (s == nullptr || ports_->clip_rows == nullptr || ports_->note_holds == nullptr) {
		return repainted();
	}
	const uint8_t x = event.x;
	const uint8_t y = event.y;
	const bool on = event.velocity != 0;
	if (on) {
		// A press selects only a square with notes in it, on a row there is
		const std::optional<PressRow> at = press_row(x, y, ctx);
		if (!at || !at->row || ports_->clip_rows->squares(*at->row, timeline_.square_edges())[x].notes == 0) {
			Result r;
			r.handled = true;
			return r;
		}
	}
	else {
		for (const std::optional<services::EditPress>& held : s->presses()) {
			if (held && held->x == x && held->y == y) {
				// A newly remembered square pulses from the start
				if (ports_->note_holds->note_from(held->row, held->pos) && s->remember(*held)) {
					pulse_.progress = 1;
					pulse_.rising = true;
				}
				break;
			}
		}
	}
	const bool starting_selection = on && s->count() == 0;
	if (on) {
		edit_pad_press(x, y, ctx);
	}
	else {
		edit_pad_release(x, y, ctx);
	}
	// A new selection is edited whole from its first press: what was remembered before is not
	if (starting_selection && s->count() != 0) {
		s->forget_remembered();
	}
	s->mark_turned();
	if (ports_->clip_commands != nullptr) {
		ports_->clip_commands->refresh_note_menu(bind::NoteMenuRefresh::ReadAgain);
	}
	// The pulse steps at once from the change, then on its own clock; holding a note stops it
	if (pulsing()) {
		pulse_step(ctx.now_ms);
	}
	else {
		pulse_.since_ms.reset();
	}
	return pads_repainted();
}

// ---------------------------------------------------------------------------------------------
// The note-row editor

Result InstrumentClipScene::note_row_editor_pad(const UiEvent& event, const UiContext& ctx) {
	services::NoteEditSession* s = session();
	if (s == nullptr || !clip_) {
		return repainted();
	}
	const bool on = event.velocity != 0;
	if (event.x == kMuteColumn) {
		if (on && ports_->note_row_edits != nullptr && ports_->velocity_facts != nullptr) {
			ports_->note_row_edits->mute_pad(ports_->velocity_facts->row_at(*clip_, event.y));
		}
	}
	else if (event.x == kAuditionColumn) {
		if (on) {
			note_row_editor_choose(event.y);
		}
	}
	else if (event.x < kMainColumns) {
		note_row_editor_main_pad(event.x, event.y, on, ctx);
	}
	return pads_repainted();
}

void InstrumentClipScene::note_row_editor_main_pad(uint8_t x, uint8_t y, bool on, const UiContext& ctx) {
	services::NoteEditSession& s = *session();
	const bool was_holding = s.count() != 0;
	if (on) {
		edit_pad_press(x, y, ctx);
	}
	else {
		edit_pad_release(x, y, ctx);
	}
	const bool now_holding = s.count() != 0;
	// The press made or chose a note: its row becomes the selected one, the one pressed now first
	const std::optional<services::SelectedRow> selected = s.selected_row();
	uint8_t preferred = y;
	if (!on) {
		preferred = selected ? selected->y : 0;
	}
	std::optional<uint8_t> chosen;
	for (const std::optional<services::EditPress>& held : s.presses()) {
		if (held && (!chosen || held->y == preferred)) {
			chosen = held->y;
		}
	}
	if (chosen) {
		note_row_editor_choose(*chosen);
	}
	if (ports_->clip_commands == nullptr) {
		return;
	}
	// A note held now and none before (or the last let go) opens or leaves the note's param; else the menu reads its
	// value again (a change among several held notes reads the one left)
	if (was_holding != now_holding) {
		ports_->clip_commands->refresh_note_menu(on ? bind::NoteMenuRefresh::ParamMenuOn
		                                            : bind::NoteMenuRefresh::ParamMenuOff);
	}
	else {
		ports_->clip_commands->refresh_note_menu(bind::NoteMenuRefresh::ReadAgain);
	}
}

std::optional<Result> InstrumentClipScene::note_row_editor_turn(const UiEvent& event, const UiContext& ctx) {
	if (session() == nullptr || !clip_) {
		return std::nullopt;
	}
	if (event.encoder == widgets::core::EncoderRole::Vertical) {
		return note_row_editor_vertical(ctx);
	}
	if (event.encoder == widgets::core::EncoderRole::Horizontal) {
		return note_row_editor_horizontal(event.delta, ctx);
	}
	return std::nullopt;
}

std::optional<Result> InstrumentClipScene::note_row_editor_vertical(const UiContext& ctx) {
	services::NoteEditSession& s = *session();
	const bool holding_y = ctx.held.has(ButtonId::YEnc);
	// Y held with no row auditioned would transpose too easily by mistake
	if (!s.auditioning() && holding_y) {
		return repainted();
	}
	if (!holding_y) {
		s.unblock_turns(services::TurnAxis::VERTICAL);
		if (ports_->audition_voices != nullptr) {
			ports_->audition_voices->close_row_edits();
		}
	}
	return std::nullopt; // the screen's own vertical arms, the menu reading its value after them
}

std::optional<Result> InstrumentClipScene::note_row_editor_horizontal(int8_t offset, const UiContext& ctx) {
	services::NoteEditSession& s = *session();
	if (!s.auditioning()) {
		return repainted();
	}
	const std::optional<services::SelectedRow> selected = s.selected_row();
	const bool row_pad_held = selected && ctx.held_pads.test(kAuditionColumn, selected->y);
	const bool notes = s.count() != 0;
	if (ctx.held.has(ButtonId::XEnc)) {
		if (notes) {
			nudge(offset);
		}
		else if (row_pad_held) {
			return std::nullopt; // the screen's scroll or zoom
		}
		else if (selected && ports_->note_row_edits != nullptr) {
			services::show_rotation(ports_->note_row_edits->rotate(selected->row, offset));
		}
		return repainted();
	}
	if (notes) {
		if (ports_->note_edits != nullptr) {
			services::turn_notes(*ports_->note_edits, s, s.note_targets(),
			                     {.param = project::NoteParam::VELOCITY, .offset = offset});
		}
		return repainted();
	}
	if (!row_pad_held) {
		return std::nullopt; // the screen's scroll or zoom
	}
	if (selected) {
		change_row_length(selected->row, offset, ctx.now_ms);
	}
	return repainted();
}

void InstrumentClipScene::note_row_editor_choose(uint8_t y) {
	services::NoteEditSession* s = session();
	if (s == nullptr || !clip_) {
		return;
	}
	const std::optional<services::SelectedRow> selected = s->selected_row();
	if (s->auditioning() && selected && selected->y == y) {
		return;
	}
	if (!editable_row_at(y)) {
		return;
	}
	const project::ClipAddress clip = *clip_;
	note_row_editor_closed();
	silent_audition(clip, y, true);
	if (ports_->clip_commands != nullptr) {
		ports_->clip_commands->refresh_note_menu(bind::NoteMenuRefresh::ReadAgain);
	}
	blink_selected_row();
}

void InstrumentClipScene::silent_audition(project::ClipAddress clip, uint8_t y, bool on) {
	services::NoteEditSession* s = session();
	if (s == nullptr || ports_->audition_voices == nullptr) {
		return;
	}
	services::Auditions auditions{*s, *ports_->audition_voices};
	// `main` takes the row up at velocity 1, silently
	const services::AuditionOutcome done = auditions.press(
	    {.clip = clip, .y = y, .on = on, .velocity = on ? std::optional<uint8_t>{1} : std::nullopt, .silent = true});
	if (done.alert_session && controls_ != nullptr) {
		controls_->alert_session(now_ms_);
	}
	if (ports_->clip_notes != nullptr) {
		ports_->clip_notes->set_auditioning(s->auditioning());
	}
}

bool InstrumentClipScene::editable_row_at(uint8_t y) const {
	const bind::ClipRowFacts* facts = ports_ != nullptr ? ports_->clip_rows : nullptr;
	const std::optional<bind::ClipScreenFacts> screen =
	    clip_ && facts != nullptr ? facts->screen(*clip_) : std::nullopt;
	if (!screen) {
		return false;
	}
	if (!screen->kit) {
		return true;
	}
	const std::optional<bind::RowFact> fact = facts->rows_on_screen(*clip_, screen->y_scroll)[y];
	return fact && std::holds_alternative<project::NoteRowAddress>(fact->row);
}

void InstrumentClipScene::blink_selected_row() {
	row_blink_.start(now_ms_);
}

// ---------------------------------------------------------------------------------------------
// The pulse, the blink and the root flash

bool InstrumentClipScene::pulsing() const {
	const services::NoteEditSession* s = session();
	return s != nullptr && s->owner() == services::NoteSurface::MENU_NOTE && s->count() == 0
	       && !s->remembered().empty();
}

void InstrumentClipScene::pulse_step(uint32_t now_ms) {
	pulse_.progress = std::clamp(pulse_.progress + (pulse_.rising ? kPulseStep : -kPulseStep), 1, kPulseMax);
	if (pulse_.progress == 1 || pulse_.progress == kPulseMax) {
		pulse_.rising = !pulse_.rising;
	}
	pulse_.since_ms = now_ms;
}

void InstrumentClipScene::advance_timers(widgets::grid::GridFrame& frame) {
	const uint32_t now = frame.now_ms();
	(void)row_blink_.tick(now);
	(void)root_flash_.tick(now);
	std::optional<uint32_t> pulse_next;
	if (pulse_.since_ms && !pulsing()) {
		pulse_.since_ms.reset();
	}
	if (pulse_.since_ms) {
		if (now - *pulse_.since_ms >= kPulseMs) {
			pulse_step(now);
		}
		pulse_next = kPulseMs - (now - *pulse_.since_ms);
	}
	std::optional<uint32_t> next;
	for (const std::optional<uint32_t> due : {row_blink_.next(now), root_flash_.next(now), pulse_next}) {
		if (due && (!next || *due < *next)) {
			next = due;
		}
	}
	if (next) {
		frame.grid_gate().request_repaint_after(*next, now);
	}
}

void InstrumentClipScene::draw_note_pulse(widgets::grid::GridFrame& main, const views::grid::NoteGrid& grid) const {
	const services::NoteEditSession* s = session();
	if (s == nullptr || s->owner() != services::NoteSurface::MENU_NOTE) {
		return;
	}
	// Held presses show as their squares selected
	if (s->count() != 0) {
		for (const std::optional<services::EditPress>& held : s->presses()) {
			if (held && held->x < kMainColumns && held->y < kRows) {
				(void)main.pad(held->x, held->y, grid.rows[held->y].row.colour.for_blur());
			}
		}
		return;
	}
	const bind::ClipRowFacts* facts = ports_ != nullptr ? ports_->clip_rows : nullptr;
	const std::optional<bind::ClipScreenFacts> screen =
	    clip_ && facts != nullptr ? facts->screen(*clip_) : std::nullopt;
	if (!screen) {
		return;
	}
	const auto rows = facts->rows_on_screen(*clip_, screen->y_scroll);
	std::array<uint32_t, kRows> pulsed{};
	for (const services::EditPress& remembered : s->remembered()) {
		const auto on_screen = std::ranges::find_if(rows, [&](const std::optional<bind::RowFact>& fact) {
			const auto* named = fact ? std::get_if<project::NoteRowAddress>(&fact->row) : nullptr;
			return named != nullptr && *named == remembered.row;
		});
		if (on_screen == rows.end()) {
			continue;
		}
		const auto y = static_cast<uint8_t>(on_screen - rows.begin());
		pulse_remembered(main, remembered, y, grid.rows[y].row.colour, pulsed[y]);
	}
}

void InstrumentClipScene::pulse_remembered(widgets::grid::GridFrame& main, const services::EditPress& remembered,
                                           uint8_t y, gfx::Color row_colour, uint32_t& pulsed) const {
	const uint8_t divider = row_colour == gfx::colors::red ? 4 : 3;
	// A square's notes pulse while they start inside it; a note alone, only itself
	const uint32_t span = remembered.kind == services::PressKind::BLURRED_SQUARE ? remembered.length : 1;
	for (const uint32_t pos : ports_->clip_rows->note_starts(remembered.row, remembered.pos, span)) {
		const int32_t x = timeline_.square_from_pos(static_cast<int32_t>(pos));
		if (x < 0 || x >= kMainColumns || (pulsed & (1U << x)) != 0) {
			continue;
		}
		pulsed |= 1U << x;
		(void)main.pad(x, y,
		               gfx::Color::blend(main.peek(x, y).adjust(255, divider), row_colour.for_blur(),
		                                 static_cast<uint16_t>(65536 - pulse_.progress)));
	}
}

} // namespace deluge::ui::scenes::instrument_clip
