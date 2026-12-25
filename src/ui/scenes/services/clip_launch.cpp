#include "ui/scenes/services/clip_launch.h"

#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/launch_actions.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/shell/profile.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "ui/shell/scene.h"

import std.compat;

import deluge.base.text.number_format;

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
	if (arming_view()) {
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
		arming().open(ctx.now_ms);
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
	if (arming_view()) {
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
			arming().open(ctx.now_ms);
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
		if (held_section_ || arming_view() || status_held_) {
			return false;
		}
		if (ctx.shift) {
			if (!launch->cycle_clip_section(clip)) {
				(void)base::notify::notice_popup(static_cast<uint16_t>(std::to_underlying(
				                                     deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT)),
				                                 0, false);
			}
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
	                                         : "Repeats: " + deluge::base::text::int_text(repeats);
	base::notify::Notice n{.kind = base::notify::Notice::Kind::Text, .persistent = facts.grid_layout()};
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
	return arming().record_button(on, ctx.now_ms);
}

bool ClipLaunch::tick(uint32_t now_ms, bool record_held) {
	bool repaint = false;
	if (held_section_ && !held_section_->editing_repeats && now_ms - held_section_->since_ms >= kSectionHoldMs) {
		begin_repeats();
		repaint = true;
	}
	if (arming().tick(now_ms, record_held)) {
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
	if (const std::optional<uint32_t> arming_due = arming().next_due_ms()) {
		sooner(*arming_due);
	}
	return due;
}

void ClipLaunch::release_all() {
	held_section_.reset();
	arming().reset();
	status_held_ = false;
	consumed_clip_release_ = false;
}

} // namespace deluge::ui::scenes::services
