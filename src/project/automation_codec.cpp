#include "project/automation_codec.h"

#include "project/edit_guard.h"
#include "serialization/tree.h"

#include <charconv>
#include <span>

namespace deluge::project {
namespace {

/// Hex chars of the base, and of a node record.
constexpr std::size_t kBaseWidth = 8;
constexpr std::size_t kNodeWidth = 16;
/// The most chars of a decimal base the firmware reads.
constexpr std::size_t kMaxDecimalChars = 11;
constexpr uint32_t kInterpolatedBit = 1U << 31;

/// A decimal base as the firmware's `stringToInt` reads it: a leading `-`, then digits to the first other char,
/// wrapping as a 32-bit unsigned number does; a negative past the range is the least int32.
int32_t decimal_value(std::string_view text) {
	text = text.substr(0, kMaxDecimalChars);
	const bool negative = text.starts_with('-');
	uint32_t number = 0;
	for (const char c : text.substr(negative ? 1 : 0)) {
		if (c < '0' || c > '9') {
			break;
		}
		number = number * 10 + static_cast<uint32_t>(c - '0');
	}
	if (!negative) {
		return static_cast<int32_t>(number);
	}
	return number >= 0x80000000U ? INT32_MIN : -static_cast<int32_t>(number);
}

} // namespace

std::expected<DocAutoParam, AutomationError> decode_automation(std::string_view text, int32_t up_to) {
	if (text.empty()) {
		return std::unexpected(AutomationError::NoValue);
	}
	DocAutoParam lane;
	if (!text.starts_with("0x")) {
		set_base(lane, 0, decimal_value(text));
		return lane;
	}
	text.remove_prefix(2);
	if (text.size() < kBaseWidth) {
		return std::unexpected(AutomationError::NoValue);
	}
	set_base(lane, 0, static_cast<int32_t>(serialization::hex_value(text.substr(0, kBaseWidth))));
	text.remove_prefix(kBaseWidth);
	if (up_to == 0) {
		return lane;
	}
	(void)lane.nodes.reserveExtra(static_cast<int32_t>(text.size() / kNodeWidth)); // a failure shows at the insert
	int32_t previous = -1;
	for (; text.size() >= kNodeWidth; text.remove_prefix(kNodeWidth)) {
		const auto value = static_cast<int32_t>(serialization::hex_value(text.substr(0, kBaseWidth)));
		const uint32_t word = serialization::hex_value(text.substr(kBaseWidth, kBaseWidth));
		const bool interpolated = (word & kInterpolatedBit) != 0;
		const auto pos = static_cast<int32_t>(word & ~kInterpolatedBit);
		if (pos <= previous) {
			continue;
		}
		if (pos >= up_to) {
			if (pos == up_to && (lane.nodes.empty() || lane.nodes[0].pos != 0)) {
				const EditGuard guard{ModelEdit::NODE_KERNEL}; // a node insert at an index is a section's
				if (!lane.nodes.insertAt(0).has_value()) {
					return std::unexpected(AutomationError::OutOfMemory);
				}
				lane.nodes[0] = RelativeParamNode{.pos = 0};
				lane.nodes[0].set_interpolated(interpolated);
				set_node_value(0, lane, lane.nodes[0], value);
			}
			break;
		}
		previous = pos;
		const auto at = lane.nodes.insertSorted(pos, true);
		if (!at) {
			return std::unexpected(AutomationError::OutOfMemory);
		}
		set_node_value(0, lane, lane.nodes[*at], value);
		lane.nodes[*at].set_interpolated(interpolated);
	}
	return lane;
}

std::expected<DocAutoParam, AutomationError> decode_automation(const serialization::Value& leaf, int32_t up_to) {
	const std::string* text = serialization::text_of(&leaf);
	if (text == nullptr) {
		return std::unexpected(AutomationError::NoValue);
	}
	return decode_automation(*text, up_to);
}

serialization::Value encode_layered_lane(const DocAutoParam& lane, bool with_nodes) {
	serialization::Value map = serialization::Value::makeMap();
	map.set("clipOffset", serialization::Value::makeNumber(lane.clip_offset));
	if (with_nodes && !lane.nodes.empty()) {
		serialization::Value nodes = serialization::Value::makeArray();
		for (const RelativeParamNode& node : lane.nodes) {
			serialization::Value entry = serialization::Value::makeArray();
			entry.append(serialization::Value::makeNumber(node.pos));
			entry.append(serialization::Value::makeNumber(node.interpolated() ? 1 : 0));
			entry.append(serialization::Value::makeNumber(node.offset()));
			nodes.append(std::move(entry));
		}
		map.set("nodes", std::move(nodes));
	}
	return map;
}

namespace {

/// @brief A scalar as a decimal int64; nullopt when @p node is not a scalar or not a whole number.
std::optional<int64_t> int64_of(const serialization::Value& node) {
	const std::string* text = serialization::text_of(&node);
	if (text == nullptr) {
		return std::nullopt;
	}
	int64_t value = 0;
	const auto [end, error] = std::from_chars(text->data(), text->data() + text->size(), value, 10);
	if (error != std::errc{} || end != text->data() + text->size()) {
		return std::nullopt;
	}
	return value;
}

} // namespace

std::expected<DocAutoParam, AutomationError> decode_layered_lane(const serialization::Value& map, int32_t up_to) {
	if (!map.isMap()) {
		return std::unexpected(AutomationError::NoValue);
	}
	DocAutoParam lane;
	const serialization::Value* clip_offset = map.find("clipOffset");
	const int64_t offset = clip_offset != nullptr ? int64_of(*clip_offset).value_or(0) : 0;
	if (!loadable(offset)) {
		return std::unexpected(AutomationError::OutOfRange);
	}
	lane.clip_offset = offset;
	const serialization::Value* nodes = map.find("nodes");
	if (up_to == 0 || nodes == nullptr || !nodes->isArray()) {
		return lane;
	}
	if (!lane.nodes.reserveExtra(static_cast<int32_t>(nodes->items().size()))) {
		return std::unexpected(AutomationError::OutOfMemory);
	}
	int32_t previous = -1;
	for (const serialization::Value& entry : nodes->items()) {
		if (!entry.isArray() || entry.items().size() != 3) {
			continue;
		}
		const std::span<const serialization::Value> fields{entry.items()};
		const std::optional<int64_t> pos = int64_of(fields[0]);
		const std::optional<int64_t> node_offset = int64_of(fields[2]);
		if (!pos || !node_offset) {
			continue;
		}
		if (!loadable(*node_offset)) {
			return std::unexpected(AutomationError::OutOfRange);
		}
		if (*pos <= previous || *pos < 0) {
			continue;
		}
		if (*pos >= up_to) {
			break;
		}
		previous = static_cast<int32_t>(*pos);
		const auto at = lane.nodes.insertSorted(previous, true);
		if (!at) {
			return std::unexpected(AutomationError::OutOfMemory);
		}
		lane.nodes[*at].set_offset(*node_offset);
		lane.nodes[*at].set_interpolated(int64_of(fields[1]).value_or(0) != 0);
	}
	return lane;
}

std::string encode_automation(LaneFrame frame, const DocAutoParam& lane, bool with_nodes, std::optional<int32_t> base) {
	std::string out;
	out.reserve(2 + kBaseWidth + (with_nodes ? lane.nodes.size() * kNodeWidth : 0));
	write_automation(frame, lane, with_nodes, base, [&](const char* piece) { out += piece; });
	return out;
}

} // namespace deluge::project
