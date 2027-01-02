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

/// @file
/// @brief Host-only C ABI for the container-guard probe. With playback running, each leg makes one structural edit to
///        a container the render walks -- a note, a note row, a clip, a clip instance, an automation node, a drum, an
///        output -- through the model's own entry point, and reports how many structural edits were made while the
///        render could have preempted them (deluge::unguardedStructuralEditsTotal(), util/structural_edit_probe.h).
///
/// @note The scenario fails nothing on a count: tests/integration/checks/container_guard.py judges them.
///
/// @note Runs as a step machine: each `dispatch_step()` does one stage, and the platform driver lets virtual time
///       advance between steps. The scenario drives the render itself.
///
/// @note `DELUGE_HOST`-only, compiled into `deluge_app` (the harness directory is globbed into the app's sources).

#include "app/hosts.h"
#include "effects/chain_core.h"
#include "extern.h"
#include "model/clip/clip_writes.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/write_recorder.h"
#include "model/fx/chain_conversions.h"
#include "model/fx/effects_binding.h"
#include "model/fx/effects_owner.h"
#include "model/lane_change.h"
#include "model/lane_owner.h"
#include "model/project_bridge/param_held.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/params/param.h"
#include "modulation/params/param_behaviour.h"
#include "ports/knob_focus.h"
#include "ports/view.h"
#include "project/note_address.h"
#include "project/param_address.h"
#include "project/param_layers.h"
#include "project/topology/ids.h"
#include "scenarios/support/render_block.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "session_clips.h"
#include "support/held_gestures.h"
#include "support/param_values.h"
#include "support/sound_fixtures.h"
#include "ui/scenes/root_kinds.h"

#include "definitions_cxx.hpp"
#include "deluge_base_alloc.h"
#include "effects/delay.h"
#include "effects/granular.h"
#include "effects/mod_fx.h"
#include "effects/state.h"
#include "effects/words.h"
#include "instruments/classic/words.h"
#include "libdeluge/types.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "memory/plugin_memory.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/cable_model.h"
#include "model/edits/change_effect.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/edits/instance_edits.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/note_address_for.h"
#include "model/edits/param_address_for.h"
#include "model/edits/remove_note.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "model/edits/setting_edit.h"
#include "model/fx/chain_inputs.h"
#include "model/fx/chain_params.h"
#include "model/fx/song_stutter.h"
#include "model/fx/stutter_gesture.h"
#include "model/instrument/kit.h"
#include "model/mod_controllable/delay_type.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "model/voice/voice_part.h" // IWYU pragma: keep — defines SoundVoice, whose size the voice pool takes
#include "modulation/action/action_type.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/copied_param_automation.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "ports/clip_edits.h"
#include "ports/instrument_clip_view.h"
#include "ports/session_root.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/player_commands.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/sound/source_resources.h"
#include "project/note_address.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/topology/ids.h"
#include "project/while_recording.h"
#include "storage/load/song_actions.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"
#include "support/lane_values.h"
#include "util/functions.h"
#include "util/structural_edit_probe.h"
#include "util/synth_noise.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>
import deluge.dsp.core;
import deluge.instruments.classic.patch;
import deluge.serialization.value;
import deluge.ui.shell.gesture;

extern void setUIForLoadedSong(Song* song);

// The firmware headers above reach `third_party/printf/printf.h`, which soft-aliases `printf` to the embedded
// `printf_`. This harness links the Rust BSP, which has no `putchar_` provider, and every line this file writes IS the
// gate's output.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(container_guard);

namespace {

/// Put @p unpatched's stutter rate at @p value as an interaction write does: in its base and in the player playing
/// it.
void seedStutterRate(UnpatchedParamSet& unpatched, int32_t value) {
	setValueForTest(unpatched, deluge::modulation::params::UNPATCHED_STUTTER_RATE, value);
	deluge::players::postPlayed(unpatched, deluge::modulation::params::UNPATCHED_STUTTER_RATE,
	                            deluge::players::PlayerCommand::Kind::TEMPORARY, value);
}

using deluge::StructuralContainer;
using deluge::scenarios::ScenarioReport;

/// The render block the scenario drives: the golden harness skips the audio task's own render once boot has finished,
/// and the internal clock's ticks are actioned inside the render.
constexpr uint32_t kRenderBlockFrames = 128;
/// Blocks rendered with the clip playing before the edit (at least), and after it.
constexpr int32_t kBlocksBefore = 8;
constexpr int32_t kBlocksAfter = 4;
/// The most blocks rendered waiting for the render to action a timer tick of this playback. Not a wait: the leg judges
/// the clock itself, with `CG-FAIL SETUP leg=<leg> the render actioned no ticks: the clock never ran`, and the blocks
/// rendered are its stimulus.
constexpr int32_t kMaxBlocksBefore = 400;
/// A y beyond the grid: the new-clip gesture then appends the clip after every other session clip.
constexpr int32_t kAppendY = 1000;
/// Note rows and positions the legs use.
constexpr int32_t kRowNote = 60;
constexpr int32_t kAddedRowNote = 72;
constexpr int32_t kNotePos = 48;
constexpr int32_t kNoteLength = 24;
constexpr int32_t kVelocity = 100;
/// BIGROW's clip has this many note rows before its edit inserts one more at the bottom, which moves every row.
constexpr int32_t kBigRowCount = 128;
/// RENDERALLOC renders this many blocks with its drum starting and stopping, counting the render's heap allocations.
constexpr int32_t kRenderAllocBlocks = 1500;
/// RENDERALLOC then renders this many blocks of a synth's delay starting, resizing and abandoning its tapes.
constexpr int32_t kRenderAllocDelayBlocks = 2500;
/// The mod FX legs' knobs when they render a block through an owner's mod FX themselves: a moderate rate (UQ0.32 per
/// frame) and half depth (Q31).
constexpr deluge::dsp::UQ<32> kModFxRate = deluge::dsp::UQ<32>::from_raw(0x00a00000);
constexpr deluge::dsp::Q<31> kModFxDepth = deluge::dsp::q<31>(0.5);
/// Blocks of a ramp the mod FX legs render through an owner's mod FX: more frames than its ring holds, so a delay-line
/// effect reads back what it wrote.
constexpr int32_t kModFxBlocks = 8;

enum class Leg : uint8_t {
	NoteAdd,
	NoteDel,
	RowAdd,
	RowDel,
	ClipNew,
	ClipDel,
	ClipDup,
	Arrange,
	Automate,
	PatchCable,
	Drum,
	Replace,
	Undo,
	BigRow,
	RowDrag,
	ClipMove,
	OutputMove,
	Quantize,
	RenderSet,
	RenderAlloc,
	Choke,
	VoicePoly,
	VoiceMono,
	VoiceKill,
	VoiceMultiRange,
	VoiceFail,
	RecordKnob,
	Relocate,
	CcLearn,
	CableAdd,
	DrumDel,
	Paste,
	Trim,
	Steal,
	Heap,
	Slab,
	ModFxOom,
	ModFxClone,
	ModFxSwap,
	GrainOom,
	GrainSwap,
	DelayKnob,
	DelayOom,
	DelayMargin,
	DelayOff,
	StutterHandoff,
	StutterOom,
	StutterDelete,
	StutterSwap,  ///< Swaps the scenario's song for a new one; the legs after it run in that one.
	StutterClear, ///< Swaps the song again.
	Done,
};

enum class Stage : uint8_t { Setup, Before, Edit, After, Summary };

Stage g_stage = Stage::Setup;
Leg g_leg = Leg::NoteAdd;
bool g_stepDone = false;
bool g_summaryPrinted = false;
ScenarioReport g_report{"CG"};
int32_t g_blocks = 0;
uint32_t g_timerAtStart = 0;
Clip* g_home = nullptr;
AudioClip* g_audio = nullptr;
InstrumentClip* g_clip = nullptr;
NoteRow* g_row = nullptr;
int32_t g_rowIndex = -1;
Kit* g_kit = nullptr;
SoundDrum* g_drum = nullptr;
const char* g_step = nullptr;
uint32_t g_before[static_cast<size_t>(StructuralContainer::COUNT_)]{};
uint32_t g_totalBefore = 0;
uint32_t g_loneBefore = 0;

const char* legName(Leg leg) {
	switch (leg) {
	case Leg::NoteAdd:
		return "NOTEADD";
	case Leg::NoteDel:
		return "NOTEDEL";
	case Leg::RowAdd:
		return "ROWADD";
	case Leg::RowDel:
		return "ROWDEL";
	case Leg::ClipNew:
		return "CLIPNEW";
	case Leg::ClipDel:
		return "CLIPDEL";
	case Leg::ClipDup:
		return "CLIPDUP";
	case Leg::Arrange:
		return "ARRANGE";
	case Leg::Automate:
		return "AUTOMATE";
	case Leg::PatchCable:
		return "PATCHCABLE";
	case Leg::Drum:
		return "DRUM";
	case Leg::Replace:
		return "REPLACE";
	case Leg::Undo:
		return "UNDO";
	case Leg::BigRow:
		return "BIGROW";
	case Leg::RowDrag:
		return "ROWDRAG";
	case Leg::ClipMove:
		return "CLIPMOVE";
	case Leg::OutputMove:
		return "OUTPUTMOVE";
	case Leg::Quantize:
		return "QUANTIZE";
	case Leg::RenderSet:
		return "RENDERSET";
	case Leg::RenderAlloc:
		return "RENDERALLOC";
	case Leg::Choke:
		return "CHOKE";
	case Leg::VoicePoly:
		return "VOICEPOLY";
	case Leg::VoiceMono:
		return "VOICEMONO";
	case Leg::VoiceKill:
		return "VOICEKILL";
	case Leg::VoiceMultiRange:
		return "VOICEMULTIRANGE";
	case Leg::VoiceFail:
		return "VOICEFAIL";
	case Leg::RecordKnob:
		return "RECORDKNOB";
	case Leg::Relocate:
		return "RELOCATE";
	case Leg::CcLearn:
		return "CCLEARN";
	case Leg::CableAdd:
		return "CABLEADD";
	case Leg::DrumDel:
		return "DRUMDEL";
	case Leg::Paste:
		return "PASTE";
	case Leg::Trim:
		return "TRIM";
	case Leg::Steal:
		return "STEAL";
	case Leg::Heap:
		return "HEAP";
	case Leg::Slab:
		return "SLAB";
	case Leg::ModFxOom:
		return "MODFXOOM";
	case Leg::ModFxClone:
		return "MODFXCLONE";
	case Leg::ModFxSwap:
		return "MODFXSWAP";
	case Leg::GrainOom:
		return "GRAINOOM";
	case Leg::GrainSwap:
		return "GRAINSWAP";
	case Leg::DelayKnob:
		return "DELAYKNOB";
	case Leg::DelayOom:
		return "DELAYOOM";
	case Leg::DelayMargin:
		return "DELAYMARGIN";
	case Leg::DelayOff:
		return "DELAYOFF";
	case Leg::StutterHandoff:
		return "STUTTERHANDOFF";
	case Leg::StutterOom:
		return "STUTTEROOM";
	case Leg::StutterDelete:
		return "STUTTERDELETE";
	case Leg::StutterSwap:
		return "STUTTERSWAP";
	case Leg::StutterClear:
		return "STUTTERCLEAR";
	case Leg::Done:
		return "DONE";
	}
	return "?";
}

const char* kindName(StructuralContainer kind) {
	switch (kind) {
	case StructuralContainer::ORDERED_POS_VECTOR:
		return "vector";
	case StructuralContainer::CLIP_ARRAY:
		return "clips";
	case StructuralContainer::OUTPUT_LIST:
		return "outputs";
	case StructuralContainer::DRUM_LIST:
		return "drums";
	case StructuralContainer::RENDERING_DRUMS:
		return "renderdrums";
	case StructuralContainer::VOICES:
		return "voices";
	case StructuralContainer::HEAP:
		return "heap";
	case StructuralContainer::SLAB:
		return "slab";
	case StructuralContainer::ALLOC_METADATA:
		return "memguard";
	case StructuralContainer::PATCH_CABLES:
		return "patchcables";
	case StructuralContainer::MOD_FX_RING:
		return "modfxring";
	case StructuralContainer::GRAIN_BLOCK:
		return "grainblock";
	case StructuralContainer::RENDER_MEMORY:
		return "rendermemory";
	case StructuralContainer::STUTTER_TAPE:
		return "stuttertape";
	case StructuralContainer::PARAM_STORE:
		return "paramstore";
	case StructuralContainer::NODE_KERNEL:
		return "nodekernel";
	case StructuralContainer::LANE_NODES:
		return "lanenodes";
	case StructuralContainer::ROW_RECORD:
		return "rowrecord";
	case StructuralContainer::SETTINGS_RECORD:
		return "settingsrecord";
	case StructuralContainer::CLIP_RECORD:
		return "cliprecord";
	case StructuralContainer::ROW_LIST:
		return "rowlist";
	case StructuralContainer::COUNT_:
		break;
	}
	return "?";
}

bool setupFailed(const char* what) {
	g_report.fail("SETUP leg=%s %s", legName(g_leg), what);
	return false;
}

void renderBlocks(int32_t count) {
	static DelugeStereoSample silence[kRenderBlockFrames]{};
	static DelugeStereoSample output[kRenderBlockFrames]{};
	for (int32_t block = 0; block < count; block++) {
		scenarios::renderCodecBlock(silence, output, kRenderBlockFrames);
	}
}

/// The bytes of a mod FX ring, the allocation the mod FX legs make fail.
constexpr std::size_t kModFxRingBytes = deluge::effects::ModFx::Kernel::kRingFrames * sizeof(deluge::dsp::StereoSample);

/// @return Whether @p owner's mod FX holds its ring.
bool holdsRing(deluge::model::LaneOwner owner) {
	return (*deluge::model::effects_owner_of(owner)->core).mod_fx().holds_ring();
}

/// @return The ring index @p owner's mod FX writes next: it moves each block the render runs the effect.
int32_t ringWrite(deluge::model::LaneOwner owner) {
	return (*deluge::model::effects_owner_of(owner)->core).mod_fx().state().write;
}

/// @return Whether @p owner's mod FX, run as @p type over kModFxBlocks blocks of a ramp, changed any of them: the
/// owner's block as its render makes it, with @p params' offset and feedback.
bool changesBlock(deluge::model::LaneOwner owner, ParamManager& params, ModFxType type) {
	static StereoSample block[kRenderBlockFrames]{};
	UnpatchedParamSet* unpatched = params.getUnpatchedParamSet();
	const deluge::effects::ModFxInputs in{
	    .active = type,
	    .rate = kModFxRate,
	    .depth = kModFxDepth,
	    // The shown values are the knobs' Q31 words.
	    .offset = deluge::dsp::Q<31>::from_raw(
	        deluge::players::shownValue(*unpatched, deluge::modulation::params::UNPATCHED_MOD_FX_OFFSET)),
	    .feedback = deluge::dsp::Q<31>::from_raw(
	        deluge::players::shownValue(*unpatched, deluge::modulation::params::UNPATCHED_MOD_FX_FEEDBACK)),
	    .stereo = AudioEngine::renderInStereo,
	    .sound = true,
	};
	bool changed = false;
	auto volume = scale_shr_floor<1>(deluge::dsp::Q<27>::max());
	for (int32_t b = 0; b < kModFxBlocks; b++) {
		for (uint32_t i = 0; i < kRenderBlockFrames; i++) {
			const auto v = static_cast<int32_t>((static_cast<uint32_t>(b) * kRenderBlockFrames + i) << 20);
			block[i] = {.l = deluge::dsp::Q<31>::from_raw(v), .r = deluge::dsp::Q<31>::from_raw(-v)}; // a raw ramp
		}
		(*deluge::model::effects_owner_of(owner)->core).mod_fx().render(block, in, volume, deluge::synth_noise);
		for (uint32_t i = 0; i < kRenderBlockFrames; i++) {
			const auto v = static_cast<int32_t>((static_cast<uint32_t>(b) * kRenderBlockFrames + i) << 20);
			changed = changed || block[i].l.raw() != v || block[i].r.raw() != -v;
		}
	}
	return changed;
}

/// The bytes of the grain's ring, the allocation the grain legs make fail.
constexpr std::size_t kGrainRingBytes =
    deluge::effects::Granular::Kernel::kRingFrames * sizeof(deluge::dsp::StereoSample);

/// What the song master's effects stage made of kModFxBlocks blocks of a ramp: each block's frames.
struct MasterFxRender {
	std::vector<StereoSample> frames; ///< kModFxBlocks blocks, one after the other.

	/// @return Whether this render's audio differs from @p other's in any frame. The post-FX volume is not compared: a
	/// mod FX type scales the post-FX volume for the filters' headroom whether or not it holds a ring.
	[[nodiscard]] bool differsFrom(const MasterFxRender& other) const {
		return !std::equal(frames.begin(), frames.end(), other.frames.begin(), other.frames.end(),
		                   [](const StereoSample& a, const StereoSample& b) { return a.l == b.l && a.r == b.r; });
	}
};

/// @return The blocks of a ramp as the song master's real effects stage makes them, under @p params' knobs and the
/// master's current type: its chain's soft off and mod FX, EQ and delay, as its chain renders the master's mix each
/// block before the reverb, over kModFxBlocks blocks.
MasterFxRender renderMasterFx(deluge::model::LaneOwner master, ParamManager& params) {
	static int32_t send[kRenderBlockFrames]{};
	MasterFxRender made;
	deluge::model::ChainConversions conversions;
	const deluge::model::EffectsBinding& binding = *deluge::model::effects_owner_of(master)->binding;
	const deluge::effects::Delay::State delayState =
	    deluge::model::delayWorkingState(params, (*deluge::model::effects_owner_of(master)->core).delay(),
		                                 binding.renderEffects().delay, false, true, conversions);
	const deluge::effects::FxInputs fx =
	    deluge::model::hostFxInputs(binding, deluge::model::activeModFXType(binding, params), params, delayState,
		                            deluge::dsp::Q<31>{}, conversions);
	for (int32_t b = 0; b < kModFxBlocks; b++) {
		StereoSample block[kRenderBlockFrames]{};
		for (uint32_t i = 0; i < kRenderBlockFrames; i++) {
			const auto v = static_cast<int32_t>((static_cast<uint32_t>(b) * kRenderBlockFrames + i) << 20);
			block[i] = {.l = deluge::dsp::Q<31>::from_raw(v), .r = deluge::dsp::Q<31>::from_raw(-v)}; // a raw ramp
		}
		auto volume = scale_shr_floor<1>(deluge::dsp::Q<27>::max());
		(*deluge::model::effects_owner_of(master)->core).soft_off_grain(fx);
		(*deluge::model::effects_owner_of(master)->core)
		    .render_fx(block, fx, volume, true, deluge::dsp::typed_view(std::span{send}));
		made.frames.insert(made.frames.end(), std::begin(block), std::end(block));
	}
	return made;
}

/// @return The ring index @p owner's grain writes next, or -1 before its State is taken: it moves each block the
/// render runs the effect.
int64_t grainWrite(deluge::model::LaneOwner owner) {
	const auto* state = (*deluge::model::effects_owner_of(owner)->core).granular().state();
	return state == nullptr ? -1 : static_cast<int64_t>(state->write);
}

/// A playing-ready session clip on a blank synth of its own, made through the new-clip gesture (as
/// clip_lifetime_scenario.cpp makes one), appended after every other clip and marked active so playback starts it.
InstrumentClip* makeSynthClip() {
	ParamManagerForTimeline paramManager;
	Instrument* instrument = StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager);
	if (instrument == nullptr) {
		setupFailed("no synth");
		return nullptr;
	}
	auto* synth = static_cast<SoundInstrument*>(instrument);
	synth->setupAsBlankSynth(&paramManager, false);
	deluge::bridge::hold_params(*synth, nullptr, &paramManager, true);
	deluge::storage::AcquireResult acquired;
	acquired.instrument = synth;
	acquired.loadedFromFile = true;
	Clip* clip = scenario_session::new_instrument_clip(OutputType::SYNTH, kAppendY, &acquired);
	if (clip == nullptr) {
		setupFailed("the new-clip gesture made no clip");
		return nullptr;
	}
	clip->activeIfNoSolo = true;
	return static_cast<InstrumentClip*>(clip);
}

/// A blank-synth drum, built as sound_lifetime_scenario.cpp builds one; addDrum() is the structural edit.
SoundDrum* makeDrum(Kit* kit) {
	ParamManagerForTimeline paramManager;
	if (paramManager.setupWithPatching() != Error::NONE) {
		setupFailed("a drum's ParamManager could not be set up");
		return nullptr;
	}
	void* memory = deluge::memory::alloc_fast(sizeof(SoundDrum));
	if (memory == nullptr) {
		setupFailed("no memory for a drum");
		return nullptr;
	}
	auto* drum = new (memory) SoundDrum();
	Sound::initParams(&paramManager);
	kit->addDrum(drum);
	drum->setupAsBlankSynth(&paramManager);
	deluge::bridge::hold_params(drum, nullptr, &paramManager, true);
	return drum;
}

/// A playing kit clip with one blank-synth drum, made through the new-clip gesture.
InstrumentClip* makeKitClip() {
	ParamManagerForTimeline kitParams;
	Instrument* instrument = StorageManager::createNewInstrument(OutputType::KIT, &kitParams);
	if (instrument == nullptr) {
		setupFailed("no kit");
		return nullptr;
	}
	auto* kit = static_cast<Kit*>(instrument);
	deluge::bridge::hold_params(*kit, nullptr, &kitParams, true);
	if (makeDrum(kit) == nullptr) {
		return nullptr;
	}
	deluge::storage::AcquireResult acquired;
	acquired.instrument = kit;
	acquired.loadedFromFile = true;
	Clip* clip = scenario_session::new_instrument_clip(OutputType::KIT, kAppendY, &acquired);
	if (clip == nullptr) {
		setupFailed("the new-clip gesture made no kit clip");
		return nullptr;
	}
	clip->activeIfNoSolo = true;
	g_kit = kit;
	return static_cast<InstrumentClip*>(clip);
}

/// @brief Turns param @p id of @p owner to @p value as the gold knob does, by its SetParamValue Edit: a Sound's patched
/// param, or a chain's unpatched one, in @p paramManager.
void turnParam(ModelStackWithThreeMainThings* ms, int32_t id, int32_t value) {
	ParamManager& paramManager = *ms->paramManager;
	ParamCollectionSummary* summary = deluge::model::effects_owner_of(ms->owner)->sound != nullptr
	                                      ? paramManager.getPatchedParamSetSummary()
	                                      : paramManager.getUnpatchedParamSetSummary();
	ModelStackWithParamId* withId = ms->addParamCollectionAndId(summary->paramCollection, summary, id);
	ModelStackWithAutoParam* withParam = withId->paramCollection->getAutoParamFromId(withId);
	deluge::edits::Context context{*currentSong, currentSong->project};
	deluge::edits::SetParamValue edit{
	    *deluge::edits::addressFor(*withParam),      value, deluge::project::WhileRecording::Record, 0, 0,
	    deluge::edits::SetParamValue::Resolve::EXACT};
	deluge::edits::apply(context, edit);
}

/// @brief Turns param @p id of the collection @p summary names, in @p ms's ParamManager, by its SetParamValue Edit: a
/// MIDI clip's CC (learning it if new) or a patch cable's depth.
void turnParamIn(ModelStackWithThreeMainThings* ms, ParamCollectionSummary* summary, int32_t id, int32_t value) {
	if (summary == nullptr || summary->paramCollection == nullptr) {
		setupFailed("no param collection to turn a param in");
		return;
	}
	ModelStackWithParamId* withId = ms->addParamCollectionAndId(summary->paramCollection, summary, id);
	ModelStackWithAutoParam* withParam = withId->paramCollection->getAutoParamFromId(withId, true);
	if (withParam == nullptr || withParam->autoParam == nullptr) {
		setupFailed("no param to turn");
		return;
	}
	deluge::edits::Context context{*currentSong, currentSong->project};
	deluge::edits::SetParamValue edit{
	    *deluge::edits::addressFor(*withParam),      value, deluge::project::WhileRecording::Record, 0, 0,
	    deluge::edits::SetParamValue::Resolve::EXACT};
	deluge::edits::apply(context, edit);
}

/// @brief turnParam on @p owner with no note row: a synth's sound or a chain, its params in @p paramManager.
void turnParam(deluge::model::LaneOwner owner, TimelineCounter* clip, ParamManager& paramManager, int32_t id,
               int32_t value) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	turnParam(setupModelStackWithThreeMainThingsButNoNoteRow(memory, currentSong, owner, clip, &paramManager), id,
	          value);
}

/// The delay feedback param of @p owner: a Sound's patched GLOBAL_DELAY_FEEDBACK, or a chain's unpatched
/// UNPATCHED_DELAY_AMOUNT.
int32_t delayFeedbackId(deluge::model::LaneOwner owner) {
	return deluge::model::effects_owner_of(owner)->sound != nullptr
	           ? static_cast<int32_t>(deluge::modulation::params::GLOBAL_DELAY_FEEDBACK)
			   : static_cast<int32_t>(deluge::modulation::params::UNPATCHED_DELAY_AMOUNT);
}

/// @brief Turns @p owner's delay feedback to @p value as the gold knob does.
void turnDelayFeedback(deluge::model::LaneOwner owner, TimelineCounter* clip, ParamManager& paramManager,
                       int32_t value) {
	turnParam(owner, clip, paramManager, delayFeedbackId(owner), value);
}

/// @brief Sets @p owner's delay type by the Edit the delay type menu makes.
void setDelayType(deluge::model::LaneOwner owner, deluge::effects::DelayType type) {
	deluge::edits::changeEffect(owner, "delay/type",
	                            deluge::serialization::Value::make_text(std::string(deluge::effects::to_string(type))));
}

/// @brief Plays @p note on @p clip's synth from the interaction tier, as a pad audition does (@p on), or ends it.
void auditionOn(InstrumentClip* clip, int32_t note, bool on) {
	auto* synth = static_cast<SoundInstrument*>(clip->output);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* ms =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory, currentSong, synth, clip, &clip->paramManager);
	if (on) {
		synth->Sound::noteOn(ms, &synth->arpeggiator, note, zeroMPEValues);
	}
	else {
		synth->Sound::noteOff(ms, &synth->arpeggiator, note);
	}
}

/// @brief Gives @p clip's synth a digital delay at feedback knob @p feedback and rate @p rate, by the menu's and the
/// gold knob's Edits.
void setUpDelay(InstrumentClip* clip, int32_t feedback, int32_t rate) {
	auto* synth = static_cast<SoundInstrument*>(clip->output);
	setDelayType(synth, deluge::effects::DelayType::Digital);
	turnDelayFeedback(synth, clip, clip->paramManager, feedback);
	turnParam(synth, clip, clip->paramManager, static_cast<int32_t>(deluge::modulation::params::GLOBAL_DELAY_RATE),
	          rate);
}

/// @brief Ends @p clip's synth's delay: its note off, its feedback at the minimum, its type OFF.
void tearDownDelay(InstrumentClip* clip) {
	auto* synth = static_cast<SoundInstrument*>(clip->output);
	auditionOn(clip, kRowNote, false);
	turnDelayFeedback(synth, clip, clip->paramManager, std::numeric_limits<int32_t>::min());
	setDelayType(synth, deluge::effects::DelayType::Off);
}

/// @return How many owners of the song have a delay that is not OFF.
std::size_t ownersWithDelayOn() {
	std::vector<deluge::model::EffectsOwner> owners;
	deluge::model::forEachChain(*currentSong, [&](deluge::model::EffectsOwner owner, ParamManager&) {
		if (std::ranges::none_of(owners, [&](const auto& seen) { return seen.core == owner.core; })) {
			owners.push_back(owner);
		}
	});
	return static_cast<std::size_t>(std::ranges::count_if(owners, [](const deluge::model::EffectsOwner& owner) {
		return owner.effects().delay.type != deluge::effects::DelayType::Off;
	}));
}

/// The note row for @p note on g_clip, made if it is not there, with its index.
NoteRow* rowFor(int32_t note, int32_t* index) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* ms = setupModelStackWithTimelineCounter(memory, currentSong, g_clip);
	ModelStackWithNoteRow* row = g_clip->getOrCreateNoteRowForYNote(note, ms);
	if (row == nullptr || row->getNoteRowAllowNull() == nullptr) {
		setupFailed("no note row");
		return nullptr;
	}
	if (index != nullptr) {
		*index = row->noteRowId;
	}
	return row->getNoteRowAllowNull();
}

/// @return g_clip's synth's volume, as the engine's automation edits take it, built in @p memory.
ModelStackWithAutoParam* volumeParam(char* memory) {
	auto* synth = static_cast<SoundInstrument*>(g_clip->output);
	ParamCollectionSummary* summary = g_clip->paramManager.getPatchedParamSetSummary();
	ModelStackWithThreeMainThings* three =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory, currentSong, synth, g_clip, &g_clip->paramManager);
	ModelStackWithParamId* withId =
	    three->addParamCollectionAndId(summary->paramCollection, summary, deluge::modulation::params::LOCAL_VOLUME);
	return withId->paramCollection->getAutoParamFromId(withId, false);
}

/// @brief Puts four nodes in g_clip's synth's volume automation, at an eighth, three, five and seven eighths of the
/// loop, none at 0.
void automateVolume() {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* volume = volumeParam(memory);
	const int32_t loop = g_clip->loopLength();
	deluge::project::DocAutoParam* doc = volume->doc();
	for (int32_t eighth = 1; eighth < 8; eighth += 2) {
		(void)deluge::project::setNodeAtPos(deluge::project::LaneFrame{}, *doc, loop * eighth / 8, (eighth - 4) << 27,
		                                    eighth == 3);
	}
	deluge::bridge::notify_modified(*volume, deluge::model::LaneChange{.before = deluge::players::shownValue(*volume),
	                                                                   .after = deluge::players::shownValue(*volume),
	                                                                   .automation_changed = true,
	                                                                   .automated_before = false,
	                                                                   .automated_now = true});
}

/// @return How many automation stores the song's backed params hold for @p owner.
int32_t backedStoresOf(const deluge::project::OwnerId& owner) {
	return static_cast<int32_t>(std::ranges::count_if(currentSong->project.backed_params.by_owner,
	                                                  [&](const auto& entry) { return entry.first.owner == owner; }));
}

/// @return Whether g_clip's synth's param @p id resolves to a lane in the song's param stores.
bool paramResident(int32_t id) {
	auto* synth = static_cast<SoundInstrument*>(g_clip->output);
	ParamCollectionSummary* summary = g_clip->paramManager.getPatchedParamSetSummary();
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* three =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory, currentSong, synth, g_clip, &g_clip->paramManager);
	ModelStackWithParamId* withId = three->addParamCollectionAndId(summary->paramCollection, summary, id);
	ModelStackWithAutoParam* withParam = withId->paramCollection->getAutoParamFromId(withId, false);
	const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*withParam);
	return address.has_value() && currentSong->project.resolve_param(*address, deluge::edits::recorder()) != nullptr;
}

/// Audition @p note on g_clip's synth from the interaction tier, the shape a pad audition takes (no note row).
void auditionSynth(int32_t note) {
	auto* synth = static_cast<SoundInstrument*>(g_clip->output);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* ms =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory, currentSong, synth, g_clip, &g_clip->paramManager);
	synth->Sound::noteOn(ms, &synth->arpeggiator, note, zeroMPEValues);
}

/// Add a note to g_row through the note-add entry point the pad press uses.
void addNote(int32_t pos) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* ms = setupModelStackWithTimelineCounter(memory, currentSong, g_clip);
	ModelStackWithNoteRow* rowStack = ms->addNoteRow(g_rowIndex, g_row);
	(void)g_row->attemptNoteAdd(pos, kNoteLength, kVelocity, g_row->getDefaultProbability(),
	                            g_row->getDefaultIterance(), g_row->getDefaultFill(rowStack), rowStack);
}

/// Delete g_row's note at @p pos through the entry point the pad press uses.
void deleteNote(int32_t pos) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* ms = setupModelStackWithTimelineCounter(memory, currentSong, g_clip);
	ModelStackWithNoteRow* rowStack = ms->addNoteRow(g_rowIndex, g_row);
	g_row->deleteNoteByPos(rowStack, pos);
}

/// Everything a leg needs before playback starts. Setup edits are not counted: the counts are taken after it.
bool setupLeg() {
	g_clip = nullptr;
	g_row = nullptr;
	g_rowIndex = -1;
	g_kit = nullptr;
	g_drum = nullptr;
	g_audio = nullptr;
	if (g_leg == Leg::ClipNew) {
		// The edit is the clip's creation; the clip already playing is the home clip.
		return true;
	}
	if (g_leg == Leg::ModFxClone) {
		// An audio track whose chain runs chorus with its depth above minimum, so the chorus is on.
		Clip* clip = scenario_session::new_audio_clip(kAppendY);
		if (clip == nullptr || clip->type != ClipType::AUDIO) {
			return setupFailed("no audio clip");
		}
		clip->activeIfNoSolo = true;
		g_audio = static_cast<AudioClip*>(clip);
		auto* output = static_cast<AudioOutput*>(clip->output);
		setValueForTest(*clip->paramManager.getUnpatchedParamSet(), deluge::modulation::params::UNPATCHED_MOD_FX_DEPTH,
		                0);
		deluge::edits::changeView(output, "modFXCurrentParam", modFXParamToString(ModFXParam::Depth));
		deluge::edits::changeEffect(
		    output, "modFXType",
		    deluge::serialization::Value::make_text(std::string(deluge::effects::to_string(ModFxType::Chorus))));
		return (output->effectsOwner()->effects().mod_fx.type == ModFxType::Chorus)
		           ? true
				   : setupFailed("the audio track took no chorus");
	}
	// A note row is deleted only from a kit clip (InstrumentClip::deleteNoteRow() treats the output as a Kit).
	g_clip = (g_leg == Leg::Drum || g_leg == Leg::RowDel || g_leg == Leg::RenderSet || g_leg == Leg::RenderAlloc
	          || g_leg == Leg::Choke || g_leg == Leg::StutterHandoff || g_leg == Leg::StutterOom
	          || g_leg == Leg::StutterSwap || g_leg == Leg::StutterClear || g_leg == Leg::DrumDel)
	             ? makeKitClip()
	             : makeSynthClip();
	if (g_clip == nullptr) {
		return false;
	}
	switch (g_leg) {
	case Leg::StutterHandoff: {
		// An audio track to stutter before the kit takes the stutter over.
		Clip* clip = scenario_session::new_audio_clip(kAppendY);
		if (clip == nullptr || clip->type != ClipType::AUDIO) {
			return setupFailed("no audio clip");
		}
		clip->activeIfNoSolo = true;
		g_audio = static_cast<AudioClip*>(clip);
		return true;
	}
	case Leg::RowDrag:
		// Two rows to swap, straight into the row vector (scale mode discards empty out-of-scale rows).
		return (g_clip->noteRows.insertNoteRowAtY(kRowNote) != nullptr
		        && g_clip->noteRows.insertNoteRowAtY(kRowNote + 2) != nullptr)
		           ? true
				   : setupFailed("no memory for two note rows");
	case Leg::RenderAlloc: {
		// Notes on the drum's row every 24 ticks, so the drum starts and stops sounding on the render.
		Drum* drum = g_kit->drum_at(0);
		g_row = (drum != nullptr) ? g_clip->getNoteRowForDrum(drum, &g_rowIndex) : nullptr;
		if (g_row == nullptr) {
			return setupFailed("the kit clip has no note row for its drum");
		}
		// Four short notes spread over the loop: the drum falls silent between them, so each one re-enters the set.
		for (int32_t n = 0; n < 4; n++) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* ms = setupModelStackWithTimelineCounter(memory, currentSong, g_clip);
			ModelStackWithNoteRow* rowStack = ms->addNoteRow(g_rowIndex, g_row);
			(void)g_row->attemptNoteAdd(n * (g_clip->loopLength() / 4), 1, kVelocity, g_row->getDefaultProbability(),
			                            g_row->getDefaultIterance(), g_row->getDefaultFill(rowStack), rowStack);
		}
		return true;
	}
	case Leg::Choke: {
		// A second drum, and both in choke mode: sounding one fast-releases the other.
		SoundDrum* second = makeDrum(g_kit);
		if (second == nullptr) {
			return false;
		}
		const deluge::serialization::Value choke = deluge::serialization::Value::make_text(
		    std::string(deluge::instruments::classic::to_string(PolyphonyMode::Choke)));
		deluge::edits::settingFor(*static_cast<SoundDrum*>(g_kit->drum_at(0)), "polyphonic", choke);
		deluge::edits::settingFor(*second, "polyphonic", choke);
		// Saws, which sound until something ends them: a choke is what ends one
		const deluge::serialization::Value saw = deluge::serialization::Value::make_text("saw");
		deluge::edits::settingFor(*static_cast<SoundDrum*>(g_kit->drum_at(0)), "osc1/type", saw);
		deluge::edits::settingFor(*second, "osc1/type", saw);
		g_drum = second;
		return true;
	}
	case Leg::VoiceMono:
		// MONO: a second note re-triggers the voice the render is already playing.
		deluge::edits::settingFor(*static_cast<SoundInstrument*>(g_clip->output), "polyphonic",
		                          deluge::serialization::Value::make_text(
		                              std::string(deluge::instruments::classic::to_string(PolyphonyMode::Mono))));
		auditionSynth(kRowNote);
		return true;
	case Leg::VoiceKill:
		auditionSynth(kRowNote);
		return true;
	case Leg::VoiceFail: {
		// Ring-mod with a wavetable source that has no file: Sound::noteOn lets a ring-mod note through, and the
		// voice's own note-on fails on the inactive source (the voice's note-on returns false only in ring-mod).
		auto* synth = static_cast<SoundInstrument*>(g_clip->output);
		deluge::edits::settingFor(*synth, "mode",
		                          deluge::serialization::Value::make_text(
		                              std::string(deluge::instruments::classic::to_string(SynthMode::Ringmod))));
		deluge::test::setOscType(*synth, 0, OscType::Wavetable);
		return true;
	}
	case Leg::VoiceMultiRange: {
		// Two ranges on source 0, so one can be deleted.
		SourceResources& source = static_cast<SoundInstrument*>(g_clip->output)->sourceResources[0];
		if (static_cast<SoundInstrument*>(g_clip->output)->getOrCreateFirstRange(0) == nullptr
		    || source.ranges.insertMultiRange(1) == nullptr) {
			return setupFailed("no memory for two multi-ranges");
		}
		auditionSynth(kRowNote);
		return true;
	}
	case Leg::Paste:
	case Leg::Trim:
	case Leg::Steal:
		automateVolume();
		return true;
	case Leg::CcLearn: {
		// The clip becomes a MIDI clip, whose CC automation is its own store in the song's clip params.
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* ms = setupModelStackWithTimelineCounter(memory, currentSong, g_clip);
		return (g_clip->changeOutputType(ms, OutputType::MIDI_OUT, false) != nullptr)
		           ? true
				   : setupFailed("the clip became no MIDI clip");
	}
	case Leg::DrumDel: {
		// A second drum, so the kit keeps one, and the first drum's volume turned: its automation store is in the
		// song's backed params, which deleting the drum drops.
		g_drum = static_cast<SoundDrum*>(g_kit->drum_at(0));
		g_row = (g_drum != nullptr) ? g_clip->getNoteRowForDrum(g_drum, &g_rowIndex) : nullptr;
		if (g_row == nullptr || makeDrum(g_kit) == nullptr) {
			return setupFailed("the kit clip has no note row for its drum, or no second drum");
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		turnParam(setupModelStackWithTimelineCounter(memory, currentSong, g_clip)
		              ->addNoteRow(g_rowIndex, g_row)
		              ->addOtherTwoThings(g_drum, &g_row->params()),
		          deluge::modulation::params::LOCAL_VOLUME, 0x20000000);
		return (backedStoresOf(deluge::project::OwnerId::drum(g_drum->id().value_or(0))) > 0)
		           ? true
				   : setupFailed("the drum's turned param left no store in the song's backed params");
	}
	case Leg::Quantize:
		g_row = rowFor(kRowNote, &g_rowIndex);
		if (g_row == nullptr) {
			return false;
		}
		addNote(kNotePos + 3);
		addNote(kNotePos + 29);
		return true;
	case Leg::NoteAdd:
	case Leg::NoteDel:
	case Leg::Undo:
		g_row = rowFor(kRowNote, &g_rowIndex);
		if (g_row == nullptr) {
			return false;
		}
		if (g_leg != Leg::NoteAdd) {
			addNote(kNotePos);
		}
		return true;
	case Leg::RowDel: {
		// The kit clip's one row, for its one drum.
		Drum* drum = g_kit->drum_at(0);
		g_row = (drum != nullptr) ? g_clip->getNoteRowForDrum(drum, &g_rowIndex) : nullptr;
		return (g_row != nullptr) ? true : setupFailed("the kit clip has no note row for its drum");
	}
	case Leg::BigRow:
		// Straight into the row vector, kBigRowCount empty rows at once, none of them bound to the document.
		for (int32_t n = 1; n <= kBigRowCount; n++) {
			if (g_clip->noteRows.insertNoteRowAtY(n) == nullptr) {
				return setupFailed("no memory for a note row");
			}
		}
		return true;
	default:
		return true;
	}
}

/// The leg's one structural edit, through the model's own entry point.
void editLeg() {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	switch (g_leg) {
	case Leg::NoteAdd:
		g_step = "attemptNoteAdd";
		addNote(kNotePos);
		break;
	case Leg::NoteDel:
		g_step = "deleteNoteByPos";
		deleteNote(kNotePos);
		break;
	case Leg::RowAdd:
		g_step = "getOrCreateNoteRowForYNote";
		(void)rowFor(kAddedRowNote, nullptr);
		break;
	case Leg::RowDel: {
		g_step = "deleteNoteRow";
		ModelStackWithTimelineCounter* ms = setupModelStackWithTimelineCounter(memory, currentSong, g_clip);
		g_clip->deleteNoteRow(ms, g_rowIndex);
		g_row = nullptr;
		break;
	}
	case Leg::ClipNew:
		g_step = "createNewInstrumentClip";
		g_clip = makeSynthClip();
		break;
	case Leg::ClipDel: {
		g_step = "removeSessionClip";
		const int32_t index = currentSong->live.clips.session_clips.getIndexForClip(g_clip);
		currentSong->removeSessionClip(g_clip, index);
		g_clip = nullptr;
		break;
	}
	case Leg::ClipDup: {
		g_step = "cloneClip";
		const int32_t index = currentSong->live.clips.session_clips.getIndexForClip(g_clip);
		const int32_t y = index - currentSong->persistentView.songViewYScroll;
		scenario_session::clone_clip(static_cast<uint8_t>(y), static_cast<uint8_t>(y + 1));
		break;
	}
	case Leg::Arrange: {
		g_step = "instance";
		Output* output = g_clip->output;
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		if (const std::optional<deluge::project::InstanceId> id =
		        deluge::edits::writes::insert(ctx, *output, g_clip, 0, g_clip->loopLength())) {
			deluge::edits::writes::erase(ctx, *output, *id);
		}
		break;
	}
	case Leg::Automate: {
		g_step = "automationNode";
		ParamCollectionSummary* summary = g_clip->paramManager.getPatchedParamSetSummary();
		auto* params = static_cast<ParamSet*>(summary->paramCollection);
		// The node store the render walks is the DocAutoParam's, which the engine param borrows.
		deluge::project::DocAutoParam* doc = params->docForParam(deluge::modulation::params::LOCAL_VOLUME);
		if (doc == nullptr) {
			break;
		}
		const int32_t i = doc->write_nodes().insertSorted(kNotePos).value_or(-1);
		if (i >= 0) {
			doc->write_nodes().erase(doc->write_nodes().begin() + i);
		}
		break;
	}
	case Leg::PatchCable: {
		// A cable added and removed again through the mod matrix's edits, as the sound editor and a knob make them:
		// each grows or shrinks the cable storage and re-runs setupPatching(), which reorders the cables the render
		// walks.
		g_step = "addPatchCable";
		auto* synth = static_cast<SoundInstrument*>(g_clip->output);
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* three =
		    setupModelStackWithThreeMainThingsButNoNoteRow(memory, currentSong, synth, g_clip, &g_clip->paramManager);
		PatchCableSet* cables = g_clip->paramManager.getPatchCableSet();
		const uint8_t before = cables->numPatchCables;
		const deluge::instruments::classic::patch::CableTarget pitch =
		    deluge::instruments::classic::patch::CableTarget::param(deluge::modulation::params::LOCAL_PITCH_ADJUST);
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		const deluge::project::ParamAddress owner = *deluge::edits::ownerAddressFor(*three);
		deluge::edits::EditCable add = deluge::edits::EditCable::add(
		    owner, {PatchSource::Envelope1, pitch, deluge::instruments::classic::patch::CablePolarity::Bipolar});
		const std::optional<size_t> c = deluge::edits::apply(ctx, add) == Error::NONE
		                                    ? cables->records().find(PatchSource::Envelope1, pitch)
		                                    : std::nullopt;
		if (!c.has_value() || cables->numPatchCables != before + 1) {
			setupFailed("the patch cable was not added");
			break;
		}
		g_step = "deletePatchCable";
		deluge::edits::EditCable remove = deluge::edits::EditCable::remove(
		    owner, deluge::edits::cables::index_in(cables->cableList(), PatchSource::Envelope1, pitch).value_or(0));
		deluge::edits::apply(ctx, remove);
		if (cables->numPatchCables != before) {
			setupFailed("the patch cable was not deleted");
		}
		break;
	}
	case Leg::RecordKnob: {
		// The gold knob turned with record on: each turn records a node run into the volume's automation, and the
		// render, latched, writes over the nodes it reaches.
		g_step = "recordKnob";
		auto* synth = static_cast<SoundInstrument*>(g_clip->output);
		playbackHandler.recording = RecordingMode::NORMAL;
		g_clip->armedForRecording = true;
		const uint32_t renderKernelsBefore = deluge::renderStructuralEdits(StructuralContainer::NODE_KERNEL);
		for (int32_t turn = 0; turn < 6; turn++) {
			turnParam(synth, g_clip, g_clip->paramManager, deluge::modulation::params::LOCAL_VOLUME,
			          (turn % 2 == 0) ? 0x30000000 : -0x30000000);
			renderBlocks(kBlocksBefore);
		}
		// Long enough for the render, latched, to reach the node the last turn placed past its cleared span.
		renderBlocks(kMaxBlocksBefore);
		playbackHandler.recording = RecordingMode::OFF;
		auto* params = static_cast<ParamSet*>(g_clip->paramManager.getPatchedParamSetSummary()->paramCollection);
		printf("CG-RECORDKNOB recorded=%d renderKernels=%u\n",
		       params->docForParam(deluge::modulation::params::LOCAL_VOLUME)->nodes().empty() ? 0 : 1,
		       static_cast<unsigned>(deluge::renderStructuralEdits(StructuralContainer::NODE_KERNEL)
		                             - renderKernelsBefore));
		fflush(stdout);
		break;
	}
	case Leg::Relocate: {
		// Automation written into a synth clip's store, as a preset or a clone brings it: the store is already the
		// song's (every manager is bound to its tree key when made), the render reads it there and changes no store,
		// and the knob turned after edits it in place.
		g_step = "relocate";
		constexpr int32_t kVolume = deluge::modulation::params::LOCAL_VOLUME;
		if (!paramResident(kVolume)) {
			setupFailed("the synth's volume was not in the song's stores: its manager was made unbound");
			break;
		}
		auto* synth = static_cast<SoundInstrument*>(g_clip->output);
		ParamCollectionSummary* summary = g_clip->paramManager.getPatchedParamSetSummary();
		auto* params = static_cast<ParamSet*>(summary->paramCollection);
		deluge::project::DocAutoParam* own = params->docForParam(kVolume);
		for (const auto& [pos, value] : {std::pair{0, 0x20000000}, std::pair{g_clip->loopLength() / 2, -0x20000000}}) {
			const int32_t i = own->write_nodes().insertSorted(pos).value_or(-1);
			if (i >= 0) {
				deluge::test::set_value_of_node(*own, i, value);
			}
		}
		params->paramHasAutomationNow(summary, kVolume);
		ModelStackWithThreeMainThings* three =
		    setupModelStackWithThreeMainThingsButNoNoteRow(memory, currentSong, synth, g_clip, &g_clip->paramManager);
		g_clip->paramManager.expectEvent(three->getTimelineCounterAllowNull());
		const uint32_t renderBefore = deluge::renderStructuralEdits(StructuralContainer::PARAM_STORE);
		renderBlocks(kMaxBlocksBefore);
		const uint32_t renderEdits = deluge::renderStructuralEdits(StructuralContainer::PARAM_STORE) - renderBefore;
		g_step = "relocateKnob";
		turnParam(synth, g_clip, g_clip->paramManager, kVolume, 0x10000000);
		printf("CG-RELOCATE renderStoreEdits=%u resident=%d\n", static_cast<unsigned>(renderEdits),
		       paramResident(kVolume) ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::CcLearn: {
		// Two CCs learned by turning them on a playing MIDI clip: the first puts the clip's store in the song's clip
		// params and its CC lanes in it, the second grows those lanes.
		g_step = "learnCC";
		ParamCollectionSummary* summary = g_clip->paramManager.getMIDIParamCollectionSummary();
		const auto three = [&] {
			return setupModelStackWithThreeMainThingsButNoNoteRow(
			    memory, currentSong, deluge::model::owner_of(*g_clip->output), g_clip, &g_clip->paramManager);
		};
		turnParamIn(three(), summary, 74, 0x20000000);
		renderBlocks(kBlocksBefore);
		turnParamIn(three(), summary, 75, -0x20000000);
		const deluge::project::DocParamManager* store = currentSong->project.clip_params.find(g_clip->id());
		printf("CG-CCLEARN lanes=%d\n", store != nullptr ? static_cast<int32_t>(store->midi_params.size()) : -1);
		fflush(stdout);
		break;
	}
	case Leg::CableAdd: {
		// A cable added and its depth turned, which moves the synth's cable depths into the song's backed params; then
		// a second cable added and removed, which grows and shrinks those lanes there.
		g_step = "addCable";
		auto* synth = static_cast<SoundInstrument*>(g_clip->output);
		ModelStackWithThreeMainThings* three =
		    setupModelStackWithThreeMainThingsButNoNoteRow(memory, currentSong, synth, g_clip, &g_clip->paramManager);
		PatchCableSet* cables = g_clip->paramManager.getPatchCableSet();
		const deluge::instruments::classic::patch::CableTarget pitch =
		    deluge::instruments::classic::patch::CableTarget::param(deluge::modulation::params::LOCAL_PITCH_ADJUST);
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		const deluge::project::ParamAddress owner = *deluge::edits::ownerAddressFor(*three);
		const auto add = [&](PatchSource source) -> std::optional<size_t> {
			deluge::edits::EditCable edit = deluge::edits::EditCable::add(
			    owner, {source, pitch, deluge::instruments::classic::patch::CablePolarity::Bipolar});
			return deluge::edits::apply(ctx, edit) == Error::NONE ? cables->records().find(source, pitch)
			                                                      : std::nullopt;
		};
		const std::optional<size_t> first = add(PatchSource::Envelope1);
		if (!first.has_value()) {
			setupFailed("the first cable was not added");
			break;
		}
		g_step = "cableDepth";
		turnParamIn(
		    three, g_clip->paramManager.getPatchCableSetSummary(),
		    PatchCableSet::getParamId(cables->patchCables[*first].destination, cables->patchCables[*first].from),
		    0x10000000);
		const deluge::project::DocParamManager* store = currentSong->project.backed_params.find(
		    deluge::project::OwnerId::instrument(synth->id().value_or(0)), g_clip->id());
		const bool resident = store != nullptr && cables->depthsRelocated();
		g_step = "addSecondCable";
		const std::optional<size_t> second = add(PatchSource::Envelope2);
		if (!second.has_value()) {
			setupFailed("the second cable was not added");
			break;
		}
		g_step = "removeSecondCable";
		deluge::edits::EditCable remove = deluge::edits::EditCable::remove(
		    owner, deluge::edits::cables::index_in(cables->cableList(), PatchSource::Envelope2, pitch).value_or(0));
		deluge::edits::apply(ctx, remove);
		printf("CG-CABLEADD resident=%d\n", resident ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::Paste: {
		// The automation editor's paste: a two-node copy pasted over the second quarter of the loop, clearing the
		// nodes there and placing a node either side so the automation around it is kept.
		g_step = "paste";
		const int32_t loop = g_clip->loopLength();
		std::array<deluge::project::ParamNode, 2> nodes{
		    deluge::project::ParamNode{.pos = 0, .value = 0x30000000, .interpolated = false},
		    deluge::project::ParamNode{.pos = loop / 8, .value = -0x30000000, .interpolated = true}};
		CopiedParamAutomation copied;
		copied.width = loop / 4;
		copied.nodes = nodes.data();
		copied.numNodes = static_cast<int32_t>(nodes.size());
		ModelStackWithAutoParam* volume = volumeParam(memory);
		deluge::automation::paste(deluge::bridge::target_of(*volume, std::nullopt), loop / 4, loop / 2, 1.0f, &copied,
		                          false, volume->getLoopLength());
		copied.nodes = nullptr; // not the copy's to free
		copied.numNodes = 0;
		break;
	}
	case Leg::Trim: {
		// A clip shortened to half its loop: the nodes past it go, and a node at 0 keeps the value there.
		g_step = "trimToLength";
		ModelStackWithAutoParam* volume = volumeParam(memory);
		volume->autoParam->trimToLength(g_clip->loopLength() / 2, volume);
		break;
	}
	case Leg::Steal: {
		// A note's automation moved with it, as a note drag does: the nodes under the first quarter stolen, then put
		// back over the second.
		g_step = "stealNodes";
		const int32_t loop = g_clip->loopLength();
		ModelStackWithAutoParam* volume = volumeParam(memory);
		const deluge::project::LaneFrame frame =
		    deluge::bridge::frame_of(deluge::bridge::target_of(*volume, std::nullopt));
		deluge::project::StolenNodes stolen;
		deluge::project::stealNodes(frame, *volume->doc(), 0, loop / 4, loop, &stolen);
		g_step = "insertStolenNodes";
		deluge::project::insertStolenNodes(frame, *volume->doc(), loop / 4, loop / 4, loop, stolen);
		if (stolen.empty()) {
			setupFailed("no nodes were stolen");
		}
		break;
	}
	case Leg::DrumDel: {
		// The kit row deleted through its Edits while the kit plays (its row first plays no drum, then the kit row
		// goes, with no undo, which lets go of its drum): the drum's automation stores leave the song's backed params.
		g_step = "removeKitRow";
		// No step may hold the drum: the kit track's create is a step whose records name it, and a drum a step holds
		// waits parked rather than going
		actionLogger.deleteAllLogs();
		const deluge::project::OwnerId owner = deluge::project::OwnerId::drum(g_drum->id().value_or(0));
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		if (g_row != nullptr && g_row->row_id()) {
			deluge::edits::SetNoteRowKitRow relink{deluge::project::ClipId{g_clip->id()}, *g_row->row_id(),
			                                       std::nullopt};
			(void)deluge::edits::apply(ctx, relink, nullptr);
		}
		deluge::edits::RemoveKitRow remove{deluge::project::TrackId{g_kit->id().value_or(0)},
		                                   deluge::project::KitRowId{g_drum->id().value_or(0)}};
		(void)deluge::edits::apply(ctx, remove, nullptr);
		g_drum = nullptr;
		g_row = nullptr;
		printf("CG-DRUMDEL stores=%d\n", backedStoresOf(owner));
		fflush(stdout);
		break;
	}
	case Leg::Drum:
		g_step = "addDrum";
		g_drum = makeDrum(g_kit);
		if (g_drum != nullptr) {
			g_step = "removeDrum";
			// Never sounded and in no note row: out of the kit, then handed to the render, as a drum delete does.
			g_kit->renderingDrums.remove(g_drum);
			g_kit->removeDrum(g_drum);
			g_drum->kit = nullptr;
			AudioEngine::retire(g_drum);
			g_drum = nullptr;
		}
		break;
	case Leg::Replace: {
		g_step = "replaceInstrument";
		ParamManagerForTimeline paramManager;
		Instrument* fresh = StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager);
		if (fresh == nullptr) {
			setupFailed("no replacement synth");
			break;
		}
		auto* synth = static_cast<SoundInstrument*>(fresh);
		synth->setupAsBlankSynth(&paramManager, false);
		deluge::bridge::hold_params(*synth, nullptr, &paramManager, true);
		currentSong->replaceInstrument(static_cast<Instrument*>(g_clip->output), fresh);
		break;
	}
	case Leg::Undo: {
		g_step = "RemoveNote";
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		const std::optional<deluge::project::NoteRowAddress> address = deluge::edits::noteRowAddressFor(
		    *setupModelStackWithTimelineCounter(memory, currentSong, g_clip)->addNoteRow(g_rowIndex, g_row));
		deluge::edits::Context context{*currentSong, currentSong->project};
		deluge::edits::RemoveNote remove{address.value_or(deluge::project::NoteRowAddress{}), kNotePos};
		Action* step = nullptr;
		if (!address
		    || deluge::edits::apply(
		           context, remove,
		           deluge::edits::StepOpening{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::NOT_ALLOWED},
		           &step)
		           != Error::NONE
		    || step == nullptr) {
			setupFailed("no step for the undo");
			break;
		}
		actionLogger.closeAction(ActionType::NOTE_EDIT);
		g_step = "undo";
		(void)actionLogger.undo();
		break;
	}
	case Leg::BigRow:
		g_step = "insertNoteRowAtY(0)";
		// Below every other row: the insert moves all kBigRowCount rows (and reallocates when full).
		(void)g_clip->noteRows.insertNoteRowAtY(0);
		break;
	case Leg::RowDrag:
		g_step = "NoteRowVector::swapRows";
		// The swap a note-row drag makes (each place of a kit row's MoveNoteRow): the row with its neighbour.
		g_clip->noteRows.swapRows(0, 1);
		break;
	case Leg::ClipMove: {
		g_step = "swapClips";
		// The session view's clip drag: the clip swaps places with the one above it.
		const int32_t index = currentSong->live.clips.session_clips.getIndexForClip(g_clip);
		currentSong->live.clips.session_clips.swapClips(index, index - 1);
		deluge::model::clip_writes::adopt(*currentSong, *currentSong->live.clips.session_clips[index]);
		deluge::model::clip_writes::adopt(*currentSong, *currentSong->live.clips.session_clips[index - 1]);
		break;
	}
	case Leg::OutputMove:
		g_step = "moveOutput";
		// The arranger's output drag: the clip's output moves one place along the output list.
		currentSong->moveOutput(g_clip->output, (g_clip->output->next != nullptr) ? 1 : -1);
		break;
	case Leg::Quantize: {
		g_step = "quantize";
		alignas(ModelStackWithAutoParam) char rowMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* ms = setupModelStackWithTimelineCounter(rowMemory, currentSong, g_clip);
		ModelStackWithNoteRow* rowStack = ms->addNoteRow(g_rowIndex, g_row);
		(void)g_row->quantize(rowStack, kNoteLength, 10, 0);
		break;
	}
	case Leg::RenderSet: {
		g_step = "noteOn";
		// An audition's note-on, from the interaction tier: the drum starts rendering (its kit's rendering set gains
		// it) while the render may be walking that set.
		auto* drum = static_cast<SoundDrum*>(g_kit->drum_at(0));
		NoteRow* row = g_clip->getNoteRowForDrum(drum);
		if (drum == nullptr || row == nullptr) {
			setupFailed("the kit clip has no drum with a note row");
			break;
		}
		alignas(ModelStackWithAutoParam) char drumMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* ms =
		    setupModelStackWithThreeMainThingsButNoNoteRow(drumMemory, currentSong, drum, g_clip, &row->params());
		drum->Sound::noteOn(ms, &drum->arpeggiator, kRowNote, zeroMPEValues);
		break;
	}
	case Leg::Choke: {
		g_step = "choke";
		// The two drums sound in turn from the interaction tier, each choking the other, while the render walks the
		// kit's rendering drums as they start and stop.
		auto* first = static_cast<SoundDrum*>(g_kit->drum_at(0));
		NoteRow* row = g_clip->getNoteRowForDrum(first);
		if (row == nullptr) {
			setupFailed("the kit clip has no note row for its first drum");
			break;
		}
		for (int32_t n = 0; n < 40; n++) {
			SoundDrum* drum = (n % 2 == 0) ? first : g_drum;
			alignas(ModelStackWithAutoParam) char drumMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithThreeMainThings* ms =
			    setupModelStackWithThreeMainThingsButNoNoteRow(drumMemory, currentSong, drum, g_clip, &row->params());
			drum->noteOn(ms, kVelocity, zeroMPEValues);
			renderBlocks(10);
		}
		// Then the first sounds (a saw sustains), and the second's note-on chokes it: the first falls silent within a
		// block
		auto sound = [&](SoundDrum* drum) {
			alignas(ModelStackWithAutoParam) char drumMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithThreeMainThings* ms =
			    setupModelStackWithThreeMainThingsButNoNoteRow(drumMemory, currentSong, drum, g_clip, &row->params());
			drum->noteOn(ms, kVelocity, zeroMPEValues);
		};
		sound(first);
		renderBlocks(5);
		const size_t before = first->numActiveVoices();
		sound(g_drum);
		renderBlocks(1);
		printf("CG-CHOKE firstBefore=%d firstAfter=%zu\n", before != 0 ? 1 : 0, first->numActiveVoices());
		fflush(stdout);
		break;
	}
	case Leg::VoicePoly: {
		g_step = "noteOn";
		// More notes than the synth's voice limit: the limit is enforced as each one is published.
		auto* synth = static_cast<SoundInstrument*>(g_clip->output);
		for (int32_t n = 0; n < synth->config().voicing.max_voices + 2; n++) {
			auditionSynth(kRowNote + n);
		}
		break;
	}
	case Leg::VoiceMono:
		g_step = "noteOn";
		auditionSynth(kRowNote + 2);
		break;
	case Leg::VoiceKill: {
		g_step = "killAllVoices";
		// The oscillator-type menu's shape (gui/menu_item/osc/type.h): end the voices, then change the type.
		auto* synth = static_cast<SoundInstrument*>(g_clip->output);
		synth->killAllVoices();
		deluge::test::setOscType(*synth, 0, OscType::Square);
		break;
	}
	case Leg::VoiceFail: {
		g_step = "noteOn";
		// The failed note-on's voice goes back to the pool and was never in its sound's pool.
		auto* synth = static_cast<SoundInstrument*>(g_clip->output);
		const size_t freeBefore = AudioEngine::VoicePool::get().size();
		const size_t voicesBefore = synth->numActiveVoices();
		auditionSynth(kRowNote);
		// voicesDelta=0: the voice was never published, so its note-on failed. lastNoteSet=1: the note-on still ran to
		// its end (portamento's last note, MIDI out), as it did before a failed voice returned early.
		printf("CG-VOICEFAIL poolFreeDelta=%d voicesDelta=%d lastNoteSet=%d\n",
		       static_cast<int>(AudioEngine::VoicePool::get().size()) - static_cast<int>(freeBefore),
		       static_cast<int>(synth->numActiveVoices()) - static_cast<int>(voicesBefore),
		       synth->lastNoteCode == kRowNote ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::VoiceMultiRange:
		g_step = "deleteMultiRange";
		static_cast<SoundInstrument*>(g_clip->output)->deleteMultiRange(0, 1);
		break;
	case Leg::RenderAlloc: {
		g_step = "render";
		const uint32_t before = deluge::memory::audioTierAllocations();
		renderBlocks(kRenderAllocBlocks);
		// Then the drum's own delay, sounding with each of its notes: it starts, has its rate stepped past double, down
		// and below half (each a new tape grown and swapped in), and abandons its tapes between the notes.
		constexpr int32_t kRate = static_cast<int32_t>(deluge::modulation::params::GLOBAL_DELAY_RATE);
		auto* drum = static_cast<SoundDrum*>(g_kit->drum_at(0));
		const auto turnDrum = [&](int32_t id, int32_t value) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			turnParam(setupModelStackWithTimelineCounter(memory, currentSong, g_clip)
			              ->addNoteRow(g_rowIndex, g_row)
			              ->addOtherTwoThings(drum, &g_row->params()),
			          id, value);
		};
		setDelayType(drum, deluge::effects::DelayType::Digital);
		turnDrum(delayFeedbackId(drum), -0x60000000);
		turnDrum(kRate, 0);
		int32_t starts = 0;
		int32_t stops = 0;
		bool was = drum->core().delay().is_active();
		for (int32_t b = 0; b < kRenderAllocDelayBlocks; b++) {
			if (b == 400) {
				turnDrum(kRate, 0x30000000);
			}
			else if (b == 800) {
				turnDrum(kRate, -0x40000000);
			}
			renderBlocks(1);
			const bool now = drum->core().delay().is_active();
			starts += (!was && now) ? 1 : 0;
			stops += (was && !now) ? 1 : 0;
			was = now;
		}
		printf("CG-RENDERALLOC renderAllocs=%u delayStarts=%d delayStops=%d\n",
		       static_cast<unsigned>(deluge::memory::audioTierAllocations() - before), static_cast<int>(starts),
		       static_cast<int>(stops));
		fflush(stdout);
		turnDrum(delayFeedbackId(drum), std::numeric_limits<int32_t>::min());
		turnDrum(kRate, 0);
		setDelayType(drum, deluge::effects::DelayType::Off);
		renderBlocks(1);
		break;
	}
	case Leg::Heap: {
		g_step = "alloc";
		// The interaction tier allocating and freeing while the render plays: every heap step must be sectioned.
		void* fast = deluge::memory::alloc_fast(64, 16);
		void* sdram = delugeAlloc(4096, false);
		delugeDealloc(sdram);
		deluge::memory::dealloc(fast);
		break;
	}
	case Leg::Slab: {
		g_step = "slab";
		// A cluster-slab slot claimed, touched and released from the interaction tier while the render plays.
		DelugeSlab* slab = GeneralMemoryAllocator::get().clusterSlab();
		if (slab == nullptr) {
			setupFailed("no cluster slab");
			break;
		}
		void* slot = deluge_slab_acquire(slab, nullptr);
		if (slot == nullptr) {
			setupFailed("cluster slab acquire failed");
			break;
		}
		deluge_slab_touch(slab, slot);
		GeneralMemoryAllocator::get().freeSdram(slot); // releases through the slab
		break;
	}
	case Leg::ModFxOom: {
		g_step = "modFXType";
		const uint32_t notedBefore = deluge::notedStructuralEdits(StructuralContainer::MOD_FX_RING);
		// The song master's chorus with its ring's allocation made to fail: the type is set and its blocks pass the
		// signal through. A change to the dimension then takes a ring, and the master's render runs the effect over it.
		auto* fx = &currentSong->live.master_channel;
		setValueForTest(*currentSong->paramManager.getUnpatchedParamSet(),
		                deluge::modulation::params::UNPATCHED_MOD_FX_DEPTH, 0);
		// Which mod FX parameter gates the effect on: the song's default names feedback, which sits at its minimum.
		const ModFXParam paramBefore = fx->effectsOwner()->view->modFXParam();
		deluge::edits::changeView(fx, "modFXCurrentParam", modFXParamToString(ModFXParam::Depth));
		if (fx->effectsOwner()->effects().mod_fx.type != ModFxType::None) {
			setupFailed("the master's mod FX is not off");
			break;
		}
		// The master's dry render: its effects stage over a ramp with no mod FX.
		const MasterFxRender dry = renderMasterFx(fx, currentSong->paramManager);
		deluge::memory::failNextAllocationOfSize(kModFxRingBytes);
		deluge::edits::changeEffect(
		    fx, "modFXType",
		    deluge::serialization::Value::make_text(std::string(deluge::effects::to_string(ModFxType::Chorus))));
		const bool injected = !deluge::memory::allocationFailurePending();
		renderBlocks(4);
		const bool passthrough = !holdsRing(fx) && !renderMasterFx(fx, currentSong->paramManager).differsFrom(dry);
		deluge::edits::changeEffect(
		    fx, "modFXType",
		    deluge::serialization::Value::make_text(std::string(deluge::effects::to_string(ModFxType::Dimension))));
		const int32_t writeBefore = ringWrite(fx);
		renderBlocks(1);
		const bool recovered = holdsRing(fx) && ringWrite(fx) != writeBefore
		                       && renderMasterFx(fx, currentSong->paramManager).differsFrom(dry);
		deluge::edits::changeEffect(
		    fx, "modFXType",
		    deluge::serialization::Value::make_text(std::string(deluge::effects::to_string(ModFxType::None))));
		deluge::edits::changeView(fx, "modFXCurrentParam", modFXParamToString(paramBefore));
		renderBlocks(1);
		const bool noted = deluge::notedStructuralEdits(StructuralContainer::MOD_FX_RING) > notedBefore;
		printf("CG-MODFXOOM injected=%d passthrough=%d recovered=%d noted=%d\n", injected ? 1 : 0, passthrough ? 1 : 0,
		       recovered ? 1 : 0, noted ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::ModFxClone: {
		g_step = "cloneFrom";
		// The audio track's clone, as its clip's overdub clone and the session view's clone into a new track make one:
		// a new audio track whose chain is a copy of the chorus one. It holds its own ring from the clone on, before
		// any block renders, and runs the chorus over it.
		auto* source = static_cast<AudioOutput*>(g_audio->output);
		AudioOutput* clone = currentSong->createNewAudioOutput();
		if (clone != nullptr) {
			clone->cloneFrom(source);
		}
		const bool ring =
		    clone != nullptr && clone->effectsOwner()->effects().mod_fx.type == ModFxType::Chorus && holdsRing(clone);
		const bool renders = clone != nullptr && changesBlock(clone, g_audio->paramManager, ModFxType::Chorus);
		printf("CG-MODFXCLONE ring=%d renders=%d\n", ring ? 1 : 0, renders ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::ModFxSwap: {
		g_step = "modFXType";
		// The mod FX type menu's Edit on a synth's chain while the song plays: each change to a delay-line type holds
		// a ring and each change away from one gives it back.
		auto* synth = static_cast<SoundInstrument*>(g_clip->output);
		const uint32_t notedBefore = deluge::notedStructuralEdits(StructuralContainer::MOD_FX_RING);
		bool matched = true;
		for (const ModFxType type : {ModFxType::Chorus, ModFxType::Flanger, ModFxType::Phaser, ModFxType::Chorus}) {
			deluge::edits::changeEffect(
			    synth, "modFXType",
			    deluge::serialization::Value::make_text(std::string(deluge::effects::to_string(type))));
			renderBlocks(2);
			matched = matched && synth->effects().mod_fx.type == type
			          && holdsRing(synth) == deluge::effects::is_ring_type(type);
		}
		const bool noted = deluge::notedStructuralEdits(StructuralContainer::MOD_FX_RING) > notedBefore;
		printf("CG-MODFXSWAP rings=%d noted=%d\n", matched ? 1 : 0, noted ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::GrainOom: {
		g_step = "modFXType";
		const uint32_t notedBefore = deluge::notedStructuralEdits(StructuralContainer::GRAIN_BLOCK);
		// The song master's grain with its ring's allocation made to fail: the type is set and its blocks pass the
		// signal through. Setting the grain again takes a ring, and the master's render runs the effect over it.
		auto* fx = &currentSong->live.master_channel;
		setValueForTest(*currentSong->paramManager.getUnpatchedParamSet(),
		                deluge::modulation::params::UNPATCHED_MOD_FX_DEPTH, 0);
		const ModFXParam paramBefore = fx->effectsOwner()->view->modFXParam();
		deluge::edits::changeView(fx, "modFXCurrentParam", modFXParamToString(ModFXParam::Depth));
		if (fx->effectsOwner()->effects().mod_fx.type != ModFxType::None) {
			setupFailed("the master's mod FX is not off");
			break;
		}
		// The master's dry render: its effects stage over a ramp with no mod FX.
		const MasterFxRender dry = renderMasterFx(fx, currentSong->paramManager);
		deluge::memory::failNextAllocationOfSize(kGrainRingBytes);
		deluge::edits::changeEffect(
		    fx, "modFXType",
		    deluge::serialization::Value::make_text(std::string(deluge::effects::to_string(ModFxType::Grain))));
		const bool injected = !deluge::memory::allocationFailurePending();
		renderBlocks(4);
		const bool passthrough = !fx->effectsOwner()->core->granular().holds_ring()
		                         && !renderMasterFx(fx, currentSong->paramManager).differsFrom(dry);
		deluge::edits::changeEffect(
		    fx, "modFXType",
		    deluge::serialization::Value::make_text(std::string(deluge::effects::to_string(ModFxType::Grain))));
		const int64_t writeBefore = grainWrite(fx);
		renderBlocks(1);
		const bool recovered = fx->effectsOwner()->core->granular().holds_ring() && grainWrite(fx) != writeBefore
		                       && renderMasterFx(fx, currentSong->paramManager).differsFrom(dry);
		deluge::edits::changeEffect(
		    fx, "modFXType",
		    deluge::serialization::Value::make_text(std::string(deluge::effects::to_string(ModFxType::None))));
		deluge::edits::changeView(fx, "modFXCurrentParam", modFXParamToString(paramBefore));
		renderBlocks(1);
		const bool noted = deluge::notedStructuralEdits(StructuralContainer::GRAIN_BLOCK) > notedBefore;
		printf("CG-GRAINOOM injected=%d passthrough=%d recovered=%d noted=%d\n", injected ? 1 : 0, passthrough ? 1 : 0,
		       recovered ? 1 : 0, noted ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::DelayKnob: {
		g_step = "delayFeedback";
		// A knob lifting an OFF delay's feedback off its minimum turns it on, digital; one already on, or set OFF
		// with its feedback up, keeps its type. On a synth's sound, then on the song master's chain.
		using deluge::effects::DelayType;
		constexpr int32_t kMinimum = std::numeric_limits<int32_t>::min();
		auto* synth = static_cast<SoundInstrument*>(g_clip->output);
		ParamManager& synthParams = g_clip->paramManager;
		turnDelayFeedback(synth, g_clip, synthParams, kMinimum);
		setDelayType(synth, DelayType::Off);
		turnDelayFeedback(synth, g_clip, synthParams, 0);
		const bool lifted = synth->effects().delay.type == DelayType::Digital;
		setDelayType(synth, DelayType::Analog);
		turnDelayFeedback(synth, g_clip, synthParams, kMinimum);
		turnDelayFeedback(synth, g_clip, synthParams, 0);
		const bool analogKept = synth->effects().delay.type == DelayType::Analog;
		setDelayType(synth, DelayType::Off);
		turnDelayFeedback(synth, g_clip, synthParams, 0x20000000);
		const bool offKept = synth->effects().delay.type == DelayType::Off;
		turnDelayFeedback(synth, g_clip, synthParams, kMinimum);

		auto& master = currentSong->live.master_channel;
		turnDelayFeedback(&master, currentSong, currentSong->paramManager, kMinimum);
		setDelayType(&master, DelayType::Off);
		turnDelayFeedback(&master, currentSong, currentSong->paramManager, 0);
		const bool chain = master.effectsOwner()->effects().delay.type == DelayType::Digital;
		turnDelayFeedback(&master, currentSong, currentSong->paramManager, kMinimum);
		setDelayType(&master, DelayType::Off);
		renderBlocks(1);
		printf("CG-DELAYKNOB lifted=%d analogKept=%d offKept=%d chain=%d\n", lifted ? 1 : 0, analogKept ? 1 : 0,
		       offKept ? 1 : 0, chain ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::DelayOom: {
		g_step = "delayType";
		// The arena's region made to fail when a synth's delay is set on: the delay cannot start and the audio passes
		// through. The arena's next maintenance lends a region, and the delay starts on the next block.
		auto& memory = deluge::memory::hostMemory();
		deluge::memory::hostMemory().maintain();
		const uint32_t notedBefore = deluge::notedStructuralEdits(StructuralContainer::RENDER_MEMORY);
		if (memory.arena().regions() != 0) {
			setupFailed("the tape arena holds a region with no delay on");
			break;
		}
		auto* synth = static_cast<SoundInstrument*>(g_clip->output);
		// The rate set while the delay is OFF reserves nothing; lifting the feedback then turns it on, and the
		// region its projection lends is the one made to fail.
		turnParam(synth, g_clip, g_clip->paramManager,
		          static_cast<int32_t>(deluge::modulation::params::GLOBAL_DELAY_RATE), 0);
		deluge::memory::failNextAllocationOfSize(deluge::host::HostMemory::kTapeArena.region_bytes);
		turnDelayFeedback(synth, g_clip, g_clip->paramManager, 0);
		const bool injected = !deluge::memory::allocationFailurePending()
		                      && synth->effects().delay.type == deluge::effects::DelayType::Digital;
		auditionOn(g_clip, kRowNote, true);
		renderBlocks(8);
		const bool passthrough = !synth->core().delay().is_active() && memory.arena().regions() == 0;
		deluge::memory::hostMemory().maintain();
		renderBlocks(8);
		const bool recovered = synth->core().delay().is_active() && memory.arena().regions() >= 1;
		tearDownDelay(g_clip);
		renderBlocks(1);
		deluge::memory::hostMemory().maintain();
		const bool noted = deluge::notedStructuralEdits(StructuralContainer::RENDER_MEMORY) > notedBefore;
		printf("CG-DELAYOOM injected=%d passthrough=%d recovered=%d noted=%d\n", injected ? 1 : 0, passthrough ? 1 : 0,
		       recovered ? 1 : 0, noted ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::DelayMargin: {
		g_step = "delayStart";
		// Five synths' delays at their slowest rate, the largest tapes, starting on the same block: their reserves,
		// worked out from their settings as each is set up, are in the arena before the downbeat, so every one starts
		// on that block.
		auto& memory = deluge::memory::hostMemory();
		std::array<InstrumentClip*, 5> clips{g_clip, makeSynthClip(), makeSynthClip(), makeSynthClip(),
		                                     makeSynthClip()};
		if (std::ranges::find(clips, nullptr) != clips.end()) {
			break;
		}
		for (InstrumentClip* clip : clips) {
			setUpDelay(clip, 0, std::numeric_limits<int32_t>::min());
		}
		const uint32_t shortfallsBefore = memory.stats().shortfalls;
		for (InstrumentClip* clip : clips) {
			auditionOn(clip, kRowNote, true);
		}
		renderBlocks(1);
		const bool shortfall = memory.stats().shortfalls > shortfallsBefore;
		const bool started = std::ranges::all_of(clips, [](InstrumentClip* clip) {
			return static_cast<SoundInstrument*>(clip->output)->core().delay().is_active();
		});
		for (InstrumentClip* clip : clips) {
			tearDownDelay(clip);
		}
		renderBlocks(1);
		deluge::memory::hostMemory().maintain();
		printf("CG-DELAYMARGIN shortfall=%d started=%d\n", shortfall ? 1 : 0, started ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::DelayOff: {
		g_step = "delayOff";
		// A ringing synth delay set OFF gives its tapes back and leaves the margin; set on again it starts again; a
		// hibernating owner gives its tapes back; a clone is counted; a destroyed owner leaves the count; and with
		// every delay OFF the arena returns its regions.
		using deluge::effects::DelayType;
		auto& memory = deluge::memory::hostMemory();
		auto* synth = static_cast<SoundInstrument*>(g_clip->output);
		const uint32_t notedBefore = deluge::notedStructuralEdits(StructuralContainer::RENDER_MEMORY);
		setUpDelay(g_clip, 0, 0);
		auditionOn(g_clip, kRowNote, true);
		renderBlocks(20);
		const std::size_t liveRinging = memory.arena().live_blocks();
		setDelayType(synth, DelayType::Off);
		const bool off = synth->core().delay().is_active() == false && !synth->core().delay().counted()
		                 && memory.arena().live_blocks() < liveRinging;
		setDelayType(synth, DelayType::Digital);
		renderBlocks(20);
		const bool on = synth->core().delay().is_active() && synth->core().delay().counted();
		synth->wontBeRenderedForAWhile();
		const bool hibernate = !synth->core().delay().is_active();

		InstrumentClip* other = makeSynthClip();
		bool clone = false;
		if (other != nullptr) {
			auto* second = static_cast<SoundInstrument*>(other->output);
			// A clone's effects: the other's filters, saturation, mod FX, sidechain, delay and stutter.
			const deluge::effects::EffectStates& from = synth->effects();
			deluge::model::changeEffects(*second->effectsOwner(), [&](deluge::effects::EffectStates& e) {
				e.filter = from.filter;
				e.saturation = from.saturation;
				e.mod_fx = from.mod_fx;
				e.sidechain = from.sidechain;
				e.delay = from.delay;
				e.stutter = from.stutter;
			});
			clone = second->core().delay().counted() && second->effects().delay.type == DelayType::Digital;
		}
		const bool count = memory.arena().open_slots() == ownersWithDelayOn();

		// A synth outside the song with its delay on, retired as a deleted output is: once destroyed it is not counted.
		ParamManagerForTimeline paramManager;
		auto* lone =
		    static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager));
		bool destroyed = false;
		if (lone != nullptr) {
			setDelayType(lone, DelayType::Digital);
			const std::size_t withLone = memory.arena().open_slots();
			AudioEngine::retire(static_cast<Output*>(lone));
			renderBlocks(3);
			AudioEngine::reclaimRetired();
			destroyed = memory.arena().open_slots() == withLone - 1;
		}

		tearDownDelay(g_clip);
		if (other != nullptr) {
			setDelayType(static_cast<SoundInstrument*>(other->output), DelayType::Off);
		}
		renderBlocks(1);
		deluge::memory::hostMemory().maintain();
		const bool released = memory.arena().open_slots() != 0 || memory.arena().regions() == 0;
		const bool noted = deluge::notedStructuralEdits(StructuralContainer::RENDER_MEMORY) > notedBefore;
		printf("CG-DELAYOFF off=%d on=%d hibernate=%d clone=%d count=%d destroyed=%d released=%d noted=%d\n",
		       off ? 1 : 0, on ? 1 : 0, hibernate ? 1 : 0, clone ? 1 : 0, count ? 1 : 0, destroyed ? 1 : 0,
		       released ? 1 : 0, noted ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::StutterHandoff: {
		g_step = "stutter";
		// While the song plays: the gold knob's press stutters the audio track; the song's stutter then begins the
		// kit's, which ends the track's in the same section; the kit's release ends it.
		deluge::model::SongStutter& stutter = currentSong->live.stutter;
		auto* track = static_cast<AudioOutput*>(g_audio->output);
		const uint32_t notedBefore = deluge::notedStructuralEdits(StructuralContainer::STUTTER_TAPE);
		deluge::model::beginStutter(*track->effectsOwner(), g_audio->paramManager);
		const bool first = stutter.isStuttering(*track->effectsOwner()->core)
		                   && deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering);
		renderBlocks(20);
		const auto rate = static_cast<uint32_t>(
		    deluge::model::stutterRate(&g_clip->paramManager, 0, currentSong->getInputTickMagnitude(),
			                           playbackHandler.getTimePerInternalTickInverse()));
		const bool handed =
		    stutter.begin(*g_kit->effectsOwner()->core, g_kit->effectsOwner()->effects().stutter, rate) == Error::NONE;
		const bool second = handed && stutter.isStuttering(*g_kit->effectsOwner()->core)
		                    && !stutter.isStuttering(*track->effectsOwner()->core);
		renderBlocks(20);
		deluge::model::endStutter(&g_clip->paramManager);
		renderBlocks(5);
		const bool ended = !stutter.active() && !deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering);
		const bool noted = deluge::notedStructuralEdits(StructuralContainer::STUTTER_TAPE) >= notedBefore + 3;
		printf("CG-STUTTERHANDOFF first=%d second=%d ended=%d noted=%d\n", first ? 1 : 0, second ? 1 : 0, ended ? 1 : 0,
		       noted ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::StutterOom: {
		g_step = "stutter";
		// The kit's quantized stutter (the song's settings, quantized by default) with its tape made to fail: no
		// stutter, no stutter UI mode, and the snap of the stutter-rate param undone.
		deluge::model::SongStutter& stutter = currentSong->live.stutter;
		UnpatchedParamSet* unpatched = g_clip->paramManager.getUnpatchedParamSet();
		// A knob position of 20 snaps to 32nds: the rate of knob position 8.
		const int32_t before = deluge::modulation::params::value_for_knob(
		    unpatched->kind, deluge::modulation::params::UNPATCHED_STUTTER_RATE, 20);
		seedStutterRate(*unpatched, 0);
		const auto rate = static_cast<uint32_t>(
		    deluge::model::stutterRate(&g_clip->paramManager, 8, currentSong->getInputTickMagnitude(),
			                           playbackHandler.getTimePerInternalTickInverse()));
		seedStutterRate(*unpatched, before);
		const bool quantized = currentSong->live.master_channel.binding().effects().stutter.quantized
		                       && g_kit->effectsOwner()->effects().stutter.use_song_stutter;
		deluge::memory::failNextAllocationOfSize(deluge::effects::tape_shape(rate, true).frames
		                                         * sizeof(deluge::dsp::StereoSample));
		deluge::model::beginStutter(*g_kit->effectsOwner(), g_clip->paramManager);
		const bool injected = quantized && !deluge::memory::allocationFailurePending();
		const bool stuttering = stutter.active();
		const bool uiMode = deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering);
		const bool restored =
		    deluge::players::shownValue(*unpatched, deluge::modulation::params::UNPATCHED_STUTTER_RATE) == before
		    && stutter.lastQuantizedKnobDiff == 0;
		renderBlocks(2);
		printf("CG-STUTTEROOM injected=%d stuttering=%d uiMode=%d restored=%d\n", injected ? 1 : 0, stuttering ? 1 : 0,
		       uiMode ? 1 : 0, restored ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::StutterDelete: {
		g_step = "stutter";
		// A synth outside the song, quantized-stuttering, retired as a deleted output is: its destruction ends the
		// stutter and clears the snap memory, so the next free stutter is not offset by its note length.
		deluge::model::SongStutter& stutter = currentSong->live.stutter;
		ParamManagerForTimeline paramManager;
		auto* lone =
		    static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager));
		if (lone == nullptr) {
			setupFailed("no synth");
			break;
		}
		UnpatchedParamSet* unpatched = paramManager.getUnpatchedParamSet();
		// A knob position of 20 snaps to 32nds, knob position 8: the snap's offset from the param is -12.
		seedStutterRate(*unpatched, deluge::modulation::params::value_for_knob(
		                                unpatched->kind, deluge::modulation::params::UNPATCHED_STUTTER_RATE, 20));
		deluge::model::beginStutter(*lone->effectsOwner(), paramManager);
		const bool began = stutter.isStuttering(lone->core()) && stutter.lastQuantizedKnobDiff == 8 - 20;
		AudioEngine::retire(static_cast<Output*>(lone));
		renderBlocks(3);
		AudioEngine::reclaimRetired();
		const bool ended = !stutter.active() && !deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering);
		const bool cleared = stutter.lastQuantizedKnobDiff == 0 && stutter.valueBeforeStuttering == 0;
		printf("CG-STUTTERDELETE began=%d ended=%d cleared=%d\n", began ? 1 : 0, ended ? 1 : 0, cleared ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::StutterSwap: {
		g_step = "songSwap";
		// The kit stuttering when a song swap with the clock running makes a new song current, as a load or a launch
		// does: the swap's interaction side ends the outgoing song's stutter and gives its tape back, which is read
		// from the outgoing song before it is retired.
		const uint32_t notedBefore = deluge::notedStructuralEdits(StructuralContainer::STUTTER_TAPE);
		deluge::model::beginStutter(*g_kit->effectsOwner(), g_clip->paramManager);
		const bool began = currentSong->live.stutter.isStuttering(*g_kit->effectsOwner()->core)
		                   && deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering);
		renderBlocks(20);
		Song* const outgoing = currentSong;
		AudioEngine::songSwapAboutToHappen();
		preLoadedSong = new (deluge::memory::alloc_fast(sizeof(Song))) Song();
		std::ignore = preLoadedSong->paramManager.setupUnpatched();
		deluge::model::initGlobalParams(&preLoadedSong->paramManager);
		preLoadedSong->setupDefault();
		std::ignore = preLoadedSong->ensureAtLeastOneSessionClip();
		(void)deluge::bridge::publish_incoming(*preLoadedSong); // as a load publishes it before arming the swap
		const bool playing = playbackHandler.isEitherClockActive();
		playbackHandler.doSongSwap(true);
		const bool ended = !outgoing->live.stutter.active();
		const bool freed = deluge::notedStructuralEdits(StructuralContainer::STUTTER_TAPE) >= notedBefore + 2;
		AudioEngine::retire(outgoing);
		AudioEngine::awaitRetired();
		setUIForLoadedSong(currentSong);
		deluge::ui::scenes::spec::stage({});
		// The scenario goes on in the new song.
		g_kit = nullptr;
		g_clip = nullptr;
		g_home = currentSong->live.clips.session_clips.size() > 0 ? currentSong->live.clips.session_clips[0] : nullptr;
		renderBlocks(5);
		printf("CG-STUTTERSWAP began=%d playing=%d ended=%d freed=%d\n", began ? 1 : 0, playing ? 1 : 0, ended ? 1 : 0,
		       freed ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::StutterClear: {
		g_step = "clearSong";
		// The kit stuttering when the clear-song menu's accept swaps the song for a new one, the clock stopped first:
		// the old song's stutter ends and gives its tape back before the song is let go. The old song is freed inside
		// the accept, so only the hand-over it notes can be read.
		const uint32_t notedBefore = deluge::notedStructuralEdits(StructuralContainer::STUTTER_TAPE);
		deluge::model::beginStutter(*g_kit->effectsOwner(), g_clip->paramManager);
		const bool began = currentSong->live.stutter.isStuttering(*g_kit->effectsOwner()->core)
		                   && deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering);
		renderBlocks(20);
		deluge::storage::load::clearSong();
		// The begin noted one hand-over and the end, before the old song was let go, another.
		const bool freed = deluge::notedStructuralEdits(StructuralContainer::STUTTER_TAPE) >= notedBefore + 2;
		// The scenario goes on in the new song.
		g_kit = nullptr;
		g_clip = nullptr;
		g_home = currentSong->live.clips.session_clips.size() > 0 ? currentSong->live.clips.session_clips[0] : nullptr;
		renderBlocks(5);
		printf("CG-STUTTERCLEAR began=%d freed=%d\n", began ? 1 : 0, freed ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::GrainSwap: {
		g_step = "modFXType";
		// The mod FX type menu's Edit on a synth's chain while the song plays: the grain holds its ring exactly while
		// its type is the grain, and the chorus between holds the mod FX ring.
		auto* synth = static_cast<SoundInstrument*>(g_clip->output);
		const uint32_t notedBefore = deluge::notedStructuralEdits(StructuralContainer::GRAIN_BLOCK);
		bool matched = true;
		for (const ModFxType type : {ModFxType::Grain, ModFxType::Chorus, ModFxType::Grain, ModFxType::None}) {
			deluge::edits::changeEffect(
			    synth, "modFXType",
			    deluge::serialization::Value::make_text(std::string(deluge::effects::to_string(type))));
			renderBlocks(2);
			matched = matched && synth->effects().mod_fx.type == type
			          && synth->core().granular().holds_ring() == (type == ModFxType::Grain)
			          && holdsRing(synth) == deluge::effects::is_ring_type(type);
		}
		const bool noted = deluge::notedStructuralEdits(StructuralContainer::GRAIN_BLOCK) > notedBefore;
		printf("CG-GRAINSWAP blocks=%d noted=%d\n", matched ? 1 : 0, noted ? 1 : 0);
		fflush(stdout);
		break;
	}
	case Leg::Done:
		break;
	}
	g_step = nullptr;
}

void printLine(bool aborted) {
	const uint32_t total = deluge::unguardedStructuralEditsTotal() - g_totalBefore;
	char kinds[160] = "";
	size_t used = 0;
	for (size_t k = 0; k < static_cast<size_t>(StructuralContainer::COUNT_); k++) {
		const uint32_t delta = deluge::unguardedStructuralEdits(static_cast<StructuralContainer>(k)) - g_before[k];
		if (delta != 0 && used < sizeof(kinds)) {
			used += static_cast<size_t>(snprintf(kinds + used, sizeof(kinds) - used, "%s%s=%u", used ? "," : "",
			                                     kindName(static_cast<StructuralContainer>(k)),
			                                     static_cast<unsigned>(delta)));
		}
	}
	char line[384];
	const int n =
	    snprintf(line, sizeof(line), "CG-%s unguarded=%u kinds=%s%s%s\n", legName(g_leg), static_cast<unsigned>(total),
		         used ? kinds : "-", aborted ? " aborted=1 step=" : "", aborted ? (g_step ? g_step : "?") : "");
	fflush(stdout);
	if (n > 0) {
		(void)write(STDOUT_FILENO, line, static_cast<size_t>(std::min<int>(n, sizeof(line) - 1)));
	}
}

/// Installed around an edit and the blocks after it: a contract violation (which aborts on the host) or a fault
/// still reports the leg, marked aborted=1 with its step, before the process dies with the signal.
/// @note Not async-signal-safe (snprintf, fflush); accepted for a host-only diagnostic that is about to die anyway.
void reportAborted(int signal) {
	printLine(true);
	char line[64];
	const int n = snprintf(line, sizeof(line), "CG-RESULT failures=%d\n", g_report.failures());
	if (n > 0) {
		(void)write(STDOUT_FILENO, line, static_cast<size_t>(n));
	}
	std::signal(signal, SIG_DFL);
	std::raise(signal);
}

void cleanUpLeg() {
	playbackHandler.recording = RecordingMode::OFF;
	if (playbackHandler.isEitherClockActive()) {
		playbackHandler.endPlayback();
	}
	deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
	currentSong->setCurrentClip(g_home);
	deluge::ports::focus_knobs_on(g_home);
	g_clip = nullptr;
	g_row = nullptr;
}

void runTick() {
	switch (g_stage) {
	case Stage::Setup:
		if (g_leg == Leg::Done) {
			g_stage = Stage::Summary;
			break;
		}
		if (!setupLeg()) {
			g_stage = Stage::Summary;
			break;
		}
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		g_timerAtStart = AudioEngine::audioSampleTimer;
		g_blocks = 0;
		g_stage = Stage::Before;
		break;
	case Stage::Before: {
		renderBlocks(1);
		// The first tick of this playback is told by its time: lastTimerTickActioned keeps the previous playback's
		// value until then.
		const bool ticked =
		    static_cast<int32_t>(static_cast<uint32_t>(playbackHandler.timeLastTimerTickBig >> 32) - g_timerAtStart)
		    >= 0;
		const auto ticks = ticked ? static_cast<int32_t>(playbackHandler.lastTimerTickActioned) : 0;
		if (++g_blocks < kBlocksBefore || (ticks <= 0 && g_blocks < kMaxBlocksBefore)) {
			break;
		}
		if (ticks <= 0) {
			setupFailed("the render actioned no ticks: the clock never ran");
			g_stage = Stage::Summary;
			break;
		}
		g_stage = Stage::Edit;
		break;
	}
	case Stage::Edit: {
		g_totalBefore = deluge::unguardedStructuralEditsTotal();
		g_loneBefore = deluge::loneIndexedNodeEdits();
		for (size_t k = 0; k < static_cast<size_t>(StructuralContainer::COUNT_); k++) {
			g_before[k] = deluge::unguardedStructuralEdits(static_cast<StructuralContainer>(k));
		}
		std::signal(SIGABRT, reportAborted);
		std::signal(SIGSEGV, reportAborted);
		const auto editStart = std::chrono::steady_clock::now();
		editLeg();
		const auto editMicros =
		    std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - editStart).count();
		if (g_leg == Leg::VoiceMono) {
			// The MONO re-trigger runs wholly inside one section: its host wall time bounds that section.
			printf("CG-MASK leg=VOICEMONO maskMicros=%lld\n", static_cast<long long>(editMicros));
			fflush(stdout);
		}
		if (g_leg == Leg::BigRow) {
			// The whole edit's host wall time: an upper bound on the section it holds -- the row vector's insert,
			// which moves every row -- against a render block of 128 frames, some 2900 us.
			printf("CG-MASK leg=BIGROW rows=%d maskMicros=%lld\n", static_cast<int>(g_clip->noteRows.size()),
			       static_cast<long long>(editMicros));
			fflush(stdout);
		}
		renderBlocks(kBlocksAfter);
		std::signal(SIGABRT, SIG_DFL);
		std::signal(SIGSEGV, SIG_DFL);
		printLine(false);
		printf("CG-NODES leg=%s lone=%u\n", legName(g_leg),
		       static_cast<unsigned>(deluge::loneIndexedNodeEdits() - g_loneBefore));
		fflush(stdout);
		g_stage = Stage::After;
		break;
	}
	case Stage::After:
		cleanUpLeg();
		g_leg = static_cast<Leg>(static_cast<uint8_t>(g_leg) + 1);
		g_stage = Stage::Setup;
		break;
	case Stage::Summary:
		g_report.printResult();
		fflush(stdout);
		g_summaryPrinted = true;
		break;
	}
}

} // namespace

extern "C" {

void deluge_scenario_container_guard_begin(void) {
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Setup;
	g_leg = Leg::NoteAdd;
	g_stepDone = false;
	g_summaryPrinted = false;
	g_report.reset();
	// Every leg's gesture is made from the session view (the clip view the harness boots into dereferences
	// getCurrentInstrumentClip() unconditionally).
	deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
	g_home = currentSong->live.clips.session_clips.size() > 0 ? currentSong->live.clips.session_clips[0] : nullptr;
	if (g_home == nullptr) {
		setupFailed("the boot song has no clip");
		g_stage = Stage::Summary;
	}
}

bool deluge_scenario_container_guard_complete(void) {
	return g_summaryPrinted;
}

void deluge_scenario_container_guard_dispatch_step(void) {
	if (g_summaryPrinted) {
		return;
	}
	g_stepDone = false;
	runTick();
	g_stepDone = true;
}

bool deluge_scenario_container_guard_step_done(void) {
	return g_stepDone;
}

int32_t deluge_scenario_container_guard_failures(void) {
	return g_report.failures();
}

} // extern "C"
