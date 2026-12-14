/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#include "modulation/automation/auto_param.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/params/param_behaviour.h"
#include "project/automation_codec.h"
#include "project/lane_write_scope.h"

#include "definitions_cxx.hpp"
#include "dsp/core/fixed_point.h"
#include "io/debug/log.h"
#include "libdeluge/system.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/param_address_for.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/lane_target.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/automation/copied_param_automation.h"
#include "modulation/automation/record_events.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_node.h"
#include "modulation/params/param_set.h"
#include "playback/mode/playback_mode.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "playback/playhead_checks.h"
#include "playback/recording_pass.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/binding.h"
#include "processing/players/player_block.h"
#include "processing/players/player_commands.h"
#include "processing/players/playing_value.h"
#include "project/edit_guard.h"
#include "project/lane_play.h"
#include "project/param_automation.h"
#include "project/param_edit.h" // the DOM kernels the engine edit ops forward to
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"
#include "util/exceptions.h"
#include "util/functions.h"
#include "util/notify.h"
#include "util/structural_edit_probe.h"
#include <algorithm>
#include <cstdint>
#include <math.h>
#include <string>
#include <utility>

#define TIME_TO_INTERPOLATE_WITHIN 6615 // 150ms

namespace {
/// The lane the render reads for a param nothing holds yet: no nodes, so it plays as unautomated. Constant-initialised,
/// so the render never runs a first-use guard to reach it.
constinit deluge::project::DocAutoParam g_unheldLane{};
} // namespace

namespace {
/// @brief The interaction tier's lane, checked against the render's lookup: the render must read the same lane, or a
/// playing edit would be missed.
deluge::project::DocAutoParam* sameAsRender([[maybe_unused]] ParamCollection& collection,
                                            [[maybe_unused]] int32_t paramId, deluge::project::DocAutoParam* lane) {
#if ALPHA_OR_BETA_VERSION
	if (lane != nullptr && collection.findDocParamForKey(paramId) != lane) {
		deluge::modulation::laneSplits++;
	}
#endif
	return lane;
}
} // namespace

// The DOM node store is resolved from the owner, by paramId; no engine object holds node storage. On the interaction
// tier every saved owner (song / audio clip / synth-kit clip-level / per-drum / expression / patch cables / MIDI CC)
// resolves via a stable `ParamAddress` in the project tree (`Song::resolveParam`); `deluge::edits::addressFor` builds
// that address from this ModelStack (the owner classification is shared with the Edit substrate). The engine fallback
// below serves only an unaddressable owner, whose nodes live in the engine collection's own store; it returns the same
// store the address would. The render resolves through the collection alone (`findDocParamForKey()`), which is the same
// storage an address resolves to.
namespace {
/// @brief The lane the render reads for param @p paramId of @p collection: where the collection keeps it, or the unheld
/// lane. It builds no address and reads no tree map.
deluge::project::DocAutoParam* renderLane(ParamCollection& collection, int32_t paramId) {
	deluge::modulation::noteRenderModelRead();
	if (deluge::project::DocAutoParam* own = collection.findDocParamForKey(paramId)) {
		return own;
	}
#if ALPHA_OR_BETA_VERSION
	// A write here would reach every lane nothing holds: counted, and undone.
	if (!g_unheldLane.nodes().empty() || g_unheldLane.clip_offset != 0) {
		deluge::modulation::unheldLaneWrites++;
		g_unheldLane.write_nodes().clear();
		g_unheldLane.clip_offset = 0;
	}
#endif
	return &g_unheldLane;
}

/// @brief Whether a lane read takes the render's path: on the render, or in a playhead move on the interaction tier,
/// which holds the render off and must not relocate or allocate.
bool readsAsRender() {
	return deluge::memory::onRenderTier() || deluge::playback::MoveEffects::collecting();
}
} // namespace

deluge::project::DocAutoParam* ModelStackWithAutoParam::doc() const {
	if (readsAsRender()) {
		return renderLane(*paramCollection, paramId);
	}
	return deluge::bridge::doc_of(deluge::bridge::target_of(*this, std::nullopt));
}

// bridge::doc_of lives with the store's tier rule and the unheld lane it shares with doc().
deluge::project::DocAutoParam* deluge::bridge::doc_of(const LaneTarget& lane) {
	// The render reads a lane where its collection keeps it: the tree's block once the owner is relocated, the
	// collection's own store before that (and always, for an MPE note row's lanes). Only the interaction tier
	// relocates or changes that storage, each change in a section, so a lookup there never sees one half made. A lane
	// nothing holds yet reads as unautomated, and nothing writes it.
	ParamCollection& collection = *lane.collection;
	if (readsAsRender()) {
		return renderLane(collection, lane.param_id);
	}
	// Every interaction-tier access to a lane may be a write: its collection republishes at the next publish point if
	// the lane changed.
	deluge::modulation::markLanesChanged(collection);
	if (std::optional<deluge::project::ParamAddress> address = address_of(lane)) {
		if (deluge::project::DocAutoParam* resolved = lane.song->project.resolveParam(*address)) {
			return sameAsRender(collection, lane.param_id, resolved);
		}
	}
	// The owner's store isn't in the project tree yet (an owner made after load, whose collection is touched for the
	// first time): relocate it there, as load does, so it id-resolves like a saved owner. After this, every real owner
	// resolves through the project tree; the collection fallback below is dead for them, surviving only as a
	// non-bricking net for genuinely unclassifiable owners (e.g. non-Sound drums).
	if (deluge::project::DocAutoParam* relocated = deluge::edits::relocateAndResolve(lane)) {
		return sameAsRender(collection, lane.param_id, relocated);
	}
#if ALPHA_OR_BETA_VERSION
	// Lazy relocation id-addresses every real owner, so this fallback is expected to be dead. Tally each hit
	// (deluge::edits::docFallbackHits) and log the first (kind = the param collection's kind) so on-device smoke and
	// the host totality harness can confirm nothing residual reaches it. Not a FREEZE: a genuinely unclassifiable
	// owner (e.g. a non-Sound drum) may legitimately land here, and bricking on it is unacceptable.
	// Count as a real fallback only when the collection is on engine-inline storage. A tree-bound MIDI/cable
	// collection reaching docParamForId is legitimate lazy create-on-demand into the bound tree vector (a cc/cable
	// not yet mirrored), not an engine fallback, so it does not count against the totality gate.
	if (!collection.domStoreIsExternal() && deluge::edits::docFallbackHits++ == 0) {
		D_PRINTLN("doc() engine fallback hit (kind=%d) — an owner is not id-addressed",
		          static_cast<int32_t>(collection.getParamKind()));
	}
#endif
	return collection.docParamForId(lane.param_id);
}

deluge::project::LaneView ModelStackWithAutoParam::laneView() const {
	if (deluge::memory::onRenderTier()) {
		return paramCollection->playedLane(paramId);
	}
	return deluge::project::LaneView::of(*doc(), paramCollection->baselineOf(paramId), paramCollection->paramRange());
}

bool isUnheldLane(const deluge::project::DocAutoParam& lane) {
	return &lane == &g_unheldLane;
}

void AutoParam::init(deluge::project::DocAutoParam& doc) {
	doc.write_nodes().init();
}

void AutoParam::setCurrentValueWithNoReversionOrRecording(ModelStackWithAutoParam const* modelStack, int32_t value) {
	deluge::automation::set_current_value_no_reversion(deluge::bridge::target_of(*modelStack, std::nullopt), value);
}

void AutoParam::writeRecordedValue(deluge::project::DocAutoParam& lane, const deluge::modulation::RecordEvent& event) {
	auto& nodesRef = lane.nodes();
	const int32_t livePos = event.livePos;
	const int32_t effectiveLength = event.effectiveLength;
	const bool reversed = event.reversed;
	const uint32_t timePerInternalTick = event.timePerInternalTick;

	// Since May 2020, we don't interpolate the start of the region if there was not another node just before it.
	// Perhaps in a perfect world, we'd also consider how different the new value is from the old value, and maybe even
	// insert a note to interpolate from.
	bool shouldInterpolateRegionStart = false;

	if (!reversed && std::ssize(nodesRef)) { // Yeah turns out we just don't need the result from this if we're
		// reversed. RIP the work I put into making this code reverse-compatible.
		// The old GREATER_OR_EQUAL/LESS comparison arg was literally an offset added to the lower bound
		int32_t prevNodeI = nodesRef.firstAtOrAfter(livePos + (int32_t)reversed) - (reversed ? 0 : 1);
		if (prevNodeI >= 0 && prevNodeI < std::ssize(nodesRef)) { // If there was a Node before livePos...
investigatePrevNode:
			const deluge::project::RelativeParamNode* prevNode = &nodesRef[prevNodeI];
			int32_t ticksAgo = livePos - prevNode->pos;
			if (reversed) {
				ticksAgo = -ticksAgo;
			}
			if (ticksAgo <= 0) {
				ticksAgo += effectiveLength;
			}
			shouldInterpolateRegionStart = (ticksAgo * timePerInternalTick < TIME_TO_INTERPOLATE_WITHIN);
		}
		else { // Or if there was no Node before livePos...

			int32_t timeSinceLoopPoint = livePos;
			if (reversed) {
				timeSinceLoopPoint = effectiveLength - timeSinceLoopPoint;
			}

			// If livePos was close enough to 0 that we need to look at wrapped Nodes back around on the right...
			if (timeSinceLoopPoint * timePerInternalTick < TIME_TO_INTERPOLATE_WITHIN) {
				prevNodeI = reversed ? 0 : (std::ssize(nodesRef) - 1);
				goto investigatePrevNode;
			}
		}
	}

	// The recordLiveValue kernel makes the node mutation: setNodeAtPos for the MPE / zero-clear shortcut, else
	// homogenizeRegion plus the reversed further-right-node fixup, then the base.
	if (!event.mpe && event.ticksToClear != 0) {
		deluge::automation::freeze_on_rejected_region(lane, livePos, event.ticksToClear, reversed,
		                                              event.posAtWhichPlaybackWillCut);
	}
	int32_t leftI =
	    deluge::project::recordLiveValue({.baseline = event.baseline}, lane, livePos, event.value, event.ticksToClear,
	                                     event.mpe, reversed || shouldInterpolateRegionStart, effectiveLength, reversed,
	                                     event.recordingLinearly, event.posAtWhichPlaybackWillCut);
	if (leftI == -1) {
		return;
	}

	// Now that we've definitely left any previous nodes alone, see if they form a linear run and we can delete some
	// of them?
	if (event.deleteLinearRun && std::ssize(nodesRef) >= 3) {
		int32_t prevI = leftI - 1;
		if (prevI == -1) {
			if (!event.backtrackingCouldLoopBack) {
				goto skipThat;
			}
			prevI = std::ssize(nodesRef) - 1;
		}
		deleteRedundantNodeInLinearRun({.baseline = event.baseline}, lane, prevI, effectiveLength,
		                               event.backtrackingCouldLoopBack);

skipThat: {}
	}

#if ENABLE_SEQUENTIALITY_TESTS
	nodesRef.testSequentiality("ffff");
#endif

#if ALPHA_OR_BETA_VERSION
	if (!nodesRef.empty()) {
		const deluge::project::RelativeParamNode* rightmostNode = &nodesRef[std::ssize(nodesRef) - 1];
		if (rightmostNode->pos >= effectiveLength) {
			FREEZE_WITH_ERROR("llll");
		}
	}
#endif
}

bool AutoParam::deleteRedundantNodeInLinearRun(deluge::project::LaneFrame frame, deluge::project::DocAutoParam& doc,
                                               int32_t lastNodeInRunI, int32_t effectiveLength,
                                               bool mayLoopAroundBackToEnd) {
	return deluge::project::lane_play::delete_redundant_node_in_linear_run(frame, doc, lastNodeInRunI, effectiveLength,
	                                                                       mayLoopAroundBackToEnd);
}

void AutoParam::deleteAutomation(Action* action, ModelStackWithAutoParam const* modelStack, bool shouldNotify) {
	deluge::automation::delete_automation(deluge::bridge::target_of(*modelStack, std::nullopt), action, shouldNotify);
}

// Beware. As this will do no notifying, the caller must ensure that any required notification is done.
// I.e. a ParamSet must be notified if automation is deleted.
void AutoParam::deleteAutomationBasicForSetup(deluge::project::DocAutoParam& doc) {
	if (!doc.nodes().empty()) {
		doc.write_nodes().clear();
	}
}

void AutoParam::deleteNodesWithinRegion(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t length) {
	deluge::automation::delete_nodes_within_region(deluge::bridge::target_of(*modelStack, std::nullopt), pos, length,
	                                               modelStack->getLoopLength());
}

int32_t AutoParam::setNodeAtPos(deluge::project::LaneFrame frame, deluge::project::DocAutoParam& doc, int32_t pos,
                                int32_t value, bool shouldInterpolate) {
	// Forward the node mutation to the DOM kernel. The kernel is infallible on this container (index-based insert),
	// so it never returns -1.
	return deluge::project::setNodeAtPos(frame, doc, pos, value, shouldInterpolate);
}

int32_t AutoParam::getValueAtPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, bool reversed) {
	return deluge::automation::value_at_pos(deluge::bridge::target_of(*modelStack, std::nullopt), pos,
	                                        modelStack->getLoopLength(), reversed);
}

void AutoParam::grabValueFromPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, int32_t before) {
	deluge::automation::grab_value_from_pos(deluge::bridge::target_of(*modelStack, std::nullopt), pos,
	                                        modelStack->getLoopLength(), before);
}

void AutoParam::setPlayPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, bool reversed) {
	deluge::automation::set_play_pos(deluge::bridge::target_of(*modelStack, std::nullopt), pos,
	                                 modelStack->getLoopLength(), reversed);
}

void AutoParam::flattenReverse(deluge::project::DocAutoParam& doc, int32_t reverseDirectionWithLength) {
	deluge::project::flattenReverse(doc, reverseDirectionWithLength); // forwards to the DOM kernel
}

// Wait, surely this should be undoable?
void AutoParam::generateRepeats(deluge::project::DocAutoParam& doc, uint32_t oldLength, uint32_t newLength,
                                bool shouldPingpong) {
	deluge::project::generateRepeats(doc, oldLength, newLength, shouldPingpong); // forwards to the DOM kernel
}

void AutoParam::appendParam(deluge::project::LaneFrame frame, deluge::project::DocAutoParam& doc,
                            deluge::project::DocAutoParam const& srcDoc, int32_t oldLength,
                            int32_t reverseThisRepeatWithLength, bool pingpongingGenerally) {
	// Forward to the DOM kernel; the source param's nodes come from its DocAutoParam handle.
	deluge::project::appendParam(frame, doc, srcDoc, oldLength, reverseThisRepeatWithLength, pingpongingGenerally);
}

void AutoParam::trimToLength(uint32_t newLength, Action* action, ModelStackWithAutoParam const* modelStack) {
	deluge::automation::trim_to_length(deluge::bridge::target_of(*modelStack, std::nullopt), newLength, action,
	                                   modelStack->getLoopLength());
}

void AutoParam::writeToFile(deluge::project::DocAutoParam const& doc, int32_t baseline, Serializer& writer,
                            bool writeAutomation, int32_t value, int32_t* valueForOverride) {
	char buffer[9];

	writer.write("0x");

	int32_t valueNow = (valueForOverride && isAutomated(doc)) ? *valueForOverride : value;

	intToHex(valueNow, buffer);
	writer.write(buffer);

	if (writeAutomation) {

		for (int32_t i = 0; i < std::ssize(doc.nodes()); i++) {
			const deluge::project::RelativeParamNode* thisNode = &doc.nodes()[i];
			// Written outright: the node's value over its owner's baseline
			intToHex(deluge::project::clamp_to(deluge::project::kFullRange,
			                                   deluge::project::node_value(baseline, doc, *thisNode)),
			         buffer);
			writer.write(buffer);

			uint32_t pos = thisNode->pos;
			if (thisNode->interpolated()) {
				pos |= ((uint32_t)1 << 31);
			}
			intToHex(pos, buffer);
			writer.write(buffer);
		}
	}
}

// Returns error code.
// If you're gonna call this, you probably need to tell the ParamSet that this Param has automation now, if it does.
// Or, to make things easier, you should just call the ParamSet instead, if possible.
Error AutoParam::readFromFile(deluge::project::DocAutoParam& doc, int32_t baseline, Deserializer& reader,
                              int32_t readAutomationUpToPos) {
	const deluge::project::LaneWriteScope load_scope{deluge::project::LaneWrite::Load}; // a read: no history holds it

	// Each read first deletes any automation the lane holds, because sometimes, due to that annoying support I have
	// to do for late-2016 files, we'll be overwriting a cloned ParamManager, which might have had automation.

	// The value as the model reads it; its nodes then join this lane's store in order. The text and the lane come
	// from the heap, which throws when it is full.
	try {
		// A song saving param layers saves a lane as its offset and its nodes' offsets, which it holds as they are
		if (const deluge::storage::ValueTreeDeserializer* tree = reader.asTreeReader();
		    tree != nullptr && tree->currentValue() != nullptr && tree->currentValue()->isMap()) {
			deleteAutomationBasicForSetup(doc);
			auto read = deluge::project::decode_layered_lane(*tree->currentValue(), readAutomationUpToPos);
			if (!read) {
				return read.error() == deluge::project::AutomationError::OutOfMemory ? Error::INSUFFICIENT_RAM
				                                                                     : Error::NONE;
			}
			// The file's nodes are offsets from the clip value; the lane keeps its own kind (tempo's are absolute)
			const bool absolute = doc.absolute_nodes;
			doc.absolute_nodes = false;
			doc.clip_offset = read->clip_offset;
			(void)doc.write_nodes().reserveExtra(
			    static_cast<int32_t>(read->write_nodes().size())); // a failure shows at the insert
			for (const deluge::project::RelativeParamNode& node : read->nodes()) {
				const int32_t i = doc.write_nodes().insertSorted(node.pos, true).value_or(-1);
				if (i == -1) {
					doc.absolute_nodes = absolute;
					return Error::INSUFFICIENT_RAM;
				}
				doc.write_nodes()[i].set_offset(node.offset());
				doc.write_nodes()[i].set_interpolated(node.interpolated());
			}
			deluge::project::set_absolute_nodes(doc, baseline, absolute);
			return Error::NONE;
		}
		std::string text;
		if (reader.readTagOrAttributeValueString(text) != Error::NONE) {
			deleteAutomationBasicForSetup(doc);
			return Error::NONE;
		}
		// #5425's string: its clip value (over baseline 0) and its nodes' offsets from it. One it cannot read leaves
		// the lane as it was.
		if (deluge::project::is_layered_string(text)) {
			auto layered = deluge::project::decode_layered_string(text, readAutomationUpToPos);
			if (!layered) {
				return layered.error() == deluge::project::LayeredStringError::OutOfMemory ? Error::INSUFFICIENT_RAM
				                                                                           : Error::NONE;
			}
			deleteAutomationBasicForSetup(doc);
			// The string's nodes are offsets from its clip value; the lane keeps its own kind (tempo's are absolute)
			const bool absolute = doc.absolute_nodes;
			doc.absolute_nodes = false;
			doc.clip_offset = deluge::project::add_saturating(layered->clip_value, -int64_t{baseline});
			doc.write_nodes() = std::move(layered->nodes);
			deluge::project::set_absolute_nodes(doc, baseline, absolute);
			return Error::NONE;
		}
		deleteAutomationBasicForSetup(doc);
		const auto read = deluge::project::decode_automation(text, readAutomationUpToPos);
		if (!read) {
			return read.error() == deluge::project::AutomationError::OutOfMemory ? Error::INSUFFICIENT_RAM
			                                                                     : Error::NONE;
		}
		// The read lane is over baseline 0; its values join this lane over its owner's
		setBase(doc, baseline, deluge::project::base_value(0, *read));
		deluge::project::ParamNodeVector& nodes = doc.write_nodes();
		(void)nodes.reserveExtra(static_cast<int32_t>(read->nodes().size())); // a failure shows at the insert
		for (const deluge::project::RelativeParamNode& node : read->nodes()) {
			const int32_t i = nodes.insertSorted(node.pos, true).value_or(-1);
			if (i == -1) {
				return Error::INSUFFICIENT_RAM;
			}
			nodes[i].set_interpolated(node.interpolated());
			deluge::project::set_node_value(baseline, doc, nodes[i], deluge::project::node_value(0, *read, node));
		}
	} catch (deluge::exception&) {
		return Error::INSUFFICIENT_RAM;
	}
	return Error::NONE;
}

bool AutoParam::containedSomethingBefore(bool wasAutomatedBefore, uint32_t valueBefore, uint32_t neutralValue) {
	return (wasAutomatedBefore || valueBefore != neutralValue);
}

// The kernel works on the lane's base. The legacy instrument runs it on what the param plays now, so the played value
// becomes the base first.
void AutoParam::shiftValues(deluge::project::DocAutoParam& doc, int32_t baseline, int32_t offset, int32_t played) {
	deluge::project::set_base(doc, baseline, played);
	deluge::project::shiftValues(doc, offset);
}

void AutoParam::shiftHorizontally(deluge::project::DocAutoParam& doc, int32_t amount, int32_t effectiveLength) {
	deluge::project::shiftHorizontally(doc, amount, effectiveLength); // forwards to the DOM kernel
}

void AutoParam::paste(int32_t startPos, int32_t endPos, float scaleFactor, ModelStackWithAutoParam const* modelStack,
                      CopiedParamAutomation* copiedParamAutomation, bool isPatchCable) {
	deluge::automation::paste(deluge::bridge::target_of(*modelStack, std::nullopt), startPos, endPos, scaleFactor,
	                          copiedParamAutomation, isPatchCable, modelStack->getLoopLength());
}

void AutoParam::copy(int32_t startPos, int32_t endPos, CopiedParamAutomation* copiedParamAutomation, bool isPatchCable,
                     ModelStackWithAutoParam const* modelStack) {
	deluge::automation::copy(deluge::bridge::target_of(*modelStack, std::nullopt), startPos, endPos,
	                         copiedParamAutomation, isPatchCable, modelStack->getLoopLength());
}

// For MIDI CCs, which prior to V2.0 did interpolation.
// And MIDI pitch bend, which prior to V3.2 did interpolation.
// Returns error code.
// quantizationRShift would be 25 for 7-bit CC values (cos 32 - 25 == 7).
// Or it'd ideally be 18 for 14-bit pitch bend data, but that'd be a bit overkill.
Error AutoParam::makeInterpolationGoodAgain(deluge::project::LaneFrame frame, deluge::project::DocAutoParam& doc,
                                            int32_t clipLength, int32_t quantizationRShift) {
	// Forward to the DOM kernel; it returns false only on the INSUFFICIENT_RAM path.
	return deluge::project::makeInterpolationGoodAgain(frame, doc, clipLength, quantizationRShift)
	           ? Error::NONE
	           : Error::INSUFFICIENT_RAM;
}

void AutoParam::transposeCCValuesToChannelPressureValues(deluge::project::LaneFrame frame,
                                                         deluge::project::DocAutoParam& doc) {
	// just read: the base is what the file held
	deluge::project::transposeCCValuesToChannelPressure(frame, doc);
}

void AutoParam::deleteTime(int32_t startPos, int32_t lengthToDelete, ModelStackWithAutoParam* modelStack) {
	deluge::automation::delete_time(deluge::bridge::target_of(*modelStack, std::nullopt), startPos, lengthToDelete,
	                                modelStack->getLoopLength());
}

/// this is used in arranger view to insert time between automation nodes (shift + <>)
void AutoParam::insertTime(deluge::project::DocAutoParam& doc, int32_t pos, int32_t lengthToInsert) {
	deluge::project::insertTime(doc, pos, lengthToInsert); // forwards to the DOM kernel
}

void AutoParam::moveRegionHorizontally(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t length,
                                       int32_t offset, int32_t lengthBeforeLoop, Action* action) {
	deluge::automation::move_region_horizontally(deluge::bridge::target_of(*modelStack, std::nullopt), pos, length,
	                                             offset, lengthBeforeLoop, action);
}

void AutoParam::nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop, Action* action,
                                                ModelStackWithAutoParam const* modelStack) {
	deluge::automation::nudge_non_interpolating_nodes_at_pos(deluge::bridge::target_of(*modelStack, std::nullopt), pos,
	                                                         offset, lengthBeforeLoop, action);
}

void AutoParam::stealNodes(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t regionLength,
                           int32_t loopLength, Action* action, StolenParamNodes* stolenNodeRecord) {
	deluge::automation::steal_nodes(deluge::bridge::target_of(*modelStack, std::nullopt), pos, regionLength, loopLength,
	                                action, stolenNodeRecord);
}

void AutoParam::insertStolenNodes(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t regionLength,
                                  int32_t loopLength, Action* action, StolenParamNodes* stolenNodeRecord) {
	deluge::automation::insert_stolen_nodes(deluge::bridge::target_of(*modelStack, std::nullopt), pos, regionLength,
	                                        loopLength, action, stolenNodeRecord);
}

int32_t AutoParam::getDistanceToNextNode(ModelStackWithAutoParam const* modelStack, int32_t pos, bool reversed) {
	return deluge::automation::distance_to_next_node(deluge::bridge::target_of(*modelStack, std::nullopt), pos,
	                                                 modelStack->getLoopLength(), reversed);
}

/*
    for (int32_t i = 0; i < std::ssize(nodes); i++) {
        ParamNode* thisNode = &nodes[i];

    }
 */

void AutoParam::setCurrentValueInResponseToUserInput(int32_t value, const deluge::bridge::LaneTarget& lane,
                                                     bool shouldLogAction, int32_t livePos,
                                                     bool mayDeleteNodesInLinearRun, bool isMPE) {
	deluge::automation::set_current_value_from_user(lane, value, shouldLogAction, livePos, mayDeleteNodesInLinearRun,
	                                                isMPE);
}

void AutoParam::projectScalarFromStore(const deluge::bridge::LaneTarget& lane, int32_t oldValue, bool isPlaying) {
	deluge::automation::project_scalar_from_store(lane, oldValue, isPlaying);
}

void AutoParam::projectRegionFromStore(const deluge::bridge::LaneTarget& lane, int32_t oldValue, bool automatedBefore,
                                       deluge::project::RegionWriteResult result) {
	deluge::automation::project_region_from_store(lane, oldValue, automatedBefore, result);
}

void AutoParam::setValueForRegion(uint32_t pos, uint32_t length, int32_t value, const deluge::bridge::LaneTarget& lane,
                                  deluge::project::Interpolation interpolation, ActionType actionType) {
	deluge::automation::set_value_for_region(lane, pos, length, value, interpolation, actionType);
}

void AutoParam::setValuePossiblyForRegion(int32_t value, const deluge::bridge::LaneTarget& lane, int32_t pos,
                                          int32_t length, deluge::project::Interpolation interpolation,
                                          bool mayDeleteNodesInLinearRun) {
	deluge::automation::set_value_possibly_for_region(lane, value, pos, length, interpolation,
	                                                  mayDeleteNodesInLinearRun);
}

int32_t AutoParam::homogenizeRegion(const deluge::bridge::LaneTarget& lane, int32_t startPos, int32_t length,
                                    int32_t startValue, bool interpolateLeftNode, bool interpolateRightNode,
                                    int32_t effectiveLength, bool reversed, int32_t posAtWhichClipWillCut) {
	return deluge::automation::homogenize_region(lane, startPos, length, startValue, interpolateLeftNode,
	                                             interpolateRightNode, effectiveLength, reversed,
	                                             posAtWhichClipWillCut);
}

void AutoParam::swapState(AutoParamState* state, const deluge::bridge::LaneTarget& lane) {
	const deluge::project::LaneWriteScope lane_scope{
	    deluge::project::LaneWrite::Undo}; // an undo record swapping its state in
	deluge::automation::swap_state(lane, state);
}

void AutoParam::overrideFromNow(const deluge::bridge::LaneTarget& lane) {
	deluge::automation::override_from_now(lane);
}
