/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "modulation/midi/midi_param_collection.h"
#include "definitions_cxx.hpp"
#include "gui/views/automation_view.h"
#include "io/midi/midi_engine.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param_snapshot.h"
#include "modulation/midi/midi_param.h"
#include "modulation/params/param_control.h"
#include "processing/engines/audio_engine.h"
#include "storage/storage_manager.h"

MIDIParamCollection::MIDIParamCollection(ParamCollectionSummary* summary)
    : ParamCollection(sizeof(MIDIParamCollection), summary) {

	// Just to indicate there could be some automation, cos we don't actually use this variable properly.
	// TODO: at least make this go to 0 when no MIDIParams present.
	summary->whichParamsAreAutomated[0] = 1;
	summary->whichParamsAreInterpolating[0] = 0;
}

MIDIParamCollection::~MIDIParamCollection() {
	deleteAllParams(NULL, false);
}

PLACE_SDRAM_TEXT void MIDIParamCollection::deleteParam(int32_t cc) {
	MIDIParam* entry = params.getParamFromCC(cc);
	if (entry == nullptr) {
		return;
	}
	entry->param.deleteAutomationBasicForSetup();
	params.deleteAtKey(cc);
}

void MIDIParamCollection::deleteAllParams(Action* action, bool deleteStorageToo) {
	for (int32_t i = 0; i < params.getNumElements(); i++) {
		MIDIParam* midiParam = params.getElement(i);

		if (action) {
			midiParam->clearAutomation();
		}
		midiParam->~MIDIParam();
	}

	if (deleteStorageToo) {
		params.empty();
	}
}

void MIDIParamCollection::tickTicks(int32_t numTicks, ModelStackWithParamCollection* modelStack) {
	for (int32_t i = 0; i < params.getNumElements(); i++) {
		MIDIParam* midiParam = params.getElement(i);
		AutoParam* param = &midiParam->param;

		bool use_float_interpolation =
		    shouldInterpolateWithFloat(modelStack->addParamId(static_cast<int32_t>(midiParam->cc)));
		if (param->hasInterpolationIncrement(use_float_interpolation)) {
			AutomationStep step;
			// MIDI values have no resolved render values to refresh.
			bool should_notify = param->tickTicks(numTicks, use_float_interpolation, step, nullptr);
			if (should_notify) { // Should always actually be true...
				ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(midiParam->cc, param);
				notifyParamValueModified(modelStackWithAutoParam, step.oldValue, step.newValue, false, true, true);
			}
		}
	}
}

void MIDIParamCollection::beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) {
	params.beenCloned(); // Copies memory for all of params

	// And now, copy the memory for the automation data that each member of params references
	for (int32_t i = 0; i < params.getNumElements(); i++) {
		params.getElement(i)->param.beenCloned(copyAutomation, reverseDirectionWithLength);
	}
}

void MIDIParamCollection::setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) {

	// Each automated CC notifies its value here, changed or not. The first start after a load which can send them,
	// e.g. not muted, sends them all.
	sending_every_value_ = unsent_since_load_;
	sent_every_value_ = false;
	// Bend param is the only one which is actually gonna maybe want to set up some interpolation -
	// but for the other ones we still need to initialize them and crucially make sure automation overriding is
	// switched off
	for (int32_t i = 0; i < params.getNumElements(); i++) {
		MIDIParam* midiParam = params.getElement(i);
		AutoParam* param = &midiParam->param;
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(midiParam->cc, param);

		ParameterPlaybackScope scope(param->data(), nullptr);
		param->setPlayPos(pos, modelStackWithAutoParam, reversed);
	}
	unsent_since_load_ = unsent_since_load_ && !sent_every_value_;
	sending_every_value_ = false;

	ParamCollection::setPlayPos(pos, modelStack, reversed);
}

void MIDIParamCollection::generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength,
                                          uint32_t newLength, bool shouldPingpong) {
	for (int32_t i = 0; i < params.getNumElements(); i++) {
		MIDIParam* midiParam = params.getElement(i);
		midiParam->param.generateRepeats(oldLength, newLength, shouldPingpong);
	}
}

void MIDIParamCollection::appendParamCollection(ModelStackWithParamCollection* modelStack,
                                                ModelStackWithParamCollection* otherModelStack, int32_t oldLength,
                                                int32_t reverseThisRepeatWithLength, bool pingpongingGenerally) {

	MIDIParamCollection* otherMIDIParamCollection = (MIDIParamCollection*)otherModelStack->paramCollection;
	for (int32_t i = 0; i < otherMIDIParamCollection->params.getNumElements(); i++) {
		MIDIParam* otherMidiParam = otherMIDIParamCollection->params.getElement(i);

		// Find param in *this* collection for the same CC. There should be one
		int32_t j = params.searchExact(otherMidiParam->cc);

		if (j != -1) {
			MIDIParam* midiParam = params.getElement(j);
			midiParam->param.appendParam(&otherMidiParam->param, oldLength, reverseThisRepeatWithLength,
			                             pingpongingGenerally);
		}
	}

	ticksTilNextEvent = 0;
}

void MIDIParamCollection::trimToLength(uint32_t newLength, int32_t oldLength, ModelStackWithParamCollection* modelStack,
                                       Action* action, bool maySetupPatching) {
	for (int32_t i = 0; i < params.getNumElements(); i++) {
		MIDIParam* midiParam = params.getElement(i);
		AutoParam* param = &midiParam->param;
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(midiParam->cc, param);

		bool was_automated = param->isAutomated();
		int32_t old_value = param->getCurrentValue();
		param->trimToLength(newLength, oldLength, action, modelStackWithAutoParam);
		if (was_automated && !param->isAutomated()) {
			notifyParamModifiedInSomeWay(modelStackWithAutoParam, old_value, true, true, false);
		}
	}
	ticksTilNextEvent = 0;
}

void MIDIParamCollection::shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount,
                                            int32_t effectiveLength) {
	for (int32_t i = 0; i < params.getNumElements(); i++) {
		MIDIParam* midiParam = params.getElement(i);
		midiParam->param.shiftHorizontally(amount, effectiveLength);
	}
}

void MIDIParamCollection::processCurrentPos(ModelStackWithParamCollection* modelStack, int32_t ticksSkipped,
                                            bool reversed, bool didPingpong, bool mayInterpolate) {

	ticksTilNextEvent -= ticksSkipped;
	if (ticksTilNextEvent <= 0) {
		bool interpolating = false;

		ticksTilNextEvent = 2147483647;

		for (int32_t i = 0; i < params.getNumElements(); i++) {
			MIDIParam* midiParam = params.getElement(i);
			AutoParam* param = &midiParam->param;
			ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(midiParam->cc, param);

			// Interpolation is set up here but applied by tickTicks(), since MIDI can't interpolate per sample
			ParameterPlaybackScope scope(param->data(), nullptr);
			int32_t ticksTilNextEventThisParam =
			    param->processCurrentPos(modelStackWithAutoParam, reversed, didPingpong, true, true);
			ticksTilNextEvent = std::min(ticksTilNextEvent, ticksTilNextEventThisParam);
			if (param->hasInterpolationIncrement(shouldInterpolateWithFloat(modelStackWithAutoParam))) {
				interpolating = true;
			}
		}
		modelStack->summary->whichParamsAreInterpolating[0] = static_cast<uint32_t>(interpolating);
	}
}

void MIDIParamCollection::remotelySwapParamState(AutoParamState* state, ModelStackWithParamId* modelStack) {

	MIDIParam* midiParam = params.getOrCreateParamFromCC(modelStack->paramId);
	if (!midiParam) {
		return;
	}

	AutoParam* param = &midiParam->param;

	ModelStackWithAutoParam* modelStackWithParam = modelStack->addAutoParam(param);

	param->swapState(state, modelStackWithParam);
}

void MIDIParamCollection::deleteAllAutomation(Action* action, ModelStackWithParamCollection* modelStack) {

	for (int32_t i = 0; i < params.getNumElements(); i++) {
		MIDIParam* midiParam = params.getElement(i);

		if (midiParam->param.isAutomated()) {
			ModelStackWithAutoParam* modelStackWithParam = modelStack->addAutoParam(midiParam->cc, &midiParam->param);
			midiParam->param.deleteAutomation(action, modelStackWithParam);
		}
	}
}

ModelStackWithAutoParam* MIDIParamCollection::getAutoParamFromId(ModelStackWithParamId* modelStack,
                                                                 bool allowCreation) {
	int32_t defaultValue = 0;
	MIDIParam* midiParam = params.getOrCreateParamFromCC(modelStack->paramId, defaultValue, allowCreation);
	AutoParam* param = NULL;
	if (midiParam) {
		param = &midiParam->param;
	}
	return modelStack->addAutoParam(param);
}

int32_t MIDIParamCollection::autoparamValueToCC(int32_t newValue) {
	int32_t rShift = 25;
	int32_t roundingAmountToAdd = 1 << (rShift - 1);
	int32_t maxValue = 2147483647 - roundingAmountToAdd;

	if (newValue > maxValue) {
		newValue = maxValue;
	}
	return (newValue + roundingAmountToAdd) >> rShift;
}
void MIDIParamCollection::sendMIDI(MIDISource source, int32_t masterChannel, int32_t cc, int32_t newValue,
                                   int32_t midiOutputFilter) {
	int32_t newValueSmall = autoparamValueToCC(newValue);

	midiEngine.sendCC(source, masterChannel, cc, newValueSmall + 64,
	                  midiOutputFilter); // TODO: get master channel
}

// For MIDI CCs, which prior to V2.0 did interpolation
// Returns error code
Error MIDIParamCollection::makeInterpolatedCCsGoodAgain(int32_t clipLength) {

	for (int32_t i = 0; i < params.getNumElements(); i++) {
		MIDIParam* midiParam = params.getElement(i);

		if (midiParam->cc >= 120) {
			return Error::NONE;
		}
		Error error = midiParam->param.makeInterpolationGoodAgain(clipLength, 25);
		if (error != Error::NONE) {
			return error;
		}
	}

	return Error::NONE;
}

void MIDIParamCollection::grabValuesFromPos(uint32_t pos, ModelStackWithParamCollection* modelStack) {
	for (int32_t i = 0; i < params.getNumElements(); i++) {
		MIDIParam* midiParam = params.getElement(i);

		AutoParam* param = &midiParam->param;

		// With MIDI, we only want to send these out if the param is actually automated and the value is
		// actually different
		if (param->isAutomated()) {

			int32_t oldValue = param->getCurrentValue();
			ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(midiParam->cc, param);
			bool should_send = false;
			{
				ParameterPlaybackScope scope(param->data(), nullptr);
				should_send = midiParam->grabValueFromPos(pos, modelStackWithAutoParam->getLoopLength());
			}

			if (should_send) {
				notifyParamModifiedInSomeWay(modelStackWithAutoParam, oldValue, false, true, true);
			}
		}
	}
}

PLACE_SDRAM_TEXT void MIDIParamCollection::nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset,
                                                                           int32_t lengthBeforeLoop, Action* action,
                                                                           ModelStackWithParamCollection* modelStack) {

	for (int32_t i = 0; i < params.getNumElements(); i++) {
		MIDIParam* midiParam = params.getElement(i);
		AutoParam* param = &midiParam->param;
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(midiParam->cc, param);

		bool was_automated = param->isAutomated();
		int32_t old_value = param->getCurrentValue();
		param->nudgeNonInterpolatingNodesAtPos(pos, offset, lengthBeforeLoop, action, modelStackWithAutoParam);
		if (was_automated && !param->isAutomated()) {
			notifyParamModifiedInSomeWay(modelStackWithAutoParam, old_value, true, true, false);
		}
	}
}

void MIDIParamCollection::notifyParamValueModified(ModelStackWithAutoParam const* modelStack, int32_t oldValue,
                                                   int32_t newValue, bool automationChanged, bool automatedBefore,
                                                   bool automatedNow) {
	ParamCollection::notifyParamValueModified(modelStack, oldValue, newValue, automationChanged, automatedBefore,
	                                          automatedNow);

	bool clip_active =
	    !modelStack->timelineCounterIsSet() || static_cast<Clip*>(modelStack->getTimelineCounter())->isActiveOnOutput();
	if ((clip_active || !InactiveClipsSilent::silent)
	    && deluge::modulation::params::AutomationTransition{.before = automatedBefore, .after = automatedNow}.sendMidi(
	        modelStack->song->isOutputActiveInArrangement(static_cast<MIDIInstrument*>(modelStack->modControllable)),
	        clip_active)) {
		auto new_v = newValue;
		sent_every_value_ = sent_every_value_ || sending_every_value_;
		bool current_value_changed = sending_every_value_
		                             || modelStack->modControllable->valueChangedEnoughToMatter(
		                                 oldValue, new_v, getParamKind(), modelStack->paramId);
		if (current_value_changed) {
			MIDIInstrument* instrument = (MIDIInstrument*)modelStack->modControllable;
			int32_t midiOutputFilter = instrument->getChannel();
			int32_t masterChannel = instrument->getOutputMasterChannel();
			sendMIDI(instrument, masterChannel, modelStack->paramId, modelStack->autoParam->getCurrentValue(),
			         midiOutputFilter);
		}
	}
}

Error MIDIParamCollection::readLayeredParam(AutoParam& param, Deserializer& reader, int32_t readAutomationUpToPos) {
	Error error = param.readLayeredFromFile(reader, readAutomationUpToPos);
	// A string this firmware doesn't read leaves the parameter as it was, so nothing new needs sending.
	if (error == Error::FILE_UNSUPPORTED) {
		return error;
	}
	param.clearAutomationOffset();
	unsent_since_load_ = true;
	return error;
}

Error MIDIParamCollection::readLegacyParam(AutoParam& param, Deserializer& reader, int32_t readAutomationUpToPos) {
	Error error = param.readFromFile(reader, readAutomationUpToPos);
	if (error == Error::NONE) {
		unsent_since_load_ = true;
	}
	return error;
}

bool MIDIParamCollection::mayParamInterpolate(int32_t paramId) {
	return true;
}

int32_t MIDIParamCollection::knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack) {
	return ParamCollection::knobPosToParamValue(knobPos, modelStack);
}

void MIDIParamCollection::notifyPingpongOccurred(ModelStackWithParamCollection* modelStack) {
	ParamCollection::notifyPingpongOccurred(modelStack);

	for (int32_t i = 0; i < params.getNumElements(); i++) {
		MIDIParam* midiParam = params.getElement(i);
		midiParam->param.notifyPingpongOccurred(
		    shouldInterpolateWithFloat(modelStack->addParamId(static_cast<int32_t>(midiParam->cc))));
	}
}

void MIDIParamCollection::writeToFile(Serializer& writer) {
	if (params.getNumElements()) {

		writer.writeOpeningTag("midiParams");

		// Writing can run playback and MIDI input, which may edit a CC's curve or add a CC, moving the entries.
		// Write each entry from a copy made before any of its writes, and go on to the next CC number up, which
		// an entry added meanwhile doesn't change.
		int32_t last_cc = -1;
		for (int32_t i = 0; i < params.getNumElements(); i++) {
			MIDIParam* midiParam = params.getElement(i);
			int32_t cc = midiParam->cc;
			if (cc <= last_cc) {
				continue;
			}
			last_cc = cc;
			AutoParamSnapshot copy;
			if (!copy.take(midiParam->param, &midiParam->clipValue)) {
				writer.reportError(Error::INSUFFICIENT_RAM);
			}

			// Attributes, so the string is quoted in JSON as in XML.
			writer.writeOpeningTagBeginning("param");
			if (cc == CC_NUMBER_NONE) { // Why would I have put this in here?
				writer.writeAttribute("cc", "none");
			}
			else {
				writer.writeAttribute("cc", cc);
			}
			writer.insertCommaIfNeeded();
			writer.write("\n");
			writer.printIndents();
			writer.writeTagNameAndSeperator("valueLayered");
			writer.write("\"");
			copy.param().writeLayeredToFile(writer);
			writer.write("\"");
			writer.closeTag();
		}

		writer.writeClosingTag("midiParams");
	}
}

/*
    for (int32_t i = 0; i < params.getNumElements(); i++) {
        MIDIParam* midiParam = params.getElement(i);

    }
*/

void MIDIParamCollection::clipValueChanged(ModelStackWithAutoParam const* modelStack) {
	modelStack->autoParam->clipValueChangedLocally(nullptr);
}

ClipParamValue* MIDIParamCollection::getClipValueStorage(int32_t cc) {
	auto* entry = params.getParamFromCC(cc);
	return (entry != nullptr) ? &entry->clipValue : nullptr;
}

int32_t MIDIParamCollection::getValueForControl(int32_t cc, ModelStackWithThreeMainThings const* modelStack) {
	using namespace deluge::modulation::params;
	return params.getValueForControl(
	    cc, controlLayer(Kind::MIDI, true, controlsEditClipValue(modelStack), getLinkedOutput(modelStack) != nullptr));
}
