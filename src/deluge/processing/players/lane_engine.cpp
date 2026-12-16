/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "processing/players/lane_engine.h"
#include "base/panic.h"
#include "definitions.h"
#include "memory/heaps.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/tick_interpolation.h"
#include "playback/playback_handler.h"
#include "processing/players/binding.h"
#include "processing/players/played_set.h"
#include "processing/players/player_commands.h"
#include "processing/players/set_kind.h"
#include "project/lane_play.h"
#include "project/lane_view.h"
#include "project/lane_write_scope.h"
#include "project/param_layers.h"
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>

namespace deluge::players {

namespace {

/// Step slot @p s of @p set at @p advance's position, as AutoParam::processCurrentPos steps its lane: the published
/// lane, or while recording its working copy with the drift-back written into it, the stray trailing node erased.
void step_lane(PlayedSetCore& set, int32_t s, const Advance& advance) {
	ParamCollection& collection = *set.source().collection();
	const int32_t key = set.key(s);
	const project::LaneView lane = set.source().lane(key);
	if (lane.empty()) {
		return;
	}
	// While recording, the lane plays (and the latch writes) its working copy; otherwise the render plays the published
	// lane, which it cannot change
	project::DocAutoParam* copy = memory::onRenderTier() ? modulation::workingCopy(collection, key) : nullptr;
	const bool plays_published = memory::onRenderTier() && copy == nullptr;
	lane_play::Context where = play_context(advance.at, set.float_interpolation(s));
	where.may_interpolate = true; // a manager's set stepped each lane interpolating: it ticked by ticks itself
	// A MIDI clip's CCs take each node's value as it is reached, as MIDIParamCollection stepped them: interpolating by
	// ticks lands short of a ramp's end, which then would never be sent
	where.must_update_at_every_node = set.kind() == SetKind::CCS;
	where.recording = advance.recording;
	// The kernel indexes the lane it is handed into the copy it writes: while recording they are one lane
	if constexpr (ALPHA_OR_BETA_VERSION) {
		if (copy != nullptr && lane.nodes.data() != copy->nodes().data()) {
			FREEZE_WITH_ERROR("E483");
		}
	}
	const int32_t before = set.value(s);
	const lane_play::Step step = lane_play::step(lane, set.state(s), where, copy, plays_published);
	if (step.at_node) {
		set.set_synced(s);
	}
	if (step.stray) {
		modulation::requestStrayNodeErased(collection, key, lane[lane.size() - 1].pos);
	}
	if (step.copy_written) {
		modulation::noteWorkingCopyWritten(*copy);
	}
	if (step.latched_without_copy) {
		modulation::noteLatchWithoutCopy();
	}
	// No node should be at or past the length: a lane it can change (a working copy, or the model's off the render)
	// loses it here
	if (step.at_node && !plays_published) {
		project::DocAutoParam* repaired = copy != nullptr ? copy : collection.findDocParamForKey(key);
		if (repaired != nullptr && !repaired->nodes().empty()
		    && repaired->nodes()[std::ssize(repaired->nodes()) - 1].pos >= where.length) {
			{
				// A copy is the take's; a model lane's lost node is a change no undo step holds
				const project::LaneWriteScope scope{copy != nullptr ? project::LaneWrite::RecordingCommit
				                                                    : project::LaneWrite::Unrecorded};
				auto& nodes = repaired->write_nodes();
				nodes.erase(nodes.begin() + (std::ssize(nodes) - 1));
			}
			if (copy != nullptr) {
				modulation::noteWorkingCopyWritten(*copy);
			}
		}
	}
	set.bring_in(step.ticks_to_next);
	set.report(s, before);
}

/// Whether any of @p sets has an automated lane, a set read from the model (which a recording changes with no publish)
/// recounted first.
bool sets_automated(std::span<PlayedSetCore* const> sets) {
	bool any = false;
	for (PlayedSetCore* set : sets) {
		set->recount_automation();
		any = any || (set->bound() && set->any_automated());
	}
	return any;
}

/// Step each of @p sets due by now, as ParamManagerForTimeline::processCurrentPos stepped its collections: the
/// player's countdown and each set's, ticking by ticks first where it may not interpolate.
std::optional<int32_t> advance_sets(Schedule& schedule, const Advance& advance, std::span<PlayedSetCore* const> sets) {
	if (!sets_automated(sets)) {
		return std::nullopt;
	}
	schedule.at = advance.at;
	schedule.ticks_skipped += advance.ticks_since_last;
	schedule.ticks_til_next -= advance.ticks_since_last;
	if (schedule.ticks_til_next > 0) {
		return schedule.ticks_til_next;
	}
	schedule.ticks_til_next = lane_play::kNoNextNode;
	const bool by_ticks = !advance.at.may_interpolate;
	for (PlayedSetCore* set : sets) {
		if (!set->bound() || !set->any_automated()) {
			continue;
		}
		// Ticks skipped belong to the span just finished, before a node reached now sets up the next one's increment
		if (by_ticks && set->interpolating_low()) {
			set->tick_ticks(schedule.ticks_skipped);
		}
		if (set->due(schedule.ticks_skipped)) {
			for (int32_t s = 0; s < set->count(); s++) {
				if (set->automated(s)) {
					step_lane(*set, s, advance);
				}
			}
			set->note_stepped();
		}
		// A node that just started an interpolation brings it back every few ticks to move it on
		if (by_ticks && set->interpolating_low()) {
			schedule.ticks_til_next = std::min(schedule.ticks_til_next,
			                                   ticksTilNextTickInterpolation(playbackHandler.getTimePerInternalTick()));
		}
		schedule.ticks_til_next = std::min(schedule.ticks_til_next, set->ticks_til_next());
	}
	schedule.ticks_skipped = 0;
	return schedule.ticks_til_next;
}

} // namespace

/// Apply @p command to its slot of @p set.
void applyCommand(PlayedSetCore& set, const PlayerCommand& command) {
	const int32_t s = set.slot_of(command.key);
	if (s < 0) {
		return;
	}
	// A publish the render has not followed yet is older than this command: its bases are taken first, so the render's
	// next block cannot take one over the value this plays (off the render, the lanes are left to the render's follow)
	if (memory::onRenderTier()) {
		set.follow(Position{});
	}
	else {
		set.follow_bases();
	}
	const int32_t before = set.value(s);
	lane_play::PlayState& state = set.state(s);
	switch (command.kind) {
	case PlayerCommand::Kind::OVERRIDE:
		state.stop_interpolating();
		state.set(command.value, set.source().bound() ? set.source().range() : project::kFullRange);
		state.overriding = command.overriding;
		break;
	case PlayerCommand::Kind::LATCH:
		state.stop_interpolating();
		state.set(command.value, set.source().bound() ? set.source().range() : project::kFullRange);
		lane_play::latch(state);
		break;
	case PlayerCommand::Kind::TEMPORARY:
		if (!command.keeps_interpolation) {
			state.stop_interpolating();
		}
		state.set(command.value, set.source().bound() ? set.source().range() : project::kFullRange);
		break;
	case PlayerCommand::Kind::CANCEL_OVERRIDES:
		lane_play::cancel_override(state);
		break;
	}
	set.report(s, before);
}

void seekSlot(PlayedSetCore& set, int32_t key, const lane_play::Context& where) {
	if (const int32_t slot = set.slot_of(key); slot >= 0) {
		const int32_t before = set.value(slot);
		(void)lane_play::seek(set.source().lane(key), set.state(slot), where);
		set.set_synced(slot);
		set.report(slot, before);
	}
}

void grabSlot(PlayedSetCore& set, int32_t key, int32_t pos, int32_t length) {
	if (const int32_t slot = set.slot_of(key); slot >= 0) {
		const int32_t before = set.value(slot);
		(void)lane_play::grab(set.source().lane(key), set.state(slot), pos, length);
		set.report(slot, before);
	}
}

std::optional<int32_t> LaneEngine::advance(const Advance& advance, std::span<PlayedSetCore* const> sets) {
	return advance_sets(schedule_, advance, sets);
}

void LaneEngine::tick_samples(int32_t samples, std::span<PlayedSetCore* const> sets) {
	const int32_t inverse = playbackHandler.getTimePerInternalTickInverse();
	for (PlayedSetCore* set : sets) {
		set->tick_samples(samples, inverse);
	}
}

bool LaneEngine::has_automation(std::span<PlayedSetCore* const> sets) {
	return sets_automated(sets);
}

void LaneEngine::reset(const Position& at) {
	schedule_ = {.at = at};
}

} // namespace deluge::players
