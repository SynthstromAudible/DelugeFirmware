/// @file
/// @brief The note editor's velocity fold: every row of the clip in one lane, a kit's while its affect-entire is on,
///        any other clip's while the scene's own flag is (AFFECT ENTIRE toggles it in the note editor).
///
/// A press on a column where a note starts scales every note starting there, in every row whose loop reaches it, by
/// one ratio so the highest takes the pad's velocity; a second press in the held column takes the two pads' midpoint,
/// in another column it ramps the columns between that have a note starting, from the held column's highest to the
/// pad's velocity. A horizontal turn moves each held column's notes a step a detent. A hold is one `NOTE_EDIT` undo
/// step; its presses are the scene's, not `NoteEditSession`'s, and set no UI mode. Velocities are MIDI velocities
/// (1..127); ticks are the clip's.

#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/automation/automation_scene.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "ui/scenes/automation/context.h"
#include "ui/scenes/automation/fold.h"
#include "ui/scenes/automation/value_scale.h"
#include "ui/scenes/automation/velocity.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/velocity_edits.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/automation.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::ui::scenes::automation {

namespace {

using bind::ParamSource;
using shell::Result;
using shell::UiEvent;

Result repainted() {
	Result r;
	r.handled = true;
	(void)r.actions.push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	return r;
}

constexpr bool kit_source(ParamSource source) {
	return source == ParamSource::KitRow || source == ParamSource::KitAffectEntire;
}

/// @brief The fold's columns, each built from every row's bar in it.
class ColumnSink final : public bind::FoldBars {
public:
	void add(const bind::FoldBar& bar) override {
		if (bar.x < columns.size()) {
			columns[bar.x].add(bar);
		}
	}
	std::array<FoldColumn, bind::kVelocityColumns> columns{};
};

} // namespace

bool AutomationScene::folded() const {
	if (mode() != Mode::Note) {
		return false;
	}
	if (kit_source(context_.owner.source)) {
		return context_.owner.source == ParamSource::KitAffectEntire;
	}
	return folded_melodic_;
}

size_t AutomationScene::fold_press_count() const {
	return static_cast<size_t>(std::ranges::count_if(fold_presses_, [](const auto& p) { return p.has_value(); }));
}

std::optional<std::array<FoldColumn, bind::kVelocityColumns>> AutomationScene::fold_columns() const {
	if (ports_ == nullptr || ports_->velocity_facts == nullptr || !context_.clip) {
		return std::nullopt;
	}
	ColumnSink sink;
	ports_->velocity_facts->fold_bars(*context_.clip, sink);
	return sink.columns;
}

Result AutomationScene::toggle_fold() {
	// As a kit's own toggle, only with nothing held: no press, no audition and not the horizontal encoder's button.
	if (!idle() || x_holding_ || !context_.clip || ports_ == nullptr) {
		return repainted();
	}
	// Nothing held means no note press of the session's: only the fold's end.
	end_fold_presses();
	if (kit_source(context_.owner.source)) {
		if (ports_->clip_edits == nullptr) {
			return repainted();
		}
		ports_->clip_edits->set_affect_entire(*context_.clip, context_.owner.source != ParamSource::KitAffectEntire);
	}
	else {
		folded_melodic_ = !folded_melodic_;
	}
	// `main`'s toggle ends with `blinkShortcuts`, which leaves the running shortcut blink on its phase.
	refresh();
	Result r = repainted();
	(void)r.actions.push_back(shell::Action{
	    .kind = shell::Action::Kind::Popup,
	    .surface = shell::SurfaceRole::Main,
	    .popup_string =
	        static_cast<uint16_t>(folded() ? l10n::String::STRING_FOR_FOLD : l10n::String::STRING_FOR_UNFOLD)});
	return r;
}

Result AutomationScene::fold_pad(const UiEvent& event) {
	if (event.velocity != 0) {
		// The horizontal encoder's button held blocks a new press; a release still ends its press.
		if (!x_holding_) {
			fold_press(event.x, event.y);
		}
	}
	else {
		fold_release(event.x, event.y);
	}
	return repainted();
}

void AutomationScene::fold_press(uint8_t x, uint8_t y) {
	NoteEditor* editor = note_editor();
	if (editor == nullptr || !context_.clip || ports_ == nullptr || ports_->velocity_facts == nullptr
	    || ports_->velocity_edits == nullptr) {
		return;
	}
	const bind::FoldLayout layout = ports_->velocity_facts->fold_layout(*context_.clip, window());
	if (layout.past_end[x]) {
		return;
	}
	const std::optional<std::array<FoldColumn, bind::kVelocityColumns>> columns = fold_columns();
	// A column where no note starts has no notes to set: the press holds nothing.
	if (!columns || !(*columns)[x].step_velocity()) {
		return;
	}
	auto* const free = std::ranges::find_if(fold_presses_, [](const auto& p) { return !p.has_value(); });
	if (free == fold_presses_.end()) {
		return;
	}
	// A single press already held combines with this one.
	std::optional<FoldPress> first;
	if (fold_press_count() == 1) {
		first = *std::ranges::find_if(fold_presses_, [](const auto& p) { return p.has_value(); });
	}
	*free = FoldPress{.x = x, .y = y, .pos = layout.starts[x], .end = layout.starts[x + 1]};
	const auto step = [&](uint8_t column) {
		return bind::FoldStep{.clip = *context_.clip, .pos = layout.starts[column], .end = layout.starts[column + 1]};
	};

	if (first && first->x != x) {
		// Another column: a ramp over the columns between where a note starts.
		const VelocityRamp ramp{first->x, (*columns)[first->x].step_velocity().value_or(0), x, velocity_for_row(y)};
		// A fixed array, not a vector: a vector's growth divides by the element's size.
		std::array<bind::ScaledStep, bind::kVelocityColumns> steps{};
		size_t count = 0;
		for (uint8_t i = ramp.left_x(); i <= ramp.right_x(); ++i) {
			if ((*columns)[i].step_velocity()) {
				steps[count++] = {.step = step(i)};
			}
		}
		for (size_t i = 0; i < count; ++i) {
			steps[i].highest = ramp.at(i, count);
		}
		ports_->velocity_edits->ramp_steps(std::span{steps.data(), count});
		editor->ramp = ramp;
		return;
	}
	// The pad's velocity, or with a press held in the same column the two pads' midpoint.
	const uint8_t velocity = first ? velocity_midpoint(y, first->y) : velocity_for_row(y);
	ports_->velocity_edits->scale_step(step(x), velocity);
	editor->shown = velocity;
}

void AutomationScene::fold_release(uint8_t x, uint8_t y) {
	auto* const held =
	    std::ranges::find_if(fold_presses_, [&](const auto& p) { return p.has_value() && p->x == x && p->y == y; });
	if (held == fold_presses_.end()) {
		return;
	}
	if (fold_press_count() == 1) {
		// The last release ends the hold; the screen draws the default velocity again.
		end_fold_presses();
		return;
	}
	held->reset();
}

void AutomationScene::end_fold_presses() {
	const bool any = fold_press_count() != 0;
	fold_presses_ = {};
	if (any && ports_ != nullptr && ports_->velocity_edits != nullptr) {
		ports_->velocity_edits->end_step();
	}
	if (NoteEditor* editor = note_editor(); any && editor != nullptr) {
		*editor = NoteEditor{};
	}
}

void AutomationScene::fold_nudge(int8_t offset) {
	if (!context_.clip || ports_ == nullptr || ports_->velocity_edits == nullptr) {
		return;
	}
	std::optional<uint8_t> shown;
	for (size_t i = 0; i < fold_presses_.size(); ++i) {
		const std::optional<FoldPress>& press = fold_presses_[i];
		if (!press) {
			continue;
		}
		// Two pads held in one column move it once.
		const auto earlier = std::span{fold_presses_}.first(i);
		if (std::ranges::any_of(earlier, [&](const auto& p) { return p.has_value() && p->x == press->x; })) {
			continue;
		}
		const std::optional<uint8_t> highest =
		    ports_->velocity_edits->nudge_step({.clip = *context_.clip, .pos = press->pos, .end = press->end}, offset);
		if (highest) {
			shown = std::max(shown.value_or(0), *highest);
		}
	}
	if (NoteEditor* editor = note_editor(); editor != nullptr && shown) {
		editor->ramp.reset();
		editor->shown = shown;
	}
}

views::grid::AutomationGrid::Fold AutomationScene::present_fold() const {
	views::grid::AutomationGrid::Fold d{};
	if (ports_ == nullptr || ports_->velocity_facts == nullptr || !context_.clip) {
		return d;
	}
	const bind::FoldLayout layout = ports_->velocity_facts->fold_layout(*context_.clip, window());
	const std::optional<std::array<FoldColumn, bind::kVelocityColumns>> columns = fold_columns();
	for (size_t x = 0; x < views::grid::kAutomationColumns; ++x) {
		if (layout.past_end[x]) {
			d.undefined.columns.set(x);
		}
		if (!columns) {
			continue;
		}
		for (uint8_t y = 0; y < views::grid::kAutomationRows; ++y) {
			d.pads[x][y] = (*columns)[x].pad(y).value_or(RGB{});
		}
	}
	return d;
}

} // namespace deluge::ui::scenes::automation
