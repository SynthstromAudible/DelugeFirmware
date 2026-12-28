// The audio engine (processing/engines/audio_engine.cpp), which the codec drives and the instrument tests don't build.
// No codec is connected, so no audio runs: asked to run its routine, the engine has nothing to render. Each other
// function has the firmware's signature and fails the test which calls it (unbuilt.h); each variable has its type
// and the value audio_engine.cpp gives it.
#include "dsp/reverb/reverb.hpp"
#include "firmware_host.h"
#include "model/voice/voice_sample.h"
#include "modulation/sidechain/sidechain.h"
#include "processing/engines/audio_engine.h"
#include "processing/metronome/metronome.h"
#include "unbuilt.h"

namespace AudioEngine {
// No audio runs, so there's nothing to render, and nothing for the cluster loading between renders to wait for.
void runRoutine() {
}
void routineWithClusterLoading(bool /*mayProcessUserActionsBetween*/) {
}
// The audio log is a debugging aid, off in a release build. Destroying an instrument writes to it.
void logAudioAction(char const* /*string*/, const char* /*file*/, int /*line*/) {
}

PreviewVolume PreviewVolume::neutral() {
	unbuiltFirmware();
}
// No audio runs, so no gate is scheduled to cancel, as a device's settings reset does (CVEngine::setGateType()).
void cancelScheduledGates(uint8_t /*gateMask*/, const InterruptsDisabled& /*unused*/) {
}
void discardRecorder(SampleRecorder* /*recorder*/) {
	unbuiltFirmware();
}
void doRecorderCardRoutines() {
	unbuiltFirmware();
}
void feedReverbBackdoorForGrain(int /*index*/, q31_t /*value*/) {
	unbuiltFirmware();
}
int32_t* getInputBufferEnd(AudioInputChannel /*channel*/) {
	unbuiltFirmware();
}
q31_t getInputMonitoringGain(uint32_t /*offset*/) {
	unbuiltFirmware();
}
int32_t* getInputReadPos(AudioInputChannel /*channel*/) {
	unbuiltFirmware();
}
SampleRecorder* getNewRecorder(int32_t /*numChannels*/, AudioRecordingFolder /*folderID*/, AudioInputChannel /*mode*/,
                               bool /*keepFirstReasons*/, bool /*writeLoopPoints*/, int32_t /*buttonPressLatency*/,
                               bool /*shouldNormalize*/, Output* /*outputRecordingFrom*/, RecorderConfig /*config*/) {
	unbuiltFirmware();
}
int32_t getNumAudio() {
	unbuiltFirmware();
}
int32_t getNumVoices() {
	unbuiltFirmware();
}
LiveInputBuffer* getOrCreateLiveInputBuffer(OscType /*inputType*/, bool /*mayCreate*/) {
	unbuiltFirmware();
}
void getReverbParamsFromSong(Song* /*song*/) {
	unbuiltFirmware();
}
bool isSampleBeingRecorded(Sample const* /*sample*/) {
	unbuiltFirmware();
}
void killAllVoices(bool /*deletingSong*/) {
	unbuiltFirmware();
}
void loopCrossfadeReaderUnassigned(SampleLowLevelReader* /*reader*/) {
	unbuiltFirmware();
}
void previewSample(String* /*path*/, FilePointer* /*filePointer*/, bool /*shouldActuallySound*/,
                   PreviewVolume const& /*volume*/) {
	unbuiltFirmware();
}
void registerSideChainHit(int32_t /*strength*/) {
	unbuiltFirmware();
}
void resetRenderHeadroom() {
	unbuiltFirmware();
}
SampleLowLevelReader* solicitLoopCrossfadeReader() {
	unbuiltFirmware();
}
TimeStretcher* solicitTimeStretcher() {
	unbuiltFirmware();
}
// The firmware's pool of these is for its audio routine
VoiceSample* solicitVoiceSample() {
	return new VoiceSample;
}
void songSwapAboutToHappen() {
	unbuiltFirmware();
}
void stopAnyPreviewing() {
	unbuiltFirmware();
}
void timeStretcherUnassigned(TimeStretcher* /*timeStretcher*/) {
	unbuiltFirmware();
}
void voiceSampleUnassigned(VoiceSample* voiceSample) {
	delete voiceSample;
}
// A test which renders starts voices without counting their time (firmware_host::voicesStart()).
void voiceStarted(uint32_t /*ticksTaken*/) {
	if (!firmware_host::voicesStart()) {
		unbuiltFirmware();
	}
}
// With no codec, no render runs to start a voice in: a note waits for one (DeferredNoteOns), e.g. the note a pad in
// the clip view auditions. Unless a test renders, as one playing the song as the audio routine would does.
bool wouldRefuseVoiceStart() {
	return !firmware_host::voicesStart();
}

// NOLINTBEGIN(cppcoreguidelines-avoid-c-arrays,cppcoreguidelines-avoid-non-const-global-variables)
// NOLINTBEGIN(readability-identifier-naming)
deluge::dsp::Reverb reverb{};
SideChain reverbSidechain{};
int32_t reverbSidechainVolume;
int32_t reverbSidechainShape;
int32_t reverbPan = 0;
bool mustUpdateReverbParamsBeforeNextRender = false;
uint32_t timeLastSideChainHit = 2147483648;
int32_t sizeLastSideChainHit;
Metronome metronome{};
StereoFloatSample approxRMSLevel{};
SoundDrum* sampleForPreview;
ParamManagerForTimeline* paramManagerForSamplePreview;
int32_t cpuDireness = 0;
uint32_t timeThereWasLastSomeReverb = 0x8FFFFFFF;
uint32_t nextVoiceState = 1;
bool renderInStereo = true;
bool audioRoutineLocked = false;
uint32_t audioSampleTimer = 0;
bool inputMonitoringWarmedUp = false;
uint8_t usbInputsMonitoredByTrack = 0;
uint32_t i2sTXBufferPos;
uint32_t i2sRXBufferPos;
bool micPluggedIn;
bool lineInPluggedIn;
bool speakerOn;
bool lineOutPluggedIn;
InputMonitoringMode inputMonitoringMode = InputMonitoringMode::SMART;
uint8_t numHopsEndedThisRoutineCall;
bool mayStartCacheWriteUnderLoad() {
	return false;
}
bool claimCacheWriteUnderLoad() {
	return false;
}
// Every Sound joins this list when it's made and leaves when it's destroyed.
deluge::fast_vector<Sound*> sounds;
RenderHeadroom renderHeadroom{.renders = 0, .minQueued = SSI_TX_BUFFER_NUM_SAMPLES, .nearMisses = 0, .underruns = 0};
// NOLINTEND(readability-identifier-naming)
// NOLINTEND(cppcoreguidelines-avoid-c-arrays,cppcoreguidelines-avoid-non-const-global-variables)
} // namespace AudioEngine

// NOLINTBEGIN(readability-identifier-naming)
// NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays,cppcoreguidelines-avoid-non-const-global-variables)
int16_t zeroMPEValues[kNumExpressionDimensions] = {0, 0, 0};
// NOLINTEND(readability-identifier-naming)
