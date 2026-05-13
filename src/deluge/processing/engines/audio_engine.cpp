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

#include "processing/engines/audio_engine.h"
#include "hid/mic_velocity/mic_input.h"
#include "hid/mic_velocity/mic_velocity.h"

#include "chrono"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "drivers/usb/usb_audio.h"
#include "dsp/reverb/reverb.hpp"
#include "dsp/timestretch/time_stretcher.h"
#include "extern.h"
#include "gui/context_menu/sample_browser/kit.h"
#include "gui/context_menu/sample_browser/synth.h"
#include "gui/ui/audio_recorder.h"
#include "gui/ui/browser/sample_browser.h"
#include "gui/ui/load/load_song_ui.h"
#include "gui/ui/slicer.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/view.h"
#include "hid/display/display.h"
#include "hid/encoder_input.h"
#include "hid/encoders.h"
#include "hid/led/indicator_leds.h"
#include "io/debug/log.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_queue.h"
#include "memory/general_memory_allocator.h"
#include "model/clip/deferred_note_ons.h"
#include "model/instrument/kit.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/sample/sample_recorder.h"
#include "model/song/song.h"
#include "model/voice/voice.h"
#include "model/voice/voice_sample.h"
#include "modulation/automation/auto_param.h"
#include "modulation/envelope.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "modulation/patch/unipolar_cable.h"
#include "processing/audio_output.h"
#include "processing/engines/cv_engine.h"
#include "processing/live/live_input_buffer.h"
#include "processing/metronome/metronome.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/source.h"
#include "processing/stem_export/stem_export.h"
#include "scheduler_api.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/flash_storage.h"
#include "storage/multi_range/multi_wave_table_range.h"
#include "storage/multi_range/multisample_range.h"
#include "storage/storage_manager.h"
#include "storage/wave_table/wave_table.h"
#include "timers_interrupts/timers_interrupts.h"
#include "util/functions.h"
#include "util/misc.h"
#include <algorithm>
#include <arm_neon.h>
#include <array>
#include <bits/ranges_algo.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <etl/vector.h>
#include <execution>
#include <limits>
#include <new>
#include <numeric>
#include <ranges>

namespace params = deluge::modulation::params;

extern "C" {
#include "RZA1/mtu/mtu.h"
#include "drivers/ssi/ssi.h"

#include "RZA1/intc/devdrv_intc.h"
// void *__dso_handle = NULL; // This fixes an insane error.
}

#define DISABLE_INTERRUPTS_COUNT (sizeof(disableInterrupts) / sizeof(uint32_t))
uint32_t disableInterrupts[] = {INTC_ID_SPRI0,
                                INTC_ID_DMAINT0 + PIC_TX_DMA_CHANNEL,
                                IRQ_INTERRUPT_0 + 6,
                                INTC_ID_USBI0,
                                INTC_ID_SDHI1_0,
                                INTC_ID_SDHI1_3,
                                INTC_ID_DMAINT0 + OLED_SPI_DMA_CHANNEL,
                                INTC_ID_DMAINT0 + MIDI_TX_DMA_CHANNEL,
                                INTC_ID_SDHI1_1};

using namespace deluge;

extern int32_t spareRenderingBuffer[][SSI_TX_BUFFER_NUM_SAMPLES];

// #define REPORT_CPU_USAGE 1

#define NUM_SAMPLES_FOR_CPU_USAGE_REPORT 32

#define AUDIO_OUTPUT_GAIN_DOUBLINGS 8

#ifdef REPORT_CPU_USAGE
#define REPORT_AVERAGE_NUM 10
int32_t usageTimes[REPORT_AVERAGE_NUM];
#endif

extern "C" uint32_t getAudioSampleTimerMS() {
	return AudioEngine::audioSampleTimer / 44.1;
}
// Pitch, Y, Pressure
int16_t zeroMPEValues[kNumExpressionDimensions] = {0, 0, 0};

namespace AudioEngine {

// Culling and direness work from the predicted margin: how much of what's queued for the codec will be left when the
// next render is done, in samples. (Not the time the audio routine takes: when catching up it renders twice, or renders
// bigger blocks, which takes longer without the CPU being any more overloaded.) Culling starts when the margin is
// kCullMargin or less, and a hard cull happens 32 below that. Direness starts rising 30 above it.
constexpr int32_t kCullMargin = 48;
// The scale cullVoices() and the direness work on, which the margin is mapped onto: numSamplesLimit at kCullMargin
constexpr int32_t numSamplesLimit = 80;
// used for decisions in rendering engine
constexpr int32_t direnessThreshold = numSamplesLimit - 30;

// What recent renders have cost for predicting how long the next will take. Each render has a fixed cost (for every
// Output, Sound and effect) as well as one per sample so a linear fit is fairly good
// Times are in samples (of time) and leave out the song tick (see songTickCost)
struct RenderCost {
	float count = 0;
	float size = 0;
	float time = 0;
	float sizeSquared = 0;
	float sizeTime = 0;

	void add(float renderSize, float renderTime) {
		constexpr float kDecay = 15.f / 16.f;
		count = count * kDecay + 1;
		size = size * kDecay + renderSize;
		time = time * kDecay + renderTime;
		sizeSquared = sizeSquared * kDecay + renderSize * renderSize;
		sizeTime = sizeTime * kDecay + renderSize * renderTime;
	}

	/// How long a render of renderSize samples should take
	[[nodiscard]] float predict(float renderSize) const {
		if (size == 0) {
			return renderSize;
		}
		// Only fit a line if recent renders' sizes have varied enough (by more than about 8 samples)
		float spread = count * sizeSquared - size * size;
		if (spread > count * count * 64) {
			float perSample = (count * sizeTime - size * time) / spread;
			float fixed = (time - perSample * size) / count;
			if (perSample > 0 && fixed >= 0) {
				return fixed + perSample * renderSize;
			}
		}
		// Otherwise, just what they've cost per sample
		return time / size * renderSize;
	}

	/// The biggest render that should take no longer than renderTime
	[[nodiscard]] float sizeFor(float renderTime) const {
		if (size == 0 || time <= 0) {
			return renderTime;
		}
		float spread = count * sizeSquared - size * size;
		if (spread > count * count * 64) {
			float perSample = (count * sizeTime - size * time) / spread;
			float fixed = (time - perSample * size) / count;
			if (perSample > 0 && fixed >= 0) {
				return (renderTime - fixed) / perSample;
			}
		}
		return renderTime * size / time;
	}
};
RenderCost renderCost;

// Time a song tick before a render can take (starting notes, mostly), in samples of time. Ticks that start notes come
// only every so often (on beats, say), and can cost a lot, so it's the most one has taken in the last 2 seconds, to
// keep headroom for the next. Kept as the most in each of 8 quarter-second slots, so an unusually expensive tick (a
// clip launch, say) is forgotten 2 seconds later
class SongTickCost {
public:
	void add(float tickTime, uint32_t now) {
		uint32_t slotsPassed = (now - currentSlotStart) / kSlotLength;
		if (slotsPassed) {
			currentSlotStart += slotsPassed * kSlotLength;
			for (uint32_t i = 0; i < std::min<uint32_t>(slotsPassed, kNumSlots); i++) {
				currentSlot = (currentSlot + 1) % kNumSlots;
				slots[currentSlot] = 0;
			}
			most = *std::max_element(slots.begin(), slots.end());
		}
		slots[currentSlot] = std::max(slots[currentSlot], tickTime);
		most = std::max(most, tickTime);
	}

	/// The most a song tick has taken lately
	[[nodiscard]] float get() const { return most; }

private:
	static constexpr uint32_t kNumSlots = 8;
	static constexpr uint32_t kSlotLength = kSampleRate / 4;
	std::array<float, kNumSlots> slots{};
	uint32_t currentSlot = 0;
	uint32_t currentSlotStart = 0;
	float most = 0;
};
SongTickCost songTickCost;

/// The time to keep for a song tick before the next render: songTickCost if one's due at the start of its window, and
/// none otherwise. Ticks are only ever actioned there - a window that a tick falls in is cut short, so the tick starts
/// the next one - so a render without one due at its start won't have one at all
float songTickReserve(int32_t timeTilNextTick) {
	return timeTilNextTick <= 0 ? songTickCost.get() : 0.f;
}

// How much of what's queued for the codec a render (and song tick) shouldn't be predicted to use up, in samples, for
// other tasks and the occasional slower render. Bigger renders are only done if they fit within the rest. Renders
// whose cost jumps (the one right after a song tick that ends a chord, say) can take 8-15 samples longer than
// predicted. And it's above where cullVoices() hard culls (32 below kCullMargin), with room for rounding the render up
// to a multiple of 4 samples, so that catching up can't cause a hard cull by itself
constexpr int32_t kRenderSafetyMargin = kCullMargin - 32 + 4;

// For this many renders after one that starts with a song tick, the margin is expected to dip: the tick took time, and
// the notes it started and stopped are being rendered while the queue catches up. Outside that, a margin under the cull
// limit means the voices playing don't fit
constexpr uint32_t kTickRecoveryRenders = 3;
// Renders since the last one that started with a song tick
uint32_t rendersSinceSongTick = kTickRecoveryRenders + 1;

// 7 can overwhelm SD bandwidth if we schedule the loads badly. It could be improved by starting future loads
// earlier for now we provide an outlet in culling a single voice if we're under MIN_VOICES and still getting close
// to the limit
constexpr int MIN_VOICES = 7;

dsp::Reverb reverb{};
PLACE_INTERNAL_FRUNK SideChain reverbSidechain{};
int32_t reverbSidechainVolume;
int32_t reverbSidechainShape;
int32_t reverbPan = 0;

int32_t reverbSidechainVolumeInEffect; // Active right now - possibly overridden by the sound with the most reverb
int32_t reverbSidechainShapeInEffect;

bool mustUpdateReverbParamsBeforeNextRender = false;

int32_t sideChainHitPending = false;

uint32_t timeLastSideChainHit = 2147483648;
int32_t sizeLastSideChainHit;

Metronome metronome{};
StereoFloatSample approxRMSLevel{0};
AbsValueFollower envelopeFollower{};
int32_t timeLastPopup{0};

SoundDrum* sampleForPreview;
ParamManagerForTimeline* paramManagerForSamplePreview;

// Wavetable browse-preview ping-pong state. Active while sampleForPreview is in OscType::WAVETABLE.
constexpr uint32_t kPreviewWavetableHalfPeriodSamples = kSampleRate * 2; // 2 s per direction
constexpr float kPreviewWavetableDwellFraction = 0.4f;                   // hold each integer slice for 40% of segment
bool previewWavetableActive = false;
uint32_t previewWavetablePhaseSamples = 0;
// Manual scrub: when active, renderSamplePreview() uses previewWavetableManualPos as the slice index instead of
// running the ping-pong. Set by SampleBrowser's vertical encoder; cleared on stopAnyPreviewing (file change).
bool previewWavetableManualActive = false;
float previewWavetableManualPos = 0.0f;
// Read by the LED preview renderer in SampleBrowser. Written by renderSamplePreview() on the audio thread; the
// reader uses these values opportunistically — slight tearing is harmless because the LED render only needs a
// "near-current" position to look animated.
WaveTable* previewWavetableHandle = nullptr;
float previewWavetableSlicePos = 0.0f;

// Placement-new targets, so they need the objects' alignment (Sound is 8-aligned, and the compiler uses aligned stores)
PLACE_SDRAM_BSS alignas(
    ParamManagerForTimeline) char paramManagerForSamplePreviewMemory[sizeof(ParamManagerForTimeline)];
PLACE_SDRAM_BSS alignas(SoundDrum) char sampleForPreviewMemory[sizeof(SoundDrum)];

SampleRecorder* firstRecorder = nullptr;

bool isSampleBeingRecorded(Sample const* sample) {
	for (SampleRecorder* recorder = firstRecorder; recorder != nullptr; recorder = recorder->next) {
		if (recorder->sample == sample) {
			return true;
		}
	}
	return false;
}

// Let's keep these grouped - the stuff we're gonna access regularly during audio rendering
int32_t cpuDireness = 0;
uint32_t timeDirenessChanged;
uint32_t timeThereWasLastSomeReverb = 0x8FFFFFFF;
uint32_t timeReverbLastAudible = 0x8FFFFFFF;
bool reverbRunning = false;
int32_t numSamplesLastTime = 0;
uint32_t nextVoiceState = 1;
bool renderInStereo = true;
bool audioRoutineLocked = false;
uint32_t audioSampleTimer = 0;
bool inputMonitoringWarmedUp = false;
uint8_t usbInputsMonitoredByTrack = 0;
// ~500ms after power-on for the codec ADC to settle before we start monitoring its input (see inputMonitoringWarmedUp),
// then ~50ms to fade it in so monitoring doesn't switch on with a click.
constexpr uint32_t kInputMonitoringWarmupSamples = kSampleRate / 2;
constexpr uint32_t kInputMonitoringFadeInSamples = kSampleRate / 20;
uint32_t i2sTXBufferPos;
uint32_t i2sRXBufferPos;
volatile int voices_started_this_render = 0;
// What those voice starts took, in samples of time (see voiceStarted())
float voiceStartTimeThisRender = 0;
bool headphonesPluggedIn;
bool micPluggedIn;
bool lineInPluggedIn;
bool speakerOn;
bool lineOutPluggedIn;
InputMonitoringMode inputMonitoringMode = InputMonitoringMode::SMART;
bool routineBeenCalled;
uint8_t numHopsEndedThisRoutineCall;

LiveInputBuffer* liveInputBuffers[3];

// For debugging
uint16_t lastRoutineTime;

alignas(CACHE_LINE_SIZE) std::array<StereoSample, SSI_TX_BUFFER_NUM_SAMPLES> renderingMemory;
alignas(CACHE_LINE_SIZE) std::array<int32_t, 2 * SSI_TX_BUFFER_NUM_SAMPLES> reverbMemory;
// The reverb's own output, before it's mixed into renderingMemory, so we can tell when its tail has died away
alignas(CACHE_LINE_SIZE) std::array<StereoSample, SSI_TX_BUFFER_NUM_SAMPLES> reverbOutputMemory;

StereoSample* renderingBufferOutputPos = renderingMemory.begin();
StereoSample* renderingBufferOutputEnd = renderingMemory.begin();

int32_t masterVolumeAdjustmentL;
int32_t masterVolumeAdjustmentR;

bool doMonitoring;
MonitoringAction monitoringAction;

uint32_t saddr;

deluge::fast_vector<Sound*> sounds;
TaskID routine_task_id = -1;

// You must set up dynamic memory allocation before calling this, because of its call to setupWithPatching()
void init() {
	paramManagerForSamplePreview = new ((void*)paramManagerForSamplePreviewMemory) ParamManagerForTimeline();
	paramManagerForSamplePreview->setupWithPatching(); // Shouldn't be an error at init time...
	Sound::initParams(paramManagerForSamplePreview);
	sampleForPreview = new ((void*)sampleForPreviewMemory) SoundDrum();
	sampleForPreview->setupAsSample(paramManagerForSamplePreview);

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
	ModelStackWithParamCollection* modelStackWithParamCollection =
	    modelStack->addTimelineCounter(nullptr)
	        ->addOtherTwoThingsButNoNoteRow(sampleForPreview, paramManagerForSamplePreview)
	        ->addParamCollectionSummary(paramManagerForSamplePreview->getPatchCableSetSummary());

	((PatchCableSet*)modelStackWithParamCollection->paramCollection)->setupPatching(modelStackWithParamCollection);
	sampleForPreview->patcher.performInitialPatching(*sampleForPreview, *paramManagerForSamplePreview);

	sampleForPreview->sideChainSendLevel = 2147483647;

	i2sTXBufferPos = (uint32_t)getTxBufferStart();

	i2sRXBufferPos = (uint32_t)getRxBufferStart()
	                 + ((SSI_RX_BUFFER_NUM_SAMPLES - SSI_TX_BUFFER_NUM_SAMPLES - 16)
	                    << (2 + NUM_MONO_INPUT_CHANNELS_MAGNITUDE)); // Subtracting 5 or more seems fine

	VoicePool::get().repopulate();
	VoiceSamplePool::get().repopulate();
	TimeStretcherPool::get().repopulate();
	LoopCrossfadeReaderPool::get().repopulate();
}

void killAllVoices(bool deletingSong) {
	for (Sound* sound : sounds) {
		sound->killAllVoices();
	}

	// Because we unfortunately don't have a master list of VoiceSamples or actively sounding AudioClips,
	// we have to unassign all of those by going through all AudioOutputs.
	// But if there's no currentSong, that's fine - it's already been deleted, and this has already been called for it
	// before then.
	if (currentSong != nullptr) {
		for (Output* output = currentSong->firstOutput; output != nullptr; output = output->next) {
			if (output->type == OutputType::AUDIO) {
				static_cast<AudioOutput*>(output)->cutAllSound();
			}
		}
	}
}

void songSwapAboutToHappen() {
	// Otherwise, a timer might get called and try to access Clips that we may have deleted below
	uiTimerManager.unsetTimer(TimerName::PLAY_ENABLE_FLASH);
	logAction("a1");
	currentSong->deleteSoundsWhichWontSound();
	logAction("a2");
	playbackHandler.stopAnyRecording();
}

enum CullType { HARD, FORCE, SOFT_ALWAYS, SOFT };

#define AUDIO_LOG_SIZE 64
bool definitelyLog = false;
#if DO_AUDIO_LOG

uint16_t audioLogTimes[AUDIO_LOG_SIZE];
char audioLogStrings[AUDIO_LOG_SIZE][64];
const char* audioLogFiles[AUDIO_LOG_SIZE];
int audioLogLines[AUDIO_LOG_SIZE];

int32_t numAudioLogItems = 0;
#endif

/// Force a voice to stop within this render window. Will click slightly, especially if multiple are stopped in the
/// same render. Will stop an audio clip if there are no voices to kill
void killOneVoice(size_t num_samples) {
	logAction("kill");
	auto lowest_priority_voices = sounds //<
	                              | std::views::filter(&Sound::hasActiveVoices)
	                              | std::views::transform(&Sound::getLowestPriorityVoice);
	auto it = std::ranges::max_element(lowest_priority_voices, [](const auto& a, const auto& b) {
		return a->getPriorityRating() < b->getPriorityRating();
	});
	// are there any active voices to kill?
	if (it == lowest_priority_voices.end()) {
		// no active voices found, try to cull an audio clip instead
		if (currentSong) {
			currentSong->cullAudioClipVoice();
		}
		// return early since there are no active voices to kill
		return;
	}

	const Sound::ActiveVoice& voice = *it;

	bool still_rendering = voice->doImmediateRelease();
	if (!still_rendering) {
		voice->sound.freeActiveVoice(voice);
	}

	D_PRINTLN("killed 1 voice.  numSamples:  %d. Voices left: %d. Audio clips left: %d", num_samples, getNumVoices(),
	          getNumAudio());
}

/// Force a voice to release very quickly - will be almost instant but not click
void terminateOneVoice(size_t numSamples) {
	logAction("terminate");

	auto all_voices = sounds | std::views::transform(&Sound::voices) | std::views::join;

	if (all_voices.empty()) {
		return;
	}

	// The skip filter must apply to the first voice too (see Sound::terminateOneActiveVoice / issue #4721):
	// seeding `best` unfiltered let an already-fast-releasing front voice absorb every cull in the window.
	const Sound::ActiveVoice* best = nullptr;
	for (const auto& voice : all_voices) {
		if (voice->isCullFading()) {
			continue;
		}
		if (best == nullptr || (*best)->getPriorityRating() < voice->getPriorityRating()) {
			best = &voice;
		}
	}

	if (best == nullptr) {
		return;
	}

	const Sound::ActiveVoice& voice = *best;
	bool still_rendering = voice->doFastRelease(2 * SOFT_CULL_INCREMENT);
	if (!still_rendering) {
		voice->sound.freeActiveVoice(voice);
	}

	D_PRINTLN("terminated 1 voice.  numSamples:  %d. Voices left: %d. Audio clips left: %d", numSamples, getNumVoices(),
	          getNumAudio());
}

/// Force a voice to release, or speed up its release if the oldest voice is already releasing
void forceReleaseOneVoice(size_t num_samples) {
	logAction("force release");
	auto all_voices = sounds | std::views::transform(&Sound::voices) | std::views::join;
	if (all_voices.empty()) {
		return;
	}

	// Don't spend another soft cull on a voice that's already disappearing at the cull fade rate. FAST_RELEASE has a
	// high priority rating, so without this filter repeated soft culls can chase the same fading voice while long
	// musical-release tails keep stacking up.
	const Sound::ActiveVoice* best = nullptr;
	for (const auto& voice : all_voices) {
		if (voice->isCullFading()) {
			continue;
		}
		if (best == nullptr || (*best)->getPriorityRating() < voice->getPriorityRating()) {
			best = &voice;
		}
	}

	if (best == nullptr) {
		return;
	}

	const Sound::ActiveVoice& voice = *best;

	auto stage = voice->envelopes[0].state;
	if (stage < EnvelopeStage::FAST_RELEASE) {
		D_PRINTLN("force released 1 voice.  numSamples:  %d. Voices left: %d. Audio clips left: %d", num_samples,
		          getNumVoices(), getNumAudio());
	}
	else {
		D_PRINTLN("sped up release for 1 voice.  numSamples:  %d. Voices left: %d. Audio clips left: %d", num_samples,
		          getNumVoices(), getNumAudio());
	}

	bool still_rendering = voice->speedUpRelease();
	if (!still_rendering) {
		voice->sound.freeActiveVoice(voice);
	}
}

int32_t getNumAudio() {
	return currentSong != nullptr ? currentSong->countAudioVoices() : 0;
}

int32_t getNumVoices() {
	return std::transform_reduce(sounds.cbegin(), sounds.cend(), 0, std::plus{},
	                             [](auto sound) { return sound->voices().size(); });
}

void routineWithClusterLoading(bool mayProcessUserActionsBetween) {
	logAction("AudioDriver::routineWithClusterLoading");

	routineBeenCalled = false;

	audioFileManager.loadAnyEnqueuedClusters(mayProcessUserActionsBetween);

	if (!routineBeenCalled) {
		// bypassCulling = true; // yolo? Sean: not sure if this is necessary

		logAction("call runRoutine() from routineWithClusterLoading()");
		runRoutine();
	}

	// The routine above may have queued MIDI for USB devices - keep it going out on time
	MidiEngine::serviceUSBWhileBusy();
}

void runRoutine() {
	// check if we've setup the audio routine task
	if (routine_task_id != -1) [[likely]] {
		// run AudioEngine::routine() task so that scheduler is aware
		runTask(AudioEngine::routine_task_id);
	}
	// otherwise call audio routine directly (necessary otherwise Deluge freezes on boot)
	else {
		ignoreForStats();
		routine();
	}
}

#define TICK_TYPE_SWUNG 1
#define TICK_TYPE_TIMER 2

extern uint16_t g_usb_usbmode;

uint8_t numRoutines = 0;

// not in header (private to audio engine)
/// determines how many voices to cull based on num audio samples, current voices and numSamplesLimit
void cullVoices(size_t numSamples, int32_t numAudio, int32_t numVoice) {

	bool culled = false;
	// Starting voices takes time that won't be needed again, so don't cull for the time the last render's voice starts
	// took - but only for that much (the voices themselves have to be rendered from now on, so they count)
	auto max_num_samples = numSamplesLimit + static_cast<int32_t>(std::ceil(voiceStartTimeThisRender));
	static int32_t last_num_samples_over = 0;
	int32_t num_samples_over_limit = numSamples - max_num_samples;

	if (numAudio + numVoice > MIN_VOICES) {

		// If it's real dire, do a proper immediate cull
		if (num_samples_over_limit >= 32) {

			int32_t num_to_cull = (num_samples_over_limit >> 4);
			// leave at least 7 - below this point culling won't save us
			// if they can't load their sample in time they'll stop the same way anyway
			num_to_cull = std::min(num_to_cull, numAudio + numVoice - MIN_VOICES);

			// soft cull one voice, then terminate half the remainder and kill the other half
			auto num_to_hard_cull = num_to_cull - 1;
			auto num_to_kill = num_to_hard_cull / 2;
			auto num_to_terminate = num_to_hard_cull - num_to_kill;

			D_PRINTLN("Culling %d voices - 1 force, %d  terminate, %d kill", num_to_cull, num_to_terminate,
			          num_to_kill);
			for (int32_t i = 0; i < num_to_kill; i++) {
				// cull with immediate release
				killOneVoice(numSamples);
			}
			for (int32_t i = 0; i < num_to_terminate; i++) {
				// cull with fast release
				terminateOneVoice(numSamples);
			}
			// soft cull
			forceReleaseOneVoice(numSamples);

#if ALPHA_OR_BETA_VERSION
			logAction("hard cull");

#endif
			culled = true;
		}

		// Or if it's just a little bit dire, do a soft cull with fade-out. Right after a song tick, only if numSamples
		// is increasing - the margin dips there while the queue catches up with the tick - but otherwise for sure: the
		// load then is the voices playing, and they don't fit
		else if (num_samples_over_limit >= 0) {
			bool afterTick = rendersSinceSongTick <= kTickRecoveryRenders;
			if (!afterTick || (last_num_samples_over > 0 && num_samples_over_limit >= last_num_samples_over)) {
				forceReleaseOneVoice(numSamples);
				if (numRoutines > 0) {
					culled = true;
					D_PRINTLN("culling in second routine");
				}
			}
		}
	}
	else {
		// Cull anyway if things are bad
		if (num_samples_over_limit >= 40) {
			D_PRINTLN("under min voices but culling anyway");
			forceReleaseOneVoice(numSamples);
			culled = true;
		}
	}
	last_num_samples_over = num_samples_over_limit;

	// blink LED to alert the user
	if (culled && FlashStorage::highCPUUsageIndicator) {
		if (indicator_leds::getLedBlinkerIndex(IndicatorLED::PLAY) == 255) {
			indicator_leds::indicateAlertOnLed(IndicatorLED::PLAY);
		}
	}
}

// not in header (private to audio engine)
/// How many samples to render, given how many there's space for in the output buffer. Can be up to 128
size_t getRenderSize(size_t numSamples, int32_t timeTilNextTick) {
	size_t const spaceInBuffer = numSamples;
	// Double the number of samples we're going to do - within some constraints
	int32_t sampleThreshold = 6; // If too low, it'll lead to bigger audio windows and stuff
	constexpr size_t maxAdjustedNumSamples = SSI_TX_BUFFER_NUM_SAMPLES;

	if (numSamples < maxAdjustedNumSamples) {
		int32_t samplesOverThreshold = numSamples - sampleThreshold;
		if (samplesOverThreshold > 0) {
			samplesOverThreshold = samplesOverThreshold << 1;
			numSamples = sampleThreshold + samplesOverThreshold;
		}
	}
	numSamples = std::min(numSamples, maxAdjustedNumSamples);

	// But not so many that the render (and a song tick before it) would use up what's still queued for the codec -
	// when the CPU's busy, doubling can make a render take longer than the backlog it's catching up on. Never fewer
	// than there's space for, though
	if (numSamples > spaceInBuffer) {
		float timeAvailable = (float)(SSI_TX_BUFFER_NUM_SAMPLES - (int32_t)spaceInBuffer - kRenderSafetyMargin)
		                      - songTickReserve(timeTilNextTick);
		float sizeAllowed = renderCost.sizeFor(timeAvailable);
		if (sizeAllowed < (float)numSamples) {
			numSamples = std::max(spaceInBuffer, (size_t)std::max(sizeAllowed, 0.f));
		}
	}

	// Want to round to be doing a multiple of 4 samples so the NEON functions can be utilized most efficiently.
	// Note - this can take numSamples up as high as SSI_TX_BUFFER_NUM_SAMPLES (currently 128).
	if (numSamples >= 3) {
		numSamples = (numSamples + 2) & ~3;
	}
	return numSamples;
}

// not in header (private to audio engine)
/// set the direness level and cull any voices - before increasing the number of samples
inline void setDireness(size_t numSamples, int32_t timeTilNextTick) {
	// numSamples is the space in the output buffer, so the rest is still queued for the codec. The next render won't
	// output anything until it's done, so predict how long it'll take from its size and what recent renders have cost,
	// plus a song tick if one's due first
	int32_t queued = SSI_TX_BUFFER_NUM_SAMPLES - (int32_t)numSamples;
	size_t renderSize = getRenderSize(numSamples, timeTilNextTick);
	// If a tick falls within the window, tickSongFinalizeWindows() will cut the render short there
	if (timeTilNextTick > 0) {
		renderSize = std::min<size_t>(renderSize, timeTilNextTick);
	}
	int32_t predicted = (int32_t)(songTickReserve(timeTilNextTick) + renderCost.predict(renderSize));
	int32_t margin = queued - predicted;

	// Direness (cheaper oscillators, interpolation and filters) is for when the voices playing take more time than
	// there is, so it goes by the smallest render that keeps up - one that fills the space - not the bigger one
	// getRenderSize() may pick to catch up, whose margin it shrinks towards kRenderSafetyMargin whatever the load. And
	// not right after a song tick: the margin dips there while the queue catches up with the tick, and cheaper voices
	// wouldn't help that - they'd just stay cheap for the rest of the step, as direness only falls 1 per 1/8 s
	int32_t keepUpSize = numSamples;
	if (timeTilNextTick > 0) {
		keepUpSize = std::min<int32_t>(keepUpSize, timeTilNextTick);
	}
	int32_t keepUpMargin =
	    queued - (int32_t)(songTickReserve(timeTilNextTick) + renderCost.predict(std::max<int32_t>(keepUpSize, 0)));
	int32_t direnessLevel = std::max<int32_t>(numSamplesLimit + kCullMargin - keepUpMargin, 0);
	bool afterTick = rendersSinceSongTick <= kTickRecoveryRenders;
	numSamples = std::max<int32_t>(numSamplesLimit + kCullMargin - margin, 0);

	// don't smooth this - used for other decisions as well
	if (direnessLevel >= direnessThreshold && !afterTick) {
		int32_t newDireness = std::min<int32_t>(direnessLevel - (direnessThreshold - 1), 14);
		if (newDireness >= cpuDireness) {
			cpuDireness = newDireness;
			timeDirenessChanged = audioSampleTimer;
		}
	}
	// otherwise lower it (with some hysteresis to avoid jittering
	else if (direnessLevel < direnessThreshold - 3) {
		if ((int32_t)(audioSampleTimer - timeDirenessChanged) >= (kSampleRate >> 3)) { // Only if it's been long enough
			timeDirenessChanged = audioSampleTimer;
			cpuDireness--;
			if (cpuDireness < 0) {
				cpuDireness = 0;
			}
			else {
				D_PRINTLN("direness:  %d", cpuDireness);
			}
		}
	}

	if (numSamples >= direnessThreshold) {
		auto numAudio = currentSong ? currentSong->countAudioVoices() : 0;
		auto numVoice = getNumVoices();
		if (!bypassCulling) {
			cullVoices(numSamples, numAudio, numVoice);
		}
		else {

			int32_t num_samples_over_limit = (int32_t)numSamples - numSamplesLimit;
			if (num_samples_over_limit >= 0) {
				D_PRINTLN("numSamples %d, numVoice %d, numAudio %d", numSamples, numVoice, numAudio);
				logAction("skipped cull");
			}
		}
	}
}

// MIDI / gate output scheduling. Gates changed while finalizing the render window are captured along with their sample
// offset within the window, then converted to a system timer time once rendering is done and we know where the
// playhead is. MIDI is queued by the MidiEngine with its due time already worked out from where the playhead was at
// the start of the window (see setMIDIDueAtWindowOffset()). The MIDI/gate timer ISR sends only what's due each time it
// fires and re-arms itself for anything else.
namespace {
struct WindowOutput {
	int32_t offset; ///< samples from the start of the render window
	GateOutputs gates;
};

struct ScheduledOutput {
	uint32_t due; ///< system timer ticks, see getSystemTicks()
	GateOutputs gates;
};

constexpr size_t kMaxWindowOutputs = 8;
constexpr size_t kMaxScheduledOutputs = 16;

etl::vector<WindowOutput, kMaxWindowOutputs> windowOutputs;

// Sorted by due time. Shared with the ISR, so only access it with interrupts disabled - functions using it take an
// InterruptsDisabled to enforce that
etl::vector<ScheduledOutput, kMaxScheduledOutputs> scheduledOutputs;
// A flush from the ISR left something in the MIDI output buffer - USB was busy/locked, or UART was still sending - so
// the timer's been re-armed to flush again. Same access rules as scheduledOutputs
bool midiFlushIncomplete = false;

// Anything due within a sample of now gets sent rather than re-arming the timer for it
constexpr int32_t kOutputTimeTolerance = kSystemTicksPerSampleQ8 >> 8;
// The MIDI/gate output timer runs with a prescaler of 64 (see main.c)
constexpr int32_t kOutputTimerPrescaleMagnitude = 6;
// If a flush couldn't send everything, try again after 0.1ms
constexpr int32_t kMIDIRetryTicks = DELUGE_CLOCKS_PER / 10000;

// System timer time at the start of the current render window, and how many samples the playhead was then from lapping
// the start of the window - together these give the time each sample in the window will be played
uint32_t windowStartTicks = 0;
int32_t windowSamplesBeforeLappingPlayHead = 0;

/// MIDI sent from now on is due when the playhead reaches this offset in the current render window
void setMIDIDueAtWindowOffset(int32_t offset) {
	midiEngine.setMIDIDue(dueAtWindowOffset(windowStartTicks, windowSamplesBeforeLappingPlayHead, offset));
}

void mergeGateOutputs(GateOutputs& into, const GateOutputs& from) {
	into.levels = (into.levels & ~from.mask) | from.levels;
	into.cvWaitMask = (into.cvWaitMask & ~from.mask) | from.cvWaitMask;
	into.mask |= from.mask;
	into.needsMinOffTime |= from.needsMinOffTime;
}

void removeGateOutputs(GateOutputs& gates, uint8_t gateMask) {
	gates.mask &= ~gateMask;
	gates.levels &= ~gateMask;
	gates.cvWaitMask &= ~gateMask;
}

/// Take any gates changed since the last call, to be output at this offset in the window
void captureWindowOutputs(int32_t offset) {
	if (offset < 0) {
		D_PRINTLN("negative offset");
	}
	GateOutputs gates = cvEngine.takePendingGateOutputs(true);
	if (gates.mask == 0) {
		return;
	}

	auto output = std::find_if(windowOutputs.begin(), windowOutputs.end(),
	                           [offset](const WindowOutput& o) { return o.offset == offset; });
	if (output == windowOutputs.end()) {
		if (!windowOutputs.full()) {
			windowOutputs.push_back(WindowOutput{.offset = offset, .gates = {}});
		}
		// Otherwise (shouldn't happen) merge into the latest one rather than losing it
		output = &windowOutputs.back();
	}
	mergeGateOutputs(output->gates, gates);
}

/// Send everything which is due
void sendDueOutputs(uint32_t now, const InterruptsDisabled& guard) {
	auto firstNotDue = scheduledOutputs.begin();
	while (firstNotDue != scheduledOutputs.end() && (int32_t)(firstNotDue->due - now) <= kOutputTimeTolerance) {
		cvEngine.outputGates(firstNotDue->gates, guard);
		firstNotDue++;
	}
	scheduledOutputs.erase(scheduledOutputs.begin(), firstNotDue);

	// The output buffers only hold MIDI which is already due so a retry can't send anything early anymore
	midiFlushIncomplete = midiEngine.flushDueMIDI(now + kOutputTimeTolerance, guard);
}

/// Arm the timer for the earliest scheduled output or MIDI retry, or stop it if there's nothing left
void armMidiGateOutputTimer(uint32_t now, const InterruptsDisabled&) {
	disableTimer(TIMER_MIDI_GATE_OUTPUT);
	uint32_t midiDue = 0;
	bool midiQueued = midiEngine.nextMIDIDue(midiDue);
	if (scheduledOutputs.empty() && !midiQueued && !midiFlushIncomplete) {
		return;
	}
	int32_t ticksTilDue = midiFlushIncomplete ? kMIDIRetryTicks : INT32_MAX;
	if (!scheduledOutputs.empty()) {
		ticksTilDue = std::min(ticksTilDue, (int32_t)(scheduledOutputs[0].due - now));
	}
	if (midiQueued) {
		ticksTilDue = std::min(ticksTilDue, (int32_t)(midiDue - now));
	}
	// If it's further away than the timer can count, it'll just fire early, send nothing and re-arm
	ticksTilDue = std::clamp<int32_t>(ticksTilDue >> kOutputTimerPrescaleMagnitude, 1, UINT16_MAX);

	*TCNT[TIMER_MIDI_GATE_OUTPUT] = 0;
	*TGRA[TIMER_MIDI_GATE_OUTPUT] = ticksTilDue;
	timerClearCompareMatchTGRA(TIMER_MIDI_GATE_OUTPUT);
	R_INTC_Enable(INTC_ID_TGIA[TIMER_MIDI_GATE_OUTPUT]);
	enableTimer(TIMER_MIDI_GATE_OUTPUT);
}

void insertScheduledOutput(const ScheduledOutput& output, uint32_t now, const InterruptsDisabled& guard) {
	if (scheduledOutputs.full()) [[unlikely]] {
		// Shouldn't happen - but if it does, send the earliest one now to make room
		scheduledOutputs.front().due = now;
		sendDueOutputs(now, guard);
	}
	// After any already scheduled for the same time, so they keep their order
	auto position = std::upper_bound(
	    scheduledOutputs.begin(), scheduledOutputs.end(), output,
	    [](const ScheduledOutput& a, const ScheduledOutput& b) { return (int32_t)(a.due - b.due) < 0; });
	scheduledOutputs.insert(position, output);
}

/// When not rendering in real time there's no playhead to schedule against, so just send everything now
void sendWindowOutputsNow() {
	CriticalSectionGuard guard;
	for (const WindowOutput& output : windowOutputs) {
		cvEngine.outputGates(output.gates, guard);
	}
	windowOutputs.clear();
	midiEngine.flushAllQueuedMIDI(guard);
}
} // namespace

void cancelScheduledGates(uint8_t gateMask, const InterruptsDisabled&) {
	for (WindowOutput& output : windowOutputs) {
		removeGateOutputs(output.gates, gateMask);
	}
	for (ScheduledOutput& output : scheduledOutputs) {
		removeGateOutputs(output.gates, gateMask);
	}
}

void midiGateOutputTimerFired() {
	ISRCriticalSectionGuard guard;
	uint32_t now = getSystemTicks();
	sendDueOutputs(now, guard);
	armMidiGateOutputTimer(now, guard);
}

int32_t getTimeTilNextSongTick(int32_t* nextTickType = nullptr);

// The voice-start budget (wouldRefuseVoiceStart(), voiceStarted()). Starting a voice takes about a sample of time, and
// then the voice has to be rendered - in this render, and in the next ones, whose predicted cost (renderCost, a
// decaying average) only catches up with the extra voices gradually. So voices start only while that still fits:
// while what will be left queued for the codec when this render is done - what was queued when it began, minus the
// time spent so far (song tick and voice starts included), the predicted render, and for every voice started in this
// render or the last one (and one more), its share of a render twice over plus a voice start - stays above
// kCullMargin, where culling would start. Notes that don't fit wait in DeferredNoteOns for a later render. At least one
// voice starts per render, so they always get going; this replaces a fixed limit of 1 per render (4 when the CPU
// wasn't busy), which smeared a 20-note step over 10-15 ms at the loads where it was 1.
namespace {
// A backstop. The charge for a voice's share of a render is rough (the voices just released by the same step are still
// fading out and dilute it), and every voice that starts makes the next renders' predictions - which getRenderSize()
// fills to within a few samples of what's queued - too optimistic until renderCost catches up. Measured in the
// emulator at Deluge speed, 8 per render let the codec buffer get down to 3-5 samples from empty after a burst; 4 keeps
// it where the old 1-per-render rule did, and still gets a 20-note step going in about half the time
constexpr int32_t kMaxVoiceStartsPerRender = 4;

// Samples of time one voice start takes: a decaying average of the measured starts, like RenderCost. They cost about
// the same each (mostly Voice::noteOn()'s initial patching), so a short memory is plenty
float voiceStartCost = 1.f;

// Set while routine_() renders: what was queued for the codec when it began, the render's size, and what one voice
// adds to it (its share of the predicted render, in samples of time)
bool budgetingRender = false;
int32_t budgetQueuedAtStart = 0;
size_t budgetRenderSize = 0;
float budgetVoiceRenderCost = 0;

// Voices started in the previous render, which this render's prediction doesn't fully include yet
int32_t voicesStartedLastRender = 0;

/// A voice's share of a render of this size: the predicted render spread over the voices playing (so the fixed costs
/// are shared out too, which errs on the safe side)
float voiceRenderCost(size_t renderSize) {
	return renderCost.predict(renderSize) / (float)std::max<int32_t>(getNumVoices(), 1);
}

float ticksToSamples(uint32_t ticks) {
	return (float)(ticks << 8) / kSystemTicksPerSampleQ8;
}

// For renderHeadroom: what the last render started with
bool renderedBefore = false;
uint32_t lastRenderStartTicks;
size_t lastRenderQueuedAfter; // Samples queued for the codec at its start, plus the ones it rendered

/// Count how close this render came to the codec running out. The TX buffer position wraps every
/// SSI_TX_BUFFER_NUM_SAMPLES, so if the codec ran right through what was queued, the space looks fine. Only the time
/// since the last render shows that
void noteRenderHeadroom(size_t txQueued, uint32_t startTicks) {
	if (renderedBefore) {
		float played = (float)(startTicks - lastRenderStartTicks) * 256.f / kSystemTicksPerSampleQ8;
		// A couple of samples' slack for the timer and the codec's clocks not quite agreeing
		if (played > (float)(lastRenderQueuedAfter + 2)) {
			renderHeadroom.underruns++;
		}
	}
	renderHeadroom.renders++;
	renderHeadroom.minQueued = std::min<uint32_t>(renderHeadroom.minQueued, txQueued);
	if (txQueued < kRenderNearMissSamples) {
		renderHeadroom.nearMisses++;
	}
}

void voiceStartBudgetForRender(size_t queuedAtStart, size_t renderSize) {
	budgetingRender = true;
	budgetQueuedAtStart = static_cast<int32_t>(queuedAtStart);
	budgetRenderSize = renderSize;
	budgetVoiceRenderCost = voiceRenderCost(renderSize);
}

void voiceStartBudgetBetweenRenders() {
	budgetingRender = false;
}

/// What will be left queued for the codec when the current (or, between renders, the next) render is done, if
/// another voice starts first. Samples
float marginAfterAnotherVoiceStart() {
	float margin;
	float perVoice;
	if (budgetingRender) {
		float spent = ticksToSamples(getSystemTicks() - windowStartTicks);
		margin = budgetQueuedAtStart - spent - renderCost.predict(budgetRenderSize);
		perVoice = budgetVoiceRenderCost;
	}
	else {
		// The same prediction setDireness() will make for the next render, from what's queued now
		size_t space = ((uint32_t)((uint32_t)getTxBufferCurrentPlace() - i2sTXBufferPos)
		                >> (2 + NUM_MONO_OUTPUT_CHANNELS_MAGNITUDE))
		               & (SSI_TX_BUFFER_NUM_SAMPLES - 1);
		int32_t timeTilNextTick = getTimeTilNextSongTick();
		size_t renderSize = getRenderSize(space, timeTilNextTick);
		margin =
		    (SSI_TX_BUFFER_NUM_SAMPLES - space) - songTickReserve(timeTilNextTick) - renderCost.predict(renderSize);
		perVoice = voiceRenderCost(renderSize);
	}
	int32_t newVoices = voices_started_this_render + voicesStartedLastRender + 1;
	return margin - 2 * perVoice * newVoices - voiceStartCost;
}
} // namespace

void scheduleMidiGateOutISR(size_t numSamples);
void setMonitoringMode();
void renderSongFX(size_t numSamples);
void renderSamplePreview(size_t numSamples);
void renderReverb(size_t numSamples);
void tickSongFinalizeWindows(size_t& numSamples);
void flushMIDIGateBuffers();
void renderAudio(size_t numSamples);
void renderAudioForStemExport(size_t numSamples);
void dumpAudioLog();
bool calledFromScheduler = false;

/// inner loop of audio rendering, deliberately not in header
[[gnu::hot]] void routine_() {
	static double last_call_time = getSystemTime();
	double current_time = getSystemTime();
	if (current_time - last_call_time > 0.003) {
		// If the audio routine is called at less than a 3ms interval, something is wrong
		D_PRINTLN("Audio routine latency high: %.3fms", (current_time - last_call_time) * 1000.);
	}
	last_call_time = current_time;
#ifndef USE_TASK_MANAGER // if not using task manager, midi and analog clock are processed together with audio
	// process midi clock
	playbackHandler.midiRoutine();
	// process analog clock
	playbackHandler.routine();
#endif
	// At this point, there may be MIDI, including clocks, waiting to be sent.

	GeneralMemoryAllocator::get().checkStack("AudioDriver::routine");

	saddr = (uint32_t)(getTxBufferCurrentPlace());
	size_t numSamples = ((uint32_t)(saddr - i2sTXBufferPos) >> (2 + NUM_MONO_OUTPUT_CHANNELS_MAGNITUDE))
	                    & (SSI_TX_BUFFER_NUM_SAMPLES - 1);

	if (numSamples <= (10 * numRoutines)) {
		if (!numRoutines && calledFromScheduler) {
			ignoreForStats();
		}
		return;
	}

	// From here on, MIDI is due when the playhead reaches the start of this window, until a MIDI tick in the window
	// moves that along
	windowStartTicks = getSystemTicks();
	windowSamplesBeforeLappingPlayHead = numSamples;
	setMIDIDueAtWindowOffset(0);

	flushMIDIGateBuffers();

	// Whether the song ticks at the start of this window - and if not, where the window will be cut short for one
	int32_t const timeTilNextTick = getTimeTilNextSongTick();
	rendersSinceSongTick = (timeTilNextTick <= 0) ? 0 : std::min(rendersSinceSongTick + 1, kTickRecoveryRenders + 1);
	setDireness(numSamples, timeTilNextTick);

	// What's left of the TX buffer is still waiting for the codec, in front of this render
	size_t const txQueued = SSI_TX_BUFFER_NUM_SAMPLES - numSamples;
	noteRenderHeadroom(txQueued, windowStartTicks);

	numSamples = getRenderSize(numSamples, timeTilNextTick);
	voicesStartedLastRender = voices_started_this_render;
	voices_started_this_render = 0;
	voiceStartTimeThisRender = 0;
	voiceStartBudgetForRender(txQueued, numSamples);

	uint32_t tickStartTicks = getSystemTicks();
	tickSongFinalizeWindows(numSamples);
	uint32_t renderStartTicks = getSystemTicks();
	voiceStartBudgetForRender(txQueued, numSamples); // The tick may have cut the window short

	// Note-ons the song tick (this one or an earlier one) held back because they couldn't have started a voice then.
	// Counted as part of the render, like the pending notes Sound::render() would otherwise start
	DeferredNoteOns::sendWhatCanStart();

	numSamplesLastTime = numSamples;

	// Bring the USB input up to where this render will read it, just like the codec's DMA has for the SSI RX buffer
	usb_audio::fillInputRing(i2sRXBufferPos, numSamples, txQueued);

	renderAudio(numSamples);

	renderedBefore = true;
	lastRenderStartTicks = windowStartTicks;
	lastRenderQueuedAfter = txQueued + numSamples;

	renderCost.add(numSamples, (float)((getSystemTicks() - renderStartTicks) << 8) / kSystemTicksPerSampleQ8);
	songTickCost.add((float)((renderStartTicks - tickStartTicks) << 8) / kSystemTicksPerSampleQ8, audioSampleTimer);

	scheduleMidiGateOutISR(numSamples);

#if DO_AUDIO_LOG
	dumpAudioLog();
#endif

	sideChainHitPending = 0;
	audioSampleTimer += numSamples;

	// Once the codec has had time to settle after power-on and monitoring has faded in, allow full input monitoring.
	// Latches true and stays true, so audioSampleTimer wrapping around can't mute monitoring again.
	if (!inputMonitoringWarmedUp && audioSampleTimer >= kInputMonitoringWarmupSamples + kInputMonitoringFadeInSamples) {
		inputMonitoringWarmedUp = true;
	}

	bypassCulling = false;
	voiceStartBudgetBetweenRenders();
}
RenderHeadroom renderHeadroom{.minQueued = SSI_TX_BUFFER_NUM_SAMPLES};

void resetRenderHeadroom() {
	renderHeadroom = RenderHeadroom{.minQueued = SSI_TX_BUFFER_NUM_SAMPLES};
}

q31_t getInputMonitoringGain(uint32_t offset) {
	if (inputMonitoringWarmedUp) {
		return std::numeric_limits<q31_t>::max();
	}
	uint32_t time = audioSampleTimer + offset;
	if (time <= kInputMonitoringWarmupSamples) {
		return 0;
	}
	uint32_t elapsed = time - kInputMonitoringWarmupSamples;
	if (elapsed >= kInputMonitoringFadeInSamples) {
		return std::numeric_limits<q31_t>::max();
	}
	return static_cast<q31_t>((static_cast<uint64_t>(elapsed) * std::numeric_limits<q31_t>::max())
	                          / kInputMonitoringFadeInSamples);
}

int32_t* getInputBufferStart(AudioInputChannel channel) {
	return isUSBInput(channel) ? usb_audio::getInputRingStart(usbInputNumber(channel)) : getRxBufferStart();
}

int32_t* getInputBufferEnd(AudioInputChannel channel) {
	return isUSBInput(channel) ? usb_audio::getInputRingEnd(usbInputNumber(channel)) : getRxBufferEnd();
}

int32_t* getInputReadPos(AudioInputChannel channel) {
	auto* rxPos = reinterpret_cast<int32_t*>(i2sRXBufferPos);
	return isUSBInput(channel) ? usb_audio::toInputRing(rxPos, usbInputNumber(channel)) : rxPos;
}

void renderAudio(size_t numSamples) {
	std::span renderingBuffer{renderingMemory.data(), numSamples};
	std::span reverbBuffer{reverbMemory.data(), numSamples};

	memset(&renderingMemory, 0, renderingBuffer.size_bytes());
	memset(&reverbMemory, 0, reverbBuffer.size_bytes());

	if (sideChainHitPending != 0) {
		timeLastSideChainHit = audioSampleTimer;
		sizeLastSideChainHit = sideChainHitPending;
	}

	numHopsEndedThisRoutineCall = 0;
	usbInputsMonitoredByTrack = 0;
	// Multitrack USB's track buses - except while exporting stems in real time, which need every track
	usb_audio::startRender(!stemExport.processStarted);

	// Render audio for song
	if (currentSong != nullptr) {
		currentSong->renderAudio(renderingBuffer, reverbBuffer.data(), sideChainHitPending);
	}

	renderReverb(numSamples);

	renderSamplePreview(numSamples);

	renderSongFX(numSamples);

	metronome.render(renderingBuffer);

	approxRMSLevel = envelopeFollower.calcApproxRMS(renderingBuffer);

	setMonitoringMode();

	renderingBufferOutputPos = renderingMemory.begin();
	renderingBufferOutputEnd = renderingMemory.begin() + numSamples;
}

void renderAudioForStemExport(size_t numSamples) {
	std::span renderingBuffer{renderingMemory.data(), numSamples};
	std::span reverbBuffer{reverbMemory.data(), numSamples};

	memset(&renderingMemory, 0, renderingBuffer.size_bytes());
	memset(&reverbMemory, 0, reverbBuffer.size_bytes());

	if (sideChainHitPending) {
		timeLastSideChainHit = audioSampleTimer;
		sizeLastSideChainHit = sideChainHitPending;
	}

	numHopsEndedThisRoutineCall = 0;
	usbInputsMonitoredByTrack = 0;
	usb_audio::startRender(false); // Every track goes in the stems

	// Render audio for song
	if (currentSong != nullptr) {
		currentSong->renderAudio(renderingBuffer, reverbBuffer.data(), sideChainHitPending);
	}

	if (stemExport.includeSongFX) {
		renderReverb(numSamples);
		renderSongFX(numSamples);
	}

	// If we're recording final output for offline stem export with song FX
	// Check if we have a recorder
	SampleRecorder* recorder = audioRecorder.recorder;
	if (recorder && recorder->mode == AudioInputChannel::OFFLINE_OUTPUT) {
		// continue feeding audio if we're not finished recording
		if (recorder->status < RecorderStatus::FINISHED_CAPTURING_BUT_STILL_WRITING) {
			recorder->feedAudio(renderingBuffer, true);
		}
	}

	approxRMSLevel = envelopeFollower.calcApproxRMS(renderingBuffer);

	doMonitoring = false;
	monitoringAction = MonitoringAction::NONE;

	renderingBufferOutputPos = renderingMemory.begin();
	renderingBufferOutputEnd = renderingMemory.begin() + numSamples;
}

void flushMIDIGateBuffers() {
	CriticalSectionGuard guard;
	// Gates (other than run, which has to respect the minimum gate off time) are newer than anything already scheduled
	// for those channels, so they supersede it
	GateOutputs gates = cvEngine.takePendingGateOutputs(false);
	if (gates.mask != 0) {
		cancelScheduledGates(gates.mask, guard);
		cvEngine.outputGates(gates, guard);
	}

	captureWindowOutputs(0);

	// The output buffers only hold MIDI which is already due (or sysex, which isn't queued), so they can go now
	if (midiEngine.anythingInOutputBuffer()) {
		midiEngine.flushMIDI();
	}
}

/// How many samples from the start of the next render window (audioSampleTimer) the next song tick - timer or swung -
/// is due: 0 or less if it's due right at the start, so the render will action it first. Only looks, so it can be
/// called ahead of tickSongFinalizeWindows(). 9999 if no clock is running, or no tick is scheduled yet (following an
/// external clock, before the next input tick)
int32_t getTimeTilNextSongTick(int32_t* nextTickType) {
	int32_t tickType = 0;
	uint32_t timeNextTick = audioSampleTimer + 9999;

	if (playbackHandler.isEitherClockActive()) {
		if (playbackHandler.isInternalClockActive()) {
			timeNextTick = playbackHandler.timeNextTimerTickBig >> 32;
			tickType = TICK_TYPE_TIMER;
		}

		// Or if a swung tick is scheduled sooner...
		if (playbackHandler.swungTickScheduled
		    && (int32_t)(playbackHandler.scheduledSwungTickTime - timeNextTick) < 0) {
			timeNextTick = playbackHandler.scheduledSwungTickTime;
			tickType = TICK_TYPE_SWUNG;
		}
	}

	if (nextTickType != nullptr) {
		*nextTickType = tickType;
	}
	return (int32_t)(timeNextTick - audioSampleTimer);
}

void tickSongFinalizeWindows(size_t& numSamples) {
	// If a timer-tick is due during or directly after this window of audio samples...
	if (playbackHandler.isEitherClockActive()) {

startAgain:
		int32_t nextTickType = 0;
		int32_t timeTilNextTick = getTimeTilNextSongTick(&nextTickType);

		// If tick occurs right now at the start of this window - which is fairly likely, cos we would have cut the
		// previous window short if it had such a tick during it...
		if (timeTilNextTick <= 0) {
			if (nextTickType == TICK_TYPE_TIMER) {
				playbackHandler.actionTimerTick();
			}
			else if (nextTickType == TICK_TYPE_SWUNG) {
				playbackHandler.actionSwungTick();
				playbackHandler.scheduleSwungTick(); // If that swung tick action just did a song swap, this will have
				                                     // already been called, but fortunately this doesn't break anything
			}

			// Those could have outputted clock or gates, which need to go at the start of the window. MIDI's already
			// due then
			captureWindowOutputs(0);

			goto startAgain;
		}

		// If the tick is during this window, shorten the window so we stop right at the tick
		if (timeTilNextTick < numSamples) {
			numSamples = timeTilNextTick;
		}

		// And now we know how long the window's definitely going to be, see if we want to do any trigger clock or
		// MIDI clock out ticks during it
		if (!stemExport.renderingOffline()) {
			// only send trigger clock out if you've enabled it
			if (cvEngine.isTriggerClockOutputEnabled()) {
				if (playbackHandler.triggerClockOutTickScheduled) {
					int32_t timeTilTriggerClockOutTick = playbackHandler.timeNextTriggerClockOutTick - audioSampleTimer;
					if (std::cmp_less(timeTilTriggerClockOutTick, numSamples)) {
						playbackHandler.doTriggerClockOutTick();
						playbackHandler.scheduleTriggerClockOutTick(); // Schedules another one

						captureWindowOutputs(timeTilTriggerClockOutTick);
					}
				}
				else {
					playbackHandler.scheduleTriggerClockOutTick();
				}
			}

			// only send midi clock out if you've enabled it
			if (playbackHandler.currentlySendingMIDIOutputClocks()) {
				if (playbackHandler.midiClockOutTickScheduled) {
					int32_t timeTilMIDIClockOutTick = playbackHandler.timeNextMIDIClockOutTick - audioSampleTimer;
					if (std::cmp_less(timeTilMIDIClockOutTick, numSamples)) {
						// The clock, and any MIDI after it (it's sent in order), is due at this point in the window
						setMIDIDueAtWindowOffset(timeTilMIDIClockOutTick);
						playbackHandler.doMIDIClockOutTick();
						playbackHandler.scheduleMIDIClockOutTick(); // Schedules another one
					}
				}
				else {
					playbackHandler.scheduleMIDIClockOutTick();
				}
			}
		}
	}
}

namespace {
// About where the whole mix's level used to stop the reverb (approxRMSLevel of 9, a mean of e^9), so a tail on its own
// rings for at least as long as it did. 0.5 s more after it falls below, so a quiet moment in the tail can't cut it
constexpr int32_t kReverbAudibleLevel = 8192;
constexpr uint32_t kReverbAudibleHoldSamples = kSampleRate / 2;

/// Adds source into dest and returns source's peak absolute value
int32_t mixInAndFindPeak(std::span<StereoSample const> source, std::span<StereoSample> dest) {
	int32_t const* __restrict__ in = &source.data()->l;
	int32_t* __restrict__ out = &dest.data()->l;
	size_t numValues = source.size() * 2;
	int32x4_t peak = vdupq_n_s32(0);
	size_t i = 0;
	for (; i + 4 <= numValues; i += 4) {
		int32x4_t wet = vld1q_s32(in + i);
		vst1q_s32(out + i, vaddq_s32(vld1q_s32(out + i), wet));
		peak = vmaxq_s32(peak, vqabsq_s32(wet));
	}
	int32x2_t peakPair = vpmax_s32(vget_low_s32(peak), vget_high_s32(peak));
	int32_t peakValue = vget_lane_s32(vpmax_s32(peakPair, peakPair), 0);
	for (; i < numValues; i++) {
		out[i] = (int32_t)((uint32_t)out[i] + (uint32_t)in[i]);
		peakValue =
		    std::max(peakValue, in[i] == std::numeric_limits<int32_t>::min() ? std::numeric_limits<int32_t>::max()
		                                                                     : std::abs(in[i]));
	}
	return peakValue;
}
} // namespace

void feedReverbBackdoorForGrain(int index, q31_t value) {
	reverbMemory[index] += value;
}
void renderReverb(size_t numSamples) {
	std::span renderingBuffer{renderingMemory.data(), numSamples};
	std::span reverbBuffer{reverbMemory.data(), numSamples};

	if (currentSong && mustUpdateReverbParamsBeforeNextRender) {
		updateReverbParams();
		mustUpdateReverbParamsBeforeNextRender = false;
	}

	// Render the reverb sidechain
	int32_t sidechainOutput = 0;
	if (reverbSidechainVolumeInEffect != 0) {
		if (sideChainHitPending != 0) {
			reverbSidechain.registerHit(sideChainHitPending);
		}

		sidechainOutput = reverbSidechain.render(numSamples, reverbSidechainShapeInEffect);
	}

	int32_t reverbAmplitudeL;
	int32_t reverbAmplitudeR;

	// Run the reverb for 12 seconds after anything last sent to it, and after that for as long as its own output is
	// still audible. (Not the whole mix's level, which includes the dry sound, so would keep a reverb nothing sends to
	// running whenever anything plays.)
	bool reverbOn = ((uint32_t)(audioSampleTimer - timeThereWasLastSomeReverb) < kSampleRate * 12);
	reverbOn |= reverbRunning && ((uint32_t)(audioSampleTimer - timeReverbLastAudible) < kReverbAudibleHoldSamples);

	if (!reverbOn) {
		if (reverbRunning) {
			// Otherwise the tail left in the delay lines plays when it next starts
			reverb.clear();
			reverbRunning = false;
		}
		return;
	}
	if (!reverbRunning) {
		reverbRunning = true;
		timeReverbLastAudible = audioSampleTimer;
	}

	// Patch that to reverb volume
	int32_t positivePatchedValue = multiply_32x32_rshift32(sidechainOutput, reverbSidechainVolumeInEffect) + 0x20000000;
	int32_t reverbOutputVolume = (positivePatchedValue >> 15) * (positivePatchedValue >> 14);

	// Reverb panning
	bool thisDoPanning = (renderInStereo && shouldDoPanning(reverbPan, &reverbAmplitudeL, &reverbAmplitudeR));

	if (thisDoPanning) {
		reverbAmplitudeL = multiply_32x32_rshift32(reverbAmplitudeL, reverbOutputVolume) << 2;
		reverbAmplitudeR = multiply_32x32_rshift32(reverbAmplitudeR, reverbOutputVolume) << 2;
	}
	else {
		reverbAmplitudeL = reverbAmplitudeR = reverbOutputVolume;
	}

	// Render the reverb on its own, then mix it into the main render. The reverbs add their output with plain
	// (wrapping) adds, so this gives exactly what rendering it straight into the main buffer would
	std::span reverbOutput{reverbOutputMemory.data(), numSamples};
	memset(reverbOutput.data(), 0, reverbOutput.size_bytes());
	reverb.setPanLevels(reverbAmplitudeL, reverbAmplitudeR);
	reverb.process(reverbBuffer, reverbOutput);
	if (mixInAndFindPeak(reverbOutput, renderingBuffer) > kReverbAudibleLevel) {
		timeReverbLastAudible = audioSampleTimer;
	}
	logAction("Reverb complete");
}
// Smooth ping-pong with per-slice dwell. tri ∈ [0, 1] sweeps linearly up and down; this pulls it toward integer
// slice positions for the first kPreviewWavetableDwellFraction of each unit segment, then smoothsteps from one
// slice to the next over the remainder. Returns a position in [0, numCycles - 1].
static float shapedPingPongPosition(uint32_t phase, int32_t numCycles) {
	if (numCycles <= 1) {
		return 0.0f;
	}
	uint32_t fullPeriod = 2u * kPreviewWavetableHalfPeriodSamples;
	uint32_t inPeriod = phase % fullPeriod;
	float tri;
	if (inPeriod < kPreviewWavetableHalfPeriodSamples) {
		tri = (float)inPeriod / (float)kPreviewWavetableHalfPeriodSamples;
	}
	else {
		tri = 2.0f - (float)inPeriod / (float)kPreviewWavetableHalfPeriodSamples;
	}
	float continuousPos = tri * (float)(numCycles - 1);
	int32_t segInt = (int32_t)continuousPos; // continuousPos ≥ 0, so truncation == floor
	float seg = (float)segInt;
	float frac = continuousPos - seg;
	float shaped;
	if (frac < kPreviewWavetableDwellFraction) {
		shaped = 0.0f;
	}
	else {
		float t = (frac - kPreviewWavetableDwellFraction) / (1.0f - kPreviewWavetableDwellFraction);
		shaped = t * t * (3.0f - 2.0f * t); // smoothstep
	}
	float pos = seg + shaped;
	if (pos > (float)(numCycles - 1)) {
		pos = (float)(numCycles - 1);
	}
	return pos;
}

void renderSamplePreview(size_t numSamples) { // Previewing sample
	std::span renderingBuffer{renderingMemory.data(), numSamples};
	std::span reverbBuffer{reverbMemory.data(), numSamples};

	if (getCurrentUI() == &sampleBrowser || getCurrentUI() == &gui::context_menu::sample_browser::kit
	    || getCurrentUI() == &gui::context_menu::sample_browser::synth || getCurrentUI() == &slicer) {

		// Drive the wave-index parameter for ping-pong wavetable preview.
		if (previewWavetableActive && sampleForPreview->sources[0].oscType == OscType::WAVETABLE) {
			MultiWaveTableRange* range = nullptr;
			if (sampleForPreview->sources[0].ranges.getNumElements() > 0) {
				range = (MultiWaveTableRange*)sampleForPreview->sources[0].ranges.getElement(0);
			}
			WaveTable* waveTable = (range != nullptr) ? (WaveTable*)range->waveTableHolder.audioFile : nullptr;
			int32_t numCycles = (waveTable != nullptr) ? waveTable->numCycles : 0;
			if (numCycles > 1) {
				float pos;
				if (previewWavetableManualActive) {
					pos = previewWavetableManualPos;
					if (pos < 0.0f) {
						pos = 0.0f;
					}
					if (pos > (float)(numCycles - 1)) {
						pos = (float)(numCycles - 1);
					}
				}
				else {
					pos = shapedPingPongPosition(previewWavetablePhaseSamples, numCycles);
				}
				// Map pos ∈ [0, numCycles-1] to the patched-param value such that Voice's waveIndex
				// (sourceWaveIndexLastTime + 2^30) sweeps the table from cycle 0 to cycle numCycles-1.
				// Derivation: WaveTable::render expects waveIndex ∈ [0, 2^31] to span the cycle range.
				float normalised = pos / (float)(numCycles - 1); // [0, 1]
				int64_t paramValue = (int64_t)(normalised * 2147483647.0f) - 1073741824;
				// setCurrentValueBasicForSetup skips the param LPF and change-notify path; that's deliberate —
				// shapedPingPongPosition is already a continuous curve and our update granularity (one render
				// window, ~3ms) is below audible zipper threshold for this param.
				paramManagerForSamplePreview->getPatchedParamSet()
				    ->params[params::LOCAL_OSC_A_WAVE_INDEX]
				    .setCurrentValueBasicForSetup((int32_t)paramValue);
				// Force paramFinalValues to be re-derived. Without this, the per-window performPatching()
				// would skip this param since nothing in the patcher's "sources changed" mask flips.
				sampleForPreview->recalculatePatchingToParam(params::LOCAL_OSC_A_WAVE_INDEX,
				                                             paramManagerForSamplePreview);
				// Publish for the LED preview renderer.
				previewWavetableHandle = waveTable;
				previewWavetableSlicePos = pos;
			}
			previewWavetablePhaseSamples += (uint32_t)numSamples;
		}

		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* modelStack = setupModelStackWithThreeMainThingsButNoNoteRow(
		    modelStackMemory, currentSong, sampleForPreview, NULL, paramManagerForSamplePreview);

		sampleForPreview->render(modelStack, renderingBuffer, reverbBuffer.data(), sideChainHitPending);
	}
}
void renderSongFX(size_t numSamples) { // LPF and stutter for song (must happen after reverb mixed in, which is why it's
	                                   // happening all the way out here
	std::span renderingBuffer{renderingMemory.data(), numSamples};
	std::span reverbBuffer{reverbMemory.data(), numSamples};

	masterVolumeAdjustmentL = 167763968; // getParamNeutralValue(params::GLOBAL_VOLUME_POST_FX);
	masterVolumeAdjustmentR = 167763968; // getParamNeutralValue(params::GLOBAL_VOLUME_POST_FX);
	// 167763968 is 134217728 made a bit bigger so that default filter resonance doesn't reduce volume overall

	if (currentSong) {
		currentSong->globalEffectable.setupFilterSetConfig(&masterVolumeAdjustmentL, &currentSong->paramManager);
		currentSong->globalEffectable.processFilters(renderingBuffer);
		currentSong->globalEffectable.processSRRAndBitcrushing(
		    renderingBuffer, &masterVolumeAdjustmentL, &currentSong->paramManager, ModControllableAudio::kClipUnit);

		masterVolumeAdjustmentR = masterVolumeAdjustmentL; // This might have changed in the above function calls

		currentSong->globalEffectable.processStutter(renderingBuffer, &currentSong->paramManager);

		// And we do panning for song here too - must be post reverb, and we had to do a volume adjustment below
		// anyway
		int32_t pan = currentSong->paramManager.getUnpatchedValueForRender(params::UNPATCHED_PAN) >> 1;

		if (pan != 0) {
			// Set up panning
			int32_t amplitudeL;
			int32_t amplitudeR;
			bool doPanning = (renderInStereo && shouldDoPanning(pan, &amplitudeL, &amplitudeR));

			if (doPanning) {
				masterVolumeAdjustmentL = multiply_32x32_rshift32(masterVolumeAdjustmentL, amplitudeL) << 2;
				masterVolumeAdjustmentR = multiply_32x32_rshift32(masterVolumeAdjustmentR, amplitudeR) << 2;
			}
		}
		logAction("mastercomp start");

		int32_t songVolume =
		    getFinalParameterValueVolume(
		        134217728, cableToLinearParamShortcut(
		                       currentSong->paramManager.getUnpatchedValueForRender(params::UNPATCHED_VOLUME)))
		    >> 1;
		// there used to be a static subtraction of 2 nepers (natural log based dB), this is the multiplicative
		// equivalent
		currentSong->globalEffectable.compressor.render(renderingBuffer, masterVolumeAdjustmentL >> 1,
		                                                masterVolumeAdjustmentR >> 1, songVolume >> 3);
		masterVolumeAdjustmentL = ONE_Q31;
		masterVolumeAdjustmentR = ONE_Q31;
		logAction("mastercomp end");
	}
}
void setMonitoringMode() { // Monitoring setup
	doMonitoring = false;
	if (isUSBInput(audioRecorder.recordingSource)) {
		// No risk of feedback from the internal mic here, so "conditional" means on. Unless it's already being sent
		// straight to the outputs - then we'd hear it twice
		doMonitoring = (inputMonitoringMode != InputMonitoringMode::OFF && !usb_audio::directMonitoring);
		monitoringAction = MonitoringAction::NONE;
		return;
	}
	if (audioRecorder.recordingSource == AudioInputChannel::STEREO
	    || audioRecorder.recordingSource == AudioInputChannel::LEFT) {
		if (inputMonitoringMode == InputMonitoringMode::SMART) {
			doMonitoring = (lineInPluggedIn || headphonesPluggedIn);
		}
		else {
			doMonitoring = (inputMonitoringMode == InputMonitoringMode::ON);
		}
	}

	monitoringAction = MonitoringAction::NONE;
	if (doMonitoring && audioRecorder.recorder) { // Double-check
		if (lineInPluggedIn) {                    // Line input
			if (audioRecorder.recorder->inputLooksDifferential()) {
				monitoringAction = MonitoringAction::SUBTRACT_RIGHT_CHANNEL;
			}
			else if (audioRecorder.recorder->inputHasNoRightChannel()) {
				monitoringAction = MonitoringAction::REMOVE_RIGHT_CHANNEL;
			}
		}

		else if (micPluggedIn) { // External mic
			if (audioRecorder.recorder->inputHasNoRightChannel()) {
				monitoringAction = MonitoringAction::REMOVE_RIGHT_CHANNEL;
			}
		}

		else { // Internal mic
			monitoringAction = MonitoringAction::REMOVE_RIGHT_CHANNEL;
		}
	}
}
void scheduleMidiGateOutISR(size_t numSamples) {
	CriticalSectionGuard guard;

	// Gates output since the window was finalized (e.g. during rendering) go at the start of the window
	captureWindowOutputs(0);

	// Set the due time for any midi that comes in while this window is being output (e.g. live playing, external
	// sequencer)
	setMIDIDueAtWindowOffset(numSamples);

	// If a gate note-on was processed at the same time as a gate note-off, the note-off will have already
	// been sent, but we need to make sure that the note-on now doesn't happen until a set amount of time
	// after the note-off.
	int32_t gateMinDelayInSamples =
	    ((uint32_t)cvEngine.minGateOffTime * 289014) >> 16; // That's *4.41 (derived from 44100)
	int32_t samplesTilAllowedToSend =
	    cvEngine.mostRecentSwitchOffTimeOfPendingNoteOn + gateMinDelayInSamples - audioSampleTimer;

	uint32_t now = getSystemTicks();

	// Gates are scheduled the same way as MIDI (see setMIDIDueAtWindowOffset()), so the two stay lined up
	for (const WindowOutput& windowOutput : windowOutputs) {
		int32_t samplesTilGate = samplesTilWindowOffsetPlays(windowSamplesBeforeLappingPlayHead, windowOutput.offset);

		// samplesTilMIDI += 10; This gets the start of stuff perfectly lined up. About 10 for MIDI, 12 for gate

		if (windowOutput.gates.needsMinOffTime) {
			samplesTilGate = std::max(samplesTilGate, samplesTilAllowedToSend);
		}

		uint32_t due = windowStartTicks + (((uint32_t)samplesTilGate * kSystemTicksPerSampleQ8) >> 8);
		insertScheduledOutput(ScheduledOutput{.due = due, .gates = windowOutput.gates}, now, guard);
	}
	windowOutputs.clear();

	armMidiGateOutputTimer(now, guard);
}

void routine_task() {
	if (audioRoutineLocked) {
		logAction("AudioDriver::routine locked");
		ignoreForStats();
		return; // Prevents this from being called again from inside any e.g. memory allocation routines that get
		        // called from within this!
	}
	calledFromScheduler = true;
	routine();
	calledFromScheduler = false;
}
void routine() {

	logAction("AudioDriver::routine");

	if (audioRoutineLocked) {
		logAction("AudioDriver::routine locked");
		return; // Prevents this from being called again from inside any e.g. memory allocation routines that get
		        // called from within this!
	}

	audioRoutineLocked = true;

	deluge::mic_velocity::input::service(); // Mic velocity: keep up with the internal mic

	numRoutines = 0;
	if (!stemExport.processStarted || (stemExport.processStarted && !stemExport.renderOffline)) {
		while (doSomeOutputting() && numRoutines < 2) {

#ifndef USE_TASK_MANAGER
			if (numRoutines > 0) {
				deluge::hid::encoders::readEncoders();
				deluge::hid::encoders::interpretEncoders(true);
			}
#endif
			routine_();
			numRoutines += 1;
		}
	}
	else {
		if (!sdRoutineLock) {
			auto timeNow = getSystemTime();
			while (getSystemTime() < timeNow + 32 / 44100.) {
				// Don't render ahead of sample loading. We can't load clusters from in here - audioRoutineLocked
				// makes loadAnyEnqueuedClusters() a no-op - so hand back to the scheduler's cluster loading task.
				// Rendering offline runs much faster than real time, so without this, time-stretch hops keep
				// failing to start on unloaded clusters and synced samples play back unstretched (issue #4912).
				// If the card's gone, nothing will drain the queue, so carry on rather than stall forever.
				if (audioFileManager.hasClusterLoadsPending() && audioFileManager.canLoadClusters()) {
					break;
				}

				size_t numSamples = 32;
				// routine_() resets this every render, but it never runs while we render offline. Without resetting it
				// here, the per-render voice-start limit is used up after the first few voices, so DeferredNoteOns
				// holds every later note for the rest of the export and stems come out silent (issue #5010). Offline,
				// only that limit applies, not the time budget.
				voices_started_this_render = 0;
				voiceStartTimeThisRender = 0;
				tickSongFinalizeWindows(numSamples);
				DeferredNoteOns::sendWhatCanStart();
				sendWindowOutputsNow();

				numSamplesLastTime = numSamples;
				renderAudioForStemExport(numSamples);
				sideChainHitPending = 0;
				audioSampleTimer += numSamples;
				doSomeOutputting();

				// Write out the recorder's completed clusters so they can't be stolen. There's no recorder at all
				// between stems, and one that has hit a card error or been aborted (RAM exhaustion) will never
				// advance firstUnwrittenClusterIndex again, because cardRoutine() early-returns in both cases -
				// so bail on those, and bound the loop regardless rather than trusting that list to be complete.
				SampleRecorder* recorder = audioRecorder.recorder;
				if (recorder != nullptr) {
					// Each call writes at most one cluster, and we don't render (so can't produce new ones) until
					// the drain finishes. The slack covers calls that return without reaching this recorder at all:
					// doRecorderCardRoutines() abandons its traversal whenever a recorder was recently created.
					int32_t callsRemaining =
					    recorder->currentRecordClusterIndex - recorder->firstUnwrittenClusterIndex + 8;

					while (callsRemaining-- > 0) {
						if (recorder->hadCardError || recorder->status >= RecorderStatus::COMPLETE
						    || recorder->firstUnwrittenClusterIndex >= recorder->currentRecordClusterIndex) {
							break;
						}

						doRecorderCardRoutines();

						// doRecorderCardRoutines() can finish and free recorders - don't trust the pointer after it
						if (audioRecorder.recorder != recorder) {
							break;
						}
					}
				}
			}
		}
	}
	// The USB audio streams' work, once per routine rather than per render or window
	usb_audio::afterRender();

	audioRoutineLocked = false;
	routineBeenCalled = true;
}

int32_t getNumSamplesLeftToOutputFromPreviousRender() {
	return ((uint32_t)renderingBufferOutputEnd - (uint32_t)renderingBufferOutputPos) >> 3;
}

// Returns whether we got to the end
bool doSomeOutputting() {

	// Copy to actual output buffer, and apply heaps of gain too, with clipping
	int32_t numSamplesOutputted = 0;
	// Mic velocity's speaker calibration plays a burst of noise over everything
	bool const micVelocityProbe = deluge::mic_velocity::probing();

	std::span<StereoSample> outputBufferForResampling{reinterpret_cast<StereoSample*>(spareRenderingBuffer), 128 * 2};
	StereoSample* __restrict__ renderingBufferOutputPosNow = renderingBufferOutputPos;
	size_t const renderOffset = renderingBufferOutputPosNow - renderingMemory.data(); // For the USB track buses
	int32_t* __restrict__ i2sTXBufferPosNow = (int32_t*)i2sTXBufferPos;

	// Monitored input - normally the codec's, but a USB input if that's what we're sampling
	AudioInputChannel const monitoringSource =
	    isUSBInput(audioRecorder.recordingSource) ? audioRecorder.recordingSource : AudioInputChannel::STEREO;
	int32_t* __restrict__ inputReadPos = getInputReadPos(monitoringSource);
	int32_t const* const inputBufferEnd = getInputBufferEnd(monitoringSource);

	// Audio from a USB host, mixed straight into the outputs if the user wants - each input unless it's already coming
	// through an audio track's monitoring. The sampler only monitors them when this is off (setMonitoringMode()). It's
	// added after toUSB is taken, so it isn't sent back to the host, which would echo it
	uint8_t const usbDirectInputs = (usb_audio::directMonitoring && usb_audio::receivingFromHost())
	                                    ? ((1u << usb_audio::numInputs()) - 1) & ~usbInputsMonitoredByTrack
	                                    : 0;
	bool const doUSBDirectMonitoring = (usbDirectInputs != 0);
	bool const usbDirectInput1 = (usbDirectInputs & 1);
	bool const usbDirectInput2 = (usbDirectInputs & 2);
	// The inputs' rings are in step, so one position does for both
	int32_t const* __restrict__ const usbInput1 = usb_audio::getInputRingStart(0);
	int32_t const* __restrict__ const usbInput2 = usb_audio::getInputRingStart(1);
	uint32_t usbReadSample = getInputReadPos(AudioInputChannel::USB) - usbInput1;
	bool const doSendToUSB = usb_audio::sendingToHost();
	std::array<StereoSample, SSI_TX_BUFFER_NUM_SAMPLES> toUSB;

	// Or the host might want the line input instead of our output. The internal mic only has a left channel
	bool const sendLineInToUSB = (usb_audio::outputSource == usb_audio::OutputSource::LINE_IN);
	bool const lineInIsMono = !lineInPluggedIn && !micPluggedIn;
	int32_t const* __restrict__ lineInReadPos = getInputReadPos(AudioInputChannel::STEREO);
	int32_t const* const lineInEnd = getRxBufferEnd();

	while (renderingBufferOutputPosNow != renderingBufferOutputEnd) {

		// If we've reached the end of the known space in the output buffer...
		if (!(((uint32_t)((uint32_t)i2sTXBufferPosNow - saddr) >> (2 + NUM_MONO_OUTPUT_CHANNELS_MAGNITUDE))
		      & (SSI_TX_BUFFER_NUM_SAMPLES - 1))) {

			// See if there's now some more space.
			saddr = (uint32_t)getTxBufferCurrentPlace();

			// If there wasn't, stop for now
			if (!(((uint32_t)((uint32_t)i2sTXBufferPosNow - saddr) >> (2 + NUM_MONO_OUTPUT_CHANNELS_MAGNITUDE))
			      & (SSI_TX_BUFFER_NUM_SAMPLES - 1))) {
				break;
			}
		}

		// Here we're going to do something equivalent to a multiply_32x32_rshift32(), but add dithering.
		// Because dithering is good, and also because the annoying codec chip freaks out if it sees the same 0s for
		// too long.
		int64_t lAdjustedBig =
		    (int64_t)renderingBufferOutputPosNow->l * (int64_t)masterVolumeAdjustmentL + (int64_t)getNoise();
		int64_t rAdjustedBig =
		    (int64_t)renderingBufferOutputPosNow->r * (int64_t)masterVolumeAdjustmentR + (int64_t)getNoise();

		int32_t lAdjusted = lAdjustedBig >> 32;
		int32_t rAdjusted = rAdjustedBig >> 32;

		if (doMonitoring) {

			if (monitoringAction == MonitoringAction::SUBTRACT_RIGHT_CHANNEL) {
				int32_t value = (inputReadPos[0] >> (AUDIO_OUTPUT_GAIN_DOUBLINGS + 1))
				                - (inputReadPos[1] >> (AUDIO_OUTPUT_GAIN_DOUBLINGS));
				lAdjusted += value;
				rAdjusted += value;
			}

			else {
				lAdjusted += inputReadPos[0] >> (AUDIO_OUTPUT_GAIN_DOUBLINGS);

				if (monitoringAction == MonitoringAction::NONE) {
					rAdjusted += inputReadPos[1] >> (AUDIO_OUTPUT_GAIN_DOUBLINGS);
				}
				else { // Remove right channel
					rAdjusted += inputReadPos[0] >> (AUDIO_OUTPUT_GAIN_DOUBLINGS);
				}
			}

			inputReadPos += NUM_MONO_INPUT_CHANNELS;
			if (inputReadPos >= inputBufferEnd) {
				inputReadPos -= SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS;
			}
		}

		if (doSendToUSB) {
			if (sendLineInToUSB) {
				toUSB[numSamplesOutputted].l = lineInReadPos[0];
				toUSB[numSamplesOutputted].r = lineInReadPos[lineInIsMono ? 0 : 1];
				lineInReadPos += NUM_MONO_INPUT_CHANNELS;
				if (lineInReadPos >= lineInEnd) {
					lineInReadPos -= SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS;
				}
			}
			else {
				toUSB[numSamplesOutputted].l = lshiftAndSaturate<AUDIO_OUTPUT_GAIN_DOUBLINGS>(lAdjusted);
				toUSB[numSamplesOutputted].r = lshiftAndSaturate<AUDIO_OUTPUT_GAIN_DOUBLINGS>(rAdjusted);
			}
		}

		if (doUSBDirectMonitoring) {
			if (usbDirectInput1) {
				lAdjusted = add_saturate(lAdjusted, usbInput1[usbReadSample] >> (AUDIO_OUTPUT_GAIN_DOUBLINGS));
				rAdjusted = add_saturate(rAdjusted, usbInput1[usbReadSample + 1] >> (AUDIO_OUTPUT_GAIN_DOUBLINGS));
			}
			if (usbDirectInput2) {
				lAdjusted = add_saturate(lAdjusted, usbInput2[usbReadSample] >> (AUDIO_OUTPUT_GAIN_DOUBLINGS));
				rAdjusted = add_saturate(rAdjusted, usbInput2[usbReadSample + 1] >> (AUDIO_OUTPUT_GAIN_DOUBLINGS));
			}
			usbReadSample =
			    (usbReadSample + NUM_MONO_INPUT_CHANNELS) & (SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS - 1);
		}

		outputBufferForResampling[numSamplesOutputted].l = lshiftAndSaturate<AUDIO_OUTPUT_GAIN_DOUBLINGS>(lAdjusted);
		outputBufferForResampling[numSamplesOutputted].r = lshiftAndSaturate<AUDIO_OUTPUT_GAIN_DOUBLINGS>(rAdjusted);
		if (micVelocityProbe) [[unlikely]] {
			int32_t const probe = deluge::mic_velocity::probeSample();
			outputBufferForResampling[numSamplesOutputted].l =
			    add_saturate(outputBufferForResampling[numSamplesOutputted].l, probe);
			outputBufferForResampling[numSamplesOutputted].r =
			    add_saturate(outputBufferForResampling[numSamplesOutputted].r, probe);
		}
		if (!stemExport.processStarted || (stemExport.processStarted && !stemExport.renderOffline)) {
			i2sTXBufferPosNow[0] = outputBufferForResampling[numSamplesOutputted].l;
			i2sTXBufferPosNow[1] = outputBufferForResampling[numSamplesOutputted].r;
		}
		// otherwise output 0 or 1 for silence, the DAC doesn't like all zeroes
		else {
			i2sTXBufferPosNow[0] = numSamplesOutputted % 2;
			i2sTXBufferPosNow[1] = numSamplesOutputted % 2;
		}

		i2sTXBufferPosNow += NUM_MONO_OUTPUT_CHANNELS;
		if (i2sTXBufferPosNow == getTxBufferEnd()) {
			i2sTXBufferPosNow = getTxBufferStart();
		}

		numSamplesOutputted++;
		++renderingBufferOutputPosNow;
	}

	renderingBufferOutputPos = renderingBufferOutputPosNow; // Write back from __restrict__ pointer to permanent pointer
	i2sTXBufferPos = (uint32_t)i2sTXBufferPosNow;

	if (numSamplesOutputted) {
		if (deluge::mic_velocity::input::hasConsumer()) {
			// what's about to come out of the speaker for telling it from a pad's thump
			// we'll cancel this out of what we  read  later
			constexpr uint32_t kTxFrameBytes = NUM_MONO_OUTPUT_CHANNELS * sizeof(int32_t);
			uint32_t const txQueuedBytes = (i2sTXBufferPos - (uint32_t)getTxBufferCurrentPlace())
			                               & (SSI_TX_BUFFER_NUM_SAMPLES * kTxFrameBytes - 1);
			deluge::mic_velocity::input::feedOutput(outputBufferForResampling.first(numSamplesOutputted),
			                                        static_cast<int32_t>(txQueuedBytes / kTxFrameBytes));
		}

		if (doSendToUSB) {
			usb_audio::sendToHost(std::span{toUSB}.first(numSamplesOutputted), renderOffset);
		}

		i2sRXBufferPos += (numSamplesOutputted << (NUM_MONO_INPUT_CHANNELS_MAGNITUDE + 2));
		if (i2sRXBufferPos >= (uint32_t)getRxBufferEnd()) {
			i2sRXBufferPos -= (SSI_RX_BUFFER_NUM_SAMPLES << (NUM_MONO_INPUT_CHANNELS_MAGNITUDE + 2));
		}

		// Go through each SampleRecorder, feeding them audio
		for (SampleRecorder* recorder = firstRecorder; recorder != nullptr; recorder = recorder->next) {

			if (recorder->status >= RecorderStatus::FINISHED_CAPTURING_BUT_STILL_WRITING) {
				continue;
			}

			// Recording final output
			if (recorder->mode == AudioInputChannel::OUTPUT) {
				recorder->feedAudio(outputBufferForResampling.first(numSamplesOutputted));
			}

			// Recording from an input source
			else if (recorder->mode < AUDIO_INPUT_CHANNEL_FIRST_INTERNAL_OPTION) {

				// We'll feed a bunch of samples to the SampleRecorder - normally all of what we just advanced, but
				// if the buffer wrapped around, we'll just go to the end of the buffer, and not worry about the
				// extra bit at the start - that'll get done next time.
				uint32_t const readPos = (uint32_t)getInputReadPos(recorder->mode);
				uint32_t stopPos =
				    (readPos < (uint32_t)recorder->sourcePos) ? (uint32_t)getInputBufferEnd(recorder->mode) : readPos;

				size_t numSamplesFeedingNow =
				    (stopPos - (uint32_t)recorder->sourcePos) >> (2 + NUM_MONO_INPUT_CHANNELS_MAGNITUDE);

				// We also enforce a firm limit on how much to feed, to keep things sane. Any remaining will get
				// done next time.
				numSamplesFeedingNow = std::min(numSamplesFeedingNow, 256u);

				// this is extremely janky, but essentially because feedAudio only works on an interleaved stream of
				// stereo samples, we can offset it one sample to get it to operate on the right channel
				std::span streamToRecord =
				    (recorder->mode == AudioInputChannel::RIGHT)
				        ? std::span{reinterpret_cast<StereoSample*>(recorder->sourcePos + 1), numSamplesFeedingNow}
				        : std::span{reinterpret_cast<StereoSample*>(recorder->sourcePos), numSamplesFeedingNow};

				recorder->feedAudio(streamToRecord);

				recorder->sourcePos += numSamplesFeedingNow << NUM_MONO_INPUT_CHANNELS_MAGNITUDE;
				if (recorder->sourcePos >= getInputBufferEnd(recorder->mode)) {
					recorder->sourcePos -= SSI_RX_BUFFER_NUM_SAMPLES << NUM_MONO_INPUT_CHANNELS_MAGNITUDE;
				}
			}
		}
	}

	return (renderingBufferOutputPos == renderingBufferOutputEnd);
}

void logAudioAction(char const* string, const char* file, int line) {
#if DO_AUDIO_LOG
	if (numAudioLogItems >= AUDIO_LOG_SIZE)
		return;
	audioLogTimes[numAudioLogItems] = *TCNT[TIMER_SYSTEM_FAST];
	strcpy(audioLogStrings[numAudioLogItems], string);
	audioLogFiles[numAudioLogItems] = file;
	audioLogLines[numAudioLogItems] = line;
	numAudioLogItems++;
#endif
}

void dumpAudioLog() {
#if DO_AUDIO_LOG
	uint16_t currentTime = *TCNT[TIMER_SYSTEM_FAST];
	uint16_t timePassedA = (uint16_t)currentTime - lastRoutineTime;
	uint32_t timePassedUSA = fastTimerCountToUS(timePassedA);
	if (timePassedUSA > (2500)) {

		D_PRINTLN("Audio log dump");
		for (int32_t i = 0; i < numAudioLogItems; i++) {
			uint16_t timePassed = (uint16_t)audioLogTimes[i] - lastRoutineTime;
			uint32_t timePassedUS = fastTimerCountToUS(timePassed);
			logDebug(kDebugPrintModeNewlined, audioLogFiles[i], audioLogLines[i], 256, "\t %d us:  %s", timePassedUS,
			         audioLogStrings[i]);
		}

		D_PRINTLN("%d: end", timePassedUSA);
	}
	lastRoutineTime = *TCNT[TIMER_SYSTEM_FAST];
	numAudioLogItems = 0;
#endif
}

void updateReverbParams() {

	// If reverb sidechain on "auto" settings...
	if (reverbSidechainVolume < 0) {

		// Just leave everything as is if parts deleted cos loading new song
		if (loadSongUI.isLoadingSong() && loadSongUI.deletedPartsOfOldSong) {
			return;
		}

		Sound* soundWithMostReverb = nullptr;
		ParamManager* paramManagerWithMostReverb = nullptr;
		GlobalEffectableForClip* globalEffectableWithMostReverb = nullptr;

		// Set the initial "highest amount found" to that of the song itself, which can't be affected by sidechain.
		// If nothing found with more reverb, then we don't want the reverb affected by sidechain
		int32_t highestReverbAmountFound =
		    currentSong->paramManager.getUnpatchedValueForRender(params::UNPATCHED_REVERB_SEND_AMOUNT);

		for (Output* thisOutput = currentSong->firstOutput; thisOutput; thisOutput = thisOutput->next) {
			thisOutput->getThingWithMostReverb(&soundWithMostReverb, &paramManagerWithMostReverb,
			                                   &globalEffectableWithMostReverb, &highestReverbAmountFound);
		}

		ModControllableAudio* modControllable;

		if (soundWithMostReverb) {
			modControllable = soundWithMostReverb;

			ParamDescriptor paramDescriptor;
			paramDescriptor.setToHaveParamOnly(params::GLOBAL_VOLUME_POST_REVERB_SEND);

			PatchCableSet* patchCableSet = paramManagerWithMostReverb->getPatchCableSet();

			int32_t whichCable = patchCableSet->getPatchCableIndex(PatchSource::SIDECHAIN, paramDescriptor);
			if (whichCable != 255) {
				reverbSidechainVolumeInEffect =
				    patchCableSet->getModifiedPatchCableAmount(whichCable, params::GLOBAL_VOLUME_POST_REVERB_SEND);
			}
			else {
				reverbSidechainVolumeInEffect = 0;
			}
			goto sidechainFound;
		}
		else if (globalEffectableWithMostReverb) {
			modControllable = globalEffectableWithMostReverb;

			reverbSidechainVolumeInEffect =
			    globalEffectableWithMostReverb->getSidechainVolumeAmountAsPatchCableDepth(paramManagerWithMostReverb);

sidechainFound:
			reverbSidechainShapeInEffect =
			    paramManagerWithMostReverb->getUnpatchedValueForRender(params::UNPATCHED_SIDECHAIN_SHAPE);
			reverbSidechain.attack = modControllable->sidechain.attack;
			reverbSidechain.release = modControllable->sidechain.release;
			reverbSidechain.syncLevel = modControllable->sidechain.syncLevel;
			return;
		}

		// Or if no thing has more reverb than the Song itself...
		else {
			reverbSidechainVolumeInEffect = 0;
			return;
		}
	}

	// Otherwise, use manually set params for reverb sidechain
	reverbSidechainVolumeInEffect = reverbSidechainVolume;
	reverbSidechainShapeInEffect = reverbSidechainShape;
}

void registerSideChainHit(int32_t strength) {
	sideChainHitPending = combineHitStrengths(strength, sideChainHitPending);
}

PreviewVolume PreviewVolume::neutral() {
	// The depth is in the old maths, as setupAsSample() gives it: convert it the same way for a unipolar default
	Polarity polarity = PatchCable::getDefaultPolarity(PatchSource::VELOCITY);
	int32_t depth = getParamFromUserValue(params::PATCH_CABLE, kSampleDrumVelocityCableUserValue);
	if (polarity == Polarity::UNIPOLAR) {
		depth = deluge::modulation::unipolar::legacyLinearAmount(depth, 0, paramRanges[params::LOCAL_VOLUME]);
	}
	return {
	    .volumePostFX = getParamFromUserValue(params::GLOBAL_VOLUME_POST_FX, kDefaultSoundVolumeUserValue),
	    .localVolume = 0,
	    .velocityCableDepth = depth,
	    .velocityCablePolarity = polarity,
	};
}

// Configure paramManagerForSamplePreview's envelope and oscillator state for either sample or wavetable preview.
// Switching adjusts oscType, repeatMode, envelope sustain/release, and resets the wave-index parameter so the
// ping-pong driver in renderSamplePreview() starts at slice 0.
static void configurePreviewSoundForMode(bool asWavetable) {
	PatchedParamSet* patchedParams = paramManagerForSamplePreview->getPatchedParamSet();

	if (asWavetable) {
		if (sampleForPreview->sources[0].oscType != OscType::WAVETABLE) {
			sampleForPreview->sources[0].setOscType(OscType::WAVETABLE);
		}
		sampleForPreview->sources[0].repeatMode = SampleRepeatMode::LOOP;
		// Long sustain so the voice keeps playing across the ping-pong sweep.
		patchedParams->params[params::LOCAL_ENV_0_SUSTAIN].setCurrentValueBasicForSetup(2147483647);
		patchedParams->params[params::LOCAL_ENV_0_RELEASE].setCurrentValueBasicForSetup(
		    getParamFromUserValue(params::LOCAL_ENV_0_RELEASE, 30));
		// Centre the wave-index param; renderSamplePreview() will overwrite this each block while ping-pong is active.
		patchedParams->params[params::LOCAL_OSC_A_WAVE_INDEX].setCurrentValueBasicForSetup(0);
	}
	else {
		if (sampleForPreview->sources[0].oscType != OscType::SAMPLE) {
			sampleForPreview->sources[0].setOscType(OscType::SAMPLE);
		}
		// Restore the sample-preview envelope defaults from setupAsSample().
		patchedParams->params[params::LOCAL_ENV_0_SUSTAIN].setCurrentValueBasicForSetup(
		    getParamFromUserValue(params::LOCAL_ENV_0_SUSTAIN, 50));
		patchedParams->params[params::LOCAL_ENV_0_RELEASE].setCurrentValueBasicForSetup(
		    getParamFromUserValue(params::LOCAL_ENV_0_RELEASE, 0));
		// Restore default pitch — the wavetable path may have shifted it down.
		sampleForPreview->sources[0].transpose = 0;
		sampleForPreview->sources[0].setCents(0);
	}
}

// Pitch the wavetable preview so one stored cycle plays in exactly cycleSize output samples (i.e. the file would
// sound the same as if it were played as raw PCM at the engine's native sample rate). At kNoteForDrum (60) the
// wavetable would otherwise render at C4 = 261.63 Hz regardless of cycle length, which is many octaves above
// the file's "intended" pitch.
static void applyWavetablePitchForNativeRate(WaveTable* waveTable) {
	if (waveTable == nullptr || waveTable->bands.getNumElements() == 0) {
		return;
	}
	auto* band = (WaveTableBand*)waveTable->bands.getElementAddress(0);
	int32_t cycleSize = band->cycleSizeNoDuplicates;
	if (cycleSize <= 0) {
		return;
	}
	// freq at note 60 = 440 * 2^((60 - 69) / 12) ≈ 261.6256 Hz. Target freq = kSampleRate / cycleSize.
	constexpr float kFreqAtNoteForDrum = 261.6255653005986f;
	float totalCents = 1200.0f * std::log2((float)kSampleRate / ((float)cycleSize * kFreqAtNoteForDrum));
	int32_t totalCentsRounded = (int32_t)std::lround(totalCents);
	int32_t transpose =
	    totalCentsRounded / 100; // truncates toward zero, which is what we want for cents in (-100, 100)
	int32_t cents = totalCentsRounded - transpose * 100;
	sampleForPreview->sources[0].transpose = (int16_t)transpose;
	sampleForPreview->sources[0].setCents(cents);
}

// Build a preview-only WaveTable: single-band, no FFT mipmap, NOT inserted into audioFiles. Reuses any cached
// Sample (so re-previewing the same file is cheap). Caller owns lifetime — stopAnyPreviewing destroys it.
static WaveTable* loadPreviewWavetable(String* path, FilePointer* filePointer, Error* errorOut) {
	*errorOut = Error::NONE;
	auto* sample = (Sample*)audioFileManager.getAudioFileFromFilename(*path, true, errorOut, filePointer,
	                                                                  AudioFileType::SAMPLE, false);
	if (*errorOut != Error::NONE) {
		return nullptr;
	}
	if (sample == nullptr) {
		*errorOut = Error::FILE_UNREADABLE;
		return nullptr;
	}
	if (sample->numChannels != 1) {
		*errorOut = Error::FILE_NOT_LOADABLE_AS_WAVETABLE_BECAUSE_STEREO;
		return nullptr;
	}
	void* mem = GeneralMemoryAllocator::get().allocStealable<WaveTable>();
	if (!mem) {
		*errorOut = Error::INSUFFICIENT_RAM;
		return nullptr;
	}
	auto* wt = new (mem) WaveTable;
	wt->addReason(); // Keep alive while setup() runs and against mid-setup steal.
	Error err = wt->setup(sample, 0, 0, 0, 0, RawDataFormat::NATIVE, nullptr, /*fastPreview=*/true);
	if (err != Error::NONE) {
		wt->~WaveTable();
		delugeDealloc(mem);
		*errorOut = err;
		return nullptr;
	}
	wt->filePath.set(path);
	wt->finalizeAfterLoad(sample->audioDataLengthBytes); // mirrors AudioFileManager's normal load path
	wt->removeReason("E_PV1");                           // back to 0; holder will addReason on setAudioFile.
	// Deliberately NOT inserted into audioFileManager.audioFiles — preview-only wavetables don't pollute
	// the song-wide cache, and stopAnyPreviewing eagerly destroys them when the holder releases its reason.
	return wt;
}

void previewSample(String* path, FilePointer* filePointer, bool shouldActuallySound, PreviewVolume const& volume,
                   bool asWavetable) {
	stopAnyPreviewing();

	configurePreviewSoundForMode(asWavetable);

	Error error = Error::NONE;
	if (asWavetable) {
		MultiWaveTableRange* range = (MultiWaveTableRange*)sampleForPreview->sources[0].getOrCreateFirstRange();
		if (!range) {
			return;
		}
		AudioFileHolder* holder = &range->waveTableHolder;
		holder->filePath.set(path);
		WaveTable* wt = loadPreviewWavetable(path, filePointer, &error);
		if (wt != nullptr) {
			holder->setAudioFile(wt); // addReason for the holder.
		}
		else if (error == Error::FILE_NOT_LOADABLE_AS_WAVETABLE
		         || error == Error::FILE_NOT_LOADABLE_AS_WAVETABLE_BECAUSE_STEREO) {
			// Fall back to sample preview — file isn't wavetable-shaped.
			configurePreviewSoundForMode(false);
			MultisampleRange* sampleRange = (MultisampleRange*)sampleForPreview->sources[0].getOrCreateFirstRange();
			if (!sampleRange) {
				return;
			}
			sampleRange->sampleHolder.filePath.set(path);
			error = sampleRange->sampleHolder.loadFile(false, true, true, CLUSTER_LOAD_IMMEDIATELY, filePointer);
			asWavetable = false;
		}
	}
	else {
		MultisampleRange* range = (MultisampleRange*)sampleForPreview->sources[0].getOrCreateFirstRange();
		if (!range) {
			return;
		}
		range->sampleHolder.filePath.set(path);
		error = range->sampleHolder.loadFile(false, true, true, CLUSTER_LOAD_IMMEDIATELY, filePointer);
	}

	if (error != Error::NONE) {
		display->displayError(error); // Rare, shouldn't cause later problems.
	}

	previewWavetableActive = asWavetable && error == Error::NONE;
	previewWavetablePhaseSamples = 0;

	if (previewWavetableActive) {
		auto* range = (MultiWaveTableRange*)sampleForPreview->sources[0].ranges.getElement(0);
		auto* wt = (WaveTable*)range->waveTableHolder.audioFile;
		applyWavetablePitchForNativeRate(wt);
		// Publish the handle synchronously. renderSamplePreview() also writes this on each audio tick, but the UI
		// thread queries getPreviewWavetableState() the moment previewSample() returns — if we wait for the audio
		// thread to publish, that race leaves previewWavetableHandle == nullptr just long enough for the caller's
		// "is this a wavetable preview?" check to read false (skipping the SHORTCUT_BLINK unset + scroll setup).
		previewWavetableHandle = wt;
		previewWavetableSlicePos = 0.0f;
	}

	if (shouldActuallySound) {
		// Adopt the volume of the instrument / kit-row the sample will be loaded into, so the preview sounds the same
		// before and after selecting it (issue #1591). The caller has folded in the song and kit output
		// stages the preview skips; master FX are applied downstream in renderSongFX().
		PatchedParamSet* previewParams = paramManagerForSamplePreview->getPatchedParamSet();
		previewParams->params[params::GLOBAL_VOLUME_POST_FX].setCurrentValueBasicForSetup(volume.volumePostFX);
		previewParams->params[params::LOCAL_VOLUME].setCurrentValueBasicForSetup(volume.localVolume);

		// setupAsSample() gives the preview drum exactly one patch cable: VELOCITY -> LOCAL_VOLUME.
		PatchCable& velocityCable = paramManagerForSamplePreview->getPatchCableSet()->patchCables[0];
		velocityCable.param.setCurrentValueBasicForSetup(volume.velocityCableDepth);
		velocityCable.polarity = volume.velocityCablePolarity;

		// GLOBAL_VOLUME_POST_FX is a Sound-level param with no patch cables on the preview drum, so its final value
		// won't update on its own - recompute it before we note-on. LOCAL_VOLUME is per-voice and is picked up when
		// the new voice is patched during noteOn().
		sampleForPreview->recalculatePatchingToParam(params::GLOBAL_VOLUME_POST_FX, paramManagerForSamplePreview);

		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* modelStack = setupModelStackWithThreeMainThingsButNoNoteRow(
		    modelStackMemory, currentSong, sampleForPreview, NULL, paramManagerForSamplePreview);
		sampleForPreview->Sound::noteOn(modelStack, &sampleForPreview->arpeggiator, kNoteForDrum, zeroMPEValues);
		bypassCulling = true; // Needed - Dec 2021. I think it's during SampleBrowser::selectEncoderAction() that we
		                      // may have gone a while without an audio routine call.
	}
}

void stopAnyPreviewing() {
	sampleForPreview->killAllVoices();
	AudioFile* prevFile = nullptr;
	if (sampleForPreview->sources[0].ranges.getNumElements()) {
		MultiRange* range = (MultiRange*)sampleForPreview->sources[0].ranges.getElement(0);
		prevFile = range->getAudioFileHolder()->audioFile;
		range->getAudioFileHolder()->setAudioFile(nullptr);
	}
	// Preview WaveTables are allocated outside the audioFileManager.audioFiles cache; once the holder
	// drops its reason no other reference exists, so they'd otherwise linger in stealable memory and fragment
	// it after dozens of files browsed. Destroy + free now. Samples stay in the sample cache (snappy
	// back-scroll, sample data is small and cluster-reclaimable under pressure).
	if (prevFile != nullptr && prevFile->type == AudioFileType::WAVETABLE && prevFile->numReasonsToBeLoaded <= 0
	    && audioFileManager.audioFiles.searchForExactObject(prevFile) < 0) {
		prevFile->~AudioFile();
		delugeDealloc(prevFile);
	}
	previewWavetableActive = false;
	previewWavetablePhaseSamples = 0;
	previewWavetableHandle = nullptr;
	previewWavetableSlicePos = 0.0f;
	previewWavetableManualActive = false;
	previewWavetableManualPos = 0.0f;
	// Reset any pitch offset applied by applyWavetablePitchForNativeRate so the next sample preview is not detuned.
	sampleForPreview->sources[0].transpose = 0;
	sampleForPreview->sources[0].setCents(0);
}

void setPreviewWavetableManualSlicePos(float pos) {
	previewWavetableManualActive = true;
	previewWavetableManualPos = pos;
	// Mirror into the public slicePos so the LED graphicsRoutine renders the chosen slice immediately on the next
	// graphics tick, without having to wait a full audio render to sync.
	previewWavetableSlicePos = pos;
}

float getPreviewWavetableManualSlicePos() {
	return previewWavetableManualPos;
}

bool getPreviewWavetableManualActive() {
	return previewWavetableManualActive;
}

WaveTable* getPreviewWavetableState(float* slicePos) {
	if (!previewWavetableActive) {
		return nullptr;
	}
	if (slicePos != nullptr) {
		*slicePos = previewWavetableSlicePos;
	}
	return previewWavetableHandle;
}

void getReverbParamsFromSong(Song* song) {
	reverb.setModel(song->model);
	reverb.setRoomSize(song->reverbRoomSize);
	reverb.setHPF(song->reverbHPF);
	reverb.setLPF(song->reverbLPF);
	reverb.setDamping(song->reverbDamp);
	reverb.setWidth(song->reverbWidth);
	reverbPan = song->reverbPan;
	reverbSidechainVolume = song->reverbSidechainVolume;
	reverbSidechainShape = song->reverbSidechainShape;
	reverbSidechain.attack = song->reverbSidechainAttack;
	reverbSidechain.release = song->reverbSidechainRelease;
	reverbSidechain.syncLevel = song->reverbSidechainSync;
}

bool wouldRefuseVoiceStart() {
	if (voices_started_this_render >= kMaxVoiceStartsPerRender) {
		return true;
	}
	// Rendering offline has no deadline (issue #5010)
	if (stemExport.renderingOffline()) {
		return false;
	}
	// At least one per render, so waiting notes always get going
	if (budgetingRender && voices_started_this_render == 0) {
		return false;
	}
	return marginAfterAnotherVoiceStart() <= kCullMargin;
}

void voiceStarted(uint32_t ticksTaken) {
	float taken = ticksToSamples(ticksTaken);
	voices_started_this_render += 1;
	voiceStartTimeThisRender += taken;
	constexpr float kDecay = 15.f / 16.f;
	voiceStartCost = voiceStartCost * kDecay + taken * (1.f - kDecay);
}

VoiceSample* solicitVoiceSample() {
	try {
		return VoiceSamplePool::get().acquire().release();
	} catch (deluge::exception e) {
		return nullptr;
	}
}

void voiceSampleUnassigned(VoiceSample* voiceSample) {
	VoiceSamplePool::recycle(voiceSample);
}

TimeStretcher* solicitTimeStretcher() {
	try {
		return TimeStretcherPool::get().acquire().release();
	} catch (deluge::exception e) {
		return nullptr;
	}
}

// There are no destructors. You gotta clean it up before you call this
void timeStretcherUnassigned(TimeStretcher* timeStretcher) {
	TimeStretcherPool::recycle(timeStretcher);
}

SampleLowLevelReader* solicitLoopCrossfadeReader() {
	try {
		return LoopCrossfadeReaderPool::get().acquire().release();
	} catch (deluge::exception e) {
		return nullptr;
	}
}

// Destructs it, which unassigns its Clusters
void loopCrossfadeReaderUnassigned(SampleLowLevelReader* reader) {
	LoopCrossfadeReaderPool::recycle(reader);
}

// TODO: delete unused ones
LiveInputBuffer* getOrCreateLiveInputBuffer(OscType inputType, bool mayCreate) {
	const auto idx = util::to_underlying(inputType) - util::to_underlying(OscType::INPUT_L);
	if (!liveInputBuffers[idx]) {
		if (!mayCreate) {
			return nullptr;
		}

		int32_t size = sizeof(LiveInputBuffer);
		if (inputType == OscType::INPUT_STEREO) {
			size += kInputRawBufferSize * sizeof(int32_t);
		}

		void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(size);
		if (!memory) {
			return nullptr;
		}

		liveInputBuffers[idx] = new (memory) LiveInputBuffer();
	}

	return liveInputBuffers[idx];
}

bool createdNewRecorder;

void doRecorderCardRoutines() {

	SampleRecorder** prevPointer = &firstRecorder;
	int32_t count = 0;
	while (true) {
		count++;

		SampleRecorder* recorder = *prevPointer;
		if (!recorder) {
			break;
		}

		Error error = recorder->cardRoutine();
		if (error != Error::NONE) {
			display->displayError(error);
		}

		// If, while in the card routine, a new Recorder was added, then our linked list traversal state thing will
		// be out of wack, so let's just get out and come back later
		if (createdNewRecorder) {
			break;
		}

		// If complete, discard it
		if (recorder->status == RecorderStatus::AWAITING_DELETION) {
			D_PRINTLN("deleting recorder");
			*prevPointer = recorder->next;
			recorder->~SampleRecorder();
			delugeDealloc(recorder);
		}

		// Otherwise, move on
		else {
			prevPointer = &recorder->next;
		}
	}

	if (ALPHA_OR_BETA_VERSION && ENABLE_CLIP_CUTTING_DIAGNOSTICS && count >= 10 && !display->hasPopup()) {
		display->displayPopup("MORE");
	}
}

void slowRoutine() {
	if (sdRoutineLock) {
		// can happen if the SD routine is yielding
		return;
	}
	// The RX buffer is much bigger than the TX, and we get our timing from the TX buffer's sending.
	// However, if there's an audio glitch, and also at start-up, it's possible we might have missed an entire cycle
	// of the TX buffer. That would cause the RX buffer's latency to increase. So here, we check for that and
	// correct it. The correct latency for the RX buffer is between (SSI_TX_BUFFER_NUM_SAMPLES) and (2 *
	// SSI_TX_BUFFER_NUM_SAMPLES).

	uint32_t rxBufferWriteAddr = (uint32_t)getRxBufferCurrentPlace();
	uint32_t latencyWithinAppropriateWindow =
	    (((rxBufferWriteAddr - (uint32_t)i2sRXBufferPos) >> (2 + NUM_MONO_INPUT_CHANNELS_MAGNITUDE))
	     - SSI_TX_BUFFER_NUM_SAMPLES)
	    & (SSI_RX_BUFFER_NUM_SAMPLES - 1);

	while (latencyWithinAppropriateWindow >= SSI_TX_BUFFER_NUM_SAMPLES) {
		i2sRXBufferPos += (SSI_TX_BUFFER_NUM_SAMPLES << (2 + NUM_MONO_INPUT_CHANNELS_MAGNITUDE));
		if (i2sRXBufferPos >= (uint32_t)getRxBufferEnd()) {
			i2sRXBufferPos -= (SSI_RX_BUFFER_NUM_SAMPLES << (2 + NUM_MONO_INPUT_CHANNELS_MAGNITUDE));
		}
		latencyWithinAppropriateWindow =
		    (((rxBufferWriteAddr - (uint32_t)i2sRXBufferPos) >> (2 + NUM_MONO_INPUT_CHANNELS_MAGNITUDE))
		     - SSI_TX_BUFFER_NUM_SAMPLES)
		    & (SSI_RX_BUFFER_NUM_SAMPLES - 1);
	}

	// Discard any LiveInputBuffers which aren't in use
	for (int32_t i = 0; i < 3; i++) {
		if (liveInputBuffers[i]) {
			if (liveInputBuffers[i]->upToTime != audioSampleTimer) {
				liveInputBuffers[i]->~LiveInputBuffer();
				delugeDealloc(liveInputBuffers[i]);
				liveInputBuffers[i] = nullptr;
			}
		}
	}

	createdNewRecorder = false;

	// Go through all SampleRecorders, getting them to write etc
	doRecorderCardRoutines();
}

// will need to take in the config argument
SampleRecorder* getNewRecorder(int32_t numChannels, AudioRecordingFolder folderID, AudioInputChannel mode,
                               bool keepFirstReasons, bool writeLoopPoints, int32_t buttonPressLatency,
                               bool shouldNormalize, Output* outputRecordingFrom, RecorderConfig config) {
	Error error;

	void* recorderMemory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(SampleRecorder));
	if (!recorderMemory) {
		return nullptr;
	}

	SampleRecorder* newRecorder = new (recorderMemory) SampleRecorder();
	error = newRecorder->setup(numChannels, mode, keepFirstReasons, writeLoopPoints, folderID, buttonPressLatency,
	                           outputRecordingFrom, config);
	if (error != Error::NONE) {
errorAfterAllocation:
		newRecorder->~SampleRecorder();
		delugeDealloc(recorderMemory);
		return nullptr;
	}

	if (mode == AudioInputChannel::SPECIFIC_OUTPUT) {
		if (!outputRecordingFrom) {
			D_PRINTLN("Specific output recorder with no output provided");
			goto errorAfterAllocation;
		}
		bool success = outputRecordingFrom->addRecorder(newRecorder);
		if (!success) {
			D_PRINTLN("Tried to attach to an occupied output");
			goto errorAfterAllocation;
		}
	}

	newRecorder->next = firstRecorder;
	firstRecorder = newRecorder;

	createdNewRecorder = true;

	if (mode >= AUDIO_INPUT_CHANNEL_FIRST_INTERNAL_OPTION) {
		renderInStereo = true; // Quickly set it to true. It'll keep getting reset to true now every time
		                       // inputRoutine() is called
	}

	return newRecorder;
}

// PLEASE don't call this if there's any chance you might be in the SD card routine...
// ...because the recorder may be suspended part-way through its own cardRoutine(), and freeing it there leaves that
// cardRoutine() operating on freed memory before handing it back to doRecorderCardRoutines() to be freed a second
// time. That's a double free, and it surfaces as M123 from the allocator, a long way from here - so rather than
// leaving the rule as a comment for each caller to honour, enforce it.
void discardRecorder(SampleRecorder* recorder) {
	if (sdRoutineLock || currentlyAccessingCard) {
		FREEZE_WITH_ERROR("E251");
		// Freeing it now would be the double free described above. Instead leave it in the list and let
		// doRecorderCardRoutines() free it once its suspended cardRoutine() has returned.
		recorder->status = RecorderStatus::AWAITING_DELETION;
		return;
	}

	int32_t count = 0;
	SampleRecorder** prevPointer = &firstRecorder;
	while (*prevPointer) {

		count++;
		if (*prevPointer == recorder) {
			*prevPointer = recorder->next;
			break;
		}

		prevPointer = &(*prevPointer)->next;
	}

	recorder->~SampleRecorder();
	delugeDealloc(recorder);
}

bool isAnyInternalRecordingHappening() {
	for (SampleRecorder* recorder = firstRecorder; recorder; recorder = recorder->next) {
		if (recorder->mode >= AUDIO_INPUT_CHANNEL_FIRST_INTERNAL_OPTION) {
			return true;
		}
	}

	return false;
}

} // namespace AudioEngine
