/// @file
/// @brief The session scene's MIDI learn (held LEARN, or the song menu's) and the song menu's macros mode.

#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/bind/ports/session_macros.h"
#include "ui/scenes/session/session_scene.h"

#include "project/setting_group.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/services/midi_learn.h"
import std.compat;
import deluge.ui.widgets.grid.mode_column;
import deluge.ui.shell.scene;

namespace deluge::ui::scenes::session {

namespace {

using shell::Result;
using widgets::grid::GridMode;

[[nodiscard]] Result handled() {
	Result r;
	r.handled = true;
	return r;
}

[[nodiscard]] Result repaint() {
	Result r = handled();
	(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	return r;
}

/// @brief The grid's section column.
constexpr uint8_t kGridSectionColumn = kStatusColumn;

} // namespace

bool SessionScene::learning() const {
	return learn_ != nullptr && learn_->active();
}

bool SessionScene::learn_flash() const {
	return learn_ != nullptr && learn_->flash_on();
}

bool SessionScene::learning(const services::LearnTarget& target) const {
	if (learn_ == nullptr || target.kind == services::LearnKind::NONE) {
		return false;
	}
	const services::LearnTarget& held = learn_->pressed();
	return held.kind == target.kind && held.mapping == target.mapping;
}

bool SessionScene::enter_midi_learn() {
	if (learn_ == nullptr || (!idle() && !learning())) {
		return false;
	}
	learning_from_menu_ = true;
	mode_before_learn_ = grid_mode_;
	grid_mode_ = GridMode::Launch;
	// The guard is passed (no other mode up): the service is told so now, not as the last event left it.
	learn_->set_other_mode_active(false);
	learn_->begin();
	return true;
}

void SessionScene::exit_midi_learn() {
	learning_from_menu_ = false;
	if (learn_ != nullptr) {
		learn_->end();
	}
	grid_mode_ = mode_before_learn_;
}

void SessionScene::enter_macros_config() {
	const bind::SessionFacts* const f = facts();
	if (f == nullptr || edits() == nullptr) {
		return;
	}
	grid_before_macros_ = f->grid_layout();
	edits()->show_layout(true);
	grid_mode_ = GridMode::Macros;
}

void SessionScene::exit_macros_config() {
	const bind::SessionFacts* const f = facts();
	if (f == nullptr || edits() == nullptr) {
		return;
	}
	// Legacy's `selectSpecificLayout`: the default mode, the presses forgotten, and the layout switched back only if
	// it differs (the switch's own scroll then).
	grid_default_mode();
	grid_end_press();
	grid_mode_ = grid_mode_selected_;
	if (f->grid_layout() != grid_before_macros_) {
		edits()->set_layout(grid_before_macros_);
	}
}

std::optional<uint8_t> SessionScene::selected_macro() const {
	return selected_macro_ >= 0 ? std::optional{static_cast<uint8_t>(selected_macro_)} : std::nullopt;
}

Result SessionScene::learn_rows_pad(uint8_t x, uint8_t y, bool on) {
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return handled();
	}
	// While the arrangement plays the sidebar hands playback to the session only from no mode: learn takes nothing.
	if (x >= kMainColumns && f->arrangement_playing()) {
		return handled();
	}
	const std::optional<bind::SessionClipFact> clip = clip_on_row(y);
	if (!clip) {
		return handled();
	}
	if (x == kStatusColumn) {
		learn_->thing_pressed(services::LearnTarget::clip(clip->clip), on);
		return repaint();
	}
	if (x == kSectionColumn) {
		learn_->thing_pressed(services::LearnTarget::section(clip->section), on);
		return repaint();
	}
	// A main pad: an audio track's input selector at the press; an instrument's input, press and release.
	if (clip->audio && !on) {
		return handled();
	}
	return learn_track_input(*clip, on);
}

Result SessionScene::learn_grid_pad(uint8_t x, uint8_t y, bool on) {
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return handled();
	}
	if (grid_mode_ == GridMode::Edit) {
		// The Edit mode's section column edits repeats under learn as without it.
		if (x == kGridSectionColumn) {
			return Result::unhandled();
		}
		if (const std::optional<bind::SessionClipFact> clip = grid_clip_at(x, y)) {
			return learn_track_input(*clip, on);
		}
		return handled();
	}
	// The Launch mode: a press while the arrangement plays hands playback over, as without learn.
	if (on && f->arrangement_playing()) {
		return Result::unhandled();
	}
	if (x == kGridSectionColumn) {
		if (const int32_t section = grid_section_at(y); section >= 0) {
			learn_->thing_pressed(services::LearnTarget::section(static_cast<uint8_t>(section)), on);
		}
		return repaint();
	}
	const std::optional<bind::SessionClipFact> clip = grid_clip_at(x, y);
	if (!clip) {
		return handled();
	}
	// The song menu's learn takes a clip's launch; held LEARN its track's input.
	if (learning_from_menu_) {
		learn_->thing_pressed(services::LearnTarget::clip(clip->clip), on);
		return repaint();
	}
	return learn_track_input(*clip, on);
}

Result SessionScene::learn_track_input(const bind::SessionClipFact& clip, bool on) {
	if (!clip.audio) {
		learn_->thing_pressed(services::LearnTarget::instrument_input(clip.output_id), on);
		return repaint();
	}
	// An audio track has no MIDI input: its audio input selector opens over the session, held LEARN ending.
	if (!on || ports_ == nullptr) {
		return handled();
	}
	if (!learning_from_menu_) {
		learn_->end();
	}
	menu::MenuContext ctx{};
	ctx.ports = *ports_;
	ctx.model = model_;
	ctx.is_audio_clip = true;
	ctx.addresses.clip = clip.clip;
	ctx.addresses.track = project::TrackAddress{.output_id = clip.output_id};
	context_menu::context_menu_scene().open(ctx);
	context_menu::context_menu_scene().grey_rows(rows_not_showing(project::TrackId{clip.output_id}));
	Result r = handled();
	(void)r.actions.try_push_back(
	    shell::Action{.kind = shell::Action::Kind::Push,
		              .id = shell::SceneId{.kind = context_menu::kContextMenuSceneKind,
		                                   .arg = static_cast<uint16_t>(context_menu::DescriptorId::AudioSource)}});
	return r;
}

Result SessionScene::macros_pad(uint8_t x, uint8_t y, bool on) {
	bind::SessionMacros* const macros = ports_ != nullptr ? ports_->macros : nullptr;
	if (x == kGridSectionColumn) {
		macro_pads_held_[y] = on;
		if (on) {
			selected_macro_ = selected_macro_ == static_cast<int8_t>(y) ? int8_t{-1} : static_cast<int8_t>(y);
			grid_first_.reset();
		}
		return repaint();
	}
	if (selected_macro_ < 0 || !on || macros == nullptr) {
		return handled();
	}
	const auto slot = static_cast<uint8_t>(selected_macro_);
	// The first press on a clip assigns the slot to it; the same pad again steps the slot's kind on.
	if (!grid_first_ || grid_first_->x != x || grid_first_->y != y) {
		const std::optional<bind::SessionClipFact> clip = grid_clip_at(x, y);
		if (!clip) {
			grid_first_.reset();
			return repaint();
		}
		grid_first_ = Press{.x = x, .y = y};
		macros->assign_clip(slot, clip->clip);
	}
	else {
		macros->cycle_kind(slot);
	}
	return repaint();
}

} // namespace deluge::ui::scenes::session
