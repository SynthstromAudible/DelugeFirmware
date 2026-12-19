#include "ui/scenes/services/auditions.h"
#include "base/notify/notice_queue.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/bind/ports/note_holds.h"
#include "ui/scenes/services/note_code_notice.h"
#include "ui/scenes/services/note_edit_session.h"
import std.compat;

namespace deluge::ui::scenes::services {

namespace {

/// @return The selected row's display row, 0 with none selected (the row a press compares with to tell a change).
[[nodiscard]] uint8_t selected_y(const NoteEditSession& session) {
	const std::optional<SelectedRow> selected = session.selected_row();
	return selected ? selected->y : 0;
}

} // namespace

AuditionOutcome Auditions::press(const bind::AuditionPress& press) {
	const bind::AuditionFacts facts = voices_->facts(press.clip);
	voices_->prepare(press.clip, !press.on && session_->row_edited());
	const bool active = voices_->make_active(press.clip);
	const bind::AuditionTarget target = voices_->target(press.clip, press.y, active);
	if (!target.found) {
		return {};
	}
	AuditionOutcome out{.found = true};
	out.result.drum_changed = facts.kit && target.drum_changed;
	if (press.on && facts.synth && facts.range_picker) {
		voices_->range_follow(press.clip, press.y);
	}
	if (active && facts.record) {
		if (press.on) {
			voices_->record(press.clip, press.y, press.velocity.value_or(facts.default_velocity), facts.count_in);
		}
		else {
			voices_->record(press.clip, press.y, std::nullopt, false);
		}
	}
	if (press.on) {
		start(press, facts, target, out);
	}
	else {
		finish(press, target);
	}
	voices_->render_sidebar(1U << press.y);
	out.note_code = !press.note_editor && press.on;
	out.alert_session = !active && press.on;
	return out;
}

void Auditions::start(const bind::AuditionPress& press, const bind::AuditionFacts& facts,
                      const bind::AuditionTarget& target, AuditionOutcome& out) {
	const uint8_t velocity = press.velocity.value_or(facts.default_velocity);
	const uint8_t selected_before = selected_y(*session_);
	// Held even when silent, so its pad lights.
	voices_->hold(press.clip, press.y);
	const bool row_changed = !facts.kit && selected_y(*session_) != selected_before;
	out.result.row_changed = row_changed;

	// A sequenced row playing keeps its note: the audition does not override it.
	bool silent = target.sequenced && facts.clock_active;
	if (!silent) {
		if (press.silent || facts.y_encoder_held || facts.quantizing) {
			voices_->preview(false);
			silent = true;
		}
		else if (!session_->silent()) {
			voices_->preview(true);
			voices_->sound(press.clip, press.y, velocity, 0);
			session_->set_row_velocity(press.y, velocity);
		}
	}
	if (silent) {
		session_->set_silent(true);
		reassess_all(press.clip);
	}
	voices_->enter_auditioning();
	const bool note_code = !press.note_editor;
	if (note_code) {
		name(press.clip, press.y);
	}
	voices_->pressed(press.clip, press.y, row_changed);
	// Again after a kit's drum selection, which redraws the screen.
	if (note_code) {
		name(press.clip, press.y);
	}
}

void Auditions::finish(const bind::AuditionPress& press, const bind::AuditionTarget& target) {
	if (session_->auditioned_rows()[press.y]) {
		const bool sounding = session_->row_velocity(press.y).has_value();
		session_->audition_release(press.y);
		voices_->let_go(press.clip, press.y, false);
		session_->set_row_velocity(press.y, std::nullopt);
		// A sequenced row keeps its note, unless it drones: its sustain goes to the sequence.
		if (sounding && (!target.sequenced || target.droning)) {
			voices_->silence(press.clip, press.y);
		}
	}
	// A row edit's popup goes with the release.
	base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
	some_ended(press.clip, !press.keep_row);
	voices_->close_row_edits();
}

void Auditions::show(const bind::AuditionPress& press, const AuditionOutcome& done, bool again) {
	if (done.note_code && again) {
		name(press.clip, press.y);
	}
}

void Auditions::name(project::ClipAddress clip, uint8_t y) {
	show_shown(session_->readout(), voices_->shown(clip, y));
}

std::optional<AuditionVelocity> Auditions::velocity(project::ClipAddress clip, uint8_t y) {
	const bind::AuditionFacts facts = voices_->facts(clip);
	uint32_t sum = 0;
	uint32_t count = 0;
	AuditionVelocity out{};
	if (session_->auditioned_rows()[y] && !session_->silent()) {
		sum += facts.default_velocity;
		++count;
	}
	bool held = false;
	for (const std::optional<EditPress>& p : session_->presses()) {
		held = held || (p.has_value() && p->y == y);
	}
	// Stopped, the clip can always be made active.
	if (facts.stopped && held && voices_->make_active(clip)) {
		for (const std::optional<EditPress>& p : session_->presses()) {
			if (p.has_value() && p->y == y) {
				sum += p->velocity;
				++count;
				out.sync_length = p->length;
			}
		}
	}
	if (count == 0) {
		return std::nullopt;
	}
	// Through the FPU: the A9 has no integer divide.
	out.velocity = static_cast<uint8_t>(static_cast<double>(sum) / static_cast<double>(count));
	return out;
}

void Auditions::reassess(project::ClipAddress clip, uint8_t y) {
	const std::optional<AuditionVelocity> now = velocity(clip, y);
	const std::optional<uint8_t> next = now ? std::optional{now->velocity} : std::nullopt;
	const std::optional<uint8_t> was = session_->row_velocity(y);
	if (next == was) {
		return;
	}
	if (was) {
		voices_->silence(clip, y);
	}
	if (now) {
		voices_->sound(clip, y, now->velocity, now->sync_length);
	}
	session_->set_row_velocity(y, next);
}

void Auditions::reassess_all(project::ClipAddress clip) {
	for (uint8_t y = 0; y < kNoteRowsOnScreen; ++y) {
		reassess(clip, y);
	}
}

void Auditions::some_ended(project::ClipAddress clip, bool reselect) {
	const std::bitset<kNoteRowsOnScreen> held = session_->auditioned_rows();
	for (uint8_t y = 0; y < kNoteRowsOnScreen; ++y) {
		if (held[y]) {
			// The lowest row still held is named and selected, in place of the one let go.
			if (reselect) {
				name(clip, y);
				voices_->select(clip, y);
			}
			return;
		}
	}
	session_->set_silent(false);
	voices_->auditions_ended();
	// The note's popup goes with the auditions, unless the automation view's held pads keep it.
	const std::optional<NoteSurface> owner = session_->owner();
	const bool automation_holds =
	    (owner == NoteSurface::AUTOMATION_NOTES || owner == NoteSurface::AUTOMATION_PARAMS) && session_->count() != 0;
	if (!automation_holds && session_->readout().up()) {
		base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
	}
}

void Auditions::cancel_all(project::ClipAddress clip) {
	session_->end_auditions();
	for (uint8_t y = 0; y < kNoteRowsOnScreen; ++y) {
		voices_->let_go(clip, y, false);
	}
	reassess_all(clip);
	voices_->auditions_cancelled();
}

void Auditions::cut_to_one(project::ClipAddress clip) {
	const uint8_t keep = selected_y(*session_);
	const std::bitset<kNoteRowsOnScreen> held = session_->auditioned_rows();
	for (uint8_t y = 0; y < kNoteRowsOnScreen; ++y) {
		if (y != keep && held[y]) {
			session_->audition_release(y);
			voices_->let_go(clip, y, true);
		}
	}
	reassess_all(clip);
}

} // namespace deluge::ui::scenes::services
