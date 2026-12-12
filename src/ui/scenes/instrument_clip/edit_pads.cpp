/// @file
/// @brief The instrument clip scene's edit pads and the encoders that edit the held notes.
///
/// | Held | Input | Arm |
/// |---|---|---|
/// | nothing, or presses | edit pad down on an empty square | `NoteWrites::press_square` places a note (a pitch's row
/// made first); the press is held | | nothing, or presses | edit pad down on a note or a blurred square | the press is
/// held on its notes, to delete on a short release | | X | edit pad down on the empty square after a note | that note
/// is lengthened through the square | | one press on the row, held long enough | an edit pad down to its right |
/// `NoteWrites::press_tail`: the held note's tail to that square | | a press | its release | the notes removed when it
/// was alone on its row, short and untouched; otherwise the instrument's default velocity becomes the note's | |
/// presses | horizontal turn | the held notes' velocity; with X held, a nudge (`NoteWrites::nudge_held`) and its popup
/// | | presses | vertical turn with Y held | the held row's note repeat | | presses on a scale-mode melodic clip |
/// vertical turn with SHIFT held | `NoteWrites::move_by_semitone` | | presses | select turn | the held notes'
/// probability or iterance |
///
/// A press refused by the gate (an audition held, SESSION held) does nothing; a press while every slot is held is
/// still the latest press.

#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "base/notify/notice_queue.h"
#include "music/accidental_display.h"
#include "ui/scenes/instrument_clip/words.h"
#include "ui/scenes/services/note_edit_session.h"

#include <algorithm>
#include <array>
#include <span>
#include <utility>
#include <variant>

namespace deluge::ui::scenes::instrument_clip {

using shell::ButtonId;
using shell::Result;
using shell::UiContext;
using shell::UiEvent;

namespace {

Result repainted() {
	Result r;
	r.handled = true;
	(void)r.actions.push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	return r;
}

void popup(const NotePopup& p) {
	base::notify::notice_text(p.text, base::notify::Notice::Kind::Text, p.popup_type);
}

} // namespace

bool InstrumentClipScene::edit_pads_allowed() const {
	// Legacy's edit-pad modes: none, notes pressed, X held. An audition or SESSION held refuses the press.
	const services::NoteEditSession* s = session();
	return s != nullptr && !s->auditioning() && !state_.session_held;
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
	const int32_t pressed = music::pressed_pitch(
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
	at.row = ports_->note_row_edits->create_row(
	    project::PitchRow{.clip = project::ClipId{clip.clip_id}, .pitch = fact->note});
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
	const std::optional<bind::SquareHold> hold =
	    ports_->note_writes->press_square(*row, start, end, ctx.held.has(ButtonId::XEnc));
	if (hold) {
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
		ports_->note_holds->release(y, s->count() == 0);
	}
}

Result InstrumentClipScene::edit_pad(const UiEvent& event, const UiContext& ctx) {
	const services::NoteEditSession* s = session();
	const bool on = event.velocity != 0;
	if (on && s != nullptr && (!s->auditioning() || !s->row_edited()) && ports_->root_views != nullptr
	    && ports_->root_views->menu_shortcut_pad(event.x, event.y, true)) {
		return repainted();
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
	if (!ctx.held.has(ButtonId::XEnc)) {
		if (!s->turns_blocked(services::TurnAxis::HORIZONTAL) && ports_->note_edits != nullptr) {
			const auto targets = s->note_targets();
			ports_->note_edits->change_notes(targets, {.param = project::NoteParam::VELOCITY, .offset = offset});
		}
		return true;
	}
	nudge(offset);
	return true;
}

bool InstrumentClipScene::held_x_button(bool on) {
	const services::NoteEditSession* s = session();
	if (s == nullptr || s->count() == 0 || s->auditioning() || state_.session_held) {
		return false;
	}
	if (on) {
		nudge(0);
	}
	else {
		base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
	}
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
	const std::optional<bool> moved = ports_->note_writes->nudge_held(offset);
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

bool InstrumentClipScene::held_vertical(int8_t offset, const UiContext& ctx) {
	services::NoteEditSession* s = session();
	if (s == nullptr || s->count() == 0 || ctx.held.has(ButtonId::XEnc)) {
		return false;
	}
	if (ctx.held.has(ButtonId::YEnc)) {
		if (!s->auditioning() && !state_.session_held && ports_->note_row_edits != nullptr) {
			for (const std::optional<services::EditPress>& p : s->presses()) {
				if (p) {
					ports_->note_row_edits->change_note_repeat(project::RowAddress{p->row}, offset);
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
			(void)ports_->note_writes->move_by_semitone(std::span{held.begin(), held.end()},
			                                            static_cast<int8_t>(std::clamp<int32_t>(offset, -1, 1)));
			return true;
		}
		return false;
	}
	return false;
}

bool InstrumentClipScene::held_select(int8_t offset, const UiContext& ctx) {
	// Only notes held, nothing else: X held turns the select encoder to the presets.
	services::NoteEditSession* s = session();
	if (s == nullptr || s->count() == 0 || s->auditioning() || state_.session_held || ctx.held.has(ButtonId::XEnc)) {
		return false;
	}
	bind::AutomationEdits* edits = ports_->automation_edits;
	if (edits != nullptr && ports_->note_edits != nullptr) {
		if (const std::optional<project::NoteParam> param = edits->probability_or_iterance(offset)) {
			const auto targets = s->note_targets();
			ports_->note_edits->change_notes(targets, {.param = *param, .offset = offset, .through_custom = false});
		}
	}
	return true;
}

} // namespace deluge::ui::scenes::instrument_clip
