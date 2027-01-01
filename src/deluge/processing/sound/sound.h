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

#include "base/function_ref.h"
#include "board_layout.hpp"
#include "effects/state.h"
#include "modulation/knob_target.h"
#include "plugin/types/cull_kind.h"
#include "plugin/types/engine_view.h"
#include "processing/players/param_reads.h"
#include "processing/players/set_kind.h"
#include "processing/players/sound_player.h"

#include "definitions_cxx.hpp"
import deluge.instruments.classic.audio.engine_table;
#include "instruments/classic/audio/matrix/evaluator.h"
#include "instruments/classic/audio/matrix/matrix_block.h"
#include "instruments/classic/audio/modulation/param_plane.h"
#include "instruments/classic/audio/modulation/patch_routing.h" // Globality*
import deluge.instruments.classic.audio.modulation;
import deluge.instruments.classic.audio.voicing;
#include "libdeluge/system.h"
#include "memory/stack_guard.h"
#include "model/fx/channel_setup.h"
#include "model/fx/effects_owner.h"
#include "model/fx/knob_carrier.h"
#include "model/fx/reverb_candidate.h"
#include "model/fx/stutter_gesture.h"
#include "model/sample/sample_recorder.h"
#include "model/voiced.h"
#include "modulation/arpeggiator.h"
#include "modulation/knob.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "processing/dx7/held_dx_patch.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/render_stats.h"
#include "processing/engines/voice_budget.h"
#include "processing/sound/source_resources.h"
#include "project/instrument_slot.h"
#include "project/slot_writer.h"
#include "storage/audio/sample_load_walk.h"
#include "storage/multi_range/multi_range.h"
#include "util/containers.h"
import std.compat;
#include <cstddef>
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.synth.voice;
import deluge.instruments.classic.state;

struct CableGroup;
using StereoSample = deluge::dsp::StereoSample;
namespace deluge::bridge {
struct LaneTarget;
} // namespace deluge::bridge

namespace deluge::project {
struct ArpRecord;
struct Song;
} // namespace deluge::project

namespace deluge::synth {
struct BlockValues;
struct NoteSetup;
struct NoteOnEvent;
struct ReleaseInfo;
struct VoiceBlock;
struct VoiceRenderArgs;
} // namespace deluge::synth

struct SoundVoice;
class Kit;
class ParamManagerForTimeline;
class TimelineCounter;
class Clip;
class ModelStackWithThreeMainThings;
class ModelStackWithSoundFlags;
class ModelStackWithModControllable;

#include "effects/fx_section.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/voice_pool.h"

#define PARAM_LPF_OFF (-1)

struct ParamLPF {
	int32_t p; // PARAM_LPF_OFF means none
	int32_t currentValue;
};

#define NUM_MOD_SOURCE_SELECTION_BUTTONS 2

/*
 * Sound can be either an Instrument or a Drum, in the form of SoundInstrument or SoundDrum respectively.
 * These classes are implemented using “multiple inheritance”, which is sacrilegious to many C++ programmers.
 * I (Rohan) consider it to be a more or less appropriate solution in this case and a few others in the Deluge codebase
 * where it’s used. It’s a little while though since I’ve sat and thought about what the alternatives could be and
 * whether anything else would be appropriate.
 *
 * Anyway, Sound (which may be named a bit too broadly) basically means a synth or sample, or any combination of the
 * two. And, to reiterate the above, it can exist as a “synth” as the melodic Output of one entire Clip(s), or as just a
 * Drum - one of the many items in a Kit, normally associated with a row of notes.
 */

/// The depth of the VELOCITY -> LOCAL_VOLUME patch cable that Sound::setupAsSample() installs, as a user value.
constexpr int32_t kSampleDrumVelocityCableUserValue = 50;

/// @brief A cable depth from a preset number: 50 is a depth of 1 (Q30: 2^30 is 1), less the truncation of its step.
/// @param number The preset number, −50..50.
/// @return The cable's depth word.
[[nodiscard]] constexpr int32_t cableDepthFromPreset(int32_t number) {
	return number * 21474836;
}

/// @brief What a Sound's voices are made of, as far as their cost goes: the prior a Sound not yet measured is costed
/// at (see deluge::audio::VoiceCost).
enum class VoiceKind : uint8_t {
	OSCILLATOR, ///< Subtractive, every source an oscillator or a wavetable.
	SAMPLE,     ///< Subtractive, at least one source a sample or a live input.
	FM,         ///< FM, or the DX7.
	RINGMOD,    ///< Ring modulation.
};
inline constexpr size_t kNumVoiceKinds = 4;

class Sound;

/// @brief What a Sound's voice pool draws on: slots from the engine's voice pool, the render kept out by an
/// AudioExcludedSection, and the model stack a freed voice hands its sound's skipping reassess (null when the caller
/// has none).
struct SoundVoiceHost {
	using Slot = SoundVoice;
	using List = deluge::fast_vector<SoundVoice*>;
	using Exclusion = AudioExcludedSection;
	using Context = ModelStackWithSoundFlags*;
	using Config = deluge::instruments::classic::audio::voicing::SoundConfig;
	using Event = deluge::synth::NoteOnEvent;
	using Noise = deluge::dsp::fixed::Cong;

	Sound* sound; ///< The sound whose voices these are

	/// @brief A new voice of the sound from the engine's pool.
	/// @return It, or null when the pool has no memory.
	[[nodiscard]] SoundVoice* acquire() const;
	/// @brief Frees @p voice's resources while it is still listed, its sound's skipping reassessed with @p modelStack.
	void unassign(SoundVoice& voice, Context modelStack) const;
	/// @brief Frees @p voice's resources once more, destroys it and returns its memory to the engine's pool.
	void release(SoundVoice& voice) const noexcept;
	/// @brief Rebuilds @p voice in place for a steal: its resources freed once more, then built and bound afresh.
	void renew(SoundVoice& voice) const noexcept;
	/// @brief Admits a new voice at the sound's predicted cost per block, plus @p cycles (its note-on's) when the
	/// note-on ran in the render, against the block it ran in; elsewhere the render may have preempted it, and its
	/// reading would hold whole blocks. May cull another sound's voice.
	void admit(uint32_t cycles) const;
	/// @brief A voice of the sound is about to start: its sidechain hit.
	void voice_starting() const;
	/// @brief After an edit of the sound's voices: its skipping reassess, with @p modelStack (or null).
	void voices_changed(Context modelStack) const;
	/// @brief The structural-edit probe's note of a voices edit.
	static void note_edit();
	/// @brief The engine's voice clock.
	static deluge::synth::VoiceClock clock();

	// --- The note path (synth::note_host)
	/// @brief A note-on's setup for @p voice: what the kernel reads of the sound, and the samples' ports bound to the
	/// note's files through the voice's guides.
	[[nodiscard]] deluge::synth::NoteSetup prepare(SoundVoice& voice, Context modelStack, const Event& event,
	                                               uint32_t sampleSyncLength, int32_t ticksLate) const;
	/// @brief A note change's setup for @p voice, moving to @p note with the files it plays kept.
	[[nodiscard]] deluge::synth::NoteSetup prepare_change(SoundVoice& voice, Context modelStack, int32_t note) const;
	/// @brief The next note's order, counted across every sound's voices.
	static uint32_t next_voice_order();
	/// @brief The CPU's cycle counter.
	static uint32_t cycles();
	/// @brief After @p voice's note-on: the parameter dump's note and plane.
	void note_started(SoundVoice& voice) const;
	/// @brief The synth's one noise stream.
	static Noise& noise();
	/// @brief The voice limit's steal fade: a 128-sample (~2.9 ms) fade, as a faster one reads as a pop on sustained
	/// material when a low voice limit makes every note-on steal.
	static uint32_t steal_increment();
	/// @brief A note-off's release for @p voice, whose files are marked as let go.
	[[nodiscard]] deluge::synth::ReleaseInfo prepare_release(SoundVoice& voice, Context modelStack,
	                                                         bool noteTailsAllowed) const;
	/// @brief After a voice's note-off: the samples' arpeggiated reverse goes back to normal.
	void note_released(SoundVoice& voice) const;
	/// @brief A LEGATO fall-back's note, which the next glide starts from.
	void last_note(int32_t note) const;
	// --- The render (synth::render_host)
	/// @brief What differs between the sound's voices for @p voice's render.
	/// @param voice The voice about to render.
	/// @return Its wavetables, auto-release and stereo flags, the voice count and the clock.
	[[nodiscard]] deluge::synth::VoiceBlock voice_block(SoundVoice& voice) const;
	/// @brief The patch sources whose values changed since the last block, read once per voice.
	/// @return A bit per source.
	[[nodiscard]] uint32_t sources_changed() const;
	/// @brief After @p voice's render: the parameter dump's plane and sources.
	/// @param voice The voice that rendered.
	/// @param controlBlock The sound's matrix block for the block.
	/// @param config The sound's config.
	/// @param values The block's values.
	void voice_rendered(SoundVoice& voice, const deluge::synth::matrix::MatrixBlock& controlBlock,
	                    const deluge::instruments::classic::audio::voicing::SoundConfig& config,
	                    const deluge::instruments::classic::audio::backend::BlockValues& values) const;
	/// @brief Runs @p fn, one voice's render answering whether the voice goes on, inside the stream bench's voice
	/// counters; a voice that @p renders (past its first call) checks the stack first.
	/// @param fn The voice's render.
	/// @param renders Whether the voice renders this call (its first call only marks it created).
	/// @return What @p fn returns: whether the voice goes on.
	template <class Fn>
	bool timed_voice(Fn&& fn, bool renders) const {
		const uint32_t t0 = deluge::render_stats::cycles();
		if (renders) {
			checkStack("SoundVoiceHost::timed_voice");
		}
		const bool going = std::forward<Fn>(fn)();
		if constexpr (deluge::render_stats::kCompiled) {
			countVoice(deluge::render_stats::cycles() - t0, renders);
		}
		return going;
	}
	uint32_t blockFrames{}; ///< The block's frames, for the render stats' per-kind frame count
	/// @brief Adds one voice's render, of @p cycles, to the render stats.
	/// @param cycles The render's cycles.
	/// @param renders Whether it rendered frames (past its first call).
	void countVoice(uint32_t cycles, bool renders) const;

	/// @brief Runs @p fn, a note-on answering whether it started, inside the stream bench's note-on bracket.
	template <class Fn>
	static bool timed(Fn&& fn) {
		const uint32_t t0 = deluge::render_stats::cycles();
		const bool started = std::forward<Fn>(fn)();
		if constexpr (deluge::render_stats::kCompiled) {
			deluge::render_stats::note_on(deluge::render_stats::cycles() - t0);
		}
		return started;
	}
};

class Sound : public virtual Voiced {
public:
	Sound();
	/// @brief What this sound plays, held for the render: bound to its playing clip's (or row's) set, or its track set.
	[[nodiscard]] deluge::players::SoundPlayer& player() { return player_; }
	/// @brief What this sound plays from: on the render, its player when bound (to its playing clip's or row's sets, or
	///        its clipless set); else (the interaction tier, whose routing is the model's now, or no player bound:
	///        counted) @p manager's reads, whose values are the player's where one plays the sets.
	[[nodiscard]] const deluge::players::ParamReads& reads(const deluge::players::ManagerReads& manager) const {
		if (deluge::players::onRenderTier() && player_.bound()) {
			return player_;
		}
		deluge::players::noteManagerRead(deluge::players::ManagerReadSite::SoundFallback);
		return manager;
	}
	~Sound() override {
		const bool liveVoices = !synth_.voices().empty();
		if (liveVoices) {
			noteDestroyedWithLiveVoices();
		}
		AudioEngine::sounds.remove(this);
		deluge::model::releaseDelayMemory(core().delay());
		deluge::model::endStutterIfStuttering(core());
		if (liveVoices) {
			synth_.voices().kill_all();
		}
	}

	/// @brief The sound's effects after its voices.
	/// @return The sound's FxSection.
	[[nodiscard]] deluge::effects::FxSection& fxSection() { return fxSection_; }
	[[nodiscard]] deluge::effects::ChainCore& core() { return fxSection_.core(); }
	[[nodiscard]] const deluge::effects::ChainCore& core() const { return fxSection_.core(); }
	/// @brief The sound's effect settings: the record's they are kept in, else the ones effectsBinding_ holds.
	/// @return The effect settings.
	[[nodiscard]] const deluge::effects::EffectStates& effects() const { return effectsBinding_.effects(); }
	/// @brief The render's copy of the effect settings: it reads nothing else of them.
	/// @return The render's copy.
	[[nodiscard]] const deluge::effects::EffectStates& renderEffects() const { return effectsBinding_.renderEffects(); }
	/// @brief Make @p next the sound's effect settings and project them (model::storeEffects).
	/// @param next The new effect settings.
	void setEffects(const deluge::effects::EffectStates& next) { deluge::model::storeEffects(*effectsOwner(), next); }
	/// @brief Keep the sound's effect settings in the state it plays (state(): its slot's, found by address at each
	/// read, or its own), and project them (model::bindEffects).
	void bindEffects();
	/// @brief Copy the settings into the render's copy, with the render excluded (model::projectEffects).
	void projectEffects() { deluge::model::projectEffects(*effectsOwner()); }
	[[nodiscard]] std::optional<deluge::model::EffectsOwner> effectsOwner() {
		return deluge::model::EffectsOwner{
		    .core = &fxSection_.core(), .binding = &effectsBinding_, .sound = this, .knobs = &knobs_};
	}

	/// @brief How many Sounds have been destroyed while they still had live voices, since boot.
	/// @note A destruction that finds live voices does not survive itself: the destructor's last step kills them,
	///       and each one's unassign reaches this Sound's reassessRenderSkippingStatus(), which calls the pure virtual
	///       getArpSettings(). The count is taken first.
	/// @return The running count of such destructions since boot.
	static int32_t soundsDestroyedWithLiveVoices();

	/// @brief [render] Set by the render when it lets go of the retired song this Sound belongs to, just before it
	///        takes every Sound so marked out of AudioEngine::sounds in one pass. Never cleared: the Sound is
	///        destroyed when the song is.
	bool letGoWithSong = false;

	/// @brief A write of what this sound plays: its record's slot's state and routing through the owner record's write
	/// once a slot binds it, its own before. References taken through it are good until it goes.
	class RecordWriter {
	public:
		/// @return The state to write a change into before applying it.
		[[nodiscard]] deluge::instruments::classic::SoundState& state() const { return *state_; }
		/// @return The routing to write a change into, before applyRouting() projects it.
		[[nodiscard]] deluge::project::SoundRouting& routing() const { return *routing_; }

		RecordWriter(RecordWriter&& other) noexcept
		    : slot_{std::move(other.slot_)}, state_{other.state_}, routing_{other.routing_} {}
		RecordWriter(const RecordWriter&) = delete;
		RecordWriter& operator=(const RecordWriter&) = delete;
		RecordWriter& operator=(RecordWriter&&) = delete;
		~RecordWriter() = default;

	private:
		friend class Sound;
		RecordWriter(std::optional<deluge::project::SlotWriter> slot, deluge::instruments::classic::SoundState& state,
		             deluge::project::SoundRouting& routing) noexcept
		    : slot_{std::move(slot)}, state_{&state}, routing_{&routing} {}
		std::optional<deluge::project::SlotWriter> slot_;
		deluge::instruments::classic::SoundState* state_;
		deluge::project::SoundRouting* routing_;
	};

	/// @brief Bind this sound into the slot @p address names in @p model: the slot's state and routing take what the
	/// sound plays (its own moved in, or another slot's copied), and the sound plays the slot from then on, finding it
	/// by its address at each read. Nothing when it plays that slot already. The slot must exist with a Deluge state.
	void bindSlot(deluge::project::Song& model, deluge::project::SlotAddress address);
	/// @brief Take the state and the routing back from the slot the sound is bound into, as the slot's owner goes:
	/// they are copied into the sound's own, which it then plays; the slot is left as it was. Nothing when it plays
	/// its own state already.
	void unbindSlot();
	/// @brief Stop playing the slot the sound is bound into and keep none of it, as the sound goes while its record
	/// stays (an undo step holds the row): the slot is left exactly as it was, and the sound plays an empty state of
	/// its own until it is destroyed. Nothing when it plays its own state already.
	void releaseSlot();
	/// @return The model the sound's slot is in, or nullptr when the sound plays its own state.
	[[nodiscard]] deluge::project::Song* slotModel() const { return slotModel_; }
	/// @return The address of the sound's slot; meaningful when slotModel() is set.
	[[nodiscard]] deluge::project::SlotAddress slotAddress() const { return slotAddress_; }
	/// @brief Play @p loaded, the state a load decoded or a setup made, its runtime already set to the same: in the
	/// slot's record the sound is bound into, else in its own state, which its record takes when it is adopted.
	/// @param loaded The state to play.
	void adoptState(deluge::instruments::classic::SoundState loaded);
	/// @brief Where this sound's output goes beyond its instrument: its record's slot's routing once adopted, its own
	/// (ownedRouting_) before, as a preset being read or the sample preview holds it. Valid until the next write.
	/// @return The routing.
	[[nodiscard]] const deluge::project::SoundRouting& routing() const;
	/// @brief Set the render's send and the MIDI output's channel and note from the routing.
	void applyRouting();
	/// @brief A sound bound into a slot plays the state its slot holds now (an undo may have put another version in
	/// place): an oscillator's type and ranges built again where they differ (its voices cut first), the DX7 voice,
	/// config and routing derived again, and its effects projected where the render's copy differs. Nothing for a
	/// sound bound to no slot. Writes nothing to the record.
	/// @return Whether ranges were built again: their samples are for the caller to load.
	bool followSlot();
	/// @brief The state this sound plays: its record's once adopted, its own before. Valid until the next write.
	/// @return The state.
	[[nodiscard]] const deluge::instruments::classic::SoundState& state() const;
	/// @brief What this sound plays, to write: the owner's record write while bound, the sound's own state before.
	/// @return The writer.
	[[nodiscard]] RecordWriter writeRecord();
	/// @brief Set this sound's runtime fields from @p state (the reader's work for the instrument's own settings).
	/// @param state The settings to apply.
	/// @return INSUFFICIENT_RAM if a key-split range cannot be had.
	Error applyState(const deluge::instruments::classic::SoundState& state);
	/// @brief Build oscillator @p s's type and key-split ranges from @p state, as a read builds them; their samples are
	/// not loaded. Any range it held goes.
	/// @return INSUFFICIENT_RAM if a range cannot be had; the ranges before it are kept.
	Error deriveRanges(int32_t s, const deluge::instruments::classic::SoundState& state);
	/// @brief Make the DX7 engine's voice @p state holds, where DX7 mode plays one and it differs from the one held.
	/// @return INSUFFICIENT_RAM if the voice cannot be had.
	Error derivePatch(const deluge::instruments::classic::SoundState& state);
	/// @brief Play a record's state and routing, as a load plays what it decoded: the runtime set from @p state, then
	/// @p state and @p routing adopted as the sound's own (bindState then hands them to the record unchanged).
	/// @param state   The record's state.
	/// @param routing The record's routing.
	/// @return INSUFFICIENT_RAM if a key-split range cannot be had.
	Error play_record(const deluge::instruments::classic::SoundState& state,
	                  const deluge::project::SoundRouting& routing);

	/// @brief The sound's settings as its voices play them, derived from state() at bind, on a read and after
	/// edits; the render reads it. Always present, so the render never needs a fallback.
	[[nodiscard]] const deluge::instruments::classic::audio::voicing::SoundConfig& config() const {
		return synth_.config();
	}
	/// @brief Derives the config again from state() (after an edit of the record).
	void deriveConfig();
	/// @brief Oscillator @p s's first range, made when it has none and then recorded as the record's.
	/// @details The range it makes is the empty default, written to the record at once so a gesture's range Edit
	/// (`editRange`) finds it there; the gesture's own Edit then records what it puts in the range.
	/// @return The range, or null when there is no memory for one.
	MultiRange* getOrCreateFirstRange(int32_t s);
	/// @brief Record oscillator @p s's ranges as its runtime holds them (files found, zones loading clamped), when the
	/// record holds others.
	void recordHeldRanges(int32_t s);
	/// @brief Record the DX7 engine's patch as its runtime holds it, when the record holds another.
	void recordHeldDx7Patch();
	/// @brief What oscillator @p s plays.
	[[nodiscard]] OscType oscType(int32_t s) const { return synth_.config().sources[s].osc_type; }
	/// @brief Whether source @p s plays backwards now: its configured direction, inverted for an arpeggiated note.
	[[nodiscard]] bool playsReversed(int32_t s) const {
		return synth_.config().sources[s].reversed != sourceResources[s].invertReversed;
	}

	/// @brief The sound's own patching pass over its param plane: the global params from the global sources.
	[[nodiscard]] deluge::synth::matrix::ScopePass matrixPass() {
		return {.scope = GlobalityGlobal, .sources = params.source_values, .final_values = params.param_final_values};
	}
	/// @brief A note's first patching of the sound's own params, from every source.
	void performInitialPatching(const deluge::synth::matrix::MatrixBlock& block);

	ParamLPF paramLPF{};

	SourceResources sourceResources[kNumSources];
	/// The DX7 engine's voice, which a DX7-mode sound plays
	HeldDxPatch dx7Patch;

	// The per-sound *global* modulation data plane. params.paramFinalValues begins with FIRST_GLOBAL, so
	// subtract that from your p value before indexing it; params.sourceValues holds only the global sources.
	GlobalParams params;

	/// The sources whose values changed since the sound's render last read them, one bit each up to
	/// FIRST_UNCHANGEABLE_SOURCE. The render and param edits mark bits; the render clears only the bits its sound
	/// pass read, so a bit marked while it renders is read by the next block rather than lost.
	std::atomic<uint32_t> sourcesChanged{};

	deluge::instruments::classic::audio::modulation::Lfo globalLFO1;
	deluge::instruments::classic::audio::modulation::Lfo globalLFO3;

	bool invertReversed{}; // Used by the arpeggiator to invert the reverse flag just for the current voice

	// modKnobs was historically force-aligned (alignas(8), and before that a 0xDEADBEEF padding word) to mask
	// issue #2660 — a "release" bug from PR #2004, when four uint8_t LFO fields became one per-LFO struct and shifted
	// Sound's layout. The cause was the offsetof-indexed param/patcher plumbing, since replaced by std::span
	// over the ParamPlane POD (no offsetof; no layout-sensitive param access). The band-aid is therefore
	// vestigial — removed here, gated on the golden masters not moving (x86 + ARM) + a #2660-repro hardware
	// ear-check. https://github.com/SynthstromAudible/DelugeFirmware/issues/2660
	ModKnob modKnobs[kNumModButtons][kNumPhysicalModKnobs];

	int32_t sideChainSendLevel = 0;

	// The sound's transpose lives in the SoundConfig read-view (see synth_.config() / getTranspose()).

	// For sending MIDI notes for SoundDrums
	uint8_t outputMidiChannel = MIDI_CHANNEL_NONE;
	uint8_t outputMidiNoteForDrum = MIDI_NOTE_NONE;

	int32_t lastNoteCode = std::numeric_limits<int32_t>::min();

	[[nodiscard]] int16_t getTranspose() const { return synth_.config().voicing.transpose; }

	bool skippingRendering = true;

	std::bitset<kNumExpressionDimensions> expressionSourcesChangedAtSynthLevel{0};

	// I really didn't want to store these here, since they're stored in the ParamManager, but.... complications! Always
	// 0 for Drums - that was part of the problem - a Drum's main ParamManager's expression data has been sent to the
	// "polyphonic" bit, and we don't want it to get referred to twice. These get manually refreshed in setActiveClip().
	std::array<int32_t, kNumExpressionDimensions> monophonicExpressionValues{};

	uint32_t timeStartedSkippingRenderingModFX{0};
	uint32_t timeStartedSkippingRenderingLFO{0};
	/// A global LFO resync asked for off the render tier, taken at the next block.
	deluge::instruments::classic::types::LfoResyncRequest lfo_resync_request_;
	uint32_t timeStartedSkippingRenderingArp{0};
	uint32_t startSkippingRenderingAtTime = 0; // Valid when not 0. Allows a wait-time before render skipping starts,
	                                           // for if mod fx are on

	virtual ArpeggiatorSettings* getArpSettings(InstrumentClip* clip = nullptr) = 0;
	virtual void setSkippingRendering(bool newSkipping);

	void patchedParamPresetValueChanged(uint8_t p, ModelStackWithSoundFlags* modelStack, int32_t oldValue,
	                                    int32_t newValue);
	void render(ModelStackWithThreeMainThings* modelStack, std::span<StereoSample> output,
	            deluge::dsp::Q<31>* reverbBuffer, int32_t sideChainHitPending, int32_t reverbAmountAdjust = 134217728,
	            bool shouldLimitDelayFeedback = false, deluge::dsp::Q<24> pitchAdjust = deluge::dsp::Q<24>::one(),
	            SampleRecorder* recorder = nullptr);

	void ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(Song* song); // Song may be NULL
	void ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(ModelStackWithThreeMainThings* modelStack);
	/// @param song The song whose table holds this sound's learned knobs, or null for none.
	void ensureInaccessibleParamPresetValuesWithoutKnobsAreZeroWithMinimalDetails(ParamManager* paramManager,
	                                                                              Song* song);
	void ensureParamPresetValueWithoutKnobIsZero(ModelStackWithAutoParam* modelStack);
	void ensureParamPresetValueWithoutKnobIsZeroWithMinimalDetails(ParamManager* paramManager, int32_t p, Song* song);
	/// @brief Whether a learned MIDI knob of this sound turns patched param @p p: one @p song's table holds at this
	/// sound's id, or, before the table takes them, one it holds outside the table
	/// (model::KnobCarrier::loaded).
	/// @param song The song, or null for none.
	/// @param p    The patched param.
	/// @return True if one does.
	[[nodiscard]] bool learnedKnobTurns(Song* song, int32_t p);

	PatchCableAcceptance maySourcePatchToParam(PatchSource s, uint8_t p, ParamManager* paramManager);

	/// @brief Resyncs the global LFOs to the transport: at once on the render tier, otherwise at this sound's next
	/// block, which the render runs (the render alone writes them).
	void request_lfo_resync(deluge::instruments::classic::types::LfoResync kind =
	                            deluge::instruments::classic::types::LfoResync::KeepState);

	int8_t getKnobPos(uint8_t p, ParamManagerForTimeline* paramManager, uint32_t timePos, TimelineCounter* counter);
	int32_t getKnobPosBig(int32_t p, ParamManagerForTimeline* paramManager, uint32_t timePos, TimelineCounter* counter);
	/// @return Whether the last read of this sound's element held an arpeggiator (a synth track's own, which its record
	/// then keeps).
	[[nodiscard]] bool arpRead() const { return arp_read_; }

	/// @brief Learn mod knob @p whichKnob of mode @p modKnobMode to @p target.
	/// @param target      The param the knob turns.
	/// @param whichKnob   The mod knob: 0 lower, 1 upper.
	/// @param modKnobMode The mod knob mode it is learned in.
	/// @param song        The song the sound belongs to, or nullptr.
	/// @return Whether the knob was learned.
	bool learnModKnob(deluge::modulation::KnobTarget target, uint8_t whichKnob, uint8_t modKnobMode, Song* song);

	bool hasFilters();

	void sampleZoneChanged(MarkerType markerType, int32_t s, ModelStackWithSoundFlags* modelStack);
	/// @brief Give the live voices' sample parts the new unison count: a part that comes plays on from its neighbour,
	/// a part that goes lets go of its clusters. The count, detunes and level are already the new ones.
	void revoiceUnison(int32_t oldNum, int32_t newNum, ModelStackWithSoundFlags* modelStack);
	Error readFromFile(Deserializer& reader, ModelStackWithModControllable* modelStack, int32_t readAutomationUpToPos,
	                   ArpeggiatorSettings* arpSettings);
	/// @param knobsSong   The song whose table holds the sound's learned knobs (the one being saved, or the one a
	///                    preset is saved from), or null for none.
	/// @param arpSettings The arp a sound's element carries (a kit row's, or a synth preset's from its clip), or null.
	/// @param arpRecord   That arp's record, which its settings are written from; null where it has none.
	void writeToFile(Serializer& writer, bool savingSong, ParamManager* paramManager, Song* knobsSong,
	                 ArpeggiatorSettings* arpSettings, const deluge::project::ArpRecord* arpRecord,
	                 const char* pathAttribute = NULL);

	void voiceUnassigned(ModelStackWithSoundFlags* modelStack);
	bool isSourceActiveCurrently(int32_t s, const deluge::players::ParamReads& reads);
	bool isSourceActiveCurrently(int32_t s, ParamManagerForTimeline* paramManager) {
		return isSourceActiveCurrently(s, reads(deluge::players::ManagerReads{*paramManager}));
	}
	bool isSourceActiveEverDisregardingMissingSample(int32_t s, const deluge::players::ParamReads& reads);
	bool isSourceActiveEverDisregardingMissingSample(int32_t s, ParamManager* paramManager) {
		return isSourceActiveEverDisregardingMissingSample(s, reads(deluge::players::ManagerReads{*paramManager}));
	}
	bool isSourceActiveEver(int32_t s, const deluge::players::ParamReads& reads);
	bool isSourceActiveEver(int32_t s, ParamManager* paramManager) {
		return isSourceActiveEver(s, reads(deluge::players::ManagerReads{*paramManager}));
	}
	bool isNoiseActiveEver(const deluge::players::ParamReads& reads);
	bool isNoiseActiveEver(ParamManagerForTimeline* paramManager) {
		return isNoiseActiveEver(reads(deluge::players::ManagerReads{*paramManager}));
	}
	void noteOn(ModelStackWithThreeMainThings* modelStack, ArpeggiatorBase* arpeggiator, int32_t noteCode,
	            int16_t const* mpeValues, uint32_t sampleSyncLength = 0, int32_t ticksLate = 0,
	            uint32_t samplesLate = 0, int32_t velocity = 64, int32_t fromMIDIChannel = 16);
	void noteOff(ModelStackWithThreeMainThings* modelStack, ArpeggiatorBase* arpeggiator, int32_t noteCode);
	void allNotesOff(ModelStackWithThreeMainThings* modelStack, ArpeggiatorBase* arpeggiator);

	void noteOffPostArpeggiator(ModelStackWithSoundFlags* modelStack, int32_t noteCode = -32768);
	void noteOnPostArpeggiator(ModelStackWithSoundFlags* modelStack, int32_t newNoteCodeBeforeArpeggiation,
	                           int32_t newNoteCodeAfterArpeggiation, int32_t velocity, int16_t const* mpeValues,
	                           uint32_t sampleSyncLength, int32_t ticksLate, uint32_t samplesLate,
	                           int32_t fromMIDIChannel = 16);
	/// @brief Send a per-note or channel expression change on the sound's MIDI out channel, if it has one: pressure
	///        only, as poly or channel aftertouch.
	void sendPolyphonicExpressionToMidiOut(int32_t newValue, int32_t expressionDimension, int32_t channelOrNoteNumber,
	                                       MIDICharacteristic whichCharacteristic);

	int16_t getMaxOscTranspose(InstrumentClip* clip);
	int16_t getMinOscTranspose();
	[[nodiscard]] SynthMode getSynthMode() const { return synth_.config().engine.mode; }
	/// @brief Whether the engine plays the oscillator slots and the noise: subtractive and ring mod do; FM plays only
	/// their pitches as carriers and the DX7 plays none.
	[[nodiscard]] bool playsSlots() const {
		return deluge::instruments::classic::audio::engine_table::holds_oscillators(getSynthMode());
	}
	/// @brief What this Sound's voices are made of, as far as their cost goes.
	[[nodiscard]] VoiceKind voiceKind() const;

	virtual bool isDrum() { return false; }
	void setupAsSample(ParamManagerForTimeline* paramManager);
	void recalculateAllVoicePhaseIncrements(ModelStackWithSoundFlags* modelStack);
	/// @brief Report the files of every sample or wavetable source to @p visitor, in source order. Loads nothing.
	/// @param visitor Receives a demand for each source's audio file and a checkpoint before each one.
	/// @return Walk::Stop if a checkpoint stopped the walk.
	deluge::storage::Walk walkSourceDemands(deluge::storage::SampleLoadVisitor& visitor);
	bool envelopeHasSustainCurrently(int32_t e, const deluge::players::ParamReads& reads);
	bool envelopeHasSustainCurrently(int32_t e, ParamManagerForTimeline* paramManager) {
		return envelopeHasSustainCurrently(e, reads(deluge::players::ManagerReads{*paramManager}));
	}
	bool envelopeHasSustainEver(int32_t e, const deluge::players::ParamReads& reads);
	bool envelopeHasSustainEver(int32_t e, ParamManagerForTimeline* paramManager) {
		return envelopeHasSustainEver(e, reads(deluge::players::ManagerReads{*paramManager}));
	}
	bool renderingOscillatorSyncCurrently(const deluge::players::ParamReads& reads);
	bool renderingOscillatorSyncCurrently(ParamManagerForTimeline* paramManager) {
		return renderingOscillatorSyncCurrently(reads(deluge::players::ManagerReads{*paramManager}));
	}
	bool renderingOscillatorSyncEver(const deluge::players::ParamReads& reads);
	bool renderingOscillatorSyncEver(ParamManager* paramManager) {
		return renderingOscillatorSyncEver(reads(deluge::players::ManagerReads{*paramManager}));
	}
	void setupAsBlankSynth(ParamManager* paramManager, bool is_dx = false);
	void setupAsDefaultSynth(ParamManager* paramManager);
	/// @brief Write a sound's params: its patched and unpatched values, envelopes and cables.
	/// @param mode The sound's synth mode: only its engine's params, and the sound's own, are written.
	static void writeParamsToFile(Serializer& writer, ParamManager* paramManager, bool writeAutomation, SynthMode mode);
	static void readParamsFromFile(Deserializer& reader, ParamManagerForTimeline* paramManager,
	                               int32_t readAutomationUpToPos);
	static void initParams(ParamManager* paramManager);
	static Error createParamManagerForLoading(ParamManagerForTimeline* paramManager);
	int32_t hasAnyTimeStretchSyncing(ParamManagerForTimeline* paramManager, bool getSampleLength = false,
	                                 int32_t note = 0);
	int32_t hasCutOrLoopModeSamples(ParamManagerForTimeline* paramManager, int32_t note, bool* anyLooping = nullptr);
	bool hasCutModeSamples(ParamManagerForTimeline* paramManager);
	bool allowsVeryLateNoteStart(InstrumentClip* clip, ParamManagerForTimeline* paramManager);
	void fastReleaseAllVoices(ModelStackWithSoundFlags* modelStack);
	void recalculatePatchingToParam(uint8_t p, ParamManager* paramManager);
	/// @brief As recalculatePatchingToParam() on a manager, from @p reads.
	void recalculatePatchingToParam(uint8_t p, const deluge::players::ParamReads& reads);
	virtual void setupPatchingForAllParamManagers(Song* song) {}
	// void channelAftertouchReceivedFromInputMIDIChannel(int32_t newValue);
	void reassessRenderSkippingStatus(ModelStackWithSoundFlags* modelStack, bool shouldJustCutModFX = false);
	/// @brief The reverb's auto duck's search past this sound: its send, when @p paramManager holds one unautomated and
	/// it beats @p best; then how it ducks the return.
	/// @param best The best so far.
	/// @param paramManager The params the sound plays: its clip's or, for a drum, its note row's.
	/// @return The new best.
	[[nodiscard]] deluge::model::ReverbCandidate reverbCandidate(deluge::model::ReverbCandidate best,
	                                                             const deluge::players::ParamReads& reads);
	[[nodiscard]] deluge::model::ReverbCandidate reverbCandidate(deluge::model::ReverbCandidate best,
	                                                             ParamManagerForTimeline& paramManager) {
		const deluge::players::ManagerReads managerReads{paramManager};
		return reverbCandidate(best, reads(managerReads));
	}
	virtual bool readTagFromFile(Deserializer& reader, char const* tagName) = 0;
	void detachSourcesFromAudioFiles();

	// Yup, inlining this helped a tiny bit.
	[[gnu::always_inline]] int32_t getSmoothedPatchedParamValue(int32_t p,
	                                                            const deluge::players::ParamReads& reads) const {
		if (paramLPF.p == p) {
			return paramLPF.currentValue;
		}
		return reads.patched(p);
	}
	[[gnu::always_inline]] int32_t getSmoothedPatchedParamValue(int32_t p, ParamManager& paramManager) const {
		return getSmoothedPatchedParamValue(p, deluge::players::ManagerReads{paramManager});
	}

	/// @brief Which preset values a MatrixBlock gathers: the routed destinations' (the per-block patching reads only
	/// those) or every param's (the initial patching and a recalculation of a param with no cables).
	enum class PresetGather : uint8_t { ROUTED, ALL };

	/// @brief Gather what the matrix reads beside its program into a MatrixBlock, as copies: the program, the preset
	/// values
	/// @p gather asks for (the smoothed one for the param being smoothed, as getSmoothedPatchedParamValue gives) and
	/// each routed cable's depth.
	deluge::synth::matrix::MatrixBlock matrixBlock(const deluge::players::ParamReads& reads, PresetGather gather) const;
	deluge::synth::matrix::MatrixBlock matrixBlock(ParamManager& paramManager, PresetGather gather) const {
		return matrixBlock(deluge::players::ManagerReads{paramManager}, gather);
	}

	void notifyValueChangeViaLPF(int32_t p, bool shouldDoParamLPF, const deluge::bridge::LaneTarget& lane,
	                             int32_t oldValue, int32_t newValue, bool fromAutomation);
	/// @brief As notifyValueChangeViaLPF() with a lane, the owner stack built by @p ownerStack into the memory given.
	void notifyValueChangeViaLPF(int32_t p, bool shouldDoParamLPF,
	                             deluge::base::function_ref<ModelStackWithThreeMainThings*(void*)> ownerStack,
	                             int32_t oldValue, int32_t newValue, bool fromAutomation);
	/// @brief A value this sound's player plays changed from @p old_value to @p new_value: the sound's reactions (the
	///        param LPF, the patching, the arp rate, the reverb, the view), which the managers no longer make for the
	///        sets a player plays. [render], or [interaction] with the render held off (a command).
	void playedValueChanged(deluge::players::SetKind kind, int32_t key, int32_t old_value, int32_t new_value);
	/// @brief The sound's reactions to a value of @p manager's sets changing from @p old_value to @p new_value (the
	/// param
	///        LPF and the reverb flag of a patched param, the patching of a cable, the arp rate): the one body both a
	///        player (playedValueChanged) and a set no player plays (players::reactUnplayed) run.
	/// @param automated  Whether the param is automated (a reverb send automated leaves the reverb to its lane).
	/// @param ownerStack Builds the sound's owner stack with @p manager's params into the memory given.
	void reactToValueChange(deluge::players::SetKind kind, int32_t key, int32_t old_value, int32_t new_value,
	                        ParamManager& manager, bool automated,
	                        deluge::base::function_ref<ModelStackWithThreeMainThings*(void*)> ownerStack);
	/// @brief The stack of this sound as its owner plays it, with @p manager's params, in @p memory
	/// (MODEL_STACK_MAX_SIZE).
	[[nodiscard]] virtual ModelStackWithThreeMainThings* playerOwnerStack(void* memory, ParamManager* manager) = 0;
	/// @brief The params its owner binds its player to now (its active clip's, a kit row's, its clipless set; the
	///        sample preview's), found afresh each time: what its reactions build their stack with. Null for none.
	[[nodiscard]] virtual ParamManagerForTimeline* playedParams() = 0;
	void deleteMultiRange(int32_t s, int32_t r);
	void wontBeRenderedForAWhile();
	virtual ArpeggiatorBase* getArp() = 0;

	deluge::dsp::UQ<32> getSyncedLFOPhaseIncrement(const deluge::instruments::classic::state::LfoState& config);

	/// @brief Does this sound have any active voices?
	[[nodiscard]] bool hasActiveVoices() const override {
		return synth_.voices().read([](const SoundVoiceHost::List& voices) { return !voices.empty(); });
	}

	/// @brief The engine the sound's engine view reads as: its mode, and in subtractive its first source's kind.
	[[nodiscard]] deluge::plugin::EngineKind engineViewKind() const;
	/// @brief [interaction] The local params' final values from @p paramManager's knobs alone, every source at zero:
	/// what a voice would start from, for an engine drawing while nothing sounds.
	void restingLocalFinals(ParamManager& paramManager,
	                        std::span<int32_t, deluge::modulation::params::LOCAL_LAST> out) const;

	/// @brief Get the number of active voices
	[[nodiscard]] size_t numActiveVoices() const {
		return synth_.voices().read([](const SoundVoiceHost::List& voices) { return voices.size(); });
	}

	/// @brief Immediately ends all active voices
	void killAllVoices() override;

	/// @brief The rating of the voice the host's cull would take from this sound (pool's cull_rating()), or none.
	/// @param skipCullFading Leaves out voices already fading at the cull rate (terminate and force-release do).
	[[nodiscard]] std::optional<uint32_t> cullRating(bool skipCullFading) const;
	/// @brief Culls the voice cullRating() names, freeing it when the cull stops it (pool's cull()).
	/// @param kind How it is culled.
	/// @param increment The release increment, for FAST_RELEASE.
	void cull(deluge::plugin::CullKind kind, uint32_t increment = 0);
	/// @brief The sound's voices, to read through the pool with the render excluded.
	/// @return The pool.
	[[nodiscard]] const deluge::instruments::classic::VoicePool<SoundVoiceHost>& voicePool() const {
		return synth_.voices();
	}
	/// @brief The cycles a new voice of this Sound is predicted to cost per 128-frame block: its measured cost, or
	/// its kind's prior until it has one.
	[[nodiscard]] uint32_t predictedVoiceCycles() const {
		return voiceCost_.per_block(deluge::audio::kPriorCyclesPerVoiceBlock[static_cast<size_t>(voiceKind())]);
	}

	// Voiced overrides
	bool anyNoteIsOn() override;
	bool allowNoteTails(ModelStackWithSoundFlags* modelStack, bool disregardSampleLoop = false) override;
	void prepareForHibernation() override;
	void process_postarp_notes(ModelStackWithSoundFlags* modelStackWithSoundFlags, ArpeggiatorSettings* arpSettings,
	                           ArpReturnInstruction instruction);

	virtual const char* getName() { return nullptr; }

protected:
	/// @brief An immediate expression change on @p voice: @p voiceLevelValue for dimension @p s, beside the sound's
	/// monophonic value.
	void voiceExpressionImmediate(SoundVoice& voice, int32_t voiceLevelValue, int32_t s);
	/// @brief The sound's voices, for its kinds to change in place through the pool.
	/// @return The pool.
	[[nodiscard]] deluge::instruments::classic::VoicePool<SoundVoiceHost>& editableVoicePool() {
		return synth_.voices();
	}

private:
	friend struct SoundVoiceHost;

	/// [audio] When this is the watched sound, its newest voice's local values into this block's engine view
	/// (processing/engines/engine_watch.h), a block of @p frames.
	void reportEngineView(uint32_t frames);
	/// [audio] The engine view's extra for @p record's kind from @p voices (newest last): a DX7's op levels, a
	/// sample's play positions.
	void fillEngineViewExtra(deluge::plugin::EngineView& record, const SoundVoiceHost::List& voices);

	/// Restarts a synced global @p lfo and moves it to where the transport stands in its period.
	void resyncGlobalLFOs(deluge::instruments::classic::types::LfoResync kind);
	/// Applies a resync requested off the render tier, if one waits and @p on_render.
	void take_lfo_resync(bool on_render);
	void resyncGlobalLFO(deluge::instruments::classic::audio::modulation::Lfo& lfo, LFO_ID lfoId,
	                     deluge::instruments::classic::types::LfoResync kind);

	/// @brief What a note-on or note-off reads of this sound beside its voices, read once.
	/// @param modelStack The note's model stack.
	/// @return The facts.
	[[nodiscard]] deluge::synth::NoteFacts noteFacts(ModelStackWithSoundFlags* modelStack);

	// --- A voice's lifecycle, reading this sound (sound_voices.cpp)
	/// @brief Binds a new voice's source slots to its ports and to this sound's live inputs.
	void bindVoice(SoundVoice& voice);
	/// @brief Frees @p voice's sources and marks it for the render's sweep, then reassesses the skipping status.
	/// @param modelStack The model stack for the reassess, or null (a song swap has none).
	void unassignVoice(SoundVoice& voice, ModelStackWithSoundFlags* modelStack);
	/// @brief The voice's rating in the cull order (higher is culled sooner), for this sound as it is now.
	[[nodiscard]] uint32_t voiceRating(const SoundVoice& voice) const;
	/// @brief Recomputes @p voice's phase increments for its note.
	void calculateVoicePhaseIncrements(SoundVoice& voice, ModelStackWithSoundFlags& flags);
	/// @brief Marks @p voice's files as let go and builds its note-off's release.
	[[nodiscard]] deluge::synth::ReleaseInfo
	prepareVoiceRelease(SoundVoice& voice, ParamManagerForTimeline* paramManager, bool noteTailsAllowed);
	/// @brief After a voice's note-off: the samples' arpeggiated reverse goes back to normal.
	void voiceReleased();
	/// @brief Source @p s's sample zone moved under @p voice's note.
	/// @return False if the voice must be unassigned now.
	bool voiceSampleZoneChanged(SoundVoice& voice, ModelStackWithSoundFlags& flags, int32_t s, MarkerType marker);
	/// @brief What differs between this sound's voices for @p voice's render.
	[[nodiscard]] deluge::synth::VoiceBlock voiceBlock(const SoundVoice& voice) const;
	/// @brief @p voice's sources as this block left them, to the parameter dump (a host render's only).
	void dumpVoiceSources(const SoundVoice& voice, const deluge::synth::matrix::MatrixBlock& controlBlock,
	                      const deluge::instruments::classic::audio::voicing::SoundConfig& config,
	                      const deluge::instruments::classic::audio::backend::BlockValues& cfg) const;

	/// @brief Its voices' measured cost per 128-frame block: written by the render, read by a note-on with the render
	/// excluded.
	deluge::audio::VoiceCost voiceCost_;
	/// @brief The Deluge instrument's settings for this sound while it has no slot (bindSlot).
	deluge::instruments::classic::SoundState ownedState_;
	/// @brief The sound's routing while it has no slot (bindSlot).
	deluge::project::SoundRouting ownedRouting_;
	/// @brief The model holding the sound's slot, or nullptr while it plays its own state.
	deluge::project::Song* slotModel_{nullptr};
	/// @brief The sound's slot in slotModel_.
	deluge::project::SlotAddress slotAddress_{};
	/// @brief Count one destruction that found live voices (see soundsDestroyedWithLiveVoices()).
	static void noteDestroyedWithLiveVoices();

	template <deluge::modulation::params::Global P>
	deluge::dsp::UQ<32> getGlobalLFOPhaseIncrement(LFO_ID lfoId);
	void ensureKnobReferencesCorrectVolume(ModKnob& knob);
	Error readTagFromFileOrError(Deserializer& reader, char const* tagName, ParamManagerForTimeline* paramManager,
	                             int32_t readAutomationUpToPos, ArpeggiatorSettings* arpSettings, Song* song);

	void stopSkippingRendering(ArpeggiatorSettings* arpSettings);
	void startSkippingRendering(ModelStackWithSoundFlags* modelStack);
	void getArpBackInTimeAfterSkippingRendering(ArpeggiatorSettings* arpSettings);
	void doParamLPF(int32_t numSamples, ModelStackWithSoundFlags* modelStack);
	void stopParamLPF(ModelStackWithSoundFlags* modelStack);

	bool renderingVoicesInStereo(ModelStackWithSoundFlags* modelStack);
	void setupDefaultExpressionPatching(ParamManager* paramManager);

	/// @brief The sound's effect settings and the render's copy of them.
	deluge::model::EffectsBinding effectsBinding_;
	/// @brief The sound's effects after its voices; outlives synth_'s voices, whose teardown reads its delay.
	deluge::effects::FxSection fxSection_;
	/// @brief The learned knobs the sound holds outside a song's table.
	deluge::model::KnobCarrier knobs_;
	/// @brief Set by a read whose element held an arpeggiator.
	bool arp_read_{false};

	/// @brief What the sound's voice pool draws on; declared before the synth, whose pool holds it.
	SoundVoiceHost voiceHost_{this};
	/// @brief The sound's synth: its config and its voices. Only the pool edits the voice list, each edit inside an
	/// AudioExcludedSection (free on the audio tier, the render walking every Sound's voices) and reported to the
	/// structural-edit probe (util/structural_edit_probe.h).
	deluge::instruments::classic::DelugeSynth::Instance<SoundVoiceHost> synth_{voiceHost_};

	static void noteVoicesEdit();

private:
	deluge::players::SoundPlayer player_{*this}; ///< see player()
};

#ifdef DELUGE_HOST
/// @return [host] Initial patchings run off the render with it live (Sound::performInitialPatching writes the values
///         the render plays from), since boot.
[[nodiscard]] uint32_t sound_unheld_initial_patchings() noexcept;
#endif
