/// @file
/// @brief The event drain's app-loop job: the ring's frames down the MIDI debug cable.

#include "io/debug/event_drain.h"
#include "io/debug/print.h"
#include "io/midi/midi_engine.h"
#include "libdeluge/trace.h"

import std;

namespace deluge::debug {
namespace {

/// The most frame bytes one message carries.
constexpr std::size_t kFramesMax = 512;
static_assert(drainPacketMax(kFramesMax) <= sizeof(MidiEngine::sysex_fmt_buffer),
              "a drain's message must fit the SysEx buffer, or its frames, already out of the ring, are lost");

} // namespace

void drainEvents() {
	// The frames leave the ring when they are taken, so only take them when the cable's sender will send them.
	if (Debug::midiDebugCable == nullptr || !midiEngine.can_send_sysex(*Debug::midiDebugCable)) {
		return;
	}
	std::array<std::uint8_t, kFramesMax> frames; // NOLINT(cppcoreguidelines-pro-type-member-init): drain writes it
	const std::size_t n = deluge_trace_drain(frames.data(), frames.size());
	if (n == 0) {
		return;
	}
	const std::span<std::uint8_t> out{midiEngine.sysex_fmt_buffer};
	const std::size_t len = drainPacket(out, std::span{frames}.first(n));
	midiEngine.send_sysex(*Debug::midiDebugCable, out.data(), static_cast<std::int32_t>(len));
}

} // namespace deluge::debug
