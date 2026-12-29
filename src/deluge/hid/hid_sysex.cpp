#include "hid/hid_sysex.h"
#include "base/notify/notice_queue.h"
#include "board_config.h"
#include "definitions_cxx.hpp"
#include "gui/ui_timer_manager.h"
#include "io/midi/midi_engine.h"
#include "memory/heaps.h"
#include "processing/engines/audio_engine.h"
#include "storage/storage_manager.h"
#include "util/misc.h"
import std.compat;
import deluge.midi.seven_bit;

deluge::midi::Device* midiDisplayCable = nullptr;
int32_t midiDisplayUntil = 0;
uint8_t* oledDeltaImage = nullptr;
bool oledDeltaForce = true;

namespace {
/// The panel's bytes, as a sysex display frame is: 128 columns of six 8-pixel pages.
constexpr size_t kFrameBytes = 768;
/// The main panel's last frame, which the shell sent (`showFrame`); none before the first.
PLACE_SDRAM_BSS const uint8_t* g_frame = nullptr;
} // namespace

void HIDSysex::showFrame(std::span<const uint8_t> bytes, uint16_t /*width*/, uint16_t /*height*/) {
	if (bytes.size() < kFrameBytes) {
		return;
	}
	g_frame = bytes.data();
	sendDisplayIfChanged();
}

void HIDSysex::sysexReceived(deluge::midi::GroupRef from, uint8_t* data, int32_t len) {
	if (len < 3) {
		return;
	}
	// first three bytes are already used, next is command. The display is sent to the device later too, so it is the
	// device that is kept.
	switch (data[1]) {
	case 0:
		requestOLEDDisplay(from.device(), data, len);
		break;

	case 2:
		readBlock(from.device());
		break;

	default:
		break;
	}
}

void HIDSysex::requestOLEDDisplay(deluge::midi::Device& cable, uint8_t* data, int32_t len) {
	//	if (data[4] == 0 or data[4] == 1) {
	if (data[2] == 0 or data[2] == 1) {
		// sendOLEDData(device, (data[4] == 1)); // Adjustting by -2 to correct for payload offset.
		sendOLEDData(cable, (data[2] == 1));
	}
	// else if (data[4] == 2 || data[4] == 3) {
	else if (data[2] == 2 || data[2] == 3) {
		// bool force = (data[4] == 3);
		bool force = (data[2] == 3);
		midiDisplayCable = &cable;
		// two seconds
		midiDisplayUntil = AudioEngine::audioSampleTimer + 2 * kSampleRate;
		{
			if (force) {
				oledDeltaForce = true;
			}

			if (oledDeltaImage == nullptr) {
				oledDeltaImage = (uint8_t*)deluge::memory::alloc_fast(
				    sizeof(uint8_t[OLED_MAIN_HEIGHT_PIXELS >> 3][OLED_MAIN_WIDTH_PIXELS]));
			}
		}
		sendDisplayIfChanged();
	}
}

void HIDSysex::sendDisplayIfChanged() {
	// NB: timer is only used for throttling, under good conditions sending
	// is driven by the display subsystem only
	uiTimerManager.unsetTimer(TimerName::SYSEX_DISPLAY);
	if (midiDisplayCable == nullptr || AudioEngine::audioSampleTimer > midiDisplayUntil) {
		return;
	}
	// not exact, but if more than half than the serial buffer is still full,
	// we need to slow down a little. (USB buffer is larger and should be consumed much quicker)
	if (midiEngine.send_buffer_space(*midiDisplayCable) < 512) {
		uiTimerManager.setTimer(TimerName::SYSEX_DISPLAY, 100);
		return;
	}

	sendOLEDDataDelta(*midiDisplayCable, false);
}

void HIDSysex::sendOLEDData(deluge::midi::Device& cable, bool rle) {
	{
		const int32_t data_size = 768;
		const int32_t max_packed_size = 922;
		// 		uint8_t reply_hdr[5] = {0xf0, 0x7d, 0x02, 0x40, rle ? 0x01_u8 : 0x00_u8};
		uint8_t reply_hdr[8] = {0xF0, 0x00, 0x21, 0x7B, 0x01, 0x02, 0x40, rle ? 0x01_u8 : 0x00_u8};
		uint8_t* reply = midiEngine.sysex_fmt_buffer;
		// 		memcpy(reply, reply_hdr, 5);
		memcpy(reply, reply_hdr, 8); //
		                             //		reply[5] = 0; // nominally 32*data[5] is start pos for a delta
		reply[8] = 0;                // nominally 32*data[8] is start pos for a delta //

		const std::span<std::uint8_t> packedOut{reply + 9, max_packed_size};
		if (g_frame == nullptr) {
			return;
		}
		const std::span<const std::uint8_t> image{g_frame, data_size};
		const std::optional<std::size_t> packed =
		    rle ? deluge::midi::seven_bit::pack_rle(packedOut, image) : deluge::midi::seven_bit::pack(packedOut, image);
		if (!packed) {
			(void)deluge::base::notify::notice_popup("error: fail", 0, false);
			return;
		}
		reply[9 + *packed] = 0xf7; // end of transmission
		midiEngine.send_sysex(cable, reply, static_cast<int32_t>(*packed + 10));
	}
}

void HIDSysex::sendOLEDDataDelta(deluge::midi::Device& cable, bool force) {
	const int32_t data_size = 768;
	const int32_t max_packed_size = 922;

	const uint8_t* current = g_frame;
	if (current == nullptr) {
		return;
	}

	// The copy of what was last sent, allocated when the mirror was asked for; if that allocation failed, try again,
	// and send nothing while there is none (main #5385)
	if (oledDeltaImage == nullptr) {
		oledDeltaImage =
		    (uint8_t*)deluge::memory::alloc_fast(sizeof(uint8_t[OLED_MAIN_HEIGHT_PIXELS >> 3][OLED_MAIN_WIDTH_PIXELS]));
		if (oledDeltaImage == nullptr) {
			return;
		}
		oledDeltaForce = true; // nothing has been sent from this copy yet
	}

	int32_t first_change = 9000;
	int32_t last_change = 0;
	const int32_t* blkdata_new = reinterpret_cast<const int32_t*>(current);
	int32_t* blkdata_old = (int32_t*)oledDeltaImage;

	const int32_t word_size = data_size >> 2;

	if (force || oledDeltaForce) {
		first_change = 0;
		last_change = word_size - 1;
	}
	else {
		for (int32_t blk = 0; blk < word_size; blk++) {
			if (blkdata_new[blk] != blkdata_old[blk]) {
				if (first_change > blk) {
					first_change = blk;
				}
				last_change = blk;
			}
		}
	}

	if (first_change > word_size) {
		return;
	}

	int start = first_change / 2;
	int len = (last_change / 2) - start + 1;
	//	int8_t reply_hdr[5] = {0xf0, 0x7d, 0x02, 0x40, 0x02};
	uint8_t reply_hdr[8] = {0xF0, 0x00, 0x21, 0x7B, 0x01, 0x02, 0x40, 0x02};
	uint8_t* reply = midiEngine.sysex_fmt_buffer;
	memcpy(reply, reply_hdr, sizeof(reply_hdr));
	//	reply[5] = start;
	reply[sizeof(reply_hdr) + 0] = start;
	//  reply[6] = len;
	reply[sizeof(reply_hdr) + 1] = len;
	const std::optional<std::size_t> packed = deluge::midi::seven_bit::pack_rle(
	    {reply + 10, max_packed_size}, {current + (8 * start), static_cast<std::size_t>(8 * len)});
	if (!packed || *packed == 0) {
		return;
	}
	memcpy(oledDeltaImage + (8 * start), current + (8 * start), 8 * len);
	oledDeltaForce = false;
	reply[10 + *packed] = 0xf7; // end of transmission
	midiEngine.send_sysex(cable, reply, static_cast<int32_t>(*packed + 11));
}

void HIDSysex::readBlock(deluge::midi::Device& cable) {
	const int32_t data_size = 768;
	const int32_t max_packed_size = 922;
	uint8_t reply_hdr[8] = {0xF0, 0x00, 0x21, 0x7B, 0x01, 0x02, 0x40, 0x00};
	uint8_t* reply = midiEngine.sysex_fmt_buffer;
	// 		memcpy(reply, reply_hdr, 5);
	memcpy(reply, reply_hdr, 8); //
	                             //		reply[5] = 0; // nominally 32*data[5] is start pos for a delta
	reply[8] = 0;                // nominally 32*data[8] is start pos for a delta //

	const std::span<const std::uint8_t> srcBlock{reinterpret_cast<const uint8_t*>(smDeserializer.fileClusterBuffer),
	                                             data_size};
	const std::optional<std::size_t> packed = deluge::midi::seven_bit::pack({reply + 9, max_packed_size}, srcBlock);
	if (!packed) {
		(void)deluge::base::notify::notice_popup("error: fail", 0, false);
		return;
	}
	reply[9 + *packed] = 0xf7; // end of transmission
	midiEngine.send_sysex(cable, reply, static_cast<int32_t>(*packed + 10));
}
