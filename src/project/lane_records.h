#pragma once

// What a recording kernel changed of a lane, kept so undo puts it back and redo makes it again, exactly. A kernel makes
// its changes through a NodeWriter, which keeps each one in order: a node inserted or erased, a node rewritten (as it
// was and as it became), a run of nodes moved along by a constant, a run rotated. Only what was dropped or rewritten is
// kept; a move or a rotate keeps only its arguments. Undo replays the steps backwards, redo forwards, and each also
// puts back the lane's clip offset and node-state id, so neither reads anything but the record.

#include "project/node_state.h"
#include "project/param_automation.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace deluge::project {

/// @brief One change a kernel made to a lane's nodes.
struct NodeStep {
	enum class Kind : uint8_t {
		Insert, ///< `count` default nodes inserted at `first`
		Erase,  ///< `count` nodes erased from `first`; they are the record's `kept` from `kept`
		Set,    ///< the node at `first` rewritten: as it was at `kept`, as it became at `kept + 1`
		Move,   ///< the `count` nodes from `first` moved along by `amount`
		Rotate, ///< the `count` nodes from `first` rotated so the one `amount` along comes first
	};
	Kind kind{Kind::Insert};
	int32_t first{0};
	int32_t count{0};
	int32_t amount{0};
	int32_t kept{0};
};

/// @brief What a kernel changed of one lane: its steps, the nodes they dropped or rewrote, and the lane's clip offset
/// and node-state id either side.
struct LaneRecord {
	std::vector<NodeStep> steps;
	std::vector<RelativeParamNode> kept;
	int64_t clip_before{0};
	int64_t clip_after{0};
	NodeStateId state_before{};
	NodeStateId state_after{};
};

/// @brief Makes a kernel's changes to a lane's nodes, keeping each in a record when there is one. A kernel reads the
/// nodes through it and writes them only through it.
class NodeWriter {
public:
	/// @param nodes  The lane's nodes, from DocAutoParam::write_nodes().
	/// @param record Where the changes are kept, or null to keep nothing.
	NodeWriter(ParamNodeVector& nodes, LaneRecord* record) : nodes_{&nodes}, record_{record} {}

	[[nodiscard]] const RelativeParamNode& operator[](int32_t i) const { return (*nodes_)[i]; }
	[[nodiscard]] int32_t size() const { return static_cast<int32_t>(nodes_->size()); }
	[[nodiscard]] bool empty() const { return nodes_->empty(); }
	[[nodiscard]] const ParamNodeVector& nodes() const { return *nodes_; }
	/// @return The index of the first node at or after @p pos (size() if none).
	[[nodiscard]] int32_t first_at_or_after(int32_t pos) const { return nodes_->firstAtOrAfter(pos); }

	/// @brief Insert @p count default nodes at @p at.
	/// @return Whether there was room; without it nothing changes.
	[[nodiscard]] bool insert(int32_t at, int32_t count = 1);
	/// @brief Erase the nodes from @p first up to @p last.
	void erase(int32_t first, int32_t last);
	/// @brief Rewrite the node at @p i as @p node.
	void set(int32_t i, RelativeParamNode node);
	/// @brief Move the node at @p i to @p pos.
	void set_pos(int32_t i, int32_t pos);
	/// @brief Move the nodes from @p first up to @p last along by @p amount.
	void move(int32_t first, int32_t last, int32_t amount);
	/// @brief Rotate the nodes from @p first up to @p last so the one at @p middle comes first.
	void rotate(int32_t first, int32_t middle, int32_t last);
	/// @brief Keep the first @p size nodes and erase the rest.
	void truncate(int32_t size);

private:
	/// @brief Room in the record for one more step and @p kept nodes, taken before the nodes change: a change is never
	///        made that its record has no room to hold.
	void make_room(std::size_t kept);

	ParamNodeVector* nodes_;
	LaneRecord* record_;
};

/// @return A node at @p pos with @p offset, interpolated as @p interpolated says.
[[nodiscard]] RelativeParamNode make_node(int32_t pos, int64_t offset, bool interpolated);

/// @return Whether @p lane is as @p record left it, so undo may run.
[[nodiscard]] bool undoable(const DocAutoParam& lane, const LaneRecord& record);
/// @return Whether @p lane is as @p record found it, so redo may run.
[[nodiscard]] bool redoable(const DocAutoParam& lane, const LaneRecord& record);

/// @brief Put @p lane back as @p record found it: its nodes, clip offset and node-state id.
/// @return Whether there was room for the nodes put back; without it the lane is unchanged.
[[nodiscard]] bool undo(DocAutoParam& lane, const LaneRecord& record);
/// @brief Make @p lane again as @p record left it: its nodes, clip offset and node-state id.
/// @return Whether there was room for the nodes made; without it the lane is unchanged.
[[nodiscard]] bool redo(DocAutoParam& lane, const LaneRecord& record);

/// @brief A preset save moved the lane's clip offset by @p clip_offset_shift (its baseline the other way, so the clip
/// value stays): move the clip offsets @p record puts back with it. Node offsets are from the clip value, which the
/// save keeps, so they stay.
void keep_values(LaneRecord& record, int64_t clip_offset_shift);

/// @return The bytes @p record holds beyond itself: the room its steps and kept nodes take.
[[nodiscard]] std::size_t record_bytes(const LaneRecord& record);

} // namespace deluge::project
