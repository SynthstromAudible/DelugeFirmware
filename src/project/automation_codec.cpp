#include "project/automation_codec.h"

#include "project/edit_guard.h"
#include "serialization/tree.h"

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
		return std::unexpected(AutomationError::NO_VALUE);
	}
	DocAutoParam lane;
	if (!text.starts_with("0x")) {
		set_base(lane, 0, decimal_value(text));
		return lane;
	}
	text.remove_prefix(2);
	if (text.size() < kBaseWidth) {
		return std::unexpected(AutomationError::NO_VALUE);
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
					return std::unexpected(AutomationError::OUT_OF_MEMORY);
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
			return std::unexpected(AutomationError::OUT_OF_MEMORY);
		}
		set_node_value(0, lane, lane.nodes[*at], value);
		lane.nodes[*at].set_interpolated(interpolated);
	}
	return lane;
}

std::expected<DocAutoParam, AutomationError> decode_automation(const serialization::Value& leaf, int32_t up_to) {
	const std::string* text = serialization::text_of(&leaf);
	if (text == nullptr) {
		return std::unexpected(AutomationError::NO_VALUE);
	}
	return decode_automation(*text, up_to);
}

std::string encode_automation(LaneFrame frame, const DocAutoParam& lane, bool with_nodes, std::optional<int32_t> base) {
	std::string out;
	out.reserve(2 + kBaseWidth + (with_nodes ? lane.nodes.size() * kNodeWidth : 0));
	write_automation(frame, lane, with_nodes, base, [&](const char* piece) { out += piece; });
	return out;
}

} // namespace deluge::project
