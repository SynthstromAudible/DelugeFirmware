/// @file
/// @brief The automation scene's note editor over one row's velocities, and the instrument clip's sidebar it is
///        entered from: a row auditioned, then the velocity shortcut.
///
/// A pad's row presses `velocity_for_row(y)`. A press on an empty square adds a note at that velocity; on a square
/// whose highest velocity lies in the pad's row it holds the note to delete on a tap; otherwise it sets the note's
/// velocity, or scales a blurred square's notes so their highest takes it. A second press in the held column takes
/// the two pads' midpoint; in another column it ramps the head and blurred squares between from the held column's
/// highest to the pad's velocity. Each hold is one `NOTE_EDIT` undo step, its presses `NoteEditSession`'s.
/// Velocities are MIDI velocities (1..127); ticks are the clip's.

#include "base/notify/notice_queue.h"
#include "project/device_settings.h"
#include "project/features.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/automation/context.h"
#include "ui/scenes/automation/value_scale.h"
#include "ui/scenes/automation/velocity.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/note_edits.h"
#include "ui/scenes/bind/ports/note_holds.h"
#include "ui/scenes/bind/ports/note_row_edits.h"
#include "ui/scenes/bind/ports/note_writes.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/ports/velocity_edits.h"
#include "ui/scenes/services/auditions.h"
#include "ui/scenes/services/clip_notices.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/note_code_notice.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_turns.h"
#include "ui/scenes/services/quantize_gesture.h"
#include "ui/scenes/services/row_edit_notices.h"

import std.compat;
import deluge.ui.widgets.grid.columns;
import deluge.ui.views.grid.automation;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace deluge::ui::scenes::automation {

namespace {

using bind::ParamSource;
using shell::ButtonId;
using shell::Result;
using shell::UiContext;
using shell::UiEvent;

/// @brief The sidebar's mute-pad column.
constexpr uint8_t kMuteX = 16;
using bind::kVelocityShortcut;
/// @brief How long a select turn's probability or iterance popup stays up after the last turn.
constexpr uint32_t kProbabilityPopupMs = 500;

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

bool kit_source(ParamSource source) {
	return source == ParamSource::KitRow || source == ParamSource::KitAffectEntire;
}

/// @brief The press a square holds: its note, or a blurred square's span.
services::EditPress press_on(const bind::VelocitySquare& square, uint8_t x, uint8_t y, uint32_t now_ms) {
	const bool blurred = square.kind == bind::SquareKind::Blurred;
	return services::EditPress{
	    .x = x,
	    .y = y,
	    .row = square.notes.row,
	    .kind = blurred ? services::PressKind::BLURRED_SQUARE : services::PressKind::NOTE,
	    .pos = blurred ? square.start : square.notes.pos,
	    .length = blurred ? square.width : square.note_length,
	    .first_note = blurred ? std::optional{square.first_note} : std::nullopt,
	    .delete_on_release = true,
	    .delete_on_scroll = true,
	    .pressed_ms = now_ms,
	};
}

} // namespace

std::optional<services::SelectedRow> AutomationScene::selected_row() const {
	const services::NoteEditSession* s = session();
	return s != nullptr ? s->selected_row() : std::nullopt;
}

void AutomationScene::make_selected_row() {
	if (mode() != Mode::Note || folded() || context_.kind != ContextKind::InstrumentClip
	    || kit_source(context_.owner.source) || ports_ == nullptr || ports_->note_row_edits == nullptr) {
		return;
	}
	services::NoteEditSession* s = edit_session();
	const std::optional<services::SelectedRow> selected = selected_row();
	if (s == nullptr || !selected) {
		return;
	}
	const auto* pitch = std::get_if<project::PitchRow>(&selected->row);
	if (pitch == nullptr) {
		return;
	}
	if (const std::optional<project::NoteRowAddress> made =
	        services::made_row(ports_->note_row_edits->create_row(*pitch))) {
		s->select_row(selected->y, *made);
	}
}

bool AutomationScene::remembers_note_editor() const {
	const bind::AutomationFacts* f = facts();
	if (f == nullptr || !context_.allows(Mode::Note) || f->selected(context_.owner)) {
		return false;
	}
	return f->selected_shortcut(context_.owner) == std::optional{kVelocityShortcut};
}

Result AutomationScene::clip_sidebar(const UiEvent& event, const UiContext& ctx) {
	const bool on = event.velocity != 0;
	if (!context_.clip || ports_ == nullptr || ports_->velocity_facts == nullptr) {
		return handled();
	}
	// SCALE held: the sidebar takes no press, as `main`'s mute and audition pads take none in the scale-button mode
	// (`mutePadActionUIModes`, `auditionPadActionUIModes`); their releases still end their holds.
	if (on && scale_pressed_ms_) {
		return handled();
	}
	const project::RowAddress row = ports_->velocity_facts->row_at(*context_.clip, event.y);
	const bool learning = ctx.held.has(ButtonId::Learn);
	if (event.x == kMuteX) {
		if (learning) {
			if (ports_->clip_commands != nullptr) {
				ports_->clip_commands->learn_mute_pad(row, on);
			}
			return handled();
		}
		const bool editing_param = mode() == Mode::Param;
		// `mutePadActionUIModes` names no record count-in.
		if (on && !bind::engine_mode_active(ports_) && ports_->note_row_edits != nullptr) {
			ports_->note_row_edits->mute_pad(row);
		}
		follow_model();
		const auto* const pressed_row = std::get_if<project::NoteRowAddress>(&row);
		if (editing_param && mode() != Mode::Param && pressed_row != nullptr
		    && pressed_row->row != project::NoteRowId{}) {
			// Another drum's mute pad under its row's param editor resets the editor twice, as `main` does: once for
			// the pad's own drum, once for the drum it selects; each reset cancels the popup. A pad on no row only
			// selects no drum, the one reset.
			base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
		}
		return repainted();
	}
	if (learning) {
		if (ports_->clip_commands != nullptr) {
			ports_->clip_commands->learn_audition_pad(row, on);
		}
		return handled();
	}
	if (ctx.held.has(ButtonId::Save)) {
		// A pitch row (a melodic clip) has no kit row to save.
		if (const auto* named = std::get_if<project::NoteRowAddress>(&row);
		    on && named != nullptr && ports_->clip_commands != nullptr) {
			// The browser it opens takes the SAVE hold, so the button's release saves nothing: the hold ended is the
			// one the press was made under, before the browser's guest installs its own controls.
			services::GlobalControls* const holding = controls_;
			if (ports_->clip_commands->save_kit_row(*named) && holding != nullptr) {
				holding->end_load_save_hold();
			}
		}
		return handled();
	}
	return audition(event.y, event.velocity, ctx);
}

Result AutomationScene::audition(uint8_t y, uint8_t velocity, const UiContext& ctx) {
	const bool on = velocity != 0;
	services::NoteEditSession* s = edit_session();
	if (!context_.clip || s == nullptr || ports_->audition_voices == nullptr) {
		return handled();
	}
	const bool notes = mode() == Mode::Note;
	const bool holding = s->count() != 0;
	// A held note keeps its row: another row's audition does nothing while it is held.
	if (on && notes && holding) {
		if (const std::optional<services::SelectedRow> selected = selected_row(); selected && selected->y != y) {
			return handled();
		}
	}
	services::Auditions auditions{*s, *ports_->audition_voices};
	const bind::AuditionPress press{.clip = *context_.clip,
	                                .y = y,
	                                .on = on,
	                                .velocity =
	                                    velocity == bind::kDefaultStrike ? std::nullopt : std::optional{velocity},
	                                .silent = ctx.shift,
	                                .note_editor = notes,
	                                .keep_row = notes && holding};
	const services::AuditionOutcome done = auditions.press(press);
	const bind::AuditionResult result = done.result;
	const bool affect_entire = context_.owner.source == ParamSource::KitAffectEntire;
	if (NoteEditor* editor = note_editor(); notes && editor != nullptr && (result.row_changed || result.drum_changed)) {
		// Another row or drum under the pad: the screen draws again, with the default velocity, and the row's blink
		// starts again, on.
		editor->shown.reset();
		row_blink_.stop();
	}
	if (!notes && result.drum_changed && !affect_entire) {
		// Another drum selected from the overview or the param editor: back to the overview over its row, as `main`'s
		// `initParameterSelection` goes, its popup cancelled before `Auditions::show` draws the drum's name below. Its
		// blinks stop, and none starts again until the next selection's `blinkShortcuts`.
		to_overview();
	}
	if (!on && ports_->clip_commands != nullptr) {
		// The tempo encoder's quantize, if one runs, ends with the last audition let go.
		quantize_.release(*context_.clip, s != nullptr && s->auditioning(), *ports_->clip_commands);
	}
	auditions.show(press, done, /*again=*/true);
	// After the drum's selection, which resets the LEDs.
	if (done.alert_session && controls_ != nullptr) {
		controls_->alert_session(ctx.now_ms);
	}
	follow_model();
	return repainted();
}

Result AutomationScene::enter_note_editor() {
	// A kit under affect-entire opens on its fold.
	if (!context_.allows(Mode::Note) || !context_.clip) {
		return handled();
	}
	services::NoteEditSession* s = edit_session();
	if (s == nullptr || ports_->automation_selection == nullptr) {
		return handled();
	}
	// A kit's selected drum is brought to the selected row.
	if (kit_source(context_.owner.source) && ports_->velocity_facts != nullptr && ports_->note_row_edits != nullptr) {
		if (const std::optional<services::SelectedRow> selected = selected_row()) {
			if (const std::optional<int32_t> scroll =
			        ports_->velocity_facts->scroll_to_selected_drum(*context_.clip, selected->y)) {
				services::show_shown(*s, ports_->note_row_edits->scroll_rows(*context_.clip, *scroll).shown);
			}
		}
	}
	// From the param editor its presses end and the step its presses or knobs opened closes, held or not.
	if (mode() == Mode::Param) {
		end_editor_presses();
		end_editor_hold();
	}
	end_fold_presses();
	base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
	// Out of the param editor before the selection's knob refresh, as `main` clears its param first: the knob
	// indicators go to the knobs' own params, not the lane's.
	pad_selection_mode_ = false;
	editor_ = NoteEditor{};
	row_blink_.stop();
	ports_->automation_selection->select_note_velocity(context_.owner, kVelocityShortcut);
	s->take(services::NoteSurface::AUTOMATION_NOTES);
	restart_blink();
	blink_shortcuts();
	refresh();
	return repainted();
}

Result AutomationScene::note_pad(const UiEvent& event, const UiContext& ctx) {
	if (event.velocity != 0) {
		note_press(event.x, event.y, ctx);
	}
	else {
		note_release(event.x, ctx);
	}
	return repainted();
}

void AutomationScene::note_press(uint8_t x, uint8_t y, const UiContext& ctx) {
	services::NoteEditSession* s = edit_session();
	NoteEditor* editor = note_editor();
	const std::optional<services::SelectedRow> selected = selected_row();
	if (s == nullptr || editor == nullptr || !selected || ports_->velocity_facts == nullptr
	    || ports_->velocity_edits == nullptr || ports_->note_holds == nullptr || ports_->note_writes == nullptr) {
		return;
	}
	// A kit's pad row with no row holds no notes to edit.
	const bool pitch = std::holds_alternative<project::PitchRow>(selected->row);
	if (pitch && kit_source(context_.owner.source)) {
		return;
	}
	const bind::VelocityRow row = ports_->velocity_facts->row_squares(selected->row, window());
	if (row.past_end[x]) {
		return;
	}
	const bind::VelocitySquare& square = row.squares[x];
	const uint8_t velocity = velocity_for_row(y);
	const bool has_notes = square.kind != bind::SquareKind::None;

	// A second press while one note is held: the midpoint in its column, the ramp from another.
	if (has_notes && s->count() == 1) {
		second_press(*s, *editor, row, x, y);
		return;
	}

	if (!has_notes) {
		// An empty square: a note at the pad's velocity, held. The press is held first, so the place joins the
		// hold's step.
		const std::optional<services::PressSlot> slot =
		    s->press({.x = x, .y = selected->y, .pos = square.start, .length = square.width, .pressed_ms = ctx.now_ms});
		if (!slot) {
			return;
		}
		const std::expected<std::optional<bind::PlacedNote>, bind::ErrorCode> place =
		    ports_->note_writes->place(selected->row, square.start, square.width, velocity);
		services::show_error(place);
		const std::optional<bind::PlacedNote> placed = place.value_or(std::nullopt);
		if (!placed) {
			(void)s->release(*slot);
			return;
		}
		services::EditPress& press = s->at(*slot);
		press.row = placed->note.row;
		press.pos = placed->note.pos;
		press.length = square.width;
		press.velocity = placed->velocity;
		press.probability = placed->probability;
		press.iterance = placed->iterance;
		press.fill = placed->fill;
		press.delete_on_scroll = true;
		ports_->note_holds->hold(
		    {.notes = placed->note, .first_note = placed->note.pos, .width = square.width, .y = selected->y});
		editor->held_pad = Column{.x = x, .y = y};
		editor->shown = velocity;
		return;
	}

	services::EditPress press = press_on(square, x, selected->y, ctx.now_ms);
	if (ports_->note_edits != nullptr) {
		press.velocity = ports_->note_edits->velocity(square.notes).value_or(square.highest);
		press.probability = ports_->note_edits->probability(square.notes).value_or(0);
		press.iterance = ports_->note_edits->iterance(square.notes).value_or(project::Iterance{});
		press.fill = ports_->note_edits->fill(square.notes).value_or(project::FillMode::OFF);
	}
	const std::optional<services::PressSlot> slot = s->press(press);
	if (!slot) {
		return;
	}
	ports_->note_holds->hold(
	    {.notes = square.notes, .first_note = square.first_note, .width = square.width, .y = selected->y});
	if (s->count() == 1) {
		editor->held_pad = Column{.x = x, .y = y};
	}
	if (velocity_in_row(square.highest, y)) {
		// The pad on the square's own velocity: held, to delete on a tap. The screen shows the square's highest.
		editor->shown = square.highest;
		return;
	}
	// Otherwise the square takes the pad's velocity: a note outright, a blurred square's notes scaled so their
	// highest takes it.
	services::EditPress& held = s->at(*slot);
	held.delete_on_release = false;
	held.velocity = set_square_velocity(*s, square, velocity).value_or(held.velocity);
	editor->shown = velocity;
}

std::optional<uint8_t> AutomationScene::set_square_velocity(services::NoteEditSession& s,
                                                            const bind::VelocitySquare& square, uint8_t velocity) {
	// The velocity editor draws the value; the readout says only which way mixed notes went.
	if (square.kind == bind::SquareKind::Blurred) {
		const std::optional<bind::ScaledVelocity> scaled = ports_->velocity_edits->scale(square.notes, velocity);
		if (!scaled) {
			return std::nullopt;
		}
		services::show_velocity(s.readout(), scaled->seen, 0, /*value_shown_elsewhere=*/true);
		return scaled->mean;
	}
	if (const std::optional<bind::SeenVelocity> seen = ports_->velocity_edits->set(square.notes, velocity)) {
		services::show_velocity(s.readout(), *seen, 0, /*value_shown_elsewhere=*/true);
	}
	return velocity;
}

void AutomationScene::second_press(services::NoteEditSession& s, NoteEditor& editor, const bind::VelocityRow& row,
                                   uint8_t x, uint8_t y) {
	const bind::VelocitySquare& square = row.squares[x];
	std::optional<services::PressSlot> slot;
	const auto presses = s.presses();
	for (size_t i = 0; i < presses.size(); ++i) {
		if (presses[i].has_value()) {
			slot = static_cast<services::PressSlot>(i);
			break;
		}
	}
	if (!slot) {
		return;
	}
	services::EditPress& first = s.at(*slot);
	if (first.x == x) {
		const uint8_t mid = velocity_midpoint(y, editor.held_pad ? editor.held_pad->y : y);
		// The held press now edits its note: its release keeps it, and sounds the new velocity.
		first.delete_on_release = false;
		first.velocity = set_square_velocity(s, square, mid).value_or(first.velocity);
		editor.shown = mid;
		return;
	}
	const VelocityRamp ramp{first.x, row.squares[first.x].highest, x, velocity_for_row(y)};
	// A fixed array, not a vector: a vector's growth divides by the element's size.
	std::array<bind::ScaledSquare, bind::kVelocityColumns> steps{};
	size_t count = 0;
	for (uint8_t i = ramp.left_x(); i <= ramp.right_x(); ++i) {
		const bind::SquareKind kind = row.squares[i].kind;
		if (kind == bind::SquareKind::Head || kind == bind::SquareKind::Blurred) {
			steps[count++] = {.square = row.squares[i].notes};
		}
	}
	for (size_t i = 0; i < count; ++i) {
		steps[i].highest = ramp.at(i, count);
	}
	ports_->velocity_edits->ramp(std::span{steps.data(), count});
	editor.ramp = ramp;
}

void AutomationScene::note_release(uint8_t x, const UiContext& ctx) {
	services::NoteEditSession* s = edit_session();
	NoteEditor* editor = note_editor();
	const std::optional<services::SelectedRow> selected = selected_row();
	if (s == nullptr || !selected) {
		return;
	}
	const auto presses = s->presses();
	for (size_t i = 0; i < presses.size(); ++i) {
		if (const std::optional<services::EditPress>& p = presses[i];
		    p.has_value() && p->x == x && p->y == selected->y) {
			end_press(static_cast<services::PressSlot>(i), ctx);
			break;
		}
	}
	if (editor != nullptr) {
		// A release draws the screen again: the default velocity.
		editor->shown.reset();
		if (s->count() == 0) {
			editor->ramp.reset();
			editor->held_pad.reset();
		}
	}
}

void AutomationScene::end_press(services::PressSlot slot, const UiContext& ctx) {
	services::NoteEditSession* s = edit_session();
	const std::optional<uint32_t> last_press = s->last_press_ms();
	const bool alone = s->count_on_row(s->at(slot).y) == s->count();
	const std::optional<services::EditPress> released = s->release(slot);
	if (!released) {
		return;
	}
	if (alone && released->delete_on_release && ctx.now_ms - last_press.value_or(0) < services::kEditPadTapMs
	    && ports_->note_writes != nullptr) {
		const bool blurred = released->kind == services::PressKind::BLURRED_SQUARE;
		(void)ports_->note_writes->remove(
		    {.row = released->row, .pos = released->pos, .length = blurred ? released->length : 0});
	}
	const bool last = s->count() == 0;
	if (ports_->note_holds != nullptr) {
		// The probability editor's permanent popup goes with the press.
		base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
		ports_->note_holds->release(released->y, last);
	}
	if (last && ports_->velocity_edits != nullptr) {
		ports_->velocity_edits->end_step();
	}
}

void AutomationScene::end_note_presses(const UiContext& /*ctx*/) {
	services::NoteEditSession* s = edit_session();
	if (s == nullptr) {
		return;
	}
	const auto presses = s->presses();
	for (size_t i = 0; i < presses.size(); ++i) {
		if (!presses[i]) {
			continue;
		}
		const std::optional<services::EditPress> released = s->release(static_cast<services::PressSlot>(i));
		const bool last = s->count() == 0;
		if (released && ports_->note_holds != nullptr) {
			base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
			ports_->note_holds->release(released->y, last);
		}
		if (last && ports_->velocity_edits != nullptr) {
			ports_->velocity_edits->end_step();
		}
	}
	if (NoteEditor* editor = note_editor()) {
		*editor = NoteEditor{};
	}
}

Result AutomationScene::note_select_turn(int8_t offset, const UiContext& ctx) {
	services::NoteEditSession* s = edit_session();
	bind::NoteEdits* notes = ports_ != nullptr ? ports_->note_edits : nullptr;
	if (s == nullptr || notes == nullptr || fold_press_count() != 0) {
		return handled();
	}
	const bool pressed = s->count() != 0;
	const bool auditioning = s->auditioning();
	// Only the held notes alone, or the auditioned row alone, take the turn.
	if (pressed == auditioning) {
		return handled();
	}
	if (pressed) {
		if (const std::optional<project::NoteParam> param = s->readout().probability_or_iterance(offset)) {
			const auto targets = s->note_targets();
			services::turn_notes(*notes, *s, targets, {.param = *param, .offset = offset, .through_custom = false});
		}
	}
	else if (const std::optional<services::SelectedRow> row = selected_row()) {
		if (const std::optional<project::RowParam> param = s->readout().row_probability_or_iterance(offset)) {
			services::turn_row(*notes, *s, row->row, {.param = *param, .offset = offset, .through_custom = false});
		}
	}
	// The popup comes and goes over the screen: a press's velocity stays drawn beneath it, as the view draws nothing
	// when it is taken down.
	probability_popup_until_ms_ = ctx.now_ms + kProbabilityPopupMs;
	return repainted();
}

bool AutomationScene::takes_tempo_turn() const {
	if (mode() != Mode::Note || !context_.clip || ports_ == nullptr || ports_->clip_edits == nullptr
	    || !bind::read_device_flag(ports_->device, project::device_path::feature(project::Feature::QUANTIZE))) {
		return false;
	}
	const services::NoteEditSession* s = session();
	return s != nullptr && (quantize_.running() || s->auditioning());
}

Result AutomationScene::note_tempo(int8_t offset, const UiContext& ctx) {
	const std::optional<project::ClipAddress> clip = context_.clip;
	if (!clip || !takes_tempo_turn()) {
		return Result::unhandled();
	}
	quantize_.tempo_turn(
	    offset, ctx.held.has(ButtonId::TempoEnc) ? services::QuantizeReach::All : services::QuantizeReach::Held, *clip,
	    *edit_session(), timeline_.pos_from_square(1) - timeline_.pos_from_square(0), *ports_->clip_edits,
	    ports_->clip_commands);
	// The pads draw the notes the turn moved
	return repainted();
}

Result AutomationScene::note_horizontal(int8_t offset, const UiContext& ctx) {
	services::NoteEditSession* s = edit_session();
	if (s == nullptr || ports_ == nullptr) {
		return handled();
	}
	const bool pressed = s->count() != 0;
	const bool auditioning = s->auditioning();
	const bool x_held = ctx.held.has(ButtonId::XEnc);
	const std::optional<services::SelectedRow> selected = selected_row();
	// The row rotated: Y_ENC held with nothing else, X_ENC with CLIP, or X_ENC under an audition.
	if ((idle() && ctx.held.has(ButtonId::YEnc)) || (x_held && ctx.held.has(ButtonId::Clip) && !pressed && !auditioning)
	    || (x_held && auditioning && !pressed)) {
		if (selected && ports_->note_row_edits != nullptr) {
			services::show_rotation(ports_->note_row_edits->rotate(selected->row, offset));
		}
		return repainted();
	}
	if (folded() && fold_press_count() != 0) {
		fold_nudge(offset);
		return repainted();
	}
	if (auditioning && !pressed) {
		// The auditioned row's length.
		if (selected && ports_->note_row_edits != nullptr) {
			services::show_row_steps(ports_->note_row_edits->change_length(selected->row, offset, ctx.now_ms));
		}
		return repainted();
	}
	if (pressed && !auditioning) {
		// The held notes' velocities, a step a detent.
		if (!s->turns_blocked(services::TurnAxis::HORIZONTAL) && ports_->note_edits != nullptr) {
			const auto targets = s->note_targets();
			services::turn_notes(*ports_->note_edits, *s, targets,
			                     {.param = project::NoteParam::VELOCITY, .offset = offset});
			// The turn draws the screen again with the default velocity.
			if (NoteEditor* editor = note_editor()) {
				editor->shown.reset();
			}
		}
		return repainted();
	}
	return timeline_horizontal(offset, ctx);
}

views::grid::AutomationGrid::Notes AutomationScene::present_notes() const {
	views::grid::AutomationGrid::Notes d{};
	const std::optional<services::SelectedRow> selected = selected_row();
	if (ports_ == nullptr || ports_->velocity_facts == nullptr || !selected) {
		return d;
	}
	// A kit's pad row with no row shows nothing, nor does a kit with no row selected and affect-entire off.
	const bool no_drum =
	    context_.owner.source == bind::ParamSource::KitRow && context_.owner.owner.kind != project::OwnerId::Kind::DRUM;
	if (no_drum || (std::holds_alternative<project::PitchRow>(selected->row) && kit_source(context_.owner.source))) {
		return d;
	}
	const bind::VelocityRow row = ports_->velocity_facts->row_squares(selected->row, window());
	for (size_t x = 0; x < views::grid::kAutomationColumns; ++x) {
		if (row.past_end[x]) {
			d.undefined.columns.set(x);
			continue;
		}
		const bind::VelocitySquare& square = row.squares[x];
		widgets::grid::NoteSquare kind = widgets::grid::NoteSquare::None;
		switch (square.kind) {
		case bind::SquareKind::Head:
			kind = widgets::grid::NoteSquare::Head;
			break;
		case bind::SquareKind::Tail:
			kind = widgets::grid::NoteSquare::Tail;
			break;
		case bind::SquareKind::Blurred:
			kind = widgets::grid::NoteSquare::Blurred;
			break;
		case bind::SquareKind::None:
			break;
		}
		d.columns[x] = widgets::grid::VelocityData{.velocity = square.highest, .square = kind};
	}
	return d;
}

} // namespace deluge::ui::scenes::automation
