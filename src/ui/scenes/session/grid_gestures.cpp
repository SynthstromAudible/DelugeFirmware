/// @file
/// @brief The session scene's grid layout: a track a column, a section a row; the mode column (Launch, Edit, the loop
///        pads), the section column, the pads' launch, selection and copy, and the selected clip's pulse.

#include "ui/scenes/session/session_scene.h"

#include "ui/gfx/grid/palette.h"
#include "ui/widgets/grid/selection_pulse.h"

#include "base/notify/notice_queue.h"

#include <algorithm>
#include <string_view>

namespace deluge::ui::scenes::session {

namespace {

using shell::ButtonId;
using shell::Result;
using shell::UiContext;
using widgets::grid::GridMode;

/// @brief The mode column, the second sidebar column.
constexpr uint8_t kModeColumn = kSectionColumn;
/// @brief The grid's section column, the first sidebar column.
constexpr uint8_t kGridSectionColumn = kStatusColumn;
constexpr uint8_t kMaxSections = 12;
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
	(void)r.actions.push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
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
	return section < kMaxSections ? section : -1;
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
	pulse_colour_ = RGB{};
}

void SessionScene::grid_select(project::ClipAddress clip, const UiContext& ctx) {
	restart_pulse(clip);
	pulse_due_ms_ = ctx.now_ms + kPulseMs;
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
				// An empty pad on a track makes a clip there and holds it.
				const std::optional<uint32_t> track = grid_track_at(x);
				if (!track || e == nullptr) {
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

void SessionScene::show_copy_clips() {
	base::notify::Notice n{.kind = base::notify::Notice::Kind::Text, .severity = base::notify::Notice::Severity::Warn};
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

void SessionScene::pulse_step() {
	// Legacy's `gridPulseSelectedClip`: the held clip (the song's current one, which a copy moves to the copy) pulses,
	// only while held and not in the arming view or its arm flash, and only on screen; it becomes the clip drawn in
	// the pulse's colour.
	const bind::SessionFacts* const f = facts();
	if (f == nullptr || !f->grid_layout() || !held_ || launch_.arming_view()) {
		return;
	}
	for (const bind::SessionClipFact& c : f->clips()) {
		if (c.clip != held_->clip) {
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
		const RGB track = RGB::fromHue(c.output_hue);
		const RGB clip =
		    widgets::grid::grid_cell_colour(widgets::grid::GridCell{.track_hue = c.output_hue,
		                                                            .active = c.active,
		                                                            .soloing = c.soloing || c.armed_to_solo,
		                                                            .armed = c.armed,
		                                                            .any_soloing = f->any_soloing()});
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
