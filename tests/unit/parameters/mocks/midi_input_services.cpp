// What the firmware's MIDI input (playback/parameter_input.cpp), its learned commands
// (playback/learned_commands.cpp), learned-knob handlers (mod_controllable_audio_midi.cpp) and MIDI Follow reach
// which these tests don't link: UI redraws, the sound editor and MIDI learn, the note lock editor, what a learned
// command does, and instruments' own use of a CC. The tests show no UI, hold no pads and learn no command which
// acts, so each fails if called. The input's handling, and the lookup of a learned command, are the firmware's.
#include "CppUTest/TestHarness.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/note_lock_editor.h"
#include "gui/views/performance_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_transpose.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/song/song.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include <cstddef>
#include <cstdlib>
#include <source_location>

namespace {
[[noreturn]] void unexpectedService(std::source_location caller = std::source_location::current()) {
	FAIL((SimpleString("Unexpected firmware service in parameter test: ") + caller.function_name()).asCharString());
	std::abort();
}
} // namespace

// NOLINTBEGIN(readability-convert-member-functions-to-static,readability-make-member-function-const,cppcoreguidelines-avoid-non-const-global-variables)
// As the firmware starts.
namespace MIDIDeviceManager {
bool differentiatingInputsByDevice = true;
}

namespace deluge::gui {
// No UI mode, as with no UI shown (mocks/firmware_services.cpp).
uint32_t currentUIMode = 0;
bool isUIModeWithinRange(const uint32_t* /*modes*/) {
	unexpectedService();
}
bool SoundEditor::midiCCReceived(MIDICable& /*cable*/, uint8_t /*channel*/, uint8_t /*ccNumber*/, uint8_t /*value*/) {
	unexpectedService();
}
bool SoundEditor::pitchBendReceived(MIDICable& /*cable*/, uint8_t /*channel*/, uint8_t /*data1*/, uint8_t /*data2*/) {
	unexpectedService();
}
void View::ccReceivedForMIDILearn(MIDICable& /*cable*/, int32_t /*channel*/, int32_t /*cc*/, int32_t /*value*/) {
	unexpectedService();
}
void SessionView::requestRendering(UI* /*ui*/, uint32_t /*whichMainRows*/, uint32_t /*whichSideRows*/) {
	unexpectedService();
}
bool AutomationView::possiblyRefreshAutomationEditorGrid(Clip* /*clip*/, deluge::modulation::params::Kind /*kind*/,
                                                         int32_t /*paramID*/) {
	unexpectedService();
}
HeldNoteLock NoteLockEditor::getHeldValue(ModelStackWithAutoParam* /*modelStack*/, int32_t* /*value*/) {
	unexpectedService();
}
bool NoteLockEditor::setHeldValue(ModelStackWithAutoParam* /*modelStack*/, int32_t /*value*/) {
	unexpectedService();
}
bool NoteLockEditor::automatesHeldNotes(ModelStackWithAutoParam const* /*modelStack*/) {
	unexpectedService();
}
bool PerformanceView::possiblyRefreshPerformanceViewDisplay(deluge::modulation::params::Kind /*kind*/, int32_t /*id*/,
                                                            int32_t /*newKnobPos*/) {
	unexpectedService();
}
void View::displayModEncoderValuePopup(deluge::modulation::params::Kind /*kind*/, int32_t /*paramID*/,
                                       int32_t /*newKnobPos*/, PatchSource /*source1*/, PatchSource /*source2*/,
                                       HeldPadEdit /*heldPadEdit*/) {
	unexpectedService();
}
Clip* SessionView::getClipForLayout() {
	unexpectedService();
}
Clip* ArrangerView::getClipForSelection() {
	unexpectedService();
}
} // namespace deluge::gui

// What a learned command does when its note or CC arrives.
namespace MIDITranspose {
void doTranspose(bool /*on*/, int32_t /*newNoteOrCC*/) {
	unexpectedService();
}
} // namespace MIDITranspose
namespace Buttons {
void commandToggleShift(bool /*on*/) {
	unexpectedService();
}
} // namespace Buttons
namespace indicator_leds {
void setLedState(LED /*led*/, bool /*newState*/, bool /*allowContinuedBlinking*/) {
	unexpectedService();
}
} // namespace indicator_leds
void PlaybackHandler::forceResetPlayPos(Song* /*song*/, bool /*restartingPlaybackAtBeginning*/) {
	unexpectedService();
}
void PlaybackHandler::playButtonPressed(int32_t /*buttonPressLatency*/) {
	unexpectedService();
}
void PlaybackHandler::recordButtonPressed() {
	unexpectedService();
}
void PlaybackHandler::tapTempoButtonPress(bool /*useNormalTapTempoBehaviour*/) {
	unexpectedService();
}
void PlaybackHandler::tryLoopCommand(GlobalMIDICommand /*command*/) {
	unexpectedService();
}
void PlaybackHandler::switchToSession() {
	unexpectedService();
}
void Song::changeFillMode(bool /*on*/) {
	unexpectedService();
}
void Song::loadNextSong() {
	unexpectedService();
}
bool PlaybackMode::hasPlaybackActive() {
	unexpectedService();
}
void Session::armSection(uint8_t /*section*/, int32_t /*buttonPressLatency*/) {
	unexpectedService();
}
void Session::toggleClipStatus(Clip* /*clip*/, int32_t* /*clipIndex*/, bool /*doInstant*/,
                               int32_t /*buttonPressLatency*/) {
	unexpectedService();
}
void Session::soloClipAction(Clip* /*clip*/, bool /*doInstant*/, int32_t /*buttonPressLatency*/) {
	unexpectedService();
}
void MelodicInstrument::receivedCC(ModelStackWithTimelineCounter* /*modelStackWithTimelineCounter*/,
                                   MIDICable& /*cable*/, MIDIMatchType /*match*/, uint8_t /*channel*/,
                                   uint8_t /*ccNumber*/, uint8_t /*value*/, bool* /*doingMidiThru*/) {
	unexpectedService();
}
void MelodicInstrument::receivedPitchBend(ModelStackWithTimelineCounter* /*modelStackWithTimelineCounter*/,
                                          MIDICable& /*cable*/, MIDIMatchType /*match*/, uint8_t /*channel*/,
                                          uint8_t /*data1*/, uint8_t /*data2*/, bool* /*doingMidiThru*/) {
	unexpectedService();
}
void Kit::receivedPitchBendForKit(ModelStackWithTimelineCounter* /*modelStackWithTimelineCounter*/,
                                  MIDICable& /*cable*/, MIDIMatchType /*match*/, uint8_t /*channel*/, uint8_t /*data1*/,
                                  uint8_t /*data2*/, bool* /*doingMidiThru*/) {
	unexpectedService();
}
void Kit::receivedCCForKit(ModelStackWithTimelineCounter* /*modelStackWithTimelineCounter*/, MIDICable& /*cable*/,
                           MIDIMatchType /*match*/, uint8_t /*channel*/, uint8_t /*ccNumber*/, uint8_t /*value*/,
                           bool* /*doingMidiThru*/, Clip* /*clip*/) {
	unexpectedService();
}
// NOLINTEND(readability-convert-member-functions-to-static,readability-make-member-function-const,cppcoreguidelines-avoid-non-const-global-variables)
