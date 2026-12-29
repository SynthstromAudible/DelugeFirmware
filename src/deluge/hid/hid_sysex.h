import std.compat;
import deluge.midi.device;

namespace HIDSysex {
void requestOLEDDisplay(deluge::midi::Device& cable, uint8_t* data, int32_t len);
void sysexReceived(deluge::midi::GroupRef from, uint8_t* data, int32_t len);
void sendOLEDData(deluge::midi::Device& cable, bool rle);
void sendOLEDDataDelta(deluge::midi::Device& cable, bool force);
void sendDisplayIfChanged();
/// @brief The main panel's frame the shell just sent, mirrored to a cable that asked for the display (the shell's
///        `MirrorSink`). The bytes stay the shell's, read again by each later send.
void showFrame(std::span<const uint8_t> bytes, uint16_t width, uint16_t height);
void readBlock(deluge::midi::Device& cable);
} // namespace HIDSysex
