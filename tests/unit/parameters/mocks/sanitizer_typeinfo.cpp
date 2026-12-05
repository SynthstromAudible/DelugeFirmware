// UBSan's vptr check (-fsanitize=vptr, part of -fsanitize=undefined) describes the static type of every downcast and
// member call with that class's typeinfo. The compiler emits a class's typeinfo with its key function: its first
// virtual function which is neither pure nor defined in the class. The parameter tests don't build the sources of
// the classes below, so a sanitized build has nothing to link those descriptions against.
//
// Defining each key function here has the compiler emit the class's real typeinfo, from its real definition. No test
// creates one of these classes, so nothing calls these, and the linker discards them and the vtables emitted with
// them (--gc-sections). Only built with PARAMETER_TESTS_VPTR_TYPEINFO.
//
// If a class's key function changes, the link fails with "undefined reference to `typeinfo for X'" again: define its
// new key function here.

#include "gui/ui/root_ui.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/clip_navigation_timeline_view.h"
#include "gui/views/clip_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/performance_view.h"
#include "gui/views/session_view.h"
#include "gui/views/timeline_view.h"
#include "io/midi/midi_device.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/consequence/consequence_clip_begin_linear_record.h"
#include "model/consequence/consequence_clip_existence.h"
#include "model/consequence/consequence_note_array_change.h"
#include "model/consequence/consequence_swing_change.h"
#include "model/consequence/consequence_tempo_change.h"
#include "model/drum/drum.h"
#include "model/global_effectable/global_effectable_for_clip.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include <cstdlib>

namespace {
[[noreturn]] void neverCalled() {
	std::abort();
}
} // namespace

// Clips
InstrumentClip::~InstrumentClip() {
	neverCalled();
}
AudioClip::~AudioClip() {
	neverCalled();
}

// Sounds, drums and instruments
void Sound::setSkippingRendering(bool /*newSkipping*/) {
	neverCalled();
}
void SoundDrum::killAllVoices() {
	neverCalled();
}
void Drum::drumWontBeRenderedForAWhile() {
	neverCalled();
}
void Instrument::beenEdited(bool /*shouldMoveToEmptySlot*/) {
	neverCalled();
}
bool MelodicInstrument::readTagFromFile(Deserializer& /*reader*/, char const* /*tagName*/) {
	neverCalled();
}
void GlobalEffectableForClip::modButtonAction(uint8_t /*whichModButton*/, bool /*on*/,
                                              ParamManagerForTimeline* /*paramManager*/) {
	neverCalled();
}
bool Kit::writeDataToFile(Serializer& /*writer*/, Clip* /*clipForSavingOutputOnly*/, Song* /*song*/) {
	neverCalled();
}
bool MIDIInstrument::bindPresetValues(ParamManager* /*manager*/) {
	neverCalled();
}
void NonAudioInstrument::renderOutput(ModelStack* /*modelStack*/, std::span<StereoSample> /*buffer*/,
                                      int32_t* /*reverbBuffer*/, int32_t /*reverbAmountAdjust*/,
                                      int32_t /*sideChainHitPending*/, bool /*shouldLimitDelayFeedback*/,
                                      bool /*isClipActive*/) {
	neverCalled();
}

// Playback modes
PlaybackMode::~PlaybackMode() {
	neverCalled();
}
void Session::reSyncClip(ModelStackWithTimelineCounter* /*modelStack*/, bool /*mustSetPosToSomething*/,
                         bool /*mayResumeClip*/) {
	neverCalled();
}
void Arrangement::setupPlayback() {
	neverCalled();
}

// Undo records
Error ConsequenceNoteArrayChange::revert(TimeType /*time*/, ModelStack* /*modelStack*/) {
	neverCalled();
}
void ConsequenceTempoChange::actionReverted(TimeType /*time*/, ModelStack* /*modelStack*/) {
	neverCalled();
}
Error ConsequenceSwingChange::revert(TimeType /*time*/, ModelStack* /*modelStack*/) {
	neverCalled();
}
void ConsequenceClipExistence::prepareForDestruction(int32_t /*whichQueueActionIn*/, Song* /*song*/) {
	neverCalled();
}
Error ConsequenceClipBeginLinearRecord::revert(TimeType /*time*/, ModelStack* /*modelStack*/) {
	neverCalled();
}

// UIs and views
void InstrumentClipMinder::displayOrLanguageChanged() {
	neverCalled();
}
namespace deluge::gui {
void UI::modEncoderAction(int32_t /*whichModEncoder*/, int32_t /*offset*/) {
	neverCalled();
}
bool RootUI::getAffectEntire() {
	neverCalled();
}
void TimelineView::scrollFinished() {
	neverCalled();
}
void ClipNavigationTimelineView::focusRegained() {
	neverCalled();
}
bool ClipView::getGreyoutColsAndRows(uint32_t* /*cols*/, uint32_t* /*rows*/) {
	neverCalled();
}
bool SessionView::getGreyoutColsAndRows(uint32_t* /*cols*/, uint32_t* /*rows*/) {
	neverCalled();
}
bool AutomationView::opened() {
	neverCalled();
}
bool ArrangerView::opened() {
	neverCalled();
}
bool InstrumentClipView::opened() {
	neverCalled();
}
bool PerformanceView::getGreyoutColsAndRows(uint32_t* /*cols*/, uint32_t* /*rows*/) {
	neverCalled();
}
bool SoundEditor::opened() {
	neverCalled();
}
} // namespace deluge::gui
