/// @file
/// @brief The session scene's grid layout: a track a column, a section a row; the mode column (Launch, Edit, the loop
///        pads), the section column, the pads' launch, selection and copy, and the selected clip's pulse.

#include "project/arrangement.h"
#include "project/clip_address.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/launch_actions.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/session/session_scene.h"

import std.compat;

#include "ui/scenes/services/global_controls.h"

#include "base/notify/notice_queue.h"
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.grid.grid_cell;
import deluge.ui.widgets.grid.mode_column;
import deluge.ui.widgets.grid.selection_pulse;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace deluge::ui::scenes::session {

namespace {

using shell::ButtonId;
using shell::Result;
using shell::UiContext;
using shell::UiEvent;
using widgets::grid::GridMode;

/// @brief The mode column, the second sidebar column.
constexpr uint8_t kModeColumn = kSectionColumn;
/// @brief The grid's section column, the first sidebar column.
constexpr uint8_t kGridSectionColumn = kStatusColumn;
/// @brief The pulse: its period, the blend's ends and steps (legacy's `kPulseRate`, `kMinProgress`, `kMaxProgress*`,
///        `kBlendOffset*`).
constexpr uint32_t kPulseMs = 50;
constexpr int32_t kMinProgress = 1;
constexpr int32_t kMaxProgressFull = (65535 / 100) * 60;
constexpr int32_t kMaxProgressDim = 1000;
constexpr int32_t kBlendOffsetFull = 50 * 60;
constexpr int32_t kBlendOffsetDim = 50;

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

} // namespace

std::optional<uint32_t> SessionScene::grid_track_at(uint8_t x) const {
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return std::nullopt;
	}
	const auto tracks = f->grid_tracks();
	const int32_t index = x + f->grid_scroll_x();
	if (index < 0 || index >= std::ssize(tracks)) {
		return std::nullopt;
	}
	return tracks[index];
}

int32_t SessionScene::grid_section_at(uint8_t y) const {
	const bind::SessionFacts* const f = facts();
	const int32_t section = (kRows - 1 - y) + (f != nullptr ? f->grid_scroll_y() : 0);
	return section >= 0 && section < project::kMaxNumSections ? section : -1;
}

std::optional<bind::SessionClipFact> SessionScene::grid_clip_at(uint8_t x, uint8_t y) const {
	const std::optional<uint32_t> track = grid_track_at(x);
	const int32_t section = grid_section_at(y);
	if (!track || section < 0) {
		return std::nullopt;
	}
	return facts()->clip_at(*track, static_cast<uint8_t>(section));
}

void SessionScene::grid_default_mode() {
	if (const bind::SessionFacts* f = facts()) {
		switch (f->grid_settings().default_mode) {
		case bind::GridSettings::DefaultMode::Launch:
			grid_mode_selected_ = GridMode::Launch;
			break;
		case bind::GridSettings::DefaultMode::Edit:
			grid_mode_selected_ = GridMode::Edit;
			break;
		case bind::GridSettings::DefaultMode::Selection:
			break;
		}
	}
}

void SessionScene::grid_end_press() {
	grid_first_.reset();
	grid_second_.reset();
	end_held_clip();
}

void SessionScene::restart_pulse(project::ClipAddress clip) {
	// Legacy's `gridSelectClipForPulsing`: the clip drawn dark until the pulse's first step.
	pulse_clip_ = clip;
	pulse_progress_ = kMinProgress;
	pulse_forward_ = true;
	pulse_colour_ = gfx::Color{};
}

void SessionScene::grid_select(project::ClipAddress clip, const UiContext& ctx) {
	restart_pulse(clip); // the progress restarts; the pulse's timer keeps its phase, as legacy's does
	hold(HeldClip{.clip = clip,
	              .x = grid_first_ ? grid_first_->x : uint8_t{0},
	              .y = grid_first_ ? grid_first_->y : uint8_t{0},
	              .since_ms = ctx.now_ms,
	              .with_shift = ctx.shift});
}

void SessionScene::grid_toggle_arming(project::ClipAddress clip, bool immediate, const UiContext& ctx) {
	bind::LaunchActions* const launch = ports_->launch;
	if (launch == nullptr) {
		return;
	}
	if (x_enc_held_) {
		launch->solo(clip, immediate);
		return;
	}
	if (immediate) {
		launch->toggle(clip, true);
		return;
	}
	if (launch_.arming_view()) {
		launch->toggle_record_arm(clip);
		return;
	}
	if (!held_ && ctx.held.has(ButtonId::Record)) {
		launch->toggle_record_arm(clip);
		return;
	}
	launch->toggle(clip, false);
}

Result SessionScene::grid_pad(uint8_t x, uint8_t y, bool on, const UiContext& ctx) {
	const bind::SessionFacts* const f = facts();
	if (f == nullptr || ports_->launch == nullptr) {
		return handled();
	}
	if (x == kModeColumn) {
		const bind::GridSettings settings = f->grid_settings();
		if (on) {
			// The song menu's MIDI learn keeps what is pressed: its pads learn as they go.
			if (!learning_from_menu_) {
				grid_end_press();
			}
			grid_mode_used_ = false;
			switch (y) {
			case widgets::grid::kLaunchModeRow:
				grid_mode_ = GridMode::Launch;
				break;
			case widgets::grid::kEditModeRow:
				grid_mode_ = GridMode::Edit;
				break;
			default:
				break;
			}
			if (settings.loop_pads && (y == widgets::grid::kLoopRow || y == widgets::grid::kLayeringRow)) {
				ports_->launch->loop_command(y == widgets::grid::kLayeringRow);
			}
		}
		else {
			if (settings.default_mode == bind::GridSettings::DefaultMode::Selection) {
				if (!grid_mode_used_) {
					grid_mode_selected_ = grid_mode_;
				}
			}
			else {
				grid_default_mode();
			}
			grid_mode_ = grid_mode_selected_;
		}
		return repaint();
	}
	// A press on a row that is no section (past either end of the sections) does nothing; releases still go through,
	// and macro pads do not follow the sections (main's `gridHandlePads`).
	if (on && grid_mode_ != GridMode::Macros && grid_section_at(y) < 0) {
		return handled();
	}
	grid_mode_used_ = true;
	if (grid_mode_ == GridMode::Macros) {
		return macros_pad(x, y, on);
	}
	if (learning()) {
		if (const Result r = learn_grid_pad(x, y, on); r.handled) {
			return r;
		}
	}
	if (grid_mode_ == GridMode::Launch) {
		return grid_launch_pad(x, y, on, ctx);
	}
	return grid_edit_pad(x, y, on, ctx);
}

Result SessionScene::grid_section_pad(uint8_t y, bool on, const UiContext& ctx) {
	const int32_t section = grid_section_at(y);
	if (section < 0) {
		return handled();
	}
	bind::LaunchActions* const launch = ports_->launch;
	const bind::GridSettings settings = facts()->grid_settings();
	if (grid_mode_ == GridMode::Edit) {
		// The Edit mode edits the held section's repeats at once; its release arms nothing.
		if (on) {
			launch_.hold_section(static_cast<uint8_t>(section), ctx.now_ms, true);
		}
		else {
			(void)launch_.release_section();
		}
		return repaint();
	}
	if (on) {
		if (ctx.shift) {
			launch->start_section(static_cast<uint8_t>(section), true);
		}
		else if (settings.green_selection) {
			launch_.hold_section(static_cast<uint8_t>(section), ctx.now_ms, false);
		}
		else {
			launch->start_section(static_cast<uint8_t>(section), false);
		}
	}
	else if (const std::optional<services::ClipLaunch::HeldSection> held = launch_.release_section();
	         held && !held->editing_repeats) {
		launch->arm_section(held->section);
	}
	return repaint();
}

Result SessionScene::grid_launch_pad(uint8_t x, uint8_t y, bool on, const UiContext& ctx) {
	const bind::SessionFacts* const f = facts();
	bind::SessionEdits* const e = edits();
	if (f->arrangement_playing()) {
		if (on && !held_ && !launch_.held_section()) {
			ports_->launch->switch_to_session();
		}
		return repaint();
	}
	if (x == kGridSectionColumn) {
		return grid_section_pad(y, on, ctx);
	}
	const std::optional<bind::SessionClipFact> clip = grid_clip_at(x, y);
	if (!clip) {
		if (on) {
			const std::optional<uint32_t> track = grid_track_at(x);
			const bind::GridSettings settings = f->grid_settings();
			if (grid_first_ && !grid_second_) {
				// A clip held, then an empty pad: the clip is copied there on this pad's release.
				if (held_) {
					held_->release_acts = false;
				}
				grid_second_ = Press{.x = x, .y = y};
				show_copy_clips();
				return repaint();
			}
			const bool recording = f->screen().recording;
			if (!held_ && track && settings.empty_pads_unarm && (!recording || !settings.empty_pads_create_rec)) {
				for (const bind::SessionClipFact& c : f->clips()) {
					if (c.output_id == *track) {
						if (c.active) {
							ports_->launch->toggle(c.clip, ctx.shift);
						}
						else {
							ports_->launch->disarm(c.clip);
						}
					}
				}
				return repaint();
			}
			if (!held_ && !track && idle()) {
				grid_first_ = Press{.x = x, .y = y};
				if (!open_new_track_picker(x, y, /*enter=*/false)) {
					grid_end_press();
				}
				return repaint();
			}
			if (!held_ && track && e != nullptr) {
				grid_first_ = Press{.x = x, .y = y};
				if (const auto made = e->create_clip_in_track(*track, static_cast<uint8_t>(grid_section_at(y))); made) {
					// Playing and recording, with the setting on, the new clip launches too.
					if (f->session_playing() && recording && settings.empty_pads_create_rec) {
						ports_->launch->toggle(*made, ctx.shift);
					}
					grid_select(*made, ctx);
					// A clip just made is selected, not launched, by its pad's release.
					held_->release_acts = false;
					base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
				}
				return repaint();
			}
		}
		else if (grid_second_ && grid_second_->x == x && grid_second_->y == y && grid_first_ && held_ && e != nullptr) {
			grid_copy(x, y);
			return repaint();
		}
		return handled();
	}
	if (!f->grid_settings().green_selection) {
		if (on) {
			grid_toggle_arming(clip->clip, ctx.shift, ctx);
		}
		return repaint();
	}
	if (on) {
		if (ctx.shift) {
			grid_toggle_arming(clip->clip, true, ctx);
			return repaint();
		}
		if (!grid_first_) {
			grid_first_ = Press{.x = x, .y = y};
			grid_select(clip->clip, ctx);
			return repaint();
		}
		grid_toggle_arming(clip->clip, ctx.shift, ctx);
		return repaint();
	}
	if (grid_first_ && grid_first_->x == x && grid_first_->y == y) {
		if (held_ && held_->release_acts && ctx.now_ms - held_->since_ms < kShortPressMs) {
			grid_toggle_arming(clip->clip, false, ctx);
		}
		grid_end_press();
	}
	return repaint();
}

Result SessionScene::grid_edit_pad(uint8_t x, uint8_t y, bool on, const UiContext& ctx) {
	if (x == kGridSectionColumn) {
		return grid_section_pad(y, on, ctx);
	}
	bind::SessionEdits* const e = edits();
	const std::optional<bind::SessionClipFact> clip = grid_clip_at(x, y);
	if (on) {
		if (!grid_first_) {
			grid_first_ = Press{.x = x, .y = y};
			std::optional<project::ClipAddress> pressed = clip ? std::optional{clip->clip} : std::nullopt;
			if (!pressed) {
				// An empty pad on a track makes a clip there and holds it; on the column after the last track, New Clip
				// Type chooses what the new track's clip will be (no track before it: the press ends).
				const std::optional<uint32_t> track = grid_track_at(x);
				if (!track) {
					if (!open_new_track_picker(x, y, /*enter=*/true)) {
						grid_end_press();
					}
					return repaint();
				}
				if (e == nullptr) {
					return repaint();
				}
				if (const auto made = e->create_clip_in_track(*track, static_cast<uint8_t>(grid_section_at(y))); made) {
					pressed = *made;
				}
			}
			if (pressed) {
				grid_select(*pressed, ctx);
			}
			return repaint();
		}
		if (!grid_second_) {
			// A second pad: the first is copied there on its release.
			if (held_) {
				held_->release_acts = false;
			}
			grid_second_ = Press{.x = x, .y = y};
			show_copy_clips();
		}
		return repaint();
	}
	if (grid_first_ && grid_first_->x == x && grid_first_->y == y) {
		// A tap on a clip, nothing pressed beside it: into the clip.
		if (held_ && held_->release_acts && ctx.now_ms - held_->since_ms < kShortPressMs) {
			grid_first_.reset();
			grid_second_.reset();
			enter_held_clip();
			return repaint();
		}
		grid_end_press();
		return repaint();
	}
	if (grid_second_ && grid_second_->x == x && grid_second_->y == y && grid_first_ && held_ && e != nullptr) {
		grid_copy(x, y);
	}
	return repaint();
}

namespace {

/// @brief New Clip Type's options, as legacy's window words them, and the kinds they make.
constexpr std::array<std::string_view, 5> kNewTrackOptions{"Audio", "Synth", "Kit", "MIDI", "CV"};
constexpr std::array<project::TrackKind, 5> kNewTrackKinds{project::TrackKind::AUDIO, project::TrackKind::SYNTH,
                                                           project::TrackKind::KIT, project::TrackKind::MIDI_OUT,
                                                           project::TrackKind::CV};

uint8_t option_of(project::TrackKind kind) {
	for (uint8_t i = 0; i < kNewTrackKinds.size(); ++i) {
		if (kNewTrackKinds[i] == kind) {
			return i;
		}
	}
	return 1; // a synth
}

} // namespace

bool SessionScene::open_new_track_picker(uint8_t x, uint8_t y, bool enter) {
	const bind::SessionFacts* const f = facts();
	if (f == nullptr || x == 0 || !grid_track_at(static_cast<uint8_t>(x - 1)) || edits() == nullptr) {
		return false;
	}
	const uint8_t option = option_of(f->new_track_kind(last_created_));
	picker_ = NewTrackPicker{.enter = enter,
	                         .x = x,
	                         .y = y,
	                         .section = static_cast<uint8_t>(grid_section_at(y)),
	                         .option = option,
	                         .first = option};
	picker_row_ = {};
	picker_footer_ = {};
	blink_restart_ = true; // the option's LED and BACK start blinking
	return true;
}

Result SessionScene::picker_event(const UiEvent& event, const UiContext& ctx) {
	NewTrackPicker& p = *picker_;
	switch (event.kind) {
	case UiEvent::Kind::Encoder:
		if (event.encoder == widgets::core::EncoderRole::Select) {
			// `ContextMenu::selectEncoderAction`: stopped at either end; the first row follows as legacy's does.
			const int32_t next = p.option + event.delta;
			if (next < 0 || next >= static_cast<int32_t>(kNewTrackOptions.size())) {
				return handled();
			}
			const bool was_on_first = p.option == p.first;
			const uint8_t old = p.option;
			p.option = static_cast<uint8_t>(next);
			if (p.option < p.first) {
				p.first = p.option;
			}
			else if (event.delta >= 0 && !was_on_first) {
				p.first = old;
			}
			blink_restart_ = true;
			return repaint();
		}
		return handled();
	case UiEvent::Kind::Button:
	case UiEvent::Kind::EncoderButton:
		if (!event.on) {
			return handled();
		}
		switch (event.button) {
		case ButtonId::SelectEnc:
			choose_new_track(kNewTrackKinds[p.option], /*released=*/false, ctx);
			return repaint();
		case ButtonId::Synth:
			choose_new_track(project::TrackKind::SYNTH, false, ctx);
			return repaint();
		case ButtonId::Kit:
			choose_new_track(project::TrackKind::KIT, false, ctx);
			return repaint();
		case ButtonId::Midi:
			choose_new_track(project::TrackKind::MIDI_OUT, false, ctx);
			return repaint();
		case ButtonId::Cv:
			choose_new_track(project::TrackKind::CV, false, ctx);
			return repaint();
		case ButtonId::Back:
			// Backed out: nothing is made, and the press ends.
			picker_.reset();
			grid_end_press();
			return repaint();
		default:
			return handled();
		}
	case UiEvent::Kind::Pad:
		// The pad that opened it, let go: the option shown is made, and the press ends.
		if (!event.on && event.x == p.x && event.y == p.y) {
			choose_new_track(kNewTrackKinds[p.option], /*released=*/true, ctx);
			return repaint();
		}
		return handled();
	default:
		return handled();
	}
}

void SessionScene::choose_new_track(project::TrackKind kind, bool released, const UiContext& ctx) {
	const NewTrackPicker p = *picker_;
	picker_.reset();
	bind::SessionEdits* const e = edits();
	const bind::SessionFacts* const f = facts();
	if (e == nullptr || f == nullptr) {
		return;
	}
	PendingGridTrack pending{.enter = p.enter,
	                         .x = p.x,
	                         .y = p.y,
	                         .section = p.section,
	                         .released = released,
	                         .shift = ctx.shift,
	                         .kind = kind};
	for (const bind::SessionClipFact& c : f->clips()) {
		pending.tracks_before.push_back(c.output_id);
	}
	const auto made = e->create_grid_track(kind, p.section);
	if (made) {
		last_created_ = kind;
		land_grid_track(*made, p.enter, ctx.shift, p.x, p.y);
		if (released) {
			grid_end_press();
		}
		return;
	}
	if (made.error() == bind::EditRefusal::Pending) {
		pending_grid_track_ = std::move(pending);
		return;
	}
	grid_end_press(); // nothing made: the press ends (`createGridNewTrackClip`'s refusal)
}

void SessionScene::land_grid_track(project::ClipAddress clip, bool enter, bool shift, uint8_t x, uint8_t y) {
	bind::LaunchActions* const launch = ports_ != nullptr ? ports_->launch : nullptr;
	bind::SessionEdits* const e = edits();
	const bind::SessionFacts* const f = facts();
	if (launch == nullptr || e == nullptr || f == nullptr) {
		return;
	}
	restart_pulse(clip);
	if (enter) {
		launch->toggle(clip, true); // a new track starts playing at once
	}
	else if (f->session_playing() && f->screen().recording && f->grid_settings().empty_pads_create_rec) {
		launch->toggle(clip, shift);
	}
	// Launch's select cancels a popup up (`display->cancelPopup`); Edit's removes it quietly, as the track's name
	// replaces it.
	if (!enter) {
		base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
	}
	grid_first_ = Press{.x = x, .y = y};
	hold(HeldClip{.clip = clip, .x = x, .y = y, .since_ms = now_ms_, .release_acts = enter});
}

void SessionScene::show_copy_clips() {
	base::notify::Notice n{.kind = base::notify::Notice::Kind::Text, .persistent = true};
	constexpr std::string_view kText = "COPY CLIPS";
	std::copy_n(kText.data(), kText.size(), n.text);
	(void)base::notify::notices().push(n);
}

void SessionScene::grid_copy(uint8_t x, uint8_t y) {
	// The held clip copied to the second pad's place (legacy's `gridClonePad`), "COPIED" when it lands.
	if (const auto copy =
	        edits()->clone_clip(held_->clip, bind::ClipPlace{.track = grid_track_at(x),
	                                                         .section = static_cast<uint8_t>(grid_section_at(y))});
	    copy) {
		// The copy is the song's current clip now: the held screen follows it, and the pulse restarts on it.
		held_->clip = *copy;
		restart_pulse(*copy);
		base::notify::notice_text("COPIED");
	}
	grid_second_.reset();
}

void SessionScene::advance_pulse() {
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return;
	}
	// `selectLayout` and `focusRegained` start it whenever the grid shows with the view current, the clip forgotten
	// and the progress reset until the first step.
	if (!pulse_running_) {
		if (f->grid_layout() && f->frontmost() && !f->transitioning()) {
			stop_pulse();
			pulse_running_ = true;
			pulse_due_ms_ = now_ms_ + kPulseMs;
		}
		return;
	}
	// One step per firing, as
	// `uiTimerManager.setTimer(SELECTED_CLIP_PULSE, kPulseRate)` (`origin/main:src/deluge/gui/ui_timer_manager.h`)
	// re-armed from a firing that comes on time: each step is timed from when the one before it was due, so how often
	// the scene ticks moves no step. A tick far behind (the view was away) takes one step and carries on from now.
	if (static_cast<int32_t>(now_ms_ - pulse_due_ms_) >= 0) {
		pulse_due_ms_ = static_cast<int32_t>(now_ms_ - pulse_due_ms_) < static_cast<int32_t>(kPulseMs)
		                    ? pulse_due_ms_ + kPulseMs
		                    : now_ms_ + kPulseMs;
		pulse_step();
	}
}

void SessionScene::stop_pulse() {
	pulse_running_ = false;
	pulse_clip_.reset();
	pulse_progress_ = kMinProgress;
	pulse_forward_ = true;
	pulse_colour_ = gfx::Color{};
}

void SessionScene::pulse_step() {
	// Legacy's `gridPulseSelectedClip`. It stops once the view is not the current UI, the rows show or the way into a
	// clip animates (`gridCheckForPulseStop`). It steps with no mode up, a clip held or a clip being made
	// (`isUIModeWithinRange(pulseUIModes)`, which no mode passes too), not in the arming view or its arm flash, and
	// only on screen: the song's current clip (the held one, which a copy moves to the copy) becomes the clip drawn in
	// the pulse's colour.
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return;
	}
	if (!f->grid_layout() || !f->frontmost() || f->transitioning()) {
		stop_pulse();
		return;
	}
	const bool controls_mode = controls_ != nullptr && (controls_->holding_load() || controls_->holding_save());
	if (launch_.held_section() || launch_.status_held() || launch_.arming_view() || x_enc_held_ || learning()
	    || controls_mode || picker_) {
		return;
	}
	const std::optional<project::ClipAddress> current = f->current_clip();
	if (!current) {
		return;
	}
	for (const bind::SessionClipFact& c : f->clips()) {
		if (c.clip != *current) {
			continue;
		}
		if (c.output_hue == 0 || (f->arm_flash_on() && c.armed)) {
			return;
		}
		const auto tracks = f->grid_tracks();
		const auto column = std::ranges::find(tracks, c.output_id);
		const int32_t x = static_cast<int32_t>(column - tracks.begin()) - f->grid_scroll_x();
		const int32_t y = (kRows - 1 - c.section) + f->grid_scroll_y();
		if (column == tracks.end() || x < 0 || x >= kMainColumns || y < 0 || y >= kRows) {
			return;
		}
		pulse_clip_ = c.clip;
		const gfx::Color track = gfx::Color::from_hue(c.output_hue);
		const gfx::Color clip =
		    widgets::grid::grid_cell_colour(widgets::grid::GridCell{.track_hue = c.output_hue,
			                                                        .active = c.active,
			                                                        .soloing = c.soloing || c.armed_to_solo,
			                                                        .armed = c.armed,
			                                                        .any_soloing = f->any_soloing(),
			                                                        .pulse = std::nullopt});
		const bool full = clip == track;
		const int32_t ceiling = full ? kMaxProgressFull : kMaxProgressDim;
		const int32_t step = (full ? kBlendOffsetFull : kBlendOffsetDim) * (pulse_forward_ ? 1 : -1);
		pulse_progress_ = std::clamp(pulse_progress_ + step, kMinProgress, ceiling);
		pulse_colour_ = widgets::grid::selection_pulse(clip, track, pulse_progress_);
		if (pulse_progress_ == ceiling || pulse_progress_ == kMinProgress) {
			pulse_forward_ = !pulse_forward_;
		}
		return;
	}
}

} // namespace deluge::ui::scenes::session
