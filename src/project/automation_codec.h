#pragma once

/// @file
/// @brief One automation value as a file writes it: a decimal base, or `0x`, an 8-digit hex base and, after it,
/// 16-digit node records (the value, then the position with bit 31 its interpolation flag).

#include "project/param_automation.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "serialization/value.h"

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::project {

/// @brief Why a value gave no lane.
enum class AutomationError : uint8_t {
	NoValue,     ///< the value is empty, or no text: the lane keeps what it had
	OutOfMemory, ///< its nodes did not fit
	OutOfRange,  ///< a value beyond what a load accepts (loadable): the lane is not read
};

/// @brief The lane @p text holds, as the firmware's reader takes it.
///
/// A text without `0x` is a decimal base (a sign, then digits, in at most 11 chars) and no nodes. A hex text's nodes
/// are read up to @p up_to: none at all when it is 0; a node at or before the one before it is dropped; the first node
/// at or past @p up_to ends the read, except that one exactly at it is read at position 0 when there is no node there
/// (firmware 3.1.5 and older wrote it so). The lane is over baseline 0: its clip value is the base, and each node holds
/// its value's offset from it.
/// @param text  The value's text.
/// @param up_to The automation's bound in ticks.
/// @return The lane, or NoValue for an empty text, or OutOfMemory.
[[nodiscard]] std::expected<DocAutoParam, AutomationError> decode_automation(std::string_view text, int32_t up_to);

/// @brief The lane a leaf value holds (decode_automation of its text).
/// @param leaf  The value; NoValue when it is not a scalar.
/// @param up_to The automation's bound in ticks.
/// @return The lane, or why there is none.
[[nodiscard]] std::expected<DocAutoParam, AutomationError> decode_automation(const serialization::Value& leaf,
                                                                             int32_t up_to);

/// @brief @p lane as our JSON saves a layered lane: `clipOffset`, its offset from its owner's baseline (int64, in
/// decimal), and with @p with_nodes `nodes`, each node as `[position, interpolated (0 or 1), offset from the clip
/// value]` (an absolute lane's, tempo's, converted: it has no baseline). A lane with no nodes writes none.
/// @param lane       The lane, as its store holds it.
/// @param with_nodes Whether its nodes are written.
/// @return The lane's map.
[[nodiscard]] serialization::Value encode_layered_lane(const DocAutoParam& lane, bool with_nodes);

/// @brief The lane a layered lane's map holds, as encode_layered_lane writes it: its offset and its nodes, read up to
/// @p up_to as decode_automation reads them (none with a bound of 0; a node at or before the one before it, or at or
/// past the bound, is dropped). A missing `clipOffset` is 0.
/// @param map   The lane's map; NoValue when it is not a map.
/// @param up_to The automation's bound in ticks.
/// @return The lane; OutOfRange where an offset is beyond 2^52 (loadable), or OutOfMemory.
[[nodiscard]] std::expected<DocAutoParam, AutomationError> decode_layered_lane(const serialization::Value& map,
                                                                               int32_t up_to);

/// @brief The largest magnitude a value of #5425's layered string holds (its node storage's limit over 8): a clip
/// value or offset past it makes the string, or its curve from there, unreadable.
inline constexpr int64_t kMaxLayeredStringMagnitude = (int64_t{1} << 52) - 1;

/// @brief A param as #5425's layered string holds it.
struct LayeredString {
	int64_t clip_value{};  ///< unclamped, absolute
	ParamNodeVector nodes; ///< offsets from clip_value; capacity == size
};

/// @brief Why a layered string gave no param.
enum class LayeredStringError : uint8_t {
	Unsupported, ///< not version 1, or its clip value cut short, not hex or too large: the param is left as it was
	OutOfMemory, ///< its nodes did not fit: the load fails
};

/// @brief Whether @p text is #5425's layered string: a decimal version and `:` begin it (a legacy `0x…` or decimal
/// value has no `:`). decode_automation reads such a string as its version number, so a caller holding a string asks
/// this first; decode_layered_string reads version 1 and leaves the param as it was for any other.
/// @param text The value's text.
/// @return Whether it is to be read by decode_layered_string.
[[nodiscard]] constexpr bool is_layered_string(std::string_view text) {
	const std::size_t digits = text.find_first_not_of("0123456789");
	return digits != 0 && digits != std::string_view::npos && text[digits] == ':';
}

/// @brief The param #5425's layered string @p text holds: `1:`, its clip value, then each node's position (bit 31
/// interpolated) as 8 hex digits and its offset from the clip value. A value is 8 hex digits (32 bits, two's
/// complement) or `w` and 16 (64 bits, the high half first), in either case.
///
/// A bad node ends the curve there, keeping the nodes before it: a position that is not hex, an offset that is not hex,
/// is cut short or is past kMaxLayeredStringMagnitude. A node at or before the one before it is skipped; one at or past
/// @p up_to ends the curve; with @p up_to 0 there are no nodes.
/// @param text  The value's text.
/// @param up_to The automation's read limit in ticks.
/// @return The clip value and the nodes read, or Unsupported (the caller leaves the param as it was) or OutOfMemory.
[[nodiscard]] std::expected<LayeredString, LayeredStringError> decode_layered_string(std::string_view text,
                                                                                     int32_t up_to);

/// @brief Write @p lane as a file writes it, a piece at a time: `0x`, its base in 8 upper-case hex digits and, with
/// @p with_nodes, each node's value and position. Values are written outright: each is resolved over @p frame's
/// baseline and clamped to its range. Each piece is a null-terminated string that lives until @p write returns, so a
/// writer needs no buffer of its own.
/// @param frame      The lane's owner's baseline and its param's range.
/// @param lane       The lane.
/// @param with_nodes Whether its nodes are written.
/// @param base       The base to write instead of the lane's, when given.
/// @param write      Called with each piece.
template <std::invocable<const char*> Write>
void write_automation(LaneFrame frame, const DocAutoParam& lane, bool with_nodes, std::optional<int32_t> base,
                      const Write& write) {
	constexpr uint32_t kInterpolatedBit = 1U << 31;
	std::array<char, 9> digits{};
	const auto hex = [&](uint32_t value) {
		for (std::size_t i = 8; i-- > 0;) {
			const uint32_t nibble = value & 15U;
			digits[i] = static_cast<char>(nibble < 10 ? '0' + nibble : 'A' + nibble - 10);
			value >>= 4;
		}
		write(digits.data());
	};
	write("0x");
	hex(static_cast<uint32_t>(base.value_or(clamp_to(frame.range, clip_value(frame.baseline, lane)))));
	if (with_nodes) {
		for (const RelativeParamNode& node : lane.nodes()) {
			hex(static_cast<uint32_t>(clamp_to(frame.range, node_value(frame.baseline, lane, node))));
			hex(static_cast<uint32_t>(node.pos) | (node.interpolated() ? kInterpolatedBit : 0U));
		}
	}
}

/// @brief @p lane as write_automation writes it, as one string.
/// @param frame      The lane's owner's baseline and its param's range.
/// @param lane       The lane.
/// @param with_nodes Whether its nodes are written.
/// @param base       The base to write instead of the lane's, when given.
/// @return The text.
[[nodiscard]] std::string encode_automation(LaneFrame frame, const DocAutoParam& lane, bool with_nodes,
                                            std::optional<int32_t> base = std::nullopt);

} // namespace deluge::project
