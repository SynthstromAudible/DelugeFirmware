/// @file
/// @brief The event drain's sysex framing, apart from the MIDI engine so the host specs build it alone.

#include "io/debug/event_drain.h"

import std;

namespace deluge::debug {
namespace {

/// The developer sysex header, the debug namespace and its event-frames command.
constexpr std::array<std::uint8_t, 7> kHeader{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x03, 0x41};
/// Bytes per packed group: seven carried, plus the byte of their high bits.
constexpr std::size_t kGroup = 7;

} // namespace

std::size_t drainPacket(std::span<std::uint8_t> out, std::span<const std::uint8_t> frames) {
	if (out.size() < kHeader.size() + 1) {
		return 0;
	}
	std::ranges::copy(kHeader, out.begin());
	std::size_t at = kHeader.size();
	for (auto rest = frames; !rest.empty();) {
		const auto group = rest.first(std::min(rest.size(), kGroup));
		if (at + 1 + group.size() + 1 > out.size()) {
			return 0;
		}
		std::uint8_t& high = out[at++];
		high = 0;
		for (std::size_t j = 0; j < group.size(); ++j) {
			out[at++] = group[j] & 0x7FU;
			high |= static_cast<std::uint8_t>((group[j] >> 7U) << j);
		}
		rest = rest.subspan(group.size());
	}
	out[at] = 0xF7;
	return at + 1;
}

std::size_t framesFitting(std::size_t room, std::size_t cap) {
	// n frame bytes take n + ceil(n / 7) packed, plus the header and the terminator: 7/8 of what is left is a safe
	// bound, and a shift keeps it off the integer divider.
	const std::size_t framing = kHeader.size() + 1 + 1;
	return room <= framing ? 0 : std::min(((room - framing) * 7) >> 3U, cap);
}

std::uint32_t hashFrom7Bit(std::span<const std::uint8_t, 5> bytes) {
	std::uint32_t h = 0;
	for (std::size_t i = 0; i < bytes.size(); ++i) {
		h |= static_cast<std::uint32_t>(bytes[i] & 0x7FU) << (7 * i);
	}
	return h;
}

} // namespace deluge::debug
