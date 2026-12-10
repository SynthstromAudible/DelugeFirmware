#pragma once

/// @file
/// @brief One automation value as a file writes it: a decimal base, or `0x`, an 8-digit hex base and, after it,
/// 16-digit node records (the value, then the position with bit 31 its interpolation flag).

#include "project/param_automation.h"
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
	NO_VALUE,      ///< the value is empty, or no text: the lane keeps what it had
	OUT_OF_MEMORY, ///< its nodes did not fit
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
/// @return The lane, or NO_VALUE for an empty text, or OUT_OF_MEMORY.
[[nodiscard]] std::expected<DocAutoParam, AutomationError> decode_automation(std::string_view text, int32_t up_to);

/// @brief The lane a leaf value holds (decode_automation of its text).
/// @param leaf  The value; NO_VALUE when it is not a scalar.
/// @param up_to The automation's bound in ticks.
/// @return The lane, or why there is none.
[[nodiscard]] std::expected<DocAutoParam, AutomationError> decode_automation(const serialization::Value& leaf,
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
		for (const RelativeParamNode& node : lane.nodes) {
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
