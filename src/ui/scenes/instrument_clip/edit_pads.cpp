/// @file
/// @brief The instrument clip scene's edit pads and the encoders that edit the held notes.
///
/// | Held | Input | Arm |
/// |---|---|---|
/// | nothing, or presses | pad down on an empty square | `press_square` places a note; the press is held |
/// | nothing, or presses | pad down on a note or blurred square | held on its notes, to delete on a short release |
/// | X | pad down on the empty square after a note | that note lengthened through the square |
/// | one press on the row, held long enough | a pad to its right | `press_tail`: the note's tail to that square |
/// | a press | its release | short, alone and untouched: notes removed; else the note's velocity is the default |
/// | presses | horizontal turn | the held notes' velocity; with X held, `nudge_held` and its popup |
/// | presses | vertical turn, Y held | the held row's note repeat |
/// | presses, scale-mode melodic | vertical turn, SHIFT held | `move_by_semitone` |
/// | presses | select turn | the held notes' probability or iterance |
///
/// A press refused by the gate (an audition held, SESSION held) does nothing; a press while every slot is held is
/// still the latest press.

#include "base/notify/notice_queue.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/note_writes.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/instrument_clip/words.h"
#include "ui/scenes/services/clip_notices.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/note_code_notice.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_turns.h"
#include "ui/scenes/services/row_edit_notices.h"

import std.compat;
import deluge.music.western;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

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

void popup(const NotePopup& p) {
	base::notify::notice_text(p.text, base::notify::Notice::Kind::Text, p.popup_type);
}

} // namespace

bool InstrumentClipScene::edit_pads_allowed() const {
	// Legacy's edit-pad modes: none, notes pressed, X held. Every other hold refuses the press: an audition, SESSION,
	// a drum row being added or dragged, SCALE, learn, SAVE or LOAD, a quantize, and a record count-in (main's list
	// does not name it).
	const services::NoteEditSession* s = session();
	return s != nullptr && !bind::engine_mode_active(ports_) && !s->auditioning() && !state_.session_held
	       && !state_.new_kit_row.has_value() && !state_.dragging_kit_row && !state_.scale_pressed_ms.has_value()
	       && !quantize_.running() && (learn_ == nullptr || !learn_->active())
	       && (controls_ == nullptr || (!controls_->holding_load() && !controls_->holding_save()));
}

std::optional<InstrumentClipScene::PressRow> InstrumentClipScene::press_row(uint8_t x, uint8_t y,
                                                                            const UiContext& ctx) const {
	const bind::ClipRowFacts* facts = ports_ != nullptr ? ports_->clip_rows : nullptr;
	const std::optional<bind::ClipScreenFacts> screen =
	    clip_ && facts != nullptr ? facts->screen(*clip_) : std::nullopt;
	if (!screen) {
		return std::nullopt;
	}
	const std::optional<bind::RowFact> fact = facts->rows_on_screen(*clip_, screen->y_scroll)[y];
	PressRow out{.screen = *screen, .fact = fact, .row = std::nullopt, .accidental = std::nullopt};
	if (fact) {
		if (const auto* named = std::get_if<project::NoteRowAddress>(&fact->row); named != nullptr) {
			out.row = *named;
		}
	}
	if (!fact || !fact->hidden) {
		return out;
	}
	// A scale-mode pad row may show an accidental: a second press to the right of a held one edits the held press's
	// own row; otherwise the press goes to the hidden row the square shows.
	if (const std::optional<services::PressSlot> held = tail_press_of(x, y, ctx.now_ms)) {
		const std::optional<services::EditPress>& press = session()->presses()[std::to_underlying(*held)];
		if (press && press->accidental_pitch) {
			out.accidental = press->accidental_pitch;
			out.row = press->row;
		}
		return out;
	}
	route_to_hidden(*facts, *fact, x, out);
	return out;
}

std::optional<services::PressSlot> InstrumentClipScene::tail_press_of(uint8_t x, uint8_t y, uint32_t now_ms) const {
	const services::NoteEditSession& s = *session();
	if (s.count_on_row(y) != 1 || !s.held_long_enough(now_ms)) {
		return std::nullopt;
	}
	for (size_t i = 0; i < s.presses().size(); ++i) {
		const std::optional<services::EditPress>& held = s.presses()[i];
		if (held && held->y == y) {
			return held->x < x ? std::optional{static_cast<services::PressSlot>(i)} : std::nullopt;
		}
	}
	return std::nullopt;
}

void InstrumentClipScene::route_to_hidden(const bind::ClipRowFacts& facts, const bind::RowFact& fact, uint8_t x,
                                          PressRow& out) const {
	const bind::SquareEdges edges = timeline_.square_edges();
	const bool row_note = out.row.has_value() && facts.squares(*out.row, edges)[x].notes > 0;
	std::array<int32_t, bind::kMaxHiddenRows> with_note{};
	std::array<project::NoteRowAddress, bind::kMaxHiddenRows> rows{};
	size_t count = 0;
	for (size_t i = 0; i < fact.hidden_rows.size(); ++i) {
		if (facts.squares(fact.hidden_rows[i], edges)[x].notes > 0) {
			with_note[count] = fact.hidden_pitches[i];
			rows[count] = fact.hidden_rows[i];
			++count;
		}
	}
	const int32_t pressed = music::western::pressed_pitch(
	    fact.note, {.row_note = row_note, .hidden_pitches_with_note = std::span{with_note.data(), count}});
	for (size_t i = 0; i < count; ++i) {
		if (with_note[i] == pressed && pressed != fact.note) {
			out.accidental = static_cast<int16_t>(pressed);
			out.row = rows[i];
		}
	}
}

bool InstrumentClipScene::make_press_row(PressRow& at, uint32_t start, project::ClipAddress clip) {
	const std::optional<bind::ClipSidebarFact> sidebar =
	    ports_->clips != nullptr ? ports_->clips->clip_sidebar(clip) : std::nullopt;
	if (start >= at.screen.loop_length || (at.screen.kit && sidebar && sidebar->note_row_editor)) {
		return false;
	}
	const std::optional<bind::RowFact>& fact = at.fact;
	if (at.screen.kit || !fact || ports_->note_row_edits == nullptr) {
		// A kit's pad row with no row: no row is made, and no drum is selected.
		ports_->note_holds->press_without_row(clip);
		return false;
	}
	at.row = services::made_row(ports_->note_row_edits->create_row(
	    project::PitchRow{.clip = project::ClipId{clip.clip_id}, .pitch = fact->note}));
	return at.row.has_value();
}

void InstrumentClipScene::edit_pad_press(uint8_t x, uint8_t y, const UiContext& ctx) {
	services::NoteEditSession* s = session();
	if (s == nullptr || ports_->note_writes == nullptr || ports_->note_holds == nullptr || !clip_) {
		return;
	}
	const project::ClipAddress clip = *clip_;
	// No new press once the hold has nudged, and none on a square with no time behind it.
	if ((s->count() != 0 && state_.nudged_since_first_press) || !timeline_.square_defined(x)) {
		return;
	}
	std::optional<PressRow> at = press_row(x, y, ctx);
	const auto start = static_cast<uint32_t>(timeline_.pos_from_square(x));
	const auto end = static_cast<uint32_t>(timeline_.pos_from_square(x + 1));
	if (!at || (!at->row && !make_press_row(*at, start, clip))) {
		return;
	}
	const std::optional<project::NoteRowAddress> row = at->row;
	if (!row) {
		return;
	}
	const bool tails = !at->fact || at->fact->tails;
	const bool note_editor = s->owner() == services::NoteSurface::MENU_NOTE;
	if (!note_editor && tails) {
		if (const std::optional<services::PressSlot> held = tail_press_of(x, y, ctx.now_ms)) {
			edit_pad_tail(*held, start, end);
			return;
		}
	}
	if (s->count() >= services::kMaxEditPresses) {
		(void)s->press({.x = x, .y = y, .pressed_ms = ctx.now_ms});
		return;
	}
	// The X mode, not the button: an X pressed under a menu never held the mode
	const std::expected<std::optional<bind::SquareHold>, bind::ErrorCode> pressed =
	    ports_->note_writes->press_square(*row, start, end, state_.x_mode);
	services::show_error(pressed);
	if (const std::optional<bind::SquareHold> hold = pressed.value_or(std::nullopt)) {
		hold_square(x, y, {.row = *row, .accidental = at->accidental}, *hold, ctx.now_ms);
	}
}

void InstrumentClipScene::hold_square(uint8_t x, uint8_t y, const HeldRow& at, const bind::SquareHold& hold,
                                      uint32_t now_ms) {
	services::NoteEditSession& s = *session();
	if (s.count() == 0) {
		state_.nudged_since_first_press = false;
		state_.offsetting_nudge_display = false;
	}
	const bool blurred = hold.kind == bind::SquarePress::Blurred;
	const std::optional<services::PressSlot> slot = s.press({
	    .x = x,
	    .y = y,
	    .row = at.row,
	    .accidental_pitch = at.accidental,
	    .kind = blurred ? services::PressKind::BLURRED_SQUARE : services::PressKind::NOTE,
	    .pos = blurred ? hold.start : hold.last,
	    .length = blurred ? hold.width : hold.last_length,
	    .first_note = blurred ? std::optional{hold.first} : std::nullopt,
	    .velocity = hold.velocity,
	    .probability = hold.probability,
	    .iterance = hold.iterance,
	    .fill = hold.fill,
	    .delete_on_release = blurred || hold.kind == bind::SquarePress::Head || hold.kind == bind::SquarePress::Tail,
	    .delete_on_scroll = true,
	    .pressed_ms = now_ms,
	});
	if (slot) {
		state_.press_widths[std::to_underlying(*slot)] = hold.width;
	}
	ports_->note_holds->hold(
	    {.notes = {.row = at.row, .pos = blurred ? hold.start : hold.first, .length = blurred ? hold.width : 0},
		 .first_note = hold.first,
		 .width = hold.width,
		 .y = y,
		 .slot = slot.transform([](services::PressSlot p) { return std::to_underlying(p); })});
}

void InstrumentClipScene::edit_pad_tail(services::PressSlot slot, uint32_t start, uint32_t end) {
	services::EditPress& held = session()->at(slot);
	const bool blurred = held.kind == services::PressKind::BLURRED_SQUARE;
	const std::optional<uint32_t> length =
	    ports_->note_writes->press_tail(held.row, blurred, held.pos, held.length, start, end);
	if (!length) {
		return;
	}
	if (!blurred) {
		held.length = *length;
	}
	held.delete_on_release = false;
}

void InstrumentClipScene::edit_pad_release(uint8_t x, uint8_t y, const UiContext& ctx) {
	services::NoteEditSession* s = session();
	if (s == nullptr) {
		return;
	}
	std::optional<services::PressSlot> slot;
	for (size_t i = 0; i < s->presses().size(); ++i) {
		const std::optional<services::EditPress>& held = s->presses()[i];
		if (held && held->y == y && held->x == x) {
			slot = static_cast<services::PressSlot>(i);
			break;
		}
	}
	if (!slot) {
		return;
	}
	const std::optional<uint32_t> last_press = s->last_press_ms();
	const std::optional<services::EditPress> released = s->release(*slot);
	if (!released) {
		return;
	}
	const uint32_t width = std::exchange(state_.press_widths[std::to_underlying(*slot)], 0);
	// Several presses across rows delete nothing: they may be editing the notes together.
	const bool alone = s->count_on_row(y) == s->count();
	if (alone && released->delete_on_release && ctx.now_ms - last_press.value_or(0) < services::kEditPadTapMs
	    && ports_->note_writes != nullptr) {
		// The square under the pad now, as legacy reads it on release.
		(void)ports_->note_writes->remove(
		    {.row = released->row, .pos = static_cast<uint32_t>(timeline_.pos_from_square(x)), .length = width});
	}
	else if (ports_->note_holds != nullptr && clip_) {
		ports_->note_holds->set_default_velocity(*clip_, released->velocity);
	}
	if (ports_->note_holds != nullptr) {
		// The probability editor's permanent popup goes with the press.
		base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
		ports_->note_holds->release(y, s->count() == 0);
	}
}

Result InstrumentClipScene::edit_pad(const UiEvent& event, const UiContext& ctx) {
	const services::NoteEditSession* s = session();
	if (s != nullptr && s->owner() == services::NoteSurface::MENU_NOTE) {
		return note_editor_pad(event, ctx);
	}
	const bool on = event.velocity != 0;
	if (on && randomize_pad(event.x, event.y, ctx)) {
		return repainted();
	}
	if (on && s != nullptr && (!s->auditioning() || !s->row_edited()) && ports_->root_views != nullptr) {
		const bind::ShortcutPad pad{.x = event.x, .y = event.y};
		if (s->auditioning() && pad == bind::kVelocityShortcut) {
			ports_->root_views->to_automation(
			    {.mode = bind::AutomationEntry::Mode::NOTE_VELOCITY, .velocity_shortcut = pad});
			return repainted();
		}
		if (ports_->root_views->menu_shortcut_pad(event.x, event.y, true)) {
			return repainted();
		}
	}
	if (!edit_pads_allowed()) {
		return repainted();
	}
	if (on) {
		edit_pad_press(event.x, event.y, ctx);
	}
	else {
		edit_pad_release(event.x, event.y, ctx);
	}
	return repainted();
}

// ---------------------------------------------------------------------------------------------
// The held notes' encoders

bool InstrumentClipScene::held_horizontal(int8_t offset, const UiContext& ctx) {
	services::NoteEditSession* s = session();
	if (s == nullptr || s->count() == 0) {
		return false;
	}
	// With an audition (or SESSION) held too, the turn does nothing.
	if (ctx.shift || s->auditioning() || state_.session_held) {
		return true;
	}
	// Legacy's UI modes, not the buttons: an X pressed under a menu never held the X mode
	if (!state_.x_mode) {
		if (!s->turns_blocked(services::TurnAxis::HORIZONTAL) && ports_->note_edits != nullptr) {
			const auto targets = s->note_targets();
			services::turn_notes(*ports_->note_edits, *s, targets,
			                     {.param = project::NoteParam::VELOCITY, .offset = offset});
		}
		return true;
	}
	nudge(offset);
	return true;
}

bool InstrumentClipScene::held_x_button() {
	const services::NoteEditSession* s = session();
	if (s == nullptr || s->count() == 0 || s->auditioning() || state_.session_held) {
		return false;
	}
	nudge(0);
	return true;
}

void InstrumentClipScene::nudge(int32_t offset) {
	services::NoteEditSession& s = *session();
	offset = std::clamp<int32_t>(offset, -1, 1);
	s.block_turns(services::TurnAxis::HORIZONTAL);
	// With several presses, an offset of nothing has nothing to say.
	if (offset == 0 && s.count() > 1) {
		return;
	}
	if (ports_->note_writes == nullptr) {
		return;
	}
	const std::expected<bool, bind::ErrorCode> moved = ports_->note_writes->nudge_held(offset);
	services::show_error(moved);
	if (!moved) {
		return;
	}
	if (s.count() > 1) {
		if (*moved) {
			popup(nudge_popup(/*several=*/true, offset));
			state_.nudged_since_first_press = true;
		}
		return;
	}
	popup(nudge_popup(/*several=*/false, single_nudge_offset()));
	state_.nudged_since_first_press = true;
}

int32_t InstrumentClipScene::single_nudge_offset() {
	const services::NoteEditSession& s = *session();
	std::optional<services::EditPress> press;
	for (const std::optional<services::EditPress>& p : s.presses()) {
		if (p) {
			press = p;
			break;
		}
	}
	const bind::ClipRowFacts* facts = ports_->clip_rows;
	const std::optional<bind::ClipScreenFacts> screen =
	    clip_ && facts != nullptr ? facts->screen(*clip_) : std::nullopt;
	if (!press || !screen) {
		return 0;
	}
	// The note's offset from its square, the nearer way round the loop.
	const auto loop = static_cast<int32_t>(screen->loop_length);
	int32_t offset = static_cast<int32_t>(press->pos) - timeline_.pos_from_square(press->x);
	if (offset >= (loop >> 1)) {
		offset -= loop;
	}
	else if (offset <= -(loop >> 1)) {
		offset += loop;
	}
	if (offset > 0) {
		// Past half the square, the offset is counted from the next square: from the first nudge of the hold on.
		const std::optional<services::PressSlot> left = s.leftmost();
		const auto width = left ? static_cast<int32_t>(state_.press_widths[std::to_underlying(*left)]) : 0;
		if (offset > (width >> 1)) {
			if (!state_.nudged_since_first_press) {
				state_.offsetting_nudge_display = true;
			}
		}
		else {
			state_.offsetting_nudge_display = false;
		}
		if (state_.offsetting_nudge_display) {
			offset -= width;
		}
	}
	return offset;
}

bool InstrumentClipScene::held_y_button(bool on) {
	const services::NoteEditSession* s = session();
	if (s == nullptr || s->count() == 0 || s->auditioning() || state_.session_held || state_.x_mode
	    || quantize_.running()) {
		return false;
	}
	if (!on) {
		base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
	}
	else if (ports_->note_row_edits != nullptr) {
		for (const std::optional<services::EditPress>& p : s->presses()) {
			if (p) {
				// The repeat shown; nothing changes.
				services::show_note_repeats(ports_->note_row_edits->change_note_repeat(project::RowAddress{p->row}, 0));
				break;
			}
		}
	}
	return true;
}

bool InstrumentClipScene::held_vertical(int8_t offset, const UiContext& ctx) {
	services::NoteEditSession* s = session();
	if (s == nullptr || s->count() == 0 || ctx.held.has(ButtonId::XEnc)) {
		return false;
	}
	if (ctx.held.has(ButtonId::YEnc)) {
		// Notes held and nothing else, or in the note-row editor notes held whatever else is going on
		const bool row_editor = s->owner() == services::NoteSurface::MENU_NOTE_ROW;
		if ((row_editor || (!s->auditioning() && !state_.session_held)) && ports_->note_row_edits != nullptr) {
			for (const std::optional<services::EditPress>& p : s->presses()) {
				if (p) {
					services::show_note_repeats(
					    ports_->note_row_edits->change_note_repeat(project::RowAddress{p->row}, offset));
					break;
				}
			}
		}
		return true;
	}
	if (ctx.shift) {
		const bind::ClipRowFacts* facts = ports_->clip_rows;
		const std::optional<bind::ClipScreenFacts> screen =
		    clip_ && facts != nullptr ? facts->screen(*clip_) : std::nullopt;
		if (screen && !screen->kit && screen->scale_mode && !s->auditioning() && !state_.session_held
		    && ports_->note_writes != nullptr) {
			const auto held = s->note_targets();
			const std::optional<bind::SemitoneMove> move = ports_->note_writes->move_by_semitone(
			    std::span{held.begin(), held.end()}, static_cast<int8_t>(std::clamp<int32_t>(offset, -1, 1)));
			if (move) {
				services::show_error(move->error);
				if (move->shown) {
					services::show_note_code(s->readout(), *move->shown);
				}
			}
			return true;
		}
		return false;
	}
	return false;
}

bool InstrumentClipScene::held_select(int8_t offset) {
	// Only notes held, nothing else: the X mode turns the select encoder to the presets.
	services::NoteEditSession* s = session();
	if (s == nullptr || s->count() == 0 || s->auditioning() || state_.session_held || state_.x_mode) {
		return false;
	}
	if (ports_->note_edits != nullptr) {
		if (const std::optional<project::NoteParam> param = s->readout().probability_or_iterance(offset)) {
			const auto targets = s->note_targets();
			services::turn_notes(*ports_->note_edits, *s, targets,
			                     {.param = *param, .offset = offset, .through_custom = false});
		}
	}
	return true;
}

} // namespace deluge::ui::scenes::instrument_clip
