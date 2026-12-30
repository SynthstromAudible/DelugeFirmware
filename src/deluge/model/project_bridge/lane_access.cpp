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
#include "model/project_bridge/lane_access.h"
#include "model/edits/write_recorder.h"

#include "model/edits/midi_cc_model.h"
#include "model/edits/reversible_edit.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "processing/players/playing_value.h"
#include "project/edit_guard.h"
#include "project/lane_access.h"
#include "project/lane_write_scope.h"
#include "project/node_state.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/song.h"

namespace deluge::bridge {

namespace {

/// @return Whether @p address names a lane the tree does not hold.
/// @return The lane @p address names: the tree's, else one the engine holds outside it (a melodic note row's MPE lanes,
///         an owner the tree does not hold yet), as bridge::doc_of reaches it.
const project::DocAutoParam* read_lane(const project::Song& song, const project::ParamAddress& address, void* context) {
	if (address.owner.kind != project::OwnerId::Kind::NOTE_ROW) {
		if (const project::DocAutoParam* lane = song.read_param(address)) {
			return lane;
		}
	}
	return doc_at(*static_cast<::Song*>(context), address);
}

/// @return The lane @p address names, to write: the tree's (noted where it resolves), else one the engine holds,
///         found as a write's exact lookup finds it and noted where it resolves (doc_of); none where its owner lacks
///         it (the record that lists it makes it).
project::DocAutoParam* write_lane(project::Song& song, const project::ParamAddress& address, void* context) {
	// A lane its owner lacks is left alone: resolving it for a write would make it (a kit row's expression set)
	if (read_lane(song, address, context) == nullptr) {
		return nullptr;
	}
	if (address.owner.kind != project::OwnerId::Kind::NOTE_ROW) {
		if (project::DocAutoParam* lane = song.resolve_param(address, deluge::edits::recorder())) {
			return lane;
		}
	}
	const std::optional<LaneTarget> target = lane_exact_found(*static_cast<::Song*>(context), address);
	return target ? doc_of(*target) : nullptr;
}

/// @return The lane @p address names, to write, made first where its owner lacks it and drops lanes (a listed CC), or
///         where it is a melodic row's MPE lane and the row holds no expression set (a row a restore made again: no
///         record holds a row's set, so the lane's restore makes it).
project::DocAutoParam* make_lane(project::Song& song, const project::ParamAddress& address, void* context) {
	if (project::DocAutoParam* lane = write_lane(song, address, context)) {
		return lane;
	}
	auto& engine = *static_cast<::Song*>(context);
	if (edits::midi_ccs::make_lane(engine, address)) {
		return write_lane(song, address, context);
	}
	if (address.owner.kind == project::OwnerId::Kind::NOTE_ROW && expression_set_missing(engine, address)
	    && hold_expression_set(engine, address, /*held=*/true)) {
		return write_lane(song, address, context);
	}
	return nullptr;
}

/// @return Whether the lane @p address names was held: dropped where its owner drops lanes (a listed CC), else left
///         unautomated at offset 0.
bool drop_lane(project::Song& song, const project::ParamAddress& address, void* context) {
	if (edits::midi_ccs::drop_lane(*static_cast<::Song*>(context), address)) {
		return true;
	}
	project::DocAutoParam* lane = write_lane(song, address, context);
	if (lane == nullptr) {
		return false;
	}
	const project::EditGuard guard{project::ModelEdit::NodeKernel};
	lane->clear_nodes();
	lane->clip_offset = 0;
	return true;
}

/// @brief A lane version: its address, nodes and offset (a base's write keeps the nodes and their id).
struct VersionKey {
	project::ParamAddress address;
	project::NodeStateId id{};
	int64_t offset{};
	friend bool operator==(const VersionKey&, const VersionKey&) = default;
};

/// @brief What played while a lane held each of the versions noted last: the newest note of a version wins, the
///        oldest version goes once it is full. A node-state id names one version, so an entry left over never names
///        another.
class PlayedValues {
public:
	void note(const VersionKey& key, int32_t value) noexcept {
		for (Entry& entry : entries_) {
			if (entry.held && entry.key == key) {
				entry.value = value;
				return;
			}
		}
		entries_[next_] = {.key = key, .value = value, .held = true};
		next_ = (next_ + 1) % entries_.size();
	}
	[[nodiscard]] std::optional<int32_t> find(const VersionKey& key) const noexcept {
		for (const Entry& entry : entries_) {
			if (entry.held && entry.key == key) {
				return entry.value;
			}
		}
		return std::nullopt;
	}

private:
	struct Entry {
		VersionKey key;
		int32_t value{};
		bool held{false};
	};
	static constexpr std::size_t kEntries = 32;
	std::array<Entry, kEntries> entries_{};
	std::size_t next_{0};
};

PlayedValues& played_values() {
	static PlayedValues values;
	return values;
}

/// A lane a frame notes: what its player plays, which an undo or redo putting this version back plays again.
void noting_lane(const project::Song& /*song*/, const project::ParamAddress& address, const project::DocAutoParam& lane,
                 void* context) {
	// A take's commit notes a lane whose player plays the take, not the lane: the value it shows is no value the lane
	// held
	if (project::current_lane_write() == project::LaneWrite::RecordingCommit) {
		return;
	}
	// A version the joined step's fold drops (a run's turn after its first) is no undo's to play again
	if (edits::joined_step_holds_lane(address)) {
		return;
	}
	const std::optional<LaneTarget> target = lane_exact_found(*static_cast<::Song*>(context), address);
	if (target && target->collection != nullptr) {
		note_played(address, lane, players::shownValue(*target->collection, target->param_id));
	}
}

} // namespace

void install_lane_access(::Song& song) {
	song.project.set_lane_access({.read = &read_lane,
	                              .write = &write_lane,
	                              .noting = &noting_lane,
	                              .make = &make_lane,
	                              .drop = &drop_lane,
	                              .context = &song});
}

void note_played(const project::ParamAddress& address, const project::DocAutoParam& lane, int32_t value) {
	played_values().note({.address = address, .id = lane.node_state(), .offset = lane.clip_offset}, value);
}

std::optional<int32_t> played_at(const project::ParamAddress& address, const project::DocAutoParam& lane) {
	return played_values().find({.address = address, .id = lane.node_state(), .offset = lane.clip_offset});
}

} // namespace deluge::bridge
