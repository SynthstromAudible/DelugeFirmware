#pragma once

// What a recording kernel changed of a lane, kept so undo puts it back and redo makes it again, exactly: the lane's
// version (its nodes and node-state id) and clip offset either side. A kernel writes the lane's nodes through a
// NodeWriter; the record holds the version the lane had before and the one it left, shared with the lane, so undo and
// redo read nothing but the record and allocate nothing.

#include "project/node_state.h"
#include "project/param_automation.h"
#include "project/param_node.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace deluge::project {

/// @brief What a kernel changed of a lane: its version and clip offset either side.
struct LaneRecord {
	LaneVersion before;
	LaneVersion after;
	int64_t clip_before{0};
	int64_t clip_after{0};
};

/// @brief Makes a kernel's changes to a lane's nodes. A kernel reads the nodes through it and writes them only through
/// it.
class NodeWriter {
public:
	/// @param nodes The lane's nodes, from DocAutoParam::write_nodes().
	explicit NodeWriter(ParamNodeVector& nodes) : nodes_{&nodes} {}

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
	void set(int32_t i, RelativeParamNode node) { (*nodes_)[i] = node; }
	/// @brief Move the node at @p i to @p pos.
	void set_pos(int32_t i, int32_t pos) { (*nodes_)[i].pos = pos; }
	/// @brief Move the nodes from @p first up to @p last along by @p amount.
	void move(int32_t first, int32_t last, int32_t amount);
	/// @brief Rotate the nodes from @p first up to @p last so the one at @p middle comes first.
	void rotate(int32_t first, int32_t middle, int32_t last);
	/// @brief Keep the first @p size nodes and erase the rest.
	void truncate(int32_t size) { erase(size, this->size()); }

private:
	ParamNodeVector* nodes_;
};

/// @return A node at @p pos with @p offset, interpolated as @p interpolated says.
[[nodiscard]] RelativeParamNode make_node(int32_t pos, int64_t offset, bool interpolated);

/// @return Whether @p lane holds the version @p record left it at, so undo may run.
[[nodiscard]] bool undoable(const DocAutoParam& lane, const LaneRecord& record);
/// @return Whether @p lane holds the version @p record found it at, so redo may run.
[[nodiscard]] bool redoable(const DocAutoParam& lane, const LaneRecord& record);

/// @brief Put @p lane back as @p record found it: its version and clip offset.
void undo(DocAutoParam& lane, const LaneRecord& record);
/// @brief Make @p lane again as @p record left it: its version and clip offset.
void redo(DocAutoParam& lane, const LaneRecord& record);

/// @brief A preset save moved the lane's clip offset by @p clip_offset_shift (its baseline the other way, so the clip
/// value stays): move the clip offsets @p record puts back with it. Node offsets are from the clip value, which the
/// save keeps, so they stay.
void keep_values(LaneRecord& record, int64_t clip_offset_shift);

/// @return The bytes @p record holds beyond itself: the nodes of its version from before. Its version after is the
/// lane's or a newer record's version from before, counted there. A record holding no version holds nothing.
[[nodiscard]] std::size_t record_bytes(const LaneRecord& record);

} // namespace deluge::project
