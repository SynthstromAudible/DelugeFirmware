// Firmware the instrument tests refer to and don't build. The MIDI engine: sending MIDI.
// Each function here has the firmware's signature and fails the test which calls it (unbuilt.h).
#include "io/midi/midi_engine.h"
#include "unbuilt.h"

// NOLINTBEGIN(readability-convert-member-functions-to-static,readability-make-member-function-const)
void MidiEngine::flushUSBMIDIOutput() {
	unbuiltFirmware();
}
void MidiEngine::sendAllNotesOff(MIDISource /*source*/, int32_t /*channel*/, int32_t /*filter*/) {
	unbuiltFirmware();
}
void MidiEngine::sendBank(MIDISource /*source*/, int32_t /*channel*/, int32_t /*num*/, int32_t /*filter*/) {
	unbuiltFirmware();
}
void MidiEngine::sendCC(MIDISource /*source*/, int32_t /*channel*/, int32_t /*cc*/, int32_t /*value*/,
                        int32_t /*filter*/) {
	unbuiltFirmware();
}
void MidiEngine::sendChannelAftertouch(MIDISource /*source*/, int32_t /*channel*/, int32_t /*value*/,
                                       int32_t /*filter*/) {
	unbuiltFirmware();
}
void MidiEngine::sendClock(MIDISource /*source*/, bool /*sendUSB*/, int32_t /*howMany*/) {
	unbuiltFirmware();
}
void MidiEngine::sendContinue(MIDISource /*source*/) {
	unbuiltFirmware();
}
void MidiEngine::sendNote(MIDISource /*source*/, bool /*on*/, int32_t /*note*/, uint8_t /*velocity*/,
                          uint8_t /*channel*/, int32_t /*filter*/) {
	unbuiltFirmware();
}
void MidiEngine::sendPGMChange(MIDISource /*source*/, int32_t /*channel*/, int32_t /*pgm*/, int32_t /*filter*/) {
	unbuiltFirmware();
}
void MidiEngine::sendPitchBend(MIDISource /*source*/, int32_t /*channel*/, uint16_t /*bend*/, int32_t /*filter*/) {
	unbuiltFirmware();
}
void MidiEngine::sendPolyphonicAftertouch(MIDISource /*source*/, int32_t /*channel*/, int32_t /*value*/,
                                          uint8_t /*noteCode*/, int32_t /*filter*/) {
	unbuiltFirmware();
}
void MidiEngine::sendPositionPointer(MIDISource /*source*/, uint16_t /*positionPointer*/) {
	unbuiltFirmware();
}
void MidiEngine::sendSerialMidi(MIDIMessage /*message*/) {
	unbuiltFirmware();
}
void MidiEngine::sendStart(MIDISource /*source*/) {
	unbuiltFirmware();
}
void MidiEngine::sendStop(MIDISource /*source*/) {
	unbuiltFirmware();
}
void MidiEngine::sendSubBank(MIDISource /*source*/, int32_t /*channel*/, int32_t /*num*/, int32_t /*filter*/) {
	unbuiltFirmware();
}
// NOLINTEND(readability-convert-member-functions-to-static,readability-make-member-function-const)
