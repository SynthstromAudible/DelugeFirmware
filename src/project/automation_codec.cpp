#include "project/automation_codec.h"

#include "project/edit_guard.h"
#include "serialization/tree.h"

#include <array>
#include <cstddef>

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

/// Append @p value as 8 upper-case hex digits.
void append_hex(std::string& out, uint32_t value) {
	std::array<char, kBaseWidth> digits{};
	for (std::size_t i = kBaseWidth; i-- > 0;) {
		const uint32_t nibble = value & 15U;
		digits[i] = static_cast<char>(nibble < 10 ? '0' + nibble : 'A' + nibble - 10);
		value >>= 4;
	}
	out.append(digits.data(), digits.size());
}

} // namespace

DocAutoParam decode_automation(std::string_view text, int32_t up_to) {
	DocAutoParam lane;
	if (!text.starts_with("0x")) {
		set_base(lane, decimal_value(text));
		return lane;
	}
	text.remove_prefix(2);
	if (text.size() < kBaseWidth) {
		return lane;
	}
	set_base(lane, static_cast<int32_t>(serialization::hex_value(text.substr(0, kBaseWidth))));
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
				if (lane.nodes.insertAt(0).has_value()) {
					lane.nodes[0] = ParamNode{.pos = 0, .value = value, .interpolated = interpolated};
				}
			}
			break;
		}
		previous = pos;
		const int32_t at = lane.nodes.insertSorted(pos, true).value_or(-1);
		if (at < 0) {
			break;
		}
		lane.nodes[at].value = value;
		lane.nodes[at].interpolated = interpolated;
	}
	return lane;
}

std::string encode_automation(const DocAutoParam& lane, bool with_nodes, std::optional<int32_t> base) {
	std::string out = "0x";
	out.reserve(2 + kBaseWidth + (with_nodes ? lane.nodes.size() * kNodeWidth : 0));
	append_hex(out, static_cast<uint32_t>(base.value_or(lane.current_value)));
	if (with_nodes) {
		for (const ParamNode& node : lane.nodes) {
			append_hex(out, static_cast<uint32_t>(node.value));
			append_hex(out, static_cast<uint32_t>(node.pos) | (node.interpolated ? kInterpolatedBit : 0U));
		}
	}
	return out;
}

} // namespace deluge::project
