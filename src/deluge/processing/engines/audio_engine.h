/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once
#include "processing/engines/voice_culling.h"

#include "OSLikeStuff/scheduler_api.h"
#include "definitions_cxx.hpp"
#include "dsp/compressor/rms_feedback.h"
#include "dsp/envelope_follower/absolute_value.h"
#include "memory/fast_allocator.h"
#include "memory/object_pool.h"
#include "model/output.h"
#include "util/containers.h"
#include <cstdint>
#include <memory>

struct InterruptsDisabled;

extern "C" {
#include "fatfs/ff.h"
}

class Song;
class StereoSample;
class Instrument;
class Sound;
class ParamManagerForTimeline;
class LiveInputBuffer;
class SampleRecorder;
class Sample;
class Voice;
class VoiceSample;
class TimeStretcher;
class SampleLowLevelReader;
class String;
class WaveTable;
class SideChain;
class VoiceVector;
class Freeverb;
class Metronome;
class RMSFeedbackCompressor;
class ModelStackWithSoundFlags;
class SoundDrum;
class AbsValueFollower;
enum class Polarity : uint8_t;

namespace deluge::dsp {
class Reverb;
}

/*
 * ================== Audio rendering ==================
 *
 * The Deluge renders its audio in “windows” (or you could more or less say “buffers”),
 * a certain number of samples long. In fact, the Deluge’s audio output buffer is a circular,
 * 128-sample one, whose contents are continuously output to the DAC / codec via I2S
 * (Renesas calls this SSI) at 44,100hz. That buffer is an array called ssiTxBuffer.
 *
 * Each time the audio routine, AudioEngine::routine(), is called, the code checks where the
 * DMA outputting has gotten up to in ssiTxBuffer, considers where its rendering of the previous
 * “window” had ended at, and so determines how many new samples it may now render and write into
 * ssiTxBuffer without “getting ahead of itself”.
 *
 * This scheme is primarily useful because it regulates CPU load somewhat, for a slight tradeoff
 * in audio rendering quality (more on that below) by using longer windows for each render. For instance,
 * if the CPU load is very light (as in, not many sounds playing), rendering a window will happen very fast,
 * so when the audio routine is finished and is then called again the next time, only say one or two
 * samples will have been output via DMA to the DAC. This means the next window length is set at just
 * one or two samples. I.e. lighter CPU load means shorter windows.
 *
 * Often the window length will be rounded to a multiple of 4, because various parts of the rendering code
 * (e.g. oscillator table lookup / interpolation) use Arm NEON optimizations, which are implemented in
 * a way that happens to perform best working on chunks of 4 samples. Also, and taking precedence over that,
 * windows will be shortened to always end at the precise audio sample where an event (e.g. note-on)
 * is to occur on the Deluge’s sequencer.
 *
 * The window length has strictly speaking no effect on the output or quality of oscillators
 * (including sync, FM, ringmod and wavetable), filters, most effects, sample playback, or timings/jitter
 * from the Deluge’s sequencer. Where it primarily does have a (barely audible) effect is on envelope shapes.
 * The current “stage” of the envelope (i.e. A, D, S or R) is only recalculated at the beginning of each window,
 * so the minimum attack, decay or release time is the length of that window, *unless* that parameter
 * is in fact set to 0, in which case that stage is skipped. So, you can get a 0ms (well, 1 sample) attack time,
 * but depending on the window length (which depends on CPU load), your 0.1ms attack time could theoretically
 * get as long as 2.9ms (128 samples), though it would normally end up quite a bit shorter.
 *
 * With envelopes (and LFO position actually) only being recalculated at the start of each “window”,
 * you might be wondering whether you’ll get an audible “zipper” or stepped effect as the output of these
 * changes sporadically. The answer is, usually not, because most parameters for which this would be audible
 * (e.g. definitely anything level/volume related) will linearly interpolate their value change throughout
 * the window, usually using a variable named something to do with “increment”. This is done per parameter,
 * rather than per modulation source, essentially for ease / performance. Wavetable position and FM amounts
 * are other important parameters to do this to.
 *
 * But for many parameters, the stepping is not audible in the first place, so there is no interpolation.
 * This includes filter resonance and oscillator / sample-playback pitch. Especially sample-playback
 * pitch would be very difficult to interpolate this way because the (unchanging) pitch for the window
 * is used at the start to calculate how many raw audio-samples (i.e. how many bytes) will need to be
 * read from memory to render the (repitched) audio-sample window.
 */

/*
 * ====================== Audio / CPU performance ======================
 * A huge number of factors influence the performance of a particular Deluge firmware build.
 * Subpar performance will usually be noticed in the form of sounds dropping out in songs which
 * performed better in other firmware versions. As an open source contributer, ensuring optimal performance of any code
 * modifications you make, and subsequently their builds, will be a big challenge. But don’t sweat it too much - if
 * you’ve added some cool features which are useful to you or others, maybe lowered audio performance is a reasonable
 * tradeoff?
 *
 * The Deluge codebase, since 2021, has been built with GCC 9.2. I (Rohan) compared this with the other 9.x GCC
 * versions, some 10.x ones, and the 6.x version(s) that the Deluge had used earlier. Performance differences were
 * negligible in most cases, and ultimately I settled on GCC 9.2 because it resulted in a built binary which was
 * smaller by a number of kilobytes compared to other versions. GCC 10.x was particularly bad in this regard.
 *
 * The build process includes LTO - this helps performance a fair bit. And normal O2 optimization.
 * These are both disabled in the HardwareDebug build configuration though, for faster build times and
 * ease of code debugging. If you’re using live code uploading via a J-link and want to do some tests for
 * real-world performance, you should enable these for this configuration, at least while doing your tests.
 *
 * A few other of the standard compiler optimizations are enabled, like –gc-sections to remove unused code from the
 * build. Beyond that, I’ve experimented with enabling various of the most advanced GCC optimizations, but haven’t found
 * any that improve overall performance.
 */

/// For advanced debugging printouts.
#define DO_AUDIO_LOG 0

namespace AudioEngine {
#define logAction(string) logAudioAction(string, __FILE__, __LINE__)

using VoicePool = deluge::memory::ObjectPool<Voice, deluge::memory::fast_allocator>;
using VoiceSamplePool = deluge::memory::ObjectPool<VoiceSample, deluge::memory::fast_allocator>;
using TimeStretcherPool = deluge::memory::ObjectPool<TimeStretcher, deluge::memory::fast_allocator>;
/// The second reader a VoiceSample plays the incoming pass of a loop crossfade with
using LoopCrossfadeReaderPool = deluge::memory::ObjectPool<SampleLowLevelReader, deluge::memory::fast_allocator>;
void routine();
void routine_task();
void routineWithClusterLoading(bool mayProcessUserActionsBetween = false);
void runRoutine();

void init();
/// The volume context for a sample preview: the params the preview drum should adopt so that it sounds like the
/// instrument or kit-row the sample will be loaded into (issue #1591). Values are already fully resolved - the song and
/// kit output stages have been folded in by the caller.
struct PreviewVolume {
	int32_t volumePostFX;           ///< params::GLOBAL_VOLUME_POST_FX
	int32_t localVolume;            ///< params::LOCAL_VOLUME
	int32_t velocityCableDepth;     ///< depth of the VELOCITY -> LOCAL_VOLUME patch cable
	Polarity velocityCablePolarity; ///< polarity of the VELOCITY -> LOCAL_VOLUME patch cable

	/// The defaults the preview drum is built with, from Sound::initParams() and Sound::setupAsSample().
	static PreviewVolume neutral();
};

void previewSample(String* path, FilePointer* filePointer, bool shouldActuallySound, PreviewVolume const& volume,
                   bool asWavetable = false);
void stopAnyPreviewing();

/// Returns the WaveTable currently being previewed in ping-pong mode, plus the current shaped slice position
/// in [0, numCycles - 1]. nullptr if not in wavetable-preview mode.
WaveTable* getPreviewWavetableState(float* slicePos);

/// Manual scrub for the wavetable browse preview: pins the played/displayed slice to pos and pauses the ping-pong
/// sweep. Cleared automatically by stopAnyPreviewing (i.e. on every new file selection), so a single horizontal
/// scroll resumes auto-animation.
void setPreviewWavetableManualSlicePos(float pos);

void songSwapAboutToHappen();
void killAllVoices(bool deletingSong = false);
void logAudioAction(char const* string, const char* file, int line);

void getReverbParamsFromSong(Song* song);

VoiceSample* solicitVoiceSample();
void voiceSampleUnassigned(VoiceSample* voiceSample);

TimeStretcher* solicitTimeStretcher();
void timeStretcherUnassigned(TimeStretcher* timeStretcher);

SampleLowLevelReader* solicitLoopCrossfadeReader();
void loopCrossfadeReaderUnassigned(SampleLowLevelReader* reader);

LiveInputBuffer* getOrCreateLiveInputBuffer(OscType inputType, bool mayCreate);
void slowRoutine();
void doRecorderCardRoutines();

int32_t getNumSamplesLeftToOutputFromPreviousRender();

void registerSideChainHit(int32_t strength);

SampleRecorder* getNewRecorder(int32_t numChannels, AudioRecordingFolder folderID, AudioInputChannel mode,
                               bool keepFirstReasons, bool writeLoopPoints, int32_t buttonPressLatency,
                               bool shouldNormalize, Output* outputRecordingFrom, RecorderConfig config = {});
void discardRecorder(SampleRecorder* recorder);
bool isAnyInternalRecordingHappening();

#ifdef FLIGHTDATA
char log[32][64];
uint8_t logNextIndex = 0;
uint32_t logAbsoluteIndex = 0;
char* getEmptyLogEntry();
void printLog();
#endif
int32_t getNumAudio();
int32_t getNumVoices();
bool doSomeOutputting();
void updateReverbParams();

extern bool headphonesPluggedIn;
extern bool micPluggedIn;
extern bool lineInPluggedIn;
/// The internal speaker is on: nothing in the headphone or line-out jacks (set in inputRoutine(), every 100 ms)
extern bool speakerOn;
/// Something is plugged into either line output (likewise)
extern bool lineOutPluggedIn;
extern bool renderInStereo;
extern uint32_t audioSampleTimer;
// Latches true once enough samples have elapsed since power-on for the codec ADC to settle and input monitoring to
// fade in. Until then, input monitoring (Looper/Sampler) is suppressed and then faded in, so the codec's power-on
// transient isn't passed through to the output. See getInputMonitoringGain().
extern bool inputMonitoringWarmedUp;
// Set during a render for each USB input (a bit each, by usb_audio::resolveInput()) an audio track is monitoring. USB
// direct monitoring stands aside for those in that window, or the host's audio would be heard twice. Cleared at the
// start of each render
extern uint8_t usbInputsMonitoredByTrack;
extern bool mustUpdateReverbParamsBeforeNextRender;
extern uint32_t i2sTXBufferPos;
extern uint32_t i2sRXBufferPos;
extern int32_t cpuDireness;
extern InputMonitoringMode inputMonitoringMode;
extern bool audioRoutineLocked;
extern bool routineBeenCalled;
extern uint8_t numHopsEndedThisRoutineCall;

/// Whether one more VoiceSample may start writing a repitched cache in this render while CPU load has the rest of them
/// on linear interpolation.
bool mayStartCacheWriteUnderLoad();
/// To be called by a VoiceSample each render that it writes a cache under load. False means it has to stop.
bool claimCacheWriteUnderLoad();
extern SideChain reverbSidechain;
extern uint32_t timeThereWasLastSomeReverb;

/// How close renders have come to not keeping up with the codec, since resetRenderHeadroom()
struct RenderHeadroom {
	uint32_t renders;
	uint32_t minQueued;  // Fewest samples still waiting for the codec when a render started
	uint32_t nearMisses; // Renders that started with fewer than kRenderNearMissSamples waiting
	uint32_t underruns;  // Times the codec ran out of rendered samples, so played old ones
};
constexpr uint32_t kRenderNearMissSamples = 16;
extern RenderHeadroom renderHeadroom;
void resetRenderHeadroom();
extern deluge::fast_vector<Sound*> sounds;
extern deluge::dsp::Reverb reverb;
extern uint32_t nextVoiceState;
extern SoundDrum* sampleForPreview;
extern ParamManagerForTimeline* paramManagerForSamplePreview;
extern int32_t reverbSidechainVolume;
extern int32_t reverbSidechainShape;
extern int32_t reverbPan;
extern SampleRecorder* firstRecorder;
// Whether any SampleRecorder still refers to this Sample (i.e. is still recording or finishing writing it)
bool isSampleBeingRecorded(Sample const* sample);
extern Metronome metronome;
extern RMSFeedbackCompressor mastercompressor;
extern uint32_t timeLastSideChainHit;
extern int32_t sizeLastSideChainHit;
extern StereoFloatSample approxRMSLevel;
extern AbsValueFollower envelopeFollower;
extern TaskID routine_task_id;
void feedReverbBackdoorForGrain(int index, q31_t value);
/// Gain to apply to monitored codec input, `offset` samples into the buffer currently being rendered. 0 until the
/// codec has settled after power-on, then ramps up to full scale.
q31_t getInputMonitoringGain(uint32_t offset);

/// Whether a source is one of the stereo inputs from a USB host
constexpr bool isUSBInput(AudioInputChannel channel) {
	return channel == AudioInputChannel::USB || channel == AudioInputChannel::USB_2;
}

/// Which of the USB host's stereo inputs a USB source is (usb_audio::getInputRingStart())
constexpr uint8_t usbInputNumber(AudioInputChannel channel) {
	return (channel == AudioInputChannel::USB_2) ? 1 : 0;
}

/// Each live input source has a ring buffer laid out like the SSI RX buffer - same length, same stereo interleaving -
/// and kept in step with it, so the same offset into any of them is the same moment. These find the one for a source:
/// a USB input's for AudioInputChannel::USB and USB_2, the SSI RX buffer for the others.
int32_t* getInputBufferStart(AudioInputChannel channel);
int32_t* getInputBufferEnd(AudioInputChannel channel);
/// Where the audio about to be rendered starts, in the source's input buffer - i2sRXBufferPos, translated to it
int32_t* getInputReadPos(AudioInputChannel channel);

/// Whether a source is the codec's line/mic input - as opposed to USB audio, which is also external (below
/// AUDIO_INPUT_CHANNEL_FIRST_INTERNAL_OPTION) but needs none of the codec's normalising or jack detection
constexpr bool isCodecInput(AudioInputChannel channel) {
	return channel < AUDIO_INPUT_CHANNEL_FIRST_INTERNAL_OPTION && !isUSBInput(channel);
}

/// The voice-start budget. Only DeferredNoteOns starts voices for new notes, so only it calls these.
/// Whether another voice start would no longer fit in this render's time (or, between renders, before the next one)
bool wouldRefuseVoiceStart();
/// A voice was started, taking this long (system timer ticks, see getSystemTicks())
void voiceStarted(uint32_t ticksTaken);

/// Remove these gate channels from any output waiting to be sent by the MIDI/gate timer, because they've been
/// superseded by a newer state which is being output now
void cancelScheduledGates(uint8_t gateMask, const InterruptsDisabled&);
/// Called from the MIDI/gate timer ISR. Sends any MIDI/gate output which is due and re-arms the timer for the rest
void midiGateOutputTimerFired();
} // namespace AudioEngine
