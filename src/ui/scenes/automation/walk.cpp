/// @file
/// @brief The select encoder over the overview and the param editor: a turn walks the owner's params in legacy's order
///        (`AutomationFacts::walk`), five at a time with SHIFT, and a push opens the clip's (or the song's) menu with
///        the selection cleared.

#include "ui/scenes/automation/automation_scene.h"

#include "gui/l10n/strings.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/transport.h"
#include "ui/scenes/services/note_edit_session.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <vector>

namespace deluge::ui::scenes::automation {

namespace {

using shell::ButtonId;
using shell::Result;
using shell::UiContext;

/// @brief SHIFT held multiplies a select turn by this.
constexpr int32_t kShiftStride = 5;

Result handled() {
	Result r;
	r.handled = true;
	return r;
}

Result repainted() {
	Result r = handled();
	(void)r.actions.push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	return r;
}

/// @brief @p value modulo @p size, in 0..size-1 whatever its sign. The A9 has no integer divide, so the quotient comes
///        from the FPU and is fixed up by one step either way.
constexpr size_t wrapped(int32_t value, size_t size) {
	const auto n = static_cast<int32_t>(size);
	auto q = static_cast<int32_t>(static_cast<double>(value) / static_cast<double>(n));
	int32_t r = value - (q * n);
	if (r < 0) {
		r += n;
	}
	else if (r >= n) {
		r -= n;
	}
	return static_cast<size_t>(r);
}
static_assert(wrapped(-1, 3) == 2 && wrapped(7, 3) == 1 && wrapped(-10, 4) == 2 && wrapped(-4, 4) == 0);

} // namespace

std::optional<size_t> walk_index(size_t size, std::optional<size_t> from, int32_t offset) {
	if (size == 0 || offset == 0) {
		return std::nullopt;
	}
	// From nothing selected (or a param the walk does not hold) a right turn enters at the first param, a left one at
	// the last, the rest of the turn stepping on from there.
	if (!from) {
		return wrapped(offset > 0 ? offset - 1 : offset, size);
	}
	return wrapped(static_cast<int32_t>(*from) + offset, size);
}

Result AutomationScene::select_turn(int8_t detents, const UiContext& ctx) {
	if (detents == 0) {
		return handled();
	}
	const int32_t offset = ctx.shift ? int32_t{detents} * kShiftStride : int32_t{detents};
	// A MIDI clip's gold knob held on the overview: the turn chooses that knob's CC.
	bind::ClipScreen* screen = ports_ != nullptr ? ports_->clip_screen : nullptr;
	if (screen != nullptr && screen->selecting_midi_cc()) {
		screen->turn_midi_cc(static_cast<int8_t>(offset), ctx.held.has(ButtonId::SelectEnc));
		return handled();
	}
	// An arrangement row's audition held: the walk waits.
	if (track_audition_) {
		return handled();
	}
	// The note editor's turn is its own (probability and iterance).
	if (mode() == Mode::Note) {
		return note_select_turn(detents, ctx);
	}
	const bind::AutomationFacts* f = facts();
	if (f == nullptr || ports_->automation_selection == nullptr) {
		return handled();
	}
	const std::vector<project::ParamTarget> walk = f->walk(context_.owner);
	std::optional<size_t> from;
	if (const std::optional<project::ParamAddress> lane = lane_address()) {
		const auto at = std::ranges::find(walk, lane->target());
		if (at != walk.end()) {
			from = static_cast<size_t>(std::distance(walk.begin(), at));
		}
	}
	const std::optional<size_t> to = walk_index(walk.size(), from, offset);
	if (!to) {
		return handled();
	}
	// The pads held or selected stay with the editor as it moves to the next lane.
	const PadSelection kept = param_editor() != nullptr ? param_editor()->selection : PadSelection{};
	const std::optional<uint8_t> kept_middle = param_editor() != nullptr ? param_editor()->middle_y : std::nullopt;
	ports_->automation_selection->select_param(context_.owner, walk[*to], std::nullopt);
	refresh();
	if (ParamEditor* editor = param_editor()) {
		editor->selection = kept;
		editor->middle_y = kept_middle;
	}
	restart_blink();
	return repainted();
}

Result AutomationScene::select_push(bool on, const UiContext& ctx) {
	if (ctx.shift) {
		// SHIFT + SELECT: the settings, past the editor's pad selection, ended.
		if (on && pad_selection_mode_) {
			pad_selection_mode_ = false;
			if (ParamEditor* editor = param_editor()) {
				editor->selection = std::monostate{};
				editor->middle_y.reset();
			}
		}
		return Result::unhandled();
	}
	const services::NoteEditSession* s = session();
	const bool pressed = s != nullptr && s->count() != 0;
	// A press with nothing held (or pad selection's held pad): the selection cleared, then the menu.
	const bool opens = idle() || (pressed && pad_selection_mode_ && !s->auditioning());
	if (!on || !opens) {
		return handled();
	}
	to_overview();
	// `main`'s `initParameterSelection` unsets the toggles' blink timers, and no `blinkShortcuts` follows the push.
	toggle_blinks_off_ = true;
	Result r = repainted();
	if (ports_->transport != nullptr && ports_->transport->recording() == bind::TransportRecording::ARRANGEMENT) {
		(void)r.actions.push_back(
		    shell::Action{.kind = shell::Action::Kind::Popup,
		                  .surface = shell::SurfaceRole::Main,
		                  .popup_string = static_cast<uint16_t>(l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT)});
		return r;
	}
	if (ports_->clip_screen != nullptr) {
		(void)ports_->clip_screen->open_menu({.arrangement = context_.caps().menu_root == MenuRoot::Song,
		                                      .note_editor = pressed && context_.kind == ContextKind::InstrumentClip});
	}
	return r;
}

} // namespace deluge::ui::scenes::automation
