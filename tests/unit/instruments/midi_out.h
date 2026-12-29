// The MIDI the firmware sends out of its DIN port, read from the serial port's buffer (unbuilt_drivers.cpp), which
// nothing on the host empties. A message the MIDI engine queues to send later (MidiEngine::queueMIDI()) is sent when
// it's read, as the MIDI output timer would send it.
#pragma once
#include "OSLikeStuff/timers_interrupts/timers_interrupts.h"
#include "RZA1/uart/sio_char.h"
#include "definitions.h"
#include "drivers/uart/uart.h"
#include "io/midi/midi_engine.h"
#include <cstdint>
#include <vector>

namespace {
// A CC message sent: its channel, number and value.
struct SentCC {
	uint8_t channel;
	uint8_t number;
	uint8_t value;
};

// What's sent from when this is made: what was queued or buffered before is sent and passed over.
class SentMidi {
public:
	SentMidi() { start_ = flushed(); }

	// The CCs sent since this was made or last read, in the order sent. Other messages are passed over.
	std::vector<SentCC> ccs() {
		const uint32_t end = flushed();
		std::vector<uint8_t> bytes;
		for (uint32_t pos = start_; pos != end; pos = (pos + 1) & (MIDI_TX_BUFFER_SIZE - 1)) {
			bytes.push_back(static_cast<uint8_t>(midiTxBuffer[pos]));
		}
		start_ = end;
		std::vector<SentCC> sent;
		for (size_t i = 0; i < bytes.size(); ++i) {
			// The firmware sends each message's status byte (MidiEngine::sendSerialMidi()).
			if ((bytes[i] & 0xF0) == 0xB0 && i + 2 < bytes.size()) {
				sent.push_back(
				    {.channel = static_cast<uint8_t>(bytes[i] & 0x0F), .number = bytes[i + 1], .value = bytes[i + 2]});
				i += 2;
			}
		}
		return sent;
	}

private:
	// Sends everything the MIDI engine has queued, returning where the serial buffer's writing has got to.
	static uint32_t flushed() {
		{
			CriticalSectionGuard guard;
			midiEngine.flushAllQueuedMIDI(guard);
		}
		return uartItems[UART_ITEM_MIDI].txBufferWritePos;
	}

	uint32_t start_ = 0;
};
} // namespace
