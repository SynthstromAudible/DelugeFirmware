// Firmware the instrument tests refer to and don't build. The audio engine: voices, recorders, reverb and the audio
// routine. Each function here has the firmware's signature and fails the test which calls it (unbuilt.h). The FM core's
// header uses intptr_t without including it.
#include <cstdint>

#include "dsp/dx/EngineMkI.h"
#include "dsp/dx/fm_core.h"
#include "dsp/fixed/osc/supersaw.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include "processing/live/live_pitch_shifter_play_head.h"
#include "processing/stem_export/stem_export.h"
#include "unbuilt.h"

// NOLINTBEGIN(readability-convert-member-functions-to-static,readability-make-member-function-const)
void CVEngine::analogOutTick() {
	unbuiltFirmware();
}
int32_t CVEngine::calculateVoltage(int32_t /*note*/, uint8_t /*channel*/) {
	unbuiltFirmware();
}
bool CVEngine::isTriggerClockOutputEnabled() {
	unbuiltFirmware();
}
void CVEngine::playbackBegun() {
	unbuiltFirmware();
}
void CVEngine::playbackEnded() {
	unbuiltFirmware();
}
void CVEngine::sendNote(bool /*on*/, uint8_t /*channel*/, int16_t /*note*/) {
	unbuiltFirmware();
}
void CVEngine::sendVoltageOut(uint8_t /*channel*/, uint16_t /*voltage*/) {
	unbuiltFirmware();
}
void CVEngine::setCVPitchBend(uint8_t /*channel*/, int32_t /*value*/, bool /*outputToo*/) {
	unbuiltFirmware();
}
EngineMkI::EngineMkI() {
	unbuiltFirmware();
}
void LivePitchShifterPlayHead::fillInterpolationBuffer(LiveInputBuffer* /*liveInputBuffer*/, int32_t /*numChannels*/) {
	unbuiltFirmware();
}
int32_t LivePitchShifterPlayHead::getEstimatedPlaytimeRemaining(uint32_t /*repitchedBufferWritePos*/,
                                                                LiveInputBuffer* /*liveInputBuffer*/,
                                                                int32_t /*phaseIncrement*/) {
	unbuiltFirmware();
}
int32_t LivePitchShifterPlayHead::getNumRawSamplesBehindInput(LiveInputBuffer* /*liveInputBuffer*/,
                                                              LivePitchShifter* /*livePitchShifter*/,
                                                              int32_t /*phaseIncrement*/) {
	unbuiltFirmware();
}
void LivePitchShifterPlayHead::render(int32_t* /*outputBuffer*/, int32_t /*numSamples*/, int32_t /*numChannels*/,
                                      int32_t /*phaseIncrement*/, int32_t /*amplitude*/, int32_t /*amplitudeIncrement*/,
                                      int32_t* /*repitchedBuffer*/, int32_t* /*rawBuffer*/, int32_t /*whichKernel*/,
                                      int32_t /*interpolationBufferSize*/) {
	unbuiltFirmware();
}
bool StemExport::checkForLoopEnd() {
	unbuiltFirmware();
}
bool StemExport::writeLoopEndPos() {
	unbuiltFirmware();
}
namespace AudioEngine {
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
LiveInputBuffer* getOrCreateLiveInputBuffer(OscType /*inputType*/, bool /*mayCreate*/) {
	unbuiltFirmware();
}
void getReverbParamsFromSong(Song* /*song*/) {
	unbuiltFirmware();
}
void killAllVoices(bool /*deletingSong*/) {
	unbuiltFirmware();
}
void loopCrossfadeReaderUnassigned(SampleLowLevelReader* /*reader*/) {
	unbuiltFirmware();
}
void registerSideChainHit(int32_t /*strength*/) {
	unbuiltFirmware();
}
SampleLowLevelReader* solicitLoopCrossfadeReader() {
	unbuiltFirmware();
}
TimeStretcher* solicitTimeStretcher() {
	unbuiltFirmware();
}
VoiceSample* solicitVoiceSample() {
	unbuiltFirmware();
}
void timeStretcherUnassigned(TimeStretcher* /*timeStretcher*/) {
	unbuiltFirmware();
}
void voiceSampleUnassigned(VoiceSample* /*voiceSample*/) {
	unbuiltFirmware();
}
void voiceStarted(uint32_t /*ticksTaken*/) {
	unbuiltFirmware();
}
bool wouldRefuseVoiceStart() {
	unbuiltFirmware();
}
} // namespace AudioEngine
namespace deluge {
void dsp::fixed::Supersaw::render(Buffer /*out*/, uint32_t /*phase_increment*/, int32_t /*spread*/,
                                  int32_t /*num_saws*/, uint32_t& /*centre_phase*/, SidePhases& /*side_phases*/,
                                  bool /*band_limit*/) {
	unbuiltFirmware();
}
} // namespace deluge
// The FM cores' files don't compile for a host, so their classes have no vtables without these.
void EngineMkI::render(int32_t* /*output*/, int /*n*/, FmOpParams* /*params*/, int /*algorithm*/, int32_t* /*fb_buf*/,
                       int32_t /*feedback_shift*/) {
	unbuiltFirmware();
}
void FmCore::render(int32_t* /*output*/, int /*n*/, FmOpParams* /*params*/, int /*algorithm*/, int32_t* /*fb_buf*/,
                    int32_t /*feedback_gain*/) {
	unbuiltFirmware();
}
// NOLINTEND(readability-convert-member-functions-to-static,readability-make-member-function-const)
