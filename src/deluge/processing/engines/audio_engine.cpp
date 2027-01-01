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
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "board_config.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "deluge_storage_resource.h" // deluge_resource_stats (loader instrumentation)
#include "effects/master_chain.h"
#include "effects/reverb.h"
#include "effects/state.h"
#include "extern.h"
#include "host/chains/params.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "io/usb/usb_audio.h"
#include "libdeluge/app.h"
#include "libdeluge/audio_io.h"
#include "libdeluge/audio_ports.h"
#include "libdeluge/clock.h"
#include "libdeluge/streaming_loader.h" // deluge_streaming_resource_manager()
#include "libdeluge/system.h"
#include "libdeluge/tier.h"
#include "libdeluge/timed_output.h"
#include "libdeluge/types.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "memory/stack_guard.h"
#include "model/channel/instance_copy.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/set_song_settings.h"
#include "model/fx/chain_inputs.h"
#include "model/fx/reverb_candidate.h"
#include "model/instrument/kit.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_reads.h"
#include "model/sample/sample_recorder.h"
#include "model/song/song.h"
#include "model/voice/voice_part.h" // IWYU pragma: keep — defines SoundVoice, whose size the voice pool takes
#include "model/voice/voice_sample.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_set.h"
#include "modulation/params/staged_repeat.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "modulation/sidechain/sidechain.h"
#include "playback/playback_handler.h"
#include "playback/render_requests.h"
#include "plugin/clap/ext/budget.h"
#include "plugin/types/cull_kind.h"
#include "plugin/types/param.h"
#include "processing/audio_output.h"
#include "processing/engines/cull_participants.h"
#include "processing/engines/cv_engine.h"
#include "processing/engines/engine_watch.h"
#include "processing/engines/input_monitor.h"
#include "processing/engines/recorder_lists.h"
#include "processing/engines/render_stats.h"
#include "processing/engines/sample_clock.h"
#include "processing/engines/voice_budget.h"
#include "processing/metronome/metronome.h"
#include "processing/players/param_reads.h"
#include "processing/players/player_block.h"
#include "processing/render_scratch.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/stem_export/stem_export.h"
#include "project/edit_keep_alive.h"
#include "project/model_memory.h"
#include "project/param_layers.h"
#include "runtime/app_loop.h"
#include "storage/flash_storage.h"
#include "storage/multi_range/multisample_range.h"
#include "storage/storage_manager.h"
#include "util/audio_owned_list.h"
#include "util/boot.h"
#include "util/containers.h"
#include "util/exceptions.h"
#include "util/functions.h"
#include "util/notify.h"
#include "util/render_model_writes.h"
#include "util/sample_preview_open.h"
#include "util/synth_noise.h"

#include <clap/plugin.h>
#include <cstdio>
#include <cstring>
#include <libdeluge/scheduler.h>

import std.compat;
import deluge.base.contract;
import deluge.base.profile;
import deluge.base.concurrency.retire_list;
import deluge.base.concurrency.snapshot_domain;
import deluge.base.concurrency.spsc_ring;
import deluge.synth.voice;
import deluge.instruments.classic.params;

using namespace deluge::site::literals;

// Last, after every other header: these declare namespace deluge::util, which would shadow the global ::util for
// the headers above that name util:: from inside namespace deluge.
#include "model/song/settings_publication.h"
#include "model/topology/render_walk.h"
#include "model/topology/topology_publication.h"
#include "model/topology/track_table.h"
#include "plugin/types/sync.h"
#include "processing/audio_log.h"
#include "processing/engines/render_domain.h"
#include "util/model_retire_queue.h"
import deluge.dsp.core;
import deluge.dsp.fixed.mix;
import deluge.dsp.fixed.timestretch;
import deluge.dsp.fixed.vca;
import deluge.dsp.fixed.sample_read;
import deluge.dsp.fixed.dynamics;
import deluge.dsp.fp.dynamics;

using deluge::audio::audio_log;

namespace params = deluge::modulation::params;

using namespace deluge;

// #define REPORT_CPU_USAGE 1

#define NUM_SAMPLES_FOR_CPU_USAGE_REPORT 32

#define AUDIO_OUTPUT_GAIN_DOUBLINGS 8

namespace {
/// @brief An output sample at the output's gain: held to 24 bits, then doubled AUDIO_OUTPUT_GAIN_DOUBLINGS times.
[[gnu::always_inline]] inline int32_t output_gain(int32_t sample) {
	return scale_shl_clamp_then_shift<AUDIO_OUTPUT_GAIN_DOUBLINGS>(deluge::dsp::Q<31>::from_raw(sample)).raw();
}

/// @brief @p sample plus the USB input it monitors, brought down to the output stage's level before its gain,
/// saturating.
[[gnu::always_inline]] inline int32_t with_usb_monitor(int32_t sample, int32_t usb) {
	using deluge::dsp::Q;
	return add_sat(Q<31>::from_raw(sample), scale_shr_floor<AUDIO_OUTPUT_GAIN_DOUBLINGS>(Q<31>::from_raw(usb))).raw();
}
} // namespace

extern "C" uint32_t getAudioSampleTimerMS() {
	return AudioEngine::audioSampleTimer / 44.1;
}
// Pitch, Y, Pressure
int16_t zeroMPEValues[kNumExpressionDimensions] = {0, 0, 0};

// Retirement: how the interaction tier hands the render an object it has stopped using (a deleted output, drum, clip or
// whole song), so that the render lets go of it before its memory is freed. See AudioEngine::retire().
namespace {
deluge::base::concurrency::SnapshotDomain renderDomain_;
deluge::base::concurrency::RetireList retireList{renderDomain_};
/// Model payloads let go of on the interaction tier, held by their own links (retireModel()).
deluge::util::ModelRetireQueue modelRetired{renderDomain_};

/// What the render must let go of before a retired object may be destroyed.
struct RetireRequest {
	Output* output = nullptr; ///< a retired output (a SoundInstrument is a Sound; a Kit owns SoundDrums)
	Drum* drum = nullptr;     ///< a retired drum
	Clip* clip = nullptr;     ///< a retired clip
	Song* song = nullptr;     ///< a retired song, no longer currentSong
	uint64_t sequence = 0;    ///< its place in the order requests reach the render (see retireSequenceLetGo)
};
deluge::base::concurrency::SpscRing<RetireRequest, 64> retireRing;
std::vector<RetireRequest> retireOverflow; ///< [interaction] requests the ring had no room for, re-pushed at reclaim
/// [interaction] The sequence of the last request handed over. Requests reach the render in this order (the overflow
/// list is only ever appended to while it is non-empty, and re-pushed from its front), so "every request up to N has
/// been let go of" is one number.
uint64_t retireSequencePushed = 0;
/// [render] -> [interaction] The highest sequence the render has let go of. Release-stored by the render after its
/// drain, acquire-loaded by reclaim: an entry whose sequence is at or below it has been let go of, and every effect of
/// that let-go is visible. An entry is freed once this covers it AND two blocks have begun since its stamp.
std::atomic<uint64_t> retireSequenceLetGo{0};
/// How long AudioEngine::awaitRetired() waits, in getSystemTime() seconds, before it freezes (E474). A song of many
/// outputs is let go of in one block and freed two blocks later -- a few milliseconds; this is far past that.
#if defined(__SANITIZE_THREAD__)
#define DELUGE_UNDER_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define DELUGE_UNDER_TSAN 1
#endif
#endif
#if defined(DELUGE_UNDER_TSAN)
// Under ThreadSanitizer a render block runs many times slower, and 250 ms was measured to run out on a genuine,
// completing wait (2 of 40 preemptive-race-tsan runs). The block bound below still catches a render that stops.
constexpr double kAwaitRetiredTimeoutSeconds = 5.0;
#else
constexpr double kAwaitRetiredTimeoutSeconds = 0.25;
#endif
/// How many render blocks AudioEngine::awaitRetired() waits for before it freezes (E474), whatever the clock says.
/// A retired object is let go of at the next block and freed two blocks after its stamp, so 2-3 blocks is normal.
/// Needed where getSystemTime() does not move inside a synchronous wait (the virtual-time host harnesses, which run
/// the render inline). 1000 is over 300x the normal count; on the device, where a block is ~2.9 ms, it is ~2.9 s, so
/// the 250 ms time bound always fires first there.
constexpr int32_t kAwaitRetiredMaxBlocks = 1000;

/// [render] End a Sound's voices and take it out of the registry: after this no walk can reach it.
void letGoOfSound(Sound& sound) {
	sound.killAllVoices();
	AudioEngine::sounds.remove(&sound);
}

/// [render] Drop every reference the render keeps from block to block to a retired clip. The caller already unlinked
/// it from its song's arrays, clip instances and output (Clip::prepareForDestruction()), and AudioEngine::retire(Clip*)
/// already cleared the ones the interaction tier writes (currentClip, syncScalingClip) and released the gold knobs if
/// they named the clip. This
/// is the catch for what the render itself may have written between the retire and this let-go: another clip's
/// beingRecordedFromClip and syncScalingClip (the recording ticks), and currentClip (session.cpp's new-recording
/// hand-over). Only the current song is looked at: the render reaches clips through currentSong alone, and a song that
/// is no longer current takes its references with it.
void letGoOfClip(Clip* clip) {
	if (currentSong != nullptr) {
		if (currentSong->getCurrentClip() == clip) {
			currentSong->setCurrentClip(nullptr);
		}
		// The render lets go of the live pointer only: the record is the interaction tier's, and retire() has already
		// cleared it there.
		if (currentSong->live.sync_scaling_clip == clip) {
			currentSong->live.sync_scaling_clip = nullptr;
		}
		for (ClipArray* array :
		     {&currentSong->live.clips.session_clips, &currentSong->live.clips.arrangement_only_clips}) {
			for (Clip* other : *array) {
				if (other->beingRecordedFromClip == clip) {
					other->beingRecordedFromClip = nullptr;
				}
			}
		}
		for (Clip* other : deluge::channel::pending_made_clips(*currentSong)) {
			if (other->beingRecordedFromClip == clip) {
				other->beingRecordedFromClip = nullptr;
			}
		}
		if (clip->type == ClipType::INSTRUMENT) {
			deluge::modulation::forgetRepeatSource(*currentSong, *static_cast<InstrumentClip*>(clip));
		}
	}
}

/// [render] Let go of a retired song: end the voices of, and deregister, every Sound of every output it owns (its
/// main and hibernating lists, as Song::deleteAllOutputs() walks them). AudioEngine::retire(Song*) already dropped the
/// view's reference to it on the interaction tier, the only tier that writes it. The song is no longer current, so
/// the render reaches none of its clips through currentSong; its own currentClip, syncScalingClip and
/// beingRecordedFromClip fields are left alone -- they may name clips already freed.
void letGoOfSong(Song* song) {
	// A song can hold hundreds of Sounds (every drum of every kit), and this runs inside one block. Taking each out of
	// the registry on its own would scan the registry once per Sound; mark them instead, then take every marked one
	// out in a single pass.
	bool anyMarked = false;
	auto mark = [&anyMarked](Sound& sound) {
		sound.killAllVoices();
		sound.letGoWithSong = true;
		anyMarked = true;
	};
	for (Output* first : {song->live.media.first_output.head(), song->live.parked.parked().head()}) {
		for (Output* output = first; output != nullptr; output = output->next) {
			if (output->type == OutputType::SYNTH) {
				mark(*static_cast<SoundInstrument*>(output));
			}
			else if (output->type == OutputType::KIT) {
				auto* kit = static_cast<Kit*>(output);
				for (Drum* d : kit->pool().unordered()) { // a song let go of: no order
					if (d->type == DrumType::SOUND) {
						mark(*static_cast<SoundDrum*>(d));
						// Out of the kit's rendering list too: ending the voices does not take it out (a drum leaves
						// the list only when its render finds it silent), and ~Kit destroys it at reclaim.
						kit->renderingDrums.remove(static_cast<SoundDrum*>(d));
					}
				}
			}
		}
	}
	if (anyMarked) {
		AudioEngine::sounds.remove_if([](Sound const* sound) { return sound->letGoWithSong; });
	}
}

/// [render] Let go of everything a retired object owns that the render can reach.
void letGo(const RetireRequest& r) {
	if (r.song != nullptr) {
		letGoOfSong(r.song);
	}
	if (r.clip != nullptr) {
		letGoOfClip(r.clip);
	}
	if (r.drum != nullptr && r.drum->type == DrumType::SOUND) {
		letGoOfSound(*static_cast<SoundDrum*>(r.drum)); // a gate or MIDI drum has no sound to let go of
	}
	if (r.output != nullptr) {
		if (r.output->type == OutputType::SYNTH) {
			letGoOfSound(*static_cast<SoundInstrument*>(r.output));
		}
		else if (r.output->type == OutputType::KIT) {
			auto* kit = static_cast<Kit*>(r.output);
			for (Drum* d : kit->pool().unordered()) { // an output let go of: no order
				if (d->type == DrumType::SOUND) {
					letGoOfSound(*static_cast<SoundDrum*>(d));
					// As for a song's kits in letGoOfSong(): out of the rendering list before ~Kit destroys it.
					kit->renderingDrums.remove(static_cast<SoundDrum*>(d));
				}
			}
		}
	}
}

/// [interaction] Retired objects destroyed while the render could still reach them: a Sound still in the registry
/// when its destroy ran, i.e. before the render let go of it. Must stay 0; see AudioEngine::retireViolations().
std::size_t retireViolations_ = 0;
std::size_t retireHandovers_ = 0;

/// [interaction] Whether the render can still reach @p sound through the Sound registry.
bool stillRegistered(Sound* sound) {
	return AudioEngine::sounds.walk([sound](const auto& all) { return std::ranges::find(all, sound) != all.end(); });
}

/// [interaction] Count a destroy that runs before the render let go of what it destroys.
void checkLetGoBeforeDestroy(Output* output, SoundDrum* drum) {
	bool reachable = false;
	if (drum != nullptr) {
		reachable = stillRegistered(drum);
	}
	else if (output->type == OutputType::SYNTH) {
		reachable = stillRegistered(static_cast<SoundInstrument*>(output));
	}
	else if (output->type == OutputType::KIT) {
		for (Drum* d : static_cast<Kit*>(output)->pool().unordered()) {
			reachable = reachable || (d->type == DrumType::SOUND && stillRegistered(static_cast<SoundDrum*>(d)));
		}
	}
	if (reachable) {
		retireViolations_++;
	}
}

void pushOrOverflow(const RetireRequest& r) {
	// Behind anything already waiting in the overflow, so requests reach the render in sequence order.
	if (!retireOverflow.empty() || !retireRing.try_push(r)) {
		retireOverflow.push_back(r);
	}
}

/// Hand a retired object over: the render lets go of it (ends voices, deregisters Sounds), then it is destroyed by the
/// first reclaim after that let-go once two blocks have begun since the handover. Two cases, decided once from a single
/// epoch read:
///  - the render has never run (epoch 0, boot): nothing can reach it; let go inline and destroy now;
///  - otherwise: the render lets go at the top of its next block (the ring); destroy later.
///
/// Only the interaction tier may retire (E473 otherwise). The ring is single-producer, and the retire list, the
/// overflow list and reclaimRetired() are single-threaded on the interaction side. A retire from the render itself
/// (the song swap, if it ever runs there) would need its own render-to-interaction handover of the destroy; that is
/// left to the Song/Clip deletion work, and until then it freezes rather than corrupt the list.
void handOver(RetireRequest r, void* object, void (*destroy)(void*)) {
	deluge::contract::check(deluge_tier_current() == DELUGE_TIER_INTERACTION, "E473"_f);
	++retireHandovers_;
	const bool renderHasRun = renderDomain_.audio_epoch() != 0;
	if (!renderHasRun) {
		letGo(r);
		destroy(object);
		return;
	}
	r.sequence = ++retireSequencePushed;
	pushOrOverflow(r);
	retireList.retire(object, destroy, r.sequence);
	deluge::runtime::appLoop.request(AudioEngine::reclaimJob);
}

} // namespace

namespace AudioEngine {
void retireModel(deluge::project::RetireLink* link) noexcept {
	modelRetired.retire(link);
	if (modelRetired.size() != 0) {
		deluge::runtime::appLoop.request(AudioEngine::reclaimJob);
	}
}

std::size_t modelRetiredMostPending() noexcept {
	return modelRetired.most_pending();
}

void reserveRetirements(size_t count) {
	retireList.reserve(count);
}

void retireMemory(void* object, void (*destroy)(void*)) {
	deluge::contract::check(deluge_tier_current() == DELUGE_TIER_INTERACTION, "E473"_f);
	if (renderDomain_.audio_epoch() == 0) {
		destroy(object);
		return;
	}
	// No let-go request: memory the render reads only within a block (it holds no pointer into it across blocks) is
	// free once two blocks have begun since this.
	retireList.retire(object, destroy);
	deluge::runtime::appLoop.request(AudioEngine::reclaimJob);
}

void retireMemoryReserved(void* object, void (*destroy)(void*)) noexcept {
	deluge::contract::check(deluge_tier_current() == DELUGE_TIER_INTERACTION, "E473"_f);
	retireList.retire_reserved(object, destroy);
	deluge::runtime::appLoop.request(AudioEngine::reclaimJob);
}
} // namespace AudioEngine

namespace {
/// [render] The render's block-start lifetime step: advance the epoch, then let go of everything retired since the
/// last block -- before any walk of this block can reach it, and publish how far it got. The epoch's and the let-go
/// sequence's release stores are what let reclaim free an object. Run by every block the render starts, and by a block
/// a host harness skips rendering (deluge_app_render_skipped), so retirement completes whether or not audio is
/// produced.
#ifdef DELUGE_HOST
/// [render] -> [interaction] The longest block-top let-go (the drain below) since the last reset, in host wall-clock
/// microseconds. A host-only measurement; see AudioEngine::retireDrainMicrosMax().
std::atomic<uint32_t> retireDrainMicrosMax_{0};
#endif

void renderRetirementStep() {
	renderDomain_.advance_epoch();
#ifdef DELUGE_HOST
	const auto drainStart = std::chrono::steady_clock::now();
#endif
	uint64_t lastLetGo = 0;
	const std::size_t drained = retireRing.drain(
	    [&lastLetGo](RetireRequest&& r) {
		    letGo(r);
		    lastLetGo = r.sequence;
	    },
	    16);
	if (drained != 0) {
		retireSequenceLetGo.store(lastLetGo, std::memory_order_release);
	}
#ifdef DELUGE_HOST
	const auto micros = static_cast<uint32_t>(
	    std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - drainStart).count());
	if (micros > retireDrainMicrosMax_.load(std::memory_order_relaxed)) {
		retireDrainMicrosMax_.store(micros, std::memory_order_relaxed);
	}
#endif
}
} // namespace

namespace AudioEngine {

namespace {
/// The app's one foreground recording: the channel it captures and its recorder. Published in the order
/// `setForegroundRecording` documents: the pointer's visible window strictly contains the channel's.
AudioInputChannel foregroundSource = AudioInputChannel::NONE;
SampleRecorder* foregroundRecorderPtr = nullptr;
} // namespace

// Where direness starts: the budget's held load, as samples of a 128-frame block (128 is the whole period). Direness
// rises one step a sample above it, to 14.
constexpr int32_t direnessThreshold = 50;

// 7 can overwhelm SD bandwidth if we schedule the loads badly. It could be improved by starting future loads
// earlier for now we provide an outlet in culling a single voice if we're under MIN_VOICES and still getting close
// to the limit
constexpr int MIN_VOICES = 7;

// A DSP bench image runs its case list at boot and parks: it never renders through the engine, so the engine's
// largest statics give their on-chip room to the cases. The reverb list times the engine's own reverb, which stays.
#if DELUGE_DSP_BENCH && !defined(DELUGE_DSP_BENCH_REVERB)
#define PLACE_ENGINE_STATIC PLACE_SDRAM_BSS
#else
#define PLACE_ENGINE_STATIC
#endif

PLACE_ENGINE_STATIC deluge::effects::Reverb reverb{};
namespace {
// [audio] The reverb the render plays: its own working copies of the song's settings part (playReverbSettings), and on
// auto the sidechain's rates of the owner with the most reverb (updateReverbParams). Only the render writes them.
deluge::effects::SidechainState reverbSidechainSettings = deluge::modulation::default_sidechain_state();
int32_t reverbSidechainVolume;
int32_t reverbSidechainShape;
int32_t reverbPan = 0;
// [audio] Knobs a take played while the reverb's model was changing, for the first reverb block after its commit.
std::optional<deluge::effects::Reverb::Settings> pendingReverbKnobs;
} // namespace

deluge::plugin::SyncType reverbSidechainSyncType = deluge::modulation::default_sidechain_state().sync_type;

std::atomic<bool> mustUpdateReverbParamsBeforeNextRender{false};

int32_t sideChainHitPending = false;

uint32_t timeLastSideChainHit = 2147483648;
int32_t sizeLastSideChainHit;

Metronome metronome{};
deluge::dsp::fp::StereoLevel approxRMSLevel{};
deluge::dsp::fp::LevelDetector envelopeFollower{};
int32_t timeLastPopup{0};

SoundDrum* sampleForPreview;
ParamManagerForTimeline* paramManagerForSamplePreview;

// Placement-new targets, so they carry the objects' alignment: the compiler uses aligned stores into them.
alignas(ParamManagerForTimeline) PLACE_SDRAM_BSS
    char paramManagerForSamplePreviewMemory[sizeof(ParamManagerForTimeline)];
alignas(SoundDrum) PLACE_SDRAM_BSS char sampleForPreviewMemory[sizeof(SoundDrum)];
static_assert(__alignof__(paramManagerForSamplePreviewMemory) >= alignof(ParamManagerForTimeline));
static_assert(__alignof__(sampleForPreviewMemory) >= alignof(SoundDrum));

RecorderLists<SampleRecorder> recorders;

bool isSampleBeingRecorded(Sample const* sample) {
	for (SampleRecorder* recorder = recorders.roster(); recorder != nullptr; recorder = recorder->links.rosterNext) {
		// A discarded recorder is settled: it stays on the roster only until the render lets go of it
		if (recorder->sample == sample && !recorder->discardWanted) {
			return true;
		}
	}
	return false;
}

// Let's keep these grouped - the stuff we're gonna access regularly during audio rendering
int32_t cpuDireness = 0;
uint32_t timeDirenessChanged;
uint32_t timeThereWasLastSomeReverb = 0x8FFFFFFF;
uint32_t timeReverbLastAudible = 0x8FFFFFFF; ///< When the reverb's own output was last above kReverbAudibleLevel.
bool reverbRunning = false;                  ///< Whether renderReverb ran the reverb last block.
int32_t numSamplesLastTime = 0;
uint32_t nextVoiceState = 1;
bool renderInStereo = true;
bool bypassCulling = false;
namespace {
/// The routine's hops, across stretchers and the pitch shifter (S3).
deluge::dsp::fixed::timestretch::HopBudget g_hopBudget;
/// Decision 2: the cache-tail buffers a stretcher leaving a cache is lent, made with the engine so the render
/// allocates none.
PLACE_ENGINE_STATIC deluge::dsp::fixed::timestretch::TailBuffers g_tailBuffers;
/// The sample reads' staging, in on-chip memory with the engine: 4 KB the audio routine's interrupt stack could not
/// spare.
deluge::dsp::fixed::sample_read::Staging g_readStaging;
} // namespace
SampleClock audioSampleTimer;

// See audio_engine.h: the app-owned mirror of the received input, and the read
// cursor into it. CPU-only memory (no DMA), so it may live in cached SDRAM.
PLACE_SDRAM_BSS int32_t inputRing[SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS];
uintptr_t inputRingPos;

int32_t* inputRingStart() {
	return inputRing;
}
int32_t* inputRingEnd() {
	return inputRing + (SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS);
}

// Append the input block the BSP handed to deluge_app_render() to the app-owned
// input ring at the current cursor. Must cover the full render block before any
// input reader runs; the cursor itself only advances as output is produced, so
// each input sample stays paired with its output sample.
static void fillInputRing(const DelugeStereoSample* in, size_t numSamples) {
	uint32_t ringBytes = SSI_RX_BUFFER_NUM_SAMPLES << (2 + NUM_MONO_INPUT_CHANNELS_MAGNITUDE);
	uint32_t offsetBytes = inputRingPos - (uintptr_t)inputRing;
	uint32_t copyBytes = numSamples << (2 + NUM_MONO_INPUT_CHANNELS_MAGNITUDE);
	uint32_t firstChunkBytes = std::min(copyBytes, ringBytes - offsetBytes);
	memcpy((uint8_t*)inputRing + offsetBytes, in, firstChunkBytes);
	if (copyBytes != firstChunkBytes) {
		memcpy(inputRing, (const uint8_t*)in + firstChunkBytes, copyBytes - firstChunkBytes);
	}
}

// Advance the input-ring cursor by `numSamples`, wrapping. Called as output is
// produced, keeping in/out sample pairing exact.
static void advanceInputRingPos(size_t numSamples) {
	inputRingPos += (numSamples << (NUM_MONO_INPUT_CHANNELS_MAGNITUDE + 2));
	if (inputRingPos >= (uintptr_t)inputRingEnd()) {
		inputRingPos -= (SSI_RX_BUFFER_NUM_SAMPLES << (NUM_MONO_INPUT_CHANNELS_MAGNITUDE + 2));
	}
}

deluge::audio::InputMonitor inputMonitor{};
bool usbInputMonitoredByTrack = false;
bool headphonesPluggedIn;
bool micPluggedIn;
bool lineInPluggedIn;
InputMonitoringMode inputMonitoringMode = InputMonitoringMode::SMART;

alignas(CACHE_LINE_SIZE) std::array<StereoSample, SSI_TX_BUFFER_NUM_SAMPLES> renderingMemory;
alignas(CACHE_LINE_SIZE) std::array<deluge::dsp::Q<31>, 2 * SSI_TX_BUFFER_NUM_SAMPLES> reverbMemory;
// The reverb's own output, before it is mixed into renderingMemory, so the engine can tell when its tail has died away
alignas(CACHE_LINE_SIZE) std::array<deluge::dsp::StereoSample, SSI_TX_BUFFER_NUM_SAMPLES> reverbOutputMemory;

namespace {
// [audio] The rendered window still to be output: the render's own cursor over renderingMemory. A recorder reads it
// only as the render attaches it (startCursor()).
StereoSample* renderingBufferOutputPos = renderingMemory.data();
StereoSample* renderingBufferOutputEnd = renderingMemory.data();

/// [audio] The render's cursor, for a recorder it attaches: the frames rendered and not yet output, and where the input
/// the next frame output is paired with is in the input ring.
RecorderStartCursor startCursor() {
	return {.backlogFrames = static_cast<int32_t>(renderingBufferOutputEnd - renderingBufferOutputPos),
	        .inputOffsetFrames = static_cast<uint32_t>((inputRingPos - reinterpret_cast<uintptr_t>(inputRing))
	                                                   >> (NUM_MONO_INPUT_CHANNELS_MAGNITUDE + 2))};
}

/// [audio] Take the interaction tier's recorder requests: at a block's top, before the render feeds any recorder, or
/// by a tier holding the render out.
void takeRecorderRequests() {
	recorders.take([](SampleRecorder& recorder) { recorder.startAt(startCursor()); });
}
} // namespace

int32_t masterVolumeAdjustmentL;
int32_t masterVolumeAdjustmentR;

deluge::AudioOwnedList<Sound, deluge::fast_vector<Sound*>> sounds;
std::atomic<bool> renderDrivenByTier{false};

// You must set up dynamic memory allocation before calling this, because of its call to setupWithPatching()
namespace {
void registerLegacySounds();
} // namespace

void init() {
	registerLegacySounds();
	paramManagerForSamplePreview = new ((void*)paramManagerForSamplePreviewMemory) ParamManagerForTimeline();
	paramManagerForSamplePreview->setupWithPatching(); // Shouldn't be an error at init time...
	Sound::initParams(paramManagerForSamplePreview);
	sampleForPreview = new ((void*)sampleForPreviewMemory) SoundDrum();
	sampleForPreview->setupAsSample(paramManagerForSamplePreview);

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
	ModelStackWithParamCollection* modelStackWithParamCollection =
	    modelStack->addTimelineCounter(nullptr)
	        ->addOtherTwoThingsButNoNoteRow(sampleForPreview, paramManagerForSamplePreview)
	        ->addParamCollectionSummary(paramManagerForSamplePreview->getPatchCableSetSummary());

	((PatchCableSet*)modelStackWithParamCollection->paramCollection)
	    ->setupPatching(deluge::model::sound_of(modelStackWithParamCollection->owner),
		                *modelStackWithParamCollection->paramManager);
	sampleForPreview->performInitialPatching(
	    sampleForPreview->matrixBlock(*paramManagerForSamplePreview, Sound::PresetGather::ALL));

	// The preview sends all of itself to the sidechain: its own routing (no record owns it), and the runtime's copy the
	// render reads
	sampleForPreview->writeRecord().routing().side_chain_send = deluge::project::SoundRouting::kFullSend;
	sampleForPreview->applyRouting();
	// Its first snapshots: the render is not started, and reaches it through its player alone
	(void)deluge::modulation::installUnreached(*paramManagerForSamplePreview);
	bindPreviewPlayer(); // the render reads the preview from its player

	// Before the first render reads it.
	voiceBudget.configure(deluge_cycle_hz(), DELUGE_VOICE_BUDGET_PERCENT);
	// Before the render can run: its first block fills the ring from here
	inputRingPos = (uintptr_t)inputRing;
	deluge_audio_start();

	VoicePool::get().repopulate();
	VoiceSamplePool::get().repopulate();
	SampleStretcherPool::get().repopulate();
}

void killAllVoices(bool deletingSong) {
	sounds.walk([](const auto& all) {
		for (Sound* sound : all) {
			sound->killAllVoices();
		}
	});

	// Because we unfortunately don't have a master list of VoiceSamples or actively sounding AudioClips,
	// we have to unassign all of those by going through all AudioOutputs.
	// But if there's no currentSong, that's fine - it's already been deleted, and this has already been called for it
	// before then.
	if (currentSong != nullptr) {
		deluge::model::for_each_output(*currentSong, [](Output& output) {
			if (output.type == OutputType::AUDIO) {
				static_cast<AudioOutput&>(output).cutAllSound();
			}
		});
	}
}

void songSwapAboutToHappen() {
	// The old song's armed clips go: the arm flash stops
	deluge::base::notify::raise(deluge::base::notify::Dirty::ClipArming);
	// Before the deletion, so the render's reverb update never walks the outputs while they go.
	currentSong->soundsDeletedForSwap.store(true, std::memory_order_release);
	currentSong->deleteSoundsWhichWontSound();
	playbackHandler.stopAnyRecording();
}

enum CullType { HARD, FORCE, SOFT_ALWAYS, SOFT };

namespace {
/// The sound whose voice the cull takes: the first with the strictly highest cullRating(), or null when no sound has
/// a voice to give. The caller holds the render out across this and the sound's cull().
Sound* soundToCull(const deluge::fast_vector<Sound*>& all, bool skipCullFading) {
	Sound* best = nullptr;
	uint32_t bestRating = 0;
	for (Sound* sound : all) {
		const std::optional<uint32_t> rating = sound->cullRating(skipCullFading);
		if (rating.has_value() && (best == nullptr || bestRating < *rating)) {
			best = sound;
			bestRating = *rating;
		}
	}
	return best;
}

/// The legacy sounds as one budget participant: its rating is the sound soundToCull() picks, kept for the cull that
/// follows under the same exclusion; its cull is that sound's, as each kind always culled it.
Sound* legacyPicked = nullptr;

const deluge::plugin::clap::DelugeBudget kLegacyBudget{
    // The legacy sounds book their notes through admitVoice() themselves.
    .marginal_cost = [](const clap_plugin_t* /*plugin*/) { return 0U; },
    .cull_rating =
        [](const clap_plugin_t* /*plugin*/, bool skipCullFading, uint32_t* rating) {
	        return sounds.walk([&](const auto& all) {
		        legacyPicked = soundToCull(all, skipCullFading);
		        if (legacyPicked == nullptr) {
			        return false;
		        }
		        *rating = *legacyPicked->cullRating(skipCullFading);
		        return true;
	        });
        },
    .cull =
        [](const clap_plugin_t* /*plugin*/, uint8_t kind) {
	        Sound* sound = std::exchange(legacyPicked, nullptr);
	        sounds.walk([&](const auto& all) {
		        if (sound == nullptr || std::ranges::find(all, sound) == all.end()) {
			        return;
		        }
		        switch (static_cast<deluge::plugin::CullKind>(kind)) {
		        case deluge::plugin::CullKind::Immediate:
			        sound->cull(deluge::plugin::CullKind::Immediate);
			        break;
		        case deluge::plugin::CullKind::FastRelease:
			        // Raw: the cull takes the envelope's rate as its word
			        sound->cull(deluge::plugin::CullKind::FastRelease,
					            2 * deluge::instruments::classic::audio::modulation::kSoftCullRate.raw());
			        break;
		        case deluge::plugin::CullKind::SpeedUp:
			        sound->cull(deluge::plugin::CullKind::SpeedUp);
			        break;
		        }
	        });
        },
    .voice_count =
        [](const clap_plugin_t* /*plugin*/) {
	        return sounds.walk([](const auto& all) {
		        return static_cast<uint32_t>(std::transform_reduce(
		            all.cbegin(), all.cend(), 0, std::plus{}, [](const Sound* s) { return s->numActiveVoices(); }));
	        });
        },
};

/// The legacy sounds' plugin: only an address for the walk; it is never called as a plugin.
const clap_plugin_t kLegacySounds{};

/// The cull walks every budget participant: the legacy sounds first, then each hosted instrument.
deluge::audio::CullParticipants cullParticipants;

/// The legacy sounds join the cull's walk first, at engine start.
void registerLegacySounds() {
	std::ignore = cullParticipants.add(&kLegacySounds, &kLegacyBudget);
}

/// Culls one voice of the participant whose victim rates highest. @return Whether there was one.
bool cullOne(bool skipLeaving, deluge::plugin::CullKind kind) {
	AudioExcludedSection section; // the pick and the cull see the same voices
	const std::optional<std::size_t> pick = cullParticipants.best(skipLeaving);
	if (!pick) {
		return false;
	}
	cullParticipants.cull(*pick, kind);
	return true;
}
} // namespace

void registerBudgetParticipant(const clap_plugin_t* plugin, const deluge::plugin::clap::DelugeBudget* budget) {
	AudioExcludedSection section;
	std::ignore = cullParticipants.add(plugin, budget);
}

void unregisterBudgetParticipant(const clap_plugin_t* plugin) {
	AudioExcludedSection section;
	cullParticipants.remove(plugin);
}

/// Force a voice to stop within this render window. Will click slightly, especially if multiple are stopped in the
/// same render. Will stop an audio clip if there are no voices to kill
void killOneVoice(size_t num_samples) {
	if (!cullOne(false, deluge::plugin::CullKind::Immediate)) {
		// no active voices found, try to cull an audio clip instead
		if (currentSong) {
			currentSong->cullAudioClipVoice();
		}
		return;
	}
}

/// Force a voice to release very quickly - will be almost instant but not click
void terminateOneVoice(size_t numSamples) {
	// Voices already fading at the cull rate are passed over, so one already fast-releasing does not absorb every cull
	// in the window.
	cullOne(true, deluge::plugin::CullKind::FastRelease);
}

/// Force a voice to release, or speed up its release if the oldest voice is already releasing
void forceReleaseOneVoice(size_t num_samples) {
	// Don't spend another soft cull on a voice that's already disappearing at the cull fade rate. FAST_RELEASE has a
	// high priority rating, so without this filter repeated soft culls can chase the same fading voice while long
	// musical-release tails keep stacking up. A voice fading more slowly than the cull rate stays eligible: its release
	// is sped up toward that rate, so a slow fade does not linger under load.
	cullOne(true, deluge::plugin::CullKind::SpeedUp);
}

int32_t getNumAudio() {
	return currentSong != nullptr ? currentSong->countAudioVoices() : 0;
}

int32_t getNumVoices() {
	AudioExcludedSection section;
	return static_cast<int32_t>(cullParticipants.voices());
}

void runRoutine() {
	// Once the audio tier drives the render it runs on its own cadence and preempts this caller, and
	// rendering here too would run two renders at once. Before that, during boot, render here.
	if (!renderDrivenByTier.load(std::memory_order_acquire)) {
		routine();
	}
}

#define TICK_TYPE_SWUNG 1
#define TICK_TYPE_TIMER 2

extern uint16_t g_usb_usbmode;

deluge::audio::VoiceBudget voiceBudget;

void admitVoice(uint32_t cost) {
	if (stemExport.renderingOffline() || voiceBudget.admit(cost)) {
		return;
	}
	// Over budget: the newest note sounds, and the voice the cull would pick goes instead, so a block is never
	// planned past what it can render.
	terminateOneVoice(0);
	deluge::render_stats::stolen();
	voiceBudget.commit(cost);
}

// not in header (private to audio engine)
/// @brief The backstop: culls voices only when the last block's render ran past its period, or the board counted an
///        overrun. The voice budget keeps a block from being planned past what it can render; this catches what it
///        mispredicted.
/// @param bypassed The render asked to skip culling this block: the overshoot is still noted, so the next block
///        compares against this one, but nothing is culled.
void cullVoices(bool bypassed) {
	static int32_t lastOver = 0;
	static uint32_t lastOverruns = deluge_audio_overruns();
	const uint32_t overruns = deluge_audio_overruns();
	const int32_t over = voiceBudget.last_samples() - static_cast<int32_t>(deluge_audio_block_frames());
	const bool overran = overruns != lastOverruns;
	const int32_t previousOver = lastOver;
	lastOver = over;
	lastOverruns = overruns;
	if (over < 0 && !overran) {
		return; // the render fits its period: no cull, and no need to count the voices
	}
	if (bypassed) {
		audio_log::debug("numSamples {}"_f, voiceBudget.last_samples());
		return;
	}

	const int32_t numAudio = currentSong ? currentSong->countAudioVoices() : 0;
	const int32_t numVoice = getNumVoices();
	const deluge::audio::CullPlan plan =
	    deluge::audio::plan_cull(over, previousOver, overran, numAudio + numVoice, MIN_VOICES);
	const auto logged = static_cast<size_t>(std::max(over, 0));
	for (int32_t i = 0; i < plan.kill; i++) {
		killOneVoice(logged); // stops within the block (may click)
	}
	for (int32_t i = 0; i < plan.terminate; i++) {
		terminateOneVoice(logged); // fast release
	}
	for (int32_t i = 0; i < plan.force_release; i++) {
		forceReleaseOneVoice(logged); // soft
	}
	const int32_t culled = plan.kill + plan.terminate + plan.force_release;
	if (culled != 0) {
		deluge::render_stats::culled(culled);
	}

	// blink LED to alert the user
	if (culled != 0 && FlashStorage::highCPUUsageIndicator) {
		// [audio] The UI tick owns the LED blink, not the render loop; this only sets the flag for it
		// to consume. No dirty bit is raised here: the drain polls this flag outside its d.any() gate,
		// and a dirty bit would make PlaybackState schedule a full main+sidebar+OLED repaint once per
		// render period, exactly when the CPU is already over budget.
		cull_alert_pending = true;
	}
}

// not in header (private to audio engine)
/// set the direness level and cull any voices
inline void setDireness() {
	// The budget's held load: the last blocks' measured render, peak-held, as the samples of real time a 128-frame
	// block takes.
	const int32_t numSamples = voiceBudget.held_samples();

	// don't smooth this - used for other decisions as well
	if (numSamples >= direnessThreshold) {

		int32_t newDireness = std::min<int32_t>(numSamples - (direnessThreshold - 1), 14);

		if (newDireness >= cpuDireness) {
			cpuDireness = newDireness;
			timeDirenessChanged = audioSampleTimer;
			deluge::render_stats::direness(cpuDireness);
		}
	}
	// otherwise lower it (with some hysteresis to avoid jittering
	else if (numSamples < direnessThreshold - 3) {

		if ((int32_t)(audioSampleTimer - timeDirenessChanged) >= (kSampleRate >> 3)) { // Only if it's been long enough
			timeDirenessChanged = audioSampleTimer;
			cpuDireness--;
			if (cpuDireness < 0) {
				cpuDireness = 0;
			}
			else {
				audio_log::debug("direness:  {}"_f, cpuDireness);
			}
		}
	}

	cullVoices(bypassCulling);
}

// MIDI, CV and gate output timing. Everything sent while a render window is finalized or rendered is stamped with
// where the playhead is in the window (libdeluge/timed_output.h): the board sends it when the codec plays that frame.
// Between renders, MIDI is stamped with the end of the last window, and CV and gates go at once.
namespace {
/// The current render window's first sample, as an offset into the BSP's block
uint32_t windowRenderOffset = 0;
/// See AudioEngine::cvGateStamp()
uint32_t cvGateStamp_ = DELUGE_STAMP_NOW;

/// Output sent from now on goes out when the playhead reaches this offset in the current render window
void setOutputStampAtWindowOffset(int32_t offset) {
	uint32_t stamp = deluge_audio_render_offset_to_stamp(windowRenderOffset + static_cast<uint32_t>(offset));
	midiEngine.setOutputStamp(stamp);
	cvGateStamp_ = stamp;
}

/// A render window begins `offsetInBlock` samples into the BSP's block
void startWindow(uint32_t offsetInBlock) {
	windowRenderOffset = offsetInBlock;
	// From here on, output goes when the playhead reaches the start of this window, until a clock tick in the window
	// moves that along
	setOutputStampAtWindowOffset(0);
}

/// A render window of `numSamples` has been rendered. MIDI sent before the next one (live playing, an external
/// sequencer) goes at its end; CV and gates go at once.
void endWindowOutputs(size_t numSamples) {
	setOutputStampAtWindowOffset(static_cast<int32_t>(numSamples));
	cvGateStamp_ = DELUGE_STAMP_NOW;
}

/// When not rendering in real time there's no playhead to schedule against, so everything goes at once
void useImmediateOutputStamps() {
	midiEngine.setOutputStamp(DELUGE_STAMP_NOW);
	cvGateStamp_ = DELUGE_STAMP_NOW;
}
} // namespace

uint32_t cvGateStamp() {
	return cvGateStamp_;
}

/// The output stage's volume while no song is current, Q27: the master's, as a song master's filters start.
constexpr int32_t kMasterVolumeWithoutSong = deluge::effects::kMasterVolume.raw();

/// @brief The current song's master over @p renderingBuffer: its half before the reverb with @p master (noting a send
/// to the reverb), then @p between (which renders the reverb, and the sample preview, and returns the half after's
/// inputs, or nothing to skip that half), then that half. The output stage's volume is unity after it; without it, it
/// is left as it was.
template <typename Between>
void renderMaster(std::span<StereoSample> renderingBuffer, const deluge::effects::MasterChainInputs& master,
                  Between&& between) {
	const auto profiled = deluge::profile::audio::span("master"_f);
	bool post = false;
	auto tracked = [&](bool sent) -> std::optional<deluge::effects::MasterPostInputs> {
		if (sent) {
			timeThereWasLastSomeReverb = audioSampleTimer; // the reverb renders only within a while of a send
		}
		std::optional<deluge::effects::MasterPostInputs> inputs = between();
		post = inputs.has_value();
		return inputs;
	};
	currentSong->live.master_channel.chain().render(renderingBuffer, master,
	                                                {reverbMemory.data(), renderingBuffer.size()}, tracked);
	if (post) {
		masterVolumeAdjustmentL = std::numeric_limits<int32_t>::max();
		masterVolumeAdjustmentR = std::numeric_limits<int32_t>::max();
	}
}
void renderSamplePreview(size_t numSamples);
void renderReverb(size_t numSamples);
void tickSongFinalizeWindows(size_t& numSamples);

namespace {

/// @brief What a window's render does differently live and in a stem export: the stages it includes and the sinks
/// around the shared render.
/// @details Plain function pointers: every sink reads the engine's globals, so nothing is captured and nothing can
/// dangle.
struct WindowSinks {
	bool song_fx;                 ///< The reverb and the master's post stage render.
	bool sample_preview;          ///< The sample preview renders.
	bool immediate_output_stamps; ///< Events the window emits are stamped now (an offline export's).
	/// The window just rendered, before it is measured. Live: the metronome. Stem export: the recorder feed.
	void (*before_measure)(std::span<StereoSample> window);
	/// After the measure. Live: monitoring and a hop's culling bypass. Stem export: no monitoring.
	void (*after_measure)();
};

WindowSinks liveSinks();
WindowSinks stemExportSinks();
void stepWindow(size_t& numSamples, const WindowSinks& sinks);

} // namespace

static uint32_t outputStage(DelugeStereoSample* out, uint32_t produced, uint32_t frames);

/// The application's single audio entry point, called by the BSP render driver
/// (see <libdeluge/app.h> / <libdeluge/audio_io.h>). Renders exactly `frames`
/// stereo samples into the BSP's `out` block, sub-dividing internally so render
/// windows still end exactly on sequencer events; `in` holds the `frames` input
/// samples aligned with `out`. The window-length policy (how `frames` is
/// chosen) is the board's: on RZ/A1L it stays the DMA-polled variable window.
/// See <libdeluge/app.h>: a block the board chose not to render still runs the render's block-start lifetime step, so
/// objects handed to the render are let go of and freed on schedule.
extern "C" void deluge_app_render_skipped(void) noexcept {
	try {
		// The render's own work, excluded like a rendered block (see deluge_app_render()).
		AudioExcludedSection render_block;
#if defined(DELUGE_HOST)
		deluge::playback::RenderBlockStackWatch stackWatch;
		deluge::playback::RenderBlockInteractionWatch interactionWatch;
#endif
		renderRetirementStep();
		takeRecorderRequests();
	} catch (...) {
		// Nothing to report to: whatever this step did not let go of stays retired, and the next block's step takes it.
	}
}

/// The body of deluge_app_render(), which catches whatever it throws. `platformCycles` is what the platform spent on
/// the last block's ports outside the render, which the voice budget counts with the render's own.
static void renderAppBlock(const DelugeStereoSample* in, DelugeStereoSample* out, uint32_t frames,
                           uint32_t platformCycles) {
	// The whole block is one AudioExcludedSection. On the device this is free: the render runs on the audio tier, which
	// nothing preempts, so it never masks. On host the render is a thread like any other, and this is what gives it
	// the device's guarantee: an interaction-tier structural edit to a container the render walks (each runs in its
	// own section) and a render block never overlap.
	AudioExcludedSection render_block;
#if defined(DELUGE_HOST)
	// For the harness: whether this block changed the gold knobs' render-visible words, or other state only the
	// interaction tier may write.
	deluge::playback::RenderBlockStackWatch stackWatch;
	deluge::playback::RenderBlockInteractionWatch interactionWatch;
#endif
	// The caller is the render tier for the block: onRenderTier() reads it, and the host counts the render's heap
	// allocations by it (it must make none).
	deluge::memory::RenderBlock renderBlock;
	const auto profiled = deluge::profile::audio::span("block"_f);
	const uint32_t blockStart = deluge_cycle_count();
	static double last_call_time = getSystemTime();
	double current_time = getSystemTime();
	// Two of the board's blocks: the render runs once a block, so a longer gap means the audio tier was held off
	// (one block's jitter is normal and stays quiet).
	const double lateGap = 2.0 * static_cast<double>(deluge_audio_block_frames()) / kSampleRate;
	if (current_time - last_call_time > lateGap) {
		// More than two blocks since the last render: something held the audio tier off. `frames` is logged
		// alongside so a capture shows the block size the gap is measured against.
		//
		// RATE-LIMITED to once a second, reporting how many it swallowed. Unthrottled this fires on EVERY
		// render call once the engine falls behind, which made it three problems at once: formatting and
		// pushing thousands of lines a second costs real time on the audio path, so the warning helped
		// cause the condition it reports; it exhausted a 10000-line RTT capture within ten seconds, so no
		// later event could be observed at all; and it turned every latency figure into a measurement of
		// the logging rather than of the engine. A diagnostic that changes what it measures is worse than
		// none.
		static double lastWarnTime = 0.;
		static uint32_t suppressedWarnings = 0;
		if (current_time - lastWarnTime >= 1.0) {
			audio_log::debug("Audio routine latency high: {}ms frames={} (+{} more in the last second)"_f,
			                 (current_time - last_call_time) * 1000., (int)frames, (int)suppressedWarnings);
			lastWarnTime = current_time;
			suppressedWarnings = 0;
		}
		else {
			suppressedWarnings++;
		}
	}
	last_call_time = current_time;

	// At this point, there may be MIDI, including clocks, waiting to be sent.

	checkStack("AudioDriver::routine");

	fillInputRing(in, frames);
	// The USB input, at the same place in its own ring
	usb_audio::fillInputRing(getInputReadPos(AudioInputChannel::USB), frames);

	// A new block: advance the lifetime epoch, then let go of everything retired since the last one -- before any
	// walk below can reach it.
	renderRetirementStep();
	// The recorders the interaction tier has built or let go of since the last block, before any is fed
	takeRecorderRequests();
	// The last pass's batch, whole, before anything this block plays reads it: its rows, lists and tracks together
	if (currentSong != nullptr) {
		currentSong->live.rows.take(*currentSong);
	}
#ifdef DELUGE_HOST
	// The published topology snapshot, held to the lists this block walks
	if (currentSong != nullptr) {
		deluge::model::check_topology_shadow(*currentSong);
		const deluge::RenderReadProbe on_purpose; // the check holds the tables to the model, so it reads the model
		deluge::model::check_track_shadow(*currentSong);
	}
#endif

	bool offline = stemExport.processStarted && stemExport.renderOffline;

	if (!offline) {
		startWindow(0);
		setDireness();
	}

	uint32_t produced = 0;
	while (produced < frames) {

		// First drain anything already rendered through the output stage (the
		// previous sub-window; during offline export, the export loop's block).
		if (renderingBufferOutputPos != renderingBufferOutputEnd) {
			produced += outputStage(out, produced, frames);
			continue;
		}

		// During offline stem export the export loop in routine() does the
		// rendering; just keep the codec fed (it mutes on sustained zeros) and
		// keep the input cursor pairing intact.
		if (offline) {
			for (uint32_t i = produced; i < frames; i++) {
				out[i].l = (int32_t)((i - produced) % 2);
				out[i].r = (int32_t)((i - produced) % 2);
			}
			advanceInputRingPos(frames - produced);
			produced = frames;
			break;
		}

		// Render the next sub-window, ending exactly at the next sequencer
		// event (tickSongFinalizeWindows may shorten it).
		if (produced != 0) {
			startWindow(produced);
		}

		size_t numSamples = frames - produced;
		stepWindow(numSamples, liveSinks());

		endWindowOutputs(numSamples);

		sideChainHitPending = 0;
		audioSampleTimer += numSamples;

		// Once the codec has had time to settle after power-on and monitoring has faded in, allow full input
		// monitoring. Latches true and stays true, so audioSampleTimer wrapping around can't mute monitoring again.
		inputMonitor.advance_time(audioSampleTimer);
	}

	if (!offline) {
		voiceBudget.end_block(deluge_cycle_count() - blockStart + platformCycles);
	}

	bypassCulling = false;

	// Periodic loader-instrumentation dump. Every ~2 s of audio time: an integer compare on the
	// render path, and a print two orders of magnitude rarer than the renders themselves.
	//
	// Stats are RESET after each dump so the maxima are PER-INTERVAL. Cumulative maxima proved
	// misleading — a chunk left enqueued across an idle gap reported a 79-second "latency".
	//
	// What these numbers are for (all measured 2026-08-16, see the storage-execution-model design's
	// Appendix C): `wait` vs `fill` splits a streaming chunk's service latency into the fill task's
	// scheduling delay (mean 35 ms) versus the card (mean 5.6 ms) — 35 ms is the number the
	// storage-tier scheduling work has to beat. `depth` is the tripwire for ordering ever mattering
	// (mean 1.19 today: nothing to order). `scans` guards the chunk-table indexes against a
	// regression back to the O(table) walks they replaced.
#if !DELUGE_STREAM_BENCH // The benchmark zeroes and reads these itself, per phase.
	{
		static uint32_t lastLoaderDumpTime = 0;
		if (audioSampleTimer - lastLoaderDumpTime >= 44100u * 2u) {
			lastLoaderDumpTime = audioSampleTimer;
			DelugeResource* mgr = deluge_streaming_resource_manager();
			if (mgr != nullptr) {
				DelugeResourceStats st{};
				deluge_resource_stats(mgr, &st);
				if (st.queue_wait_samples != 0u || st.loader_depth_polls != 0u) {
					audio_log::debug(
					    "loader wait: n {} mean {} max {} | fill: n {} mean {} max {} (frames)"_f,
					    (int32_t)st.queue_wait_samples,
					    (int32_t)(st.queue_wait_samples != 0u ? st.queue_wait_total / st.queue_wait_samples : 0u),
					    (int32_t)st.queue_wait_max, (int32_t)st.fill_samples,
					    (int32_t)(st.fill_samples != 0u ? st.fill_total / st.fill_samples : 0u), (int32_t)st.fill_max);
					audio_log::debug(
					    "loader depth: polls {} mean_x100 {} max {} | scans: resident {}/{} ptr {}/{}"_f,
					    (int32_t)st.loader_depth_polls,
					    (int32_t)(st.loader_depth_polls != 0u ? (st.loader_depth_total * 100u) / st.loader_depth_polls
						                                      : 0u),
					    (int32_t)st.loader_depth_max, (int32_t)st.scan_resident_calls, (int32_t)st.scan_resident_slots,
					    (int32_t)st.scan_ptr_calls, (int32_t)st.scan_ptr_slots);
				}
				deluge_resource_stats_reset(mgr); // per-interval, not cumulative (see above)
			}
		}
	}
#endif
}

extern "C" void deluge_app_render(DelugeAudioBlock* block) noexcept {
	DelugeAudioPort& codec = block->ports[DELUGE_PORT_CODEC];
	const DelugeStereoSample* in = codec.in_pairs != 0 ? codec.in[0] : nullptr;
	DelugeStereoSample* out = codec.out_pairs != 0 ? codec.out[0] : nullptr;
	// An offline export renders at its own pace: the USB port is left out of it, silent both ways.
	bool const offline = stemExport.processStarted && stemExport.renderOffline;
	usb_audio::beginBlock(&block->ports[DELUGE_PORT_USB], block->frames, offline);
	if (out != nullptr) {
		codec.out_silent &= ~1u;
	}
	try {
		renderAppBlock(in, out, block->frames, block->platform_cycles);
	} catch (...) {
		// The render must not throw (it must not even allocate); if it does, this block is silence rather than an
		// unwind out of the BSP's render driver. A port with no output pair has no block to silence.
		if (out != nullptr) {
			memset(out, 0, block->frames * sizeof(DelugeStereoSample));
		}
		block->ports[DELUGE_PORT_USB].out_silent = ~0u;
	}
	usb_audio::beginBlock(nullptr, 0, false);
}

extern "C" bool deluge_app_audio_tick() noexcept {
	try {
		return AudioEngine::routine_task();
	} catch (...) {
		// routine()'s re-entry guard clears on unwind, so the next tick renders; this one rendered nothing.
		return false;
	}
}

int32_t* getInputBufferStart(AudioInputChannel channel) {
	return (channel == AudioInputChannel::USB) ? usb_audio::getInputRingStart() : inputRingStart();
}

int32_t* getInputBufferEnd(AudioInputChannel channel) {
	return (channel == AudioInputChannel::USB) ? usb_audio::getInputRingEnd() : inputRingEnd();
}

int32_t* getInputReadPos(AudioInputChannel channel) {
	auto* codecPos = reinterpret_cast<int32_t*>(inputRingPos);
	return (channel == AudioInputChannel::USB) ? usb_audio::getInputRingStart() + (codecPos - inputRingStart())
	                                           : codecPos;
}

namespace {

/// The song's post-FX volume as the metronome takes it: the song volume param's final value, halved; unity with no
/// song.
deluge::dsp::Q<27> metronomeVolumePostFx() {
	if (currentSong == nullptr) {
		return deluge::dsp::q<27>(1.0); // playback triggers the click only with a song, so this is defensive
	}
	const deluge::players::ManagerReads manager{currentSong->paramManager}; // what plays: the song's track player
	return deluge::model::volume_from_knob(
	    currentSong->reads(manager).knob(deluge::bridge::unpatchedIndex(deluge::host::chains::param::kVolume)));
}

} // namespace

namespace {

/// @brief Render the window of @p numSamples into renderingMemory: the song and its master, the reverb, the preview,
/// each as @p sinks includes it; the sinks; the level; and the window handed to the output.
void renderWindow(size_t numSamples, const WindowSinks& sinks) {
	std::span renderingBuffer{renderingMemory.data(), numSamples};
	std::span reverbBuffer{reverbMemory.data(), numSamples};

	memset(&renderingMemory, 0, renderingBuffer.size_bytes());
	std::ranges::fill(reverbBuffer, deluge::dsp::Q<31>{});

	if (sideChainHitPending != 0) {
		timeLastSideChainHit = audioSampleTimer;
		sizeLastSideChainHit = sideChainHitPending;
	}

	g_hopBudget.new_routine();
	usbInputMonitoredByTrack = false;
	// The watched sound's engine view: the list taken now, the record filled as the song renders, published below
	deluge::processing::begin_engine_view_block();

	// Render audio for song: its outputs, then its master around the reverb and the sample preview; without the song's
	// effects, only the master's half before the reverb.
	if (currentSong != nullptr) {
		const deluge::effects::MasterChainInputs master =
		    currentSong->renderAudio(renderingBuffer, reverbBuffer.data(), sideChainHitPending);
		renderMaster(renderingBuffer, master, [&]() -> std::optional<deluge::effects::MasterPostInputs> {
			if (!sinks.song_fx) {
				return std::nullopt;
			}
			renderReverb(numSamples);
			if (sinks.sample_preview) {
				renderSamplePreview(numSamples);
			}
			return deluge::model::masterPostInputs(*currentSong);
		});
	}
	else {
		if (sinks.song_fx) {
			renderReverb(numSamples);
		}
		if (sinks.sample_preview) {
			renderSamplePreview(numSamples);
		}
		if (sinks.song_fx) {
			masterVolumeAdjustmentL = kMasterVolumeWithoutSong;
			masterVolumeAdjustmentR = kMasterVolumeWithoutSong;
		}
	}
	deluge::processing::end_engine_view_block();

	sinks.before_measure(renderingBuffer);

	approxRMSLevel = envelopeFollower.measure(renderingBuffer);

	sinks.after_measure();

	renderingBufferOutputPos = renderingMemory.data();
	renderingBufferOutputEnd = renderingMemory.data() + numSamples;
}

WindowSinks liveSinks() {
	return {.song_fx = true,
	        .sample_preview = true,
	        .immediate_output_stamps = false,
	        .before_measure = [](std::span<StereoSample> window) { metronome.render(window, metronomeVolumePostFx()); },
	        .after_measure =
	            [] {
		            setMonitoringMode();
		            // A hop sets the culling bypass where the legacy set it (the block clears it before setDireness
		            // reads it)
		            bypassCulling = bypassCulling || g_hopBudget.culling_bypassed;
	            }};
}

WindowSinks stemExportSinks() {
	return {
	    .song_fx = stemExport.includeSongFX,
	    .sample_preview = false,
	    .immediate_output_stamps = true,
	    // Feed the just-rendered block to the offline stem recorder. Two recorder channels reach the offline path:
	    // OFFLINE_OUTPUT (a MIXDOWN with song FX — post-FX master) and MIX (per-instrument TRACK / FX-less export —
	    // the pre-song-FX mix, which here is just the one un-muted instrument). Both want the window; only the FX
	    // stage differs. Without feeding the MIX recorder, a TRACK export's recorder never reaches its loop-end,
	    // never finalises (recordingSource stays MIX), and the export loops forever rendering silence past the
	    // arrangement end.
	    .before_measure =
	        [](std::span<StereoSample> window) {
		        SampleRecorder* recorder = foregroundRecorderPtr;
		        if (recorder != nullptr && recorder->attached()
		            && (recorder->mode == AudioInputChannel::OFFLINE_OUTPUT || recorder->mode == AudioInputChannel::MIX)
		            // continue feeding audio if we're not finished recording
		            && recorder->status < RecorderStatus::FINISHED_CAPTURING_BUT_STILL_WRITING) {
			        recorder->feedAudio(window, true);
		        }
	        },
	    .after_measure = [] { inputMonitor.decide({}); }};
}

/// @brief One window: the song's recorded values and players, its finalize ticks (which may shorten @p numSamples to
/// end at the next sequencer event), then the render.
void stepWindow(size_t& numSamples, const WindowSinks& sinks) {
	if (currentSong != nullptr) {
		deluge::modulation::applyRecordEvents(*currentSong);
		const uint32_t playersStart = deluge::render_stats::cycles();
		{
			const auto profiled = deluge::profile::audio::span("players"_f);
			deluge::players::playBlock(*currentSong);
		}
		if constexpr (deluge::render_stats::kCompiled) {
			deluge::render_stats::players(deluge::render_stats::cycles() - playersStart);
		}
	}
	if (sinks.immediate_output_stamps) {
		useImmediateOutputStamps();
	}
	tickSongFinalizeWindows(numSamples);

	numSamplesLastTime = numSamples;
	renderWindow(numSamples, sinks);
}

} // namespace

void tickSongFinalizeWindows(size_t& numSamples) {
	// If a timer-tick is due during or directly after this window of audio samples (and playback is not still being
	// set up)...
	if (playbackHandler.isEitherClockActive() && !playbackHandler.ticksHeld()) {

startAgain:
		int32_t nextTickType = 0;
		uint32_t timeNextTick = audioSampleTimer + 9999;

		if (playbackHandler.isInternalClockActive()) {
			timeNextTick = playbackHandler.timeNextTimerTickBig >> 32;
			nextTickType = TICK_TYPE_TIMER;
		}

		// Or if a swung tick is scheduled sooner...
		if (playbackHandler.swungTickScheduled
		    && (int32_t)(playbackHandler.scheduledSwungTickTime - timeNextTick) < 0) {
			timeNextTick = playbackHandler.scheduledSwungTickTime;
			nextTickType = TICK_TYPE_SWUNG;
		}

		int32_t timeTilNextTick = timeNextTick - audioSampleTimer;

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

			// What those sent goes at the start of the window, the stamp output carries until a clock tick moves it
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
						// The clock's edge goes at its point in the window; what follows keeps the window's stamp
						uint32_t midiStamp = midiEngine.outputStamp();
						uint32_t cvGate = cvGateStamp_;
						setOutputStampAtWindowOffset(timeTilTriggerClockOutTick);
						playbackHandler.doTriggerClockOutTick();
						midiEngine.setOutputStamp(midiStamp);
						cvGateStamp_ = cvGate;
						playbackHandler.scheduleTriggerClockOutTick(); // Schedules another one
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
						// The clock, and any MIDI after it (it's sent in order), is due at this point in the window;
						// CV and gates keep the window's stamp
						uint32_t cvGate = cvGateStamp_;
						setOutputStampAtWindowOffset(timeTilMIDIClockOutTick);
						cvGateStamp_ = cvGate;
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
/// About where the whole mix's level used to keep the reverb running (approxRMSLevel above 9, a mean of e^9), so a tail
/// on its own rings at least as long as it did; held 0.5 s past the last block above it, so a quiet moment in the tail
/// cannot cut it (main #5385).
constexpr deluge::dsp::Q<31> kReverbAudibleLevel = deluge::dsp::q<31>(0x1p-18); // 8192 as a Q31 word
constexpr uint32_t kReverbAudibleHoldSamples = kSampleRate / 2;
} // namespace

void renderReverb(size_t numSamples) {
	std::span renderingBuffer{renderingMemory.data(), numSamples};
	std::span reverbBuffer{reverbMemory.data(), numSamples};

	playPendingReverbKnobs();
	if (currentSong && mustUpdateReverbParamsBeforeNextRender.exchange(false, std::memory_order_acq_rel)) {
		updateReverbParams();
	}

	// The return's duck advances whether or not the reverb renders this block. The tick inverse is read only while it
	// ducks: between songs there is no tempo to read.
	const uint32_t tickInverse = reverb.return_ducks() ? playbackHandler.getTimePerInternalTickInverse() : 0;
	const deluge::dsp::Q<31> reverbOutputVolume =
	    // The engine's pending hit is a Q31 word.
	    reverb.return_level(numSamples, deluge::dsp::Q<31>::from_raw(sideChainHitPending), reverbSidechainSettings,
		                    tickInverse);

	// Run the reverb for 12 seconds after anything was last sent to it, and after that for as long as its own output
	// is still audible. Not the whole mix's level, which includes the dry sound, and so kept a reverb nothing sends to
	// running whenever anything played (main #5385).
	bool reverbOn = ((uint32_t)(audioSampleTimer - timeThereWasLastSomeReverb) < kSampleRate * 12);
	reverbOn |= reverbRunning && ((uint32_t)(audioSampleTimer - timeReverbLastAudible) < kReverbAudibleHoldSamples);

	if (!reverbOn) {
		if (reverbRunning) {
			reverb.clear(); // otherwise the tail left in its memory plays when it next starts
			reverbRunning = false;
		}
		return;
	}
	if (!reverbRunning) {
		reverbRunning = true;
		timeReverbLastAudible = audioSampleTimer;
	}

	deluge::dsp::Q<31> reverbAmplitudeL = reverbOutputVolume;
	deluge::dsp::Q<31> reverbAmplitudeR = reverbOutputVolume;
	if (renderInStereo && reverbPan != 0) {
		// The song's reverb pan setting is a Q31 word. The Q30 pan amplitudes times the output volume, Q29, moved to
		// Q31
		using deluge::dsp::Q;
		const deluge::dsp::fixed::PanAmplitudes amplitudes =
		    deluge::dsp::fixed::pan_amplitudes(Q<31>::from_raw(reverbPan));
		reverbAmplitudeL = mul_as_wrap<Q<31>>(amplitudes.left, reverbOutputVolume);
		reverbAmplitudeR = mul_as_wrap<Q<31>>(amplitudes.right, reverbOutputVolume);
	}

	// Render the reverb on its own, then mix it into the main render. The models add their output with wrapping adds,
	// so this gives exactly what rendering it straight into the main buffer did.
	std::span reverbOutput{reverbOutputMemory.data(), numSamples};
	std::ranges::fill(reverbOutput, deluge::dsp::StereoSample{});
	reverb.render(reverbOutput, reverbBuffer, reverbAmplitudeL, reverbAmplitudeR);
	if (deluge::dsp::fixed::mix_in_peak(reverbOutput, renderingBuffer) > kReverbAudibleLevel) {
		timeReverbLastAudible = audioSampleTimer;
	}
}
void renderSamplePreview(size_t numSamples) { // Previewing sample
	std::span renderingBuffer{renderingMemory.data(), numSamples};
	std::span reverbBuffer{reverbMemory.data(), numSamples};

	if (deluge::gui::ui::samplePreviewUIOpen()) {
		if (!sampleForPreview->player().bound()) {
			deluge::players::noteManagerRead(deluge::players::ManagerReadSite::Preview); // its manager's values, then
		}

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* modelStack = setupModelStackWithThreeMainThingsButNoNoteRow(
		    modelStackMemory, currentSong, sampleForPreview, NULL, paramManagerForSamplePreview);

		sampleForPreview->render(modelStack, renderingBuffer, reverbBuffer.data(), sideChainHitPending);
	}
}
void setMonitoringMode() {
	// **The read half of the foreground-recording seam, and the fence below is the other end of
	// `setForegroundRecording`'s** (`audio_engine.h`, and the writer a few lines down). This
	// function runs from `renderAudio` on the priority-0 audio task, which the Rust scheduler routes
	// onto the preemptive SGI interrupt-executor -- so it can land between the writer's two stores,
	// and it must not re-read either member afterwards. Both are loaded exactly once, channel first,
	// with an `acquire` signal fence pairing the writer's `release`:
	//
	//   publish: recorder = r; [release]; recordingSource = src;
	//   clear:   recordingSource = NONE; [release]; recorder = nullptr;
	//   read:    src = recordingSource; [acquire]; rec = recorder;
	//
	// so a reader that saw the channel naming a live capture has already been able to see the
	// pointer that was published before it, and only a reader that saw such a channel dereferences
	// the pointer: one that sees the cleared channel may still load the old pointer, which is why the
	// line-input queries below are asked only for a capturing channel.
	//
	// `std::atomic_signal_fence`, not `atomic_thread_fence`, and no `dmb`, for the writer's reason:
	// the two contexts are a handler and a thread on the SAME core, so what can reorder these
	// dependency-free loads is the compiler. It emits no instructions.
	const AudioInputChannel recordingSource = foregroundSource;
	std::atomic_signal_fence(std::memory_order_acquire);
	SampleRecorder* const recorder = foregroundRecorderPtr;
	const bool capturing =
	    recorder != nullptr
	    && (recordingSource == AudioInputChannel::STEREO || recordingSource == AudioInputChannel::LEFT);
	inputMonitor.decide({
	    .source = recordingSource,
	    .mode = inputMonitoringMode,
	    .usb_direct_monitoring = usb_audio::directMonitoring,
	    .line_in = lineInPluggedIn,
	    .headphones = headphonesPluggedIn,
	    .mic = micPluggedIn,
	    .recorder = recorder != nullptr,
	    .looks_differential = capturing && recorder->inputLooksDifferential(),
	    .no_right_channel = capturing && recorder->inputHasNoRightChannel(),
	});
}

// The foreground-recording seam: the one writer of the pair `setMonitoringMode()` above, and the
// other subsystems, read. See the doc comment on these in audio_engine.h.
void setForegroundRecording(SampleRecorder* recorder, AudioInputChannel source) {
	// The invariant, and the two fences that hold it: **the pointer's visible window strictly
	// contains the channel's.** Publishing writes the pointer first; clearing writes the channel
	// first. Either way a reader that finds the channel naming a live capture has already been
	// able to see a non-null recorder, so `setMonitoringMode`'s branch can never dereference a
	// pointer that is about to be freed.
	//
	// `std::atomic_signal_fence` and not `atomic_thread_fence`, and no `dmb`: the reader is
	// `setMonitoringMode()` called from `renderAudio`, i.e. the priority-0 audio task, which the
	// Rust scheduler routes onto the preemptive SGI interrupt-executor (`src/platform/device/src/scheduler.rs`)
	// -- a handler on the SAME core.
	// A PE observes its own memory accesses in program order and exception entry is a context
	// synchronisation point, so no hardware barrier is needed; what can reorder two plain,
	// dependency-free stores is the COMPILER, and a signal fence is exactly the "ordered against a
	// handler that interrupts this thread" tool. It emits no instructions.
	//
	// The house convention for state genuinely shared with the audio side is `std::atomic`
	// (`SampleRecorder::status`, `AudioEngine::cull_alert_pending`, both with their reasoning at
	// the declaration). These two stay plain because every write goes through this function, whose
	// fences give the pair the ordering it needs.
	if (source > AudioInputChannel::NONE) {
		foregroundRecorderPtr = recorder;
		std::atomic_signal_fence(std::memory_order_release);
		foregroundSource = source;
	}
	else {
		foregroundSource = source;
		std::atomic_signal_fence(std::memory_order_release);
		foregroundRecorderPtr = recorder;
		// A MIDI next song held back while an input take ran (`PlaybackHandler::tryGlobalMIDICommands`) goes now that
		// the take is over: its job runs only on request.
		if (playbackHandler.nextSongPending_) {
			deluge::runtime::appLoop.request(playbackHandler.slowJob);
		}
	}
}

AudioInputChannel foregroundRecordingSource() {
	return foregroundSource;
}

SampleRecorder* foregroundRecorder() {
	return foregroundRecorderPtr;
}

bool routine_task() {
	// An offline export owns the rendering: it drives routine() itself, as fast as it can, and the
	// block count per call is what decides how rendering interleaves with the cluster loader and the
	// recorder's write-out. A second, tier-paced caller rendering into the same recorder changes that
	// interleaving and so changes the exported audio.
	if (stemExport.renderingOffline()) {
		return false;
	}
	if (audioTicksHeld()) {
		return false;
	}
	return routine() > 0;
}

namespace {
/// The hold depth: how many AudioTickHolds are alive.
std::atomic<uint32_t> tickHoldDepth{0};

/// Whether routine() is running. The audio tier runs it, and so does the interaction tier at boot (runRoutine()) and
/// for an offline export; the host runs those tiers on separate threads, hence the atomic.
std::atomic<bool> inRoutine{false};

/// Sets inRoutine for its scope, and clears it on unwind too: left set, every later tick would return at once.
struct InRoutineGuard {
	InRoutineGuard() { inRoutine.store(true, std::memory_order_relaxed); }
	~InRoutineGuard() { inRoutine.store(false, std::memory_order_relaxed); }
	InRoutineGuard(const InRoutineGuard&) = delete;
	InRoutineGuard& operator=(const InRoutineGuard&) = delete;
};

#ifdef DELUGE_HOST
void (*routineInjection)() = nullptr;
#endif
} // namespace

AudioTickHold::AudioTickHold() {
	tickHoldDepth.fetch_add(1, std::memory_order_acq_rel);
	// Wait out a render block already in flight: the section cannot begin until it ends.
	{ AudioExcludedSection drain; }
}

AudioTickHold::~AudioTickHold() {
	tickHoldDepth.fetch_sub(1, std::memory_order_release);
}

bool audioTicksHeld() noexcept {
	return tickHoldDepth.load(std::memory_order_acquire) != 0;
}

bool audioBusy() noexcept {
	return deluge_in_audio_context() || audioTicksHeld();
}

#ifdef DELUGE_HOST
void setRoutineInjection(void (*hook)()) {
	routineInjection = hook;
}
#endif

uint32_t routine() {

	if (inRoutine.load(std::memory_order_relaxed) || audioTicksHeld()) {
		return 0; // Prevents this from being called again from inside any e.g. memory allocation routines that get
		          // called from within this!
	}

	InRoutineGuard guard;

#ifdef DELUGE_HOST
	if (void (*hook)() = std::exchange(routineInjection, nullptr); hook != nullptr) {
		hook();
	}
#endif

#if MEM_GUARD
	// Periodically validate the whole heap from a safe point. inRoutine guards against re-entry, and
	// checkEverythingOk excludes every other context's heap step for its walk, so the boundary tags are stable
	// while it reads them.
	static uint32_t memGuardWalkCountdown = MEM_GUARD_WALK_INTERVAL;
	if (--memGuardWalkCountdown == 0) {
		memGuardWalkCountdown = MEM_GUARD_WALK_INTERVAL;
		GeneralMemoryAllocator::get().checkEverythingOk("periodic walk");
	}
#endif

	uint32_t renders = 0;
	if (!stemExport.processStarted || (stemExport.processStarted && !stemExport.renderOffline)) {
		// The BSP renders the fixed blocks its queue is missing, calling deluge_app_render() once per block.
		renders = deluge_audio_drive();
	}
	else {
		// An offline render is by definition NOT paced by real time, so the work done per
		// audioRoutine call must never be bounded by the wall clock: the block count per call
		// must not depend on host speed, host load, or how long the work inside each iteration
		// happens to take. That count decides how rendering interleaves with the cluster loader,
		// the SD routine and the recorder's cluster write-out, which decides eviction and
		// underrun behaviour, which changes the rendered audio -- fragile enough that adding a
		// bare fprintf to an unrelated translation unit could tip a call's block count and flip a
		// fixture's rendered payload.
		//
		// So the batch is bounded by a fixed block count. Do not reintroduce any time-based bound
		// here (the real-time branch above is the one that legitimately paces off the clock).
		//
		// The batch is still a batch - the point of looping is to amortise the surrounding
		// machinery (the loader pump and the slow/recorder routines run between audioRoutine
		// calls, see StemExport::renderWait) rather than pay it per 32 frames. The size is one
		// output-buffer quantum, SSI_TX_BUFFER_NUM_SAMPLES frames: the same amount of audio the
		// real-time path produces per driver pass, so the offline cadence matches the one the rest
		// of the engine is built around - and now it is identical on every host and on the device.
		constexpr size_t kOfflineFramesPerBlock = 32;
		constexpr int32_t kOfflineBlocksPerRoutine = SSI_TX_BUFFER_NUM_SAMPLES / kOfflineFramesPerBlock;
		for (int32_t block = 0; block < kOfflineBlocksPerRoutine; ++block) {
			size_t numSamples = kOfflineFramesPerBlock;
			{
				// The interaction tier runs this block's render work, as deluge_app_render's block holds it: the
				// recorded values, the ticks and the render. It is the render tier while it does.
				deluge::memory::RenderBlock renderBlock;
				{
					// The recorders built or let go of since the last block, as a live block takes them: the live
					// render may run beside the export, so this holds it out while it does
					AudioExcludedSection recorderRequests;
					takeRecorderRequests();
				}
				if (currentSong != nullptr) {
					currentSong->live.rows.take(
					    *currentSong); // each offline block takes the last pass's batch, as a live one
				}
				stepWindow(numSamples, stemExportSinks());
			}
			sideChainHitPending = 0;
			audioSampleTimer += numSamples;
			// Drains the just-rendered block to any OUTPUT-mode recorder
			// and keeps the DAC fed (deluge_app_render's offline path).
			deluge_audio_drive();

			// Write out the recorder's completed clusters so they can't be stolen. There's no recorder at all
			// between stems, and one that has hit a card error or been aborted (RAM exhaustion) will never
			// advance firstUnwrittenClusterIndex again, because cardRoutine() early-returns in both cases -
			// so bail on those, and bound the loop regardless rather than trusting that list to be complete.
			SampleRecorder* recorder = foregroundRecorderPtr;
			if (recorder != nullptr) {
				// Each call writes at most one cluster, and we don't render (so can't produce new ones) until
				// the drain finishes. The slack covers calls that return without reaching this recorder at all:
				// doRecorderCardRoutines() abandons its traversal whenever a recorder was recently created.
				int32_t callsRemaining = recorder->currentRecordClusterIndex - recorder->firstUnwrittenClusterIndex + 8;

				while (callsRemaining-- > 0) {
					if (recorder->hadCardError || recorder->status >= RecorderStatus::COMPLETE
					    || recorder->firstUnwrittenClusterIndex >= recorder->currentRecordClusterIndex) {
						break;
					}

					doRecorderCardRoutines();

					// doRecorderCardRoutines() can finish and free recorders - don't trust the pointer after it
					if (foregroundRecorderPtr != recorder) {
						break;
					}
				}
			}
		}
	}
	return renders;
}

// Independent white-noise PRNG for the master output dither — deliberately separate from the synth-wide
// getNoise()/synth_noise stream (see the dither call site below). Same LCG recurrence as the synth's Cong, so the
// dither's statistics are unchanged; only its state is private, so dithering can't perturb synth randomness.
[[gnu::always_inline]] inline int32_t outputDither() {
	static uint32_t state = 380116160;
	state = 69069 * state + 1234567;
	return (int32_t)state;
}

// Drain up to `frames - produced` already-rendered samples through the output
// stage — master volume + dither (+ input monitoring) — into the BSP's `out`
// block at `produced`, feeding SampleRecorders along the way and advancing the
// input-ring cursor in lockstep. During offline stem export the DAC gets the
// 0/1 keep-alive pattern instead (it freaks out on sustained zeros) while the
// real post-gain samples still reach OUTPUT-mode recorders. Returns the number
// of samples produced.
static uint32_t outputStage(DelugeStereoSample* out, uint32_t produced, uint32_t frames) {

	// Copy to the output block, and apply heaps of gain too, with clipping
	uint32_t numSamplesOutputted = 0;
	uint32_t maxSamples = frames - produced;

	const std::span<StereoSample> outputBufferForResampling = deluge::render::output_capture();
	StereoSample* __restrict__ renderingBufferOutputPosNow = renderingBufferOutputPos;

	// Monitored input - normally the codec's, but the USB input if that's what we're sampling
	AudioInputChannel const monitoringSource =
	    (foregroundSource == AudioInputChannel::USB) ? AudioInputChannel::USB : AudioInputChannel::STEREO;
	int32_t* __restrict__ inputReadPos = getInputReadPos(monitoringSource);
	int32_t const* const inputBufferEnd = getInputBufferEnd(monitoringSource);

	// Audio from a USB host, mixed straight into the outputs if the user wants - unless it's already coming through
	// an audio track's monitoring. The sampler only monitors it when this is off (setMonitoringMode()). It's added
	// after toUSB is taken, so it isn't sent back to the host, which would echo it
	bool const doUSBDirectMonitoring =
	    usb_audio::directMonitoring && !usbInputMonitoredByTrack && usb_audio::receivingFromHost();
	int32_t const* __restrict__ usbReadPos = getInputReadPos(AudioInputChannel::USB);
	int32_t const* const usbInputEnd = usb_audio::getInputRingEnd();
	bool const doSendToUSB = usb_audio::sendingToHost();
	std::array<StereoSample, SSI_TX_BUFFER_NUM_SAMPLES> toUSB;

	// Or the host might want the line input instead of our output. The internal mic only has a left channel
	bool const sendLineInToUSB = (usb_audio::outputSource == usb_audio::OutputSource::LINE_IN);
	bool const lineInIsMono = !lineInPluggedIn && !micPluggedIn;
	int32_t const* __restrict__ lineInReadPos = getInputReadPos(AudioInputChannel::STEREO);
	int32_t const* const lineInEnd = inputRingEnd();

	bool outputRealAudio = (!stemExport.processStarted || (stemExport.processStarted && !stemExport.renderOffline));
	bool const monitorInput = inputMonitor.on();
	deluge::dsp::fixed::OutputFold const monitorFold = inputMonitor.fold();

	while (renderingBufferOutputPosNow != renderingBufferOutputEnd && numSamplesOutputted < maxSamples) {

		// Here we're going to do something equivalent to a multiply_32x32_rshift32(), but add dithering.
		// Because dithering is good, and also because the annoying codec chip freaks out if it sees the same 0s for
		// too long. The dither draws from its OWN PRNG stream (outputDither), NOT the synth-wide
		// getNoise()/synth_noise: the output stage runs once per output sample — including a load-/timing-dependent
		// number of keep-alive samples — so sharing the stream let that count perturb every synth random draw, making
		// the offline render depend on heap layout (and coupling musical randomness to output-sample count). See
		// docs/dev/overread_hunt.md.
		// Raw: the dithered 64-bit product of the Q31 words and the volumes.
		int64_t lAdjustedBig =
		    (int64_t)renderingBufferOutputPosNow->l.raw() * (int64_t)masterVolumeAdjustmentL + (int64_t)outputDither();
		int64_t rAdjustedBig =
		    (int64_t)renderingBufferOutputPosNow->r.raw() * (int64_t)masterVolumeAdjustmentR + (int64_t)outputDither();

		int32_t lAdjusted = lAdjustedBig >> 32;
		int32_t rAdjusted = rAdjustedBig >> 32;

		if (monitorInput) {
			// The codec's input ring holds raw Q31 words
			const StereoSample monitored =
			    deluge::dsp::fixed::output_monitor_fold(monitorFold,
				                                        {.l = deluge::dsp::Q<31>::from_raw(inputReadPos[0]),
				                                         .r = deluge::dsp::Q<31>::from_raw(inputReadPos[1])},
				                                        AUDIO_OUTPUT_GAIN_DOUBLINGS);
			lAdjusted = deluge::dsp::wrapping_add(lAdjusted, monitored.l.raw()); // the output words, raw
			rAdjusted = deluge::dsp::wrapping_add(rAdjusted, monitored.r.raw());

			inputReadPos += NUM_MONO_INPUT_CHANNELS;
			if (inputReadPos >= inputBufferEnd) {
				inputReadPos -= SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS;
			}
		}

		if (doSendToUSB) {
			if (sendLineInToUSB) {
				// The codec's raw Q31 input words.
				toUSB[numSamplesOutputted].l = deluge::dsp::Q<31>::from_raw(lineInReadPos[0]);
				toUSB[numSamplesOutputted].r = deluge::dsp::Q<31>::from_raw(lineInReadPos[lineInIsMono ? 0 : 1]);
				lineInReadPos += NUM_MONO_INPUT_CHANNELS;
				if (lineInReadPos >= lineInEnd) {
					lineInReadPos -= SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS;
				}
			}
			else {
				toUSB[numSamplesOutputted].l = deluge::dsp::Q<31>::from_raw(output_gain(lAdjusted)); // raw output words
				toUSB[numSamplesOutputted].r = deluge::dsp::Q<31>::from_raw(output_gain(rAdjusted));
			}
		}

		if (doUSBDirectMonitoring) {
			lAdjusted = with_usb_monitor(lAdjusted, usbReadPos[0]);
			rAdjusted = with_usb_monitor(rAdjusted, usbReadPos[1]);
			usbReadPos += NUM_MONO_INPUT_CHANNELS;
			if (usbReadPos >= usbInputEnd) {
				usbReadPos -= SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS;
			}
		}

		// The output words, raw.
		outputBufferForResampling[numSamplesOutputted].l = deluge::dsp::Q<31>::from_raw(output_gain(lAdjusted));
		outputBufferForResampling[numSamplesOutputted].r = deluge::dsp::Q<31>::from_raw(output_gain(rAdjusted));
		if (outputRealAudio) {
			out[produced + numSamplesOutputted].l =
			    outputBufferForResampling[numSamplesOutputted].l.raw(); // the codec frame is raw
			out[produced + numSamplesOutputted].r =
			    outputBufferForResampling[numSamplesOutputted].r.raw(); // the codec frame is raw
		}
		// otherwise output 0 or 1 for silence, the DAC doesn't like all zeroes
		else {
			out[produced + numSamplesOutputted].l = (int32_t)(numSamplesOutputted % 2);
			out[produced + numSamplesOutputted].r = (int32_t)(numSamplesOutputted % 2);
		}

		numSamplesOutputted++;
		++renderingBufferOutputPosNow;
	}

	renderingBufferOutputPos = renderingBufferOutputPosNow; // Write back from __restrict__ pointer to permanent pointer

	if (numSamplesOutputted) {

		if (doSendToUSB) {
			usb_audio::sendToHost(std::span{toUSB}.first(numSamplesOutputted));
		}

		advanceInputRingPos(numSamplesOutputted);

		// Go through each SampleRecorder the render has attached, feeding them audio
		for (SampleRecorder* recorder = recorders.fed(); recorder != nullptr; recorder = recorder->links.feedNext) {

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
				auto const readPos = (uintptr_t)getInputReadPos(recorder->mode);
				uintptr_t stopPos =
				    (readPos < (uintptr_t)recorder->sourcePos) ? (uintptr_t)getInputBufferEnd(recorder->mode) : readPos;

				size_t numSamplesFeedingNow =
				    (stopPos - (uintptr_t)recorder->sourcePos) >> (2 + NUM_MONO_INPUT_CHANNELS_MAGNITUDE);

				// We also enforce a firm limit on how much to feed, to keep things sane. Any remaining will get
				// done next time.
				numSamplesFeedingNow = std::min(numSamplesFeedingNow, size_t{256});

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

	return numSamplesOutputted;
}

void updateReverbParams() {
	// If reverb sidechain on "auto" settings...
	if (reverbSidechainVolume < 0) {

		// Just leave everything as is while the current song's parts are deleted ahead of a swap to a new one
		if (currentSong->soundsDeletedForSwap.load(std::memory_order_acquire)) {
			return;
		}

		// The song's own send starts the search: the sidechain can't duck it, so if nothing sends more, the reverb
		// isn't ducked.
		const deluge::players::ManagerReads songParams{currentSong->paramManager}; // the song's track player plays them
		deluge::model::ReverbCandidate best{
		    .amount = currentSong->reads(songParams)
			              .unpatched(deluge::bridge::unpatchedIndex(deluge::host::chains::param::kReverbAmount))};
		deluge::model::for_each_output(*currentSong, [&](Output& output) { best = output.reverbCandidate(best); });

		deluge::effects::ReturnDuck duck{};
		if (best.found) {
			duck = {.depth = best.duck_depth, .shape = best.duck_shape};
			reverbSidechainSettings.attack = best.rates.attack;
			reverbSidechainSettings.release = best.rates.release;
			reverbSidechainSettings.sync_level = best.rates.sync_level;
		}
		reverb.set_return_duck(duck);
		return;
	}

	// Otherwise, use manually set params for reverb sidechain: the settings' words are the depth (Q29) and shape (Q31)
	reverb.set_return_duck({.depth = deluge::dsp::Q<29>::from_raw(reverbSidechainVolume),
	                        .shape = deluge::dsp::Q<31>::from_raw(reverbSidechainShape)});
}

void registerSideChainHit(int32_t strength) {
	// The hit strengths are Q31 words: Reverb::return_level and Song::renderAudio read the pending hit as one
	sideChainHitPending = deluge::dsp::fixed::combine_hit_strengths(deluge::dsp::Q<31>::from_raw(strength),
	                                                                deluge::dsp::Q<31>::from_raw(sideChainHitPending))
	                          .raw();
}

PreviewVolume PreviewVolume::neutral() {
	return {
	    .volumePostFX = deluge::plugin::find_param(deluge::instruments::classic::params::kParams,
		                                           deluge::instruments::classic::params::kVolumePostFX)
		                    ->default_value,
	    .localVolume = 0,
	    .velocityCableDepth = cableDepthFromPreset(kSampleDrumVelocityCableUserValue),
	    .velocityCablePolarity = PatchCable::getDefaultPolarity(PatchSource::Velocity),
	};
}

void bindPreviewPlayer() {
	// Afresh: a bind to the set it already plays keeps its values, and the levels were written as bases
	deluge::players::bindTo(sampleForPreview->player(), nullptr, false, {}, std::nullopt);
	deluge::players::bindTo(sampleForPreview->player(), paramManagerForSamplePreview, false, {}, std::nullopt);
}

void soundPreview(PreviewVolume const& volume) {
	// Adopt the volume of the instrument / kit-row the sample will be loaded into, so the preview sounds the same
	// before and after selecting it (issue #1591). The song master volume is applied downstream in renderSongFX().
	PatchedParamSet* previewParams = paramManagerForSamplePreview->getPatchedParamSet();
	// As bases, which its player is bound to again below: the preview has no clip, so its player plays its bases
	const auto setLevel = [&](int32_t p, int32_t value) {
		previewParams->params[p].setBase(*previewParams->docForParam(p), previewParams->baselineOf(p), value);
	};
	setLevel(deluge::bridge::patchedIndex(deluge::instruments::classic::params::kVolumePostFX), volume.volumePostFX);
	setLevel(deluge::bridge::patchedIndex(deluge::instruments::classic::params::kVolume), volume.localVolume);

	// setupAsSample() gives the preview drum one patch cable, VELOCITY -> the volume (kVolume), unless it ran out of
	// memory.
	PatchCableSet* previewCables = paramManagerForSamplePreview->getPatchCableSet();
	if (previewCables->numPatchCables != 0) {
		previewCables->patchCables[0].param.setBase(*previewCables->docForParam(0), deluge::project::kUnownedBaseline,
		                                            volume.velocityCableDepth);
		previewCables->setPolarity(0, volume.velocityCablePolarity);
	}

	// The volume post FX (kVolumePostFX) is a Sound-level param with no patch cables on the preview drum, so its final
	// value won't update on its own - recompute it before we note-on. The volume (kVolume) is per-voice and is picked
	// up when the new voice is patched during noteOn().
	// The levels just written, built here and installed where the player is bound afresh: the note-on below plays
	// them, before any batch could carry them
	deluge::modulation::DirectInstall levels;
	(void)levels.build(*paramManagerForSamplePreview);
	{
		AudioExcludedSection section;
		levels.install(deluge::modulation::DirectInstall::Reach::Held);
		bindPreviewPlayer();
	}
	sampleForPreview->recalculatePatchingToParam(
	    deluge::bridge::patchedIndex(deluge::instruments::classic::params::kVolumePostFX),
	    paramManagerForSamplePreview);

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* modelStack = setupModelStackWithThreeMainThingsButNoNoteRow(
	    modelStackMemory, currentSong, sampleForPreview, NULL, paramManagerForSamplePreview);
	// Set before the note-on: the browser may have gone a while without an audio routine call, so the first render
	// after this sees a huge apparent load and culls; and the render, which preempts this caller, would otherwise find
	// the preview's voice cull-eligible as soon as it is published. bypassCulling holds for one render only.
	bypassCulling = true;
	sampleForPreview->Sound::noteOn(modelStack, &sampleForPreview->arpeggiator, kNoteForDrum, zeroMPEValues);
}

void stopAnyPreviewing() {
	sampleForPreview->killAllVoices();
	if (std::ssize(sampleForPreview->sourceResources[0].ranges)) {
		MultisampleRange* range = (MultisampleRange*)sampleForPreview->sourceResources[0].ranges.getElement(0);
		range->sampleHolder.setAudioFile(nullptr);
	}
}

void setReverbModel(deluge::effects::ReverbModel model) {
	if (deluge_in_audio_context() || deluge::memory::inRenderBlock()) {
		// A song swap at a launch: the render itself rebuilds, so it is one tier and needs no section. If it has
		// interrupted the interaction tier's change, that change still owns the buffer: it rebuilds at this model next.
		if (reverb.changing()) {
			reverb.request(model);
			return;
		}
		reverb.begin_change();
		reverb.prepare(model);
		reverb.commit();
		return;
	}
	{
		AudioExcludedSection section; // the render stops reading the buffer before it is zeroed
		reverb.begin_change();
	}
	while (true) {
		reverb.prepare(model);
		AudioExcludedSection section; // the render takes up the rebuilt model at its next block
		if (const std::optional<deluge::effects::ReverbModel> requested = reverb.take_request()) {
			model = *requested; // the render's, asked for during the prepare: rebuild at it
			continue;
		}
		reverb.commit();
		return;
	}
}

void playReverbSettings(const deluge::project::ReverbSettings& settings, deluge::plugin::SyncType sync_type) {
	const deluge::effects::Reverb::Settings knobs{.room_size = settings.room_size,
	                                              .damping = settings.damping,
	                                              .width = settings.width,
	                                              .hpf = settings.hpf,
	                                              .lpf = settings.lpf};
	if (reverb.changing()) {
		// The changing tier's prepare configures from the knobs last published, with the render live: they stay as
		// they are until its commit, and the render's reverb block plays these then (playPendingReverbKnobs)
		pendingReverbKnobs = knobs != reverb.settings() ? std::optional{knobs} : std::nullopt;
	}
	else {
		pendingReverbKnobs.reset();
		if (knobs != reverb.settings()) {
			reverb.publish(knobs); // the render's own: it configures from them at its next reverb block
		}
	}
	reverbPan = settings.pan;
	reverbSidechainVolume = settings.sidechain_volume;
	reverbSidechainShape = settings.sidechain_shape;
	if (settings.sidechain_volume >= 0) {
		// On auto the rates are the candidate's, which updateReverbParams sets
		reverbSidechainSettings.attack = settings.sidechain_attack;
		reverbSidechainSettings.release = settings.sidechain_release;
		reverbSidechainSettings.sync_level = settings.sidechain_sync;
	}
	reverbSidechainSettings.sync_type = sync_type;
	mustUpdateReverbParamsBeforeNextRender.store(true, std::memory_order_release);
}

void playPendingReverbKnobs() {
	if (pendingReverbKnobs.has_value() && !reverb.changing()) {
		reverb.publish(*pendingReverbKnobs);
		pendingReverbKnobs.reset();
	}
}

int32_t played_reverb_pan() noexcept {
	return reverbPan;
}

deluge::effects::SidechainState played_reverb_sidechain() noexcept {
	return reverbSidechainSettings;
}

int32_t played_reverb_sidechain_volume() noexcept {
	return reverbSidechainVolume;
}

int32_t played_reverb_sidechain_shape() noexcept {
	return reverbSidechainShape;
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

deluge::dsp::fixed::timestretch::SampleStretcher* solicitStretcher() {
	try {
		return SampleStretcherPool::get().acquire().release();
	} catch (deluge::exception e) {
		return nullptr;
	}
}

// There are no destructors: the stretcher's end has given everything back
void stretcherUnassigned(deluge::dsp::fixed::timestretch::SampleStretcher* stretcher) {
	SampleStretcherPool::recycle(stretcher);
}

deluge::dsp::fixed::timestretch::HopBudget& hopBudget() {
	return g_hopBudget;
}

deluge::dsp::fixed::sample_read::Staging& readStaging() {
	return g_readStaging;
}

deluge::dsp::fixed::timestretch::StretchContext stretchContext() {
	return deluge::dsp::fixed::timestretch::StretchContext{
	    .budget = &g_hopBudget, .noise = &deluge::synth_noise, .tails = &g_tailBuffers};
}

bool createdNewRecorder;

namespace {
#ifdef DELUGE_HOST
bool leaveRecorderRequestsToRender = false; // hostLeaveRecorderRequestsToRender()
#endif

/// [interaction] While the render is held, or has never run, take the recorder requests in its place: the render takes
/// none until the hold ends, and a spec or the boot that holds it reads a recorder's start before it would.
void takeRecorderRequestsWhileHeld() {
#ifdef DELUGE_HOST
	if (leaveRecorderRequestsToRender) {
		return;
	}
#endif
	if (audioTicksHeld() || renderDomain().audio_epoch() == 0) {
		AudioExcludedSection section;
		takeRecorderRequests();
	}
}

/// [interaction] Ask the render to let go of @p recorder, and free it once it has. Returns whether it was freed.
bool freeOnceDetached(SampleRecorder& recorder) {
	recorders.ask_detach(recorder);
	takeRecorderRequestsWhileHeld();
	if (!RecorderLists<SampleRecorder>::detached(recorder)) {
		return false;
	}
	recorders.forget(recorder);
	recorder.~SampleRecorder();
	delugeDealloc(&recorder);
	return true;
}

/// [interaction] Discard @p recorder, a settled one: it lets go of its sample and output at once, as freeing it did,
/// and only its place on the render's list waits for the render. Holds the render out, so a render on another thread
/// is not part way through a block that read its output's recorder or its sample.
void discard(SampleRecorder& recorder) {
	if (recorder.discardWanted) {
		return;
	}
	recorder.discardWanted = true;
	AudioExcludedSection section;
	recorder.letGoOfTake();
}
} // namespace

void doRecorderCardRoutines() {
	int32_t count = 0;
	SampleRecorder* recorder = recorders.roster();
	while (recorder != nullptr) {
		count++;
		// Before the recorder can be freed below
		SampleRecorder* const next = recorder->links.rosterNext;

		if (!recorder->discardWanted) {
			Error error = recorder->cardRoutine();
			if (error != Error::NONE) {
				deluge::base::notify::notice(error);
			}

			// If, while in the card routine, a new Recorder was added, then our linked list traversal state thing will
			// be out of wack, so let's just get out and come back later
			if (createdNewRecorder) {
				break;
			}

			// If complete, discard it
			if (recorder->status == RecorderStatus::AWAITING_DELETION) {
				audio_log::debug("deleting recorder"_f);
				discard(*recorder);
			}
		}
		// Freed once the render has let go of it; until then each pass asks again
		if (recorder->discardWanted) {
			(void)freeOnceDetached(*recorder);
		}
		recorder = next;
	}

	// Raised again only once its own popup has gone.
	static deluge::base::notify::PopupToken more_popup = 0;
	if (ALPHA_OR_BETA_VERSION && ENABLE_CLIP_CUTTING_DIAGNOSTICS && count >= 10
	    && !deluge::base::notify::popup_up(more_popup)) {
		more_popup = deluge::base::notify::notice_popup("MORE");
	}
}

namespace {
/// How many recorder drains ran after boot, when the drain's card writes go through the write
/// channel. A served count says writes were served; only this one says the drain itself ran on that
/// path.
int32_t g_recorderDrainTicks = 0;

/// Finalize ticks. Separate from the drain counter above because they answer different questions:
/// that one says the DRAIN ran, this one says the FINALIZE did. A served count establishes neither.
int32_t g_finalizeTicks = 0;

/// Create ticks. The third of these counters, and they answer three different questions: the drain
/// ran, the finalize ran, the CREATE ran. A served count answers none of them.
int32_t g_createTicks = 0;
int32_t g_songStageTicks = 0;
} // namespace

int32_t recorderDrainTicks() {
	return g_recorderDrainTicks;
}

int32_t finalizeTicks() {
	return g_finalizeTicks;
}

void noteFinalizeTick() {
	g_finalizeTicks++;
}

int32_t createTicks() {
	return g_createTicks;
}

int32_t songStageTicks() {
	return g_songStageTicks;
}

void noteSongStageTick() {
	g_songStageTicks++;
}

void noteCreateTick() {
	g_createTicks++;
}

void requestRecorderCardRoutines() {
	// Never from an ISR / the audio interrupt-executor: the recorder drain is never driven from an ISR.
	if (deluge_in_interrupt()) {
		return;
	}
	// Inline, always: cardRoutine()'s card operations go through the stream channel after boot, and before boot
	// blocking is legal (and no recorder exists yet). Counted after boot only -- the gates' evidence that the drain
	// runs off the storage tier.
	if (deluge::boot::finished()) {
		g_recorderDrainTicks++;
	}
	doRecorderCardRoutines();
}

void slowRoutine() {
	// Re-align the input stream's latency window if an audio glitch (or
	// start-up) made us miss a whole output-ring cycle. Ring geometry is the
	// board's business; skipped input simply never reaches the input ring.
	deluge_audio_input_resync();

	createdNewRecorder = false;

	// Go through all SampleRecorders, getting them to write etc (inline, on every BSP).
	requestRecorderCardRoutines();
}

#ifdef DELUGE_HOST
namespace {
void (*recorderBuildInjection)() = nullptr;
} // namespace

void setRecorderBuildInjection(void (*hook)()) {
	recorderBuildInjection = hook;
}

void hostLeaveRecorderRequestsToRender(bool leave) {
	leaveRecorderRequestsToRender = leave;
}

void hostSetRenderCursor(uint32_t inputOffsetFrames, uint32_t backlogFrames) {
	inputRingPos = reinterpret_cast<uintptr_t>(
	    inputRing + (inputOffsetFrames % SSI_RX_BUFFER_NUM_SAMPLES) * NUM_MONO_INPUT_CHANNELS);
	renderingBufferOutputPos = renderingMemory.data();
	renderingBufferOutputEnd = renderingMemory.data() + std::min<uint32_t>(backlogFrames, renderingMemory.size());
}
#endif

namespace {
/// Claim @p recorder's output, if it records one, and hand it to the render: attached at once when the render built
/// it, else at the render's next block's top, which works out the take's start from its own cursor. Built on the
/// interaction tier, it holds the render out while it does, so a render on another thread never reads an output's
/// recorder that a refusal then frees.
/// @return false, having changed nothing, when the output already has a recorder or the render's queue is full.
bool publishRecorder(SampleRecorder& recorder) {
	const bool rendered = deluge::memory::onRenderTier();
	std::optional<AudioExcludedSection> section;
	if (!rendered) {
		section.emplace();
	}
	Output* const output =
	    (recorder.mode == AudioInputChannel::SPECIFIC_OUTPUT) ? recorder.outputRecordingFrom : nullptr;
	if (output != nullptr && !output->addRecorder(&recorder)) {
		audio_log::debug("Tried to attach to an occupied output"_f);
		recorder.outputRecordingFrom = nullptr; // the occupant is not this recorder's to take down as it goes
		return false;
	}
	const bool queued =
	    rendered ? recorders.attach_now(recorder, [](SampleRecorder& built) { built.startAt(startCursor()); })
		         : recorders.add(recorder);
	if (!queued && output != nullptr) {
		(void)output->removeRecorder(); // this recorder's own claim; it is aborted, and freed by the caller
	}
	return queued;
}
} // namespace

// will need to take in the config argument
SampleRecorder* getNewRecorder(int32_t numChannels, AudioRecordingFolder folderID, AudioInputChannel mode,
                               bool keepFirstReasons, bool writeLoopPoints, int32_t buttonPressLatency,
                               bool shouldNormalize, Output* outputRecordingFrom, RecorderConfig config) {
	Error error;

	void* recorderMemory = deluge::memory::alloc_fast(sizeof(SampleRecorder));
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

#ifdef DELUGE_HOST
	if (auto* hook = std::exchange(recorderBuildInjection, nullptr)) {
		hook();
	}
#endif

	if (mode == AudioInputChannel::SPECIFIC_OUTPUT && !outputRecordingFrom) {
		audio_log::debug("Specific output recorder with no output provided"_f);
		goto errorAfterAllocation;
	}
	if (!publishRecorder(*newRecorder)) {
		goto errorAfterAllocation;
	}
	if (!deluge::memory::onRenderTier()) {
		takeRecorderRequestsWhileHeld();
	}

	createdNewRecorder = true;

	if (mode >= AUDIO_INPUT_CHANNEL_FIRST_INTERNAL_OPTION) {
		renderInStereo = true; // Quickly set it to true. It'll keep getting reset to true now every time
		                       // inputRoutine() is called
	}

	return newRecorder;
}

// Free only a settled recorder (SampleRecorder::settled): a cluster write still out borrows its buffer. Freed at once
// when the render has let go of it, else by the card routine once it has.
void discardRecorder(SampleRecorder* recorder) {
	discard(*recorder);
	(void)freeOnceDetached(*recorder);
}

bool isAnyInternalRecordingHappening() {
	for (SampleRecorder* recorder = recorders.roster(); recorder; recorder = recorder->links.rosterNext) {
		if (recorder->mode >= AUDIO_INPUT_CHANNEL_FIRST_INTERNAL_OPTION && !recorder->discardWanted) {
			return true;
		}
	}

	return false;
}

deluge::base::concurrency::SnapshotDomain& renderDomain() {
	return renderDomain_;
}

/// The published snapshot and table may name what is being retired: they are published again without it first, so
/// the render never reads it after its handover.
namespace {
/// How a retire's republish treats the track table.
enum class TableRepublish : uint8_t {
	Always,  ///< rebuilt from the records: the object may be any instance or output
	IfNamed, ///< rebuilt only if the published table names the object (a drum): one it does not name stands
};

void republish_without(const void* object, TableRepublish table = TableRepublish::Always) {
	// A waiting batch first: what it carries was built before @p object left its list, and may name it
	if (currentSong != nullptr) {
		currentSong->live.rows.settle_staged(*currentSong, object);
	}
	// Asked after the settle: the table the batch carried is the one the render reads now
	const bool republish_tracks =
	    table == TableRepublish::Always || deluge::model::published_tracks_name(static_cast<const Drum*>(object));
	deluge::model::republish_topology_without(object);
	// The track table is never stale: rebuilt now, from records and lists that no longer hold what is going
	if (currentSong != nullptr && object != currentSong) {
		if (republish_tracks) {
			// The table built now, from the records, is the newest. It may be newer than the published snapshot,
			// which waits for the next take with the held one: every output either names is alive
			deluge::model::drop_held_tracks();
			deluge::model::publish_tracks(*currentSong);
		}
	}
	else {
		deluge::model::clear_published_tracks();
		deluge::model::clear_published_settings();
	}
#ifdef DELUGE_HOST
	deluge::model::check_retired_unnamed(object);
#endif
}
} // namespace

void retire(Drum* drum) {
	// First, so a stream of retires frees what earlier ones handed over.
	reclaimRetired();
	// A drum is named only by its kit's rows in the table: one the table does not name leaves it as it is
	republish_without(drum, TableRepublish::IfNamed);
	handOver(RetireRequest{.drum = drum}, drum, [](void* p) {
		auto* d = static_cast<Drum*>(p);
		if (d->type == DrumType::SOUND) {
			checkLetGoBeforeDestroy(nullptr, static_cast<SoundDrum*>(d));
		}
		void* memory = dynamic_cast<void*>(d);
		d->~Drum();
		delugeDealloc(memory);
	});
}

void retire(Output* output) {
	// First, so a stream of retires frees what earlier ones handed over.
	reclaimRetired();
	republish_without(output);
	handOver(RetireRequest{.output = output}, output, [](void* p) {
		auto* o = static_cast<Output*>(p);
		checkLetGoBeforeDestroy(o, nullptr);
		void* memory = dynamic_cast<void*>(o);
		o->~Output();
		delugeDealloc(memory);
	});
}

void retire(Clip* clip) {
	// First, so a stream of retires frees what earlier ones handed over.
	reclaimRetired();
#if ALPHA_OR_BETA_VERSION
	// Trying to diversify Qui's E278
	deluge::contract::check(!(clip->type == ClipType::AUDIO && static_cast<AudioClip*>(clip)->recorder != nullptr),
	                        "i001"_f);
#endif
	// The references the interaction tier itself reads and writes are cleared here, at once, as ~Clip() used to: no
	// handler that runs before the render's next block may see the retired (detached, possibly output-less) clip as
	// the current clip or the view's active one, nor copy it somewhere nothing clears. letGoOfClip() is the catch for
	// what the render writes itself before it lets go. The render's requests are applied first, so none is left naming
	// this clip (a recording moved on to it, or from it) once it is freed.
	deluge::playback::applyRenderRequests();
	if (currentSong != nullptr) {
		if (currentSong->getCurrentClip() == clip) {
			currentSong->setCurrentClip(nullptr);
		}
		if (currentSong->live.sync_scaling_clip == clip
		    || currentSong->settings().sync_scaling.clip_id == std::optional<uint32_t>{clip->id()}) {
			// The settings let go of the clip in the newest step: its undo brings both back
			deluge::edits::Context ctx{*currentSong, currentSong->project};
			deluge::edits::SetSongSettings clear{[](Song& song) { song.setSyncScalingClipRaw(nullptr); }};
			(void)deluge::edits::apply(ctx, clear);
		}
	}
	if (deluge::project::edit_keep_alive().forget_clip(clip->id())) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::ModTarget);
	}
	// MIDI follow remembers the clip each held note went to, so the note-off reaches the same clip: a key released
	// after this would otherwise send its note-off through the retired clip.
	midiFollow.removeClip(clip);
	if (currentSong != nullptr) {
		currentSong->live.rows.gone(*clip); // no batch names it once it is handed over
	}
	republish_without(clip);
	handOver(RetireRequest{.clip = clip}, clip, [](void* p) {
		auto* c = static_cast<Clip*>(p);
		void* memory = dynamic_cast<void*>(c);
		c->~Clip();
		delugeDealloc(memory);
	});
}

void retire(Song* song) {
	deluge::contract::check(song != currentSong, "E472"_f);
	// First, so a stream of retires frees what earlier ones handed over.
	reclaimRetired();
	// As retire(Clip*): the gold knobs' focus may still be on the old song (an armed swap on the render only asks for
	// it to be dropped). Apply what the render asked for, then let go of them if they are still on it, so no handler
	// resolves the knobs into the old song and no request is left naming it once it is freed; knobs a later job put on
	// the incoming song stay.
	deluge::playback::applyRenderRequests();
	if (deluge::project::edit_keep_alive().forget_song(song->project)) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::ModTarget);
	}
	republish_without(song);
#ifdef DELUGE_HOST
	for (const Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		deluge::model::check_retired_unnamed(output);
	}
#endif
	handOver(RetireRequest{.song = song}, song, [](void* p) {
		auto* s = static_cast<Song*>(p);
		for (Output* first : {s->live.media.first_output.head(), s->live.parked.parked().head()}) {
			for (Output* output = first; output != nullptr; output = output->next) {
				checkLetGoBeforeDestroy(output, nullptr);
			}
		}
		void* memory = dynamic_cast<void*>(s);
		s->~Song();
		delugeDealloc(memory);
	});
}

void awaitRetired() {
	// Only the interaction tier may wait here: from the render, a single-executor host's inline drive would re-enter
	// the render. The same code as a retire from the wrong tier.
	deluge::contract::check(deluge_tier_current() == DELUGE_TIER_INTERACTION, "E473"_f);
	// Inside an AudioExcludedSection the render cannot run a block (on host it waits for the section's lock; on the
	// device the section masks its interrupt), so waiting for it would never end.
	deluge::contract::check(deluge_audio_excluded_depth() == 0, "E460"_f);
	// The render is the higher tier: waiting on it here is allowed, and runs no other interaction task, so whatever
	// the caller left in between (currentSong null during a stopped-clock load) is never seen by one.
	const double start = getSystemTime();
	const uint64_t epochAtStart = renderDomain_.audio_epoch();
	int32_t blocks = 0;
	reclaimRetired();
	while (retiredPending() != 0) {
		if (getSystemTime() - start > kAwaitRetiredTimeoutSeconds || ++blocks > kAwaitRetiredMaxBlocks) {
#ifdef DELUGE_HOST
			// What the wait saw, so a harness freeze says whether the render stopped (the epoch never moved), the
			// render ran but never let go (sequence stuck), or it was only slow.
			std::fprintf(stderr,
			             "awaitRetired: gave up after %.1f ms, %d blocks awaited, epochs advanced %llu, pending %zu, "
			             "sequence pushed %llu let go %llu, overflow %zu\n",
			             (getSystemTime() - start) * 1000.0, blocks,
			             static_cast<unsigned long long>(renderDomain_.audio_epoch() - epochAtStart), retiredPending(),
			             static_cast<unsigned long long>(retireSequencePushed),
			             static_cast<unsigned long long>(retireSequenceLetGo.load(std::memory_order_acquire)),
			             retireOverflow.size());
			std::fflush(stderr);
#endif
			deluge::contract::fail("E474"_f);
		}
		deluge_audio_await_block();
		reclaimRetired();
	}
}

void reclaimRetired() {
	while (!retireOverflow.empty() && retireRing.try_push(retireOverflow.front())) {
		retireOverflow.erase(retireOverflow.begin());
	}
	// A request still in the ring or the overflow names an object the render has not let go of yet: it is still in
	// the Sound registry, so a walk can still reach it, whatever its stamp says. Free an entry only once the render
	// has let go of its request (its sequence is covered) and two blocks have begun since its stamp. One undrained
	// request holds back only itself and later ones, never an older entry.
	const uint64_t letGoUpTo = retireSequenceLetGo.load(std::memory_order_acquire);
	retireList.reclaim([letGoUpTo](uint64_t sequence) { return sequence <= letGoUpTo; });
	// A backlog of model payloads (a song cleared, a history dropped) is freed with the render running: inside a
	// section holding it off (an operation's end) the payloads wait for the reclaim job
	if (deluge_audio_excluded_depth() == 0) {
		modelRetired.reclaim();
	}
}

std::size_t retireViolations() {
	return retireViolations_;
}

std::size_t retireHandovers() {
	return retireHandovers_;
}

#ifdef DELUGE_HOST
uint32_t retireDrainMicrosMax(bool reset) {
	return reset ? retireDrainMicrosMax_.exchange(0, std::memory_order_relaxed)
	             : retireDrainMicrosMax_.load(std::memory_order_relaxed);
}
#endif

deluge::runtime::JobId reclaimJob = deluge::runtime::kNoJob;

void reclaimRoutine() {
	reclaimRetired();
	if (retiredPending() > 0 || modelRetired.size() > 0) {
		deluge::runtime::appLoop.requestAt(reclaimJob, deluge::runtime::nowUs() + kReclaimRecheckUs);
	}
}

std::size_t retiredPending() {
	// Every retired object not yet destroyed is in the list, whether or not its request has reached the render.
	return retireList.size();
}

} // namespace AudioEngine
