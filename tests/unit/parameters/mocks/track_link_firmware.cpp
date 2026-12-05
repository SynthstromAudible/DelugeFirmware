// Construction and vtable adapters for the Track Link tests' song and sound, whose files don't build for the tests'
// host. Their constructors here set only their members' own defaults; every virtual here fails if called, as Track
// Link mustn't reach it.
#include "CppUTest/TestHarness.h"
#include "mocks/sound_services.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/fx/stutterer.h"
#include "model/global_effectable/global_effectable.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/sidechain/sidechain.h"
#include "storage/flash_storage.h"
#include <cstdlib>
#include <source_location>

namespace {
[[noreturn]] void unexpectedCall(std::source_location caller = std::source_location::current()) {
	FAIL((SimpleString("Unexpected call in Track Link test: ") + caller.function_name()).asCharString());
	std::abort();
}
} // namespace

// The production signatures are kept, so these can't be static, and their members are only what Track Link reads.
// NOLINTBEGIN(readability-convert-member-functions-to-static,cppcoreguidelines-pro-type-member-init)
Stutterer stutterer;

Song* preLoadedSong = nullptr;
namespace FlashStorage {
int8_t defaultMagnitude = 0;
SessionLayoutType defaultSessionLayout{};
} // namespace FlashStorage

// Kit rows and note-row managers aren't modelled.
NoteRow* InstrumentClip::getNoteRowForDrum(Drum* /*drum*/, int32_t* /*getIndex*/) {
	unexpectedCall();
}
NoteRow* NoteRowVector::getElement(int32_t /*index*/) {
	unexpectedCall();
}

// The action logger copies these two when it starts an action, so they have the values the firmware's constructor
// gives them.
Song::Song() {
	tripletsOn = false;
	affectEntire = false;
}
Song::~Song() = default;
int32_t Song::getLastProcessedPos() const {
	unexpectedCall();
}
uint32_t Song::getLivePos() const {
	unexpectedCall();
}
// The song's timeline doesn't loop, as in the firmware, e.g. for arranger automation.
int32_t Song::getLoopLength() const {
	return 2147483647;
}
bool Song::isPlayingAutomationNow() const {
	unexpectedCall();
}
bool Song::backtrackingCouldLoopBackToEnd() const {
	unexpectedCall();
}
int32_t Song::getPosAtWhichPlaybackWillCut(ModelStackWithTimelineCounter const* /*modelStack*/) const {
	unexpectedCall();
}
void Song::getActiveModControllable(ModelStackWithTimelineCounter* /*modelStack*/) {
	unexpectedCall();
}
void Song::expectEvent() {
	unexpectedCall();
}
TimelineCounter* Song::getTimelineCounterToRecordTo() {
	unexpectedCall();
}

// The sound's own audio processing, in mod_controllable_audio.cpp, doesn't build for the tests' host; its shared
// values, in mod_controllable_audio_presets.cpp, do.
ModControllableAudio::ModControllableAudio() = default;
ModControllableAudio::~ModControllableAudio() {
	freePresets();
}
void ModControllableAudio::cloneFrom(ModControllableAudio* /*other*/) {
	unexpectedCall();
}
Error ModControllableAudio::readTagFromFile(Deserializer& /*reader*/, char const* /*tagName*/,
                                            ParamManagerForTimeline* /*paramManager*/,
                                            int32_t /*readAutomationUpToPos*/, ArpeggiatorSettings* /*arpSettings*/,
                                            Song* /*song*/) {
	unexpectedCall();
}
bool ModControllableAudio::setModFXType(ModFXType /*newType*/) {
	unexpectedCall();
}
void ModControllableAudio::wontBeRenderedForAWhile() {
	unexpectedCall();
}

// The song's own effects, which Track Link never reaches.
SideChain::SideChain() = default;
GlobalEffectable::GlobalEffectable() = default;
void GlobalEffectable::cloneFrom(ModControllableAudio* /*other*/) {
	unexpectedCall();
}
void GlobalEffectable::modButtonAction(uint8_t /*whichModButton*/, bool /*on*/,
                                       ParamManagerForTimeline* /*paramManager*/) {
	unexpectedCall();
}
bool GlobalEffectable::modEncoderButtonAction(uint8_t /*whichModEncoder*/, bool /*on*/,
                                              ModelStackWithThreeMainThings* /*modelStack*/) {
	unexpectedCall();
}
ModelStackWithAutoParam* GlobalEffectable::getParamFromModEncoder(int32_t /*whichModEncoder*/,
                                                                  ModelStackWithThreeMainThings* /*modelStack*/,
                                                                  bool /*allowCreation*/) {
	unexpectedCall();
}
Error GlobalEffectable::readTagFromFile(Deserializer& /*reader*/, char const* /*tagName*/,
                                        ParamManagerForTimeline* /*paramManager*/, int32_t /*readAutomationUpToPos*/,
                                        ArpeggiatorSettings* /*arpSettings*/, Song* /*song*/) {
	unexpectedCall();
}
int32_t GlobalEffectable::getKnobPosForNonExistentParam(int32_t /*whichModEncoder*/,
                                                        ModelStackWithAutoParam* /*modelStack*/) {
	unexpectedCall();
}
ActionResult GlobalEffectable::modEncoderActionForNonExistentParam(int32_t /*offset*/, int32_t /*whichModEncoder*/,
                                                                   ModelStackWithAutoParam* /*modelStack*/) {
	unexpectedCall();
}
ModFXType GlobalEffectable::getModFXType() {
	unexpectedCall();
}
int32_t GlobalEffectable::getParameterFromKnob(int32_t /*whichModEncoder*/) {
	unexpectedCall();
}
// NOLINTEND(readability-convert-member-functions-to-static,cppcoreguidelines-pro-type-member-init)
