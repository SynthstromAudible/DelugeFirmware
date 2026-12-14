#include "project/lane_records.h"

#include "project/edit_guard.h"
#include "project/param_layers.h"

#include <algorithm>
#include <ranges>
#include <tuple>

namespace deluge::project {

namespace {

/// @brief Make room in @p nodes for the most nodes a replay of @p steps reaches, in the order @p forwards gives.
/// @return Whether there is room.
bool reserve_for(ParamNodeVector& nodes, const std::vector<NodeStep>& steps, bool forwards) {
	int64_t size = std::ssize(nodes);
	int64_t peak = size;
	const auto grow = [&](const NodeStep& step) {
		const bool adds = (step.kind == NodeStep::Kind::Insert) == forwards;
		if (step.kind == NodeStep::Kind::Insert || step.kind == NodeStep::Kind::Erase) {
			size += adds ? step.count : -step.count;
			peak = std::max(peak, size);
		}
	};
	if (forwards) {
		std::ranges::for_each(steps, grow);
	}
	else {
		std::ranges::for_each(steps | std::views::reverse, grow);
	}
	const int64_t extra = peak - std::ssize(nodes);
	return extra <= 0 || nodes.reserveExtra(static_cast<int32_t>(extra)).has_value();
}

void move_by(ParamNodeVector& nodes, int32_t first, int32_t count, int32_t amount) {
	for (int32_t i = first; i < first + count; ++i) {
		nodes[i].pos += amount;
	}
}

void replay(ParamNodeVector& nodes, const LaneRecord& record, const NodeStep& step, bool forwards) {
	switch (step.kind) {
	case NodeStep::Kind::Insert:
		if (forwards) {
			std::ignore = nodes.insertAt(step.first, step.count); // room reserved
		}
		else {
			nodes.erase(nodes.begin() + step.first, nodes.begin() + step.first + step.count);
		}
		break;
	case NodeStep::Kind::Erase:
		if (forwards) {
			nodes.erase(nodes.begin() + step.first, nodes.begin() + step.first + step.count);
		}
		else {
			std::ignore = nodes.insertAt(step.first, step.count); // room reserved
			std::ranges::copy(record.kept.begin() + step.kept, record.kept.begin() + step.kept + step.count,
			                  nodes.begin() + step.first);
		}
		break;
	case NodeStep::Kind::Set:
		nodes[step.first] = record.kept[static_cast<std::size_t>(step.kept + (forwards ? 1 : 0))];
		break;
	case NodeStep::Kind::Move:
		move_by(nodes, step.first, step.count, forwards ? step.amount : -step.amount);
		break;
	case NodeStep::Kind::Rotate: {
		const int32_t middle = forwards ? step.amount : step.count - step.amount;
		std::rotate(nodes.begin() + step.first, nodes.begin() + step.first + middle,
		            nodes.begin() + step.first + step.count);
		break;
	}
	}
}

bool replay_all(DocAutoParam& lane, const LaneRecord& record, bool forwards) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	if (!record.steps.empty()) {
		ParamNodeVector& nodes = lane.write_nodes();
		if (!reserve_for(nodes, record.steps, forwards)) {
			return false;
		}
		if (forwards) {
			for (const NodeStep& step : record.steps) {
				replay(nodes, record, step, true);
			}
		}
		else {
			for (const NodeStep& step : record.steps | std::views::reverse) {
				replay(nodes, record, step, false);
			}
		}
	}
	lane.clip_offset = forwards ? record.clip_after : record.clip_before;
	lane.restore_node_state(forwards ? record.state_after : record.state_before);
	return true;
}

} // namespace

void NodeWriter::make_room(std::size_t kept) {
	if (record_ != nullptr) {
		record_->steps.reserve(record_->steps.size() + 1);
		record_->kept.reserve(record_->kept.size() + kept);
	}
}

bool NodeWriter::insert(int32_t at, int32_t count) {
	if (count <= 0) {
		return true;
	}
	make_room(0);
	if (!nodes_->insertAt(at, count)) {
		return false;
	}
	if (record_ != nullptr) {
		record_->steps.push_back({.kind = NodeStep::Kind::Insert, .first = at, .count = count});
	}
	return true;
}

void NodeWriter::erase(int32_t first, int32_t last) {
	if (last <= first) {
		return;
	}
	make_room(static_cast<std::size_t>(last - first));
	if (record_ != nullptr) {
		record_->steps.push_back({.kind = NodeStep::Kind::Erase,
		                          .first = first,
		                          .count = last - first,
		                          .kept = static_cast<int32_t>(record_->kept.size())});
		record_->kept.insert(record_->kept.end(), nodes_->begin() + first, nodes_->begin() + last);
	}
	nodes_->erase(nodes_->begin() + first, nodes_->begin() + last);
}

void NodeWriter::set(int32_t i, RelativeParamNode node) {
	RelativeParamNode& at = (*nodes_)[i];
	if (at == node) {
		return;
	}
	make_room(2);
	if (record_ != nullptr) {
		record_->steps.push_back(
		    {.kind = NodeStep::Kind::Set, .first = i, .kept = static_cast<int32_t>(record_->kept.size())});
		record_->kept.push_back(at);
		record_->kept.push_back(node);
	}
	at = node;
}

void NodeWriter::set_pos(int32_t i, int32_t pos) {
	RelativeParamNode node = (*nodes_)[i];
	node.pos = pos;
	set(i, node);
}

void NodeWriter::move(int32_t first, int32_t last, int32_t amount) {
	if (last <= first || amount == 0) {
		return;
	}
	make_room(0);
	if (record_ != nullptr) {
		record_->steps.push_back(
		    {.kind = NodeStep::Kind::Move, .first = first, .count = last - first, .amount = amount});
	}
	move_by(*nodes_, first, last - first, amount);
}

void NodeWriter::rotate(int32_t first, int32_t middle, int32_t last) {
	if (middle <= first || middle >= last) {
		return;
	}
	make_room(0);
	if (record_ != nullptr) {
		record_->steps.push_back(
		    {.kind = NodeStep::Kind::Rotate, .first = first, .count = last - first, .amount = middle - first});
	}
	std::rotate(nodes_->begin() + first, nodes_->begin() + middle, nodes_->begin() + last);
}

void NodeWriter::truncate(int32_t size) {
	erase(size, this->size());
}

RelativeParamNode make_node(int32_t pos, int64_t offset, bool interpolated) {
	RelativeParamNode node;
	node.pos = pos;
	node.set_offset(offset);
	node.set_interpolated(interpolated);
	return node;
}

bool undoable(const DocAutoParam& lane, const LaneRecord& record) {
	return lane.node_state() == record.state_after;
}

bool redoable(const DocAutoParam& lane, const LaneRecord& record) {
	return lane.node_state() == record.state_before;
}

bool undo(DocAutoParam& lane, const LaneRecord& record) {
	return replay_all(lane, record, false);
}

bool redo(DocAutoParam& lane, const LaneRecord& record) {
	return replay_all(lane, record, true);
}

void keep_values(LaneRecord& record, int64_t clip_offset_shift) {
	record.clip_before = add_saturating(record.clip_before, clip_offset_shift);
	record.clip_after = add_saturating(record.clip_after, clip_offset_shift);
}

std::size_t record_bytes(const LaneRecord& record) {
	return (record.steps.capacity() * sizeof(NodeStep)) + (record.kept.capacity() * sizeof(RelativeParamNode));
}

} // namespace deluge::project
