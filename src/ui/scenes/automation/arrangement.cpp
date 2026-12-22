/// @file
/// @brief The arrangement context's own parts: the tracks' sidebar (each row's status pad and audition pad, the
///        arranger's), and its frame, the screen following the play cursor.

#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "ui/scenes/automation/automation_scene.h"

#include "ui/scenes/automation/context.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/track_audition.h"
#include "ui/scenes/services/clip_launch.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/automation.h"

import std.compat;

namespace deluge::ui::scenes::automation {

namespace {

using shell::Result;
using shell::UiContext;
using shell::UiEvent;
using Hold = services::ClipLaunch::ArrangerHold;

constexpr uint8_t kStatusColumn = static_cast<uint8_t>(views::grid::kAutomationColumns);
constexpr uint8_t kAuditionColumn = kStatusColumn + 1;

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

} // namespace

Hold AutomationScene::arranger_hold(uint8_t y) const {
	if (track_audition_) {
		// A row auditioned: another row's status pad mutes; its own does nothing.
		return track_audition_->y == y ? Hold::OWN_AUDITION : Hold::AUDITION;
	}
	const services::NoteEditSession* s = session();
	const bool pressed = s != nullptr && (s->count() != 0 || s->auditioning());
	if (x_holding_) {
		// X_ENC held alone is the solo hold.
		return pressed ? Hold::OTHER : Hold::SOLO_BUTTON;
	}
	return pressed ? Hold::OTHER : Hold::NOTHING;
}

Result AutomationScene::track_pad(const UiEvent& event, const UiContext& ctx) {
	const bind::ArrangementRows* rows = ports_ != nullptr ? ports_->arrangement : nullptr;
	if (rows == nullptr || event.x > kAuditionColumn) {
		return handled();
	}
	// The VU meter on takes the sidebar's pads.
	if (ports_->automation_arrangement != nullptr && ports_->automation_arrangement->vu_meter_on()) {
		return handled();
	}
	const bool on = event.velocity != 0;
	const auto on_screen = rows->rows_on_screen();
	const std::optional<project::TrackId> track = event.y < on_screen.size() ? on_screen[event.y] : std::nullopt;
	if (event.x == kStatusColumn) {
		if (!track) {
			return handled();
		}
		return launch_.track_status_pad(*track, on, ctx, {.arranger = arranger_hold(event.y)}) ? repainted()
		                                                                                       : handled();
	}
	// The audition column: the overview's only, and no press in the record-arming view.
	if (mode() != Mode::Overview || (on && arming())) {
		return handled();
	}
	bind::TrackAudition* audition = ports_->track_audition;
	if (!on) {
		if (track_audition_ && track_audition_->y == event.y) {
			end_track_audition();
			return repainted();
		}
		return handled();
	}
	if (track_audition_) {
		// Another row's audition takes over the one held.
		end_track_audition();
	}
	else if (!idle() || x_holding_) {
		return handled();
	}
	if (!track || audition == nullptr) {
		return handled();
	}
	const std::vector<bind::ArrangementTrack> tracks = rows->tracks();
	const auto found = std::ranges::find(tracks, *track, &bind::ArrangementTrack::track);
	track_audition_ = TrackAuditionHold{
	    .track = *track,
	    .y = event.y,
	    .kind = found != tracks.end() ? found->kind : project::TrackKind::SYNTH,
	    .screen = ports_->automation_arrangement != nullptr ? ports_->automation_arrangement->track_screen(*track)
		                                                    : bind::TrackScreen{},
	    .pressed_ms = ctx.now_ms,
	};
	audition->begin_audition(*track);
	audition->point_knobs(*track);
	if (ports_->automation_arrangement != nullptr) {
		ports_->automation_arrangement->row_audition_changed(true);
	}
	return repainted();
}

void AutomationScene::end_track_audition() {
	const std::optional<TrackAuditionHold> held = std::exchange(track_audition_, std::nullopt);
	if (!held || ports_ == nullptr) {
		return;
	}
	if (ports_->track_audition != nullptr) {
		ports_->track_audition->end_audition(held->track);
	}
	if (ports_->automation_arrangement != nullptr) {
		ports_->automation_arrangement->row_audition_changed(false);
	}
	// The knobs back on the song.
	if (ports_->session_edits != nullptr) {
		ports_->session_edits->focus_clip(std::nullopt);
	}
}

Result AutomationScene::record_button(bool on, const UiContext& ctx) {
	if (context_.caps().timeline != Timeline::Arrangement) {
		return Result::unhandled();
	}
	// SAVE counts at RECORD's press alone, as the arranger reads it: a release always ends the hold.
	if ((!on || !ctx.held.has(shell::ButtonId::Save)) && on != launch_.arming().record_down()) {
		const bool was = arming();
		(void)launch_.record_button(on, ctx);
		arming_follows(was);
	}
	return Result::unhandled();
}

void AutomationScene::arming_tick(uint32_t now_ms) {
	const bool was = arming();
	// Not during a record count-in, a mode of its own in `main`, whose timer opened the view from no mode.
	(void)launch_.tick(now_ms, launch_.arming().record_down() && !track_audition_ && !bind::engine_mode_active(ports_));
	// RECORD's 500 ms come once: held into an audition, they open no arming view later.
	if (const std::optional<uint32_t> due = launch_.next_due_ms();
	    due && !launch_.arming_view() && static_cast<int32_t>(now_ms - *due) >= 0) {
		launch_.end_arming_view();
	}
	arming_follows(was);
}

void AutomationScene::arming_follows(bool was) {
	if (arming() == was) {
		return;
	}
	publish_mode();
}

void AutomationScene::follow_tick() {
	if (context_.caps().timeline != Timeline::Arrangement || ports_ == nullptr
	    || ports_->automation_arrangement == nullptr) {
		return;
	}
	ports_->automation_arrangement->arrangement_frame();
}

} // namespace deluge::ui::scenes::automation
