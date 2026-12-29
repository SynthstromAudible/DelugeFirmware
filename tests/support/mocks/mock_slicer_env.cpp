/*
 * Copyright © 2026 Synthstrom Audible Limited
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

#include "mock_slicer_env.h"
#include "base/error.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/state_access.h"
#include "instruments/classic/words.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/instrument.h"
#include "model/lane_change.h"
#include "model/project_bridge/param_held.h"

#include "definitions_cxx.hpp"
#include "gui/views/instrument_clip_root.h"
#include "model/clip/clip.h"
#include "model/edits/param_address_for.h"
#include "model/edits/set_engine_setting.h"
#include "model/edits/set_param_value.h"
#include "model/edits/set_source_ranges.h"
#include "model/edits/setting_step.h"
#include "model/instrument/kit.h"
#include "model/instrument/sound_target.h"
#include "model/model_stack.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/setting_apply.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/project_bridge/source_bridge.h"
#include "model/sample/sample.h"
#include "modulation/params/lane_retire.h"
#include "modulation/params/param.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_manager.h"
#include "plugin/types/setting.h"
#include "processing/sound/sound_drum.h"
#include "project/clip_address.h"
#include "project/instrument_slot.h"
#include "project/param_address.h"
#include "project/setting_group.h"
#include "storage/audio/async_sample_load.h"
#include "storage/audio/audio_file.h"
#include "storage/audio/audio_load_context.h"
#include "storage/audio/sample_load_walk.h"
#include "storage/multi_range/multisample_range.h"
#include "ui/scenes/bind/ports/audition_voices.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

/// Raw, zeroed backing for one object of type `T`.
///
/// The firmware types below are reached by member access only -- no constructor of theirs is ever
/// run, because running one would drag in the whole model layer this binary deliberately does not
/// link. Zeroed storage is exactly what the audition path expects to find in every field it reads
/// (empty range lists, null audio file, no active voices).
template <typename T>
struct RawObject {
	alignas(alignof(T)) unsigned char bytes[sizeof(T)];
	T* get() { return reinterpret_cast<T*>(bytes); }
	void zero() { std::memset(bytes, 0, sizeof(bytes)); }
};

RawObject<Kit> g_kit;
RawObject<SoundDrum> g_drum;
RawObject<MultisampleRange> g_range;
RawObject<Sample> g_sample;
RawObject<Clip> g_clip;
RawObject<ParamManager> g_paramManager;
RawObject<AutoParam> g_autoParam;

/// The one `ParamCollection` the audition path asks for an `AutoParam` from. Every other member is
/// a do-nothing override: `ParamCollection`'s interface is 15 pure virtuals wide and the audition
/// touches exactly one of them.
class FakeParamCollection final : public ParamCollection {
public:
	FakeParamCollection() : ParamCollection(sizeof(FakeParamCollection), nullptr) {}

	AutoParam* findAutoParam(int32_t) override { return g_autoParam.get(); }

	ModelStackWithAutoParam* getAutoParamFromId(ModelStackWithParamId* modelStack, bool allowCreation) override {
		// The ModelStack classes are same-memory views of one buffer, which is how the real
		// collections answer this too.
		auto* withAutoParam = reinterpret_cast<ModelStackWithAutoParam*>(modelStack);
		withAutoParam->autoParam = g_autoParam.get();
		return withAutoParam;
	}

	Error clone(ParamCollection*& result, bool copyAutomation, int32_t reverseDirectionWithLength) const override {
		return Error::INSUFFICIENT_RAM;
	}
	void grabValuesFromPos(uint32_t pos, ModelStackWithParamCollection* modelStack) override {}
	void generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength, uint32_t newLength,
	                     bool shouldPingpong) override {}
	void trimToLength(uint32_t newLength, ModelStackWithParamCollection* modelStack, bool maySetupPatching) override {}
	void shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount,
	                       int32_t effectiveLength) override {}
	void deleteAllAutomation(ModelStackWithParamCollection* modelStack) override {}
	deluge::modulation::params::Kind getParamKind() const override { return deluge::modulation::params::Kind::Patched; }
};

FakeParamCollection* g_paramCollection = nullptr;

} // namespace

namespace deluge::test {

Sample* g_preview_sample = nullptr;
LoadAnswer loadAnswer = LoadAnswer::Loaded;
int32_t auditionNoteCount = 0;
int32_t lastAuditionOn = -1;
std::vector<instruments::classic::state::SourceRange> lastAppliedRanges;

void resetSlicerEnv() {
	loadAnswer = LoadAnswer::Loaded;
	auditionNoteCount = 0;
	lastAuditionOn = -1;
	lastAppliedRanges.clear();

	g_kit.zero();
	g_drum.zero();
	g_range.zero();
	g_sample.zero();
	g_clip.zero();
	g_paramManager.zero();
	g_autoParam.zero();

	static FakeParamCollection collection;
	g_paramCollection = &collection;

	// The std::string members are the only ones that cannot be left as zeroed bytes.
	new (&g_range.get()->sampleHolder.filePath) std::string();
	new (&g_sample.get()->filePath) std::string("SAMPLES/SLICE.WAV");

	// The drum's record, which the slicer's zone edits copy, change and hand to applyRanges: one range, as the mock's
	// first range is.
	// The zeroed drum has no slot, so it plays its own state: made here in its zeroed storage.
	std::construct_at(&const_cast<deluge::instruments::classic::SoundState&>(g_drum.get()->state()),
	                  deluge::instruments::classic::with_ranges(deluge::instruments::classic::SoundState{},
	                                                            deluge::instruments::classic::SourceId::A,
	                                                            {instruments::classic::state::SourceRange{}}));

	// AUDIO, so graphicsRoutine()'s voice-position lookup short-circuits before it reaches the
	// voice machinery. It is the deferral re-ask at the top of that function the specs are after.
	const_cast<ClipType&>(g_clip.get()->type) = ClipType::AUDIO;

	// getPatchedParamSetSummary() hands back summaries[1]; the audition asks it for an AutoParam.
	g_paramManager.get()->summaries[1].paramCollection = g_paramCollection;

	g_preview_sample = g_sample.get();
}

} // namespace deluge::test

// ---------------------------------------------------------------------------------------------
// The collaborators the audition path actually calls.
// ---------------------------------------------------------------------------------------------

Kit* getCurrentKit() {
	return g_kit.get();
}

Clip* getCurrentClip() {
	return g_clip.get();
}

ModelStackWithThreeMainThings* deluge::model::modelStackFor(const SoundTarget&, void* memory) {
	std::memset(memory, 0, MODEL_STACK_MAX_SIZE);
	auto* modelStack = static_cast<ModelStackWithThreeMainThings*>(memory);
	modelStack->paramManager = g_paramManager.get();
	return modelStack;
}

// The osc-volume lane the slicer resets: no lane here has an address, so there is none to reset.
std::optional<deluge::bridge::LaneTarget> deluge::model::patchedLaneFor(const SoundTarget& /*target*/,
                                                                        int32_t /*paramId*/) {
	return std::nullopt;
}
deluge::project::DocAutoParam* deluge::bridge::doc_of(const LaneTarget& /*lane*/) {
	return nullptr;
}

AudioFileHolder* deluge::model::audioFileHolderFor(const SoundTarget&) {
	return &g_range.get()->sampleHolder;
}

void deluge::model::cutSound(const SoundTarget&) {
}

// The slicer's retype of a first drum that is not a sample oscillator: the audition specs never begin a slice.
void deluge::model::setOscTypeFor(SoundTarget& /*target*/, deluge::instruments::classic::types::OscType /*type*/) {
}

MultiRange* SourceResources::getOrCreateFirstRange() {
	return g_range.get();
}

// The mock world's drum has no slot: it plays its own state.
const deluge::instruments::classic::SoundState& Sound::state() const {
	return ownedState_;
}

MultiRange* Sound::getOrCreateFirstRange(int32_t /*s*/) {
	return g_range.get();
}

namespace deluge::storage {

/// The one seam that matters: a load of one holder, whose every tick answers `deluge::test::loadAnswer`. A load that
/// lands binds the mock sample, exactly as the real load binds what it finds.
AsyncSampleLoad::AsyncSampleLoad(Root root, AudioLoadContext* context)
    : root_(std::move(root)), callerContext_(context), context_(context) {
}

AsyncSampleLoad AsyncSampleLoad::forHolder(const SampleDemand& demand, AudioLoadContext* context) {
	return AsyncSampleLoad(demand, context);
}

AsyncSampleLoad::Progress AsyncSampleLoad::tick() {
	if (progress_.state != State::Loading) {
		return progress_;
	}
	progress_.ticks++;
	switch (deluge::test::loadAnswer) {
	case deluge::test::LoadAnswer::Loading:
		break;
	case deluge::test::LoadAnswer::Loaded:
		std::get<SampleDemand>(root_).holder->audioFile = reinterpret_cast<AudioFile*>(g_sample.get());
		progress_.state = State::Loaded;
		break;
	case deluge::test::LoadAnswer::Stalled:
		progress_.state = State::Failed;
		progress_.reason = Reason::Stalled;
		break;
	}
	return progress_;
}

// The walk's callbacks. A load of one holder walks nothing; these exist because they give the class its vtable.
Walk AsyncSampleLoad::rangeCheckpoint(int32_t /*rangeIndex*/) {
	return Walk::Continue;
}
Walk AsyncSampleLoad::drumCheckpoint() {
	return Walk::Continue;
}
void AsyncSampleLoad::clipCheckpoint() {
}
void AsyncSampleLoad::beginInstrumentScope(std::string_view /*dirPath*/, std::string_view /*name*/, ThingType /*thing*/,
                                           ScopeRule /*rule*/) {
}
void AsyncSampleLoad::endInstrumentScope() {
}
void AsyncSampleLoad::demand(const SampleDemand& /*demand*/) {
}

// The mock never asks the loader for anything, so there is nothing to forget.
AsyncSampleLoad::OutstandingRequests::OutstandingRequests(OutstandingRequests&& other) noexcept
    : paths_{std::exchange(other.paths_, {})} {
}
AsyncSampleLoad::OutstandingRequests&
AsyncSampleLoad::OutstandingRequests::operator=(OutstandingRequests&& other) noexcept {
	paths_ = std::exchange(other.paths_, {});
	return *this;
}
AsyncSampleLoad::OutstandingRequests::~OutstandingRequests() = default;

} // namespace deluge::storage

namespace {

/// The audition's sound: counts its notes, the rest inert.
class CountingVoices final : public deluge::ui::scenes::bind::AuditionVoices {
public:
	[[nodiscard]] deluge::ui::scenes::bind::AuditionFacts facts(deluge::project::ClipAddress /*clip*/) const override {
		return {};
	}
	void prepare(deluge::project::ClipAddress /*clip*/, bool /*close_nudge*/) override {}
	bool make_active(deluge::project::ClipAddress /*clip*/) override { return true; }
	[[nodiscard]] deluge::ui::scenes::bind::AuditionTarget target(deluge::project::ClipAddress /*clip*/, uint8_t /*y*/,
	                                                              bool /*active*/) const override {
		return {};
	}
	void range_follow(deluge::project::ClipAddress /*clip*/, uint8_t /*y*/) override {}
	void record(deluge::project::ClipAddress /*clip*/, uint8_t /*y*/, std::optional<uint8_t> /*velocity*/,
	            bool /*early*/) override {}
	void hold(deluge::project::ClipAddress /*clip*/, uint8_t /*y*/) override {}
	void select(deluge::project::ClipAddress /*clip*/, uint8_t /*y*/) override {}
	void let_go(deluge::project::ClipAddress /*clip*/, uint8_t /*y*/, bool /*forget*/) override {}
	void sound(deluge::project::ClipAddress /*clip*/, uint8_t /*y*/, uint8_t /*velocity*/,
	           uint32_t /*sync_length*/) override {
		deluge::test::auditionNoteCount++;
		deluge::test::lastAuditionOn = 1;
	}
	void silence(deluge::project::ClipAddress /*clip*/, uint8_t /*y*/) override {
		deluge::test::auditionNoteCount++;
		deluge::test::lastAuditionOn = 0;
	}
	void preview(bool /*allowed*/) override {}
	void enter_auditioning() override {}
	void pressed(deluge::project::ClipAddress /*clip*/, uint8_t /*y*/, bool /*row_changed*/) override {}
	deluge::ui::scenes::bind::ShownNote shown(deluge::project::ClipAddress /*clip*/, uint8_t /*y*/) override {
		return std::nullopt;
	}
	void auditions_ended() override {}
	void close_row_edits() override {}
	void auditions_cancelled() override {}
	void render_sidebar(uint32_t /*rows*/) override {}
};

} // namespace

namespace deluge::test {

deluge::ui::scenes::bind::AuditionVoices& auditionVoices() {
	static CountingVoices voices;
	return voices;
}

project::ClipAddress auditionClip() {
	return {};
}

} // namespace deluge::test

// ---------------------------------------------------------------------------------------------
// Everything else `slice_core.cpp` references. None of it runs in the audition specs -- these exist so
// the real translation unit links. Value-returning symbols use DELUGE_STUB_RET, so a future spec
// that drives one gets a defined (if inert) answer rather than an undefined return; see that
// macro's comment for the failure mode this avoids.
// ---------------------------------------------------------------------------------------------

/// Define a do-nothing function under an explicit mangled name.
///
/// The asm label means the definition need not restate the real declaration, which for a member
/// would drag another header's worth of model layer in here. A member's `this` is just a leading
/// argument the stub ignores, and the SysV ABIs (i386 and x86-64) are caller-cleanup, so a nullary
/// stub is call-compatible with any non-variadic signature.
///
/// USE ONLY FOR A FUNCTION RETURNING void. A `void` stub standing in for a value-returning function
/// leaves its caller reading an undefined return -- garbage at runtime, NOT a link error, i.e. the
/// one failure mode of this file that is silent. Value-returning symbols go through
/// DELUGE_STUB_RET below, so the return is defined even for a spec that has not been written yet.
#define DELUGE_STUB_FN(id, mangled)                                                                                    \
	void id() asm(mangled);                                                                                            \
	void id() {                                                                                                        \
	}

/// As DELUGE_STUB_FN, but for a function that returns a value: @p type is its real return type and
/// @p value the answer every call gets.
#define DELUGE_STUB_RET(id, mangled, type, value)                                                                      \
	type id() asm(mangled);                                                                                            \
	type id() {                                                                                                        \
		return value;                                                                                                  \
	}

/// Zeroed storage under an explicit mangled name, for a vtable or a global whose type is never
/// touched here. Over-aligned rather than left at `unsigned char[]`'s natural alignment of 1: some
/// of these ARE accessed through their real type, which UBSan reports as
/// a misaligned access at alignment 1 even where x86 tolerates it.
#define DELUGE_STUB_DATA(id, mangled, bytes) alignas(std::max_align_t) unsigned char id[bytes] asm(mangled) = {};

// `SoundDrum::killAllVoices()` IS entered (SliceCore::unbind_first_drum calls it) but is stubbed under
// its mangled name rather than written out as a member definition: defining a member of `SoundDrum`
// here makes this the translation unit that emits `SoundDrum`'s vtable, and that vtable names every
// virtual in the Sound hierarchy -- i.e. the whole synth. The vtable is stubbed
// as data below instead; nothing in these specs ever dispatches through it.
DELUGE_STUB_FN(stub_soundDrumKillAllVoices, "_ZN9SoundDrum13killAllVoicesEv")

DELUGE_STUB_RET(stub_multisampleRangeGetAudioFileHolder, "_ZN16MultisampleRange18getAudioFileHolderEv",
                AudioFileHolder*, &g_range.get()->sampleHolder)
DELUGE_STUB_RET(stub_getCurrentInstrument, "_Z20getCurrentInstrumentv", Instrument*, nullptr)
DELUGE_STUB_RET(stub_getCurrentInstrumentClip, "_Z24getCurrentInstrumentClipv", InstrumentClip*, nullptr)
DELUGE_STUB_FN(stub_audioEngineStopAnyPreviewing, "_ZN11AudioEngine17stopAnyPreviewingEv")
DELUGE_STUB_RET(stub_voiceSampleGetPlaySample, "_ZN11VoiceSample13getPlaySampleEP6SampleP19SamplePlaybackGuide",
                int32_t, 0)
DELUGE_STUB_RET(stub_paramManagerSetupWithPatching, "_ZN12ParamManager17setupWithPatchingEv", Error, Error::NONE)
DELUGE_STUB_FN(stub_paramManagerDtor, "_ZN12ParamManagerD2Ev")
DELUGE_STUB_FN(stub_sampleHolderSetAudioFile, "_ZN12SampleHolder12setAudioFileEP9AudioFilebbi")

DELUGE_STUB_FN(stub_instrumentClipAssignDrums,
               "_ZN14InstrumentClip21assignDrumsToNoteRowsEP29ModelStackWithTimelineCounterbi")
// A slice's new rows raise the row-colour notice; no drain runs here.
DELUGE_STUB_RET(stub_notifyDirty, "_ZN6deluge4base6notify5dirtyEv", void*, nullptr)
DELUGE_STUB_FN(stub_notifyDirtySetRaise, "_ZN6deluge4base6notify8DirtySet5raiseENS1_5DirtyE")
// ~Sound gives its delay's tapes back, ends the song's stutter if its chain plays it, and destroys its chain, whose mod
// FX and granular free their blocks.
DELUGE_STUB_FN(stub_releaseDelayMemory, "_ZN6deluge5model18releaseDelayMemoryERNS_7effects5DelayE")
DELUGE_STUB_FN(stub_endStutterIfStuttering, "_ZN6deluge5model22endStutterIfStutteringERKNS_7effects9ChainCoreE")
DELUGE_STUB_FN(stub_modFxDtor, "_ZN6deluge7effects5ModFxD1Ev")
DELUGE_STUB_FN(stub_granularDtor, "_ZN6deluge7effects8GranularD1Ev")
// ~Sound lets its player go; the slicer never binds one.
DELUGE_STUB_FN(stub_soundPlayerDtor, "_ZN6deluge7players11SoundPlayerD1Ev")
DELUGE_STUB_FN(stub_sampleHolderForVoiceClaimClusterReasons, "_ZN20SampleHolderForVoice19claimClusterReasonsEbi")
DELUGE_STUB_FN(stub_paramManagerForTimelineCtor, "_ZN23ParamManagerForTimelineC1Ev")
DELUGE_STUB_RET(stub_kitDrumAt, "_ZNK3Kit7drum_atEi", Drum*, static_cast<Drum*>(g_drum.get()))
DELUGE_STUB_FN(stub_kitResetDrumTempValues, "_ZN3Kit19resetDrumTempValuesEv")
DELUGE_STUB_FN(stub_kitAddDrum, "_ZN3Kit7addDrumEP4DrumP4Song")
// A slice's further drums and their rows are the sample browser's step: no visit is open here, the kit's record (a
// zeroed Kit) holds no id to adopt them under, and no row is added; the Edits are linked, never applied.
DELUGE_STUB_RET(stub_previewScopeOpenStep, "_ZN6deluge5edits12PreviewScope9open_stepEv",
                std::optional<deluge::edits::StepOpening>, std::nullopt)
DELUGE_STUB_DATA(stub_adoptKitRowDrumVtable, "_ZTVN6deluge5edits15AdoptKitRowDrumE", 64)
DELUGE_STUB_FN(stub_addNoteRowCtor,
               "_ZN6deluge5edits10AddNoteRowC1ENS_7project6ClipIdEiSt8optionalINS2_8KitRowIdEES4_INS2_9NoteRowIdEES4_"
               "IsE")
DELUGE_STUB_FN(stub_addNoteRowDtor, "_ZN6deluge5edits10AddNoteRowD1Ev")
DELUGE_STUB_RET(stub_applyOpening,
                "_ZN6deluge5edits5applyERNS0_7ContextERNS0_14ReversibleEditENS0_11StepOpeningEPP6Action", Error,
                Error::NONE)
DELUGE_STUB_FN(stub_dropHeldParams, "_ZN6deluge6bridge16drop_held_paramsENS0_11ParamHolderE")
DELUGE_STUB_FN(stub_drumCtor, "_ZN4DrumC2EN6deluge7project8DrumTypeE")
DELUGE_STUB_FN(stub_holdParams, "_ZN6deluge6bridge11hold_paramsENS0_11ParamHolderEPK4ClipP23ParamManagerForTimelineb")
DELUGE_STUB_FN(stub_parkParams,
               "_ZN6deluge6bridge11park_paramsER4SongRKSt7variantIJP6OutputP4DrumEER4ClipR23ParamManagerForTimelineb")
DELUGE_STUB_FN(stub_drumSetNameCString, "_ZN4Drum7setNameEPKc")
DELUGE_STUB_FN(stub_drumSetNameString, "_ZN4Drum7setNameEONSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE")
// A drum the slicer builds is in no song's record: a lane name goes to the drum alone (laneSettingFor's unbound arm),
// and the SetSetting Edit it would otherwise issue is never constructed, only linked.
DELUGE_STUB_RET(stub_laneAddressOf, "_ZN6deluge6bridge13laneAddressOfER4DrumR4Song",
                std::optional<deluge::project::LaneAddress>, std::nullopt)
DELUGE_STUB_RET(stub_applyLaneSetting,
                "_ZN6deluge6bridge16applyLaneSettingER4DrumSt17basic_string_viewIcSt11char_traitsIcEERKNS_"
                "13serializationW6delugeW13serializationW5value5ValueE",
                Error, Error::NONE)
DELUGE_STUB_DATA(stub_setSettingVtable, "_ZTVN6deluge5edits10SetSettingE", 64)
// No setting group's table: a lane name the slicer gives its drums is refused before the drum, as the drum's own
// setName stub drops it.
DELUGE_STUB_RET(stub_tableOf, "_ZN6deluge7project8table_ofENS0_14SettingGroupIdE",
                std::span<const deluge::plugin::SettingInfo>, {})
DELUGE_STUB_RET(stub_paramSetDocForParam, "_ZN8ParamSet11docForParamEi", deluge::project::DocAutoParam*, nullptr)
DELUGE_STUB_RET(stub_modelStackWithAutoParamDoc, "_ZNK23ModelStackWithAutoParam3docEv", deluge::project::DocAutoParam*,
                nullptr)
DELUGE_STUB_FN(stub_soundInitParams, "_ZN5Sound10initParamsEP12ParamManager")
DELUGE_STUB_FN(stub_soundSetupAsSample, "_ZN5Sound13setupAsSampleEP23ParamManagerForTimeline")
DELUGE_STUB_FN(stub_soundCtor, "_ZN5SoundC2Ev")
DELUGE_STUB_FN(stub_soundNoteDestroyedWithLiveVoices, "_ZN5Sound27noteDestroyedWithLiveVoicesEv")
// A destroyed drum kills any live voices through its pool's host; the slicer's drums never sound.
DELUGE_STUB_FN(stub_voiceHostUnassign, "_ZNK14SoundVoiceHost8unassignER10SoundVoiceP24ModelStackWithSoundFlags")
DELUGE_STUB_FN(stub_voiceHostRelease, "_ZNK14SoundVoiceHost7releaseER10SoundVoice")
DELUGE_STUB_FN(stub_voiceHostNoteEdit, "_ZN14SoundVoiceHost9note_editEv")
DELUGE_STUB_FN(stub_audioEngineRetireDrum, "_ZN11AudioEngine6retireEP4Drum")
DELUGE_STUB_FN(
    stub_canvasDrawString,
    "_ZN6deluge3hid7display11oled_canvas6Canvas10drawStringESt17basic_string_viewIcSt11char_traitsIcEEiiiiiib")
DELUGE_STUB_FN(stub_canvasDrawRectangle, "_ZN6deluge3hid7display11oled_canvas6Canvas13drawRectangleEiiii")
DELUGE_STUB_FN(stub_canvasClearAreaExact, "_ZN6deluge3hid7display11oled_canvas6Canvas14clearAreaExactEiiii")
DELUGE_STUB_FN(stub_canvasDrawStringCentred, "_ZN6deluge3hid7display11oled_canvas6Canvas17drawStringCentredEPKciiii")
DELUGE_STUB_FN(stub_canvasDrawHorizontalLine, "_ZN6deluge3hid7display11oled_canvas6Canvas18drawHorizontalLineEiii")
/// The Itanium ABI letter for std::size_t on this target: `j` (unsigned int) where it is 32 bits, `m` (unsigned long)
/// where it is 64. A stub whose mangled name has a size_t parameter spells it with this.
#if __SIZEOF_SIZE_T__ == 8
#define DELUGE_MANGLED_SIZE_T "m"
#else
#define DELUGE_MANGLED_SIZE_T "j"
#endif
DELUGE_STUB_RET(stub_memoryAllocFast, "_ZN6deluge6memory10alloc_fastE" DELUGE_MANGLED_SIZE_T DELUGE_MANGLED_SIZE_T,
                void*, nullptr)
DELUGE_STUB_RET(stub_stringFromInt, "_ZN6deluge6string7fromIntB5cxx11Ei" DELUGE_MANGLED_SIZE_T, std::string,
                std::string{})

DELUGE_STUB_FN(stub_sourceSetOscType, "_ZN15SourceResources10setOscTypeEN6deluge10instrument7OscTypeE")
// Re-seeds the source's DOM range records from its engine ranges; the mock source has no DOM to seed.
DELUGE_STUB_FN(stub_sourceDtor, "_ZN15SourceResourcesD1Ev")
// A sound's DX7 voice: the slicer's sounds never make one.
DELUGE_STUB_FN(stub_heldDxPatchDtor, "_ZN11HeldDxPatchD1Ev")

// Globals, merely addressed.
// `SliceCore::begin_slice`'s Keep arm reads it; the legacy slicer these specs drive takes the Release arm.
DELUGE_STUB_DATA(stub_sampleForPreview, "_ZN11AudioEngine16sampleForPreviewE", sizeof(void*))
DELUGE_STUB_DATA(stub_instrumentClipView, "instrumentClipView", 8192)
DELUGE_STUB_DATA(stub_audioEngineSounds, "_ZN11AudioEngine6soundsE", 64)
DELUGE_STUB_DATA(stub_flashStorageDefaultSliceMode, "_ZN12FlashStorage16defaultSliceModeE", 4)

// Vtables. Reached only by the slice-commit path (`new SoundDrum`), which the audition specs never enter.
DELUGE_STUB_DATA(stub_vtableSoundDrum, "_ZTV9SoundDrum", 4096)
DELUGE_STUB_DATA(stub_vttSoundDrum, "_ZTT9SoundDrum", 512)
DELUGE_STUB_DATA(stub_vtableArpeggiatorBase, "_ZTV15ArpeggiatorBase", 512)
DELUGE_STUB_DATA(stub_vtableArpeggiatorForDrum, "_ZTV18ArpeggiatorForDrum", 512)
DELUGE_STUB_DATA(stub_vtableParamManagerForTimeline, "_ZTV23ParamManagerForTimeline", 512)

// `ParamCollection`'s own out-of-line members, so `FakeParamCollection` above has a base to build on
// without linking the real collection hierarchy.
ParamCollection::ParamCollection(int32_t newObjectSize, ParamCollectionSummary* summary) : objectSize(newObjectSize) {
}
ParamCollection::~ParamCollection() = default;
// The mock's collections never publish: their lane slots hold nothing for the deleter to free.
void deluge::modulation::LaneSnapshotDelete::operator()(LaneSnapshot* /*snapshot*/) const noexcept {
}
void ParamCollection::setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) {
}
void ParamCollection::notifyParamModifiedInSomeWay(const deluge::bridge::LaneTarget& lane,
                                                   const deluge::model::LaneChange& change) {
}
void ParamCollection::notifyPingpongOccurred(ModelStackWithParamCollection* modelStack) {
}
int32_t ParamCollection::baselineOf(int32_t /*key*/) {
	return 0; // a sound here is in no song: it has no owner's baselines
}

// The setting and range Edits the slicer issues through settingFor()/recordRanges(). A sound here has no slot, so the
// helpers apply directly, and the applies do nothing: the slicer's state is the mocks', and nothing reads a record.
namespace deluge::bridge {
std::optional<deluge::project::SlotAddress> slotAddressOf(::Sound& /*sound*/) {
	return std::nullopt;
}
::Sound* soundAt(::Song& /*song*/, deluge::project::SlotAddress /*address*/) {
	return nullptr;
}
std::vector<instruments::classic::state::SourceRange> rangesOf(const ::SourceResources& /*source*/) {
	return {};
}
Error applyRanges(::Sound& /*sound*/, int32_t /*s*/,
                  const std::vector<instruments::classic::state::SourceRange>& ranges) {
	deluge::test::lastAppliedRanges = ranges;
	return Error::NONE;
}
void remapKnobsForMode(::Sound& /*sound*/, ::Song& /*song*/, deluge::instruments::classic::SynthMode /*from*/,
                       deluge::instruments::classic::SynthMode /*to*/) {
}
} // namespace deluge::bridge
namespace deluge::edits {
Error setUnslottedSetting(::Sound& /*sound*/, std::string_view /*path*/, const deluge::serialization::Value& /*value*/,
                          ::Song& /*song*/) {
	return Error::NONE;
}
} // namespace deluge::edits

namespace deluge::edits {
Error apply(Context& /*ctx*/, Edit& /*edit*/) {
	return Error::NONE;
}
Error apply(Context& /*ctx*/, Edit& /*edit*/, const std::optional<StepOpening>& /*step*/) {
	return Error::NONE;
}
Error SetEngineSetting::apply(Context& /*ctx*/) {
	return Error::NONE;
}
Error SetSourceRanges::apply(Context& /*ctx*/) {
	return Error::NONE;
}
// The slicer's setup writes of envelope and osc-volume defaults: no lane here has an address, so none is written.
std::optional<deluge::project::ParamAddress> ownerAddressFor(const ModelStackWithThreeMainThings& /*modelStack*/) {
	return std::nullopt;
}
std::optional<deluge::project::ParamAddress> addressFor(const ModelStackWithAutoParam& /*modelStack*/) {
	return std::nullopt;
}
Error SetParamValue::apply(Context& /*ctx*/) {
	return Error::NONE;
}
void SetParamValue::emitEvent(Context& /*ctx*/) {
}
} // namespace deluge::edits
