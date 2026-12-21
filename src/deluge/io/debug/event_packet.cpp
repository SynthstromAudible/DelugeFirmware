/// @file
/// @brief The event drain's sysex framing, apart from the MIDI engine so the host specs build it alone.

#include "io/debug/event_drain.h"

import std;
import deluge.midi.seven_bit;

namespace deluge::debug {
namespace {

/// The developer sysex header, the debug namespace and its event-frames command.
constexpr std::array<std::uint8_t, 7> kHeader{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x03, 0x41};

} // namespace

std::size_t drainPacket(std::span<std::uint8_t> out, std::span<const std::uint8_t> frames) {
	if (out.size() < kHeader.size() + 1) {
		return 0;
	}
	// The header, the packed frames, the terminator.
	std::ranges::copy(kHeader, out.begin());
	const std::optional<std::size_t> packed =
	    midi::seven_bit::pack(out.subspan(kHeader.size(), out.size() - kHeader.size() - 1), frames);
	if (!packed) {
		return 0;
	}
	const std::size_t end = kHeader.size() + *packed;
	out[end] = 0xF7;
	return end + 1;
}

std::uint32_t hashFrom7Bit(std::span<const std::uint8_t, 5> bytes) {
	std::uint32_t h = 0;
	for (std::size_t i = 0; i < bytes.size(); ++i) {
		h |= static_cast<std::uint32_t>(bytes[i] & 0x7FU) << (7 * i);
	}
	return h;
}

std::optional<std::pair<std::uint32_t, std::uint8_t>> levelCommand(std::span<const std::uint8_t> data) {
	constexpr std::uint8_t kLevel = 0x04;
	if (data.size() < 8 || data[1] != kLevel) {
		return std::nullopt;
	}
	return std::pair{hashFrom7Bit(data.subspan<2, 5>()), data[7]};
}

} // namespace deluge::debug
