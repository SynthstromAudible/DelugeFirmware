#pragma once

// The way a node kernel writes a lane's nodes (NodeWriter). The kernel's caller holds the lane's undo: the step's lane
// record, as pairs of the versions the lane had before and after.

#include "project/param_node.h"

import std.compat;

namespace deluge::project {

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

} // namespace deluge::project
