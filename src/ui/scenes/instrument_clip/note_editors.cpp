/// @file
/// @brief The instrument clip scene under the menu's note editor: its edit pads select the notes the editor edits.
///
/// | Input | Arm |
/// |---|---|
/// | pad down on a square with notes | the press held, as an edit pad holds it; the first press of a new selection
///   forgets the remembered notes |
/// | pad down on a square with none, or a pad row with no row | nothing |
/// | a press's release | its square remembered while a note lies at or after it, so the editor's turns edit it after |
///
/// Every press and release leaves the held notes undeleted (the editor selects notes, it does not delete them) and the
/// menu reads its value again.

#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "ui/scenes/services/note_edit_session.h"

namespace deluge::ui::scenes::instrument_clip {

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

} // namespace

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
				if (ports_->note_holds->note_from(held->row, held->pos)) {
					(void)s->remember(*held);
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
	return repainted();
}

} // namespace deluge::ui::scenes::instrument_clip
