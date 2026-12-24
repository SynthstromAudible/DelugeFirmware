#include "project/node_writer.h"

import std.compat;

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

} // namespace deluge::project
