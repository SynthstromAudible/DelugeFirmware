#include "ui/scenes/services/clip_launch.h"

#include "ui/shell/profile.h"

#include "base/notify/notice_queue.h"

#include <algorithm>
#include <string>

namespace deluge::ui::scenes::services {

namespace {

[[nodiscard]] bool held(const shell::UiContext& ctx, shell::ButtonId b) {
	return ctx.held.has(b);
}

} // namespace

bool ClipLaunch::status_pad(project::ClipAddress clip, bool on, const shell::UiContext& ctx, Around around) {
	bind::LaunchActions* const launch = actions();
	if (launch == nullptr || around.learning) {
		return false;
	}
	if (!on) {
		const bool was_held = status_held_;
		status_held_ = false;
		return was_held;
	}
	if (arming_view_) {
		(void)launch->arming_view_press(clip);
		return true;
	}
	if (held_section_) {
		return true; // a section hold owns the sidebar: legacy's status pad does nothing in that mode
	}
	// A clip held keeps legacy's clip-pressed mode whatever X_ENC does after it, and that mode's arm toggles.
	if (around.clip_held) {
		consumed_clip_release_ = true;
		launch->toggle(clip, ctx.shift);
		return true;
	}
	if (held(ctx, shell::ButtonId::XEnc)) {
		consumed_clip_release_ = true;
		launch->solo(clip, ctx.shift);
		return true;
	}
	// RECORD held but the arming view not open yet: the press arms the clip and opens the view at once.
	if (held(ctx, shell::ButtonId::Record)) {
		launch->toggle_record_arm(clip);
		open_arming_view(ctx.now_ms);
		return true;
	}
	status_held_ = true;
	status_clip_ = clip;
	consumed_clip_release_ = true;
	launch->toggle(clip, ctx.shift);
	return true;
}

bool ClipLaunch::track_status_pad(project::TrackId track, bool on, const shell::UiContext& ctx, Around around) {
	bind::LaunchActions* const launch = actions();
	if (launch == nullptr || around.learning || !on) {
		return false;
	}
	if (arming_view_) {
		launch->arm_track(track);
		return true;
	}
	switch (around.arranger) {
	case ArrangerHold::SOLO_BUTTON:
		launch->solo_in_arrangement(track);
		break;
	case ArrangerHold::INSTANCE:
	case ArrangerHold::AUDITION:
		launch->mute_in_arrangement(track);
		break;
	case ArrangerHold::OWN_AUDITION:
	case ArrangerHold::OTHER:
		break;
	case ArrangerHold::NOTHING:
		// RECORD held but the arming view not open yet: the press arms the track and opens the view at once.
		if (held(ctx, shell::ButtonId::Record)) {
			launch->arm_track(track);
			open_arming_view(ctx.now_ms);
		}
		else {
			launch->mute_in_arrangement(track);
		}
		break;
	}
	return true;
}

bool ClipLaunch::section_pad(uint8_t section, project::ClipAddress clip, bool on, const shell::UiContext& ctx,
                             Around around) {
	bind::LaunchActions* const launch = actions();
	if (launch == nullptr || around.learning) {
		return false;
	}
	if (on) {
		if (around.clip_held) {
			consumed_clip_release_ = true;
			return false;
		}
		if (held_section_ || arming_view_ || status_held_) {
			return false;
		}
		if (ctx.shift) {
			launch->cycle_clip_section(clip);
			return true;
		}
		held_section_ = HeldSection{.section = section, .since_ms = ctx.now_ms};
		return false;
	}
	if (held_section_) {
		const HeldSection h = *held_section_;
		held_section_.reset();
		if (!ctx.shift && !h.editing_repeats) {
			launch->arm_section(h.section);
		}
		return true;
	}
	if (around.clip_held) {
		launch->arm_section(section);
	}
	return false;
}

void ClipLaunch::show_repeats() const {
	if (!held_section_ || ports_ == nullptr || ports_->session == nullptr) {
		return;
	}
	const bind::SessionFacts& facts = *ports_->session;
	const int32_t repeats = facts.section(held_section_->section).repeats;
	const std::string text = repeats == -2   ? std::string{"Launch \nexclusively"}
	                         : repeats == -1 ? std::string{"Launch non-\nexclusively"}
	                         : repeats == 0  ? std::string{"Repeats: infinite"}
	                                         : "Repeats: " + std::to_string(repeats);
	base::notify::Notice n{.kind = base::notify::Notice::Kind::Text,
	                       .severity = facts.grid_layout() ? base::notify::Notice::Severity::Warn
	                                                       : base::notify::Notice::Severity::Info};
	const size_t len = std::min(text.size(), sizeof(n.text) - 1);
	std::copy_n(text.data(), len, n.text);
	(void)base::notify::notices().push(n);
}

void ClipLaunch::begin_repeats() {
	if (held_section_) {
		held_section_->editing_repeats = true;
		show_repeats();
	}
}

bool ClipLaunch::select_press() {
	if (!held_section_) {
		return false;
	}
	bind::LaunchActions* const launch = actions();
	if (!held_section_->editing_repeats) {
		begin_repeats();
	}
	else if (launch != nullptr) {
		launch->set_section_repeats(held_section_->section, 0);
		show_repeats();
	}
	return true;
}

bool ClipLaunch::select_turn(int8_t offset) {
	if (!held_section_) {
		return false;
	}
	if (!held_section_->editing_repeats) {
		begin_repeats();
		return true;
	}
	if (bind::LaunchActions* const launch = actions(); launch != nullptr && ports_->session != nullptr) {
		launch->set_section_repeats(held_section_->section,
		                            ports_->session->section(held_section_->section).repeats + offset);
		show_repeats();
	}
	return true;
}

bool ClipLaunch::record_button(bool on, const shell::UiContext& ctx) {
	if (on) {
		record_since_ms_ = ctx.now_ms;
		blink_on_ = true;
		return false;
	}
	record_since_ms_.reset();
	if (!arming_view_) {
		return false;
	}
	arming_view_ = false;
	return true;
}

void ClipLaunch::open_arming_view(uint32_t now_ms) {
	record_since_ms_.reset();
	arming_view_ = true;
	blink_on_ = !blink_on_;
	next_blink_ms_ = now_ms + kArmingBlinkMs;
}

bool ClipLaunch::tick(uint32_t now_ms, bool record_held) {
	bool repaint = false;
	if (held_section_ && !held_section_->editing_repeats && now_ms - held_section_->since_ms >= kSectionHoldMs) {
		begin_repeats();
		repaint = true;
	}
	if (record_since_ms_ && now_ms - *record_since_ms_ >= kArmingViewMs && record_held) {
		open_arming_view(now_ms);
		repaint = true;
	}
	while (arming_view_ && static_cast<int32_t>(now_ms - next_blink_ms_) >= 0) {
		blink_on_ = !blink_on_;
		next_blink_ms_ += kArmingBlinkMs;
		repaint = true;
	}
	return repaint;
}

std::optional<uint32_t> ClipLaunch::next_due_ms() const {
	std::optional<uint32_t> due;
	auto sooner = [&](uint32_t t) {
		if (!due || static_cast<int32_t>(t - *due) < 0) {
			due = t;
		}
	};
	if (held_section_ && !held_section_->editing_repeats) {
		sooner(held_section_->since_ms + kSectionHoldMs);
	}
	if (record_since_ms_) {
		sooner(*record_since_ms_ + kArmingViewMs);
	}
	if (arming_view_) {
		sooner(next_blink_ms_);
	}
	return due;
}

void ClipLaunch::release_all() {
	held_section_.reset();
	record_since_ms_.reset();
	arming_view_ = false;
	status_held_ = false;
	consumed_clip_release_ = false;
}

} // namespace deluge::ui::scenes::services
