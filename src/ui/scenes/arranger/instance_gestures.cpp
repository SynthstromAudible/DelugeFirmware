/// @file
/// @brief The arranger scene's instance gestures on the main pads: an instance made or held by a press, resized by a
///        second pad, deleted by a tap on its head, entered by a tap on its body, cloned white with SHIFT, and cycled
///        through its track's session clips by SELECT while held.

#include "project/clip_address.h"
#include "project/doc_clip.h"
#include "project/topology/ids.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/arranger/arranger_state.h"
#include "ui/scenes/arranger/results.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/services/track_notices.h"

#include "project/song.h"
#include "ui/gfx/grid/exp_table.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/shell/scene.h"

import std.compat;

namespace deluge::ui::scenes::arranger {

namespace {

using detail::repaint;
using shell::Result;
using shell::UiContext;

/// @brief The length of a new instance with no clip, in the song's ticks at its smallest magnitude: a bar of 16ths.
constexpr int32_t kDefaultInstanceLength = 96;

constexpr int32_t kEarliest = std::numeric_limits<int32_t>::min();
constexpr int32_t kLatest = std::numeric_limits<int32_t>::max();

/// @brief The section a new instance on another track takes its clip from: @p instance's clip's, none for an empty
///        instance or an arrangement-only clip.
[[nodiscard]] std::optional<uint8_t> section_of(const bind::ArrangementInstance& instance) {
	return instance.clip && instance.section != kNoSection ? std::optional{instance.section} : std::nullopt;
}

} // namespace

int32_t ArrangerScene::column_pos(int32_t x) const {
	const bind::ArrangementNavigation nav =
	    rows_port() != nullptr ? rows_port()->navigation() : bind::ArrangementNavigation{};
	return nav.x_scroll + x * static_cast<int32_t>(nav.x_zoom);
}

std::optional<bind::ArrangementInstance> ArrangerScene::instance_now(project::TrackId track,
                                                                     project::InstanceId id) const {
	if (rows_port() == nullptr) {
		return std::nullopt;
	}
	for (const bind::ArrangementInstance& i : rows_port()->instances(track, kEarliest, kLatest)) {
		if (i.instance == id) {
			return i;
		}
	}
	return std::nullopt;
}

std::optional<bind::ArrangementInstance> ArrangerScene::instance_before(project::TrackId track, int32_t end) const {
	if (rows_port() == nullptr) {
		return std::nullopt;
	}
	const std::vector<bind::ArrangementInstance> list = rows_port()->instances(track, kEarliest, end);
	return list.empty() ? std::nullopt : std::optional{list.back()};
}

std::optional<int32_t> ArrangerScene::clip_length(project::ClipId clip) const {
	const project::DocClip* const record =
	    model_ != nullptr ? model_->resolveClip(project::ClipAddress{.clip_id = std::to_underlying(clip)}) : nullptr;
	return record != nullptr ? std::optional{record->loop_length} : std::nullopt;
}

std::optional<project::ClipId> ArrangerScene::clip_from_section(project::TrackId track) const {
	if (!last_.section || session() == nullptr) {
		return std::nullopt;
	}
	std::optional<project::ClipId> any;
	for (const bind::SessionClipFact& c : session()->clips()) {
		if (c.output_id != std::to_underlying(track)) {
			continue;
		}
		const project::ClipId id{c.clip.clip_id};
		if (c.section == *last_.section) {
			return id;
		}
		if (!any) {
			any = id;
		}
	}
	return any;
}

std::optional<project::ClipId> ArrangerScene::clip_for_new_instance(project::TrackId track) {
	// The instance last touched, found again on its track at its position (not by its id): its clip on its own track,
	// or its section on another.
	if (last_.track && last_.pos && rows_port() != nullptr) {
		for (const bind::ArrangementInstance& i : rows_port()->instances(*last_.track, *last_.pos, kLatest)) {
			if (i.pos < *last_.pos) {
				continue;
			}
			if (i.pos != *last_.pos) {
				break;
			}
			if (*last_.track == track) {
				return i.clip_kind == bind::InstanceClip::SESSION ? i.clip : std::nullopt;
			}
			if (!i.clip) {
				return std::nullopt;
			}
			last_.section = section_of(i);
			return clip_from_section(track);
		}
	}
	return clip_from_section(track);
}

void ArrangerScene::touch(project::TrackId track, const bind::ArrangementInstance& instance) {
	last_.track = track;
	last_.instance = instance.instance;
	last_.pos = instance.pos;
	last_.section = section_of(instance);
}

void ArrangerScene::hold_instance(project::TrackId track, const bind::ArrangementInstance& instance, uint8_t x,
                                  uint8_t y, bool on_head, bool release_acts, const UiContext& ctx) {
	blinking_track_.reset();
	names_drawn_ = true;
	held_instance_ = HeldInstance{.track = track,
	                              .instance = instance.instance,
	                              .x = x,
	                              .y = y,
	                              .y_pressed = y,
	                              .since_ms = ctx.now_ms,
	                              .desired_length = instance.length,
	                              .valid_scroll = column_pos(0),
	                              .valid = true,
	                              .on_head = on_head,
	                              .release_acts = release_acts};
	touch(track, instance);
	x_enc_mode_ = false;
	blink_restart_ = true;
	if (edits() != nullptr) {
		edits()->focus_instance(track, instance.instance);
	}
}

Result ArrangerScene::main_pad(uint8_t x, uint8_t y, bool on, const UiContext& ctx) {
	if (held_track_) {
		held_track_pad(x, y, on);
		return repaint();
	}
	if (y >= kRows || !rows_[y]) {
		return repaint();
	}
	const project::TrackId track = *rows_[y];
	// X held is a mode of its own: no press makes, holds, resizes or clones meanwhile.
	const bool idle = mode() == Mode::None && !x_enc_mode_;
	if (ctx.shift && idle) {
		if (on) {
			clone_white(track, x, y, ctx);
		}
		return repaint();
	}
	if (on) {
		if (idle) {
			press_time(track, x, y, ctx);
			last_.arrangement_pos = column_pos(x);
		}
		else if (held_instance_ && !x_enc_mode_ && y == held_instance_->y && x > held_instance_->x) {
			resize_held(x);
		}
		return repaint();
	}
	if (held_instance_ && x == held_instance_->x && y == held_instance_->y) {
		release_held(ctx);
	}
	return repaint();
}

void ArrangerScene::press_time(project::TrackId track, uint8_t x, uint8_t y, const UiContext& ctx) {
	bind::ArrangementEdits* const e = edits();
	if (e == nullptr || rows_port() == nullptr) {
		return;
	}
	const int32_t start = column_pos(x);
	const auto make = [&]() -> std::optional<bind::ArrangementInstance> {
		const std::optional<project::ClipId> clip = clip_for_new_instance(track);
		const int32_t length =
		    clip ? clip_length(*clip).value_or(0)
			     : gfx::grid::increase_magnitude(kDefaultInstanceLength,
			                                     model_ != nullptr ? model_->transport.inside_world_tick_magnitude : 0);
		const std::expected<project::InstanceId, bind::InstanceRefusal> added =
		    e->add_instance({.track = track, .pos = start}, clip, length);
		services::show_instance_refusal(added);
		return added ? instance_now(track, *added) : std::nullopt;
	};
	std::optional<bind::ArrangementInstance> under = instance_before(track, column_pos(x + 1));
	// The instance a linear recording grows: no press left of the play position; a new instance right of it.
	if (under && under->recording) {
		if (const std::optional<int32_t> play = rows_port()->play_position(); play) {
			if (start < *play) {
				return;
			}
			under = make();
			if (!under) {
				return;
			}
		}
	}
	if (under && under->pos + under->length > start) {
		hold_instance(track, *under, x, y, under->pos >= start, true, ctx);
		return;
	}
	if (const std::optional<bind::ArrangementInstance> made = make()) {
		hold_instance(track, *made, x, y, true, false, ctx);
	}
}

void ArrangerScene::clone_white(project::TrackId track, uint8_t x, uint8_t y, const UiContext& ctx) {
	bind::ArrangementEdits* const e = edits();
	const std::optional<bind::ArrangementInstance> under = instance_before(track, column_pos(x + 1));
	if (e == nullptr || !under || under->pos + under->length < column_pos(x)) {
		return;
	}
	// Refused silently for an empty instance and an arrangement-only or recording clip. The clone's release does
	// nothing: the press is the clone.
	if (const auto cloned = e->clone_to_white(track, under->instance); !cloned) {
		services::show_instance_refusal(cloned);
		return;
	}
	if (const std::optional<bind::ArrangementInstance> cloned = instance_now(track, under->instance)) {
		hold_instance(track, *cloned, x, y, false, false, ctx);
	}
}

void ArrangerScene::resize_held(uint8_t x) {
	HeldInstance& held = *held_instance_;
	held.release_acts = false;
	bind::ArrangementEdits* const e = edits();
	if (!held.valid || e == nullptr) {
		return;
	}
	const std::optional<bind::ArrangementInstance> instance = instance_now(held.track, held.instance);
	if (!instance) {
		return;
	}
	held.desired_length = instance->length;
	// Shortened to end where the pressed column starts, or lengthened to its end (the host cuts that short of the next
	// instance and the arrangement's limit).
	const int32_t to_start = column_pos(x) - instance->pos;
	(void)e->resize_instance(held.track, held.instance,
	                         instance->length > to_start ? to_start : column_pos(x + 1) - instance->pos);
	if (const std::optional<bind::ArrangementInstance> resized = instance_now(held.track, held.instance)) {
		held.desired_length = resized->length;
	}
}

void ArrangerScene::release_held(const UiContext& ctx) {
	bind::ArrangementEdits* const e = edits();
	if (e == nullptr || ports_ == nullptr) {
		end_held_instance();
		return;
	}
	// An empty instance gets its clip as its pad is let go.
	if (!last_.section && last_.track && last_.instance) {
		if (const std::optional<bind::ArrangementInstance> touched = instance_now(*last_.track, *last_.instance);
		    touched && !touched->clip) {
			if (const auto given = e->give_clip(*last_.track, *last_.instance); !given) {
				services::show_instance_refusal(given);
				end_held_instance();
				return;
			}
		}
	}
	const HeldInstance held = *held_instance_;
	std::optional<bind::ArrangementInstance> instance = instance_now(held.track, held.instance);
	if (!held.release_acts || ctx.now_ms - held.since_ms >= kShortPressMs || !instance) {
		end_held_instance();
		return;
	}
	if (held.on_head) {
		// The knobs leave the instance before it goes, so nothing is sent for a clip that no longer plays.
		last_.instance.reset();
		if (bind::SessionEdits* session_edits = ports_->session_edits) {
			session_edits->focus_clip(std::nullopt);
		}
		(void)e->remove_instance(held.track, held.instance);
		end_held_instance();
		return;
	}
	if (!instance->clip) {
		if (const auto given = e->give_clip(held.track, held.instance); !given) {
			services::show_instance_refusal(given);
			end_held_instance();
			return;
		}
		instance = instance_now(held.track, held.instance);
	}
	if (instance && instance->clip && ports_->root_views != nullptr) {
		// Into the clip: the knobs stay on it, and the hold's screen and blink stay up through the transition, until
		// the view opens again.
		entering_ = true;
		ports_->root_views->into_clip(project::ClipAddress{.clip_id = std::to_underlying(*instance->clip)}, held.x,
		                              held.y, instance->pos);
		return;
	}
	end_held_instance();
}

void ArrangerScene::cycle_held(int8_t offset) {
	HeldInstance& held = *held_instance_;
	held.release_acts = false;
	bind::ArrangementEdits* const e = edits();
	if (!held.valid || e == nullptr || session() == nullptr) {
		return;
	}
	const std::optional<bind::ArrangementInstance> instance = instance_now(held.track, held.instance);
	if (!instance || instance->clip_kind == bind::InstanceClip::ARRANGEMENT_ONLY) {
		return;
	}
	// The track's next session clip in the session's order, from the instance's own (from either end for an empty
	// instance); none past either end, which empties the instance.
	const std::vector<bind::SessionClipFact> clips = session()->clips();
	// Counted, not sized: the vector's size divides by its element's size.
	int32_t count = 0;
	int32_t index = -1;
	for (const bind::SessionClipFact& c : clips) {
		if (instance->clip && c.clip.clip_id == std::to_underlying(*instance->clip)) {
			index = count;
		}
		++count;
	}
	if (index < 0 && offset < 0) {
		index = count;
	}
	std::optional<project::ClipId> next;
	for (index += offset; index >= 0 && index < count; index += offset) {
		const bind::SessionClipFact& c = clips[static_cast<size_t>(index)];
		if (c.output_id == std::to_underlying(held.track)) {
			next = project::ClipId{c.clip.clip_id};
			break;
		}
	}
	if (next == instance->clip) {
		return;
	}
	// A session clip gives the instance its length; made empty, it takes the length the hold asks for, in the same
	// step.
	if (e->set_instance_clip(held.track, held.instance, next) && !next) {
		(void)e->resize_instance(held.track, held.instance, held.desired_length);
	}
	if (const std::optional<bind::ArrangementInstance> now = instance_now(held.track, held.instance)) {
		touch(held.track, *now);
		blink_restart_ = true;
		names_drawn_ = true;
		e->focus_instance(held.track, held.instance);
	}
}

} // namespace deluge::ui::scenes::arranger
