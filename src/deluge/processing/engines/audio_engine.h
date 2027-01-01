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

#include "definitions_cxx.hpp"
#include "effects/state.h"
#include "memory/fast_allocator.h"
#include "memory/object_pool.h"
#include "model/output.h"
#include "model/sample/sample_recorder.h"
#include "plugin/clap/ext/budget.h"
#include "plugin/types/sync.h"
#include "processing/engines/input_monitor.h"
#include "processing/engines/recorder_lists.h"
#include "processing/engines/sample_clock.h"
#include "processing/engines/voice_budget.h"
#include "runtime/app_loop.h"
#include "util/audio_owned_list.h"
#include "util/containers.h"
import std.compat;
#include <clap/plugin.h>
import deluge.dsp.core;
import deluge.dsp.fixed.sample_read;
import deluge.dsp.fixed.timestretch;
import deluge.dsp.fp.dynamics;
import deluge.synth.voice;

class Song;
using StereoSample = deluge::dsp::StereoSample;
class Instrument;
class Sound;
class ParamManagerForTimeline;
class SampleRecorder;
class Sample;
struct SoundVoice;
class VoiceSample;
class VoiceVector;
class Metronome;
namespace deluge::instruments::classic {
enum class Polarity : uint8_t;
}
struct CriticalSectionGuard;
class ModelStackWithSoundFlags;
class Drum;
class SoundDrum;
class Clip;

namespace deluge::effects {
class Sidechain;
class Reverb;
enum class ReverbModel : uint8_t;
} // namespace deluge::effects
namespace deluge::project {
struct ReverbSettings;
} // namespace deluge::project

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

namespace AudioEngine {
using VoicePool = deluge::memory::ObjectPool<SoundVoice, deluge::memory::fast_allocator>;
using VoiceSamplePool = deluge::memory::ObjectPool<VoiceSample, deluge::memory::fast_allocator>;
using SampleStretcherPool =
    deluge::memory::ObjectPool<deluge::dsp::fixed::timestretch::SampleStretcher, deluge::memory::fast_allocator>;
uint32_t routine();
bool routine_task();
void runRoutine();
/// @brief The render's sequencer step for one window: action every timer and swung tick due at the window's start, and
///        shorten @p numSamples so the window ends at the next one. Runs on the audio tier, from the render.
/// @param numSamples The window's length in samples; shortened in place to end at the next tick.
void tickSongFinalizeWindows(size_t& numSamples);

/// @brief [interaction] Holds off the audio tick for its scope: while any hold is alive, `routine_task()` and
///        `routine()` return at once without rendering.
///
/// For an edit the tick must not interleave with, and for test fixtures that must not have a render land between a
/// write and its check. Holds nest; ticks resume when the outermost one ends. The constructor waits out a render
/// block already in flight (an empty AudioExcludedSection). On the device that is the whole guarantee: the audio tier
/// preempts and runs to completion, so no tick starts under the hold. On host the tick runs on another thread, and one
/// that passed its check before the hold began can still render a block after the drain; only the snapshot boundary
/// (M4) closes that. On the device every tick a hold spans is a tick of silence, so hold for as short a span as the
/// edit allows.
class AudioTickHold {
public:
	AudioTickHold();
	~AudioTickHold();
	AudioTickHold(const AudioTickHold&) = delete;
	AudioTickHold& operator=(const AudioTickHold&) = delete;
	AudioTickHold(AudioTickHold&&) = delete;
	AudioTickHold& operator=(AudioTickHold&&) = delete;
};

/// @brief [task] [audio] Whether an AudioTickHold is alive anywhere.
/// @return True while the hold depth is non-zero.
bool audioTicksHeld() noexcept;

/// @brief [task] [audio] Whether the audio routine is running or held: the caller is on the audio context, or a tick
///        hold is alive. Work that must not run inside the routine, such as a flash write, defers while this is true.
/// @return `deluge_in_audio_context() || audioTicksHeld()`.
bool audioBusy() noexcept;

#ifdef DELUGE_HOST
/// @brief [interaction] Host-only test seam: run @p hook once, the next time `routine()` gets past its re-entry and
///        hold checks; nullptr clears it. A throwing hook stands in for a throw out of the routine.
void setRoutineInjection(void (*hook)());
#endif

void init();
/// The volume context for a sample preview: the params the preview drum should adopt so that it sounds like the
/// instrument or kit-row the sample will be loaded into (issue #1591). Values are already fully resolved - the song and
/// kit output stages have been folded in by the caller.
struct PreviewVolume {
	int32_t volumePostFX;       ///< the instrument's kVolumePostFX
	int32_t localVolume;        ///< the instrument's kVolume
	int32_t velocityCableDepth; ///< depth of the VELOCITY -> LOCAL_VOLUME patch cable
	deluge::instruments::classic::Polarity
	    velocityCablePolarity; ///< polarity of the VELOCITY -> LOCAL_VOLUME patch cable

	/// The defaults the preview drum is built with: the instrument table's (Sound::initParams()) and
	/// Sound::setupAsSample()'s.
	static PreviewVolume neutral();
};

/// @brief Sound the preview drum, with whatever sample its first range holds, at @p volume.
///
/// The note-on half of a preview: the sample browser loads the sample through its own tick, then calls this.
void soundPreview(PreviewVolume const& volume);
void stopAnyPreviewing();

void songSwapAboutToHappen();
void killAllVoices(bool deletingSong = false);

VoiceSample* solicitVoiceSample();
void voiceSampleUnassigned(VoiceSample* voiceSample);

/// @brief A stretcher from the pool, or null when none is free.
deluge::dsp::fixed::timestretch::SampleStretcher* solicitStretcher();
/// @brief A stretcher back to the pool; its end has given back everything it held.
void stretcherUnassigned(deluge::dsp::fixed::timestretch::SampleStretcher* stretcher);
/// @brief What every stretcher shares this routine: the hop budget, the synth's noise and the lent cache tails.
deluge::dsp::fixed::timestretch::StretchContext stretchContext();
/// @brief The audio routine's hops, across stretchers and the pitch shifter (S3).
deluge::dsp::fixed::timestretch::HopBudget& hopBudget();
/// @brief The staging every resampled sample read decodes its taps into: one, since the audio routine reads one voice
/// at a time.
deluge::dsp::fixed::sample_read::Staging& readStaging();

void slowRoutine();
void doRecorderCardRoutines();
/// @brief Run the recorder card-write drain (doRecorderCardRoutines()) inline. Counts the drains after boot:
///        the gates' evidence that the drain runs off the storage tier.
void requestRecorderCardRoutines();

/// @brief How many recorder drains ran after boot, when their card writes go through the stream channel.
///
/// The evidence that the drain itself ran on that path. A served count alone says writes were served,
/// not which drain issued them.
[[nodiscard]] int32_t recorderDrainTicks();

/// @brief How many finalize ticks have run.
///
/// The evidence that finishing a recording ran through the finalize machine at all. Distinct from
/// @ref recorderDrainTicks, which only says the drain did.
[[nodiscard]] int32_t finalizeTicks();

/// @brief How many create ticks have run.
///
/// The evidence that creating a recording's file ran through the create machine at all.
[[nodiscard]] int32_t createTicks();

/// @brief How many document-staging attempts ran after boot, through the byte channel.
///
/// The evidence that the song load's card read goes through the channels. Reading zero after a song
/// load means the load took its bytes some other way, which is the whole thing this is here to disprove.
[[nodiscard]] int32_t songStageTicks();

/// @brief Record one staging attempt made after boot.
void noteSongStageTick();

/// @brief Record one create tick.
void noteCreateTick();

/// @brief Record one finalize tick.
void noteFinalizeTick();

void registerSideChainHit(int32_t strength);

SampleRecorder* getNewRecorder(int32_t numChannels, AudioRecordingFolder folderID, AudioInputChannel mode,
                               bool keepFirstReasons, bool writeLoopPoints, int32_t buttonPressLatency,
                               bool shouldNormalize, Output* outputRecordingFrom, RecorderConfig config = {});
void discardRecorder(SampleRecorder* recorder);
bool isAnyInternalRecordingHappening();
#ifdef DELUGE_HOST
/// @brief [interaction] Host-only test seam: run @p hook once, the next time getNewRecorder() has set a recorder up and
///        before the render can feed it; nullptr clears it. A spec renders a block from it to stand for a render that
///        runs between a recorder's build and its attach.
void setRecorderBuildInjection(void (*hook)());
/// @brief [interaction] Host-only test seam, with the render held: put the render's cursor where a render that had
///        rendered a window of @p backlogFrames, none of it output yet, would leave it, with the input ring's cursor
///        @p inputOffsetFrames frames into the ring.
void hostSetRenderCursor(uint32_t inputOffsetFrames, uint32_t backlogFrames);
/// @brief [interaction] Host-only test seam: while @p leave is true, a tier holding the render out leaves the recorder
///        requests for the render's next block to take, as a tier with the render free does. A spec, which holds the
///        render for the whole file, sets it to reach the render's own attach and detach.
void hostLeaveRecorderRequestsToRender(bool leave);
#endif

#ifdef FLIGHTDATA
char log[32][64];
uint8_t logNextIndex = 0;
uint32_t logAbsoluteIndex = 0;
char* getEmptyLogEntry();
void printLog();
#endif
int32_t getNumAudio();
int32_t getNumVoices();
void updateReverbParams();

extern bool headphonesPluggedIn;
extern bool micPluggedIn;
extern bool lineInPluggedIn;
extern bool renderInStereo;
/// The render's sample clock: the output frames rendered since boot (SampleClock).
extern SampleClock audioSampleTimer;
/// The output stage's monitoring decision, and the warm-up that keeps the codec's power-on transient out of an audio
/// track's monitoring (Looper/Sampler) until it has settled and faded in.
extern deluge::audio::InputMonitor inputMonitor;
// Set during a render if any audio track is monitoring the USB input. USB direct monitoring stands aside for that
// window, or the host's audio would be heard twice. Cleared at the start of each render
extern bool usbInputMonitoredByTrack;
/// @brief [audio] [interaction] Asks the render to look again at the outputs' reverb sends before its next reverb block
///        (a candidate for the auto sidechain changed, or the settings it plays did); the render exchanges it.
extern std::atomic<bool> mustUpdateReverbParamsBeforeNextRender;
extern bool bypassCulling;
/// @brief Set by the render loop when it culls a voice while the high-CPU indicator is on; cleared
///        by the UI tick, which blinks the Play LED in response.
///
/// A namespace-scope `inline` variable -- one object across all TUs, not `static`, which would
/// give each TU its own copy. [any]
///
/// @note `std::atomic<bool>` because the write happens on the audio render path (or, on the
///       RZ/A1, an audio ISR) while the read-and-clear happens on the UI drain: two threads
///       touching a plain `bool` without synchronisation is a data race even though each side
///       only ever writes a single boolean value. `memory_order_relaxed` suffices -- this carries
///       no other memory with it, it is just a flag -- so the drain clears it with
///       `exchange(false, std::memory_order_relaxed)` rather than a separate load-then-store,
///       which would race the render loop setting it again in between.
inline std::atomic<bool> cull_alert_pending{false};
// The app-owned input ring. A mirror of the received audio input, filled by the
// audio routine ahead of each render window; everything in the application that
// consumes live input (monitoring, INPUT_L/R oscillators, live input buffers,
// sample recorders) reads this, never the hardware DMA ring. Same geometry as
// the board's RX ring: SSI_RX_BUFFER_NUM_SAMPLES frames of
// NUM_MONO_INPUT_CHANNELS interleaved q31 samples.
extern uintptr_t inputRingPos; // read cursor (an address): input aligned with the next output sample
int32_t* inputRingStart();
int32_t* inputRingEnd();
extern int32_t cpuDireness;
extern InputMonitoringMode inputMonitoringMode;
/// [interaction] The reverb sidechain's sync type, set only from the menu, which no record holds: the song's settings
/// part carries it to the render (model/song/settings_publication.h).
extern deluge::plugin::SyncType reverbSidechainSyncType;
extern uint32_t timeThereWasLastSomeReverb;
/// Every live Sound. Changed only by Sound's constructor and destructor, walked by the render: see AudioOwnedList.
extern deluge::AudioOwnedList<Sound, deluge::fast_vector<Sound*>> sounds;
extern deluge::effects::Reverb reverb;
/// @brief Rebuilds the song reverb at @p model (memory zeroed), as a song load or the model menu sets it; the render
/// adds no reverb while it rebuilds. From the interaction tier, or from the render itself in a song swap at a launch;
/// an audio-tier call during an interaction-tier rebuild is taken up by that rebuild before it commits.
void setReverbModel(deluge::effects::ReverbModel model);
/// @brief [audio], or [interaction] with the render held off: plays @p settings' reverb from the next reverb block, as
///        the song's settings part has it (its knobs, pan, and the sidechain's; on auto, the sidechain's rates stay the
///        candidate's), with the sidechain's @p sync_type. The model is setReverbModel()'s. While a model change is
///        under way (its prepare reads the knobs last published), the knobs wait for its commit.
void playReverbSettings(const deluge::project::ReverbSettings& settings, deluge::plugin::SyncType sync_type);
/// @brief [audio] Plays the reverb knobs a take held back while the reverb's model was changing, once the change has
///        committed: the render's reverb block calls it.
void playPendingReverbKnobs();
/// @return [interaction] with the render held off, or [audio]: the reverb pan the render plays.
int32_t played_reverb_pan() noexcept;
/// @return [interaction] with the render held off, or [audio]: the reverb sidechain's settings the render plays.
deluge::effects::SidechainState played_reverb_sidechain() noexcept;
/// @return [interaction] with the render held off, or [audio]: the reverb sidechain's volume word the render plays
///         (below 0 on auto).
int32_t played_reverb_sidechain_volume() noexcept;
/// @return [interaction] with the render held off, or [audio]: the reverb sidechain's shape word the render plays.
int32_t played_reverb_sidechain_shape() noexcept;
#if defined(DELUGE_HOST)
#endif
/// The next tick of the clock every voice's envelope stamps are taken from.
extern uint32_t nextVoiceState;
/// @brief The clock every voice's envelope stamps are taken from, shared by every sound.
inline deluge::synth::VoiceClock voiceClock() {
	return deluge::synth::VoiceClock{&nextVoiceState};
}
extern SoundDrum* sampleForPreview;
/// The params the sample preview plays; set up once at init.
extern ParamManagerForTimeline* paramManagerForSamplePreview;
/// @brief [render], or [interaction] with the render held off. Bind the preview drum's player to its params, every
///        value derived from their bases (the preview has no clip: nothing automated).
void bindPreviewPlayer();
/// @brief The recorders alive, the interaction tier's (RecorderLists::roster()), and the recorders the render feeds,
///        the render's (RecorderLists::fed()). getNewRecorder() adds a recorder; discardRecorder() and the card
///        routine let go of one.
extern RecorderLists<SampleRecorder> recorders;
/// @brief [interaction] Whether any SampleRecorder still refers to @p sample (it is still recording or finishing
///        writing it).
bool isSampleBeingRecorded(Sample const* sample);
extern Metronome metronome;
extern uint32_t timeLastSideChainHit;
extern int32_t sizeLastSideChainHit;
extern deluge::dsp::fp::StereoLevel approxRMSLevel;
extern deluge::dsp::fp::LevelDetector envelopeFollower;
/// Set once the BSP's audio tier drives the render (at the end of deluge_app_init). From then on
/// runRoutine() leaves rendering to the tier, which preempts its caller.
extern std::atomic<bool> renderDrivenByTier;
/// The stamp CV and gate changes made now go out at (libdeluge/timed_output.h): where the render is in its window, or
/// DELUGE_STAMP_NOW between renders, so a change made outside the render goes at once
uint32_t cvGateStamp();

/// @name The foreground recording
///
/// The app's one foreground recording -- resampling, Shift+RECORD output recording, stem export and
/// the audio-input take (`processing/recording/foreground_recording.h`) -- is a recorder and the
/// channel it captures. **Many subsystems read the pair** as "a foreground recording is live":
/// `setMonitoringMode()` below enables input monitoring only for the two channels an input take
/// arms; the global controls gate Shift+RECORD on them; `StemExport`,
/// `PlaybackHandler::setLedStates`, the arrangement's tick, the keyboard screen, the instrument
/// clip view, the sample browser and the ported recorder scene all test one of them.
///
/// These functions are that pair's one write seam and its read side. The ported recorder,
/// `deluge::ui::scenes::recorder::RecorderScene`, publishes through them like every other writer.
/// @{
/// @brief Publish (or clear) the foreground recording.
///
/// **The pointer's visible window strictly contains the channel's**, which is why the two stores are
/// ordered *differently* in the two directions: publishing writes the recorder first ("this sets
/// recording to begin happening even as the file is created") and clearing writes the channel
/// first. So a reader that finds the channel naming a live capture has always been able to see a
/// non-null pointer. The reader runs on the preemptive audio interrupt-executor, so a writer that
/// freed the recorder while the channel still named a capture would let it land mid-`discardRecorder`
/// on a freed, non-null pointer: clear here first, then free.
///
/// The two stores are separated by a `std::atomic_signal_fence` -- a compiler barrier, no
/// instructions. See the call site for why that is the right tool and a `dmb` is not.
///
/// **The read side is fenced to match.** `setMonitoringMode` loads the pair exactly once, channel
/// first, under an `acquire` signal fence, and uses the locals for the rest of the function -- so
/// its `&& recorder` double-check really does guard the dereferences below it.
///
/// Clearing also releases a MIDI next song held back while an input take ran: it requests
/// `PlaybackHandler::slowJob` when `PlaybackHandler::nextSongPending_` is set.
///
/// @param recorder The armed recorder, or null to clear.
/// @param source   The channel it captures from, or `AudioInputChannel::NONE` to clear.
void setForegroundRecording(SampleRecorder* recorder, AudioInputChannel source);
/// @brief The foreground recording's channel.
/// @return `AudioInputChannel::NONE` when nothing is recording.
AudioInputChannel foregroundRecordingSource();
/// @brief The recorder of the foreground recording, or null. Read the channel first; see
///        `setForegroundRecording`.
SampleRecorder* foregroundRecorder();
/// @}

/// @brief Re-derive `inputMonitor`'s decision from the foreground recording.
///
/// Called from `routine()` on every render window, so a UI that arms a recording never has to call
/// it; declared here (it was a file-local forward declaration) so a spec can pin the *behaviour*
/// the seam above exists to preserve rather than only the two values it writes.
void setMonitoringMode();

/// Each live input source has a ring buffer laid out like the input ring - same length, same stereo interleaving -
/// and kept in step with it, so the same offset into any of them is the same moment. These find the one for a source:
/// the USB input's for AudioInputChannel::USB, the input ring for the others.
int32_t* getInputBufferStart(AudioInputChannel channel);
int32_t* getInputBufferEnd(AudioInputChannel channel);
/// Where the audio about to be rendered starts, in the source's input buffer - inputRingPos, translated to it
int32_t* getInputReadPos(AudioInputChannel channel);

/// Whether a source is the codec's line/mic input - as opposed to USB audio, which is also external (below
/// AUDIO_INPUT_CHANNEL_FIRST_INTERNAL_OPTION) but needs none of the codec's normalising or jack detection
constexpr bool isCodecInput(AudioInputChannel channel) {
	return channel < AUDIO_INPUT_CHANNEL_FIRST_INTERNAL_OPTION && channel != AudioInputChannel::USB;
}

/// @brief The render's cycle budget per block: the last blocks' measured cost and the voices admitted since.
extern deluge::audio::VoiceBudget voiceBudget;

/// @brief Counts a new voice predicted to cost @p cost cycles against this block's budget. Over budget, it first
///        fast-releases the lowest-priority voice not already fading (the cull's pick), so the new note always
///        starts. The caller excludes the render (or is the render).
void admitVoice(uint32_t cost);
/// @brief Adds a hosted instrument to the voice cull's walk, after the legacy sounds; its budget table rates and culls
/// its voices. It must be removed before it is destroyed.
void registerBudgetParticipant(const clap_plugin_t* plugin, const deluge::plugin::clap::DelugeBudget* budget);
/// @brief Takes a hosted instrument out of the voice cull's walk.
void unregisterBudgetParticipant(const clap_plugin_t* plugin);

/// @brief Stops the voice the cull rates highest across every sound within this block (it may click), or an audio
///        clip when no sound has a voice: the backstop's hardest cull.
/// @param num_samples The block's length, for the log.
void killOneVoice(size_t num_samples);

/// @brief Fast-releases the voice the cull rates highest across every sound, skipping voices already cull-fading.
/// @param num_samples The block's length, for the log.
void terminateOneVoice(size_t num_samples);

/// @brief Releases the voice the cull rates highest across every sound, or speeds up its release, skipping voices
///        already cull-fading.
/// @param num_samples The block's length, for the log.
void forceReleaseOneVoice(size_t num_samples);

/// @brief [interaction] Hand a drum the caller has already taken out of its kit over to the render, which ends a sound
///        drum's voices and deregisters it at the top of a following block. It is destroyed and freed at the first
///        retire() or reclaim-task tick after the render has let go of it and two blocks have begun since the
///        handover -- so no earlier than two blocks later, and as late as the interaction tier's next such call.
///        Every drum the published track table may name leaves this way: the caller must not touch @p drum
///        afterwards.
void retire(Drum* drum);
/// @brief [interaction] As above, for an output the caller has already unlinked from the song's lists. A synth's Sound
///        and every SoundDrum of a kit are let go by the render; every output kind is destroyed as above.
void retire(Output* output);
/// @brief [interaction] As above, for a clip the caller has already prepared for destruction
///        (Clip::prepareForDestruction()) and taken out of its song's arrays and clip instances. The references the
///        interaction tier itself reads -- the current song's currentClip and syncScalingClip -- are cleared here,
///        synchronously, before the handover, and the gold knobs are let go of if they name the clip. At the top of a
///        following block the render then nulls whatever it wrote itself in between (currentClip, syncScalingClip,
///        any of the current song's clips' beingRecordedFromClip), and the clip is destroyed as
///        above. An AudioClip must no longer be recording (i001 on alpha/beta builds).
void retire(Clip* clip);
/// @brief [interaction] As above, for a whole song the caller has already replaced as currentSong (E472 if it is still
///        current). The gold knobs are let go of at once if they are on the song. At the
///        top of a following block the render lets go of every Sound of every output the song owns (voices ended,
///        Sounds deregistered), and the song is then destroyed as above: ~Song() destroys its clips and outputs
///        directly, since nothing can reach them any more.
void retire(Song* song);
/// @brief [interaction] Free @p object with @p destroy once two render blocks have begun since: memory the render may
///        be reading in the block it is in, and holds no pointer into across blocks (a replaced published lane or lane
///        snapshot). At once if the render has never run.
void retireMemory(void* object, void (*destroy)(void*));
/// @brief [interaction] As retireMemory(), into room reserveRetirements() made: it cannot fail.
void retireMemoryReserved(void* object, void (*destroy)(void*)) noexcept;
/// @brief [interaction] Make room for @p count retireMemory() calls, so they cannot fail for want of memory.
/// @throws The allocator's exception when there is no room.
void reserveRetirements(size_t count);
/// @brief [interaction] Block until every retired object has been destroyed (retiredPending() == 0), waiting on the
///        render with deluge_audio_await_block() between reclaims. Interaction tier only (E473 otherwise).
///        Bounded: freezes with E474 after 250 ms or 1000 waits for a block, whichever comes first. For a
///        stopped-clock song load or clear, which must free the old song before it builds the new one, and for a
///        swap's finish, whose sample-load retry needs the old song's memory back.
void awaitRetired();
/// @brief [interaction] Destroy every retired object the render has let go of, once two blocks have begun since it
///        was handed over. Called by @ref reclaimRoutine and, before each handover, by retire().
void reclaimRetired();
/// @brief How often @ref reclaimRoutine looks again while retired objects are still waiting, in µs: about five render
///        blocks, so an object is freed soon after the two blocks it waits for.
inline constexpr deluge::runtime::Micros kReclaimRecheckUs = 15'000;
/// @brief The job that runs @ref reclaimRoutine. Requested by every handover to the render; it asks for its own next
///        run while anything is still waiting.
extern deluge::runtime::JobId reclaimJob;
/// @brief [interaction] reclaimRetired(), then a run @ref kReclaimRecheckUs from now while retiredPending() > 0.
void reclaimRoutine();
/// @brief [interaction] How many retired objects are still waiting to be destroyed. Test/diagnostic hook.
std::size_t retiredPending();
/// @brief [interaction] How many retired objects were destroyed while a Sound of theirs was still in the Sound
///        registry -- before the render let go of it. Always 0 unless the retirement's ordering is broken.
std::size_t retireViolations();
/// @brief [interaction] How many retire requests were handed over to the render. Test/diagnostic hook.
std::size_t retireHandovers();
#ifdef DELUGE_HOST
/// @brief [interaction] Host-only measurement: the longest block-top let-go of retired objects since the last reset, in
///        host wall-clock microseconds. @p reset zeroes it and returns the value it replaced.
uint32_t retireDrainMicrosMax(bool reset);
#endif
} // namespace AudioEngine
