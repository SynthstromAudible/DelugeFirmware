// Unit harness for the Edit substrate:
// dispatcher wiring, then the SetParamValue edit, its Consequence production, coalescence, and
// undo. Runs as the edit_substrate scenario (scenarios/drivers/driver.h): the real UnpatchedParamSet,
// ActionLogger and allocator, on x86 and, through the qemu-arm build of golden_vt_render, on ARM.
//
// Exit: 0 = all checks pass, 1 = a failure.
//
// Gate edit-substrate:
//     the Edit substrate on its own: the dispatcher's wiring, and SetParamValue, DeleteParamAutomation and
//     PasteParamAutomation's mutation, Consequence, coalescence and undo, plus ParamSnapshot staying equivalent to the
//     store through region and scalar edits (self-checking)
//
// Gate app-asan-edit-substrate:
//     the edit-substrate gate's checks, on a host app built with AddressSanitizer and UBSan and the allocator's heap
//     poisoning: any use-after-free, overflow or undefined behaviour the scenario reaches is fatal (a sound plays its
//     record's state, so a record freed under it would read freed memory)

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "effects/words.h"
#include "instruments/classic/source_constants.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/fx/chain_params.h"
#include "model/fx/effects_owner.h"
#include "model/lane_owner.h"
#include "model/project_bridge/param_held.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>

#include "memory/general_memory_allocator.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/consequence/consequence_instrument_delta.h"
#include "model/consequence/consequence_param_change.h"
#include "model/edits/delete_param_automation.h"
#include "model/edits/param_address_for.h"
#include "model/edits/paste_param_automation.h"
#include "model/edits/record_pairs.h"
#include "model/edits/set_param_value.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/snapshot/param_snapshot.h"
#include "model/song/song.h"
#include "model/topology/topology_generation.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/copied_param_automation.h"
#include "modulation/knob_target.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "plugin/types/setting.h"
#include "project/capture_stores.h"
#include "project/controller_mapping.h"
#include "project/fx_chain.h"
#include "project/interpolation.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h" // setNodeAtPos
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/shared.h"
#include "project/song.h" // deluge::project::Song::resolveParam (equivalence spec)
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "scenarios/gold_knob_gestures.h"
#include <array>
#include <cstring>
#include <optional>
#include <set>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "effects/plugin.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/dx7_init_voice.h"
#include "instruments/classic/settings.h"
#include "instruments/classic/state_access.h"
#include "io/midi/mapping_index.h"
#include "memory/heaps.h"
#include "model/drum/drum.h"
#include "model/drum/gate_drum.h"
#include "model/edits/change_effect.h"
#include "model/edits/instance_edits.h"
#include "model/edits/learn_mapping.h"
#include "model/edits/set_chain_view.h"
#include "model/edits/set_controls.h"
#include "model/edits/set_dx_patch.h"
#include "model/edits/set_effect_setting.h"
#include "model/edits/set_engine_setting.h"
#include "model/edits/set_source_ranges.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/project_bridge/song_serialization.h"
#include "model/project_bridge/source_bridge.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/topology/render_walk.h"
#include "model/topology/topology_publication.h"
#include "model/topology/topology_snapshot.h"
#include "model/topology/track_table.h"
#include "processing/audio_output.h"
#include "processing/dx7/dx_patch.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/instrument_slot.h"
#include "project/while_recording.h"
#include "scenarios/drivers/driver.h"
#include "scenarios/drivers/tree_load.h"
#include "scenarios/slot_coherence.h"
#include "serialization/parse_xml.h"
#include "serialization/tree.h"
#include "storage/document_format.h"
#include "storage/multi_range/multi_range.h"
#include "storage/multi_range/multisample_range.h"
#include "storage/storage_manager.h"
#include "storage/tree_document.h"
#include "storage/value_serializer.h"
#include "storage/value_tree_deserializer.h"
#include "support/current_song.h"
#include "support/lane_stacks.h"
#include "support/lane_values.h"
#include "support/main_numbering.h"
#include "synth/modulation/cable.h"
#include "ui/scenes/bind/knob_focus.h"
#include "util/misc.h"
import deluge.dsp.core;
import deluge.dsp.fixed.dx7;

using deluge::effects::LpfMode;

using namespace deluge;

namespace {

using deluge::scenarios::driver::Io;

/// Where this driver's prints go: what its process wrote to stdout and stderr.
Io io{};

namespace {

int failures = 0;

void check(bool ok, const char* what) {
	if (!ok) {
		std::fprintf(io.err, "FAIL: %s\n", what);
		failures++;
	}
}

// Pins the dispatcher contract: apply() runs the edit exactly once and passes its result through.
struct FakeEdit final : deluge::edits::Edit {
	int32_t applied = 0;
	Error result = Error::NONE;
	Error apply(deluge::edits::Context&) override {
		applied++;
		return result;
	}
};

void testDispatcher(deluge::edits::Context& ctx) {
	{
		FakeEdit edit;
		check(deluge::edits::apply(ctx, edit) == Error::NONE, "dispatcher: success passes through");
		check(edit.applied == 1, "dispatcher: edit applied exactly once");
	}
	{
		FakeEdit edit;
		edit.result = Error::UNSPECIFIED;
		check(deluge::edits::apply(ctx, edit) == Error::UNSPECIFIED, "dispatcher: error passes through");
		check(edit.applied == 1, "dispatcher: failing edit still applied exactly once");
	}
}

// The harness's audio clip, whose own params the clip-level cases edit.
AudioClip* g_audioClip = nullptr;

// The song's own param @p paramId, as the engine names it.
ModelStackWithAutoParam* songStack(char* buf, ::Song& song, int32_t paramId) {
	return song.setupModelStackWithSongAsTimelineCounter(buf)->getUnpatchedAutoParamFromId(paramId);
}

// The harness audio clip's own param @p paramId, as the engine names it.
ModelStackWithAutoParam* clipStack(char* buf, ::Song& song, int32_t paramId) {
	return setupModelStackWithThreeMainThingsButNoNoteRow(buf, &song, deluge::model::owner_of(*g_audioClip->output),
	                                                      g_audioClip, &g_audioClip->paramManager)
	    ->getUnpatchedAutoParamFromId(paramId);
}

/// @return How many pairs of @p address's lane @p step's records hold.
int32_t lane_pairs_in(const Action* step, const deluge::project::ParamAddress& address) {
	int32_t count = 0;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const auto* pairs =
		    dynamic_cast<const deluge::edits::RecordPairs*>(static_cast<const ConsequenceEdit*>(c)->inverse());
		if (pairs == nullptr) {
			continue;
		}
		for (const auto& pair : pairs->pairs().of<deluge::project::ParamLaneRecords>()) {
			count += pair.key == address ? 1 : 0;
		}
	}
	return count;
}

void testSetParamValuePilot(deluge::edits::Context& ctx) {
	constexpr int32_t kParam = 2;

	actionLogger.deleteAllLogs();

	alignas(ModelStackWithAutoParam) char buf[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithAutoParam* ms = songStack(buf, ctx.song, kParam);

	int32_t oldValue = deluge::players::shownValue(*ms);
	int32_t newValue = oldValue + 100;

	// 1. Mutation: shown value + owner store scalar both updated; scalar path (length 0).
	{
		deluge::edits::SetParamValue edit{*deluge::edits::addressFor(*ms),
		                                  newValue,
		                                  deluge::project::WhileRecording::Record,
		                                  0,
		                                  0,
		                                  deluge::edits::SetParamValue::Resolve::EXACT};
		check(deluge::edits::apply(ctx, edit) == Error::NONE, "pilot: apply succeeds");
	}
	check(deluge::players::shownValue(*ms) == newValue, "pilot: the param shows the value");
	check(base_value(0, *ms->doc()) == newValue, "pilot: DOM store scalar updated");

	// 2. Undo record: one open Action of the right type, holding the lane's pair.
	Action* action = actionLogger.firstAction[BEFORE];
	check(action != nullptr, "pilot: an Action was opened");
	check(action->type == ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE, "pilot: Action type is param change");
	check(lane_pairs_in(action, *deluge::edits::addressFor(*ms)) == 1, "pilot: the lane's pair recorded");
	check(action->nextAction == nullptr, "pilot: exactly one Action");
	Consequence* firstCons = action->firstConsequence;
	check(firstCons != nullptr, "pilot: consequence present on the Action");

	// 3. Coalescence: a second turn of the same knob merges into the SAME Action, its pair folded into the first
	//    (the oldest before kept) — pointer-equality pins the record.
	{
		deluge::edits::SetParamValue edit{*deluge::edits::addressFor(*ms),
		                                  newValue + 100,
		                                  deluge::project::WhileRecording::Record,
		                                  0,
		                                  0,
		                                  deluge::edits::SetParamValue::Resolve::EXACT};
		check(deluge::edits::apply(ctx, edit) == Error::NONE, "pilot: second apply succeeds");
	}
	check(actionLogger.firstAction[BEFORE] == action, "pilot: second turn coalesced into same Action");
	check(action->nextAction == nullptr, "pilot: still exactly one Action");
	check(action->firstConsequence == firstCons, "pilot: the second turn's pair folded into the first record");
	check(deluge::players::shownValue(*ms) == newValue + 100, "pilot: second value applied");
	// Invariant: the Edit's frame and the interior site's frame record one pair of the lane between them
	check(lane_pairs_in(action, *deluge::edits::addressFor(*ms)) == 1,
	      "pilot/S6: one pair for the lane (no double record)");

	// 4. Undo restores the ORIGINAL value (the pair's before is the pre-first-turn state): the lane goes back and the
	// restored value is posted to the player.
	actionLogger.revert(BEFORE, /*updateVisually=*/false, /*doNavigation=*/false);
	check(deluge::players::shownValue(*ms) == oldValue, "pilot: undo restores the shown value");
	check(actionLogger.firstAction[BEFORE] == nullptr, "pilot: undo emptied the do-queue");

	// 5. No-op guard: re-applying the restored current value changes nothing, so no interior
	//    log fires and no new Action opens. (No deleteAllLogs here: freeing an Action's consequences
	//    pumps AudioEngine::routine, which this bare unit harness does not initialise; the redo-queue
	//    Action is simply left to leak at process exit.)
	{
		deluge::edits::SetParamValue edit{*deluge::edits::addressFor(*ms),
		                                  deluge::players::shownValue(*ms),
		                                  deluge::project::WhileRecording::Record,
		                                  0,
		                                  0,
		                                  deluge::edits::SetParamValue::Resolve::EXACT};
		deluge::edits::apply(ctx, edit);
	}
	check(actionLogger.firstAction[BEFORE] == nullptr, "pilot: value-unchanged apply opens no Action");
}

// The extended ctor (pos/length region args + the mayDelete funnel field): a scalar write with mayDelete=false
// compiles, applies, and mutates.
void testSetParamValueRegionAndFlag(deluge::edits::Context& ctx) {
	// UNPATCHED_TEMPO is the one param shouldRecordUnautomatedParamChange skips, so apply() opens no
	// Action here — deliberately: this case asserts only ctor + value plumbing, and opening an Action
	// would make getNewAction free a prior test's redo-queue Action, pumping AudioEngine::routine
	// (uninitialised in this bare harness — see testSetParamValuePilot).
	constexpr int32_t kParam = deluge::modulation::params::UNPATCHED_TEMPO;

	alignas(ModelStackWithAutoParam) char buf[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithAutoParam* ms = songStack(buf, ctx.song, kParam);

	int32_t target = deluge::players::shownValue(*ms) + 250;
	deluge::edits::SetParamValue edit{*deluge::edits::addressFor(*ms),
	                                  target,
	                                  deluge::project::WhileRecording::Record,
	                                  0,
	                                  0,
	                                  deluge::edits::SetParamValue::Resolve::EXACT,
	                                  false};
	check(deluge::edits::apply(ctx, edit) == Error::NONE, "region/flag: apply succeeds");
	check(deluge::players::shownValue(*ms) == target, "region/flag: value applied");
}

// DeleteParamAutomation funnels the AUTOMATION_DELETE sites. Seed automation, delete via the Edit,
// assert the lane cleared and an AUTOMATION_DELETE Action holds the (stolen-nodes) undo Consequence.
void testDeleteParamAutomation(deluge::edits::Context& ctx) {
	constexpr int32_t kParam = 5;
	// Leak-reset (crash-safe: no consequence freeing -> no headless audio pump).
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;

	alignas(ModelStackWithAutoParam) char buf[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithAutoParam* ms = songStack(buf, ctx.song, kParam);

	deluge::project::setNodeAtPos(deluge::project::LaneFrame{}, *ms->doc(), 0, 100, false);
	deluge::project::setNodeAtPos(deluge::project::LaneFrame{}, *ms->doc(), 32, -200, true);
	check(!ms->doc()->nodes().empty(), "delete: seeded automation");

	deluge::edits::DeleteParamAutomation edit{*deluge::edits::addressFor(*ms), ActionAddition::NOT_ALLOWED,
	                                          deluge::edits::SetParamValue::Resolve::EXACT};
	check(deluge::edits::apply(ctx, edit) == Error::NONE, "delete: apply succeeds");
	check(ms->doc()->nodes().empty(), "delete: automation cleared");

	Action* a = actionLogger.firstAction[BEFORE];
	check(a != nullptr && a->type == ActionType::AUTOMATION_DELETE, "delete: AUTOMATION_DELETE Action opened");
	check(a != nullptr && a->firstConsequence != nullptr, "delete: undo Consequence recorded (stolen nodes)");
}

// The param Edits by address open the undo steps the stack form opens: a turn of the song's filter one
// PARAM_UNAUTOMATED_VALUE_CHANGE Action, a clear of its automation one AUTOMATION_DELETE Action holding the cleared
// nodes.
void testParamEditsByAddressUndo(deluge::edits::Context& ctx) {
	namespace params = deluge::modulation::params;
	const deluge::project::ParamAddress address{
	    .owner = deluge::project::OwnerId::song(),
	    .space = deluge::project::ParamSpace::ENGINE,
	    .id = deluge::bridge::paramIdOf(params::Kind::UnpatchedGlobal, params::UNPATCHED_LPF_FREQ)};
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::SetParamValue turn{address, 0x12345678, deluge::project::WhileRecording::Record};
	check(deluge::edits::apply(ctx, turn) == Error::NONE, "by address: a turn applies");
	Action* a = actionLogger.firstAction[BEFORE];
	check(a != nullptr && a->type == ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE && a->nextAction == nullptr,
	      "by address: a turn is one param-change undo step");
	// The bare song's own params have no record yet: the engine's view of the lane (doc()) holds what it plays.
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* lane = deluge::test::param_stack_at(ctx.song, address, memory);
	check(lane != nullptr && deluge::players::shownValue(*lane) == 0x12345678, "by address: the param plays the turn");
	if (lane == nullptr) {
		return;
	}
	actionLogger.firstAction[BEFORE] = nullptr;
	deluge::project::setNodeAtPos(deluge::project::LaneFrame{}, *lane->doc(), 0, 100, false);
	deluge::project::setNodeAtPos(deluge::project::LaneFrame{}, *lane->doc(), 32, -200, true);
	deluge::edits::DeleteParamAutomation clear{address};
	check(deluge::edits::apply(ctx, clear) == Error::NONE && lane->doc()->nodes().empty(),
	      "by address: a clear empties the automation");
	a = actionLogger.firstAction[BEFORE];
	check(a != nullptr && a->type == ActionType::AUTOMATION_DELETE && a->firstConsequence != nullptr,
	      "by address: a clear is one undo step holding the nodes");
	actionLogger.firstAction[BEFORE] = nullptr;
}

// The undo record of a param holds its address, not a copy of the engine stack.
static_assert(sizeof(ConsequenceParamChange) < sizeof(Consequence) + sizeof(AutoParamState) + MODEL_STACK_MAX_SIZE);
// Nor does a cable topology edit's.
static_assert(sizeof(ConsequenceInstrumentDelta) < sizeof(Consequence) + sizeof(CableEdit) + MODEL_STACK_MAX_SIZE);

// The param Edits are built from an address alone.
static_assert(!std::is_constructible_v<deluge::edits::SetParamValue, std::optional<deluge::project::ParamAddress>,
                                       int32_t, int32_t, int32_t, ModelStackWithAutoParam*>);
static_assert(!std::is_constructible_v<deluge::edits::DeleteParamAutomation,
                                       std::optional<deluge::project::ParamAddress>, ModelStackWithAutoParam*>);

// Two stacks naming one lane are one lane to undo: the Action keeps one record for it.
void testParamUndoDedupByAddress(deluge::edits::Context& ctx) {
	namespace params = deluge::modulation::params;
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	Action* action = actionLogger.getNewAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE, ActionAddition::NOT_ALLOWED);
	check(action != nullptr, "dedup: an Action opens");
	if (action == nullptr) {
		return;
	}
	auto record = [&](int32_t id) {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* lane =
		    ctx.song.setupModelStackWithSongAsTimelineCounter(memory)->getUnpatchedAutoParamFromId(id);
		action->recordParamChangeIfNotAlreadySnapshotted(lane);
	};
	auto records = [&] {
		int32_t n = 0;
		for (Consequence* c = action->firstConsequence; c != nullptr; c = c->next) {
			n += c->type == Consequence::PARAM_CHANGE ? 1 : 0;
		}
		return n;
	};
	record(params::UNPATCHED_VOLUME);
	record(params::UNPATCHED_VOLUME);
	check(records() == 1, "dedup: one lane recorded twice is one record");
	record(params::UNPATCHED_PAN);
	check(records() == 2, "dedup: another lane is another record");
	actionLogger.firstAction[BEFORE] = nullptr;
}

// A setup write sets the value alone: no undo step, no automation.
void testSetupWrite(deluge::edits::Context& ctx) {
	namespace params = deluge::modulation::params;
	const deluge::project::ParamAddress address = deluge::bridge::addressOf(
	    deluge::project::OwnerId::song(), params::Kind::UnpatchedGlobal, params::UNPATCHED_VOLUME);
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::SetParamValue edit{address,
	                                  123456789,
	                                  deluge::project::WhileRecording::Record,
	                                  0,
	                                  0,
	                                  deluge::edits::SetParamValue::Resolve::EXACT,
	                                  true,
	                                  deluge::edits::SetParamValue::Write::SETUP};
	check(deluge::edits::apply(ctx, edit) == Error::NONE, "setup: applies");
	check(actionLogger.firstAction[BEFORE] == nullptr, "setup: no undo step");
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* lane = deluge::test::param_stack_exact(ctx.song, address, memory);
	check(lane != nullptr && deluge::players::shownValue(*lane) == 123456789, "setup: the value is written");
	check(lane != nullptr && lane->doc()->nodes().empty(), "setup: no automation");
}

// PasteParamAutomation funnels the automation-paste site. Seed a clipboard, paste via the Edit,
// assert nodes written and an AUTOMATION_PASTE Action opened.
void testPasteParamAutomation(deluge::edits::Context& ctx) {
	constexpr int32_t kParam = 8;
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;

	// The clip's param: paste reads the clip's loop length.
	alignas(ModelStackWithAutoParam) char buf[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithAutoParam* ms = clipStack(buf, ctx.song, kParam);

	// Clipboard: two nodes on their own timeline; the first MUST be at pos 0.
	deluge::project::ParamNode copiedNodes[2];
	copiedNodes[0].pos = 0;
	copiedNodes[0].value = 500000000;
	copiedNodes[0].interpolated = false;
	copiedNodes[1].pos = 64;
	copiedNodes[1].value = -500000000;
	copiedNodes[1].interpolated = true;
	CopiedParamAutomation copied;
	copied.width = 128;
	copied.nodes = copiedNodes;
	copied.numNodes = 2;

	deluge::edits::PasteParamAutomation edit{
	    *deluge::edits::addressFor(*ms), 0, 128, 1.0f, &copied, deluge::edits::SetParamValue::Resolve::EXACT};
	check(deluge::edits::apply(ctx, edit) == Error::NONE, "paste: apply succeeds");
	check(!ms->doc()->nodes().empty(), "paste: nodes written");

	Action* a = actionLogger.firstAction[BEFORE];
	check(a != nullptr && a->type == ActionType::AUTOMATION_PASTE, "paste: AUTOMATION_PASTE Action opened");
}

// Characterizes what the in-line poke does to the value shown AND the model store
// (project DocAutoParam) for a SCALAR edit and a REGION edit, driven through the real
// deluge::edits::apply. This PINS the {shown value, model base, model nodes} transition
// ParamSnapshot::applyPatch must reproduce, on the harness audio clip's own param (a real Clip: homogenizeRegion
// casts the timeline counter to read getCurrentlyRecordingLinearly()).
void testInlinePokeCharacterization(deluge::edits::Context& ctx) {
	// Leak-reset (crash-safe: no consequence freeing -> no headless audio pump).
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;

	constexpr int32_t kParam = 3;
	alignas(ModelStackWithAutoParam) char buf[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithAutoParam* ms = clipStack(buf, ctx.song, kParam);

	// (a) SCALAR edit (length 0): the clip's lane is not in the project tree yet, so the write takes the engine's own
	//     setter (automation::set_value_possibly_for_region -> setCurrentValueInResponseToUserInput); doc() then
	//     relocates it.
	{
		deluge::edits::SetParamValue edit{*deluge::edits::addressFor(*ms),
		                                  0x40000000,
		                                  deluge::project::WhileRecording::Record,
		                                  0,
		                                  0,
		                                  deluge::edits::SetParamValue::Resolve::EXACT};
		check(deluge::edits::apply(ctx, edit) == Error::NONE, "characterize/scalar: apply succeeds");
	}
	check(deluge::players::shownValue(*ms) == 0x40000000, "characterize/scalar: shows the value");
	// FINDING: the in-line SCALAR poke keeps the model store's base in sync (also asserted by the
	// SetParamValue edit's step 1). So applyPatch's scalar path is a plain base write; no nodes are created
	// for an unautomated param.
	check(base_value(0, *ms->doc()) == 0x40000000, "characterize/scalar: model current_value synced");
	check(ms->doc()->nodes().empty(), "characterize/scalar: unautomated -> no nodes created");

	// (b) REGION edit (nonzero length + timeline counter): automation::set_value_possibly_for_region ->
	//     setValueForRegion, whose node/base mutation is a proven-equivalent DOM kernel
	//     deluge::project::setValueForRegion (see the exhaustive engine==DOM matrix in param_projection.cpp). The
	//     region dispatch needs timelineCounterIsSet(); getLoopLength() is the clip's. The lane is in the tree now, so
	//     the write is model-first, and must land the same nodes.

	{
		deluge::edits::SetParamValue edit{*deluge::edits::addressFor(*ms),
		                                  0x20000000,
		                                  deluge::project::WhileRecording::Record,
		                                  0,
		                                  96,
		                                  deluge::edits::SetParamValue::Resolve::EXACT};
		check(deluge::edits::apply(ctx, edit) == Error::NONE, "characterize/region: apply succeeds");
	}
	deluge::project::DocAutoParam* doc = ms->doc();
	// The lane is automated now: the clip value under the curve stays (#5425's setValueForRegion), and a lane no player
	// plays shows it, unpositioned
	check(deluge::players::shownValue(*ms) == 0x40000000, "characterize/region: an unplayed lane shows its clip value");
	check(base_value(0, *doc) == 0x40000000, "characterize/region: the clip value kept under the curve");
	// Region write homogenizes [0,96) to a flat segment. PIN the exact node vector the event-patch must reproduce
	// (values below filled from the actual run — this spec locks the true current transition).
	check(doc->nodes().size() == 2, "characterize/region: node count");
	check(doc->nodes()[0].pos == 0 && deluge::test::value_of_node(*doc, 0) == 0x20000000,
	      "characterize/region: node0 = (0, value)");
	// node1 restores the value just PAST the region — the flat base the param carried before this edit,
	// i.e. the 0x40000000 the scalar edit above left on the same param — so [96,128) plays unchanged.
	check(doc->nodes()[1].pos == 96 && deluge::test::value_of_node(*doc, 1) == 0x40000000,
	      "characterize/region: node1 = (96, pre-region value)");
}

// ParamSnapshot::applyPatch (the model-first event-patch) must land the model store in the SAME
// state the in-line poke does. `clipTC` is a real Clip with an id and a loop length, so the edit's
// ParamAddress resolves (song set) and doc() relocates the touched store into the model tree — the realistic
// on-device situation.
void testParamSnapshotEquivalence(deluge::edits::Context& ctx, ::Song* engineSong, TimelineCounter* clipTC) {
	// Leak-reset (crash-safe: no consequence freeing -> no headless audio pump).
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;

	constexpr int32_t kParam = 4;
	alignas(ModelStackWithAutoParam) char buf[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithAutoParam* ms = clipStack(buf, *engineSong, kParam);

	// The edit's durable address, and the store it resolves to. First doc() touch relocates pm's store into the
	// model's clip_params tree (the lazy relocation) so resolveParam and doc() return the same DocAutoParam.
	std::optional<deluge::project::ParamAddress> addrOpt = deluge::edits::addressFor(*ms);
	check(addrOpt.has_value(), "equivalence: audio-clip edit has a resolvable ParamAddress");
	deluge::project::ParamAddress addr = *addrOpt;
	deluge::project::DocAutoParam* store = ms->doc();
	check(store != nullptr && ctx.model.resolveParam(addr) == store,
	      "equivalence: address resolves to the same store doc() uses");

	// SCALAR via applyPatch (region absent): reproduces the in-line poke's scalar transition.
	deluge::snapshot::ParamSnapshot::applyPatch(ctx.model, addr, 0x40000000, 0, 0, std::nullopt);
	check(base_value(0, *store) == 0x40000000, "applyPatch scalar: model current_value == pinned");
	check(store->nodes().empty(), "applyPatch scalar: no nodes created");

	// REGION via applyPatch: context mirrors the in-line region edit (effLen 128, no interpolation, clock inactive).
	// Asserts the SAME {nodes, base} as the in-line region poke.
	deluge::snapshot::RegionContext rc{/*effectiveLength*/ 128,
	                                   /*interpolation*/ deluge::project::Interpolation::step(),
	                                   /*recordingLinearly*/ false,
	                                   /*clockActive*/ false,
	                                   /*livePos*/ 0,
	                                   /*currentlyPlayingReversed*/ false};
	std::optional<deluge::project::RegionWriteResult> regionResult =
	    deluge::snapshot::ParamSnapshot::applyPatch(ctx.model, addr, 0x20000000, 0, 96, rc);
	check(regionResult.has_value() && regionResult->automationChanged
	          && regionResult->currentValueEffect == deluge::project::RegionCurrentValueEffect::Set,
	      "applyPatch region: automationChanged==true, effect Set (normal homogenize, clock inactive)");
	check(store->nodes().size() == 2, "applyPatch region: node count == pinned");
	check(store->nodes()[0].pos == 0 && deluge::test::value_of_node(*store, 0) == 0x20000000,
	      "applyPatch region: node0 == pinned");
	check(store->nodes()[1].pos == 96 && deluge::test::value_of_node(*store, 1) == 0x40000000,
	      "applyPatch region: node1 == pinned");
	check(base_value(0, *store) == 0x40000000, "applyPatch region: the clip value kept under the curve");
}

// SetParamValue::apply writes the STOPPED-TRANSPORT region store model-first: it
// opens the same Action + snapshots the pre-state, calls ParamSnapshot::applyPatch (nodes + base via the DOM
// kernel), then projectRegionFromStore to tell what plays. Asserts the homogenized node vector + the shown
// value, and that undo (the snapshot taken before applyPatch) restores the pre-mutation state.
void testRegionFlipViaApply(deluge::edits::Context& ctx, ::Song* engineSong, TimelineCounter* clipTC) {
	// Leak-reset (crash-safe): orphan any prior actions rather than freeing them here.
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;

	constexpr int32_t kParam = 7;
	alignas(ModelStackWithAutoParam) char buf[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithAutoParam* ms = clipStack(buf, *engineSong, kParam);

	std::optional<deluge::project::ParamAddress> addrOpt = deluge::edits::addressFor(*ms);
	check(addrOpt.has_value(), "region-flip: resolvable address");
	deluge::project::ParamAddress addr = *addrOpt;
	deluge::project::DocAutoParam* store = ms->doc(); // relocate the lane into the model tree
	check(store != nullptr && ctx.model.resolveParam(addr) == store, "region-flip: store resolves (model-first path)");

	// Seed a scalar baseline in the store so the region's far-edge
	// node value and the undo target are predictable.
	store->write_nodes().erase(store->write_nodes().begin(), store->write_nodes().end());
	ms->autoParam->setBase(*store, ms->paramCollection->baselineOf(ms->paramId), 0x40000000);

	{
		deluge::edits::SetParamValue edit{addr, 0x20000000, deluge::project::WhileRecording::Record,
		                                  0,    96,         deluge::edits::SetParamValue::Resolve::EXACT};
		check(deluge::edits::apply(ctx, edit) == Error::NONE, "region-flip: apply succeeds");
	}
	// Model-first: applyPatch homogenized [0,96); projectRegionFromStore told what plays (clock inactive).
	check(store->nodes().size() == 2, "region-flip: node count (homogenized)");
	check(store->nodes()[0].pos == 0 && deluge::test::value_of_node(*store, 0) == 0x20000000,
	      "region-flip: node0 == value");
	check(store->nodes()[1].pos == 96 && deluge::test::value_of_node(*store, 1) == 0x40000000,
	      "region-flip: node1 == pre-region value");
	check(base_value(0, *store) == 0x40000000, "region-flip: the clip value kept under the curve");
	check(deluge::players::shownValue(*ms) == 0x40000000, "region-flip: an unplayed lane shows its clip value");

	// Undo restores the pre-mutation state (the snapshot was captured before applyPatch): nodes cleared.
	actionLogger.revert(BEFORE, /*updateVisually=*/false, /*doNavigation=*/false);
	check(store->nodes().empty(), "region-flip: undo cleared the nodes");
	check(deluge::players::shownValue(*ms) == 0x40000000, "region-flip: undo restores the shown value");
}

// SetParamValue::apply writes the SCALAR store model-first: on a resolvable lane it calls
// ParamSnapshot::applyPatch (the sole scalar-store writer) then projectScalarFromStore to tell what plays.
// Asserts both the model store and the shown value track the edit, and undo (the
// pre-log path) restores the shown value.
void testScalarFlipViaApply(deluge::edits::Context& ctx, ::Song* engineSong, TimelineCounter* clipTC) {
	// Leak-reset (crash-safe): orphan any prior actions rather than freeing them here.
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;

	constexpr int32_t kParam = 6;
	alignas(ModelStackWithAutoParam) char buf[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithAutoParam* ms = clipStack(buf, *engineSong, kParam);

	std::optional<deluge::project::ParamAddress> addrOpt = deluge::edits::addressFor(*ms);
	check(addrOpt.has_value(), "scalar-flip: resolvable address");
	deluge::project::ParamAddress addr = *addrOpt;
	deluge::project::DocAutoParam* store = ms->doc(); // relocate the lane into the model tree
	check(store != nullptr && ctx.model.resolveParam(addr) == store, "scalar-flip: store resolves (model-first path)");

	int32_t oldValue = deluge::players::shownValue(*ms);
	int32_t newValue = oldValue + 12345;

	{
		deluge::edits::SetParamValue edit{addr, newValue, deluge::project::WhileRecording::Record,
		                                  0,    0,        deluge::edits::SetParamValue::Resolve::EXACT};
		check(deluge::edits::apply(ctx, edit) == Error::NONE, "scalar-flip: apply succeeds");
	}
	// Model-first: applyPatch wrote the store; the value shown is the model's.
	check(base_value(0, *store) == newValue,
	      "scalar-flip: model store current_value updated (applyPatch is the writer)");
	check(deluge::players::shownValue(*ms) == newValue, "scalar-flip: shows the value");
	check(store->nodes().empty(), "scalar-flip: unautomated scalar -> no nodes");

	// Undo path: the Edit's pre-log recorded the before-state, so revert restores the shown value.
	actionLogger.revert(BEFORE, /*updateVisually=*/false, /*doNavigation=*/false);
	check(deluge::players::shownValue(*ms) == oldValue, "scalar-flip: undo restores the shown value");
}

} // namespace

// Song construction; the Context members are stored, and the SetParamValue apply dereferences currentSong via the
// engine mutation path (ActionLogger snapshots off currentSong->live.clips).

// A synth added to the song is bound to its slot; a setting Edit names the slot. A mapped path's Edit changes the sound
// and its slot together; a path the schema does not hold, a structured one and a value out of range are refused and
// leave the slot.
void testSetEngineSetting(deluge::edits::Context& ctx) {
	using deluge::serialization::Value;
	ParamManagerForTimeline paramManager;
	Instrument* synth = StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager);
	check(synth != nullptr, "setting: a new synth");
	if (synth == nullptr) {
		return;
	}
	ctx.song.addOutput(synth);
	Sound& sound = *static_cast<SoundInstrument*>(synth);
	const std::optional<deluge::project::SlotAddress> slot = deluge::bridge::slotAddressOf(sound);
	check(slot.has_value(), "setting: the added synth has a slot address");
	if (!slot) {
		return;
	}
	check(deluge::bridge::soundAt(ctx.song, *slot) == &sound, "setting: the slot address names the synth");

	deluge::edits::SetEngineSetting edit{*slot, "voicePriority", Value::make_integer(2)};
	check(deluge::edits::apply(ctx, edit) == Error::NONE, "setting: a mapped path is applied");
	check(sound.config().voicing.priority == VoicePriority::High, "setting: the sound takes the value");
	const Value slotNow = *deluge::harness::encodedSlot(ctx.song, *slot);
	const std::string* held = deluge::serialization::text_of(slotNow.find("voicePriority"));
	check(held != nullptr && *held == "2", "setting: the slot holds the value");

	// A value main added (project/main_keys.h) is the user's to change: setting the mode, even to the subtractive it
	// was read as, forgets main's "va" for good
	auto kept = Value::make_map();
	kept.set("main", Value::make_text("va"));
	kept.set("as", Value::make_text("subtractive"));
	sound.writeRecord().routing().extras.keep("mode", std::move(kept));
	deluge::edits::SetEngineSetting mode{*slot, "mode", Value::make_text("subtractive")};
	check(deluge::edits::apply(ctx, mode) == Error::NONE, "setting: the mode is set");
	check(!sound.writeRecord().routing().extras.holds("mode"), "setting: setting the mode forgets main's kept mode");

	const Value before = (*deluge::harness::encodedSlot(ctx.song, *slot));
	deluge::edits::SetEngineSetting unknown{*slot, "noSuchSetting", Value::make_integer(3)};
	check(deluge::edits::apply(ctx, unknown) != Error::NONE, "setting: a path the schema does not hold is refused");
	deluge::edits::SetEngineSetting structured{*slot, "osc1/fileName", Value::make_text("SAMPLES/A.WAV")};
	check(deluge::edits::apply(ctx, structured) != Error::NONE, "setting: a structured path is refused");
	deluge::edits::SetEngineSetting outOfRange{*slot, "voicePriority", Value::make_integer(9)};
	check(deluge::edits::apply(ctx, outOfRange) != Error::NONE, "setting: a value out of range is refused");
	check(deluge::serialization::first_difference((*deluge::harness::encodedSlot(ctx.song, *slot)), before).empty(),
	      "setting: a refused Edit leaves the slot");
	check(sound.config().voicing.priority == VoicePriority::High, "setting: a refused Edit leaves the sound");

	// An LFO's sync level is the level itself, whatever the song's tick magnitude: every level the sync menu offers
	// is taken and lands as chosen.
	const deluge::project::SongSettings oldSettings = ctx.song.settings();
	const auto set_magnitude = [&ctx](int32_t magnitude) {
		deluge::project::SongSettings settings = ctx.song.settings();
		settings.clock_scale = magnitude;
		settings.sync_scaling.offset_from_bpm = 0;
		ctx.song.writeSettings(settings);
	};
	for (int32_t magnitude = 0; magnitude <= 3; magnitude++) {
		set_magnitude(magnitude);
		for (int32_t level = 0; level <= 9; level++) {
			deluge::edits::SetEngineSetting sync{*slot, "lfo1/syncLevel", Value::make_integer(level)};
			const bool taken = deluge::edits::apply(ctx, sync) == Error::NONE;
			const bool landed = static_cast<int32_t>(sound.config().lfos[0].sync_level) == level;
			if (!taken || !landed) {
				std::fprintf(io.err, "setting: lfo1/syncLevel=%d at magnitude %d %s\n", level, magnitude,
				             taken ? "landed elsewhere" : "refused");
				check(false, "setting: every LFO sync level is taken as chosen");
			}
		}
	}
	// A slot written in part keeps the magnitude the whole of it was written at: its effects' sync levels, which only
	// a whole write re-encodes, are relative to it too.
	const int32_t stamped = ctx.model.resolveSlot(*slot)->tick_magnitude;
	set_magnitude(stamped + 1);
	deluge::edits::SetEngineSetting partial{*slot, "voicePriority", Value::make_integer(1)};
	check(deluge::edits::apply(ctx, partial) == Error::NONE && ctx.model.resolveSlot(*slot)->tick_magnitude == stamped
	          && deluge::harness::soundIncoherence(sound, ctx.song).empty(),
	      "setting: a slot written in part keeps its magnitude");
	ctx.song.writeSettings(oldSettings);

	// A live-input oscillator interpolates too: the interpolation menu offers it there.
	deluge::edits::SetEngineSetting input{*slot, "osc1/type", Value::make_text("inStereo")};
	check(deluge::edits::apply(ctx, input) == Error::NONE, "setting: an oscillator becomes live input");
	deluge::edits::SetEngineSetting linear{*slot, "osc1/linearInterpolation", Value::make_integer(1)};
	check(deluge::edits::apply(ctx, linear) == Error::NONE
	          && sound.config().sources[0].interpolation_mode == InterpolationMode::Linear,
	      "setting: a live-input oscillator takes linear interpolation");
}

// A source's ranges change in place through an Edit; a list that would assign a file or reshape the list is refused
// and changes nothing.
void testSetSourceRanges(deluge::edits::Context& ctx) {
	using deluge::serialization::Value;
	ParamManagerForTimeline paramManager;
	Instrument* synth = StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager);
	check(synth != nullptr, "ranges: a new synth");
	if (synth == nullptr) {
		return;
	}
	ctx.song.addOutput(synth);
	Sound& sound = *static_cast<SoundInstrument*>(synth);
	const auto slot = deluge::bridge::slotAddressOf(sound);
	check(slot.has_value(), "ranges: the synth has a slot");
	if (!slot) {
		return;
	}
	deluge::edits::SetEngineSetting sample{*slot, "osc1/type", Value::make_text("sample")};
	check(deluge::edits::apply(ctx, sample) == Error::NONE, "ranges: osc1 plays samples");
	sound.getOrCreateFirstRange(0);
	std::vector<deluge::synth::SourceRange> ranges = deluge::bridge::rangesOf(sound.sourceResources[0]);
	check(ranges.size() == 1, "ranges: one range");
	if (ranges.size() != 1) {
		return;
	}

	ranges[0].zone.start = 100;
	ranges[0].zone.end = 900;
	ranges[0].tuning.transpose = 5;
	deluge::edits::SetSourceRanges zone{*slot, 0, ranges};
	check(deluge::edits::apply(ctx, zone) == Error::NONE, "ranges: an in-place zone is applied");
	auto* holder = &static_cast<MultisampleRange*>(sound.sourceResources[0].ranges.getElement(0))->sampleHolder;
	check(holder->startPos == 100 && holder->endPos == 900 && holder->transpose == 5, "ranges: the runtime takes it");
	check(deluge::harness::soundIncoherence(sound, ctx.song).empty(), "ranges: the sound stays coherent");

	// A gesture that changed the runtime itself records the result: the Edit carries the runtime's own list.
	holder->endPos = 800;
	deluge::edits::SetSourceRanges record{*slot, 0, deluge::bridge::rangesOf(sound.sourceResources[0])};
	check(deluge::edits::apply(ctx, record) == Error::NONE, "ranges: the runtime's own list is taken");
	check(deluge::harness::soundIncoherence(sound, ctx.song).empty(), "ranges: recording a gesture's result reseeds");
	ranges = deluge::bridge::rangesOf(sound.sourceResources[0]);

	const Value before = (*deluge::harness::encodedSlot(ctx.song, *slot));
	auto withFile = ranges;
	withFile[0].file_path = "SAMPLES/OTHER.WAV";
	deluge::edits::SetSourceRanges file{*slot, 0, withFile};
	check(deluge::edits::apply(ctx, file) != Error::NONE, "ranges: assigning a file is refused");
	check(deluge::harness::soundIncoherence(sound, ctx.song).empty(), "ranges: a refused list leaves it coherent");

	check(static_cast<MultisampleRange*>(sound.sourceResources[0].ranges.getElement(0))->sampleHolder.filePath
	          != "SAMPLES/OTHER.WAV",
	      "ranges: a refused list leaves the runtime's file");
	auto longer = ranges;
	longer.insert(longer.begin(),
	              {deluge::synth::SourceRange{.top_note = 30}, deluge::synth::SourceRange{.top_note = 40}});
	deluge::edits::SetSourceRanges reshape{*slot, 0, longer};
	check(deluge::edits::apply(ctx, reshape) != Error::NONE, "ranges: two ranges more at once is refused");
	// A range added above the open top note, but below it in pitch: out of order, refused before the runtime takes it
	auto unordered = ranges;
	unordered.push_back(
	    deluge::synth::SourceRange{.top_note = 40, .zone = {.end = deluge::instruments::classic::kUnsetEndPos}});
	const auto heldBefore = std::ssize(sound.sourceResources[0].ranges);
	deluge::edits::SetSourceRanges insertOutOfOrder{*slot, 0, unordered};
	check(deluge::edits::apply(ctx, insertOutOfOrder) != Error::NONE
	          && std::ssize(sound.sourceResources[0].ranges) == heldBefore,
	      "ranges: an insert out of order is refused before the runtime takes a range");
	check(deluge::serialization::first_difference((*deluge::harness::encodedSlot(ctx.song, *slot)), before).empty(),
	      "ranges: a refusal leaves the slot");

	// A malformed legacy file can leave two ranges on one top note: a change to one of them still takes, judged only
	// where it changes.
	for (int32_t i : {0, 1}) {
		MultiRange* range = sound.sourceResources[0].ranges.insertMultiRange(i);
		check(range != nullptr, "ranges: a range inserted");
		if (range == nullptr) {
			return;
		}
		range->topNote = 60;
	}
	deluge::edits::recordRanges(sound, 0);
	ranges = deluge::bridge::rangesOf(sound.sourceResources[0]);
	ranges[2].zone.end = 700;
	deluge::edits::SetSourceRanges legacy{*slot, 0, ranges};
	check(deluge::edits::apply(ctx, legacy) == Error::NONE, "ranges: a change beside a duplicate top note is taken");
	ranges[0].top_note = 70;
	deluge::edits::SetSourceRanges outOfOrder{*slot, 0, ranges};
	check(deluge::edits::apply(ctx, outOfOrder) != Error::NONE, "ranges: a changed top note out of order is refused");

	// A source that plays no samples still holds its sample ranges, which a change of their zone reaches.
	deluge::edits::SetEngineSetting saw{*slot, "osc1/type", Value::make_text("saw")};
	check(deluge::edits::apply(ctx, saw) == Error::NONE, "ranges: osc1 becomes a saw");
	ranges = deluge::bridge::rangesOf(sound.sourceResources[0]);
	ranges[2].zone.start = 123;
	deluge::edits::SetSourceRanges hidden{*slot, 0, ranges};
	check(deluge::edits::apply(ctx, hidden) == Error::NONE
	          && static_cast<MultisampleRange*>(sound.sourceResources[0].ranges.getElement(2))->sampleHolder.startPos
	                 == 123,
	      "ranges: a saw's sample range takes a zone change");
	check(deluge::harness::soundIncoherence(sound, ctx.song).empty(), "ranges: the saw stays coherent");
}

// A kit row whose read fails after its adoption gives its record back, and a kit destroyed while its rows still hold
// records (a kit read into a song and then abandoned) takes them with it: each row's sound takes its state back first,
// so nothing reads a record that has gone.
void testRecordsOfAbandonedKitRows(deluge::edits::Context& ctx) {
	// Two sample ranges on one top note: a file's read refuses the sound.
	const std::string text = R"({"kit": {"soundSources": [{"sound": {"id": 991, "osc1": {"type": "sample",
		"sampleRanges": [{"sampleRange": {"rangeTopNote": 60, "fileName": "A.WAV"}},
		                 {"sampleRange": {"rangeTopNote": 60, "fileName": "B.WAV"}},
		                 {"sampleRange": {"fileName": "C.WAV"}}]}}}]}})";
	char const* firstTag = nullptr;
	char const* altTag = nullptr;
	StorageManager::instrumentDocumentTags(OutputType::KIT, &firstTag, &altTag);
	deluge::storage::TreeDocument document;
	Error e =
	    document.open(std::span{reinterpret_cast<const uint8_t*>(text.data()), text.size()}, true, firstTag, altTag);
	check(e == Error::NONE, "abandoned rows: the kit document opens");
	Instrument* failed = nullptr;
	std::string name = "ROWS";
	std::string dir = "KITS";
	if (e == Error::NONE) {
		e = StorageManager::parseInstrumentDocument(document, &ctx.song, nullptr, OutputType::KIT, false, &failed,
		                                            &name, &dir);
	}
	check(e != Error::NONE && failed == nullptr, "abandoned rows: a kit row that cannot be read fails its kit's read");
	check(ctx.song.project.drum_structure.find(991) == nullptr, "abandoned rows: the failed row's record is gone");

	ParamManagerForTimeline abandonedParams;
	Instrument* abandoned = StorageManager::createNewInstrument(OutputType::KIT, &abandonedParams);
	auto* row = static_cast<SoundDrum*>(StorageManager::createNewDrum(DrumType::SOUND));
	static_cast<Kit*>(abandoned)->addDrum(row, &ctx.song); // adopted as a row read into the song is
	check(row->doc() != nullptr
	          && row->doc()->instrument->state.as<deluge::instruments::classic::DelugeSynth>() == &row->state(),
	      "abandoned rows: the row plays its record's state");
	const uint32_t rowId = *row->id();
	void* abandonedMemory = dynamic_cast<void*>(abandoned);
	abandoned->~Instrument();
	delugeDealloc(abandonedMemory);
	check(ctx.song.project.drum_structure.find(rowId) == nullptr, "abandoned rows: the kit takes its rows' records");
}

// A sound hands its state over rather than copying it: adoption moves the sound's own state into its record (no second
// copy stays behind), and a record that goes moves it back (no allocation as the record goes). The ranges' buffer is
// the witness: a move keeps it, a copy makes another.
void testStateHandedOver(deluge::edits::Context& ctx) {
	ParamManagerForTimeline params;
	Instrument* synth = StorageManager::createNewInstrument(OutputType::SYNTH, &params);
	Sound& sound = *static_cast<SoundInstrument*>(synth);
	(void)sound.getOrCreateFirstRange(0); // a range the runtime holds and the record has recorded
	deluge::instruments::classic::sound_effects(sound.writeRecord().state()).compressor.threshold =
	    deluge::dsp::Q<31>::from_raw(12345); // the sound's effects come with it
	// A square oscillator keeps its range for a switch back: the recall holds it
	const deluge::synth::SourceRange* buffer = sound.state().recall.slots[0].ranges.data();
	ctx.song.addOutput(synth);
	const deluge::instruments::classic::SoundState* record =
	    synth->doc()->instrument->state.as<deluge::instruments::classic::DelugeSynth>();
	check(record == &sound.state() && record->recall.slots[0].ranges.data() == buffer,
	      "handover: adoption moves the sound's own state into its record");
	check(deluge::instruments::classic::sound_effects(*record).compressor.threshold
	          == deluge::dsp::Q<31>::from_raw(12345),
	      "handover: the record holds the sound's effects");
	const deluge::synth::SourceRange* held = record->recall.slots[0].ranges.data();
	ctx.song.deleteOutputThatIsInMainList(synth, false); // a bare synth: nothing auditions it
	check(&sound.state() != record && sound.state().recall.slots[0].ranges.data() == held,
	      "handover: a record that goes moves the state back");
}

// A record a history holds stays whole as its track goes: the sound's state comes back from a copy, not the held one.
void testHeldStateStaysWhole(deluge::edits::Context& ctx) {
	ParamManagerForTimeline params;
	Instrument* synth = StorageManager::createNewInstrument(OutputType::SYNTH, &params);
	Sound& sound = *static_cast<SoundInstrument*>(synth);
	deluge::instruments::classic::sound_effects(sound.writeRecord().state()).compressor.threshold =
	    deluge::dsp::Q<31>::from_raw(23456);
	ctx.song.addOutput(synth);
	const deluge::project::Shared<deluge::project::DocOutput> held =
	    ctx.song.project.output_structure.version(*synth->id()); // what an undo step holds
	ctx.song.deleteOutputThatIsInMainList(synth, false);
	const deluge::instruments::classic::SoundState* kept =
	    held && held->instrument ? held->instrument->state.as<deluge::instruments::classic::DelugeSynth>() : nullptr;
	check(kept != nullptr
	          && deluge::instruments::classic::sound_effects(*kept).compressor.threshold
	                 == deluge::dsp::Q<31>::from_raw(23456),
	      "handover: a held record keeps its state as its track goes");
	check(deluge::instruments::classic::sound_effects(sound.state()).compressor.threshold
	          == deluge::dsp::Q<31>::from_raw(23456),
	      "handover: the sound gets its state back from a held record");
}

// A sound plays the state its record holds: a write to one is a write to the other. A record that goes while its sound
// lives on (a deleted track or kit row, which the render frees later) hands the sound its state back first; a kit's
// records go with it, its rows' included.
void testRecordOwnsState(deluge::edits::Context& ctx) {
	ParamManagerForTimeline synthParams;
	Instrument* synth = StorageManager::createNewInstrument(OutputType::SYNTH, &synthParams);
	ctx.song.addOutput(synth);
	Sound& sound = *static_cast<SoundInstrument*>(synth);
	deluge::project::InstrumentSlot& slot = *synth->writeDoc()->instrument.write();
	check(slot.state.as<deluge::instruments::classic::DelugeSynth>() == &sound.state(),
	      "ownership: a synth plays its record's state");
	deluge::edits::SetEngineSetting toFive{*deluge::bridge::slotAddressOf(sound), "transpose",
	                                       serialization::Value::make_integer(5)};
	check(deluge::edits::apply(ctx, toFive) == Error::NONE, "ownership: a setting Edit reaches the synth");
	const deluge::instruments::classic::SoundState* record = slot.state.as<deluge::instruments::classic::DelugeSynth>();
	// Deleted as a track is: its record goes now, the sound when the render lets go of it.
	ctx.song.deleteOutputThatIsInMainList(synth, false); // a bare synth: nothing auditions it
	check(&sound.state() != record && deluge::instruments::classic::voicing(sound.state()).master.transpose == 5,
	      "ownership: a synth whose record goes keeps its state");
	check(deluge::edits::setUnslottedSetting(sound, "transpose", serialization::Value::make_integer(6), ctx.song)
	              == Error::NONE
	          && deluge::instruments::classic::voicing(sound.state()).master.transpose == 6
	          && sound.getTranspose() == 6,
	      "ownership: and a setting still writes it");

	ParamManagerForTimeline kitParams;
	Instrument* kitOutput = StorageManager::createNewInstrument(OutputType::KIT, &kitParams);
	ctx.song.addOutput(kitOutput);
	auto& kit = *static_cast<Kit*>(kitOutput);
	auto* kept = static_cast<SoundDrum*>(StorageManager::createNewDrum(DrumType::SOUND));
	auto* removed = static_cast<SoundDrum*>(StorageManager::createNewDrum(DrumType::SOUND));
	kit.addDrum(kept);
	kit.addDrum(removed);
	check(removed->doc() != nullptr
	          && removed->doc()->instrument->state.as<deluge::instruments::classic::DelugeSynth>() == &removed->state(),
	      "ownership: a kit row plays its record's state");
	deluge::edits::SetEngineSetting rowTranspose{*deluge::bridge::slotAddressOf(*removed), "transpose",
	                                             serialization::Value::make_integer(-3)};
	check(deluge::edits::apply(ctx, rowTranspose) == Error::NONE, "ownership: a setting Edit reaches the kit row");
	kit.removeDrum(removed);
	check(deluge::instruments::classic::voicing(removed->state()).master.transpose == -3,
	      "ownership: a removed kit row keeps its state");
	AudioEngine::retire(removed);
	const uint32_t keptId = kept->id().value_or(0);
	ctx.song.deleteOutputThatIsInMainList(&kit, false);
	check(ctx.model.drum_structure.find(keptId) == nullptr, "ownership: a kit's rows' records go with the kit's");
	check(deluge::instruments::classic::voicing(kept->state()).master.transpose == 0,
	      "ownership: and its rows keep their state");
}

// A new drum's id is one no drum record of the song holds: a drum whose id the counter has not passed (a hibernating
// kit's, one bound outside the load) keeps its record to itself.
void testDrumIdsAreUnique(deluge::edits::Context& ctx) {
	const uint32_t next = ctx.song.generateNewDrumId();
	(void)ctx.model.drum_structure.write(next + 1);
	const uint32_t minted = ctx.song.generateNewDrumId();
	check(minted != next + 1, "drum ids: a new id is not one a record already holds");
	check(ctx.model.drum_structure.find(minted) == nullptr, "drum ids: the new id has no record yet");
	ctx.model.drum_structure.remove(next + 1);

	const uint32_t nextOutput = ctx.song.generateNewOutputId();
	(void)ctx.model.output_structure.write(nextOutput + 1);
	const uint32_t mintedOutput = ctx.song.generateNewOutputId();
	check(mintedOutput != nextOutput + 1, "output ids: a new id is not one a record already holds");
	ctx.model.output_structure.remove(nextOutput + 1);
}

// Removing a drum or an output from a song drops its record only when the record is its own: an object of another
// song (the outgoing one, torn down after a swap) that shares an id leaves this song's record alone.
void testRemovalDropsOnlyOwnRecords(deluge::edits::Context& ctx) {
	const uint32_t id = ctx.song.generateNewDrumId();
	(void)ctx.model.drum_structure.write(id);
	const auto ours = ctx.model.drum_structure.version(id);
	deluge::project::Song theirs; // another song's model, holding a record under the same id
	(void)theirs.drum_structure.write(id);
	Drum* stranger = StorageManager::createNewDrum(DrumType::SOUND);
	stranger->setId(id);
	stranger->bindModel(theirs);
	ctx.song.removeDocDrum(stranger);
	check(ctx.model.drum_structure.version(id) == ours, "removal: another song's drum leaves this song's record");
	stranger->unbindModel();
	ctx.model.drum_structure.remove(id);
	AudioEngine::retire(static_cast<SoundDrum*>(stranger));

	// A drum adopted into a running song with an id another drum's record already holds (a preset that carries ids)
	// gets an id of its own, so the two never share a record.
	Drum* first = StorageManager::createNewDrum(DrumType::SOUND);
	Drum* second = StorageManager::createNewDrum(DrumType::SOUND);
	const uint32_t shared = ctx.song.generateNewDrumId();
	first->setId(shared);
	second->setId(shared);
	ctx.song.adoptDrum(first);
	ctx.song.adoptDrum(second);
	check(second->doc() != first->doc(), "adoption: a taken id is not shared");
	check(second->id() != first->id(), "adoption: the second drum gets an id of its own");

	ParamManagerForTimeline paramManager;
	Instrument* synth = StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager);
	const uint32_t outputId = ctx.song.generateNewOutputId();
	(void)ctx.model.output_structure.write(outputId);
	const auto ourOutput = ctx.model.output_structure.version(outputId);
	deluge::project::Song theirModel;
	(void)theirModel.output_structure.write(outputId);
	synth->setId(outputId);
	synth->bindModel(theirModel);
	ctx.song.removeDocOutput(synth);
	check(ctx.model.output_structure.version(outputId) == ourOutput,
	      "removal: another song's output leaves this song's record");
	synth->unbindModel();
	ctx.model.output_structure.remove(outputId);
}

// A blank DX7 synth, as a new clip's synth is set up, is a DX7-mode sound on the init voice: in its state, its runtime
// and its record once added.
void testBlankDxSynth(deluge::edits::Context& ctx) {
	ParamManagerForTimeline paramManager;
	Instrument* synth = StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager);
	check(synth != nullptr, "blank dx: a new synth");
	if (synth == nullptr) {
		return;
	}
	Sound& sound = *static_cast<SoundInstrument*>(synth);
	static_cast<SoundInstrument*>(synth)->setupAsBlankSynth(&paramManager, true);
	const deluge::instruments::classic::SoundState& state = sound.state();
	const deluge::instruments::classic::DxPatchState* patch = deluge::instruments::classic::dx7_patch(state);
	check(deluge::instruments::classic::synth_mode(state) == SynthMode::Dx7 && patch != nullptr
	          && patch->params == deluge::instruments::classic::kDx7InitVoice,
	      "blank dx: its state is a DX7-mode sound on the init voice");
	check(sound.getSynthMode() == SynthMode::Dx7 && sound.dx7Patch.get() != nullptr,
	      "blank dx: its runtime plays the DX7 engine");
	deluge::bridge::hold_params(*synth, nullptr, &paramManager, true);
	ctx.song.addOutput(synth);
	check(deluge::harness::soundIncoherence(sound, ctx.song).empty(), "blank dx: its record is what it plays");
}

// A DX7-mode sound's patch changes through an Edit, its slot following, and its engine as it is chosen today; a sound
// in another mode refuses one.
void testSetDxPatch(deluge::edits::Context& ctx) {
	ParamManagerForTimeline paramManager;
	Instrument* synth = StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager);
	Sound& sound = *static_cast<SoundInstrument*>(synth);
	static_cast<SoundInstrument*>(synth)->setupAsBlankSynth(&paramManager, true);
	deluge::bridge::hold_params(*synth, nullptr, &paramManager, true);
	ctx.song.addOutput(synth);
	const auto slot = deluge::bridge::slotAddressOf(sound);
	check(slot.has_value(), "dx: the synth has a slot");
	if (!slot) {
		return;
	}
	std::optional<deluge::instruments::classic::DxPatchState> patch = sound.dx7Patch.state();
	check(patch.has_value(), "dx: the DX7 has a patch");
	if (!patch) {
		return;
	}
	patch->params[3] = static_cast<uint8_t>(patch->params[3] == 7 ? 8 : 7);
	patch->random_detune = 5;
	deluge::edits::SetDxPatch edit{*slot, *patch};
	check(deluge::edits::apply(ctx, edit) == Error::NONE, "dx: a patch is applied");
	check(sound.dx7Patch.get()->params[3] == patch->params[3] && sound.dx7Patch.get()->random_detune == 5,
	      "dx: the runtime takes it");
	check(deluge::harness::soundIncoherence(sound, ctx.song).empty(), "dx: the sound stays coherent");

	// The engine an auto patch renders in follows its bytes: algorithm 4 with feedback needs MkI's feedback loop.
	using deluge::dsp::fixed::dx7::Engine;
	patch->params[134] = 3; // algorithm 4
	patch->params[135] = 7; // feedback
	patch->engine_mode = 0; // auto
	deluge::edits::SetDxPatch autoBytes{*slot, *patch};
	check(deluge::edits::apply(ctx, autoBytes) == Error::NONE && sound.dx7Patch.get()->engine == Engine::MKI,
	      "dx: an auto patch's new bytes choose its engine");
	patch->engine_mode = 2; // MkI
	deluge::edits::SetDxPatch mk1{*slot, *patch};
	check(deluge::edits::apply(ctx, mk1) == Error::NONE && sound.dx7Patch.get()->engine == Engine::MKI,
	      "dx: a MkI patch renders in MkI");
	patch->engine_mode = 0;
	deluge::edits::SetDxPatch backToAuto{*slot, *patch};
	check(deluge::edits::apply(ctx, backToAuto) == Error::NONE && sound.dx7Patch.get()->engine == Engine::MKI,
	      "dx: auto chosen again picks MkI for algorithm 4 with feedback");
	patch->params[135] = 0; // no feedback
	deluge::edits::SetDxPatch noFeedback{*slot, *patch};
	check(deluge::edits::apply(ctx, noFeedback) == Error::NONE && sound.dx7Patch.get()->engine == Engine::MODERN,
	      "dx: an auto patch without feedback goes back to the modern engine");

	ParamManagerForTimeline otherParams;
	Instrument* other = StorageManager::createNewInstrument(OutputType::SYNTH, &otherParams);
	deluge::bridge::hold_params(*other, nullptr, &otherParams, true);
	ctx.song.addOutput(other);
	if (const auto otherSlot = deluge::bridge::slotAddressOf(*static_cast<SoundInstrument*>(other))) {
		deluge::edits::SetDxPatch refused{*otherSlot, *patch};
		check(deluge::edits::apply(ctx, refused) != Error::NONE, "dx: a subtractive sound refuses a patch");
	}
}

// A knob's runtime descriptor and its mapping's target name the same param, both ways.
void testKnobTargets(deluge::edits::Context& /*ctx*/) {
	ParamManagerForTimeline paramManager;
	Instrument* synth = StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager);
	Sound& sound = *static_cast<SoundInstrument*>(synth);
	namespace params = deluge::modulation::params;
	for (int32_t button = 0; button < kNumModButtons; button++) {
		for (int32_t knob = 0; knob < kNumPhysicalModKnobs; knob++) {
			const deluge::modulation::KnobTarget d = sound.modKnobs[button][knob].target;
			check(deluge::bridge::knobOfControl(deluge::bridge::controlTargetOf(d, params::Kind::UnpatchedSound),
			                                    params::Kind::UnpatchedSound)
			          == d,
			      "knobs: a default knob's target leads back to its descriptor");
		}
	}
	const deluge::modulation::KnobTarget cable = deluge::modulation::knobTargetOf(
	    deluge::synth::CableTarget::depth_of(params::LOCAL_LPF_FREQ, PatchSource::LfoLocal1));
	check(deluge::bridge::knobOfControl(deluge::bridge::controlTargetOf(cable, params::Kind::UnpatchedSound),
	                                    params::Kind::UnpatchedSound)
	          == cable,
	      "knobs: a cable depth's target leads back to its descriptor");
}

// A sound's knobs change through an Edit on its controller mappings: the runtime's mod knobs follow the record, a MIDI
// knob is learned into the song's table by its own Edit, and a learned knob keeps its takeover state and device
// through an edit of the mod knobs.
void testSetControls(deluge::edits::Context& ctx) {
	namespace params = deluge::modulation::params;
	using deluge::project::ControllerMapping;
	ParamManagerForTimeline paramManager;
	Instrument* synth = StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager);
	ctx.song.addOutput(synth);
	Sound& sound = *static_cast<SoundInstrument*>(synth);
	const deluge::project::ControlsAddress address =
	    deluge::bridge::controlsAddressOf(sound).value_or(deluge::project::ControlsAddress{});
	std::vector<ControllerMapping>* record = ctx.model.resolveControls(address);
	check(record != nullptr && *record == deluge::bridge::controlsOf(sound),
	      "controls: an added synth's record holds its knobs");
	if (record == nullptr) {
		return;
	}

	const deluge::modulation::KnobTarget resonance = deluge::modulation::knobParam(params::LOCAL_LPF_RESONANCE);
	std::vector<ControllerMapping> controls = *record;
	for (ControllerMapping& mapping : controls) {
		if (mapping.control.button == 2 && mapping.control.knob == 1) {
			mapping.target = deluge::bridge::controlTargetOf(resonance, params::Kind::UnpatchedSound);
		}
	}
	const deluge::project::OwnerParamTarget knobTarget{
	    address, deluge::project::engine_target(
	                 deluge::bridge::controlTargetOf(resonance, params::Kind::UnpatchedSound).id.value)};
	const deluge::project::MidiCommand knobSource{.channel_or_zone = 0, .note_or_cc = 74};
	deluge::edits::LearnMapping learnKnob{deluge::project::Mapping{.source = knobSource, .target = knobTarget}};
	check(deluge::edits::apply(ctx, learnKnob) == Error::NONE, "controls: a MIDI knob is learned into the table");
	deluge::edits::SetControls edit{address, controls};
	check(deluge::edits::apply(ctx, edit) == Error::NONE, "controls: a mapping list is applied");
	check(sound.modKnobs[2][1].target == resonance, "controls: the runtime's mod knob follows");
	check(*ctx.model.controls(address) == controls, "controls: the record holds the list");
	const std::vector<deluge::project::Mapping> knobs = ctx.model.mappings.params_of(address);
	check(knobs.size() == 1 && knobs[0].source.note_or_cc == 74 && knobs[0].relative
	          && std::get<deluge::project::OwnerParamTarget>(knobs[0].target).param
	                 == deluge::bridge::controlTargetOf(resonance, params::Kind::UnpatchedSound),
	      "controls: the table holds the learned knob");

	deluge::midi::takeoverStore().at(knobTarget, knobSource).previous = 77;
	const deluge::modulation::KnobTarget cutoff = deluge::modulation::knobParam(params::LOCAL_LPF_FREQ);
	controls[2 * 2 + 1].target = deluge::bridge::controlTargetOf(cutoff, params::Kind::UnpatchedSound);
	deluge::edits::SetControls other{address, controls};
	check(deluge::edits::apply(ctx, other) == Error::NONE, "controls: another knob's edit is applied");
	const deluge::ui::controls::TakeoverState* kept =
	    std::as_const(deluge::midi::takeoverStore()).find(knobTarget, knobSource);
	check(kept != nullptr && kept->previous == std::optional<int32_t>{77},
	      "controls: the learned knob keeps its takeover state");

	// A record of the owner's mod knobs (a gold knob pressed) leaves the learned knob's table entry as it was learned.
	deluge::edits::SetControls again{address, deluge::bridge::controlsOf(sound)};
	check(deluge::edits::apply(ctx, again) == Error::NONE, "controls: the owner's own knobs are recorded");
	check(ctx.model.mappings.params_of(address) == knobs, "controls: a mod knob edit leaves the table as it was");
}

// The knob gestures record their owner's mappings: a mod knob learned in the sound editor, and a gold knob pressed to
// cycle LPF, HPF and EQ, each leave the sound's controls record what its knobs are.
void testKnobGesturesRecord(deluge::edits::Context& ctx) {
	namespace params = deluge::modulation::params;
	ParamManagerForTimeline paramManager;
	Instrument* synth = StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager);
	ctx.song.addOutput(synth);
	Sound& sound = *static_cast<SoundInstrument*>(synth);
	const auto address = deluge::bridge::controlsAddressOf(sound);
	check(address.has_value(), "knob gestures: the synth has controls");
	if (!address) {
		return;
	}

	const deluge::modulation::KnobTarget drive = deluge::modulation::knobParam(params::LOCAL_LPF_RESONANCE);
	check(sound.learnModKnob(drive, 1, 3, &ctx.song), "knob gestures: a mod knob is learned");
	deluge::edits::recordControlsOf(&sound);
	check(deluge::harness::soundIncoherence(sound, ctx.song).empty(), "knob gestures: a learn is recorded");

	// The upper knob pushed three times in the synth's own (filter) mode: its mapping cycles through the filter's
	// params, and the record follows each step. Recorded from `Sound::modEncoderButtonAction` on the same synth: the
	// target of every mapping in the record, in its order, after each push.
	constexpr std::array<std::array<uint32_t, 16>, 3> kRecorded = {{
	    {23, 45, 12, 30, 41, 33, 49, 11, 47, 1073742638, 1073742105, 52, 116, 90, 96, 95},
	    {23, 45, 91, 92, 41, 33, 49, 11, 47, 1073742638, 1073742105, 52, 116, 90, 96, 95},
	    {23, 45, 11, 24, 41, 33, 49, 11, 47, 1073742638, 1073742105, 52, 116, 90, 96, 95},
	}};
	deluge::scenarios::GoldKnobGestures knobs{
	    ctx.song,
	    {.owner =
		     deluge::ui::scenes::bind::SoundFocus{.slot = {deluge::project::SlotAddress::Kind::OUTPUT, *synth->id()}}}};
	for (size_t press = 0; press < kRecorded.size(); press++) {
		knobs.push(1, true);
		const deluge::project::DocOutput* record = ctx.song.project.output_structure.find(*synth->id());
		check(record != nullptr && record->controls.size() == kRecorded[press].size(),
		      "knob gestures: a knob cycle keeps the record's mappings");
		for (size_t at = 0; record != nullptr && at < record->controls.size() && at < kRecorded[press].size(); at++) {
			// Recorded by main, whose sound params past the arp's sit 15 higher (support/main_numbering.h).
			const uint32_t main_id = kRecorded[press][at];
			const uint32_t expected =
			    main_id >= deluge::ui::scenes::spec::main_numbering::kUnpatchedFirstId && main_id <= 132
			        ? deluge::ui::scenes::spec::main_numbering::target_of_id(false, main_id).id.value
			        : main_id;
			if (record->controls[at].target.id.value != expected) {
				std::fprintf(io.err, "FAIL: knob gestures: push %zu: mapping %zu names param %u, not the recorded %u\n",
				             press, at, static_cast<unsigned>(record->controls[at].target.id.value),
				             static_cast<unsigned>(expected));
				failures++;
			}
		}
		check(deluge::harness::soundIncoherence(sound, ctx.song).empty(), "knob gestures: a knob cycle is recorded");
	}
}

// A preset change hands the old instrument's learned knobs to the new one: both owners' controls records follow.
void testPresetChangeHandsOverKnobs(deluge::edits::Context& ctx) {
	namespace params = deluge::modulation::params;
	ParamManagerForTimeline oldParams;
	Instrument* oldSynth = StorageManager::createNewInstrument(OutputType::SYNTH, &oldParams);
	// Their params go to the song's backups, as an instrument with no clip keeps them.
	deluge::bridge::hold_params(*oldSynth, nullptr, &oldParams, true);
	ctx.song.addOutput(oldSynth);
	Sound& oldSound = *static_cast<SoundInstrument*>(oldSynth);
	const auto oldAddress = deluge::bridge::controlsAddressOf(oldSound);
	if (!oldAddress) {
		check(false, "handover: the old synth has controls");
		return;
	}
	const deluge::modulation::KnobTarget resonance = deluge::modulation::knobParam(params::LOCAL_LPF_RESONANCE);
	deluge::edits::LearnMapping learn{deluge::project::Mapping{
	    .source = {.channel_or_zone = 0, .note_or_cc = 71},
	    .target = deluge::project::OwnerParamTarget{
	        *oldAddress, deluge::project::engine_target(
	                         deluge::bridge::controlTargetOf(resonance, params::Kind::UnpatchedSound).id.value)}}};
	check(deluge::edits::apply(ctx, learn) == Error::NONE && ctx.model.mappings.params_of(*oldAddress).size() == 1,
	      "handover: the old synth learns a knob");

	ParamManagerForTimeline newParams;
	Instrument* newSynth = StorageManager::createNewInstrument(OutputType::SYNTH, &newParams);
	deluge::bridge::hold_params(*newSynth, nullptr, &newParams, true);
	oldSynth->editedByUser = true; // so it hibernates, keeping its record
	ctx.song.replaceInstrument(oldSynth, newSynth);
	check(ctx.song.live.parked.parked().head() == oldSynth, "handover: the old synth hibernates");
	check(deluge::harness::soundIncoherence(*static_cast<SoundInstrument*>(newSynth), ctx.song).empty(),
	      "handover: the new synth's record holds the knob");
	if (const auto newAddress = deluge::bridge::controlsAddressOf(*static_cast<SoundInstrument*>(newSynth))) {
		check(ctx.model.mappings.params_of(*newAddress).size() == 1,
		      "handover: the table gives the knob to the new synth");
	}
	check(ctx.model.mappings.params_of(*oldAddress).empty(), "handover: the table takes the knob from the old synth");
	if (oldSynth->doc() != nullptr) {
		check(deluge::harness::soundIncoherence(oldSound, ctx.song).empty(),
		      "handover: the old synth's record no longer holds it");
	}
}

// An audio track cloned from another takes its learned knobs; the table copies them to the clone.
void testClonedAudioTrackRecordsKnobs(deluge::edits::Context& ctx) {
	namespace params = deluge::modulation::params;
	AudioOutput* source = ctx.song.createNewAudioOutput();
	AudioOutput* clone = ctx.song.createNewAudioOutput();
	if (source == nullptr || clone == nullptr) {
		check(false, "clone: two audio tracks");
		return;
	}
	const auto address = deluge::bridge::controlsAddressOf(source, ctx.song);
	check(address.has_value(), "clone: the source track has controls");
	if (!address) {
		return;
	}
	const deluge::modulation::KnobTarget volume =
	    deluge::modulation::knobParam(params::UNPATCHED_START + params::UNPATCHED_VOLUME);
	deluge::edits::LearnMapping learn{deluge::project::Mapping{
	    .source = {.channel_or_zone = 0, .note_or_cc = 72},
	    .target = deluge::project::OwnerParamTarget{
	        *address, deluge::project::engine_target(
	                      deluge::bridge::controlTargetOf(volume, params::Kind::UnpatchedGlobal).id.value)}}};
	check(deluge::edits::apply(ctx, learn) == Error::NONE && ctx.model.mappings.params_of(*address).size() == 1,
	      "clone: the source track learns a knob");
	const auto cloneAddress = deluge::bridge::controlsAddressOf(clone, ctx.song);
	check(cloneAddress.has_value(), "clone: the clone has controls");
	if (!cloneAddress) {
		return;
	}
	clone->cloneFrom(source);
	check(ctx.model.mappings.params_of(*cloneAddress).empty(),
	      "clone: a cloned track's table entries lag until copied");
	deluge::bridge::cloneOutputMappings(*source, *clone, ctx.song);
	check(ctx.model.mappings.params_of(*cloneAddress).size() == 1, "clone: the table copies the knob to the clone");
	check(deluge::harness::expectSongCoherent(ctx.song, "clone") == 0,
	      "clone: the cloned track's record holds the knob");
}

/// A host owner's effect setting changes by its Edit: the owner, its render copy and its chain's slot follow; a refused
/// value changes nothing.
void testSetEffectSetting(deluge::edits::Context& ctx) {
	using deluge::project::ChainAddress;
	using deluge::serialization::Value;
	ParamManagerForTimeline kitParams;
	Instrument* kit = StorageManager::createNewInstrument(OutputType::KIT, &kitParams);
	ctx.song.addOutput(kit);
	struct Owner {
		deluge::model::LaneOwner owner;
		ChainAddress address;
		const char* name;
	};
	const Owner owners[] = {
	    {static_cast<Kit*>(kit), {.kind = ChainAddress::Kind::OUTPUT, .id = kit->id().value_or(0)}, "a kit"},
	    {&ctx.song.live.master_channel, {.kind = ChainAddress::Kind::SONG}, "the master"},
	};
	for (const Owner& o : owners) {
		const std::string name = o.name;
		const auto applied = [&](const char* path, Value value) {
			deluge::edits::SetEffectSetting edit{o.address, path, std::move(value)};
			return deluge::edits::apply(ctx, edit);
		};
		check(applied("lpfMode", Value::make_text("SVF_Notch")) == Error::NONE, (name + ": lpfMode applied").c_str());
		check(deluge::model::effects_owner_of(o.owner)->effects().filter.lpf_mode == LpfMode::SvfNotch,
		      (name + ": the owner's filter").c_str());
		check(deluge::model::effects_owner_of(o.owner)->binding->renderEffects()
		          == deluge::model::effects_owner_of(o.owner)->effects(),
		      (name + ": its render copy").c_str());
		const deluge::project::FxChain* chain = ctx.model.resolveChain(o.address);
		const deluge::effects::EffectStates* held =
		    chain != nullptr ? chain->effects.as<deluge::effects::DelugeEffects>() : nullptr;
		check(held != nullptr && held->filter.lpf_mode == LpfMode::SvfNotch,
		      (name + ": the chain record holds it").c_str());
		check(deluge::harness::chainIncoherence(ctx.song).empty(), (name + ": the chain is coherent").c_str());

		const deluge::effects::EffectStates before = deluge::model::effects_owner_of(o.owner)->effects();
		check(applied("lpfMode", Value::make_text("sideways")) != Error::NONE, (name + ": a refused value").c_str());
		check(deluge::model::effects_owner_of(o.owner)->effects() == before,
		      (name + ": a refused value changes nothing").c_str());

		const std::optional<deluge::project::FxChain> chainBefore =
		    chain != nullptr ? std::optional{*chain} : std::nullopt;
		const int32_t level =
		    static_cast<int32_t>(deluge::model::effects_owner_of(o.owner)->effects().delay.sync_level);
		check(applied("delay/syncLevel", serialization::Value::make_integer(level)) == Error::NONE,
		      (name + ": the delay's sync level applied").c_str());
		check(chain != nullptr && chainBefore && *chain == *chainBefore,
		      (name + ": the same sync level leaves the chain as it was").c_str());

		check(applied("modFXType", Value::make_text("chorus")) == Error::NONE, (name + ": modFXType applied").c_str());
		check(deluge::model::effects_owner_of(o.owner)->effects().mod_fx.type == ModFxType::Chorus,
		      (name + ": the owner renders chorus").c_str());
		check(deluge::harness::chainIncoherence(ctx.song).empty(), (name + ": coherent after mod FX").c_str());
	}
}

/// A song file that names two synths with one id (a song saved while two outputs shared a record) reads into two
/// records: each synth plays its own slot's state, so a write to one reaches neither the other nor freed memory.
/// The song @p path holds, read as a load reads it (not made current), or nullptr when it does not parse.
Song* readFixtureSong(const char* path) {
	std::string text;
	if (FILE* f = std::fopen(path, "rb")) {
		char chunk[4096];
		for (size_t n; (n = std::fread(chunk, 1, sizeof chunk, f)) > 0;) {
			text.append(chunk, n);
		}
		std::fclose(f);
	}
	std::optional<deluge::serialization::Value> tree = deluge::serialization::parse_xml(text);
	check(tree.has_value(), "read ids: the document parses");
	if (!tree) {
		return nullptr;
	}
	void* memory = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* song = new (memory) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);
	deluge::storage::ValueTreeDeserializer adapter(*tree, deluge::storage::SourceFormat::Xml);
	Error e = openTreeFile(adapter, "song", deluge::storage::DocumentFormat::XML);
	if (e == Error::NONE) {
		e = deluge::bridge::loadSong(*song, adapter);
	}
	check(e == Error::NONE, "read ids: the song loads");
	return song;
}

void testTwoOutputsOneIdInFile() {
	// Two synths on id 1, each with a clip, so the read keeps both.
	Song* song = readFixtureSong("tests/fixtures/songs/two_synths_one_id.XML");
	if (song == nullptr) {
		return;
	}
	std::vector<SoundInstrument*> synths;
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == OutputType::SYNTH) {
			synths.push_back(static_cast<SoundInstrument*>(output));
		}
	}
	check(synths.size() == 2, "read ids: both synths are read");
	if (synths.size() != 2) {
		return;
	}
	const deluge::project::Topology& topology = song->project.topology;
	check(topology.track_count() == 2, "topology: the loaded song's two synths are its two tracks");
	if (topology.track_count() == 2) {
		check(topology.tracks()[0].id == deluge::project::TrackId{synths[0]->id().value_or(0)}
		          && topology.tracks()[1].id == deluge::project::TrackId{synths[1]->id().value_or(0)},
		      "topology: the tracks are in the output list's order");
	}
	check(deluge::bridge::read_topology(*song, song->project.topology) == topology,
	      "topology: reading the runtime again gives the records the load made");
	const std::optional<deluge::model::TopologySnapshot> snapshot =
	    deluge::model::build_topology_snapshot(topology, *song);
	check(snapshot.has_value(), "snapshot: every recorded id names a runtime object");
	if (snapshot && snapshot->tracks.size() == 2) {
		check(snapshot->tracks[0].runtime == synths[0] && snapshot->tracks[1].runtime == synths[1],
		      "snapshot: the tracks are the output list's outputs, in order");
		std::vector<Clip*> session;
		for (size_t i = 0; i < song->live.clips.session_clips.size(); ++i) {
			session.push_back(song->live.clips.session_clips[i]);
		}
		check(snapshot->session_clips == session, "snapshot: the session clips are the song's, in order");
	}
	else {
		check(false, "snapshot: two tracks");
	}
	// A clip moved to another output already in the song changes no list: only its own mark reaches the records
	InstrumentClip* moved = nullptr;
	for (size_t i = 0; i < song->live.clips.session_clips.size(); ++i) {
		Clip* clip = song->live.clips.session_clips[i];
		if (clip->output == synths[0] && clip->type == ClipType::INSTRUMENT) {
			moved = static_cast<InstrumentClip*>(clip);
		}
	}
	check(moved != nullptr, "topology: the first synth has a clip");
	if (moved != nullptr) {
		deluge::bridge::refresh_topology_if_dirty(*song); // a job's end: nothing noted since the load
		(void)moved->setAudioInstrument(synths[1], song, false, nullptr, nullptr);
		deluge::bridge::refresh_topology_if_dirty(*song); // the next job's end
		check(topology.track_of(deluge::project::ClipId{moved->id()})
		          == std::optional{deluge::project::TrackId{synths[1]->id().value_or(0)}},
		      "topology: a clip moved to another output belongs to that output's track");
		check(deluge::harness::topology_incoherence(*song).empty(), "topology: the records follow the moved clip");

		// An instance added to an output's arrangement changes that output's vector and nothing else
		deluge::edits::Context ctx{*song, song->project};
		check(deluge::edits::writes::insert(ctx, *synths[1], moved, 0, moved->loopLength()).has_value(),
		      "topology: an instance can be added");
		deluge::bridge::refresh_topology_if_dirty(*song);
		check(deluge::harness::topology_incoherence(*song).empty(), "topology: the records follow an added instance");
	}
	{
		// A first id makes a drum one the topology counts; a second changes nothing it counts
		GateDrum drum;
		const uint32_t before = deluge::model::topology_generation();
		drum.setId(1);
		check(deluge::model::topology_generation() != before, "topology: a drum's first id marks the topology");
		const uint32_t after = deluge::model::topology_generation();
		drum.setId(2);
		check(deluge::model::topology_generation() == after, "topology: a drum's later id does not mark it again");
	}
	check(currentSong != nullptr && !currentSong->live.clips.session_clips.empty(),
	      "topology: the current song has a session clip to check its marks with");
	if (currentSong != nullptr && !currentSong->live.clips.session_clips.empty()) {
		// A reserve moves storage, not the order: the interaction tier reserves every pass, and each mark republishes
		ClipArray& clips = currentSong->live.clips.session_clips;
		const uint32_t before = deluge::model::topology_generation();
		(void)clips.reserveExtra(1);
		check(deluge::model::topology_generation() == before,
		      "topology: reserving room in the current song's clips does not mark the topology");
		clips.swapClips(0, 0);
		check(deluge::model::topology_generation() == before,
		      "topology: swapping a clip with itself does not mark the topology");
		// A real edit, undone at once: the clip is added at the end and taken off again
		const int32_t end = static_cast<int32_t>(clips.size());
		if (clips.insertClipAt(clips[0], end)) {
			(void)clips.erase(clips.begin() + end);
		}
		deluge::model::clip_writes::adopt_all(*currentSong); // the same lists as before
		check(deluge::model::topology_generation() != before,
		      "topology: an edit of the current song's clips marks the topology");
		// A retire withdraws the snapshot with nothing noted (an object the topology never held): the next publish
		// point publishes again all the same
		deluge::bridge::refresh_topology_if_dirty();
		deluge::model::clear_published_topology();
		deluge::bridge::refresh_topology_if_dirty();
		check(deluge::model::published_topology() != nullptr,
		      "topology: a withdrawn snapshot is published again at the next publish point");
	}
	check(synths[0]->id() != synths[1]->id(), "read ids: the second synth on one id takes an id of its own");
	for (SoundInstrument* synth : synths) {
		Sound& sound = *synth;
		const std::optional<deluge::project::SlotAddress> address = deluge::bridge::slotAddressOf(sound);
		const deluge::project::InstrumentSlot* slot = address ? song->project.resolveSlot(*address) : nullptr;
		check(slot != nullptr && slot->state.as<deluge::instruments::classic::DelugeSynth>() == &sound.state(),
		      "read ids: each synth plays its own slot's state");
	}
	deluge::edits::Context readCtx{*song, song->project};
	deluge::edits::SetEngineSetting first{*deluge::bridge::slotAddressOf(*synths[0]), "transpose",
	                                      serialization::Value::make_integer(5)};
	deluge::edits::SetEngineSetting second{*deluge::bridge::slotAddressOf(*synths[1]), "transpose",
	                                       serialization::Value::make_integer(-3)};
	check(deluge::edits::apply(readCtx, first) == Error::NONE && deluge::edits::apply(readCtx, second) == Error::NONE,
	      "read ids: a setting Edit on each synth applies");
	check(deluge::instruments::classic::voicing(synths[0]->state()).master.transpose == 5
	          && deluge::instruments::classic::voicing(synths[1]->state()).master.transpose == -3,
	      "read ids: a write to one synth reaches only its own record");
}

/// The effects a chain record holds for @p address, or null.
const deluge::effects::EffectStates* recordEffects(deluge::edits::Context& ctx, deluge::project::ChainAddress address) {
	const deluge::project::FxChain* chain = ctx.model.resolveChain(address);
	return chain != nullptr ? chain->effects.as<deluge::effects::DelugeEffects>() : nullptr;
}

/// A host owner (a kit, an audio track, the master) plays the effects its chain record holds: a write to one is a
/// write to the other. A kit or audio track whose record goes while it lives (a deleted track, which the render frees
/// later) takes its effects back first; a clone plays its own record, not its source's.
void testChainRecordOwnsState(deluge::edits::Context& ctx) {
	using deluge::project::ChainAddress;
	ParamManagerForTimeline kitParams;
	Instrument* kitOutput = StorageManager::createNewInstrument(OutputType::KIT, &kitParams);
	auto& kit = *static_cast<Kit*>(kitOutput);
	deluge::effects::EffectStates seeded = kit.effectsOwner()->effects();
	seeded.filter.lpf_mode = LpfMode::SvfBand;
	deluge::model::storeEffects(*kit.effectsOwner(), seeded); // what it plays before it joins the song
	ctx.song.addOutput(kitOutput);
	const ChainAddress kitChain{.kind = ChainAddress::Kind::OUTPUT, .id = kitOutput->id().value_or(0)};
	check(recordEffects(ctx, kitChain) == &kit.effectsOwner()->effects(),
	      "chain ownership: a kit plays its record's effects");
	check(kit.effectsOwner()->effects().filter.lpf_mode == LpfMode::SvfBand,
	      "chain ownership: its record took what it played");

	AudioOutput* audio = ctx.song.createNewAudioOutput();
	const ChainAddress audioChain{.kind = ChainAddress::Kind::OUTPUT, .id = audio->id().value_or(0)};
	check(recordEffects(ctx, audioChain) == &audio->effectsOwner()->effects(),
	      "chain ownership: an audio track plays its record's effects");
	check(recordEffects(ctx, {.kind = ChainAddress::Kind::SONG}) == &ctx.song.live.master_channel.binding().effects(),
	      "chain ownership: the master plays its record's effects");

	deluge::edits::SetChainView view{kitChain, "currentFilterType", deluge::serialization::Value::make_text("hpf")};
	check(deluge::edits::apply(ctx, view) == Error::NONE && kit.effectsOwner()->view->filterType() == FilterType::Hpf
	          && ctx.model.resolveChain(kitChain)->filter_type == util::to_underlying(FilterType::Hpf),
	      "chain ownership: the knobs' view is the record's");

	AudioOutput* clone = ctx.song.createNewAudioOutput();
	deluge::effects::EffectStates notch = audio->effectsOwner()->effects();
	notch.filter.lpf_mode = LpfMode::SvfNotch;
	deluge::model::storeEffects(*audio->effectsOwner(), notch);
	clone->cloneFrom(audio);
	const ChainAddress cloneChain{.kind = ChainAddress::Kind::OUTPUT, .id = clone->id().value_or(0)};
	check(recordEffects(ctx, cloneChain) == &clone->effectsOwner()->effects()
	          && &clone->effectsOwner()->effects() != &audio->effectsOwner()->effects()
	          && clone->effectsOwner()->effects().filter.lpf_mode == LpfMode::SvfNotch,
	      "chain ownership: a cloned audio track plays its own record, holding what it cloned");

	// Deleted as a track is: the record goes now, the owner when the render lets go of it.
	const deluge::effects::EffectStates* kitRecord = &kit.effectsOwner()->effects();
	ctx.song.deleteOutputThatIsInMainList(&kit, false);
	check(&kit.effectsOwner()->effects() != kitRecord
	          && kit.effectsOwner()->effects().filter.lpf_mode == LpfMode::SvfBand
	          && kit.effectsOwner()->view->filterType() == FilterType::Hpf,
	      "chain ownership: a kit whose record goes keeps its effects and view");
	deluge::effects::EffectStates after = kit.effectsOwner()->effects();
	after.filter.lpf_mode = LpfMode::SvfNotch;
	deluge::model::storeEffects(*kit.effectsOwner(), after);
	check(kit.effectsOwner()->effects().filter.lpf_mode == LpfMode::SvfNotch,
	      "chain ownership: and a direct store still writes them");
	AudioEngine::retire(&kit);

	const deluge::effects::EffectStates* audioRecord = &audio->effectsOwner()->effects();
	ctx.song.deleteOutputThatIsInMainList(audio, false);
	check(&audio->effectsOwner()->effects() != audioRecord
	          && audio->effectsOwner()->effects().filter.lpf_mode == LpfMode::SvfNotch,
	      "chain ownership: an audio track whose record goes keeps its effects");
	AudioEngine::retire(audio);
}

/// A kit an undo removed from the song's lists (kept for a redo, still playing its record) takes a gesture on its
/// effects, as it did before it played a record.
void testGestureOnUndoHeldOwner(deluge::edits::Context& ctx) {
	ParamManagerForTimeline kitParams;
	Instrument* kitOutput = StorageManager::createNewInstrument(OutputType::KIT, &kitParams);
	auto& kit = *static_cast<Kit*>(kitOutput);
	ctx.song.addOutput(kitOutput);
	ctx.song.removeOutputFromMainList(kitOutput); // as an undo of its creation removes it
	deluge::edits::changeEffect(ctx.song, &kit, "lpfMode", deluge::serialization::Value::make_text("SVF_Notch"));
	check(kit.effectsOwner()->effects().filter.lpf_mode == LpfMode::SvfNotch,
	      "undo-held owner: a gesture still reaches it");
	ctx.song.addOutput(kitOutput, true); // as its redo puts it back
	check(deluge::harness::chainIncoherence(ctx.song).empty(), "undo-held owner: put back, it plays its record");
}

/// A song file that names two kits with one id and two audio tracks with another reads into four records: each host
/// owner keeps the effects it read, on a record of its own.
void testTwoHostOwnersOneIdInFile() {
	Song* song = readFixtureSong("tests/fixtures/songs/two_kits_two_audio_one_id.XML");
	if (song == nullptr) {
		return;
	}
	std::vector<Output*> owners;
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == OutputType::KIT || output->type == OutputType::AUDIO) {
			owners.push_back(output);
		}
	}
	check(owners.size() == 4, "read host ids: both kits and both audio tracks are read");
	std::set<uint32_t> ids;
	for (Output* owner : owners) {
		if (owner->id()) {
			ids.insert(*owner->id());
		}
		check(owner->doc() != nullptr && owner->doc()->effects.has_value(),
		      "read host ids: each host owner has a chain record");
	}
	check(ids.size() == owners.size(), "read host ids: a second host owner on one id takes an id of its own");
	const auto lpf = [](Output* owner) {
		return deluge::model::effects_owner_of(deluge::model::owner_of(*owner))->effects().filter.lpf_mode;
	};
	if (owners.size() == 4) {
		check(lpf(owners[0]) != lpf(owners[1]) && lpf(owners[2]) != lpf(owners[3]),
		      "read host ids: each host owner keeps the effects it read");
	}
}

/// A kit or an audio track destroyed while it still holds its record (a hibernating kit freed by
/// deleteSoundsWhichWontSound, an output of the current song torn down) drops its record, its rows' too, before its
/// effects base is destroyed.
void testHostOwnerDestroyedDropsRecord(deluge::edits::Context& ctx) {
	ParamManagerForTimeline kitParams;
	Instrument* kitOutput = StorageManager::createNewInstrument(OutputType::KIT, &kitParams);
	ctx.song.addOutput(kitOutput);
	auto* drum = static_cast<SoundDrum*>(StorageManager::createNewDrum(DrumType::SOUND));
	static_cast<Kit*>(kitOutput)->addDrum(drum);
	const uint32_t kitId = kitOutput->id().value_or(0);
	const uint32_t drumId = drum->id().value_or(0);
	ctx.song.removeOutputFromMainList(kitOutput);
	void* kitMemory = dynamic_cast<void*>(kitOutput);
	kitOutput->~Instrument();
	delugeDealloc(kitMemory);
	check(ctx.model.output_structure.find(kitId) == nullptr, "destroyed host owner: a kit's record goes with it");
	check(ctx.model.drum_structure.find(drumId) == nullptr, "destroyed host owner: and its rows' records");

	AudioOutput* audio = ctx.song.createNewAudioOutput();
	check(audio != nullptr, "destroyed host owner: an audio track is made");
	if (audio == nullptr) {
		return;
	}
	const uint32_t audioId = audio->id().value_or(0);
	ctx.song.removeOutputFromMainList(audio);
	void* audioMemory = dynamic_cast<void*>(static_cast<Output*>(audio));
	audio->~AudioOutput();
	delugeDealloc(audioMemory);
	check(ctx.model.output_structure.find(audioId) == nullptr, "destroyed host owner: an audio track's record goes");
}

/// Every write whose menu reshapes more than its leaf, from every synth mode: each oscillator type on either source,
/// and each loop mode of a sample source (none in DX7 mode, whose menus show no oscillator). The typed write takes the
/// reshaped state as it is; the audit holds it to the file's reading of that state (change_to), each write counted and
/// none differing.
void testReshapingWrites(deluge::edits::Context& ctx) {
	using deluge::serialization::Value;
	ParamManagerForTimeline params;
	Instrument* synth = StorageManager::createNewInstrument(OutputType::SYNTH, &params);
	ctx.song.addOutput(synth);
	Sound& sound = *static_cast<SoundInstrument*>(synth);
	const std::optional<deluge::project::SlotAddress> slot = deluge::bridge::slotAddressOf(sound);
	if (!slot) {
		check(false, "reshaping: the synth has a slot");
		return;
	}
	// Each of a row's values in its stored form, as a menu writes them.
	const auto values = [](std::string_view path) {
		const deluge::plugin::SettingInfo& row =
		    *deluge::plugin::find_setting(deluge::instruments::classic::kSettings, path);
		std::vector<Value> found;
		const auto [least, greatest] = deluge::plugin::menu_range(row);
		for (int32_t menu = least; menu <= greatest; menu++) {
			const auto stored = deluge::plugin::from_menu(row, menu);
			if (!stored) {
				continue;
			}
			std::array<char, 16> scratch{};
			const auto word = row.kind == deluge::plugin::SettingKind::Choice
			                      ? deluge::plugin::stored_text(row, stored->first, scratch)
			                      : std::nullopt;
			found.push_back(word ? Value::make_text(std::string(*word)) : Value::make_integer(stored->first));
		}
		return found;
	};
	const auto write = [&](std::string_view path, const Value& value) {
		deluge::edits::SetEngineSetting edit{*slot, std::string(path), value};
		(void)deluge::edits::apply(ctx, edit); // a value the sound's state does not allow is refused, not counted
	};
	const deluge::bridge::TypedWriteAudit before = deluge::bridge::typedWriteAudit();
	for (const Value& mode : values("mode")) {
		write("mode", mode);
		if (mode.str() == "dx7") {
			continue;
		}
		for (const std::string_view type : {"osc1/type", "osc2/type"}) {
			for (const Value& osc : values(type)) {
				write(type, osc);
				if (osc.str() == "sample") {
					const std::string loop = std::string(type.substr(0, 5)) + "loopMode";
					for (const Value& mode : values(loop)) {
						write(loop, mode);
					}
				}
			}
			write(type, Value::make_text("saw"));
		}
	}
	const deluge::bridge::TypedWriteAudit& after = deluge::bridge::typedWriteAudit();
	std::fprintf(io.err, "RESHAPING writes=%u mismatches=%u %s\n", static_cast<unsigned>(after.writes - before.writes),
	             static_cast<unsigned>(after.mismatches - before.mismatches), after.first.c_str());
	check(after.writes - before.writes > 50, "reshaping: each reshaping write is audited");
	check(after.mismatches == before.mismatches, "reshaping: each reads as the file's reading of its state does");
	check(deluge::harness::soundIncoherence(sound, ctx.song).empty(), "reshaping: the sound stays coherent");
	ctx.song.deleteOutputThatIsInMainList(synth, false); // a bare synth: nothing auditions it
}

/// A sound writes its compressor's threshold from the DSP, which a render sets from the threshold param, not from its
/// state: writing it leaves the record as it was, and the sound coherent with it.
void testSaveLeavesRecordsCoherent(deluge::edits::Context& ctx) {
	ParamManagerForTimeline paramManager;
	Instrument* synth = StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager);
	check(synth != nullptr, "save: a new synth");
	if (synth == nullptr) {
		return;
	}
	ctx.song.addOutput(synth);
	Sound& sound = *static_cast<SoundInstrument*>(synth);
	sound.core().compressor().dsp().set_threshold(
	    deluge::dsp::Q<31>::from_raw(sound.effects().compressor.threshold.raw() + (123 << 16)));
	const deluge::instruments::classic::SoundState before = sound.state();
	ValueSerializer writer(ValueSerializer::Writes::ITEMS);
	{
		ActiveWriterScope scope(writer); // what a song's save does for each of its outputs
		synth->writeToFile(nullptr, &ctx.song);
	}
	check(writer.finish().has_value(), "save: the synth writes");
	check(sound.state() == before, "save: the record is as it was");
	deluge::bridge::refresh_topology_if_dirty(ctx.song); // the job adding the synth ends
	check(deluge::harness::expectSongCoherent(ctx.song, "after a save") == 0, "save: every sound is coherent");
}

/// The render may walk the published snapshot only when it is the song's, current and whole.
void test_render_topology(deluge::edits::Context& ctx) {
	namespace model = deluge::model;
	deluge::bridge::refresh_topology_if_dirty(); // a job's end
	check(model::render_topology(ctx.song) != nullptr
	          && model::render_topology(ctx.song) == model::published_topology(),
	      "render topology: the current song's published snapshot is the render's");

	// Another song's snapshot is not this one's
	void* memory = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* other = new (memory) Song();
	check(model::render_topology(*other) == nullptr, "render topology: another song walks its own lists");
	other->~Song();
	delugeDealloc(memory);

	// The render trusts its song's newest snapshot: a noted change does not send it to the lists
	deluge::bridge::mark_topology_dirty();
	check(model::render_topology(ctx.song) != nullptr
	          && model::render_topology(ctx.song) == model::published_topology(),
	      "render topology: a stale generation still renders its song's snapshot");
	deluge::bridge::refresh_topology_if_dirty();
	check(model::render_topology(ctx.song) != nullptr, "render topology: the republished snapshot is walked");

	// An output added inside an operation is in the snapshot when the operation ends, with no publish point run
	{
		ParamManagerForTimeline added_params;
		Instrument* added = StorageManager::createNewInstrument(OutputType::KIT, &added_params);
		{
			model::RecordOperation operation{ctx.song};
			ctx.song.addOutput(added);
		}
		const model::TopologySnapshot* snapshot = model::render_topology(ctx.song);
		check(snapshot != nullptr
		          && std::ranges::any_of(snapshot->tracks,
		                                 [&](const model::TrackView& track) { return track.runtime == added; }),
		      "render topology: an output added in an operation is published when it ends");
		{
			model::RecordOperation operation{ctx.song};
			ctx.song.removeOutputFromMainList(added);
		}
		snapshot = model::render_topology(ctx.song);
		check(snapshot != nullptr
		          && std::ranges::none_of(snapshot->tracks,
		                                  [&](const model::TrackView& track) { return track.runtime == added; }),
		      "render topology: an output removed in an operation is gone from the snapshot when it ends");
		void* added_memory = dynamic_cast<void*>(added);
		added->~Instrument();
		delugeDealloc(added_memory);
	}

	// A kit's drums are the track table's rows; a kit the table does not hold (one not yet on the song's list) is read
	// from its own rows and its pool
	ParamManagerForTimeline kit_params;
	Instrument* kit_output = StorageManager::createNewInstrument(OutputType::KIT, &kit_params);
	auto& kit = *static_cast<Kit*>(kit_output);
	GateDrum drum;
	kit.addDrum(&drum);
	std::vector<Drum*> scratch;
	check(std::ranges::contains(model::kit_rows_of(ctx.song, kit, scratch), &drum),
	      "kit rows: a kit the table does not hold is read from its rows and pool");
	ctx.song.addOutput(kit_output);
	deluge::bridge::refresh_topology_if_dirty();
	check(model::render_topology(ctx.song) != nullptr, "render topology: a kit with a row is whole");
	check(std::ranges::contains(model::kit_rows_of(ctx.song, kit, scratch), &drum),
	      "kit rows: a kit the table holds is read from the table");
	kit.removeDrum(&drum); // the kit hands the drum back before it goes
	ctx.song.removeOutputFromMainList(kit_output);
	deluge::bridge::refresh_topology_if_dirty(); // no snapshot names the drum or the kit now
	void* kit_memory = dynamic_cast<void*>(kit_output);
	kit_output->~Instrument();
	delugeDealloc(kit_memory);
	deluge::bridge::refresh_topology_if_dirty();
	check(model::render_topology(ctx.song) != nullptr, "render topology: whole again without the kit");

	// A retire republishes the snapshot without what goes, with no publish point and no allocation
	for (const bool starved : {false, true}) {
		ParamManagerForTimeline going_params;
		Instrument* going = StorageManager::createNewInstrument(OutputType::KIT, &going_params);
		{
			model::RecordOperation operation{ctx.song};
			ctx.song.addOutput(going);
		}
		ctx.song.removeOutputFromMainList(going); // off the list outside an operation: the snapshot still names it
		if (starved) {
			deluge::memory::failNextAllocationOfSize(sizeof(model::TopologySnapshot));
		}
		AudioEngine::retire(going);
		const bool armed = deluge::memory::allocationFailurePending();
		if (armed) {
			(void)deluge::memory::injectedAllocationFailure(sizeof(model::TopologySnapshot));
		}
		const model::TopologySnapshot* snapshot = model::render_topology(ctx.song);
		check(snapshot != nullptr
		          && std::ranges::none_of(snapshot->tracks,
		                                  [&](const model::TrackView& track) { return track.runtime == going; }),
		      starved ? "render topology: a retire with no room to allocate republishes without the output"
		              : "render topology: a retired output leaves a snapshot without it");
		check(model::topology_retired_while_named() == 0, "render topology: nothing retired while a snapshot named it");
		deluge::bridge::refresh_topology_if_dirty();
	}

	// Two outputs on one id resolve to one: the counts agree, the objects do not, and the lists are walked
	ParamManagerForTimeline first_params;
	ParamManagerForTimeline second_params;
	Instrument* first = StorageManager::createNewInstrument(OutputType::KIT, &first_params);
	Instrument* second = StorageManager::createNewInstrument(OutputType::KIT, &second_params);
	ctx.song.addOutput(first);
	ctx.song.addOutput(second);
	deluge::bridge::refresh_topology_if_dirty();
	check(model::render_topology(ctx.song) != nullptr, "render topology: two kits on their own ids are whole");
	const uint32_t second_id = second->id().value_or(0);
	second->setId(first->id().value_or(0));
	deluge::bridge::mark_topology_dirty(); // a later id changes no list: the test notes it to republish
	const model::TopologySnapshot* whole = model::published_topology();
	deluge::bridge::refresh_topology_if_dirty();
	// The records keep both tracks (they, not the list, are the song's tracks): the second names an id no output holds
	// now, so no snapshot is built, and the render keeps the whole one
	check(model::render_topology(ctx.song) == whole,
	      "render topology: a snapshot whose track names no output the song holds is not published");
	second->setId(second_id);
	deluge::bridge::mark_topology_dirty();
	deluge::bridge::refresh_topology_if_dirty();
	// A list spliced behind the records (the two kits swapped): every track resolves, but not to the list's objects in
	// its order, so the snapshot is built incomplete, counted, and not published
	std::vector<Output*> order;
	for (Output* output = ctx.song.live.media.first_output; output != nullptr; output = output->next) {
		order.push_back(output);
	}
	const auto relink = [&](const std::vector<Output*>& outputs) {
		Output** at = &ctx.song.live.media.first_output;
		for (Output* output : outputs) {
			*at = output;
			at = &output->next;
		}
		*at = nullptr;
	};
	std::vector<Output*> swapped = order;
	std::ranges::iter_swap(std::ranges::find(swapped, first), std::ranges::find(swapped, second));
	const model::TopologySnapshot* in_order = model::published_topology();
	const uint32_t incomplete_before = model::incomplete_publishes();
	relink(swapped);
	deluge::bridge::mark_topology_dirty();
	deluge::bridge::refresh_topology_if_dirty();
	check(model::render_topology(ctx.song) == in_order && model::incomplete_publishes() == incomplete_before + 1,
	      "render topology: a snapshot whose tracks are not the list's objects in its order is not published");
	relink(order);
	deluge::bridge::mark_topology_dirty();
	deluge::bridge::refresh_topology_if_dirty();
	for (Instrument* instrument : {first, second}) {
		ctx.song.removeOutputFromMainList(instrument);
	}
	deluge::bridge::refresh_topology_if_dirty(); // no snapshot names them now
	for (Instrument* instrument : {first, second}) {
		void* instrument_memory = dynamic_cast<void*>(instrument);
		instrument->~Instrument();
		delugeDealloc(instrument_memory);
	}
	deluge::bridge::refresh_topology_if_dirty();
	check(model::render_topology(ctx.song) != nullptr, "render topology: whole again without the two kits");

	// A walk over the snapshot whose visitor changes the lists is counted: it would not see the change
	check(ctx.song.live.media.first_output != nullptr, "render topology: the song has an output to walk");
	const uint32_t changed_before = model::render_walk_counts().changed_mid_walk;
	check(changed_before == 0, "render topology: no walk before this one changed the lists");
	bool marked = false;
	model::for_each_output(ctx.song, [&](Output& /*output*/) {
		if (!marked) {
			deluge::bridge::mark_topology_dirty();
			marked = true;
		}
	});
	check(model::render_walk_counts().changed_mid_walk == changed_before + 1,
	      "render topology: a change noted during a snapshot walk is counted");
	model::discount_deliberate_changed_walk(); // this one was on purpose: the harness fails a run with any other
	deluge::bridge::refresh_topology_if_dirty();
}

int edit_substrate_main(int /*argc*/, char** /*argv*/, Io driverIo) {
	io = driverIo;

	void* mem = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* song = new (mem) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);
	deluge::test::make_current(song);

	// A real song always has clips: give the harness one AUDIO clip (it keeps no view state in an undo step) so the
	// undo path the SetParamValue edit exercises behaves as it does on-device.
	auto* audioClip = new AudioClip(*song);
	audioClip->setLoopLength(128); // give the region-edit timeline counter a loop length (getLoopLength())
	(void)song->live.clips.session_clips.insertClipAt(audioClip, 0);
	audioClip->paramManager.setupUnpatched();
	deluge::model::initAudioClipParams(&audioClip->paramManager);
	audioClip->output = song->createNewAudioOutput(); // a clip's params are found through its output, as in a song
	deluge::model::clip_writes::adopt_all(*song);
	g_audioClip = audioClip;

	deluge::edits::Context ctx{*song, song->project};
	deluge::bridge::typedWriteAudit() = {.enabled = true}; // every typed write, checked against the old decode
	testDispatcher(ctx);
	testSetParamValuePilot(ctx);
	testSetParamValueRegionAndFlag(ctx);
	testDeleteParamAutomation(ctx);
	testParamEditsByAddressUndo(ctx);
	testParamUndoDedupByAddress(ctx);
	testSetupWrite(ctx);
	testPasteParamAutomation(ctx);
	testInlinePokeCharacterization(ctx);
	testParamSnapshotEquivalence(ctx, song, audioClip);
	testScalarFlipViaApply(ctx, song, audioClip);
	testRegionFlipViaApply(ctx, song, audioClip);
	testSetEngineSetting(ctx);
	testSetSourceRanges(ctx);
	testReshapingWrites(ctx);
	testStateHandedOver(ctx);
	testHeldStateStaysWhole(ctx);
	testRecordsOfAbandonedKitRows(ctx);
	testRecordOwnsState(ctx);
	testTwoOutputsOneIdInFile();
	testTwoHostOwnersOneIdInFile();
	testHostOwnerDestroyedDropsRecord(ctx);
	test_render_topology(ctx);
	testChainRecordOwnsState(ctx);
	testGestureOnUndoHeldOwner(ctx);
	testDrumIdsAreUnique(ctx);
	testRemovalDropsOnlyOwnRecords(ctx);
	testSetDxPatch(ctx);
	testBlankDxSynth(ctx);
	testKnobTargets(ctx);
	testSetControls(ctx);
	testKnobGesturesRecord(ctx);
	testPresetChangeHandsOverKnobs(ctx);
	testClonedAudioTrackRecordsKnobs(ctx);
	testSetEffectSetting(ctx);
	testSaveLeavesRecordsCoherent(ctx);
	{
		const deluge::bridge::TypedWriteAudit& audit = deluge::bridge::typedWriteAudit();
		std::fprintf(io.err, "SLOT-WRITE-AUDIT writes=%u mismatches=%u %s\n", static_cast<unsigned>(audit.writes),
		             static_cast<unsigned>(audit.mismatches), audit.first.c_str());
		check(audit.writes > 0 && audit.mismatches == 0, "every typed write reads as its slot's decode would");
		deluge::bridge::typedWriteAudit() = {}; // off for whatever the process runs next
	}

	if (failures == 0) {
		std::fprintf(io.out, "edit_substrate: OK\n");
	}
	return failures ? 1 : 0;
}

} // namespace

DELUGE_DRIVER_SCENARIO(edit_substrate, edit_substrate_main)
