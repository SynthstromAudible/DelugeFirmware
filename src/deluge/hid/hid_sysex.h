#include "definitions_cxx.hpp"
#include "io/midi/midi_device_manager.h"

namespace HIDSysex {
void requestOLEDDisplay(deluge::midi::Device& cable, uint8_t* data, int32_t len);
void sysexReceived(deluge::midi::Device& cable, uint8_t* data, int32_t len);
void sendOLEDData(deluge::midi::Device& cable, bool rle);
void sendOLEDDataDelta(deluge::midi::Device& cable, bool force);
void sendDisplayIfChanged();
void readBlock(deluge::midi::Device& cable);
} // namespace HIDSysex
