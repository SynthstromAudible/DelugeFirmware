#include "project/lane_records.h"
#include "project/edit_guard.h"
#include "project/param_automation.h"
#include "project/param_layers.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace deluge::project {

bool NodeWriter::insert(int32_t at, int32_t count) {
	return count <= 0 || nodes_->insertAt(at, count).has_value();
}

void NodeWriter::erase(int32_t first, int32_t last) {
	if (last > first) {
		nodes_->erase(nodes_->begin() + first, nodes_->begin() + last);
	}
}

void NodeWriter::move(int32_t first, int32_t last, int32_t amount) {
	for (int32_t i = first; i < last; ++i) {
		(*nodes_)[i].pos += amount;
	}
}

void NodeWriter::rotate(int32_t first, int32_t middle, int32_t last) {
	if (middle > first && middle < last) {
		std::rotate(nodes_->begin() + first, nodes_->begin() + middle, nodes_->begin() + last);
	}
}

RelativeParamNode make_node(int32_t pos, int64_t offset, bool interpolated) {
	RelativeParamNode node;
	node.pos = pos;
	node.set_offset(offset);
	node.set_interpolated(interpolated);
	return node;
}

bool undoable(const DocAutoParam& lane, const LaneRecord& record) {
	return lane.node_state() == record.after->id;
}

bool redoable(const DocAutoParam& lane, const LaneRecord& record) {
	return lane.node_state() == record.before->id;
}

void undo(DocAutoParam& lane, const LaneRecord& record) {
	// One edit: the render never plays the nodes put back at the clip offset they leave
	const EditGuard guard{ModelEdit::NODE_KERNEL};
	lane.restore(record.before);
	lane.clip_offset = record.clip_before;
}

void redo(DocAutoParam& lane, const LaneRecord& record) {
	const EditGuard guard{ModelEdit::NODE_KERNEL};
	lane.restore(record.after);
	lane.clip_offset = record.clip_after;
}

void keep_values(LaneRecord& record, int64_t clip_offset_shift) {
	record.clip_before = add_saturating(record.clip_before, clip_offset_shift);
	record.clip_after = add_saturating(record.clip_after, clip_offset_shift);
}

std::size_t record_bytes(const LaneRecord& record) {
	if (!record.before) {
		return 0;
	}
	return sizeof(LaneNodes) + (record.before->nodes.capacity() * sizeof(RelativeParamNode));
}

} // namespace deluge::project
