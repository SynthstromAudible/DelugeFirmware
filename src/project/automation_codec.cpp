#include "project/automation_codec.h"

#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
#include "serialization/tree.h"
#include "serialization/value.h"

#include <bit>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>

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

/// A layered string's version prefix, and the marker of a wide value.
constexpr std::string_view kLayeredVersion = "1:";
constexpr char kWideMarker = 'w';

/// How a layered string's value read: Ended where the string ran out first.
enum class ValueRead : uint8_t { Ok, Ended, Invalid };

/// Exactly 8 hex digits, in either case, as 32 bits; nothing for anything else (a sign, a `0x`, a short run).
std::optional<uint32_t> hex32(std::string_view digits) {
	if (digits.size() != kBaseWidth) {
		return std::nullopt;
	}
	uint32_t value = 0;
	for (const char c : digits) {
		uint32_t nibble = 0;
		if (c >= '0' && c <= '9') {
			nibble = static_cast<uint32_t>(c - '0');
		}
		else if (c >= 'a' && c <= 'f') {
			nibble = static_cast<uint32_t>(c - 'a' + 10);
		}
		else if (c >= 'A' && c <= 'F') {
			nibble = static_cast<uint32_t>(c - 'A' + 10);
		}
		else {
			return std::nullopt;
		}
		value = (value << 4) | nibble;
	}
	return value;
}

/// The value at the front of @p text (8 hex digits, or `w` and 16), consumed.
ValueRead read_layered_value(std::string_view& text, int64_t& value) {
	if (text.empty()) {
		return ValueRead::Ended;
	}
	if (text.front() == kWideMarker) {
		if (text.size() < 1 + 2 * kBaseWidth) {
			return ValueRead::Ended;
		}
		const std::optional<uint32_t> high = hex32(text.substr(1, kBaseWidth));
		const std::optional<uint32_t> low = hex32(text.substr(1 + kBaseWidth, kBaseWidth));
		if (!high || !low) {
			return ValueRead::Invalid;
		}
		value = std::bit_cast<int64_t>((uint64_t{*high} << 32) | *low);
		text.remove_prefix(1 + 2 * kBaseWidth);
	}
	else {
		if (text.size() < kBaseWidth) {
			return ValueRead::Ended;
		}
		const std::optional<uint32_t> bits = hex32(text.substr(0, kBaseWidth));
		if (!bits) {
			return ValueRead::Invalid;
		}
		value = std::bit_cast<int32_t>(*bits);
		text.remove_prefix(kBaseWidth);
	}
	return value >= -kMaxLayeredStringMagnitude && value <= kMaxLayeredStringMagnitude ? ValueRead::Ok
	                                                                                   : ValueRead::Invalid;
}

/// Calls @p visit(pos, interpolated, offset) for each node of a layered string's curve @p nodes kept as
/// decode_layered_string keeps them.
template <typename Visit>
void for_each_layered_node(std::string_view nodes, int32_t up_to, const Visit& visit) {
	if (up_to == 0) {
		return;
	}
	int32_t previous = -1;
	while (nodes.size() >= kBaseWidth) {
		const std::optional<uint32_t> word = hex32(nodes.substr(0, kBaseWidth));
		if (!word) {
			return;
		}
		nodes.remove_prefix(kBaseWidth);
		int64_t offset = 0;
		if (read_layered_value(nodes, offset) != ValueRead::Ok) {
			return;
		}
		const auto pos = static_cast<int32_t>(*word & ~kInterpolatedBit);
		if (pos <= previous) {
			continue;
		}
		if (pos >= up_to) {
			return;
		}
		previous = pos;
		visit(pos, (*word & kInterpolatedBit) != 0, offset);
	}
}

} // namespace

std::expected<LayeredString, LayeredStringError> decode_layered_string(std::string_view text, int32_t up_to) {
	if (!text.starts_with(kLayeredVersion)) {
		return std::unexpected(LayeredStringError::Unsupported);
	}
	text.remove_prefix(kLayeredVersion.size());
	LayeredString read;
	if (read_layered_value(text, read.clip_value) != ValueRead::Ok) {
		return std::unexpected(LayeredStringError::Unsupported);
	}
	// Counted first, so the curve holds exactly its nodes: a string's length bounds them only loosely (a wide offset,
	// a read limit)
	int32_t count = 0;
	for_each_layered_node(text, up_to, [&](int32_t, bool, int64_t) { ++count; });
	if (count == 0) {
		return read;
	}
	if (!read.nodes.reserveExtra(count)) {
		return std::unexpected(LayeredStringError::OutOfMemory);
	}
	bool fits = true;
	for_each_layered_node(text, up_to, [&](int32_t pos, bool interpolated, int64_t offset) {
		const auto at = read.nodes.insertSorted(pos, true);
		if (!at) {
			fits = false;
			return;
		}
		read.nodes[*at].set_offset(offset);
		read.nodes[*at].set_interpolated(interpolated);
	});
	if (!fits) {
		return std::unexpected(LayeredStringError::OutOfMemory);
	}
	return read;
}

std::expected<DocAutoParam, AutomationError> decode_automation(std::string_view text, int32_t up_to) {
	const project::LaneWriteScope lane_scope{project::LaneWrite::Fresh}; // a lane the decode builds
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
	ParamNodeVector& lane_nodes = lane.write_nodes();
	std::ignore =
	    lane_nodes.reserveExtra(static_cast<int32_t>(text.size() / kNodeWidth)); // a failure shows at the insert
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
			if (pos == up_to && (lane_nodes.empty() || lane_nodes[0].pos != 0)) {
				const EditGuard guard{ModelEdit::NODE_KERNEL}; // a node insert at an index is a section's
				if (!lane_nodes.insertAt(0).has_value()) {
					return std::unexpected(AutomationError::OutOfMemory);
				}
				lane_nodes[0] = RelativeParamNode{.pos = 0};
				lane_nodes[0].set_interpolated(interpolated);
				set_node_value(0, lane, lane_nodes[0], value);
			}
			break;
		}
		previous = pos;
		const auto at = lane_nodes.insertSorted(pos, true);
		if (!at) {
			return std::unexpected(AutomationError::OutOfMemory);
		}
		set_node_value(0, lane, lane_nodes[*at], value);
		lane_nodes[*at].set_interpolated(interpolated);
	}
	return lane;
}

std::expected<DocAutoParam, AutomationError> decode_automation(const serialization::Value& leaf, int32_t up_to) {
	const project::LaneWriteScope lane_scope{project::LaneWrite::Fresh}; // a lane the decode builds
	const std::string* text = serialization::text_of(&leaf);
	if (text == nullptr) {
		return std::unexpected(AutomationError::NoValue);
	}
	return decode_automation(*text, up_to);
}

serialization::Value encode_layered_lane(const DocAutoParam& lane, bool with_nodes) {
	serialization::Value map = serialization::Value::make_map();
	map.set("clipOffset", serialization::Value::make_integer(lane.clip_offset));
	if (with_nodes && !lane.nodes().empty()) {
		serialization::Value nodes = serialization::Value::make_array();
		// A node is written as its offset from the clip value whatever the lane holds: an absolute lane (tempo's,
		// which has no baseline) holds its nodes' values
		const int64_t shift = lane.absolute_nodes ? -lane.clip_offset : 0;
		for (const RelativeParamNode& node : lane.nodes()) {
			serialization::Value entry = serialization::Value::make_array();
			entry.append(serialization::Value::make_integer(node.pos));
			entry.append(serialization::Value::make_integer(node.interpolated() ? 1 : 0));
			entry.append(serialization::Value::make_integer(add_saturating(node.offset(), shift)));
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
	const project::LaneWriteScope lane_scope{project::LaneWrite::Fresh}; // a lane the decode builds
	if (!map.is_map()) {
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
	if (up_to == 0 || nodes == nullptr || !nodes->is_array()) {
		return lane;
	}
	ParamNodeVector& lane_nodes = lane.write_nodes();
	if (!lane_nodes.reserveExtra(static_cast<int32_t>(nodes->items().size()))) {
		return std::unexpected(AutomationError::OutOfMemory);
	}
	int32_t previous = -1;
	for (const serialization::Value& entry : nodes->items()) {
		if (!entry.is_array() || entry.items().size() != 3) {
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
		const auto at = lane_nodes.insertSorted(previous, true);
		if (!at) {
			return std::unexpected(AutomationError::OutOfMemory);
		}
		lane_nodes[*at].set_offset(*node_offset);
		lane_nodes[*at].set_interpolated(int64_of(fields[1]).value_or(0) != 0);
	}
	return lane;
}

std::string encode_automation(LaneFrame frame, const DocAutoParam& lane, bool with_nodes, std::optional<int32_t> base) {
	std::string out;
	out.reserve(2 + kBaseWidth + (with_nodes ? lane.nodes().size() * kNodeWidth : 0));
	write_automation(frame, lane, with_nodes, base, [&](const char* piece) { out += piece; });
	return out;
}

} // namespace deluge::project
