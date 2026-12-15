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
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/matrix/matrix_driver.h"
#include "io/debug/log.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/automation/copied_param_automation.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_control.h"
#include "modulation/params/param_node.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include <algorithm>
#include <cstdint>
#include <math.h>

#define SAMPLES_TO_CLEAR_AFTER_RECORD 8820          // 200ms
#define SAMPLES_TO_IGNORE_AFTER_BEGIN_OVERRIDE 9200 // 200ms + a bit
#define TIME_TO_INTERPOLATE_WITHIN 6615             // 150ms

// These refer to how many samples to wait *after* the override length, which is specified above.
// And these only apply if we hit a non-interpolated node (which, remember, is all of them for MIDI CCs
#define UNINTERPOLATED_NODE_CANCELS_OVERRIDING_AFTER_SAMPLES                                                           \
	6630 // 150ms. Only seems to have an effect for MIDI, which is confusing me...

void AutoParam::copyOverridingFrom(AutoParam* otherParam) {
	if (otherParam->getOverridingTime() != 0u) {
		setOverridingTime(otherParam->getOverridingTime());
		resetInterpolationIncrement();
	}
	// A layered value can hold more than its playing value, e.g. after its baseline moved, or the automation over
	// it, past the range. Copy it whole, so a later edit bringing it back into range gives the same value as
	// the original.
	if (clipValue() == nullptr || otherParam->clipValue() == nullptr) {
		setCurrentValueBasicForSetup(otherParam->getCurrentValue());
		return;
	}
	int64_t offset = otherParam->getAutomationOffset();
	if (isAutomated()) {
		// A curve is relative to the clip value it plays over, so it takes the source's curve value against the
		// source's.
		setCurveValue(int64_t{otherParam->getNodeBase()} + offset - getNodeBase());
		return;
	}
	// The clip value takes the source's whole, with the source's automation over it, so it moves the same way as the
	// source's with a later baseline change, e.g. when the next repeat lacks the automation recorded into this one.
	// Automation applies over the clip value as it plays, clamped, so where the whole would play differently from the
	// source, e.g. automation lowering a value pushed past the range, the clamped value with the automation takes over.
	int64_t whole = otherParam->getUnclampedClipValue() + offset;
	int64_t playing = int64_t{otherParam->getNodeBase()} + offset;
	clipValue()->setUnclampedValue(ClipParamValue::resolve(whole) == ClipParamValue::resolve(playing) ? whole
	                                                                                                  : playing);
	clearAutomationOffset();
}

// This is mostly for "expression" params, which we frequently want to bump back to 0 - often when there is no
// automation, or when playback is stopped.
void AutoParam::setCurrentValueWithNoReversionOrRecording(ModelStackWithAutoParam const* modelStack, int32_t value) {
	int32_t old_value = getCurrentValue();
	setLiveValue(value, modelStack);
	bool automatedNow = isAutomated();
	modelStack->paramCollection->notifyParamModifiedInSomeWay(modelStack, old_value, false, automatedNow, automatedNow);
}

void AutoParam::setLiveValue(int32_t value, ModelStackWithAutoParam const* modelStack) {
	ParamCollection* collection = modelStack->paramCollection;
	if (clipValue() != nullptr && !isAutomated()) {
		clipValue()->setValueForOwner(value);
		collection->clipValueChanged(modelStack);
		return;
	}
	ParameterPlaybackScope scope(data(), collection->resolvedValueSlot(modelStack->paramId));
	setCurrentValueBasicForSetup(value);
}

// Clip not required, but if you don't supply it, you can't record anything.
// You can assume that this will always change the current value.
// livePos may be supplied as -1, meaning get it live. Or, you can override this by specifying one.
// The main purpose of mayDeleteNodesInLinearRun is so that it can be prevented from happening for MPE recording - even
// though MPE will normally interpolate for internal synths, we want to preserve the original MIDI as closely as
// possible in case they later switch it from Synth to MIDI output.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void AutoParam::setValueForLiveInput(int32_t value, ModelStackWithAutoParam const* modelStack, int32_t livePos,
                                     bool mayDeleteNodesInLinearRun, bool doMPEMode) {
	int32_t old_value = getCurrentValue();
	bool automatedBefore = isAutomated();
	bool automationChanged = false;
	resetInterpolationIncrement();

	bool isPlaying =
	    (playbackHandler.isEitherClockActive() && !playbackHandler.ticksLeftInCountIn
	     && (!modelStack->timelineCounterIsSet() || modelStack->getTimelineCounter()->isPlayingAutomationNow()));

	if (isPlaying) {

		// If recording...
		if (ParamCollection::recordsAutomation(modelStack->getTimelineCounterAllowNull())) {

			// If in record mode and shift button held down, delete automation
			if (Buttons::isShiftButtonPressed()) {

				if (isAutomated()) {
					Action* action =
					    actionLogger.getNewAction(ActionType::AUTOMATION_DELETE, ActionAddition::NOT_ALLOWED);
					deleteAutomation(action, modelStack);
					display->displayPopup(
					    deluge::l10n::get(deluge::l10n::String::STRING_FOR_PARAMETER_AUTOMATION_DELETED));
				}
				return;
			}

			Action* action = actionLogger.getNewAction(ActionType::RECORD, ActionAddition::ALLOWED);

			if (livePos == -1) {
				livePos = modelStack->getLivePos();
			}

			// We're going to clear 0.2s of time ahead of the current play pos. Why?
			// 1. While recording, any nodes in that region are going to be ignored anyway.
			// 2. If recording is exited, we want to have a 0.2s transition before going back to the next node
			uint32_t timePerInternalTick = playbackHandler.getTimePerInternalTick();
			int32_t ticksToClear = (uint16_t)SAMPLES_TO_CLEAR_AFTER_RECORD / timePerInternalTick;

			// If the Clip is too short to meaningfully record anything / not cause an error
			int32_t effectiveLength = modelStack->getLoopLength();
			if (ticksToClear >= effectiveLength) {
				// Notified once the value is in place, at getOut: notifying now could delete a patch cable left with
				// no effect, moving another cable into this one's place.
				automationChanged = isAutomated();
				deleteAutomation(nullptr, modelStack, false);
				goto getOut;
			}

			// Ok, now we know we're gonna change stuff, so back up our state
			if (action) {
				action->recordParamChangeIfNotAlreadySnapshotted(modelStack, false);
			}

			int32_t posAtWhichPlaybackWillCut = modelStack->getPosAtWhichPlaybackWillCut();

			bool reversed = modelStack->isCurrentlyPlayingReversed();

			// Since May 2020, we don't interpolate the start of the region if there was not another node just before
			// it. Perhaps in a perfect world, we'd also consider how different the new value is from the old value, and
			// maybe even insert a note to interpolate from.
			bool shouldInterpolateRegionStart = false;

			if (!reversed
			    && nodes.getNumElements()) { // Yeah turns out we just don't need the result from this if we're
				                             // reversed. RIP the work I put into making this code reverse-compatible.
				int32_t prevNodeI = nodes.search(livePos + (int32_t)reversed, reversed ? GREATER_OR_EQUAL : LESS);
				if (prevNodeI >= 0 && prevNodeI < nodes.getNumElements()) { // If there was a Node before livePos...
investigatePrevNode:
					ParamNode* prevNode = (ParamNode*)nodes.getElementAddress(prevNodeI);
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

					// If livePos was close enough to 0 that we need to look at wrapped Nodes back around on the
					// right...
					if (timeSinceLoopPoint * timePerInternalTick < TIME_TO_INTERPOLATE_WITHIN) {
						prevNodeI = reversed ? 0 : (nodes.getNumElements() - 1);
						goto investigatePrevNode;
					}
				}
			}

			int32_t leftI;

			// Special case (though I feel like this could maybe be used more...)
			// - recording MPE (not mono expression) *linearly*. Just insert one node, and that can change the value
			// everywhere from here to the next node - we don't need to preserve the "original" value in any part of
			// that region because it's going to get overridden any time another note is inserted into it, anyway. And
			// we want our value to last as long as possible, for the note's release-tail.
			// might as well do this for when the ticks are longer than 0.2s too
			if (doMPEMode || ticksToClear == 0) {
				leftI = setNodeAtPos(livePos, value, reversed || shouldInterpolateRegionStart);
				if (leftI == -1) {
					goto getOut;
				}
			}

			// Or, normal case.
			else {

				bool shouldInterpolateLeft = reversed || shouldInterpolateRegionStart;

#if ENABLE_SEQUENTIALITY_TESTS
				// drbourbon got, when check was inside homogenizeRegion(). Now trying to work out where that came from.
				// March 2022.
				nodes.testSequentiality("E435");
#endif

				leftI = homogenizeRegion(modelStack, livePos, ticksToClear, value, shouldInterpolateLeft, true,
				                         effectiveLength, reversed, posAtWhichPlaybackWillCut);
				if (leftI == -1) {
					goto getOut;
				}

				if (reversed) {
					int32_t iFurtherRight = leftI + 2;
					if (iFurtherRight >= nodes.getNumElements()) {
						iFurtherRight -= nodes.getNumElements();
					}
					if (iFurtherRight >= nodes.getNumElements()) {
						iFurtherRight -= nodes.getNumElements();
					}
					ParamNode* nodeFurtherRight = nodes.getElement(iFurtherRight);
					nodeFurtherRight->interpolated = true; // Imperfect, but sorta have to.
				}
			}

			// Now that we've definitely left any previous nodes alone, see if they form a linear run and we can delete
			// some of them? We'll just not bother with this if reversed, for now... or ever...
			if (mayDeleteNodesInLinearRun && !reversed
			    && modelStack->paramCollection->mayParamInterpolate(modelStack->paramId)
			    && nodes.getNumElements() >= 3) {
				bool backtrackingCouldLoopBackToEnd =
				    modelStack->getTimelineCounter()
				        ->backtrackingCouldLoopBackToEnd(); // Wait, I can no longer see why this matters...
				int32_t prevI = leftI - 1;
				if (prevI == -1) {
					if (!backtrackingCouldLoopBackToEnd) {
						goto skipThat;
					}
					prevI = nodes.getNumElements() - 1;
				}
				deleteRedundantNodeInLinearRun(prevI, effectiveLength, backtrackingCouldLoopBackToEnd);

skipThat: {}
			}

#if ENABLE_SEQUENTIALITY_TESTS
			nodes.testSequentiality("ffff");
#endif

			if (!doMPEMode) {
				setOverridingTime(1); // Latch - until we come to the next node
			}
			automationChanged = true;

#if ALPHA_OR_BETA_VERSION
			if (nodes.getNumElements()) {
				ParamNode* rightmostNode = nodes.getElement(nodes.getNumElements() - 1);
				if (rightmostNode->pos >= effectiveLength) {
					FREEZE_WITH_ERROR("llll");
				}
			}
#endif
		}

		// Or if not recording...
		else {
			if (nodes.getNumElements()) {
				setOverridingTime(AudioEngine::audioSampleTimer);
				if (getOverridingTime() <= 1) {
					setOverridingTime(0xFFFFFFFF);
				}
			}
		}
	}

	// If still unautomated (or not currently playing), record value change
	if (!nodes.getNumElements() || !isPlaying) {
		if (value != getCurrentValue()) {
			actionLogger.recordUnautomatedParamChange(modelStack);
		}
	}

getOut:
	setLiveValue(value, modelStack);
	bool automatedNow = isAutomated();
	modelStack->paramCollection->notifyParamModifiedInSomeWay(modelStack, old_value, automationChanged, automatedBefore,
	                                                          automatedNow);
}

bool AutoParam::deleteRedundantNodeInLinearRun(int32_t lastNodeInRunI, int32_t effectiveLength,
                                               bool mayLoopAroundBackToEnd) {

	if (nodes.getNumElements() < 3) {
		return false;
	}

	ParamNode* lastNodeInRun = nodes.getElement(lastNodeInRunI);

	// But first, now that we've moved on from prevNode, see if prevNode concluded a linear run of nodes for which we
	// can now delete the middle node
	int32_t middleNodeInRunI = lastNodeInRunI - 1;
	if (middleNodeInRunI == -1) {
		if (!mayLoopAroundBackToEnd) {
			return false;
		}
		middleNodeInRunI = nodes.getNumElements() - 1;
	}
	ParamNode* middleNodeInRun = nodes.getElement(middleNodeInRunI);

	if (lastNodeInRun->interpolated || !middleNodeInRun->interpolated) {

		int32_t firstNodeInRunI = middleNodeInRunI - 1;
		if (firstNodeInRunI == -1) {
			if (!mayLoopAroundBackToEnd) {
				return false;
			}
			firstNodeInRunI = nodes.getNumElements() - 1;
		}
		ParamNode* firstNodeInRun = nodes.getElement(firstNodeInRunI);

		if (middleNodeInRun->offset == firstNodeInRun->offset
		    && (middleNodeInRun->offset == lastNodeInRun->offset || !middleNodeInRun->interpolated)) {
removeMiddleNodeInRun:
			nodes.deleteAtIndex(middleNodeInRunI);
			return true;
		}

		else if (middleNodeInRun->interpolated) {

			// float timeFraction = (float)howFarAfter(middleNodeInRun->pos, firstNodeInRun->pos, clip) /
			// howFarAfter(prevNode->pos, firstNodeInRun->pos, clip);
			float value_fraction = (float)((middleNodeInRun->offset >> 1) - (firstNodeInRun->offset >> 1))
			                       / static_cast<float>((lastNodeInRun->offset >> 1) - (firstNodeInRun->offset >> 1));

			int32_t distanceFirstToLast = lastNodeInRun->pos - firstNodeInRun->pos;
			if (distanceFirstToLast <= 0) {
				distanceFirstToLast += effectiveLength;
			}

			int32_t distanceFirstToMiddle = middleNodeInRun->pos - firstNodeInRun->pos;
			if (distanceFirstToMiddle <= 0) {
				distanceFirstToMiddle += effectiveLength;
			}

			// If nodes lay in a straight line (approximately)
			if (round(value_fraction * static_cast<float>(distanceFirstToLast))
			    == static_cast<float>(distanceFirstToMiddle)) {

				goto removeMiddleNodeInRun;
			}
		}
	}
	return false;
}

// action is optional. If you don't supply it, consequences won't be recorded.
// Live input deletes automation through this (setValueForLiveInput()), so it stays in internal RAM.
void AutoParam::deleteAutomation(Action* action, ModelStackWithAutoParam const* modelStack, bool shouldNotify) {

	bool wasAutomated = isAutomated();
	int32_t value_before_deletion = getCurrentValue();

	if (action) {
		action->recordParamChangeIfNotAlreadySnapshotted(modelStack, true);
	}

	else {
		nodes.empty();
	}

	clearAutomationOffset();
	resetInterpolationIncrement();
	setOverridingTime(0);

	if (shouldNotify && wasAutomated) {
		modelStack->paramCollection->notifyParamModifiedInSomeWay(modelStack, value_before_deletion, true, true, false);
	}
}

#define OVERRIDE_DURATION_MAGNITUDE_INTERPOLATING 15 // Means 2^x audio samples in length

int32_t AutoParam::processCurrentPos(ModelStackWithAutoParam const* modelStack, bool reversed, bool didPinpong,
                                     bool mayInterpolate, bool mustUpdateValueAtEveryNode) {

	// If no automation...
	if (!nodes.getNumElements()) {
		return 2147483647;
	}

	int32_t currentPos = modelStack->getLastProcessedPos();
	int32_t effectiveLength = modelStack->getLoopLength();

	// Find next node - here or further along in our direction
	int32_t searchDirection = -(int32_t)reversed;
	int32_t searchPos = currentPos + (int32_t)reversed;
	int32_t iJustReached = nodes.search(searchPos, searchDirection);
	if (iJustReached < 0) {
		iJustReached += nodes.getNumElements();
	}
	else if (iJustReached >= nodes.getNumElements()) {
		iJustReached = 0;
	}

	ParamNode* nodeJustReached = nodes.getElement(iJustReached);
	int32_t howFarUntilThisNode = nodeJustReached->pos - currentPos;

	// If we haven't reached the next node yet...
	if (howFarUntilThisNode) {
		if (reversed) {
			howFarUntilThisNode =
			    -howFarUntilThisNode; // Adjust for direction. No need to do until we know we're returning.
		}
		if (howFarUntilThisNode < 0) {
			howFarUntilThisNode += effectiveLength;
		}
		return howFarUntilThisNode;
	}

	int64_t value_just_reached = nodeJustReached->offset;
	bool noNeedToJumpToValue = nodeJustReached->interpolated && mayInterpolate;

	// Ok, if we're here, we just reached the node!

	/*
	    D_PRINTLN("");
	    D_PRINT("at node: ");
	    D_PRINT(nodeJustReached->pos);
	    D_PRINT(", ");
	    D_PRINT(nodeJustReached->offset);
	    if (nodeJustReached->interpolated) D_PRINT(", interp");
	    D_PRINTLN("");
	    if (getOverridingTime()) D_PRINTLN("overriding");
	*/

	// Stop any pre-existing interpolation (though we might set up some more, below)
	resetInterpolationIncrement();

	// Now start thinking about the *next* node, which we'll get to in a while
	int32_t iRight = iJustReached + 1;
	if (iRight >= nodes.getNumElements()) {
		iRight = 0;
	}

	ParamNode* nextNodeInOurDirection;

	if (reversed) {
		int32_t iLeft = iJustReached - 1;
		if (iLeft < 0) {
			iLeft += nodes.getNumElements();
		}
		ParamNode* nodeToLeft = nodes.getElement(iLeft);

		if (!noNeedToJumpToValue) {
			value_just_reached = nodeToLeft->offset; // At the time of this condition, weInterpolatedHere still means
			                                         // the interpolation to our *left*.
		}
		// noNeedToJumpToValue = noNeedToJumpToValue || nodeToRight->interpolated; 	// If playing reversed, we probably
		// want to jump directly to the value of the node to the left,
		//  unless from the node right here there's a slope left *and* a slope right (cos if there's
		//  no slope right we'll already be at the correct value from before).
		nextNodeInOurDirection = nodeToLeft;
	}
	else {
		ParamNode* nodeToRight = nodes.getElement(iRight);
		nextNodeInOurDirection = nodeToRight;
	}

	// If overriding...
	if (getOverridingTime() != 0u) {

		int32_t timeSinceOverrideEnd;
		bool shouldCancelOverridingNow;

		// If latched...
		if (getOverridingTime() == 1) {

			// If recording, we need to actually modify the node we just reached.
			if (playbackHandler.isCurrentlyRecording()) {
				goto recordOverNodeJustReached;
			}

			// If not recording, but we're still latching, well latching is only meant to happen as a result of
			// recording, so they must have just cancelled recording. So, exit out of latching and just give them normal
			// overriding.
			else {
				setOverridingTime(AudioEngine::audioSampleTimer
				                  - SAMPLES_TO_CLEAR_AFTER_RECORD); // Copied from below. Specifics don't really
				                                                    // matter - this is a rare case
				if (getOverridingTime() <= 1) {
					setOverridingTime(0xFFFFFFFF);
				}
				goto getOut; // Nothing else to do. We don't want to even obey any automation just now.
			}
		}

		timeSinceOverrideEnd = static_cast<int32_t>(AudioEngine::audioSampleTimer - getOverridingTime()
		                                            - SAMPLES_TO_IGNORE_AFTER_BEGIN_OVERRIDE);

		// If we overrode (turned the knob) less than 0.2s ago and are not recording, then we don't want to obey any
		// automation at all
		if (timeSinceOverrideEnd <= 0 && !playbackHandler.isCurrentlyRecording()) {
			goto getOut;
		}

		// if (timeSinceOverrideEnd >= UNINTERPOLATED_NODE_CANCELS_OVERRIDING_AFTER_SAMPLES * 2) goto
		// yesCancelOverriding; // Fix I played with in Aug 2021, seems good - I think that if it's been "quite a
		// while", this new node should just cancel overriding no matter what, right?

		// If not interpolating, let it choose to get out of overriding before looking at doing recording (I'm not 100%
		// sure that this was the best way...)
		shouldCancelOverridingNow =
		    mayInterpolate
		        ? !nextNodeInOurDirection->interpolated
		              && timeSinceOverrideEnd >= UNINTERPOLATED_NODE_CANCELS_OVERRIDING_AFTER_SAMPLES
		        : // For non-MIDI params, this actually doesn't appear necessary and overriding instead gets cancelled
		          // like 70 lines below. But I've left it here for safety. This whole function is so complicated...
		        timeSinceOverrideEnd
		            >= UNINTERPOLATED_NODE_CANCELS_OVERRIDING_AFTER_SAMPLES; // Whereas for MIDI CCs, for some reason I
		                                                                     // now can't work out, this is crucial and
		                                                                     // cancelling won't happen until this time
		                                                                     // - but perhaps only for knob-recorded
		                                                                     // automation, not per-step automation?
		                                                                     // God.

		if (shouldCancelOverridingNow) {
yesCancelOverriding:
			setOverridingTime(0);
			D_PRINTLN("cancel overriding, basic way");
		}

		// Otherwise...
		else {

			// If recording, modify the node we just reached to resemble the drifting-back-to-the-automation that's
			// happening live, now
			if (playbackHandler.isCurrentlyRecording()) {
recordOverNodeJustReached:

				// Back up state if necessary. It normally would have already been, but not if the user only just
				// activated recording while already overriding!
				Action* action = actionLogger.getNewAction(ActionType::RECORD, ActionAddition::ALLOWED);
				if (action) {
					action->recordParamChangeIfNotAlreadySnapshotted(modelStack);
				}

				int32_t ticksTilNextNode = nextNodeInOurDirection->pos - nodeJustReached->pos;
				if (reversed) {
					ticksTilNextNode = -ticksTilNextNode;
				}
				if (ticksTilNextNode < 0) {
					ticksTilNextNode += effectiveLength;
				}

				// I used to add 3 onto the end of this cos it helped with ensuring a nice drift-back when we didn't
				// have any latching. But now we do so it's unnecessary...
				// ...and also, adding any extra constant on here causes latching to sometimes cancel, because an actual
				// record action homogenizes a region that doesn't include that extra constant bit of length, so can
				// cause a next tick to happen soon enough to cause latching to cancel, just below
				int32_t ticksToClear =
				    (uint16_t)SAMPLES_TO_CLEAR_AFTER_RECORD / playbackHandler.getTimePerInternalTick();

				int32_t posOverridingEnds;
				int32_t valueOverridingEnds;

				// If next node too far away...
				bool newNodeShouldBeInterpolated = true;
				bool insertingNodeAtEndOfClearing = (ticksTilNextNode > ticksToClear);
				if (insertingNodeAtEndOfClearing) {

					// Special case for song params for recording session->arrangement. TODO: think about reversing for
					// this
					if (playbackHandler.recording == RecordingMode::ARRANGEMENT
					    && modelStack->getTimelineCounter() == modelStack->song) {

						// If there's already a node at 0, we don't need to do anything
						if (nodes.search(1, LESS) >= 0) {
							insertingNodeAtEndOfClearing = false; // Set this to false, but that doesn't mean we want to
							                                      // do the "else" condition below, so skip past it
							goto adjustNodeJustReached;
						}

						// Alright, there was no node at 0, so proceed to add one there
						posOverridingEnds = 0;
						newNodeShouldBeInterpolated = false;
					}

					// Or, normal case - we need to insert a node where the overriding ends
					else {
						if (reversed) {
							ticksToClear = -ticksToClear; // From here on, ticksToClear is negative if we're reversing.
							                              // But we only use it one more time.
						}
						posOverridingEnds = nodeJustReached->pos + ticksToClear;
						int32_t posAtWhichClipWillCut = modelStack->getPosAtWhichPlaybackWillCut();

						// If eating past the point where the Clip will cut, just make sure don't put anything past
						// that. And don't interpolate. If recording to arrangement, do this too, and it'll have the
						// reverse effect - extending overriding out to the "end of time" at 2147483647
						if (reversed) {
							if (posOverridingEnds <= posAtWhichClipWillCut) {
								posOverridingEnds = posAtWhichClipWillCut;
								// TODO: could make it not interpolate and set its value to our new value?
							}

							// May need to wrap pos back around to the start.
							if (posOverridingEnds < 0) {
								posOverridingEnds += effectiveLength;
							}
						}

						else {
							if (posOverridingEnds >= posAtWhichClipWillCut) {
								posOverridingEnds = posAtWhichClipWillCut;
								newNodeShouldBeInterpolated = false;
							}

							// May need to wrap pos back around to the start.
							if (posOverridingEnds >= effectiveLength) {
								posOverridingEnds -= effectiveLength;
							}
						}
					}

					valueOverridingEnds = getValueAtPos(posOverridingEnds, modelStack, reversed);
				}

				// Or if next node's actually coming up quite soon, cancel latching if it was on
				else {
					if (getOverridingTime() == 1) {

						// If the upcoming node is non-interpolated, we want no overriding at all so we can jump
						// directly to it
						if (!nextNodeInOurDirection->interpolated) {
							setOverridingTime(0);
							// That's how overriding is most often cancelled for non-MIDI params. But for some reason,
							// MIDI CCs, even if we removed their overriding cancellation code above, don't seem
							// affected by this...
						}

						// Or if it is interpolated, we'll just do regular overriding so we can drift into it
						else {
							// Pretend that it began SAMPLES_TO_CLEAR_AFTER_RECORD samples ago - because we had to wait
							// that long to get to this node just now after we recorded a value
							setOverridingTime(AudioEngine::audioSampleTimer - SAMPLES_TO_CLEAR_AFTER_RECORD);
							if (getOverridingTime() <= 1) {
								setOverridingTime(0xFFFFFFFF);
							}
						}
						D_PRINTLN("cancel latching");
					}
				}

adjustNodeJustReached:
				// D_PRINTLN("adjusting node value");
				if (!didPinpong) {
					setNodeValue(nodeJustReached, getCurrentValue());
				}
				nodeJustReached->interpolated = true;
				// TODO: if reversing, should we set the one to the right to interpolating too?
				noNeedToJumpToValue = true;

				bool needToReGetNextNode = false;

				// Having changed that node's value, there's a chance it may have made the node before it redundant
				if (!reversed) {
					needToReGetNextNode = deleteRedundantNodeInLinearRun(
					    iJustReached, effectiveLength); // Shouldn't I make it so this doesn't get called for MPE?
				}

				if (insertingNodeAtEndOfClearing) {
					int32_t iNew = nodes.insertAtKey(
					    posOverridingEnds); // Can only do this now, after updating nodeJustReached, above
					if (iNew != -1) {
						// The insert shifted the later nodes and may have moved the array, and nodeJustReached is read
						// again below when reversed. (Only reversed: otherwise a redundant node may have been
						// deleted above, so iJustReached isn't valid any more - and isn't needed.)
						if (reversed) {
							if (iNew <= iJustReached) {
								iJustReached++;
							}
							nodeJustReached = nodes.getElement(iJustReached);
						}
						iRight = iNew;
						nextNodeInOurDirection = nodes.getElement(iRight);
						setNodeValue(nextNodeInOurDirection, valueOverridingEnds);
						nextNodeInOurDirection->interpolated = newNodeShouldBeInterpolated;

						/*
						D_PRINTLN("new one:  %d ,  %d", posOverridingEnds, valueOverridingEnds);
						*/
						if (!reversed) {
							needToReGetNextNode = deleteRedundantNodeInLinearRun(
							    iRight,
							    effectiveLength); // If returns false, storage wasn't changed, and we've got the next
							                      // node right here! Shouldn't I make it so this doesn't get called for
							                      // MPE?
						}
					}
				}

				// Figure out what's the next node, again - because we just possibly deleted a node, and that's possibly
				// changed the storage
				if (needToReGetNextNode) { // Not doing this if reversed.
					iRight = nodes.search(currentPos + 1, GREATER_OR_EQUAL);
					if (iRight == nodes.getNumElements()) {
						iRight = 0;
					}
					nextNodeInOurDirection = nodes.getElement(iRight);
				}

#if ENABLE_SEQUENTIALITY_TESTS
				nodes.testSequentiality("eeee");
#endif
			}
		}
	}

	// If this node we've just reached wasn't interpolated, and automation is not overridden (which may have only just
	// become the case), we need to jump to the node's value. (Or, it'll be the value of the node to the left if the
	// node here isn't interpolated.)
	if ((!noNeedToJumpToValue || mustUpdateValueAtEveryNode) && (getOverridingTime() == 0u)) {
		int32_t old_value = getCurrentValue();
		setCurveValueForPlayback(value_just_reached);

		// The call to notifyParamModifiedInSomeWay() below normally has the ability to delete this AutoParam, which we
		// want it not to. It won't if we still contain automation, which I think we have to... Let's just verify that.
#if ALPHA_OR_BETA_VERSION
		if (!isAutomated()) {
			FREEZE_WITH_ERROR("E372");
		}
#endif
		modelStack->paramCollection->notifyParamModifiedInSomeWay(modelStack, old_value, false, true, true);
	}

	if (mayInterpolate) {
		if ((reversed ? nodeJustReached : nextNodeInOurDirection)->interpolated) {
			setupInterpolation(modelStack, nextNodeInOurDirection, effectiveLength, currentPos, reversed);
		}
	}

getOut:
	int32_t ticksTilNextNode = nextNodeInOurDirection->pos - currentPos;
	if (reversed) {
		ticksTilNextNode = -ticksTilNextNode;
	}
	if (ticksTilNextNode <= 0) {
		ticksTilNextNode += effectiveLength;
	}

	// Ok, no node should be at or past the effectiveLength. Sometimes somehow this is still happening - see
	// https://forums.synthstrom.com/discussion/4499/v4-0-0-beta8-freeze-while-recording-long-mpe-clips-jjjj I'm so
	// sorry, but I'm going to just make it manually fix itself, here.
	if (nodes.getNumElements()) {
		int32_t i = nodes.getNumElements() - 1;
		ParamNode* rightmostNode = nodes.getElement(i);
		if (rightmostNode->pos >= effectiveLength) {
			nodes.deleteAtIndex(i);
			// FREEZE_WITH_ERROR("jjjj"); // drbourbon got! And Quixotic7, on V4.0.0-beta8.
		}
	}

	return ticksTilNextNode;
}

// The collection interpolation mode selects the active member of the playback increment union.
// NOLINTBEGIN(cppcoreguidelines-pro-type-union-access)
/// reverse the interpolation increment in case we're now interpolating backwards to the previous node
void AutoParam::reverseInterpolationIncrement(bool use_float_interpolation) {
	if (nodes.get() == nullptr) {
		return;
	}
	if (use_float_interpolation) [[unlikely]] {
		nodes.get()->value_increment_per_half_tick_float = -nodes.get()->value_increment_per_half_tick_float;
	}
	else {
		nodes.get()->valueIncrementPerHalfTick = -nodes.get()->valueIncrementPerHalfTick;
	}
	nodes.get()->interpolation_increment_remainder_float_ = -nodes.get()->interpolation_increment_remainder_float_;
}

/// identifies if the current parameter should use float interpolation (e.g. tempo)
/// used with parameters that require more accuracy and/or have a smaller internal value range
bool AutoParam::useFloatInterpolation(ModelStackWithAutoParam const* modelStack) {
	return modelStack->paramCollection->shouldInterpolateWithFloat(modelStack);
}

// You now much check before calling this that interpolation should happen at all
void AutoParam::setupInterpolation(ModelStackWithAutoParam const* modelStack, ParamNode* nextNodeInOurDirection,
                                   int32_t effectiveLength, int32_t currentPos, bool reversed) {

	if (getOverridingTime() == 1) {
		return; // If it's latched-until-next-node-hit, we're not allowed to interpolate.
	}

	// Preserve the old rounding in absolute coordinates, without clipping the
	// curve before interpolation when a clip adjustment takes it past a limit.
	int64_t base = getNodeBaseForPlayback();
	int64_t half_distance = ((base + nextNodeInOurDirection->offset) >> 1) - ((base + getCurveValue()) >> 1);

	if (half_distance == 0) {
		return;
	}

	int32_t ticksTilNextNode = nextNodeInOurDirection->pos - currentPos;
	if (reversed) {
		ticksTilNextNode = -ticksTilNextNode;
	}

	if (ticksTilNextNode <= 0) {
		ticksTilNextNode += effectiveLength;
	}

	bool use_float_interpolation = useFloatInterpolation(modelStack);

	calculateInterpolationIncrement(half_distance, ticksTilNextNode, use_float_interpolation);

	// If automation still overridden (at least to some extent), limit how fast interpolation can occur
	if (getOverridingTime() != 0u) {

		auto time_since_overridden = static_cast<int32_t>(AudioEngine::audioSampleTimer - getOverridingTime()
		                                                  - SAMPLES_TO_IGNORE_AFTER_BEGIN_OVERRIDE);

		// If overriding was renewed aaages ago, we can just stop that.
		if (time_since_overridden >= (1 << OVERRIDE_DURATION_MAGNITUDE_INTERPOLATING)) {
			setOverridingTime(0);
		}

		// Or if still going...
		else {
			time_since_overridden = std::max(time_since_overridden, int32_t{0});

			int32_t limit = time_since_overridden << (26 - OVERRIDE_DURATION_MAGNITUDE_INTERPOLATING);
			potentiallyOverrideInterpolationIncrement(limit, use_float_interpolation);
		}
	}
}

/// calculates the amount to increment / decrement the current parameter value to interpolate to
/// the next node's parameter value
void AutoParam::calculateInterpolationIncrement(int64_t half_distance, int32_t ticks_til_next_node,
                                                bool use_float_interpolation) {
	if (use_float_interpolation) [[unlikely]] {
		nodes.get()->value_increment_per_half_tick_float =
		    static_cast<float>(half_distance) / static_cast<float>(ticks_til_next_node);
	}
	else {
		nodes.get()->valueIncrementPerHalfTick = half_distance == static_cast<int32_t>(half_distance)
		                                             ? static_cast<int32_t>(half_distance) / ticks_til_next_node
		                                             : half_distance / ticks_til_next_node;
	}
}

/// used to limit how fast you interpolate
void AutoParam::potentiallyOverrideInterpolationIncrement(int32_t limit, bool use_float_interpolation) {
	if (use_float_interpolation) [[unlikely]] {
		if (nodes.get()->value_increment_per_half_tick_float > static_cast<float>(limit)) {
			nodes.get()->value_increment_per_half_tick_float = static_cast<float>(limit);
		}
		else if (nodes.get()->value_increment_per_half_tick_float < static_cast<float>(-limit)) {
			nodes.get()->value_increment_per_half_tick_float = static_cast<float>(-limit);
		}
		else {
			// If we didn't even have to limit it, there's no need to be overriding anymore
			setOverridingTime(0);
		}
	}
	else {
		if (nodes.get()->valueIncrementPerHalfTick > limit) {
			nodes.get()->valueIncrementPerHalfTick = limit;
		}
		else if (nodes.get()->valueIncrementPerHalfTick < -limit) {
			nodes.get()->valueIncrementPerHalfTick = -limit;
		}
		else {
			// If we didn't even have to limit it, there's no need to be overriding anymore
			setOverridingTime(0);
		}
	}
}

/// used with float interpolation to accumulate increments between whole values
/// so that you know when to increment the current parameter value by a whole value
int64_t AutoParam::consumeFloatInterpolationIncrement(float value_increment) {
	// accumulate float increments
	nodes.get()->interpolation_increment_remainder_float_ += value_increment;

	// truncate the accumulated float increment so it's just the whole value
	// (e.g. round 1.1 down to 1, or round 0.1 down to 0)
	float whole_value_increment = truncf(nodes.get()->interpolation_increment_remainder_float_);

	// subtract whole value from the accumulated amount to get the remainder (e.g. 1.1 - 1 = .1)
	nodes.get()->interpolation_increment_remainder_float_ -= whole_value_increment;

	// return whole value increment (e.g. 1 or 0)
	return (int64_t)whole_value_increment;
}

/// Applies the whole value increment. Interpolation does not announce the change: slot, if
/// given, receives the new value for rendering instead.
[[gnu::always_inline]] inline bool AutoParam::applyValueIncrement(int64_t value_increment, AutomationStep& step,
                                                                  int32_t* slot) {
	ClipParamValue* clip = clipValue();
	ParamNodeVector* curve = nodes.get();
	if (clip != nullptr && curve != nullptr) [[likely]] {
		if (curve->value.isCurrent() && value_increment == static_cast<int32_t>(value_increment)) [[likely]] {
			step.oldValue = curve->value.currentValue();
			if (value_increment == 0) {
				return false;
			}
			// A current curve has nodes, so its value is also its render value.
			step.newValue = curve->value.advanceCurrent(static_cast<int32_t>(value_increment));
			if (slot != nullptr) {
				*slot = step.newValue;
			}
			return step.newValue != step.oldValue;
		}
		// The per-render path. While no baseline has changed, the curve's evaluated
		// base is still the clip value, so the baseline need not be read at all.
		// The 64-bit curve offset cannot saturate, so interpolation never needs resetting here.
		bool current = curve->value.isCurrent();
		int32_t base = current ? curve->value.currentBase() : clip->getValue();
		step.oldValue = curve->value.getValueForBase(base);
		if (value_increment == 0) {
			return false;
		}
		curve->value.setOffsetForBase(curve->value.getOffset() + value_increment, base);
		if (!current && curve->getNumElements() != 0) {
			curve->value.markCurrent();
		}
		if (slot != nullptr) {
			*slot = getValueForRender();
		}
		step.newValue = curve->value.currentValue();
		return step.newValue != step.oldValue;
	}
	step.oldValue = getCurrentValue();
	if (value_increment == 0) {
		return false;
	}
	// Keep progressing along the relative curve even while its audible value
	// is clipped. Otherwise a shifted ramp would stall at a parameter limit.
	int64_t next = getCurveValue() + value_increment;
	{
		ParameterPlaybackScope scope(data(), slot);
		setCurveValue(next);
	}
	if (getCurveValue() != next) {
		// Standalone MIDI/patch-cable parameters retain their saturation behavior.
		resetInterpolationIncrement();
	}
	step.newValue = getCurrentValue();
	return step.newValue != step.oldValue;
}

[[gnu::noinline]] bool AutoParam::tickSamplesGeneral(int32_t numSamples, uint32_t inverse, bool use_float_interpolation,
                                                     AutomationStep& step, int32_t* slot) {
	// if we don't have any interpolation to apply, return false
	if (!hasInterpolationIncrement(use_float_interpolation)) {
		return false;
	}
	int64_t value_increment = 0;
	// non-float interpolation
	if (!use_float_interpolation) {
		value_increment = automationSampleIncrement(nodes.get()->valueIncrementPerHalfTick, inverse, numSamples);
	}
	// float interpolation
	else {
		float half_ticks = static_cast<float>(inverse) * (1.0f / 4294967296.0f) * 6.0f * static_cast<float>(numSamples);
		value_increment =
		    consumeFloatInterpolationIncrement(nodes.get()->value_increment_per_half_tick_float * half_ticks);
	}
	// potentially update current value
	// return if we've changed the current value
	return applyValueIncrement(value_increment, step, slot);
}

// Advances a ramp held by the collection while its step stays within 32 bits and the value
// within its limits. Returns whether it did; otherwise the curve must advance instead.
[[gnu::always_inline]] inline bool AutoParam::advanceHeldRamp(int32_t ramp_step, int32_t numSamples, uint32_t inverse,
                                                              AutomationStep& step, int32_t* slot) {
	int32_t rate = multiply_32x32_rshift32_rounded(ramp_step, static_cast<int32_t>(inverse));
	int32_t scaled_samples = 6 * numSamples;
	int64_t increment = int64_t{rate} * scaled_samples;
	int32_t old_value = *slot;
	int32_t new_value = 0;
	if (increment != static_cast<int32_t>(increment)
	    || __builtin_add_overflow(old_value, static_cast<int32_t>(increment), &new_value)) [[unlikely]] {
		return false;
	}
	step.oldValue = old_value;
	step.newValue = new_value;
	if (increment != 0) {
		*slot = new_value;
	}
	return true;
}

#ifdef PARAMETER_RESOLVED_VERIFY
// Checks a ramp held by the collection against the curve it belongs to: that the curve's ramp is held in these slots,
// that the step the tick advanced by is still the curve's, and that the value it advanced from is one the layers give.
void AutoParam::verifyHeldRamp(int32_t old_value, const int32_t* slot, const int32_t* ramp_slot) const {
	parameterVerifyRampTicks = parameterVerifyRampTicks + 1;
	const ParamNodeVector* held = nodes.peek();
	if (held == nullptr || held->heldStep_ != ramp_slot || held->heldValue_ != slot) {
		parameterVerifyMismatches = parameterVerifyMismatches + 1;
		parameterVerifyLastMismatch = 0xA1000000U;
	}
	// Anything which changes the curve's step stores the ramp first, so the two agree for as long as it's held.
	else if (int64_t{*ramp_slot} != held->valueIncrementPerHalfTick) {
		parameterVerifyMismatches = parameterVerifyMismatches + 1;
		parameterVerifyLastMismatch = 0xA2000000U;
	}
	else if (old_value
	         != ClipParamValue::resolve(int64_t{clipValue()->getValue()}
	                                    + (int64_t{old_value} - held->value.currentBase()))) {
		parameterVerifyMismatches = parameterVerifyMismatches + 1;
		parameterVerifyLastMismatch = 0xA0000000U;
	}
}
#endif

bool AutoParam::tickSamples(int32_t numSamples, uint32_t inverse, bool use_float_interpolation,
                            bool baselines_unchanged, AutomationStep& step, int32_t* slot, int32_t* ramp_slot) {
	// Called for every interpolating parameter on every render. A ramp held by the collection
	// advances without touching the curve, whose memory is otherwise rarely in cache.
	int32_t ramp_step = (ramp_slot != nullptr) ? *ramp_slot : 0;
	if (ramp_step != 0 && baselines_unchanged && !use_float_interpolation && inverse <= INT32_MAX
	    && advanceHeldRamp(ramp_step, numSamples, inverse, step, slot)) [[likely]] {
#ifdef PARAMETER_RESOLVED_VERIFY
		verifyHeldRamp(step.oldValue, slot, ramp_slot);
#endif
		return step.newValue != step.oldValue;
	}
	// The usual case without a held ramp, a current curve over a clip value advancing by a
	// 32-bit step, is kept to 32-bit work, and starts holding the ramp.
	ParamNodeVector* curve = nodes.get();
	if (curve != nullptr && !use_float_interpolation && hasClipValueBinding() && curve->value.isCurrent()) [[likely]] {
		int64_t per_half_tick = curve->valueIncrementPerHalfTick;
		if (per_half_tick == static_cast<int32_t>(per_half_tick) && inverse <= INT32_MAX) [[likely]] {
			int32_t rate =
			    multiply_32x32_rshift32_rounded(static_cast<int32_t>(per_half_tick), static_cast<int32_t>(inverse));
			int32_t scaled_samples = 6 * numSamples;
			int64_t increment = int64_t{rate} * scaled_samples;
			if (increment == static_cast<int32_t>(increment)) [[likely]] {
				step.oldValue = curve->value.currentValue();
				if (increment == 0) {
					return false;
				}
				// A current curve has nodes, so its value is also its render value.
				step.newValue = curve->value.advanceCurrent(static_cast<int32_t>(increment));
				if (slot != nullptr) {
					*slot = step.newValue;
				}
				if (slot != nullptr && ramp_slot != nullptr && per_half_tick != 0 && step.newValue != INT32_MIN
				    && step.newValue != INT32_MAX) {
					nodes.holdRamp(slot, ramp_slot, static_cast<int32_t>(per_half_tick));
				}
				return step.newValue != step.oldValue;
			}
		}
	}
	return tickSamplesGeneral(numSamples, inverse, use_float_interpolation, step, slot);
}

bool AutoParam::tickTicks(int32_t numTicks, bool use_float_interpolation, AutomationStep& step, int32_t* slot) {
	// if we don't have any interpolation to apply, return false
	if (!hasInterpolationIncrement(use_float_interpolation)) {
		return false;
	}

	int64_t value_increment = 0;
	int64_t half_ticks = (int64_t)numTicks * 2;

	// non-float interpolation
	if (!use_float_interpolation) [[likely]] {
		value_increment = saturatingAutomationIncrement(nodes.get()->valueIncrementPerHalfTick, half_ticks);
	}
	// float interpolation
	else {
		value_increment = consumeFloatInterpolationIncrement(nodes.get()->value_increment_per_half_tick_float
		                                                     * static_cast<float>(half_ticks));
	}

	// potentially update current value
	// return if we've changed the current value
	return applyValueIncrement(value_increment, step, slot);
}

// NOLINTEND(cppcoreguidelines-pro-type-union-access)

void AutoParam::setLiveValuePossiblyForRegion(int32_t value, ModelStackWithAutoParam const* modelStack, int32_t pos,
                                              int32_t length, bool mayDeleteNodesInLinearRun) {
	if (length != 0 && modelStack->timelineCounterIsSet()) {
		setValueForRegion(pos, length, value, modelStack);
	}
	else {
		setValueForLiveInput(value, modelStack, -1, mayDeleteNodesInLinearRun);
	}
}

void AutoParam::clearRegion(uint32_t pos, uint32_t length, ModelStackWithAutoParam const* modelStack) {
	const auto effective_length = static_cast<uint32_t>(modelStack->getLoopLength());
	if (length < effective_length) {
		setValueForRegion(pos, length, 0, modelStack);
		return;
	}
	if (pos >= effective_length) {
		return;
	}
	const int32_t old_value = getCurrentValue();
	const bool automated_before = isAutomated();
	Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
	if (action) {
		action->recordParamChangeIfNotAlreadySnapshotted(modelStack, false);
	}
	if (automated_before) {
		deleteAutomation(action, modelStack, false);
	}
	setCurrentValueBasicForSetup(0);
	modelStack->paramCollection->notifyParamModifiedInSomeWay(modelStack, old_value, automated_before, automated_before,
	                                                          false);
}

// For MPE when a note gets deleted, and we want to just simply delete nodes and let previous ones' value spill into
// this area.
void AutoParam::deleteNodesWithinRegion(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t length) {
	if (!isAutomated()) {
		return;
	}

	int32_t old_value = getCurrentValue();

	int32_t effectiveLength = modelStack->getLoopLength();

	Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);

	if (length >= effectiveLength) {
		deleteAutomation(action, modelStack);
	}
	else {

		if (action) {
			action->recordParamChangeIfNotAlreadySnapshotted(modelStack, false);
		}

		bool wrapping;
		int32_t resultingIndexes[2];

		{
			int32_t searchTerms[2];
			searchTerms[0] = pos;
			searchTerms[1] = pos + length;
			wrapping = (searchTerms[1] >= effectiveLength);
			if (wrapping) {
				searchTerms[0] = searchTerms[1] - effectiveLength;
				searchTerms[1] = pos;
			}

			nodes.searchDual(searchTerms, resultingIndexes);
		}

		if (wrapping) {
			// Delete the nodes at the end first: deleting the ones at the start first would shift
			// resultingIndexes[1] down, so the end range would be computed from a stale index.
			int32_t numAtEnd = nodes.getNumElements() - resultingIndexes[1];
			if (numAtEnd) {
				nodes.deleteAtIndex(resultingIndexes[1], numAtEnd);
			}
			if (resultingIndexes[0]) {
				nodes.deleteAtIndex(0, resultingIndexes[0]);
			}
		}

		else {
			int32_t numToDelete = resultingIndexes[1] - resultingIndexes[0];
			if (numToDelete) {
				nodes.deleteAtIndex(resultingIndexes[0], numToDelete);
			}
		}

		if (!isAutomated()) {
			setCurrentValueBasicForSetup(0); // For safety, with MPE. Actually very necessary.
		}
	}

	modelStack->paramCollection->notifyParamModifiedInSomeWay(modelStack, old_value, true, true, isAutomated());
}

bool AutoParam::isNodeInterpolatedBeside(int32_t pos, bool left) const {
	if (nodeCount() == 0) {
		return false;
	}
	int32_t right_i = searchNodes(pos + static_cast<int32_t>(!left), GREATER_OR_EQUAL);
	if (right_i >= nodeCount()) {
		right_i = 0;
	}
	if (!left) {
		return nodeAt(right_i)->interpolated;
	}
	int32_t left_i = right_i - 1;
	if (left_i < 0) {
		left_i += nodeCount();
	}
	return nodeAt(left_i)->interpolated;
}

void AutoParam::holdValueForRegion(uint32_t pos, uint32_t length, ModelStackWithAutoParam const* modelStack,
                                   RegionInterpolation interpolation) {
	int64_t offset = getOffsetAtPos(pos, modelStack);
	// The live value, if the write sets it, gets the whole offset too, so playback and the stored step agree when the
	// clip value changes.
	setValueForRegion(pos, length, resolveOffset(offset), modelStack, ActionType::NOTE_EDIT, &offset, interpolation);
	int32_t i = nodes.search(static_cast<int32_t>(pos), GREATER_OR_EQUAL);
	if (i < nodes.getNumElements() && nodes.getElement(i)->pos == static_cast<int32_t>(pos)) {
		nodes.getElement(i)->offset = offset;
	}
}

// Live input calls this for a held region (setLiveValuePossiblyForRegion()), so it stays in internal RAM.
void AutoParam::setValueForRegion(uint32_t pos, uint32_t length, int32_t value,
                                  ModelStackWithAutoParam const* modelStack, ActionType actionType,
                                  int64_t const* liveOffset, RegionInterpolation interpolation) {

	int32_t old_value = getCurrentValue();
	bool automatedBefore = isAutomated();
	bool automationChanged = false;

	int32_t firstI, mostRecentI;

	int32_t effectiveLength = modelStack->getLoopLength();

	// If the user is holding down a pad for an extended NoteRow, which is beyond the length of the Clip, and they're
	// trying to edit this Param for the Clip, well that can't happen because they're then trying to edit beyond the
	// length that this automation may exist within.
	if (pos >= effectiveLength) {
		return;
	}

	Action* action = actionLogger.getNewAction(actionType, ActionAddition::ALLOWED);

	if (action) {
		action->recordParamChangeIfNotAlreadySnapshotted(modelStack);
	}

	// First, special case if our region covers the whole NoteRow / Clip / TimelineCounter. A longer region covers it
	// too: a note's region runs round its row's loop, which can be longer than the clip's, and homogenizeRegion()
	// would wrap it onto itself. It's still an edit of the automation, which leaves the clip value as it was: one node
	// at the region's start holds the value the whole way round.
	if (length >= static_cast<uint32_t>(effectiveLength)) {
		if (isAutomated()) {
			// Notified once the value is in place, below: notifying now could delete a patch cable left with no
			// effect, moving another cable into this one's place.
			deleteAutomation(action, modelStack, false);
		}
		else if (action) {
			action->recordParamChangeIfNotAlreadySnapshotted(modelStack, false);
		}
		if (setNodeAtPos(static_cast<int32_t>(pos), value, false) < 0) {
			display->displayError(Error::INSUFFICIENT_RAM);
		}
		else if (liveOffset != nullptr) {
			setCurveValue(*liveOffset);
		}
		else {
			setCurrentValueBasicForSetup(value);
		}
		automationChanged = automatedBefore || isAutomated();
	}

	// Or, normal case
	else {

#if ENABLE_SEQUENTIALITY_TESTS
		// drbourbon got, when check was inside homogenizeRegion(). Now trying to work out where that came from.
		// March 2022. Sven got, oddly while editing note velocity. Then again by "Adding some snares while playing".
		nodes.testSequentiality("E441");
#endif

		firstI = homogenizeRegion(modelStack, static_cast<int32_t>(pos), static_cast<int32_t>(length), value,
		                          interpolation.before, interpolation.after, effectiveLength, false);

		if (firstI == -1) {
			return;
		}

		automationChanged = true;

		if (!playbackHandler.isEitherClockActive()) {
			goto yesChangeCurrentValue;
		}

		// If we're in the region right now...
		mostRecentI = nodes.search(modelStack->getLivePos() + !modelStack->isCurrentlyPlayingReversed(), LESS);
		if (mostRecentI == -1) {
			mostRecentI = nodes.getNumElements() - 1;
		}
		if (mostRecentI == firstI) {
			resetInterpolationIncrement();
yesChangeCurrentValue:
			if (liveOffset != nullptr) {
				setCurveValue(*liveOffset);
			}
			else {
				setCurrentValueBasicForSetup(value);
			}
		}
		else {
			view.notifyParamAutomationOccurred(modelStack->paramManager);
		}
	}

	modelStack->paramCollection->notifyParamModifiedInSomeWay(modelStack, old_value, automationChanged, automatedBefore,
	                                                          isAutomated());
}

#define REGION_EDGE_LEFT 0
#define REGION_EDGE_RIGHT 1

// Returns index of leftmost node of region, or -1 if error
int32_t AutoParam::homogenizeRegion(ModelStackWithAutoParam const* modelStack, int32_t startPos, int32_t length,
                                    int32_t startValue, bool interpolateLeftNode, bool interpolateRightNode,
                                    int32_t effectiveLength, bool reversed, int32_t posAtWhichClipWillCut) {

	// Chasing "E433" / "GGGG" error (probably now largely solved - except got E435, see below).
	// Proceeding with any of these would produce out-of-order nodes / a negative delete count below, so bail with the
	// usual error return (callers handle -1) in all builds. Only freeze in alpha/beta.
	if (length <= 0) {
		if constexpr (ALPHA_OR_BETA_VERSION) {
			FREEZE_WITH_ERROR("E427");
		}
		return -1;
	}
	if (startPos < 0) {
		if constexpr (ALPHA_OR_BETA_VERSION) {
			FREEZE_WITH_ERROR("E437");
		}
		return -1;
	}

	// #if ENABLE_SEQUENTIALITY_TESTS
	//	// nodes.testSequentiality("E435"); // drbourbon got! March 2022. Now moved check to each caller.
	// #endif

	if (nodes.getNumElements() && nodes.getFirst()->pos < 0) {
		if constexpr (ALPHA_OR_BETA_VERSION) {
			FREEZE_WITH_ERROR("E436");
		}
		return -1;
	}
	// Should probably also check that stuff doesn't exist too far right - but that's a bit more complicated.

	int32_t edgePositions[2];
	bool anyWrap;

	// Playing forwards...
	if (!reversed) {
		edgePositions[REGION_EDGE_LEFT] = startPos;

		// First, limit the length if we're coming up to a cut-point.
		int32_t maxLength = posAtWhichClipWillCut - edgePositions[REGION_EDGE_LEFT];
		if (length >= maxLength) {
			length = maxLength;
			if (length <= 0) {
				if constexpr (ALPHA_OR_BETA_VERSION) {
					FREEZE_WITH_ERROR("E428"); // Chasing Leo's GGGG error (probably now solved).
				}
				return -1;
			}
			interpolateRightNode = false;
			edgePositions[REGION_EDGE_RIGHT] = posAtWhichClipWillCut;
			anyWrap = (edgePositions[REGION_EDGE_RIGHT] >= effectiveLength);
			if (anyWrap) {
				edgePositions[REGION_EDGE_RIGHT] =
				    0; // Gotta wrap it - we're not allowed a node right at e.g. the Clip length point.
			}
		}

		// Or if we didn't do that, there could be a loop-point, which we treat almost the same - except we don't let it
		// limit our region length - we just wrap our region end around.
		else {
			edgePositions[REGION_EDGE_RIGHT] = edgePositions[REGION_EDGE_LEFT] + length;
			anyWrap = (edgePositions[REGION_EDGE_RIGHT] >= effectiveLength);
			if (anyWrap) {
				// But wait - if we're linearly recording, then it's not so much a "loop" point, because the Clip will
				// extend. So ensure we don't wrap back to the start, past the current loopLength.
				if (((Clip*)modelStack->getTimelineCounter())->getCurrentlyRecordingLinearly()) {
					length = effectiveLength - edgePositions[REGION_EDGE_LEFT];
					edgePositions[REGION_EDGE_RIGHT] = 0;
				}
				else {
					edgePositions[REGION_EDGE_RIGHT] -= effectiveLength;
				}
			}
		}
	}

	// Or, playing reversed...
	else {
		if (startPos < posAtWhichClipWillCut) {
			// Sean: potentially solved by PR https://github.com/SynthstromAudible/DelugeFirmware/pull/4445
			if constexpr (ALPHA_OR_BETA_VERSION) {
				FREEZE_WITH_ERROR("E445");
			}
			return -1;
		}
		edgePositions[REGION_EDGE_RIGHT] = startPos;
		edgePositions[REGION_EDGE_LEFT] = edgePositions[REGION_EDGE_RIGHT] - length;

		// First, limit the length if we're coming up to a cut-point.
		if (edgePositions[REGION_EDGE_LEFT] < posAtWhichClipWillCut) {
			edgePositions[REGION_EDGE_LEFT] = posAtWhichClipWillCut;
			length = edgePositions[REGION_EDGE_RIGHT] - edgePositions[REGION_EDGE_LEFT];
			if (edgePositions[REGION_EDGE_LEFT] >= edgePositions[REGION_EDGE_RIGHT]) {
				if constexpr (ALPHA_OR_BETA_VERSION) {
					FREEZE_WITH_ERROR("HHHH");
				}
				return -1;
			}

			interpolateLeftNode = false; // Maybe not really perfect
			anyWrap = false;
		}

		// Or if we didn't do that, there could be a loop-point, which we treat almost the same - except we don't let it
		// limit our region length - we just wrap our region end around.
		else {
			anyWrap = (edgePositions[REGION_EDGE_LEFT] < 0);
			if (anyWrap) {
				edgePositions[REGION_EDGE_LEFT] += effectiveLength;
			}
		}
	}

	if (anyWrap) { // Temporarily swap edge positions
		int32_t temp = edgePositions[0];
		edgePositions[0] = edgePositions[1];
		edgePositions[1] = temp;
	}

	int32_t edgeIndexes[2];
	nodes.searchDual(edgePositions, edgeIndexes);

	if (anyWrap) { // Swap edge positions and indexes back
		int32_t temp = edgeIndexes[0];
		edgeIndexes[0] = edgeIndexes[1];
		edgeIndexes[1] = temp;

		temp = edgePositions[0];
		edgePositions[0] = edgePositions[1];
		edgePositions[1] = temp;
	}
	// Ok, edgeIndexes and edgePositions are now ordered so as to be accessible with REGION_EDGE_LEFT (0) and
	// REGION_EDGE_RIGHT (1)

	ParamNode* edgeNodes[2];
	edgeNodes[REGION_EDGE_LEFT] = nullptr;
	edgeNodes[REGION_EDGE_RIGHT] = nullptr;

	for (int32_t i = 0; i < 2; i++) {
		if (edgeIndexes[i] < nodes.getNumElements()) {
			ParamNode* potentialEdgeNode = nodes.getElement(edgeIndexes[i]);
			if (potentialEdgeNode->pos == edgePositions[i]) {
				edgeNodes[i] = potentialEdgeNode;
			}
		}
	}

	// Keep the far edge's whole offset, which a clamped value could lose.
	int64_t late_edge_offset = 0;
	if (edgeNodes[!reversed]) {
		if (reversed && !edgeNodes[!reversed]->interpolated) {
			goto getValueNormalWay; // If reversed, and the node isn't interpolated, we'd actually need the value of the
			                        // further-left node.
		}

		late_edge_offset = edgeNodes[!reversed]->offset;
	}
	else {
getValueNormalWay:
		late_edge_offset = getOffsetAtPos(edgePositions[!reversed], modelStack, reversed);
	}

	// Sort out rightmost node
	if (!edgeNodes[REGION_EDGE_RIGHT]) { // If we don't have a rightmost node yet...

		// If there's a further-left node we can just grab and repurpose...
		if (edgeIndexes[REGION_EDGE_RIGHT]
		    && (anyWrap || edgeIndexes[REGION_EDGE_RIGHT] > edgeIndexes[REGION_EDGE_LEFT] + 1)) {

			edgeIndexes[REGION_EDGE_RIGHT]--;
		}

		// Otherwise, insert one
		else {
			Error error = nodes.insertAtIndex(edgeIndexes[REGION_EDGE_RIGHT]);
			if (error != Error::NONE) {
				return -1;
			}
			edgeIndexes[REGION_EDGE_LEFT] += (int32_t)anyWrap;
			// Note: a pre-existing left edgeNode pointer captured above may now dangle if this insert relocated the
			// backing store. We re-fetch it unconditionally before writing it, below.
		}

		edgeNodes[REGION_EDGE_RIGHT] = nodes.getElement(edgeIndexes[REGION_EDGE_RIGHT]);
		edgeNodes[REGION_EDGE_RIGHT]->pos = edgePositions[REGION_EDGE_RIGHT];
	}
	if (reversed) {
		setNodeValue(edgeNodes[REGION_EDGE_RIGHT], startValue);
	}
	else {
		edgeNodes[REGION_EDGE_RIGHT]->offset = late_edge_offset;
	}
	edgeNodes[REGION_EDGE_RIGHT]->interpolated = interpolateRightNode;

	// And sort out leftmost node
	if (!edgeNodes[REGION_EDGE_LEFT]) { // If we don't have a leftmost node yet...

		// If there's a further-right node we can just grab and repurpose...
		if (edgeIndexes[REGION_EDGE_RIGHT] != edgeIndexes[REGION_EDGE_LEFT]
		    && edgeIndexes[REGION_EDGE_LEFT] < nodes.getNumElements()) {
			// Cool, we can just update the "pos" of that node.
		}

		// Otherwise, insert one
		else {
			Error error = nodes.insertAtIndex(edgeIndexes[REGION_EDGE_LEFT]);
			if (error != Error::NONE) {
				return -1;
			}
			edgeIndexes[REGION_EDGE_RIGHT] += (int32_t)(!anyWrap);
			// Theoretically we'd re-get the other edgeNode here - but in fact, if it already existed, we won't access
			// it again anyway.
		}

		edgeNodes[REGION_EDGE_LEFT] = nodes.getElement(edgeIndexes[REGION_EDGE_LEFT]);
		edgeNodes[REGION_EDGE_LEFT]->pos = edgePositions[REGION_EDGE_LEFT];
	}
	// Re-fetch unconditionally: if the left node pre-existed, the above block was skipped, but the right-edge
	// insertAtIndex may have relocated the backing store - which would dangle the pointer captured earlier.
	// edgeIndexes[REGION_EDGE_LEFT] is kept correct through both blocks, so it's safe to re-derive from it.
	edgeNodes[REGION_EDGE_LEFT] = nodes.getElement(edgeIndexes[REGION_EDGE_LEFT]);
	if (reversed) {
		edgeNodes[REGION_EDGE_LEFT]->offset = late_edge_offset;
	}
	else {
		setNodeValue(edgeNodes[REGION_EDGE_LEFT], startValue);
	}
	edgeNodes[REGION_EDGE_LEFT]->interpolated = interpolateLeftNode;

	// Now delete extra nodes. This first bit will delete all of them if no wrap, or the before-wrap bit if there is a
	// wrap.
	int32_t indexToDeleteFrom = edgeIndexes[REGION_EDGE_LEFT] + 1;
	int32_t indexToDeleteTo = anyWrap ? nodes.getNumElements() : edgeIndexes[REGION_EDGE_RIGHT];
	int32_t numToDelete = indexToDeleteTo - indexToDeleteFrom;
	if (numToDelete) {
		nodes.deleteAtIndex(indexToDeleteFrom, numToDelete);
		// Theoretically we'd decrease edgeIndexes[REGION_EDGE_RIGHT] if no wrap, but it never gets used again in that
		// case of no-wrap.
	}

	// And now delete the nodes after the wrap if necessary.
	if (anyWrap && edgeIndexes[REGION_EDGE_RIGHT]) {
		nodes.deleteAtIndex(0, edgeIndexes[REGION_EDGE_RIGHT]);
		edgeIndexes[REGION_EDGE_LEFT] -= edgeIndexes[REGION_EDGE_RIGHT];
	}

#if ENABLE_SEQUENTIALITY_TESTS
	nodes.testSequentiality(
	    "E433"); // Was "GGGG". Leo got. Sven got. (Probably now solved). (Nope, Michael got on V4.1.0-alpha10 (OLED)!)
#endif
#if ALPHA_OR_BETA_VERSION
	if (nodes.getNumElements()) {
		ParamNode* rightmostNode = nodes.getElement(nodes.getNumElements() - 1);
		if (rightmostNode->pos >= effectiveLength) {
			FREEZE_WITH_ERROR("iiii");
		}
	}
#endif

	return edgeIndexes[REGION_EDGE_LEFT];
}

void AutoParam::homogenizeRegionTestSuccess(int32_t pos, int32_t regionEnd, int32_t startValue, bool interpolateStart,
                                            bool interpolateEnd) {

	nodes.testSequentiality("E317");

	int32_t startI = nodes.search(pos, GREATER_OR_EQUAL);
	int32_t endI = nodes.search(regionEnd, GREATER_OR_EQUAL);

	if (endI == startI + 1 || (endI == 0 && startI == nodes.getNumElements() - 1)) {
		// Fine
	}
	else {
		FREEZE_WITH_ERROR("E119");
	}

	ParamNode* startNode = nodes.getElement(startI);
	ParamNode* endNode = nodes.getElement(endI);

	if (!startNode || !endNode) {
		FREEZE_WITH_ERROR("E118");
		return;
	}

	if (getNodeValue(startNode) != startValue) {
		FREEZE_WITH_ERROR("E120");
	}
	if (startNode->interpolated != interpolateStart) {
		FREEZE_WITH_ERROR("E121");
	}
	if (endNode->interpolated != interpolateEnd) {
		FREEZE_WITH_ERROR("E122");
	}
}

int32_t AutoParam::getValuePossiblyAtPos(int32_t pos, ModelStackWithAutoParam* modelStack) {
	if (pos < 0) {
		return getCurrentValue();
	}
	else {
		return getValueAtPos(pos, modelStack);
	}
}

// The reason for specifying whether we're reversing is that at the exact pos of a non-interpolating node, where the
// value abruptly changes, well whether we want the value to the left or the right depends on which direction we're
// going.
int32_t AutoParam::getValueAtPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, bool reversed) {
	return resolveOffset(getOffsetAtPos(pos, modelStack, reversed));
}

int64_t AutoParam::getOffsetAtPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, bool reversed) {
	if (!isAutomated()) {
		return getCurveValue();
	}
	return getOffsetAtPos(pos, modelStack->getLoopLength(), reversed);
}

// Returns whether a change was made to the current value
bool AutoParam::grabValueFromPos(uint32_t pos, ModelStackWithAutoParam const* modelStack) {
	if (!isAutomated()) {
		return false;
	}
	return grabValueFromPos(pos, modelStack->getLoopLength());
}

void AutoParam::setPlayPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, bool reversed) {

	resetInterpolationIncrement(); // We may calculate this, below
	setOverridingTime(0);
	if (nodes.getNumElements()) {
		int32_t old_value = getCurrentValue();
		setCurveValueForPlayback(getOffsetAtPos(pos, modelStack, reversed));

		// Get next node
		int32_t rightI = nodes.search(pos + (int32_t)!reversed, GREATER_OR_EQUAL);
		if (rightI == nodes.getNumElements()) {
			rightI = 0;
		}
		ParamNode* nextNodeOurDirection =
		    nodes.getElement(rightI); // This will initially point to the node to the right, regardless of direction;
		                              // it'll be corrected to left if we're reversed below.

		if (nextNodeOurDirection->interpolated) {

			if (reversed) {
				int32_t leftI = rightI - 1;
				if (leftI < 0) {
					leftI += nodes.getNumElements();
				}
				nextNodeOurDirection = nodes.getElement(leftI);
			}

			// Setup interpolation from the pos we're at now
			setupInterpolation(modelStack, nextNodeOurDirection, modelStack->getLoopLength(), pos, reversed);
		}

		modelStack->paramCollection->notifyParamModifiedInSomeWay(modelStack, old_value, false, true, true);
	}
}

PLACE_SDRAM_TEXT Error AutoParam::beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) {
	// A clone which loses its automation keeps the value it had. An unautomated one already has its whole clip
	// value, including any part hidden by saturation, which writing back the clamped value would lose.
	bool was_automated = isAutomated();
	int32_t value_before_clone = getCurrentValue();

	Error error = Error::NONE;

	if (copyAutomation) {

		int32_t numNodes = nodes.getNumElements();

		if (reverseDirectionWithLength && numNodes) {
			// Still belongs to the AutoParam we were cloned from, so we mustn't modify or free it.
			ParamNodeVector& oldNodes = *nodes.get();
			nodes.init();

			error = nodes.insertAtIndex(0, numNodes);
			if (error == Error::NONE) {
				nodes.get()->copyPlaybackStateFrom(oldNodes);
			}

			if (error == Error::NONE) {
				ParamNode* rightmostNode = (ParamNode*)oldNodes.getElementAddress(numNodes - 1);
				int64_t old_node_to_left_value = rightmostNode->offset;

				ParamNode* leftmostNode = (ParamNode*)oldNodes.getElementAddress(0);
				bool anythingAtZero = !leftmostNode->pos;

				for (int32_t iOld = 0; iOld < numNodes; iOld++) {
					int32_t iNew = -iOld - !anythingAtZero;
					if (iNew < 0) {
						iNew += numNodes;
					}

					ParamNode* oldNode = (ParamNode*)oldNodes.getElementAddress(iOld);
					ParamNode* newNode = (ParamNode*)nodes.getElementAddress(iNew);

					int32_t iOldToRight = iOld + 1;
					if (iOldToRight == numNodes) {
						iOldToRight = 0;
					}
					ParamNode* oldNodeToRight = (ParamNode*)oldNodes.getElementAddress(iOldToRight);

					int32_t newPos = -oldNode->pos;
					if (newPos < 0) {
						newPos += reverseDirectionWithLength;
					}

					int64_t new_value = oldNode->interpolated ? oldNode->offset : old_node_to_left_value;

					newNode->pos = newPos;
					newNode->offset = new_value;
					newNode->interpolated = oldNodeToRight->interpolated;

					old_node_to_left_value = oldNode->offset;
				}
			}
		}

		else {
			error = nodes.beenCloned();
		}
	}
	else {
		nodes.init();
	}

	if (was_automated && !isAutomated()) {
		setCurrentValueBasicForSetup(value_before_clone);
	}
	setOverridingTime(0);
	return error;
}

// Wait, surely this should be undoable?
void AutoParam::generateRepeats(uint32_t oldLength, uint32_t newLength, bool shouldPingpong) {

	if (!nodes.getNumElements()) {
		return;
	}

	// When recording session to arranger, you may occasionally end up with nodes beyond the Clip's length. These need
	// to be removed now
	ParamNode* firstNode = nodes.getFirst();
	deleteNodesBeyondPos(oldLength + firstNode->pos);

	// If pingponging, we have to do our own complicated thing.
	if (shouldPingpong) {

		ParamNode* nodeAfterWrap = (ParamNode*)nodes.getElementAddress(0);
		bool nothingAtZero = nodeAfterWrap->pos;

		// We may have to create a new node at pos 0 to represent the fact that a pingpong would suddenly occur in the
		// middle of an interpolating bit between nodes. Actually let's just always put it there, so the beginning
		// doesn't suddenly sound different if we have an odd number of repeats or something.
		if (nothingAtZero) {

			// This block is a quick simple alternative to calling getValueAtPos(), which would also require a
			// modelStack and check for a bunch of unnecessary stuff.
			ParamNode* nodeBeforeWrap = (ParamNode*)nodes.getElementAddress(nodes.getNumElements() - 1);

			bool nodeAfterWrapIsInterpolated =
			    nodeAfterWrap->interpolated; // Make copy, cos we need this even after our pointer is no longer valid,
			                                 // cos we insert below.

			int64_t value_at_zero = 0;

			if (nodeAfterWrapIsInterpolated) {
				int32_t ticksSinceLeftNode = oldLength - nodeBeforeWrap->pos;
				int32_t ticksBetweenNodes = ticksSinceLeftNode + nodeAfterWrap->pos;
				value_at_zero = interpolateAutomationOffset(nodeBeforeWrap->offset, nodeAfterWrap->offset,
				                                            ticksSinceLeftNode, ticksBetweenNodes);
			}
			else {
				value_at_zero = nodeBeforeWrap->offset;
			}

			Error error = nodes.insertAtIndex(0);
			if (error != Error::NONE) {
				return;
			}

			ParamNode* zeroNode = (ParamNode*)nodes.getElementAddress(0);
			zeroNode->pos = 0;
			zeroNode->offset = value_at_zero;
			zeroNode->interpolated = nodeAfterWrapIsInterpolated;

			nothingAtZero = false;
		}

		int32_t numRepeats =
		    (uint32_t)(newLength - 1) / oldLength + 1; // Rounded up. Including first "repeat", which already exists.

		int32_t numNodesBefore = nodes.getNumElements();

		int32_t numToInsert = (numRepeats - 1) * numNodesBefore;
		if (numToInsert) { // Should always be true?
			Error error = nodes.insertAtIndex(numNodesBefore, numToInsert);
			if (error != Error::NONE) {
				return;
			}
		}

		int32_t highestNodeIndex = numNodesBefore - 1;

		for (int32_t r = 1; r < numRepeats; r++) {

			for (int32_t iNewWithinRepeat = 0; iNewWithinRepeat < numNodesBefore; iNewWithinRepeat++) {
				int32_t iOld = iNewWithinRepeat;

				if (r & 1) {
					iOld = -iOld - nothingAtZero;
					if (iOld < 0) {
						iOld += numNodesBefore;
					}
				}

				ParamNode* oldNode = (ParamNode*)nodes.getElementAddress(iOld);
				int32_t newPos = oldNode->pos;

				if (r & 1) {
					newPos = -newPos;
					if (newPos < 0) {
						newPos += oldLength;
					}
				}

				newPos += oldLength * r;
				if (newPos >= newLength) {
					break; // Crude way of stopping part-way through the final repeat if it was only a partial one.
				}

				int64_t new_value = oldNode->offset;
				bool newInterpolated = oldNode->interpolated;

				// If reversing, we have to change the characteristics given to this node.
				if (r & 1) {

					if (!oldNode->interpolated) {
						int32_t iOldToLeft = iOld - 1;
						if (iOldToLeft < 0) {
							iOldToLeft += numNodesBefore;
						}
						ParamNode* oldNodeToLeft = (ParamNode*)nodes.getElementAddress(iOldToLeft);
						new_value = oldNodeToLeft->offset;
					}

					int32_t iOldToRight = iOld + 1;
					if (iOldToRight >= numNodesBefore) {
						iOldToRight = 0;
					}
					ParamNode* oldNodeToRight = (ParamNode*)nodes.getElementAddress(iOldToRight);
					newInterpolated = oldNodeToRight->interpolated;
				}

				int32_t iNew = iNewWithinRepeat + numNodesBefore * r;
				ParamNode* newNode = (ParamNode*)nodes.getElementAddress(iNew);

				newNode->pos = newPos;
				newNode->offset = new_value;
				newNode->interpolated = newInterpolated;

				highestNodeIndex = iNew;
			}
		}

		int32_t newNumNodes = highestNodeIndex + 1;
		int32_t numToDelete = nodes.getNumElements() - newNumNodes;
		if (numToDelete) {
			nodes.deleteAtIndex(newNumNodes, numToDelete);
		}
	}

	// Or if not pingponging, we just do a simple call.
	else {
		nodes.generateRepeats(oldLength, newLength);
	}
}

void AutoParam::appendParam(AutoParam* otherParam, int32_t oldLength, int32_t reverseThisRepeatWithLength,
                            bool pingpongingGenerally) {

	const int64_t base_difference = int64_t{otherParam->getNodeBase()} - getNodeBase();
	int32_t numToInsert = otherParam->nodes.getNumElements();
	if (!numToInsert) {
		return;
	}

	// When recording session to arranger, you may occasionally end up with nodes beyond the Clip's length. These need
	// to be removed now
	ParamNode* firstNode = otherParam->nodes.getFirst();
	deleteNodesBeyondPos(oldLength + firstNode->pos);

	ParamNode* nodeAfterWrap = (ParamNode*)otherParam->nodes.getElementAddress(0);
	bool nothingAtZero = nodeAfterWrap->pos;

	// We may have to create a new node at pos 0 (of the new repeat) to represent the fact that a pingpong would
	// suddenly occur in the middle of an interpolating bit between nodes. Hopefully the note at actual pos 0 got
	// created back when generateRepeats got called initially for this, at the start of recording etc.
	if (pingpongingGenerally && nothingAtZero && nodeAfterWrap->interpolated) {

		// This block is a quick simple alternative to calling getValueAtPos(), which would also require a modelStack
		// and check for a bunch of unnecessary stuff.
		ParamNode* nodeBeforeWrap = (ParamNode*)otherParam->nodes.getElementAddress(numToInsert - 1);
		int32_t ticksSinceLeftNode = oldLength - nodeBeforeWrap->pos;
		int32_t ticksBetweenNodes = ticksSinceLeftNode + nodeAfterWrap->pos;
		int64_t value_at_zero = interpolateAutomationOffset(nodeBeforeWrap->offset, nodeAfterWrap->offset,
		                                                    ticksSinceLeftNode, ticksBetweenNodes);

		int32_t newZeroNodeI = nodes.getNumElements();

		Error error = nodes.insertAtIndex(newZeroNodeI);
		if (error != Error::NONE) {
			return;
		}

		ParamNode* zeroNode = (ParamNode*)nodes.getElementAddress(newZeroNodeI);
		zeroNode->pos = oldLength;
		zeroNode->offset = value_at_zero + base_difference;
		zeroNode->interpolated = true;

		// nothingAtZero = false; // Unlike in generateRepeats(), above, the node we've added is not a part of the same
		// array that represents our source material.
	}

	int32_t oldNumNodes = nodes.getNumElements();
	Error error = nodes.insertAtIndex(oldNumNodes, numToInsert);
	if (error != Error::NONE) {
		return;
	}

	if (reverseThisRepeatWithLength) {

		for (int32_t iNewWithinRepeat = 0; iNewWithinRepeat < numToInsert; iNewWithinRepeat++) {
			int32_t iOld = -iNewWithinRepeat - nothingAtZero;
			if (iOld < 0) {
				iOld += numToInsert;
			}

			ParamNode* oldNode = (ParamNode*)otherParam->nodes.getElementAddress(iOld);
			int32_t newPos = oldNode->pos;

			newPos = -newPos;
			if (newPos < 0) {
				newPos += reverseThisRepeatWithLength;
			}

			newPos += oldLength;

			int64_t new_value = oldNode->offset;
			bool newInterpolated = oldNode->interpolated;

			if (!oldNode->interpolated) {
				int32_t iOldToLeft = iOld - 1;
				if (iOldToLeft < 0) {
					iOldToLeft += numToInsert;
				}
				ParamNode* oldNodeToLeft = (ParamNode*)otherParam->nodes.getElementAddress(iOldToLeft);
				new_value = oldNodeToLeft->offset;
			}

			int32_t iOldToRight = iOld + 1;
			if (iOldToRight >= numToInsert) {
				iOldToRight = 0;
			}
			ParamNode* oldNodeToRight = (ParamNode*)otherParam->nodes.getElementAddress(iOldToRight);
			newInterpolated = oldNodeToRight->interpolated;

			int32_t iNew = iNewWithinRepeat + oldNumNodes;
			ParamNode* newNode = (ParamNode*)nodes.getElementAddress(iNew);

			newNode->pos = newPos;
			newNode->offset = new_value + base_difference;
			newNode->interpolated = newInterpolated;
		}
	}

	else {

		for (int32_t i = 0; i < numToInsert; i++) {
			ParamNode* oldNode = otherParam->nodes.getElement(i);
			ParamNode* newNode = nodes.getElement(oldNumNodes + i);
			newNode->pos = oldNode->pos + oldLength;
			newNode->interpolated = oldNode->interpolated;
			newNode->offset = oldNode->offset + base_difference;
		}
	}
}

void AutoParam::deleteNodesBeyondPos(int32_t pos) {
	int32_t i = nodes.search(pos, GREATER_OR_EQUAL);
	int32_t numToDelete = nodes.getNumElements() - i;
	if (numToDelete) {
		nodes.deleteAtIndex(i, numToDelete);
	}
}

void AutoParam::trimToLength(uint32_t newLength, int32_t oldLength, Action* action,
                             ModelStackWithAutoParam const* modelStack) {

	// If no nodes, nothing to do
	if (!nodes.getNumElements()) {
		return;
	}

	// If final node is within new length, also nothing to do
	ParamNode* lastNode = nodes.getLast();
	if (lastNode) { // Should always be one...
		if (lastNode->pos < newLength) {
			return;
		}
	}

	// To ensure that the effective value at pos 0 remains the same even after earlier nodes deleted, we might need to
	// add a new, non-interpolating node there.
	bool needNewNodeAt0 = nodes.getFirst()->pos; // Deactivated for now, but I'm going to enable in the ModelStacks
	                                             // branch, where we have a TimelineCounter here.
	int64_t old_value_at0 = 0;
	if (needNewNodeAt0) {
		// Read in the length the automation played in: the clip may already have its new length, which the nodes still
		// run past. Where that length isn't known (a backed-up ParamManager, given the new one), the shortest the nodes
		// fit in.
		old_value_at0 = AutoParamData::getOffsetAtPos(0, std::max<int32_t>(oldLength, lastNode->pos + 1));
	}

	int32_t newNumNodes = nodes.search(newLength, GREATER_OR_EQUAL);

	if (ALPHA_OR_BETA_VERSION && newNumNodes >= nodes.getNumElements()) {
		FREEZE_WITH_ERROR("E315");
	}

	// If still at least 2 nodes afterwards (1 is not allowed, actually wait it is now but let's keep this safe for
	// now)...
	if (newNumNodes >= 2) {

		// If no action, just basic trim
		if (!action) {
basicTrim: {
	int32_t numToDelete = nodes.getNumElements() - newNumNodes; // Will always be >= 1
	nodes.deleteAtIndex(newNumNodes, numToDelete);
}

addNewNodeAt0IfNecessary:
			if (needNewNodeAt0) {
				Error error = nodes.insertAtIndex(0);
				if (error == Error::NONE) { // Should be fine cos we just deleted some, so some free RAM
					ParamNode* newNode = nodes.getElement(0);
					newNode->pos = 0;
					newNode->offset = old_value_at0;
					newNode->interpolated = false;
				}
			}
		}

		// Or if action...
		else {

			// If action already has a backed up snapshot for this param, can still just do a basic trim
			if (action->containsConsequenceParamChange(modelStack->paramCollection, modelStack->paramId)) {
				goto basicTrim;

				// Or, if we need to snapshot, work with that
			}
			else {
				LazyParamNodeVector newNodes;
				Error error = copyNodesForTrim(newNumNodes, newNodes);
				if (error != Error::NONE) {
					goto basicTrim;
				}

				// We've kept the original Nodes separate in memory, so can steal them into an undo-accessible snapshot
				action->recordParamChangeDefinitely(modelStack, true); // Steal

				// And, need to swap the new Nodes in
				nodes.swapStateWith(&newNodes);

				goto addNewNodeAt0IfNecessary;
			}
		}
	}

	// Or if no nodes afterwards
	else {
		// The current value lives with the nodes, so deleting or stealing them would drop it to the clip value. Keep
		// what's playing, as the clip value.
		int32_t held = getCurrentValue();
		if (action) {
			action->recordParamChangeIfNotAlreadySnapshotted(modelStack, true); // Steal
		}
		nodes.empty(); // Delete them - either if no action, or if the above chose not to steal them.
		clearAutomationOffset();
		resetInterpolationIncrement(); // In case we were interpolating.
		if (getCurrentValue() != held) {
			setCurrentValueBasicForSetup(held);
		}
	}
}

bool AutoParam::containsSomething(uint32_t neutralValue) {
	if (isAutomated()) {
		return true;
	}
	return static_cast<uint32_t>(getCurrentValue()) != neutralValue;
}

bool AutoParam::containedSomethingBefore(bool wasAutomatedBefore, uint32_t valueBefore, uint32_t neutralValue) {
	return (wasAutomatedBefore || valueBefore != neutralValue);
}

PLACE_SDRAM_TEXT void AutoParam::shiftValues(int32_t offset) {
	int64_t new_value = (int64_t)getCurrentValue() + offset;
	if (new_value >= (int64_t)2147483648u) {
		setCurrentValueBasicForSetup(2147483647);
	}
	else if (new_value < (int64_t)2147483648u * -1) {
		setCurrentValueBasicForSetup(-2147483648);
	}
	else {
		setCurrentValueBasicForSetup(static_cast<int32_t>(new_value));
	}

	for (int32_t i = 0; i < nodes.getNumElements(); i++) {
		ParamNode* node = nodes.getElement(i);
		setNodeValue(node, ClipParamValue::resolve(int64_t{getNodeValue(node)} + offset));
	}
	// Removing the automation leaves the clip value, so it converts too, the nodes keeping their values.
	if (isAutomated() && hasClipValueBinding()) {
		setClipValueKeepingCurve(ClipParamValue::resolve(int64_t{getClipValue()} + offset));
	}
}

PLACE_SDRAM_TEXT void AutoParam::shiftParamVolumeByDB(float offset) {
	setCurrentValueBasicForSetup(shiftVolumeByDB(getCurrentValue(), offset));

	for (int32_t i = 0; i < nodes.getNumElements(); i++) {
		ParamNode* thisNode = nodes.getElement(i);
		setNodeValue(thisNode, shiftVolumeByDB(getNodeValue(thisNode), offset));
	}
	if (isAutomated() && hasClipValueBinding()) {
		setClipValueKeepingCurve(shiftVolumeByDB(getClipValue(), offset));
	}
}

PLACE_SDRAM_TEXT void AutoParam::shiftHorizontally(int32_t amount, int32_t effectiveLength) {
	// Nothing to shift round, as for the song's automation with nothing arranged.
	if (effectiveLength <= 0) {
		return;
	}
	int32_t num_within = nodes.search(effectiveLength, GREATER_OR_EQUAL);
	if (num_within == nodes.getNumElements()) {
		nodes.shiftHorizontal(amount, effectiveLength);
		return;
	}

	// The song's automation runs on past the arrangement, so it can have nodes at or past the length shifted over,
	// e.g. where a region entered on the arrangement's last step ends. Those stay put, and only the nodes within the
	// length shift round it, as a clip's do (OrderedResizeableArrayWith32bitKey::shiftHorizontal()).
	amount %= effectiveLength;
	if (amount < 0) {
		amount += effectiveLength;
	}
	if (amount == 0 || num_within == 0) {
		return;
	}
	int32_t first_wrapping = nodes.search(effectiveLength - amount, GREATER_OR_EQUAL, 0, num_within);
	for (int32_t i = 0; i < num_within; i++) {
		nodes.getElement(i)->pos += (i < first_wrapping) ? amount : amount - effectiveLength;
	}
	// The nodes that wrapped round now go first: rotate them to the front, reversing each run and then both.
	auto reverse = [&](int32_t from, int32_t to) {
		for (; from < to; from++, to--) {
			std::swap(*nodes.getElement(from), *nodes.getElement(to));
		}
	};
	reverse(0, first_wrapping - 1);
	reverse(first_wrapping, num_within - 1);
	reverse(0, num_within - 1);
}

PLACE_SDRAM_TEXT void AutoParam::swapState(AutoParamState* state, ModelStackWithAutoParam const* modelStack) {
	bool automatedBefore = isAutomated();

	int32_t old_value_here = getCurrentValue();
	swapStateBasicForSetup(state);

	bool automatedNow = isAutomated();

	modelStack->paramCollection->notifyParamModifiedInSomeWay(modelStack, old_value_here, true, automatedBefore,
	                                                          automatedNow);
}

PLACE_SDRAM_TEXT void AutoParam::paste(int32_t startPos, int32_t endPos, float scaleFactor,
                                       ModelStackWithAutoParam const* modelStack,
                                       CopiedParamAutomation* copiedParamAutomation, bool isPatchCable) {

	bool automatedBefore = isAutomated();
	int32_t effectiveLength = modelStack->getLoopLength();
	int32_t wrappedEndPos = endPos % effectiveLength;
	bool overwrittingEntireRegion = startPos == 0 && endPos >= effectiveLength;

	// Nothing to paste - and nodes[0] is dereferenced below.
	if (copiedParamAutomation->nodes == nullptr || copiedParamAutomation->numNodes == 0) {
		if constexpr (ALPHA_OR_BETA_VERSION) {
			FREEZE_WITH_ERROR("E453");
		}
		return;
	}

	// Nothing of a region starting at or past the end lands within it, and the nodes kept the values at its edges
	// would go past the end, at startPos - 1, or wrap round into automation the paste doesn't cover.
	if (startPos >= effectiveLength) {
		return;
	}

	// The current automation value lives with the nodes, so deleting them all frees it. Kept, as the value held
	// between evaluations of the curve.
	bool held_with_nodes = automatedBefore && hasClipValueBinding();
	int64_t held_curve_value = held_with_nodes ? getCurveValue() : 0;

	// Save the current value at the start and end of the region w'ere pasting in to, before we start messing with it.
	// Nodes which keep them hold their whole offsets, which clamped values could lose.
	int64_t start_offset = getOffsetAtPos(startPos, modelStack);
	int64_t end_offset = getOffsetAtPos(wrappedEndPos, modelStack);

	// Clear out any nodes that already exiset in the region we're pasting in to
	int32_t iDeleteBegin = nodes.search(startPos, GREATER_OR_EQUAL);
	int32_t iDeleteEnd = nodes.search(endPos, GREATER_OR_EQUAL);
	int32_t numToDelete = iDeleteEnd - iDeleteBegin;
	if (numToDelete > 0) {
		nodes.deleteAtIndex(iDeleteBegin, numToDelete);
	}

	// Make sure that automation data before the paste region starts and after it ends aligns with what we're about to
	// put there
	// The offset a pasted node gets, to compare with the whole offset at each edge. The clipboard holds whole values,
	// so a curve past the parameter's range keeps its shape.
	auto pasted_offset = [&](const ParamNode& node) {
		int64_t value = node.offset;
		return (isPatchCable ? value >> 1 : value) - getNodeBase();
	};
	if (!overwrittingEntireRegion) {
		// The copied parameter automation always has a node at t=0, if that doesn't match the existing content we need
		// to insert a node right before it to preserve the automation before the paste. Before a clip's start is its
		// loop's end. The song's automation doesn't loop round: its length (Song::getLoopLength()) is the largest
		// position, so nothing comes before its start, and a node wrapped round to its end would sit past the longest
		// arrangement, where inserting time takes it past the largest position.
		bool song_start = startPos == 0 && modelStack->getTimelineCounterAllowNull() == modelStack->song;
		if (!song_start && start_offset != pasted_offset(copiedParamAutomation->nodes[0])) {
			int32_t ticksBeforeStart = 1;
			int32_t resetPos = (ticksBeforeStart > startPos) ? (effectiveLength + startPos) - ticksBeforeStart
			                                                 : (startPos - ticksBeforeStart);
			int32_t resetI = nodes.search(resetPos, GREATER_OR_EQUAL);
			ParamNode* resetNode = nodes.getElement(resetI);

			if (resetNode == nullptr || resetNode->pos != resetPos) {
				bool previousNodeInterpolated = resetNode != nullptr ? resetNode->interpolated : true;
				auto error = nodes.insertAtIndex(resetI);
				if (error != Error::NONE) {
					return;
				}

				resetNode = nodes.getElement(resetI);
				resetNode->pos = resetPos;
				resetNode->interpolated = previousNodeInterpolated;
				resetNode->offset = start_offset;
			}
			// A node already there is outside the paste, so it keeps its own value.
		}

		// If the final node does not match the value at the end position, we need to insert a node.
		ParamNode const& finalNode = copiedParamAutomation->nodes[copiedParamAutomation->numNodes - 1];
		if (end_offset != pasted_offset(finalNode)) {
			int32_t resetPos = 0;
			// The copied automation has a node that will overlap, need to insert 1-past-the-end
			if (finalNode.pos == endPos - startPos) {
				// wrappedEndPos+1 is always within the sequence length since a sequence length of 0 or 1 is probably
				// super broken in other places.
				resetPos = wrappedEndPos + 1;
			}
			else {
				resetPos = wrappedEndPos;
			}

			int32_t resetI = nodes.search(resetPos, GREATER_OR_EQUAL);
			ParamNode* resetNode = nodes.getElement(resetI);

			if (!resetNode || resetNode->pos != resetPos) {
				auto error = nodes.insertAtIndex(resetI);
				if (error != Error::NONE) {
					return;
				}

				resetNode = nodes.getElement(resetI);
				resetNode->pos = resetPos;
				resetNode->interpolated = finalNode.interpolated;
				resetNode->offset = end_offset;
			}
			// A node already there is outside the paste, so it keeps its own value.
		}
	}

	// Ok now paste the stuff
	int32_t minPos = 0;

	int32_t maxPos = std::min(endPos, effectiveLength);

	for (int32_t n = 0; n < copiedParamAutomation->numNodes; n++) {

		ParamNode* nodeSource = &copiedParamAutomation->nodes[n];

		int32_t newPos = startPos + (int32_t)roundf((float)nodeSource->pos * scaleFactor);

		// Make sure that with dividing and rounding, we're not overlapping the previous node - or past the end of the
		// screen / Clip
		if (newPos < minPos || newPos >= maxPos) {
			continue;
		}

		int32_t nodeDestI = nodes.insertAtKey(newPos);
		ParamNode* nodeDest = nodes.getElement(nodeDestI);
		if (!nodeDest) {
			return;
		}

		nodeDest->offset = pasted_offset(*nodeSource);
		nodeDest->interpolated = nodeSource->interpolated;

		minPos = newPos + 1;
	}

	// TODO: should the current value instantly change if we're playing?
	if (held_with_nodes && isAutomated()) {
		setCurveValue(held_curve_value);
	}

	nodes.testSequentiality("E440");

	modelStack->paramCollection->notifyParamModifiedInSomeWay(modelStack, getCurrentValue(), true, automatedBefore,
	                                                          isAutomated());
}

PLACE_SDRAM_TEXT void AutoParam::copy(int32_t startPos, int32_t endPos, CopiedParamAutomation* copiedParamAutomation,
                                      bool isPatchCable, ModelStackWithAutoParam const* modelStack) {

	// And if any of them are in the right zone...
	int32_t startI = nodes.search(startPos, GREATER_OR_EQUAL);
	int32_t endI = nodes.search(endPos, GREATER_OR_EQUAL);

	copiedParamAutomation->width = endPos - startPos;

	copiedParamAutomation->numNodes = endI - startI;

	bool insertingExtraNodeAtStart = false;

	if (copiedParamAutomation->numNodes) {
		ParamNode* firstNode = nodes.getElement(startI);
		if (firstNode->pos != startPos) {
			insertingExtraNodeAtStart = true;
			copiedParamAutomation->numNodes++;
		}
	}

	if (copiedParamAutomation->numNodes > 0) {
		// Allocate some memory for the nodes
		if (copiedParamAutomation->nodes != nullptr) {
			GeneralMemoryAllocator::get().dealloc(copiedParamAutomation->nodes);
		}

		copiedParamAutomation->nodes = (ParamNode*)GeneralMemoryAllocator::get().allocLowSpeed(
		    sizeof(ParamNode) * copiedParamAutomation->numNodes);

		if (!copiedParamAutomation->nodes) {
			copiedParamAutomation->numNodes = 0;
			display->displayError(Error::INSUFFICIENT_RAM);
			return;
		}

		int32_t n = 0;

		if (insertingExtraNodeAtStart) {
			ParamNode* newNode = &copiedParamAutomation->nodes[n];
			newNode->pos = 0;
			newNode->offset = int64_t{getNodeBase()} + getOffsetAtPos(startPos, modelStack);
			newNode->interpolated = false;

			if (isPatchCable) {
				newNode->offset = int64_t{newNode->offset} * 2;
			}

			n++;
		}

		// Fill in all the Nodes' details
		int32_t readingNodeI = startI;

		for (; n < copiedParamAutomation->numNodes; n++) {
			ParamNode* nodeToCopy = nodes.getElement(readingNodeI);
			ParamNode* newNode = &copiedParamAutomation->nodes[n];

			*newNode = *nodeToCopy;
			// The whole value, unclamped, so pasting keeps the curve's shape past the parameter's range.
			newNode->offset = int64_t{getNodeBase()} + nodeToCopy->offset;
			newNode->pos -= startPos;

			if (isPatchCable) {
				newNode->offset = int64_t{newNode->offset} * 2;
			}

			readingNodeI++;
		}
	}
}

// For MIDI CCs, which prior to V2.0 did interpolation.
// And MIDI pitch bend, which prior to V3.2 did interpolation.
// Returns error code.
// quantizationRShift would be 25 for 7-bit CC values (cos 32 - 25 == 7).
// Or it'd ideally be 18 for 14-bit pitch bend data, but that'd be a bit overkill.
Error AutoParam::makeInterpolationGoodAgain(int32_t clipLength, int32_t quantizationRShift) {

	if (nodes.getNumElements() <= 1) {
		return Error::NONE;
	}

	int32_t stopAtElement = nodes.getNumElements();

	for (int32_t i = 0; i < stopAtElement; i++) {
		ParamNode* thisNode = nodes.getElement(i);

		if (thisNode->interpolated) {
			int32_t prevI = i - 1;
			if (prevI == -1) {
				prevI = nodes.getNumElements() - 1;
			}
			ParamNode* prevNode = nodes.getElement(prevI);

			// This function deals with "small" values, which for CCs will be between -64 and 64. Yup, they're
			// bidirectional.

			int32_t this_small_value = rshift_round_signed(getNodeValue(thisNode) >> 1, quantizationRShift - 1);
			int32_t last_small_value = rshift_round_signed(getNodeValue(prevNode) >> 1, quantizationRShift - 1);

			int32_t small_value_change = this_small_value - last_small_value;

			int32_t absolute_small_value_change = small_value_change;
			int32_t gradientDirection = 1;
			if (absolute_small_value_change < 0) {
				absolute_small_value_change = -absolute_small_value_change;
				gradientDirection = -1;
			}
			if (absolute_small_value_change < 2) {
				continue;
			}

			int32_t prevNodePos = prevNode->pos;
			int32_t distance = thisNode->pos - prevNodePos;
			if (distance < 0) {
				distance += clipLength;
			}

			if (distance < 2) {
				continue;
			}

			bool is_steep = (distance < absolute_small_value_change);
			int32_t max_j = is_steep ? distance : absolute_small_value_change;
			for (int32_t j = 1; j < max_j; j++) {

				int32_t thisPos;
				int32_t newSmallValue;

				if (is_steep) {
					thisPos = prevNodePos + j;
					newSmallValue = last_small_value + small_value_change * j / distance;
				}
				else {
					thisPos = static_cast<int32_t>(
					    prevNodePos + ((static_cast<uint64_t>(distance) * j) / absolute_small_value_change));
					newSmallValue = last_small_value + j * gradientDirection;
				}

				if (thisPos >= clipLength) {
					thisPos -= clipLength;
				}

				int32_t newNodeI = nodes.insertAtKey(thisPos);
				if (newNodeI == -1) {
					return Error::INSUFFICIENT_RAM;
				}
				if (newNodeI <= i) {
					i++;
					stopAtElement++;
				}
				ParamNode* newNode = nodes.getElement(newNodeI);
				newNode->interpolated = true;

				int32_t newBigValue;
				if (newSmallValue == (1 << (31 - quantizationRShift))) {
					newBigValue = 2147483647; // E.g. if a CC value has come out as high as 64, make sure it fits into
					                          // the 32-bit signed number when we left-shift.
				}
				else {
					newBigValue = newSmallValue << quantizationRShift;
				}
				setNodeValue(newNode, newBigValue);
			}
		}
	}

	nodes.testSequentiality("E414");

	return Error::NONE;
}

void AutoParam::transposeCCValuesToChannelPressureValues() {
	for (int32_t i = 0; i < nodes.getNumElements(); i++) {
		ParamNode* thisNode = nodes.getElement(i);
		setNodeValue(thisNode, (getNodeValue(thisNode) >> 1) + (1 << 30));
	}

	setCurrentValueBasicForSetup((getCurrentValue() >> 1) + (1 << 30));
	// Removing the automation leaves the clip value, so it converts too, the nodes keeping their values.
	if (isAutomated() && hasClipValueBinding()) {
		setClipValueKeepingCurve((getClipValue() >> 1) + (1 << 30));
	}
}

/// this is used in arranger view to delete time between automation nodes (shift + <>)
// The song's curve plays, over its infinite loop length (AutoParamData::getOffsetAtPos()): before its first node, the
// first node's value if that's a ramp, else the last node's; between two nodes, the left one's value, or a ramp into
// the right one if that's a ramp; after its last node, the last node's value. The cut keeps both passages it leaves as
// they played: each tick before it plays what it did, and each tick after it what played the cut's length later. The
// nodes that needs follow from the curve's shape at the cut's two edges:
// - one tick before the cut, the end of a ramp running into it, at the value it reached there;
// - at 0, the first node's value, where every node from the first is cut and that node was a ramp: the passage before
//   the cut then no longer starts from it, so it would play the last node's value;
// - at the cut point, a step holding the value at the cut's far edge, unless a node is there, which becomes a step.
// A cut with no node in it needs none of them where the curve holds across it, or within the passage before the
// first node.
PLACE_SDRAM_TEXT void AutoParam::deleteTime(int32_t startPos, int32_t lengthToDelete,
                                            ModelStackWithAutoParam* modelStack) {

	// No need to do any revertability with an Action here - ParamCollection::backUpAllAutomatedParamsToAction() should
	// have already been called.

	int32_t endPos = startPos + lengthToDelete;
	int32_t numNodes = nodes.getNumElements();
	int32_t start = nodes.search(startPos, GREATER_OR_EQUAL);
	int32_t end = nodes.search(endPos, GREATER_OR_EQUAL);
	if (start >= numNodes) {
		return; // Nothing at or after the cut, so the curve holds the same value either side of it
	}
	bool cuts = end > start;
	// A ramp into the first node at or after the cut, from one before it. One between two equal values holds still, as
	// a step does.
	bool next_ramps = start > 0 && nodes.getElement(start)->interpolated
	                  && nodes.getElement(start)->offset != nodes.getElement(start - 1)->offset;
	if (cuts || next_ramps) {
		// The curve offsets the nodes need, read before anything changes. The curve has nodes, so through the copy of
		// this the render path keeps out of line.
		int32_t loop_length = modelStack->getLoopLength();
		bool node_at_end = end < numNodes && nodes.getElement(end)->pos == endPos;
		bool ramp_in = next_ramps && nodes.getElement(start - 1)->pos < startPos - 1;
		bool intro = start == 0 && startPos > 0 && nodes.getElement(0)->interpolated
		             && nodes.getElement(0)->offset != nodes.getElement(numNodes - 1)->offset;
		bool hold = !node_at_end;
		int64_t ramp_offset = ramp_in ? AutoParamData::getOffsetAtPos(startPos - 1, loop_length, false) : 0;
		int64_t intro_offset = nodes.getElement(0)->offset;
		int64_t hold_offset = hold ? AutoParamData::getOffsetAtPos(endPos, loop_length, false) : 0;

		// The nodes cut become those needed, and any more are reserved before anything changes. Without memory for
		// them, what plays at nodes the cut keeps, before the first node and after the last stays, and a passage at the
		// cut gives way: the one after it, which then runs on from the node before it. Where no node follows the cut,
		// the step there is the curve's last node, whose value the curve plays before its first: that stays, as the end
		// of the ramp into the cut, which then ends at the cut point instead.
		int32_t have = end - start;
		bool hold_ramps = false;
		auto needed = [&] { return static_cast<int32_t>(ramp_in || intro) + static_cast<int32_t>(hold); };
		while (needed() > have && nodes.insertAtIndex(start, needed() - have) != Error::NONE) {
			if (hold && ramp_in && end >= numNodes) {
				ramp_in = false;
				hold_ramps = true;
			}
			else if (hold) {
				hold = false;
			}
			else {
				ramp_in = intro = false;
			}
		}
		if (have > needed()) {
			nodes.deleteAtIndex(start + needed(), have - needed());
		}

		int32_t i = start;
		if (intro) {
			ParamNode* node = nodes.getElement(i++);
			node->pos = 0;
			node->offset = intro_offset;
			node->interpolated = false;
		}
		else if (ramp_in) {
			ParamNode* node = nodes.getElement(i++);
			node->pos = startPos - 1;
			node->offset = ramp_offset;
			node->interpolated = true;
		}
		if (hold) {
			ParamNode* node = nodes.getElement(i++);
			node->pos = startPos;
			node->offset = hold_offset;
			node->interpolated = hold_ramps;
		}
		else if (node_at_end) {
			nodes.getElement(i)->interpolated = false;
		}
		start = i;
	}
	for (int32_t i = start; i < nodes.getNumElements(); i++) {
		nodes.getElement(i)->pos -= lengthToDelete;
	}
}

/// Undoes insertTime(): the nodes after the time inserted move back, so the curve is as it was.
PLACE_SDRAM_TEXT void AutoParam::removeInsertedTime(int32_t pos, int32_t lengthInserted) {
	int32_t start = nodes.search(pos, GREATER_OR_EQUAL);
	int32_t end = nodes.search(pos + lengthInserted, GREATER_OR_EQUAL);
	// Nothing is in the time inserted while undoing it, as later edits are undone first.
	if (end > start) {
		nodes.deleteAtIndex(start, end - start);
	}
	for (int32_t i = start; i < nodes.getNumElements(); i++) {
		nodes.getElement(i)->pos -= lengthInserted;
	}
}

/// this is used in arranger view to insert time between automation nodes (shift + <>)
void AutoParam::insertTime(int32_t pos, int32_t lengthToInsert) {
	int32_t start = nodes.search(pos, GREATER_OR_EQUAL);

	for (int32_t i = start; i < nodes.getNumElements(); i++) {
		ParamNode* node = nodes.getElement(i);
		node->pos += lengthToInsert;
	}
}

// Offset must be either 1 or -1.
void AutoParam::moveRegionHorizontally(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t length,
                                       int32_t offset, int32_t lengthBeforeLoop, Action* action) {

	if (!nodes.getNumElements()) {
		return;
	}

	if (action) {
		action->recordParamChangeDefinitely(modelStack, false);
	}

	if (length == lengthBeforeLoop) {
justShiftEverything:
		shiftHorizontally(offset, lengthBeforeLoop);
		return;
	}

	int32_t endPos = pos + length;
	if (endPos > lengthBeforeLoop) { // Wrap

		endPos -= lengthBeforeLoop;
		int32_t resultingIndexes[2];
		{
			int32_t searchTerms[2];
			searchTerms[0] = endPos;
			searchTerms[1] = pos;
			nodes.searchDual(searchTerms, resultingIndexes);
		}

		if (resultingIndexes[0] == resultingIndexes[1]) {
			goto justShiftEverything;
		}

		// Moving right...
		if (offset == 1) {

			// If anything after wrap...
			if (resultingIndexes[0]) {
				// If rightmost node collides with endPos, delete it
				int32_t rightMostIndex = resultingIndexes[0] - 1;
				ParamNode* rightMost = nodes.getElement(rightMostIndex);
				if (rightMost->pos >= endPos - 1) {
					nodes.deleteAtIndex(rightMostIndex);
					resultingIndexes[0]--;
					resultingIndexes[1]--;
				}
			}

			// And if anything before wrap...
			if (resultingIndexes[1] < nodes.getNumElements()) {
				int32_t indexBeforeWrap = nodes.getNumElements() - 1;
				ParamNode* nodeBeforeWrap = nodes.getElement(indexBeforeWrap);

				// If that needs to move right and wrap around...
				if (nodeBeforeWrap->pos >= lengthBeforeLoop - 1) {
					ParamNode tempNode = *nodeBeforeWrap;
					nodes.deleteAtIndex(indexBeforeWrap, 1, false);
					nodes.insertAtIndex(0); // Shouldn't be able to fail....
					ParamNode* nodeAfterWrap = nodes.getElement(0);
					*nodeAfterWrap = tempNode;
					nodeAfterWrap->pos = -1; // It'll get incremented below
					resultingIndexes[0]++;
					resultingIndexes[1]++;
				}
			}

			for (int32_t i = 0; i < resultingIndexes[0]; i++) { // After wrap
				nodes.getElement(i)->pos++;
			}
			for (int32_t i = resultingIndexes[1]; i < nodes.getNumElements(); i++) { // Before wrap
				nodes.getElement(i)->pos++;
			}
		}

		// Moving left
		else {
			// If there's anything after the wrap...
			if (resultingIndexes[0]) {
				ParamNode* nodeAfterWrap = nodes.getElement(0);
				// If we need to wrap it around to the end...
				if (nodeAfterWrap->pos == 0) {
					ParamNode tempNode = *nodeAfterWrap;
					int32_t rightMostIndex = nodes.getNumElements() - 1;
					nodes.deleteAtIndex(0, 1, false);
					nodes.insertAtIndex(rightMostIndex); // Surely can't fail
					ParamNode* rightMostNode = nodes.getElement(rightMostIndex);
					*rightMostNode = tempNode;
					rightMostNode->pos = lengthBeforeLoop; // It'll get decremented below.
					resultingIndexes[0]--;
					resultingIndexes[1]--;
				}
			}

			// And now if our left edge is going to eat into anything...
			if (resultingIndexes[1] && resultingIndexes[1] < nodes.getNumElements()) {
				int32_t prevNodeIndex = resultingIndexes[1] - 1;
				ParamNode* prevNode = nodes.getElement(prevNodeIndex);
				if (prevNode->pos >= pos - 1) {
					nodes.deleteAtIndex(prevNodeIndex);
					resultingIndexes[1]--;
				}
			}
		}

		for (int32_t i = 0; i < resultingIndexes[0]; i++) { // After wrap
			nodes.getElement(i)->pos--;
		}
		for (int32_t i = resultingIndexes[1]; i < nodes.getNumElements(); i++) { // Before wrap
			nodes.getElement(i)->pos--;
		}
	}

	else { // No wrap
		int32_t resultingIndexes[2];
		{
			int32_t searchTerms[2];
			searchTerms[0] = pos;
			searchTerms[1] = endPos;
			nodes.searchDual(searchTerms, resultingIndexes);
		}

		if (!resultingIndexes[0] && resultingIndexes[1] == nodes.getNumElements()) {
			goto justShiftEverything;
		}

		if (resultingIndexes[1] != resultingIndexes[0]) { // Hmm I don't think we quite want to do this check...

			// If moving them right, that's pretty easy. Nothing can even wrap because our moving bit slams into a brick
			// wall to the right.
			if (offset == 1) {

				// If rightmost node collides with endPos, delete it
				int32_t rightMostIndex = resultingIndexes[1] - 1;
				ParamNode* rightMost = nodes.getElement(rightMostIndex);
				if (rightMost->pos >= endPos - 1) {
					nodes.deleteAtIndex(rightMostIndex);
					resultingIndexes[1]--;
				}

				for (int32_t i = resultingIndexes[0]; i < resultingIndexes[1]; i++) {
					nodes.getElement(i)->pos++;
				}
			}

			// Moving left
			else {

				// If there's anything to the left that we'll eat into...
				if (resultingIndexes[0] > 0) {

					int32_t prevNodeIndex = resultingIndexes[0] - 1;
					ParamNode* prevNode = nodes.getElement(prevNodeIndex);
					if (prevNode->pos >= pos - 1) {
						nodes.deleteAtIndex(prevNodeIndex);
						resultingIndexes[0]--;
						resultingIndexes[1]--;
					}
				}

				// Or if we don't have space to the left...
				else {
					ParamNode* leftMostNode = nodes.getElement(resultingIndexes[0]);
					if (leftMostNode->pos) {} // All good - it can go left
					else {
						// Ok, we have to wrap it.
						// Delete any node at the far right of the loop
						int32_t lastNodeIndex = nodes.getNumElements() - 1;
						ParamNode* lastNode = nodes.getElement(lastNodeIndex);

						// Well actually, if it's right there, we'll just reuse it and delete our old one
						if (lastNode->pos == lengthBeforeLoop - 1) {
							*lastNode = *leftMostNode;
						}

						// Otherwise, have to delete our old one and put a new one at the end.
						else {
							ParamNode tempNode = *leftMostNode;
							nodes.deleteAtIndex(0, 1, false);
							nodes.insertAtIndex(lastNodeIndex); // Yes, lastNodeIndex is still correct. And, this really
							                                    // shouldn't be able to give an error...
							lastNode = nodes.getElement(lastNodeIndex);
							*lastNode = tempNode;
						}

						lastNode->pos = lengthBeforeLoop - 1;
						resultingIndexes[1]--; // There's one less node we'll have to move below
					}
				}

				for (int32_t i = resultingIndexes[0]; i < resultingIndexes[1]; i++) {
					nodes.getElement(i)->pos--;
				}
			}
		}
	}
}

PLACE_SDRAM_TEXT void AutoParam::nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop,
                                                                 Action* action,
                                                                 ModelStackWithAutoParam const* modelStack) {
	int32_t nodeI = nodes.searchExact(pos);
	if (nodeI != -1) {

		if (action) {
			action->recordParamChangeDefinitely(modelStack, false);
		}

		ParamNode* node = (ParamNode*)nodes.getElementAddress(nodeI);
		if (!node->interpolated) {

			int32_t newNodePos = pos + offset;
			int32_t nextNodeI;

			// A single node is legal. With nothing else to collide with or order against, just move it (wrapping if
			// needed) - the wrap logic below assumes at least one other node and would index out of bounds.
			if (nodes.getNumElements() == 1) {
				if (newNodePos < 0) {
					newNodePos += lengthBeforeLoop;
				}
				else if (newNodePos >= lengthBeforeLoop) {
					newNodePos -= lengthBeforeLoop;
				}
				node->pos = newNodePos;
			}

			// If that's caused wrapping left...
			else if (newNodePos < 0) {
				newNodePos += lengthBeforeLoop;
				nextNodeI = nodes.getNumElements() - 2; // Subtract 2 instead of the normal 1 cos we're about to delete
				                                        // one element before doing anything with this index number

doWrap:
				// The single-node case is handled above, so there must be at least 2 nodes here
				if (ALPHA_OR_BETA_VERSION && nodes.getNumElements() == 1) {
					FREEZE_WITH_ERROR("E335");
				}
				int64_t our_value = node->offset; // Grab this before deleting stuff

				// Delete the old node
				nodes.deleteAtIndex(nodeI);

				ParamNode* nextNode = (ParamNode*)nodes.getElementAddress(nextNodeI);

				// If that next node is at the pos we're wanting to nudge to, and would hence get deleted, we can just
				// copy to it. That can leave a single node, which holds the nudged value everywhere: emptying the curve
				// would expose the clip value under it.
				if (nextNode->pos == newNodePos) {
					goto setNodeValue; // NOLINT(cppcoreguidelines-avoid-goto)
				}

				// Otherwise, create a new node - at its sorted position. Wrapping left lands it at the end, but
				// wrapping right lands it at the start, so it can't just go on the end.
				else {
					nextNodeI = nodes.search(newNodePos, GREATER_OR_EQUAL);
					{
						Error error = nodes.insertAtIndex(
						    nextNodeI); // This shouldn't be able to fail, cos we just deleted a node
						if (error != Error::NONE) {
							FREEZE_WITH_ERROR("E333");
							goto finishedNudging; // Don't write to the element that wasn't created
						}
					}

					nextNode = (ParamNode*)nodes.getElementAddress(nextNodeI);
					nextNode->pos = newNodePos;

setNodeValue:
					nextNode->offset = our_value;
					nextNode->interpolated = false;
				}
			}

			// Or if wrapping right...
			else if (newNodePos >= lengthBeforeLoop) {
				newNodePos -= lengthBeforeLoop;
				nextNodeI = 0;
				goto doWrap;
			}

			// Or if no wrapping
			else {

				// Nudge our node
				nextNodeI = nodeI + offset;
				node->pos = newNodePos;

				// If no previously existing nodes further in that direction at all, that's easy
				if (nextNodeI < 0 || nextNodeI >= nodes.getNumElements()) {}

				// Or if some node, have a look at it, and delete it if it's been collided with
				else {
					ParamNode* nextNode = (ParamNode*)nodes.getElementAddress(nextNodeI);
					if (nextNode->pos == newNodePos) {
						nodes.deleteAtIndex(nextNodeI);
					}
				}
			}
		}
	}

finishedNudging:
	if (!nodes.getNumElements()) {
		clearAutomationOffset();
		resetInterpolationIncrement(); // In case we were interpolating.
	}

	nodes.testSequentiality("E334");
}

void AutoParam::notifyPingpongOccurred(bool use_float_interpolation) {
	reverseInterpolationIncrement(use_float_interpolation);
}

// The nodes in [pos, pos + regionLength), which may wrap past loopLength
PLACE_SDRAM_TEXT AutoParam::NodeRegion AutoParam::findNodeRegion(int32_t pos, int32_t regionLength,
                                                                 int32_t loopLength) {
	int32_t stopAt = pos + regionLength;
	int32_t durationAfterWrap = (stopAt - loopLength);

	int32_t searchTerms[2];
	searchTerms[0] = pos;
	searchTerms[1] = stopAt;
	int32_t resultingIndexes[2];

	nodes.searchDual(searchTerms, resultingIndexes);

	NodeRegion region{resultingIndexes[0], resultingIndexes[1] - resultingIndexes[0], 0};
	if (durationAfterWrap > 0) {
		region.numAfterWrap = nodes.search(durationAfterWrap, GREATER_OR_EQUAL);
	}
	return region;
}

// Copies the region's nodes into record, positioned relative to pos. False if there's no memory for them.
PLACE_SDRAM_TEXT bool AutoParam::copyNodeRegion(NodeRegion region, int32_t pos, int32_t loopLength,
                                                StolenParamNodes* record) {
	int32_t numNodesTotal = region.numBeforeWrap + region.numAfterWrap;
	if (!numNodesTotal) {
		return true;
	}
	void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(numNodesTotal * sizeof(ParamNode));
	if (!memory) {
		return false;
	}
	ParamNode* copiedNodes = (ParamNode*)memory;
	record->nodes = copiedNodes;
	record->num = numNodesTotal;
	record->base = getNodeBase();

	int32_t destI = 0;
	auto copyRun = [&](int32_t sourceI, int32_t stopAtI) {
		for (; sourceI < stopAtI; sourceI++, destI++) {
			memcpy(&copiedNodes[destI], nodes.getElementAddress(sourceI), sizeof(ParamNode));
			copiedNodes[destI].pos -= pos;
			if (copiedNodes[destI].pos < 0) {
				copiedNodes[destI].pos += loopLength;
			}
		}
	};
	copyRun(region.firstI, region.firstI + region.numBeforeWrap);
	copyRun(0, region.numAfterWrap); // The nodes after the wrap, at the start of the array
	return true;
}

PLACE_SDRAM_TEXT bool AutoParam::copyNodes(int32_t pos, int32_t regionLength, int32_t loopLength,
                                           StolenParamNodes* record) {
	return copyNodeRegion(findNodeRegion(pos, regionLength, loopLength), pos, loopLength, record);
}

PLACE_SDRAM_TEXT void AutoParam::stealNodes(ModelStackWithAutoParam const* modelStack, int32_t pos,
                                            int32_t regionLength, int32_t loopLength, Action* action,
                                            StolenParamNodes* stolenNodeRecord) {
	NodeRegion region = findNodeRegion(pos, regionLength, loopLength);

	if (stolenNodeRecord && (region.numBeforeWrap || region.numAfterWrap)) {
		if (action) {
			action->recordParamChangeIfNotAlreadySnapshotted(modelStack);
		}
		copyNodeRegion(region, pos, loopLength, stolenNodeRecord);
	}

	// Now actually delete the source Nodes
	if (region.numBeforeWrap) {
		nodes.deleteAtIndex(region.firstI, region.numBeforeWrap);
	}

	if (region.numAfterWrap) {
		nodes.deleteAtIndex(0, region.numAfterWrap);
	}

	nodes.testSequentiality("E424");
}

PLACE_SDRAM_TEXT void AutoParam::insertStolenNodes(ModelStackWithAutoParam const* modelStack, int32_t pos,
                                                   int32_t regionLength, int32_t loopLength, Action* action,
                                                   StolenParamNodes* stolenNodeRecord) {

	bool wasAutomatedBefore = isAutomated();

	if (action) {
		action->recordParamChangeIfNotAlreadySnapshotted(modelStack);
	}

	// First, clear the area
	stealNodes(modelStack, pos, regionLength, loopLength, action);

	// This is really inefficient.
	for (int32_t sourceI = 0; sourceI < stolenNodeRecord->num; sourceI++) {
		ParamNode* stolenNode = &stolenNodeRecord->nodes[sourceI];
		if (stolenNode->pos >= regionLength) {
			break; // If our destination region is shorter than that of the stolen nodes
		}
		int32_t destPos = stolenNode->pos + pos;
		if (destPos >= loopLength) {
			destPos -= loopLength;
		}

		int32_t destI = nodes.insertAtKey(destPos);
		if (destI == -1) {
			break;
		}
		ParamNode* destNode = (ParamNode*)nodes.getElementAddress(destI);

		memcpy(destNode, stolenNode, sizeof(ParamNode));
		destNode->offset += int64_t{stolenNodeRecord->base} - getNodeBase();
		//*destNode = *stolenNode;
		destNode->pos = destPos;
	}

	modelStack->paramCollection->notifyParamModifiedInSomeWay(modelStack, getCurrentValue(), true, wasAutomatedBefore,
	                                                          isAutomated());

	nodes.testSequentiality("E423");
}

// Disregards a node that's right at pos.
// Maybe I ought to make this take cut-points into consideration... but I can't see a need yet...
int32_t AutoParam::getDistanceToNextNode(ModelStackWithAutoParam const* modelStack, int32_t pos, bool reversed) {

	int32_t effectiveLength = modelStack->getLoopLength();

	if (!nodes.getNumElements()) {
		return effectiveLength;
	}

	int32_t i = nodes.search(pos + !reversed, GREATER_OR_EQUAL) - reversed;
	if (i == -1) {
		i = nodes.getNumElements() - 1;
	}
	else if (i == nodes.getNumElements()) {
		i = 0;
	}

	ParamNode* node = (ParamNode*)nodes.getElementAddress(i);

	int32_t distance = node->pos - pos;
	if (reversed) {
		distance = -distance;
	}
	if (distance <= 0) {
		distance += effectiveLength;
	}

	return distance;
}

/*
    for (int32_t i = 0; i < nodes.getNumElements(); i++) {
        ParamNode* thisNode = nodes.getElement(i);

    }
 */
