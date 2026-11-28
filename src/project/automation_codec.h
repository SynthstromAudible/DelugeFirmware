#pragma once

/// @file
/// @brief One automation value as a file writes it: a decimal base, or `0x`, an 8-digit hex base and, after it,
/// 16-digit node records (the value, then the position with bit 31 its interpolation flag).

#include "project/param_automation.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::project {

/// @brief The lane @p text holds, as the firmware's reader takes it.
///
/// A text without `0x` is a decimal base (a sign, then digits, in at most 11 chars) and no nodes. A hex text's nodes
/// are read up to @p up_to: none at all when it is 0; a node at or before the one before it is dropped; the first node
/// at or past @p up_to ends the read, except that one exactly at it is read at position 0 when there is no node there
/// (firmware 3.1.5 and older wrote it so). If memory runs out part-way, the lane holds the nodes read so far.
/// @param text  The value's text.
/// @param up_to The automation's bound in ticks.
/// @return The lane.
[[nodiscard]] DocAutoParam decode_automation(std::string_view text, int32_t up_to);

/// @brief @p lane as a file writes it: `0x`, its base in upper-case hex and, with @p with_nodes, each node.
/// @param lane       The lane.
/// @param with_nodes Whether its nodes are written.
/// @param base       The base to write instead of the lane's, when given.
/// @return The text.
[[nodiscard]] std::string encode_automation(const DocAutoParam& lane, bool with_nodes,
                                            std::optional<int32_t> base = std::nullopt);

} // namespace deluge::project
