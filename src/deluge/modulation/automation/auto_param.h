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

#pragma once
#include "definitions_cxx.hpp"
#include "model/lane_change.h"
#include "modulation/action/action_type.h" // ActionType (used as a default-argument value below)
#include "modulation/params/param_node_vector.h"
#include "project/interpolation.h"    // deluge::project::Interpolation (a region write's join)
#include "project/lane_view.h"        // deluge::project::LaneView (the lane the render plays)
#include "project/param_automation.h" // deluge::project::DocAutoParam (held by value)
#include "project/param_edit.h"       // deluge::project::RegionWriteResult (projectRegionFromStore)
#include <cstdint>
#include <optional>

// model/action/action.h and storage/storage_manager.h are deliberately NOT included here: ActionType comes
// from the leaf modulation/action/action_type.h, while Action / Serializer / Deserializer appear only as
// method-parameter types below, so forward declarations suffice and the heavy includes live in
// auto_param.cpp. This keeps AutoParam (and the synth core, which reaches it via ParamSet) off model/ and
// storage/.
class InstrumentClip;
namespace deluge::project {
struct ParamNode;
}
using deluge::project::ParamNode;
class Action;
class Serializer;
class Deserializer;
class ParamCollection;
class Sound;
class CopiedParamAutomation;
class TimelineCounter;
class Clip;
class ModelStackWithAutoParam;
class Song;
namespace deluge::bridge {
struct LaneTarget;
}
namespace deluge::modulation {
struct RecordEvent;
void applyRecordEvents(::Song& song);
} // namespace deluge::modulation

// For backing up a snapshot
class AutoParamState {
public:
	ParamNodeVector nodes{};
	int32_t value{};       ///< the played value
	int64_t clip_offset{}; ///< the lane's offset from its owner's baseline (DocAutoParam::clip_offset)
	/// The node-state id the nodes had, where an undo record holds them: a swap gives the lane back that id, so a later
	/// record that left the lane at it still finds it (none: the lane keeps the fresh id the swap's write gives it).
	std::optional<deluge::project::NodeStateId> node_state;
};

struct StolenParamNodes;

/// @brief Whether @p lane is the stand-in the render reads for a lane nothing holds yet: it reads as unautomated, and
/// nothing may be written into it.
[[nodiscard]] bool isUnheldLane(const deluge::project::DocAutoParam& lane);

class AutoParam {
public:
	void init(deluge::project::DocAutoParam& doc);

	void setCurrentValueInResponseToUserInput(int32_t value, const deluge::bridge::LaneTarget& lane,
	                                          bool shouldLogAction = true, int32_t livePos = -1,
	                                          bool mayDeleteNodesInLinearRun = true, bool isMPE = false);
	/// @brief Model-first projection half of the scalar poke.
	///
	/// The persistent store `base` has already been written (ParamSnapshot::applyPatch); this tells the player
	/// and the interface, reproducing setCurrentValueInResponseToUserInput's non-recording scalar tail (the playing
	/// latch, the value posted to the player, notify) with the value taken from the store.
	///
	/// @param lane      The param's lane, resolved for this call.
	/// @param oldValue  The value before the edit.
	/// @param isPlaying Whether playback is running.
	void projectScalarFromStore(const deluge::bridge::LaneTarget& lane, int32_t oldValue, bool isPlaying);
	/// @brief Model-first projection half of the region poke, for every clock state.
	///
	/// The store (nodes and base) has already been written (ParamSnapshot::applyPatch's region kernel); this
	/// reproduces setValueForRegion's post-mutation tail: the value posted to the player (clock active, playhead in
	/// region) or the interface told (clock active, playhead outside), then notify. The branch is the one
	/// `result.currentValueEffect` names; the kernel decides it and this tail replays it.
	///
	/// @param lane            The param's lane, resolved for this call.
	/// @param oldValue        The value before the edit.
	/// @param automatedBefore Whether the param was automated before the edit.
	/// @param result          The region kernel's result.
	void projectRegionFromStore(const deluge::bridge::LaneTarget& lane, int32_t oldValue, bool automatedBefore,
	                            deluge::project::RegionWriteResult result);
	/// @brief Write @p value over [@p pos, @p pos + @p length), joined to the lane around it as @p interpolation says.
	void setValueForRegion(uint32_t pos, uint32_t length, int32_t value, const deluge::bridge::LaneTarget& lane,
	                       deluge::project::Interpolation interpolation, ActionType actionType = ActionType::NOTE_EDIT);
	/// @brief A region write (setValueForRegion with @p interpolation) where @p length is nonzero and the lane has a
	/// timeline, else the user's scalar write.
	void setValuePossiblyForRegion(int32_t value, const deluge::bridge::LaneTarget& lane, int32_t pos, int32_t length,
	                               deluge::project::Interpolation interpolation, bool mayDeleteNodesInLinearRun = true);
	int32_t getValueAtPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, bool reversed = false);
	void setPlayPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, bool reversed);
	/// @brief Take the lane's value at @p pos (a playhead move): the player playing the set is told, and a value other
	///        than @p before (what played) is notified with its values.
	void grabValueFromPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, int32_t before);
	void generateRepeats(deluge::project::DocAutoParam& doc, uint32_t oldLength, uint32_t newLength,
	                     bool shouldPingpong);
	/// @brief Reverse this param's automation in place (used when flattening a reversed clip on clone).
	///
	/// Moves the nodes out and rebuilds them reversed.
	///
	/// @param doc                         The param's node store.
	/// @param reverseDirectionWithLength  The loop length to reverse within.
	/// @throws deluge::exception::BAD_ALLOC if the node buffer cannot be re-grown.
	void flattenReverse(deluge::project::DocAutoParam& doc, int32_t reverseDirectionWithLength);
	void trimToLength(uint32_t newLength, Action* action, ModelStackWithAutoParam const* modelStack);
	/// @brief Delete the lane's automation. An automated lane keeps the value it showed (players::shownValue()) as its
	///        base, in the model and in a take's working copy, so its player and its unplayed readers agree on it.
	/// @param action       Where the undo step records the lane, its nodes taken; nullptr records nothing.
	/// @param modelStack   The lane.
	/// @param shouldNotify Whether an automated lane's change is notified here; a caller clearing a whole set notifies
	///                     itself.
	void deleteAutomation(Action* action, ModelStackWithAutoParam const* modelStack, bool shouldNotify = true);
	void deleteAutomationBasicForSetup(deluge::project::DocAutoParam& doc);
	/// @brief Write @p doc, its value @p value (what the set plays: the caller's shownValue), or @p valueForOverride's
	///        where the lane is automated and one is given.
	///        @p baseline is the one its nodes are offsets from.
	void writeToFile(deluge::project::DocAutoParam const& doc, int32_t baseline, Serializer& writer,
	                 bool writeAutomation, int32_t value, int32_t* valueForOverride = nullptr);
	/// @brief Read a lane's text into @p doc, its values held over @p baseline.
	Error readFromFile(deluge::project::DocAutoParam& doc, int32_t baseline, Deserializer& reader,
	                   int32_t readAutomationUpToPos);
	/// @brief Whether a lane that was automated (@p wasAutomatedBefore) or held @p valueBefore held other than
	///        @p neutralValue.
	static bool containedSomethingBefore(bool wasAutomatedBefore, uint32_t valueBefore, uint32_t neutralValue = 0);
	void shiftValues(deluge::project::DocAutoParam& doc, int32_t baseline, int32_t offset, int32_t played);
	void shiftHorizontally(deluge::project::DocAutoParam& doc, int32_t amount, int32_t effectiveLength);
	/// @brief Swap @p state (an undo record's value, base and nodes) with the lane's own, and notify.
	/// @param state The state to swap in; on return, the lane's previous state.
	/// @param lane  The param's lane, resolved for this call.
	void swapState(AutoParamState* state, const deluge::bridge::LaneTarget& lane);
	void copy(int32_t startPos, int32_t endPos, CopiedParamAutomation* copiedParamAutomation, bool isPatchCable,
	          ModelStackWithAutoParam const* modelStack);
	void paste(int32_t startPos, int32_t endPos, float scaleFactor, ModelStackWithAutoParam const* modelStack,
	           CopiedParamAutomation* copiedParamAutomation, bool isPatchCable);
	Error makeInterpolationGoodAgain(deluge::project::LaneFrame frame, deluge::project::DocAutoParam& doc,
	                                 int32_t clipLength, int32_t quantizationRShift);
	void transposeCCValuesToChannelPressureValues(deluge::project::LaneFrame frame, deluge::project::DocAutoParam& doc);
	void deleteTime(int32_t startPos, int32_t lengthToDelete, ModelStackWithAutoParam* modelStack);
	void insertTime(deluge::project::DocAutoParam& doc, int32_t pos, int32_t lengthToInsert);
	void appendParam(deluge::project::LaneFrame frame, deluge::project::DocAutoParam& doc,
	                 deluge::project::DocAutoParam const& srcDoc, int32_t oldLength,
	                 int32_t reverseThisRepeatWithLength, bool pingpongingGenerally);
	void nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop, Action* action,
	                                     ModelStackWithAutoParam const* modelStack);
	void stealNodes(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t regionLength, int32_t loopLength,
	                Action* action, StolenParamNodes* stolenNodeRecord = nullptr);
	void insertStolenNodes(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t regionLength,
	                       int32_t loopLength, Action* action, StolenParamNodes* stolenNodeRecord);
	void moveRegionHorizontally(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t length, int32_t offset,
	                            int32_t lengthBeforeLoop, Action* action);
	void deleteNodesWithinRegion(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t length);
	/// @brief Make sure the value of this AutoParam will be \p value at time \p pos.
	///
	/// If no node exists at the provided position, a new node will be created.
	///
	/// @param[in] pos Position to modify.
	/// @param[in] value Value to use.
	/// @param[in] shouldInterpolate Sets \ref "ParamNode::interpolated" on the created or modified node.
	///
	/// @return the index in to \ref nodes of the modified node.
	int32_t setNodeAtPos(deluge::project::LaneFrame frame, deluge::project::DocAutoParam& doc, int32_t pos,
	                     int32_t value, bool shouldInterpolate);
	int32_t homogenizeRegion(const deluge::bridge::LaneTarget& lane, int32_t startPos, int32_t length,
	                         int32_t startValue, bool interpolateLeftNode, bool interpolateRightNode,
	                         int32_t effectiveLength, bool reversed, int32_t posAtWhichClipWillCut = 2147483647);
	int32_t getDistanceToNextNode(ModelStackWithAutoParam const* modelStack, int32_t pos, bool reversed);
	void setCurrentValueWithNoReversionOrRecording(ModelStackWithAutoParam const* modelStack, int32_t value);

	/// @brief Write @p lane's base (the model's value), over @p baseline: edits, file reads, setup defaults.
	void setBase(deluge::project::DocAutoParam& lane, int32_t baseline, int32_t value) {
		deluge::project::set_base(lane, baseline, value);
	}

	inline bool isAutomated(const deluge::project::DocAutoParam& doc) { return std::ssize(doc.nodes()) != 0; }
	inline bool isAutomated(deluge::project::LaneView lane) { return !lane.empty(); }

	/// @brief Ready the lane for an override from now, after a value set by hand while it plays (the player holds the
	///        value for a moment before following the lane again): while recording, the latch may write the lane as it
	///        drifts back, so its working copy is made.
	/// @param lane This param's lane.
	void overrideFromNow(const deluge::bridge::LaneTarget& lane);

	// AutoParam holds no state: it is the node operations on a lane. Every operation receives a `DocAutoParam&`
	// resolved by the owner (ModelStackWithAutoParam::doc(), or a per-owner docForParam). The model owns all automation
	// node data; what plays (value, interpolation, override) lives only in players.

	/// @brief Write a value recorded while playing into @p lane: the live-record kernel, with what it decides from the
	/// lane's own nodes (whether the region's start interpolates, which node of a straight run to drop). The render's
	/// apply of a queued event (it reads only the lane's working copy); the interaction tier runs it only with the
	/// render excluded.
	static void writeRecordedValue(deluge::project::DocAutoParam& lane, const deluge::modulation::RecordEvent& event);
	static bool deleteRedundantNodeInLinearRun(deluge::project::LaneFrame frame, deluge::project::DocAutoParam& doc,
	                                           int32_t lastNodeInRunI, int32_t effectiveLength,
	                                           bool mayLoopAroundBackToEnd = true);
};
