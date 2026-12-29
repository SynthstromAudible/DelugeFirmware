/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#pragma once

#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "project/edit_guard.h"
#include "project/node_state.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/shared.h"
#include "serialization/schema/extras.h"
import std.compat;

namespace deluge::project {

/// @brief One state of a lane's nodes and the node-state id that names it.
struct LaneNodes {
	ParamNodeVector nodes; // OrderedPosVector<RelativeParamNode>
	NodeStateId id{};
};

/// @brief A lane's nodes as an immutable version the lane and its undo records share.
using LaneVersion = Shared<LaneNodes>;

/// @brief The version every lane starts with: no nodes, no id. Constant, so a lane the render reads may be
/// constant-initialised.
inline constinit const LaneVersion::Immortal kNoLaneNodes{};

/// @brief Value-typed document form of one `AutoParam` — the automation leaf of the param/automation DOM
/// (docs/dev/param_automation_dom.md), in layers (docs/dev/params.md, "Param value layers").
///
/// The lane's clip value is its owner's baseline plus `clip_offset` (unclamped); each node holds its offset from the
/// clip value, so changing the clip value moves the curve. A lane with `absolute_nodes` (tempo) holds its nodes'
/// offsets from 0 instead: its clip value moves no node. An empty `nodes` means the param is unautomated and plays its
/// clip value. Patch-cable lanes hold values in the patch-cable range, as before.
///
/// The nodes are a version (LaneVersion): an immutable payload an undo step may share. They are read through nodes()
/// and written through write_nodes(), which copies the version first when anything else holds it and gives the lane a
/// fresh node-state id (node_state.h): an undo record checks the version it left before it puts another back.
class DocAutoParam {
public:
	int64_t clip_offset{0};
	bool absolute_nodes{false};

	/// @return The lane's nodes, to read: the version held now, which write_nodes() and restore() replace, so read them
	/// again after either.
	[[nodiscard]] const ParamNodeVector& nodes() const { return version_->nodes; }
	/// @brief The lane's nodes, to write: the lane takes a fresh node-state id, in a version of its own. Take it once
	/// per edit.
	/// @return The nodes.
	/// @throws The model's out-of-memory exception when the version cannot be copied; the lane is then unchanged.
	[[nodiscard]] ParamNodeVector& write_nodes() {
		LaneNodes& own = own_version();
		own.id = next_node_state();
		note_lane_write();
		return own.nodes;
	}
	/// @brief The lane holds no nodes: in place under a fresh id when nothing else holds its version (keeping its
	/// room), else by taking the empty version and its id, copying nothing. Cannot fail.
	void clear_nodes() {
		if (version_.unique()) {
			write_nodes().clear();
			return;
		}
		restore(LaneVersion{kNoLaneNodes});
	}
	/// @return Which state of its nodes the lane holds: its version's id.
	[[nodiscard]] NodeStateId node_state() const { return version_->id; }

	/// @brief Whether @p a and @p b hold the same values: their offsets, node references and nodes. Which version
	/// holds the nodes, and its node-state id, are not the lane's value.
	friend bool operator==(const DocAutoParam& a, const DocAutoParam& b) {
		return a.clip_offset == b.clip_offset && a.absolute_nodes == b.absolute_nodes
		       && (a.version_ == b.version_ || std::ranges::equal(a.nodes(), b.nodes()));
	}
	/// @return The lane's version, shared.
	[[nodiscard]] LaneVersion version() const { return version_; }
	/// @brief The lane holds @p version, its nodes and id. For undo records only.
	void restore(LaneVersion version) {
		{
			// The version let go of is freed here when nothing else holds it: the render plays published copies
			const EditGuard guard{ModelEdit::LaneNodes};
			version_.swap(version);
			version = LaneVersion{};
		}
		note_lane_write();
	}

private:
	[[nodiscard]] LaneNodes& own_version() {
		if (!version_.unique()) {
			LaneVersion copy = LaneVersion::make(version_->nodes, version_->id);
			const EditGuard guard{ModelEdit::LaneNodes};
			version_.swap(copy);
		}
		return version_.mutate();
	}

	LaneVersion version_{kNoLaneNodes};
};

/// @brief Whether @p lane changes its param: a clip offset or automation. A lane that does not reads as its owner's
/// baseline and is no entry: a save omits it. The stores stay dense while the engine's collections bind them; they
/// drop such lanes once P5 retires those collections.
[[nodiscard]] inline bool held(const DocAutoParam& lane) {
	return lane.clip_offset != 0 || !lane.nodes().empty();
}

/// @brief @p lane's clip value over its owner's @p baseline: what it plays where it has no automation, unclamped.
[[nodiscard]] constexpr int64_t clip_value(int32_t baseline, const DocAutoParam& lane) {
	return add_saturating(baseline, lane.clip_offset);
}

/// @brief What @p lane's node offsets are from: its clip value, or 0 for a lane with absolute nodes.
[[nodiscard]] constexpr int64_t node_reference(int32_t baseline, const DocAutoParam& lane) {
	return lane.absolute_nodes ? 0 : clip_value(baseline, lane);
}

/// @brief @p node's value in @p lane, unclamped.
[[nodiscard]] constexpr int64_t node_value(int32_t baseline, const DocAutoParam& lane, const RelativeParamNode& node) {
	return add_saturating(node_reference(baseline, lane), node.offset());
}

/// @brief Give @p node of @p lane the value @p value: its offset from the lane's reference.
constexpr void set_node_value(int32_t baseline, const DocAutoParam& lane, RelativeParamNode& node, int64_t value) {
	node.set_offset(add_saturating(value, -node_reference(baseline, lane)));
}

/// @brief @p lane's base as an engine value: its clip value, clamped to its param's @p range.
[[nodiscard]] constexpr int32_t base_value(int32_t baseline, const DocAutoParam& lane, ParamRange range = kFullRange) {
	return clamp_to(range, clip_value(baseline, lane));
}

/// @brief Set @p lane's clip value to @p value. Its nodes keep their offsets, so its curve moves with it (a lane with
/// absolute nodes keeps its curve).
constexpr void set_clip_value(DocAutoParam& lane, int32_t baseline, int64_t value) {
	lane.clip_offset = add_saturating(value, -int64_t{baseline});
}

/// @brief Set @p lane's clip value to @p value and keep its curve where it is: each node keeps its value. What a file
/// read, a setup default and every gesture outside layered editing write.
constexpr void set_base(DocAutoParam& lane, int32_t baseline, int64_t value) {
	if (!lane.absolute_nodes) {
		const int64_t shift = add_saturating(value, -clip_value(baseline, lane));
		if (shift != 0 && !lane.nodes().empty()) {
			for (RelativeParamNode& node : lane.write_nodes()) {
				node.set_offset(add_saturating(node.offset(), -shift));
			}
		}
	}
	set_clip_value(lane, baseline, value);
}

/// @brief Make @p lane's nodes absolute (offsets from 0, as tempo's are) or relative (offsets from its clip value),
/// keeping every node's value.
constexpr void set_absolute_nodes(DocAutoParam& lane, int32_t baseline, bool absolute) {
	if (lane.absolute_nodes == absolute) {
		return;
	}
	const int64_t old_reference = node_reference(baseline, lane);
	lane.absolute_nodes = absolute;
	const int64_t shift = add_saturating(old_reference, -node_reference(baseline, lane));
	if (shift == 0 || lane.nodes().empty()) {
		return; // no node moves: the lane's nodes, and their id, stay as they are
	}
	for (RelativeParamNode& node : lane.write_nodes()) {
		node.set_offset(add_saturating(node.offset(), shift));
	}
}

/// @brief Make @p dest hold @p src's values, its clip value and each node's, in @p dest's own representation (its
/// absolute_nodes stays). A no-op when they are the same lane.
/// @param dest          The lane written.
/// @param dest_baseline Its owner's baseline.
/// @param src           The lane read.
/// @param src_baseline  Its owner's baseline.
/// If allocation fails part-way, @p dest holds the nodes copied so far.
inline void assign_values(DocAutoParam& dest, int32_t dest_baseline, const DocAutoParam& src, int32_t src_baseline) {
	if (&dest == &src) {
		return;
	}
	set_clip_value(dest, dest_baseline, clip_value(src_baseline, src));
	// What turns a source offset into one of dest's: the two references' difference
	const int64_t shift = add_saturating(node_reference(src_baseline, src), -node_reference(dest_baseline, dest));
	if (src.nodes().empty() && dest.nodes().empty()) {
		return; // no nodes either side: dest's nodes, and their id, stay as they are
	}
	ParamNodeVector& nodes = dest.write_nodes();
	nodes.clear();
	for (const RelativeParamNode& node : src.nodes()) {
		// src's nodes are ascending by pos, so each is the new last node.
		const int32_t i = nodes.insertSorted(node.pos, /*isDefinitelyLast=*/true).value_or(-1);
		if (i < 0) {
			break; // allocation failed — leave what we have.
		}
		nodes[i] = node;
		nodes[i].set_offset(add_saturating(node.offset(), shift));
	}
}

/// @brief Value-typed document form of one param collection: lanes for a dense run of ids, `params[i]` holding the
/// param with id `first + i`.
struct DocParamSet {
	deluge::plugin::ParamId first{};
	std::vector<DocAutoParam> params;

	bool operator==(const DocParamSet&) const = default;
	/// @return The heap its lanes take: their entries, not their nodes (each lane's version is shared, and counted by
	/// the lanes' own records).
	[[nodiscard]] std::size_t heap_bytes() const noexcept { return params.capacity() * sizeof(DocAutoParam); }

	/// @brief The lane for @p id, or nullptr when this set does not hold it.
	/// @param id The param id.
	/// @return The lane, or nullptr.
	[[nodiscard]] DocAutoParam* find(deluge::plugin::ParamId id) {
		auto i = indexOf(id);
		return i ? &params[*i] : nullptr;
	}
	[[nodiscard]] const DocAutoParam* find(deluge::plugin::ParamId id) const {
		auto i = indexOf(id);
		return i ? &params[*i] : nullptr;
	}
	/// @brief Where @p id's lane is in `params`, or nullopt when this set does not hold it.
	/// @param id The param id.
	/// @return The index, or nullopt.
	[[nodiscard]] std::optional<size_t> indexOf(deluge::plugin::ParamId id) const {
		if (id.value < first.value || id.value - first.value >= params.size()) {
			return std::nullopt;
		}
		return static_cast<size_t>(id.value - first.value);
	}
};

/// @brief One cable depth's lane, named by the depth's id (the instrument derives it from the cable's source and
/// target). Depths are stored in [-2^30, 2^30).
struct DocCableDepth {
	deluge::plugin::ParamId depth{};
	DocAutoParam amount;
	bool operator==(const DocCableDepth&) const = default;
};

/// @brief One patch cable of a clip's patching: its depth's id (which names its source and destination; the lane of
/// that id in cable_depths is its depth) and its polarity (0 unipolar, 1 bipolar).
struct DocCable {
	deluge::plugin::ParamId depth{};
	uint8_t polarity{1};
	bool operator==(const DocCable&) const = default;
};

/// @brief Value-typed document form of one MIDI-CC automation lane: the CC number that identifies it (the ordered
/// MIDIParamVector keys by cc) plus its automatable value. Keyed by identity (cc), like patch cables by
/// (from,dest) — the CC vector reorders on every learn, so index is not stable.
struct DocMidiParam {
	uint8_t cc{};
	DocAutoParam param;
	bool operator==(const DocMidiParam&) const = default;
};

/// @brief How many runs of ids an engine's params are stored in.
inline constexpr std::size_t kEngineParamBlocks = 2;

/// @brief Value-typed document form of a `ParamManager`'s collections. An engine's params are held in the runs of ids
/// its table declares, each present only when the live owner holds it, and the lanes of its cables' depths;
/// `expression` (MPE) and `midi_params` (a MIDI_OUT clip's CC automation) are the host's own spaces.
struct DocParamManager {
	/// The plugin whose table names the engine params (a sound's instrument, or a host chain), as a decode sets it; a
	/// store the engine projects leaves it empty.
	deluge::plugin::PluginId plugin;
	std::array<std::optional<DocParamSet>, kEngineParamBlocks> engine_params;
	std::optional<DocParamSet> expression;
	/// The arp's params (deluge.note_devices.arp.params), where the owner holds an arp.
	std::optional<DocParamSet> arp;
	std::vector<DocCableDepth> cable_depths;
	/// The clip's cables in the order the routing compile leaves them (the order a save walks): its patching.
	std::vector<DocCable> cables;
	std::vector<DocMidiParam> midi_params;
	/// What a clean document's set held that this firmware does not name (a lane of a later param), kept to be
	/// written back.
	serialization::schema::Extras extras;

	bool operator==(const DocParamManager&) const = default;

	/// An undo restores each member on its own (parts.h), compared by value: a lane by its nodes, which a shared
	/// version matches without walking.
	auto parts() { return std::tie(plugin, engine_params, expression, arp, cable_depths, cables, midi_params, extras); }
	[[nodiscard]] auto parts() const {
		return std::tie(plugin, engine_params, expression, arp, cable_depths, cables, midi_params, extras);
	}

	/// @brief The lane of the engine param @p id (a param in a block, or a cable's depth), or nullptr when none holds
	/// it.
	/// @param id The engine param id.
	/// @return The lane, or nullptr.
	[[nodiscard]] auto findEngineParam(this auto& self, deluge::plugin::ParamId id)
	    -> decltype(&self.cable_depths.front().amount) {
		for (auto& block : self.engine_params) {
			if (block) {
				if (auto* lane = block->find(id)) {
					return lane;
				}
			}
		}
		for (auto& lane : self.cable_depths) {
			if (lane.depth == id) {
				return &lane.amount;
			}
		}
		return nullptr;
	}
};

/// @brief @p structure as the lane store sees it from @p lanes: which lanes exist, the cables and the rest are
///        @p structure's; each lane both hold is @p lanes' (an engine param by its set and id, a cable's depth by id, a
///        CC by number). A lane's content is the lane store's (ParamLaneRecords), so a manager's undo judges and puts
///        back its structure alone.
[[nodiscard]] DocParamManager with_lanes_of(const DocParamManager& structure, const DocParamManager& lanes);

} // namespace deluge::project
