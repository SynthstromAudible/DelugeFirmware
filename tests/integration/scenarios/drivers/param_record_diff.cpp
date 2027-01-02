// Lean differential "record-playback" harness.
//
//   param_record_diff <song.XML>
//
// The load->save golden and song_edit_roundtrip cannot see the ENGINE's live recording path
// (setCurrentValueInResponseToUserInput + processCurrentPos + undo) — the code that forwards to the
// DOM kernels. This harness drives that path natively and deterministically, then dumps a canonical snapshot of
// the resulting automation. The oracle is a committed baseline: param_record_run.py diffs stdout against it, and the
// dump must reproduce it bit-for-bit. No real audio scheduler is driven — "time" is controlled by writing
// AudioEngine::audioSampleTimer and passing an explicit livePos.
//
// Targets: the song-global unpatched param UNPATCHED_VOLUME, recorded under RecordingMode::ARRANGEMENT (which makes
// Song::isPlayingAutomationNow() true and satisfies the whole `isPlaying && recording && armed` gate), undone, redone,
// saved and reloaded, then its latch drifting back as the arrangement plays on. Then clip lanes under
// RecordingMode::NORMAL, each take undone and redone: a synth's patched param, a kit row's, a MIDI CC, an MPE lane and
// a reversed clip's, and a latch drifting back across a clip lane's nodes. A clip records only while active, so the
// driver makes each one active and armed; a song without the clip kind prints `case <name> none`.
//
// A recorded value reaches its lane when the render next starts a block, so the driver starts one (marked as the
// render's) after each write and around each latch tick. Probes ride along on stderr: no recorded write makes the
// render log undo (the latch still does, for now), allocate or grow a node vector; a recorded lane's base is what it
// plays; 70 writes with no block between them leave the lane as the same writes a block apart do; and a write undone
// before the next block stays undone.
//
// Exit: 0 = ran + dumped; 1 = load error; 2 = usage/IO; 3 = setup precondition or a probe failed.
//
// The dump is deterministic, so param_record_run.py byte-compares stdout against a committed baseline captured from
// engine-native recording.

#include "definitions.h"
#include "definitions_cxx.hpp"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/clip_length.h"
#include "model/edits/delete_param_automation.h"
#include "model/edits/edit.h"
#include "model/edits/param_address_for.h"
#include "model/edits/paste_param_automation.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "model/edits/shift_clip.h"
#include "model/edits/write_recorder.h"
#include "model/fx/chain_params.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/song_serialization.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/copied_param_automation.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/automation/record_events.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/binding.h"
#include "processing/players/player_block.h"
#include "processing/players/player_commands.h"
#include "project/clip_address.h"
#include "project/edit_guard.h"
#include "project/interpolation.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/while_recording.h"
#include "scenarios/drivers/tree_load.h"
#include "storage/document_format.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"
#include "util/structural_edit_probe.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "model/project_bridge/param_ids.h"
#include "processing/players/playing_value.h"
#include "scenarios/drivers/driver.h"
#include "support/current_song.h"
#include "support/lane_values.h"

// A live scheduler global (playback_handler.cpp). When true, PlaybackHandler::expectEvent() no-ops instead of
// calling scheduleSwungTick() — which would reach into the RT scheduler that this driver deliberately does not
// run. Setting it true is exactly right here: we drive "ticks" manually, so there is no next event to schedule.
extern bool currentlyActioningSwungTickOrResettingPlayPos;

namespace {

using deluge::scenarios::driver::Io;

/// Where this driver's prints go: what its process wrote to stdout and stderr.
Io io{};

namespace params = deluge::modulation::params;

/// @brief The frame of the lane @p stack stands for: its owner's baseline.
deluge::project::LaneFrame frame_of(const ModelStackWithAutoParam& stack) {
	return stack.paramCollection->frameOf(stack.paramId);
}

/// @brief The base of the lane @p stack stands for, over its owner's baseline.
int32_t base_of(const ModelStackWithAutoParam& stack) {
	return deluge::project::base_value(frame_of(stack).baseline, *stack.doc());
}

// Same native load as song_edit_roundtrip: build a Song, deserialize, set currentSong. `xml` must be writable
// (the reader null-terminates in place) and outlive all uses.
static Song* load_song(char* xml, size_t xmlLen, deluge::storage::DocumentFormat format, Error* loadErr) {
	void* mem = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* song = new (mem) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);

	// Load via the record-first Value tree: parse the whole XML to a Value, then
	// replay it to readFromFile through ValueTreeDeserializer -- bit-identical to the streaming load.
	std::optional<deluge::serialization::Value> tree =
	    parseDocument(std::string_view(reinterpret_cast<const char*>(xml), static_cast<size_t>(xmlLen)), format);
	Error e = Error::FILE_CORRUPTED;
	if (tree) {
		deluge::storage::ValueTreeDeserializer adapter(*tree, sourceFormatOf(format));
		e = openTreeFile(adapter, "song", format);
		if (e == Error::NONE) {
			e = deluge::bridge::loadSong(*song, adapter);
		}
	}
	*loadErr = e;
	if (e != Error::NONE) {
		return nullptr;
	}
	deluge::test::make_current(song);
	song->setCurrentClip(nullptr);
	return song;
}

// Print a canonical, deterministic snapshot of one AutoParam's automation state. Order + formatting are fixed so
// the differ can byte-compare across builds/arches.
static void dumpParam(const char* label, ModelStackWithAutoParam* msap) {
	// The nodes are owner-resolved via the ModelStack (the song-global param is bound to the DOM store), not read
	// off the engine AutoParam, which holds no pointer into DOM node data.
	const std::vector<deluge::project::ParamNode> nodes =
	    deluge::test::resolved_nodes(*msap->doc(), frame_of(*msap).baseline);
	std::fprintf(io.out, "%s cv=%ld nodes=%d:", label, (long)deluge::players::shownValue(*msap),
	             (int)std::ssize(nodes));
	for (int32_t i = 0; i < std::ssize(nodes); i++) {
		const deluge::project::ParamNode& n = nodes[i];
		std::fprintf(io.out, " (%ld,%ld,%c)", (long)n.pos, (long)n.value, n.interpolated ? 'i' : 's');
	}
	std::fprintf(io.out, "\n");
}

// Save `song` to an in-memory XML buffer, reload it into a fresh Song, re-fetch the song-global param, and dump
// it under "after-reload". Proves the recorded automation survives the DOM serialization round-trip.
static void dumpAfterSaveReload(Song* song) {
	const uint32_t cap = 16u * 1024 * 1024;
	char* buf = (char*)malloc(cap);
	long n = deluge::scenarios::driver::saveSongCapture(*song, buf, cap);

	char* copy = (char*)malloc(n + 1);
	memcpy(copy, buf, n);
	copy[n] = 0;

	Error e = Error::NONE;
	Song* reloaded = load_song(copy, n, deluge::storage::kSongSaveFormat, &e);
	if (!reloaded) {
		std::fprintf(io.out, "after-reload LOAD-FAILED err=%d\n", (int)e);
		free(buf);
		return;
	}
	alignas(ModelStackWithAutoParam) char msMem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithThreeMainThings* ms3 = reloaded->setupModelStackWithSongAsTimelineCounter(msMem);
	ModelStackWithAutoParam* msap = ms3->getUnpatchedAutoParamFromId(params::UNPATCHED_VOLUME);
	if (!msap || !msap->autoParam) {
		std::fprintf(io.out, "after-reload NO-PARAM\n");
		free(buf);
		return;
	}
	dumpParam("after-reload", msap);
	free(buf);
}

// A deterministic series of "knob turns" at explicit play positions (livePos passed directly, bypassing the
// play-position plumbing). Between events AudioEngine::audioSampleTimer advances to model elapsed time, which the
// override-latch logic reads.
struct Event {
	int32_t livePos;
	int32_t value;
	uint32_t timerAdvance;
};
constexpr Event script[] = {
    {0, 400000000, 100},   {12, 900000000, 100}, {24, -300000000, 100},
    {36, 1500000000, 100}, {48, 200000000, 100}, {60, -800000000, 100},
};

/// A probe failed: the run exits 3 once it has dumped everything.
bool probeFailed = false;

/// The render's block top: the last job's batch taken, the lanes it hands over among it.
void takeBatch() {
	currentSong->live.rows.take(*currentSong);
}

/// A job's end: the lanes the job changed handed over in its batch, for the render's next block to take.
void endJob() {
	deluge::modulation::publishDirtyLanes(true);
	static_cast<void>(currentSong->live.rows.publish(*currentSong));
}

// What the render does at the start of a block, as a render block: take the last job's batch, then write the values
// the interaction tier recorded.
void renderBlockStart() {
	const uint32_t allocations = deluge::memory::audioTierAllocations();
#if ALPHA_OR_BETA_VERSION
	const uint32_t storeEdits = deluge::renderStructuralEdits(deluge::StructuralContainer::PARAM_STORE);
#endif
	{
		deluge::memory::RenderBlock block;
		takeBatch();
		deluge::modulation::applyRecordEvents(*currentSong);
	}
	// As the app does before its next job: what the render recorded reaches the model this driver reads; the job's
	// end hands what it changed over
	deluge::modulation::commitBeforeJob(*currentSong);
	endJob();
	if (deluge::memory::audioTierAllocations() != allocations) {
		std::fprintf(io.err, "the render allocated writing recorded values\n");
		probeFailed = true;
	}
#if ALPHA_OR_BETA_VERSION
	if (deluge::renderStructuralEdits(deluge::StructuralContainer::PARAM_STORE) != storeEdits) {
		std::fprintf(io.err, "the render changed a lane store writing recorded values\n");
		probeFailed = true;
	}
	if (deluge::modulation::laneSplits != 0) {
		std::fprintf(io.err, "the interaction tier resolved a lane the render does not read\n");
		probeFailed = true;
	}
	if (deluge::modulation::unheldLaneWrites != 0) {
		std::fprintf(io.err, "the render's unheld lane was written\n");
		probeFailed = true;
	}
	if (deluge::players::playerStaleBindings != 0) {
		std::fprintf(io.err, "%u blocks found a player playing sets no event announced\n",
		             deluge::players::playerStaleBindings);
		probeFailed = true;
	}
#endif
}

/// Whether the render tier logged undo since @p before; a recorded write's snapshot is the interaction tier's.
bool renderLoggedUndo([[maybe_unused]] uint32_t before, [[maybe_unused]] const char* name) {
#if ALPHA_OR_BETA_VERSION
	if (deluge::modulation::renderUndoCalls != before) {
		std::fprintf(io.err, "%s: the render logged undo %u times\n", name,
		             static_cast<unsigned>(deluge::modulation::renderUndoCalls - before));
		return true;
	}
#endif
	return false;
}

/// Whether the render grew a lane's node vector for a recorded write since @p before.
bool renderGrewNodes([[maybe_unused]] uint32_t before, [[maybe_unused]] const char* name) {
#if ALPHA_OR_BETA_VERSION
	if (deluge::modulation::renderNodeGrowths != before) {
		std::fprintf(io.err, "%s: the render grew a node vector %u times\n", name,
		             static_cast<unsigned>(deluge::modulation::renderNodeGrowths - before));
		return true;
	}
#endif
	return false;
}

uint32_t renderNodeGrowthsNow() {
#if ALPHA_OR_BETA_VERSION
	return deluge::modulation::renderNodeGrowths;
#else
	return 0;
#endif
}

uint32_t renderUndoCallsNow() {
#if ALPHA_OR_BETA_VERSION
	return deluge::modulation::renderUndoCalls;
#else
	return 0;
#endif
}

// Step @p lane at its clip's position as the render's block steps it: its start (the players bind and follow what
// changed), then the player playing its set (its lanes all due now). No manager steps a lane on the render.
void stepLane(ModelStackWithAutoParam* lane, bool reversed) {
	takeBatch();
	deluge::players::playBlock(*currentSong); // the block's start: the player follows what changed, as the render's
	deluge::players::Binding* player = lane->paramCollection->binding();
	if (player == nullptr) {
		std::fprintf(io.err, "a lane the render steps plays from no player\n");
		probeFailed = true;
		return;
	}
	player->schedule_all_now();
	player->schedule_now(*lane->paramCollection);
	(void)player->advance(deluge::players::advanceAt(*lane, 0, reversed, false, true));
}

// Run the script through the live-record path. With @p loopLength non-zero the positions scale to 0..5/6 of the loop,
// so a clip of any length records the same shape.
void recordScript(ModelStackWithAutoParam* msap, int32_t loopLength, bool mpe) {
	for (const Event& e : script) {
		AudioEngine::audioSampleTimer += e.timerAdvance;
		const int32_t livePos = loopLength != 0 ? e.livePos * loopLength / 72 : e.livePos;
		msap->autoParam->setCurrentValueInResponseToUserInput(e.value, deluge::bridge::target_of(*msap, std::nullopt),
		                                                      deluge::project::WhileRecording::Record,
		                                                      /*shouldLogAction=*/true, livePos,
		                                                      /*mayDeleteNodesInLinearRun=*/!mpe, mpe);
		renderBlockStart();
	}
}

// Play the latched lane forward over @p positions as the render's tick does: each position reached, the latch
// rewrites the node there while recording.
void tickLatch(ModelStackWithAutoParam* msap, std::span<const int32_t> positions, bool reversed,
               int32_t& lastProcessedPos) {
	for (int32_t pos : positions) {
		lastProcessedPos = pos;
		AudioEngine::audioSampleTimer += 2000;
		deluge::memory::noteRenderBlock(true);
		stepLane(msap, reversed);
		deluge::memory::noteRenderBlock(false);
		deluge::modulation::commitBeforeJob(*currentSong);
		char label[32];
		snprintf(label, sizeof label, "tick %ld", (long)pos);
		dumpParam(label, msap);
	}
}

// Whether the script's take left @p lane as #5425's setLiveValue leaves a lane it records: its clip value
// @p baseBefore, under the nodes the take wrote, and the last value recorded playing. An @p mpe value plays as a
// temporary one, which only a player holds: in a set no player plays, the lane shows its clip value.
bool leftClipValue(const ModelStackWithAutoParam& lane, int32_t baseBefore, bool mpe = false) {
	const bool held = !mpe || lane.paramCollection->binding() != nullptr;
	const int32_t played = held ? std::ranges::rbegin(script)->value : baseBefore;
	return base_of(lane) == baseBefore && !lane.doc()->nodes().empty() && deluge::players::shownValue(lane) == played;
}

// What a recorded run left: the lane's nodes, base and played value.
struct Take {
	std::vector<deluge::project::ParamNode> nodes;
	int32_t base;
	int32_t played;
	bool operator==(const Take& other) const {
		return base == other.base && played == other.played
		       && std::ranges::equal(
		           nodes, other.nodes, [](const deluge::project::ParamNode& a, const deluge::project::ParamNode& b) {
			           return a.pos == b.pos && a.value == b.value && a.interpolated == b.interpolated;
		           });
	}
};

Take takeOf(ModelStackWithAutoParam* lane) {
	return {deluge::test::resolved_nodes(*lane->doc(), frame_of(*lane).baseline), base_of(*lane),
	        deluge::players::shownValue(*lane)};
}

// One clip lane: record the script, then undo the take (which gives back the lane, its base included) and redo it.
// Each revert may remove or remake the lane (a MIDI CC's lane follows the clip's CC list, which a take's new CC joins
// in its undo step), so the lane is looked up again after each, through @p lookup, which never makes one. A lane the
// take made is gone after its undo, printed "none"; that is the initial state only when the lane started empty.
void clipCase(const char* name, ModelStackWithAutoParam* msap, Clip* clip, bool mpe,
              const std::function<ModelStackWithAutoParam*()>& lookup = {}) {
	if (msap == nullptr || msap->autoParam == nullptr) {
		std::fprintf(io.out, "case %s none\n", name);
		return;
	}
	std::fprintf(io.out, "case %s len=%ld\n", name, (long)clip->loopLength());
	dumpParam("initial", msap);
	const Take initial = takeOf(msap);
	const uint32_t undoBefore = renderUndoCallsNow();
	const uint32_t growthsBefore = renderNodeGrowthsNow();
	recordScript(msap, clip->loopLength(), mpe);
	if (!leftClipValue(*msap, initial.base, mpe)) {
		std::fprintf(io.err, "%s: base %ld (was %ld), played %ld after recording\n", name, (long)base_of(*msap),
		             (long)initial.base, (long)deluge::players::shownValue(*msap));
		probeFailed = true;
	}
	probeFailed |= renderLoggedUndo(undoBefore, name);
	probeFailed |= renderGrewNodes(growthsBefore, name);
	dumpParam("after-record", msap);
	actionLogger.closeAction(ActionType::RECORD);
	actionLogger.revert(BEFORE, false, false);
	if (lookup) {
		msap = lookup();
	}
	if (msap == nullptr || msap->autoParam == nullptr) {
		std::fprintf(io.out, "after-undo none\n");
		if (!initial.nodes.empty()) {
			std::fprintf(io.err, "%s: undo removed a lane that held nodes before the take\n", name);
			probeFailed = true;
		}
	}
	else {
		dumpParam("after-undo", msap);
		if (!(takeOf(msap) == initial)) {
			std::fprintf(io.err, "%s: undo left base %ld (was %ld)\n", name, (long)base_of(*msap), (long)initial.base);
			probeFailed = true;
		}
	}
	actionLogger.revert(AFTER, false, false);
	if (lookup) {
		msap = lookup();
	}
	if (msap == nullptr || msap->autoParam == nullptr) {
		std::fprintf(io.out, "after-redo none\n");
		std::fprintf(io.err, "%s: redo did not give the lane back\n", name);
		probeFailed = true;
		return;
	}
	dumpParam("after-redo", msap);
}

template <typename Pred>
InstrumentClip* firstInstrumentClip(Song* song, Pred pred) {
	for (Clip* clip : song->live.clips.session_clips) {
		if (clip->type == ClipType::INSTRUMENT && clip->output != nullptr && pred(*clip->output)) {
			return static_cast<InstrumentClip*>(clip);
		}
	}
	return nullptr;
}

void arm(Clip* clip) {
	clip->activeIfNoSolo = true;
	clip->soloingInSessionMode = false;
	clip->armedForRecording = true;
}

// Writes made faster than the render's blocks: 70 values with no block between them must leave the lane as the same
// 70 written one block apart. Each write first writes what is still queued, so the queue never fills. Checked on
// stderr: the run a block apart is already pinned by the cases above.
void burstCase(InstrumentClip* clip, ModelStackWithAutoParam* lane) {
	constexpr int32_t kWrites = 70;
	const int32_t len = clip->loopLength();
	auto record = [&](bool blockEach) {
		for (int32_t i = 0; i < kWrites; i++) {
			AudioEngine::audioSampleTimer += 100;
			lane->autoParam->setCurrentValueInResponseToUserInput(
			    (i % 7) * 300000000 - 900000000, deluge::bridge::target_of(*lane, std::nullopt),
			    deluge::project::WhileRecording::Record, true, i * len / (kWrites + 10), true, false);
			if (blockEach) {
				renderBlockStart();
			}
		}
		renderBlockStart();
		Take take = takeOf(lane);
		actionLogger.closeAction(ActionType::RECORD);
		actionLogger.revert(BEFORE, false, false);
		return take;
	};
	const uint32_t growthsBefore = renderNodeGrowthsNow();
	const Take apart = record(true);
#if ALPHA_OR_BETA_VERSION
	const uint32_t fallbacksBefore = deluge::modulation::recordRingFullFallbacks;
	const uint32_t inPlaceBefore = deluge::modulation::recordWritesWithoutAddress;
#endif
	const Take burst = record(false);
	const bool same = apart == burst;
	for (size_t i = 0; i < std::min(apart.nodes.size(), burst.nodes.size()); i++) {
		const deluge::project::ParamNode& a = apart.nodes[i];
		const deluge::project::ParamNode& b = burst.nodes[i];
		if (a.pos != b.pos || a.value != b.value || a.interpolated != b.interpolated) {
			std::fprintf(io.err, "burst first diff at %zu: (%ld,%ld,%d) vs (%ld,%ld,%d)\n", i, (long)a.pos,
			             (long)a.value, a.interpolated, (long)b.pos, (long)b.value, b.interpolated);
			break;
		}
	}
	std::fprintf(io.err, "burst: %s, %zu/%zu nodes, base %ld/%ld, played %ld/%ld\n", same ? "same" : "DIFFERENT",
	             apart.nodes.size(), burst.nodes.size(), (long)apart.base, (long)burst.base, (long)apart.played,
	             (long)burst.played);
	probeFailed |= !same || apart.nodes.empty();
	probeFailed |= renderGrewNodes(growthsBefore, "burst");
#if ALPHA_OR_BETA_VERSION
	if (deluge::modulation::recordRingFullFallbacks != fallbacksBefore
	    || deluge::modulation::recordWritesWithoutAddress != inPlaceBefore) {
		std::fprintf(io.err, "burst: the queue filled, or a lane had no address\n");
		probeFailed = true;
	}
#endif
}

// A value recorded and undone before the render's next block: the undo takes it back, and the block after writes
// nothing.
void queuedUndoCase(InstrumentClip* clip, ModelStackWithAutoParam* lane) {
	const Take before = takeOf(lane);
	AudioEngine::audioSampleTimer += 100;
	lane->autoParam->setCurrentValueInResponseToUserInput(700000000, deluge::bridge::target_of(*lane, std::nullopt),
	                                                      deluge::project::WhileRecording::Record, true,
	                                                      clip->loopLength() / 3, true, false);
	actionLogger.closeAction(ActionType::RECORD);
	actionLogger.revert(BEFORE, false, false);
	renderBlockStart();
	const Take after = takeOf(lane);
	const bool same = before == after;
	std::fprintf(io.err, "queued-undo: %s, %zu nodes after\n", same ? "undone" : "NOT UNDONE", after.nodes.size());
	probeFailed |= !same;
}

/// The value @p lane holds at @p pos of a loop @p len long.
int32_t valueAt(ModelStackWithAutoParam* lane, int32_t pos, int32_t len) {
	return deluge::project::getValueAtPos(frame_of(*lane), *lane->doc(), static_cast<uint32_t>(pos), len);
}

/// A value recorded into @p lane at @p pos, and the render's next block.
void recordAt(ModelStackWithAutoParam* lane, int32_t value, int32_t pos) {
	AudioEngine::audioSampleTimer += 100;
	lane->autoParam->setCurrentValueInResponseToUserInput(value, deluge::bridge::target_of(*lane, std::nullopt),
	                                                      deluge::project::WhileRecording::Record, true, pos, true,
	                                                      false);
	renderBlockStart();
}

// An automation-view region write to a lane while it records, between two recorded values: the lane keeps the region
// and both values. Checked on stderr.
void regionWhileRecordingCase(InstrumentClip* clip, ModelStackWithAutoParam* lane) {
	const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
	if (!address) {
		std::fprintf(io.err, "region-while-recording: the lane has no address\n");
		probeFailed = true;
		return;
	}
	const int32_t len = clip->loopLength();
	recordAt(lane, 300000000, len / 8);
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetParamValue region{*address, -400000000, deluge::project::WhileRecording::Record, len / 2,
	                                    len / 8};
	const bool applied = deluge::edits::apply(ctx, region) == Error::NONE;
	renderBlockStart();
	recordAt(lane, 600000000, len * 7 / 8);
	const bool kept = applied && valueAt(lane, len / 8, len) == 300000000
	                  && valueAt(lane, len / 2 + len / 16, len) == -400000000
	                  && valueAt(lane, len * 7 / 8, len) == 600000000;
	std::fprintf(io.err, "region-while-recording: %s\n", kept ? "kept" : "LOST");
	probeFailed |= !kept;
}

// A lane's automation deleted while it records, between two recorded values: the first value's node is gone and the
// second is there. Checked on stderr.
void deleteWhileRecordingCase(InstrumentClip* clip, ModelStackWithAutoParam* lane) {
	const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
	if (!address) {
		std::fprintf(io.err, "delete-while-recording: the lane has no address\n");
		probeFailed = true;
		return;
	}
	const int32_t len = clip->loopLength();
	recordAt(lane, 300000000, len / 8);
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	const bool applied = deluge::edits::delete_param_automation(ctx, *address) == Error::NONE;
	renderBlockStart();
	recordAt(lane, 600000000, len * 7 / 8);
	const auto& nodes = lane->doc()->nodes();
	const bool firstGone = std::ranges::none_of(
	    nodes, [&](const deluge::project::RelativeParamNode& node) { return node.pos == len / 8; });
	const bool kept = applied && firstGone && valueAt(lane, len * 7 / 8, len) == 600000000;
	std::fprintf(io.err, "delete-while-recording: %s\n", kept ? "kept" : "LOST");
	probeFailed |= !kept;
}

// Automation pasted into a lane while it records, between two recorded values: the lane holds the pasted nodes and
// both values. Checked on stderr.
void pasteWhileRecordingCase(InstrumentClip* clip, ModelStackWithAutoParam* lane) {
	const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
	if (!address) {
		std::fprintf(io.err, "paste-while-recording: the lane has no address\n");
		probeFailed = true;
		return;
	}
	const int32_t len = clip->loopLength();
	recordAt(lane, 300000000, len / 8);
	deluge::project::ParamNode copiedNodes[2]{};
	copiedNodes[0].pos = 0;
	copiedNodes[0].value = -100000000;
	copiedNodes[1].pos = len / 16;
	copiedNodes[1].value = 200000000;
	CopiedParamAutomation copied;
	copied.width = len / 8;
	copied.nodes = copiedNodes;
	copied.numNodes = 2;
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::PasteParamAutomation paste{*address, len / 2, len / 2 + len / 8, 1.0F, &copied};
	const bool applied = deluge::edits::apply(ctx, paste) == Error::NONE;
	renderBlockStart();
	recordAt(lane, 600000000, len * 7 / 8);
	const bool kept = applied && valueAt(lane, len / 8, len) == 300000000 && valueAt(lane, len / 2, len) == -100000000
	                  && valueAt(lane, len / 2 + len / 16, len) == 200000000
	                  && valueAt(lane, len * 7 / 8, len) == 600000000;
	std::fprintf(io.err, "paste-while-recording: %s\n", kept ? "kept" : "LOST");
	probeFailed |= !kept;
}

// The clip shifted a quarter of its loop while a lane records, between two recorded values: the first value moved with
// the shift, and the second is there. Checked on stderr.
void shiftWhileRecordingCase(InstrumentClip* clip, ModelStackWithAutoParam* lane) {
	const int32_t len = clip->loopLength();
	recordAt(lane, 300000000, len / 8);
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::ShiftClip shift{deluge::edits::clipAddressFor(*clip).value_or(deluge::project::ClipAddress{}),
	                               len / 4, true, true};
	const bool applied = deluge::edits::apply(ctx, shift,
	                                          deluge::edits::StepOpening{.type = ActionType::CLIP_HORIZONTAL_SHIFT,
	                                                                     .addition = ActionAddition::ALLOWED})
	                     == Error::NONE;
	renderBlockStart();
	recordAt(lane, 600000000, len * 7 / 8);
	const bool kept =
	    applied && valueAt(lane, len / 8 + len / 4, len) == 300000000 && valueAt(lane, len * 7 / 8, len) == 600000000;
	std::fprintf(io.err, "shift-while-recording: %s\n", kept ? "kept" : "LOST");
	probeFailed |= !kept;
}

// Set @p clip's length to @p length as the app does, in a step of its own: a lane write no step holds clears the
// history, which the cases after undo in. @return Whether the length was set.
bool setClipLength(InstrumentClip& clip, int32_t length) {
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetClipLength edit{*deluge::edits::clipAddressFor(clip), static_cast<uint32_t>(length)};
	const ActionType type =
	    length < clip.loopLength() ? ActionType::CLIP_LENGTH_DECREASE : ActionType::CLIP_LENGTH_INCREASE;
	return deluge::edits::apply(ctx, edit,
	                            deluge::edits::StepOpening{.type = type, .addition = ActionAddition::NOT_ALLOWED})
	       == Error::NONE;
}

// The clip's length halved while a lane records: the node recorded past the new end is trimmed, and a value recorded
// after is there. The length is set back after. Checked on stderr.
void halveWhileRecordingCase(InstrumentClip* clip, ModelStackWithAutoParam* lane) {
	const int32_t len = clip->loopLength();
	recordAt(lane, 300000000, len * 3 / 4);
	const bool applied = setClipLength(*clip, len / 2);
	renderBlockStart();
	recordAt(lane, 600000000, len / 8);
	const auto& nodes = lane->doc()->nodes();
	const bool trimmed = std::ranges::none_of(
	    nodes, [&](const deluge::project::RelativeParamNode& node) { return node.pos >= len / 2; });
	const bool kept = applied && trimmed && valueAt(lane, len / 8, len / 2) == 600000000;
	std::fprintf(io.err, "halve-while-recording: %s\n", kept ? "kept" : "LOST");
	probeFailed |= !kept;
	(void)setClipLength(*clip, len);
	renderBlockStart();
}

// The clip's length doubled while a lane records: the value recorded before it and one recorded past the old end are
// both in the lane. The length is set back after. Checked on stderr.
void lengthWhileRecordingCase(InstrumentClip* clip, ModelStackWithAutoParam* lane) {
	const int32_t len = clip->loopLength();
	recordAt(lane, 200000000, len / 4);
	const bool applied = setClipLength(*clip, len * 2);
	renderBlockStart();
	recordAt(lane, -500000000, len * 3 / 2);
	const bool kept =
	    applied && valueAt(lane, len / 4, len * 2) == 200000000 && valueAt(lane, len * 3 / 2, len * 2) == -500000000;
	std::fprintf(io.err, "length-while-recording: %s\n", kept ? "kept" : "LOST");
	probeFailed |= !kept;
	(void)setClipLength(*clip, len);
	renderBlockStart();
}

// A knob overriding a lane with nodes before recording starts: once recording starts, the lane has a working copy for
// the latch to write as it drifts back, and undoing the take gives the lane back as it was. Checked on stderr.
void overriddenAtRecordStartCase(InstrumentClip* clip, ModelStackWithAutoParam* lane) {
	playbackHandler.recording = RecordingMode::OFF;
	deluge::modulation::commitBeforeJob(*currentSong); // the take ends: its copies are released
	const int32_t len = clip->loopLength();
	{
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
		(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), len / 2, 300000000, true);
	}
	AudioEngine::audioSampleTimer += 100;
	lane->autoParam->setCurrentValueInResponseToUserInput(500000000, deluge::bridge::target_of(*lane, std::nullopt),
	                                                      deluge::project::WhileRecording::Record, true, len / 8, true,
	                                                      false);
	const bool overriding = deluge::players::playingOverride(*lane->paramCollection, lane->paramId).value_or(false)
	                        && deluge::modulation::workingCopy(*lane->paramCollection, lane->paramId) == nullptr;
	const Take beforeTake = takeOf(lane);
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	playbackHandler.recording = RecordingMode::NORMAL;
	deluge::modulation::commitBeforeJob(*currentSong);
	const bool copied = deluge::modulation::workingCopy(*lane->paramCollection, lane->paramId) != nullptr;
	// The latch reaches the node while the knob still overrides, and records over it
	clip->lastProcessedPos = len / 2;
	AudioEngine::audioSampleTimer += 2000;
	deluge::memory::noteRenderBlock(true);
	stepLane(lane, false);
	deluge::memory::noteRenderBlock(false);
	deluge::modulation::commitBeforeJob(*currentSong);
	const bool latched = !(takeOf(lane) == beforeTake);
	actionLogger.closeAction(ActionType::RECORD);
	actionLogger.revert(BEFORE, false, false);
	const bool undone =
	    takeOf(lane).nodes.size() == beforeTake.nodes.size()
	    && std::ranges::equal(takeOf(lane).nodes, beforeTake.nodes,
	                          [](const deluge::project::ParamNode& a, const deluge::project::ParamNode& b) {
		                          return a.pos == b.pos && a.value == b.value;
	                          });
	std::fprintf(io.err, "overridden-at-record-start: %s, latch %s, undo %s\n",
	             !overriding ? "NOT OVERRIDING" : (copied ? "copied" : "NOT COPIED"),
	             latched ? "wrote" : "DID NOT WRITE", undone ? "restored" : "NOT RESTORED");
	probeFailed |= !overriding || !copied || !latched || !undone;
}

// A region written into a lane while it records by the engine's own setter, outside any Edit, a value still queued: the
// lane keeps the queued value, the region and a value recorded after. Checked on stderr.
void regionOutsideEditCase(InstrumentClip* clip, ModelStackWithAutoParam* lane) {
	const int32_t len = clip->loopLength();
	AudioEngine::audioSampleTimer += 100;
	lane->autoParam->setCurrentValueInResponseToUserInput(300000000, deluge::bridge::target_of(*lane, std::nullopt),
	                                                      deluge::project::WhileRecording::Record, true, len / 8, true,
	                                                      false);
	lane->autoParam->setValueForRegion(len / 2, len / 8, -400000000, deluge::bridge::target_of(*lane, std::nullopt),
	                                   deluge::project::Interpolation::step());
	renderBlockStart();
	recordAt(lane, 600000000, len * 7 / 8);
	const bool kept = valueAt(lane, len / 8, len) == 300000000 && valueAt(lane, len / 2 + len / 16, len) == -400000000
	                  && valueAt(lane, len * 7 / 8, len) == 600000000;
	std::fprintf(io.err, "region-outside-edit: %s\n", kept ? "kept" : "LOST");
	probeFailed |= !kept;
}

// A knob turned on an unarmed clip's lane with nodes while recording: the knob's value is the lane's base, and the
// latch writing the lane's working copy as it reaches a node keeps it. Checked on stderr.
void baseWhileOverridingCase(InstrumentClip* clip, ModelStackWithAutoParam* lane) {
	const int32_t len = clip->loopLength();
	{
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
		(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), len / 2, 300000000, true);
	}
	clip->armedForRecording = false;
	AudioEngine::audioSampleTimer += 100;
	lane->autoParam->setCurrentValueInResponseToUserInput(500000000, deluge::bridge::target_of(*lane, std::nullopt),
	                                                      deluge::project::WhileRecording::Record, true, len / 8, true,
	                                                      false);
	renderBlockStart();
	clip->lastProcessedPos = len / 2;
	AudioEngine::audioSampleTimer += 2000;
	deluge::memory::noteRenderBlock(true);
	stepLane(lane, false);
	deluge::memory::noteRenderBlock(false);
	deluge::modulation::commitBeforeJob(*currentSong);
	clip->armedForRecording = true;
	const bool latched = valueAt(lane, len / 2, len) == 500000000;
	const bool kept = base_of(*lane) == 500000000;
	std::fprintf(io.err, "base-while-overriding: latch %s, base %s\n", latched ? "wrote" : "DID NOT WRITE",
	             kept ? "kept" : "LOST");
	probeFailed |= !latched || !kept;
	actionLogger.closeAction(ActionType::RECORD);
	actionLogger.revert(BEFORE, false, false);
}

// A value recorded into a lane, then the render ending the lane's take in the same block, as an arrangement take's
// loop end does before its repeat is appended: the render writes no model lane, the next commit carries the value into
// the model, and a value recorded after is there. Checked on stderr.
void renderTakeEndCase(InstrumentClip* clip, ModelStackWithAutoParam* lane) {
	const int32_t len = clip->loopLength();
	AudioEngine::audioSampleTimer += 100;
	lane->autoParam->setCurrentValueInResponseToUserInput(300000000, deluge::bridge::target_of(*lane, std::nullopt),
	                                                      deluge::project::WhileRecording::Record, true, len / 8, true,
	                                                      false);
	{
		deluge::memory::RenderBlock block;
		deluge::modulation::applyRecordEvents(*currentSong);
		deluge::modulation::endTake(*lane->paramCollection);
	}
	const bool notYet = valueAt(lane, len / 8, len) != 300000000;
	deluge::modulation::commitBeforeJob(*currentSong);
	const bool committed = valueAt(lane, len / 8, len) == 300000000;
	recordAt(lane, 600000000, len * 7 / 8);
	const bool kept = notYet && committed && valueAt(lane, len * 7 / 8, len) == 600000000;
	std::fprintf(io.err, "render-take-end: %s\n", kept ? "kept" : "LOST");
	probeFailed |= !kept;
}

// A take undone while its lane's knob still overrides, the lane's own node left: before the next job the lane has a
// working copy again, for the latch to write as it drifts back. Checked on stderr.
void undoWhileOverridingCase(InstrumentClip* clip, ModelStackWithAutoParam* lane) {
	const int32_t len = clip->loopLength();
	{
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
		(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), len / 2, 300000000, true);
	}
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	recordAt(lane, 300000000, len / 8);
	actionLogger.closeAction(ActionType::RECORD);
	actionLogger.revert(BEFORE, false, false);
	const bool overriding = deluge::players::playingOverride(*lane->paramCollection, lane->paramId).value_or(false)
	                        && deluge::modulation::workingCopy(*lane->paramCollection, lane->paramId) == nullptr;
	deluge::modulation::commitBeforeJob(*currentSong);
	const bool copied = deluge::modulation::workingCopy(*lane->paramCollection, lane->paramId) != nullptr;
	std::fprintf(io.err, "undo-while-overriding: %s\n",
	             !overriding ? "NOT OVERRIDING" : (copied ? "copied again" : "NOT COPIED AGAIN"));
	probeFailed |= !overriding || !copied;
	deluge::players::postPlayed(*lane->paramCollection, lane->paramId,
	                            deluge::players::PlayerCommand::Kind::CANCEL_OVERRIDES, 0);
}

// Clip lanes recorded under RecordingMode::NORMAL: a synth's patched param, a kit row's, a MIDI CC, an MPE lane and a
// reversed clip's, each with its take undone and redone; then the latch drifting back across a clip lane's nodes.
void clipCases(Song* song) {
	playbackHandler.recording = RecordingMode::NORMAL;
	InstrumentClip* synth = firstInstrumentClip(song, [](Output& o) { return o.type == OutputType::SYNTH; });
	InstrumentClip* kit = firstInstrumentClip(song, [](Output& o) { return o.type == OutputType::KIT; });
	InstrumentClip* midi = firstInstrumentClip(song, [](Output& o) { return o.type == OutputType::MIDI_OUT; });
	for (InstrumentClip* clip : {synth, kit, midi}) {
		if (clip != nullptr) {
			arm(clip);
			// Recorded as the render records it: the clip its output plays, whose sets its player binds (only a clip
			// its output plays is stepped on the render)
			if (clip->output->getActiveClip() != clip) {
				alignas(ModelStackWithTimelineCounter) char active[MODEL_STACK_MAX_SIZE];
				(void)clip->output->setActiveClip(setupModelStackWithTimelineCounter(active, song, clip));
			}
		}
	}

	alignas(ModelStackWithAutoParam) char m[MODEL_STACK_MAX_SIZE]{};
	auto synthStack = [&](InstrumentClip* clip) {
		return setupModelStackWithThreeMainThingsIncludingNoteRow(
		    m, song, clip, 0, nullptr, deluge::model::owner_of(*clip->output), &clip->paramManager);
	};

	if (synth != nullptr) {
		clipCase("synth-patched", synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_LPF_FREQ), synth, false);
	}
	else {
		std::fprintf(io.out, "case synth-patched none\n");
	}

	ModelStackWithAutoParam* row = nullptr;
	if (kit != nullptr) {
		for (int32_t i = 0; i < std::ssize(kit->noteRows) && row == nullptr; i++) {
			NoteRow& nr = kit->noteRows[i];
			if (nr.drum != nullptr && nr.drum->type == DrumType::SOUND) {
				row = setupModelStackWithThreeMainThingsIncludingNoteRow(
				          m, song, kit, kit->getNoteRowId(&nr, i), &nr, deluge::model::owner_of(*nr.drum), &nr.params())
				          ->getPatchedAutoParamFromId(params::LOCAL_LPF_FREQ);
			}
		}
	}
	clipCase("kit-row", row, kit, false);

	ModelStackWithAutoParam* cc = nullptr;
	// CC 74's lane as it stands, never made: a lookup may not add the CC to the clip's list
	auto ccLane = [&](bool make) -> ModelStackWithAutoParam* {
		ModelStackWithThreeMainThings* owner = synthStack(midi);
		ParamCollectionSummary* summary = midi->paramManager.getMIDIParamCollectionSummary();
		return summary->paramCollection != nullptr
		           ? summary->paramCollection->getAutoParamFromId(
		                 owner->addParamCollectionAndId(summary->paramCollection, summary, 74), make)
				   : nullptr;
	};
	if (midi != nullptr) {
		cc = ccLane(true);
	}
	clipCase("midi-cc", cc, midi, false, [&] { return ccLane(false); });

	ModelStackWithAutoParam* mpe = nullptr;
	if (synth != nullptr && synth->paramManager.ensureExpressionParamSetExists()) {
		ModelStackWithThreeMainThings* owner = synthStack(synth);
		ParamCollectionSummary* summary = owner->paramManager->getExpressionParamSetSummary();
		mpe = summary->paramCollection->getAutoParamFromId(
		    owner->addParamCollectionAndId(summary->paramCollection, summary, 1), false);
	}
	clipCase("mpe", mpe, synth, true);

	if (synth != nullptr) {
		synth->sequenceDirectionMode = SequenceDirection::REVERSE;
		synth->currentlyPlayingReversed = true;
		clipCase("reversed", synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_OSC_A_VOLUME), synth, false);
		synth->sequenceDirectionMode = SequenceDirection::FORWARD;
		synth->currentlyPlayingReversed = false;
	}
	else {
		std::fprintf(io.out, "case reversed none\n");
	}

	if (synth != nullptr) {
		ModelStackWithAutoParam* lane = synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_LPF_RESONANCE);
		const int32_t len = synth->loopLength();
		std::fprintf(io.out, "case latch len=%ld\n", (long)len);
		deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), 0, 100000000, false);
		deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), len / 2, 700000000, true);
		deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), len * 3 / 4, -200000000, true);
		AudioEngine::audioSampleTimer += 100;
		lane->autoParam->setCurrentValueInResponseToUserInput(500000000, deluge::bridge::target_of(*lane, std::nullopt),
		                                                      deluge::project::WhileRecording::Record, true, len / 8,
		                                                      true, false);
		renderBlockStart();
		dumpParam("after-record", lane);
		const int32_t positions[] = {len / 4, len / 2, len * 5 / 8, len * 3 / 4, len - 1};
		const uint32_t undoBefore = renderUndoCallsNow();
		tickLatch(lane, positions, false, synth->lastProcessedPos);
		// The latch keeps its own undo snapshot on the render for now: the probe sees it.
		std::fprintf(io.err, "latch: render undo calls %u\n", static_cast<unsigned>(renderUndoCallsNow() - undoBefore));
		actionLogger.closeAction(ActionType::RECORD);
		actionLogger.revert(BEFORE, false, false);
		dumpParam("after-undo", lane);
		actionLogger.revert(AFTER, false, false);
		dumpParam("after-redo", lane);
	}
	else {
		std::fprintf(io.out, "case latch none\n");
	}
	if (synth != nullptr) {
		burstCase(synth, synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_PITCH_ADJUST));
		queuedUndoCase(synth, synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_PITCH_ADJUST));
		regionWhileRecordingCase(synth, synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_HPF_FREQ));
		lengthWhileRecordingCase(synth, synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_HPF_RESONANCE));
		overriddenAtRecordStartCase(synth, synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_OSC_B_VOLUME));
		playbackHandler.recording = RecordingMode::NORMAL;
		deleteWhileRecordingCase(synth, synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_OSC_A_PHASE_WIDTH));
		pasteWhileRecordingCase(synth, synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_OSC_B_PHASE_WIDTH));
		shiftWhileRecordingCase(synth, synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_LPF_MORPH));
		halveWhileRecordingCase(synth, synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_HPF_MORPH));
		regionOutsideEditCase(synth, synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_NOISE_VOLUME));
		baseWhileOverridingCase(synth, synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_FOLD));
		renderTakeEndCase(synth, synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_PAN));
		undoWhileOverridingCase(synth, synthStack(synth)->getPatchedAutoParamFromId(params::LOCAL_OSC_A_PITCH_ADJUST));
	}
	playbackHandler.recording = RecordingMode::ARRANGEMENT;
}

int param_record_diff_main(int argc, char** argv, Io driverIo) {
	io = driverIo;
	if (argc < 2) {
		std::fprintf(io.err, "usage: %s <song.XML>\n", argv[0]);
		return 2;
	}

	FILE* f = fopen(argv[1], "rb");
	if (!f) {
		std::fprintf(io.err, "cannot open %s\n", argv[1]);
		return 2;
	}
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	char* xml = (char*)malloc(sz + 1);
	if (fread(xml, 1, sz, f) != (size_t)sz) {
		std::fprintf(io.err, "read error\n");
		return 2;
	}
	xml[sz] = 0;
	fclose(f);

	Error loadErr = Error::NONE;
	Song* song = load_song(xml, sz, deluge::storage::formatOfPath(argv[1]), &loadErr);
	if (!song) {
		std::fprintf(io.err, "load error %d\n", (int)loadErr);
		return 1;
	}

	// --- Drive the recording gate deterministically -------------------------------------------------------
	// RecordingMode::ARRANGEMENT makes Song::isPlayingAutomationNow() true AND satisfies `recording != OFF`;
	// armedForRecording defaults true on the TimelineCounter (the Song). Internal clock active + no count-in.
	playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
	playbackHandler.recording = RecordingMode::ARRANGEMENT;
	playbackHandler.ticksLeftInCountIn = 0;
	currentlyActioningSwungTickOrResettingPlayPos =
	    true; // suppress expectEvent()'s scheduleSwungTick (no RT scheduler)
	AudioEngine::audioSampleTimer = 0;

	// Build the song-global unpatched-param ModelStackWithAutoParam via the engine's own helper.
	alignas(ModelStackWithAutoParam) char msMem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithThreeMainThings* ms3 = song->setupModelStackWithSongAsTimelineCounter(msMem);
	ModelStackWithAutoParam* msap = ms3->getUnpatchedAutoParamFromId(params::UNPATCHED_VOLUME);
	if (!msap || !msap->autoParam) {
		std::fprintf(io.err, "could not build ModelStackWithAutoParam for UNPATCHED_VOLUME\n");
		return 3;
	}
	AutoParam& ap = *msap->autoParam;

	// The song-global param's node store is resolved through the id-addressable project tree
	// (Song::resolveParam by ParamAddress), not the engine fallback. resolveParam must return the SAME lane doc()
	// returns, and it must be non-null (i.e. the addressed path is actually live, not silently falling back).
	{
		deluge::project::ParamAddress addr = deluge::bridge::addressOf(
		    deluge::project::OwnerId::song(), msap->paramCollection->getParamKind(), params::UNPATCHED_VOLUME);
		deluge::project::DocAutoParam* viaAddress = song->project.resolve_param(addr, deluge::edits::recorder());
		if (viaAddress == nullptr || viaAddress != msap->doc()) {
			std::fprintf(io.err, "S1 FAIL: song-global not id-addressed (resolveParam=%p doc=%p)\n", (void*)viaAddress,
			             (void*)msap->doc());
			return 3;
		}
	}

	std::fprintf(io.out, "# param_record_diff: %s\n", argv[1]);
	dumpParam("initial", msap);

	// Capture the pre-record state (empty nodes + initial value) for the undo test below. AutoParamState is the
	// state an undo swaps in; automation::swap_state swaps it with the live param.
	AutoParamState undoState;
	undoState.value = deluge::players::shownValue(*msap);
	undoState.clip_offset = msap->doc()->clip_offset;

	const uint32_t undoBefore = renderUndoCallsNow();
	const uint32_t growthsBefore = renderNodeGrowthsNow();
	// The song's set plays from its track player while the arrangement records, as on the device: the latch the script
	// takes is the player's (a set no player plays has no transient state)
	deluge::players::playBlock(*song);
	const int32_t baseBefore = base_of(*msap);
	recordScript(msap, 0, false);
	probeFailed |= renderLoggedUndo(undoBefore, "song-global");
	probeFailed |= renderGrewNodes(growthsBefore, "song-global");
	dumpParam("after-record", msap);

	// The take leaves the clip value under the automation it records, and plays the last value recorded. To stderr so
	// the stdout baseline is unaffected.
	if (!leftClipValue(*msap, baseBefore)) {
		std::fprintf(io.err, "PHASE1 FAIL: store base=%ld (was %ld), played %ld after recording\n",
		             (long)base_of(*msap), (long)baseBefore, (long)deluge::players::shownValue(*msap));
		return 3;
	}

	// Undo (swap_state with the pre-record state) must revert to empty/initial; redo (swap again) must restore
	// the recorded automation exactly — exercising automation::swap_state's node/value swap on the DOM store.
	const deluge::bridge::LaneTarget lane = deluge::bridge::target_of(*msap, std::nullopt);
	{
		const deluge::project::LaneWriteScope undo{deluge::project::LaneWrite::Undo};
		deluge::automation::swap_state(lane, &undoState);
	}
	dumpParam("after-undo", msap);
	{
		const deluge::project::LaneWriteScope undo{deluge::project::LaneWrite::Undo};
		deluge::automation::swap_state(lane, &undoState);
	}
	dumpParam("after-redo", msap);

	// Persistence: save the song and reload it; the recorded automation must survive the DOM serialization
	// round-trip. Re-fetch the param from the fresh Song and dump it.
	dumpAfterSaveReload(song);
	deluge::test::make_current(
	    song); // the reload made the copy current; the cases below record into, and undo against, this one
	// The undo and redo ended the lane's take: as before the app's next job, the lane still overriding is copied again
	deluge::modulation::commitBeforeJob(*currentSong);

	// The song param, still latched from the script, drifts back across its nodes as the arrangement plays on.
	std::fprintf(io.out, "case arranger-latch\n");
	arrangement.playbackStartedAtPos = 0;
	std::vector<int32_t> positions;
	for (const deluge::project::RelativeParamNode& node : msap->doc()->nodes()) {
		if (node.pos != 0) {
			positions.push_back(node.pos);
		}
	}
	for (int32_t pos : positions) {
		playbackHandler.lastSwungTickActioned = pos;
		AudioEngine::audioSampleTimer += 2000;
		deluge::memory::noteRenderBlock(true);
		stepLane(msap, false);
		deluge::memory::noteRenderBlock(false);
		deluge::modulation::commitBeforeJob(*currentSong);
		char label[32];
		snprintf(label, sizeof label, "tick %ld", (long)pos);
		dumpParam(label, msap);
	}

	clipCases(song);
#if ALPHA_OR_BETA_VERSION
	// Recording included, a take the render ends among it (renderTakeEndCase): the render writes only its own copies
	// of the lanes it records, reads no model lane, and logs no undo.
	const struct {
		uint32_t count;
		const char* what;
	} renderTouches[] = {
	    {deluge::modulation::renderUnpublishedReads, "read a model lane"},
	    {deluge::modulation::renderModelWrites, "wrote a model lane"},
	    {deluge::modulation::renderUndoCalls, "logged undo"},
	    {deluge::modulation::latchWritesWithoutCopy, "latched a lane that had no working copy"},
	};
	for (const auto& touch : renderTouches) {
		if (touch.count != 0) {
			std::fprintf(io.err, "the render %s %u time(s)\n", touch.what, static_cast<unsigned>(touch.count));
			probeFailed = true;
		}
	}
#endif
	if (probeFailed) {
		return 3;
	}

	free(xml);
	return 0;
}

} // namespace

DELUGE_DRIVER_SCENARIO(param_record_diff, param_record_diff_main)
