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

#include "model/instrument/midi_instrument.h"
#include "definitions_cxx.hpp"
#include "dsp/core/fixed_point.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/ui.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "io/debug/log.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_transpose.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/midi_cc_model.h"
#include "model/edits/param_address_for.h"
#include "model/edits/set_mod_knob_cc.h"
#include "model/preset_rebase.h"
#include "model/project_bridge/baseline_codec.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_projection.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "model/topology/render_instances.h"
#include "modulation/arpeggiator.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param_set.h"
#include "processing/players/reaction_counts.h"
#include "project/doc_output.h" // complete DocOutput type for seedDocOutputIdentity + setters
#include "project/owner_key.h"
#include "project/param_automation.h"
#include "storage/storage_manager.h"
#include "util/etl_string.h"
#include <algorithm>
#include <cstring>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>

int16_t lastNoteOffOrder = 1;

MIDIInstrument::MIDIInstrument()
    : NonAudioInstrument(OutputType::MIDI_OUT), mpeOutputMemberChannels(),
      ratio(float(cachedBendRanges[BEND_RANGE_FINGER_LEVEL]) / float(cachedBendRanges[BEND_RANGE_MAIN])),
      modKnobCCAssignments() {
	modKnobMode = 0;
	modKnobCCAssignments.fill(CC_NUMBER_NONE);
}

// Reseeds the record's channelSuffix, device definition file name, collapse and MPE-Y fields (and, via the base,
// channel) from the current native values.
void MIDIInstrument::seedDocOutputIdentity() {
	NonAudioInstrument::seedDocOutputIdentity();
	if (docOutput_ != nullptr) {
		docOutput_->channel_suffix = channelSuffix;
		docOutput_->device_definition_file_name = deviceDefinitionFileName;
		docOutput_->collapse_aftertouch = collapseAftertouch;
		docOutput_->collapse_mpe = collapseMPE;
		docOutput_->output_mpe_y = static_cast<uint8_t>(outputMPEY);
		docOutput_->hide_unlabeled_cc = hideUnlabeledCC;
		// What the track saves: every knob once it is edited, none before.
		docOutput_->mod_knob_ccs.clear();
		if (editedByUser) {
			for (const int8_t cc : modKnobCCAssignments) {
				docOutput_->mod_knob_ccs.push_back(modKnobCcOf(cc));
			}
		}
		docOutput_->cc_labels.clear();
		for (const auto& [cc, label] : labels) {
			if (!label.empty()) {
				docOutput_->cc_labels[static_cast<uint8_t>(cc)] = label;
			}
		}
	}
}

void MIDIInstrument::setChannelSuffix(int32_t v) {
	channelSuffix = v;
	if (docOutput_ != nullptr) {
		docOutput_->channel_suffix = v;
	}
}
void MIDIInstrument::setDeviceDefinitionFileName(std::string_view v) {
	deviceDefinitionFileName = v;
	if (docOutput_ != nullptr) {
		docOutput_->device_definition_file_name = deviceDefinitionFileName;
	}
}
void MIDIInstrument::setCollapseAftertouch(bool v) {
	collapseAftertouch = v;
	if (docOutput_ != nullptr) {
		docOutput_->collapse_aftertouch = v;
	}
}
void MIDIInstrument::setCollapseMPE(bool v) {
	collapseMPE = v;
	if (docOutput_ != nullptr) {
		docOutput_->collapse_mpe = v;
	}
}
void MIDIInstrument::setOutputMPEY(CCNumber v) {
	outputMPEY = v;
	if (docOutput_ != nullptr) {
		docOutput_->output_mpe_y = static_cast<uint8_t>(v);
	}
}

bool MIDIInstrument::doesAutomationExistOnMIDIParam(::Song& song, const deluge::project::OwnerKey& key, int32_t cc) {
	const std::optional<deluge::bridge::LaneTarget> lane = learnedLaneFor(song, key, cc, false);
	return lane && lane->auto_param != nullptr && !deluge::bridge::doc_of(*lane)->nodes().empty();
}

std::optional<deluge::bridge::LaneTarget>
MIDIInstrument::learnedLaneFor(::Song& song, const deluge::project::OwnerKey& key, int32_t cc, bool create) {
	if (cc < 0 || cc >= kNumCCExpression) {
		return std::nullopt;
	}
	if (cc == CC_NUMBER_PITCH_BEND || cc == CC_NUMBER_Y_AXIS || cc == CC_NUMBER_AFTERTOUCH) {
		return MelodicInstrument::learnedLaneFor(song, key, cc, create);
	}
	const deluge::project::ParamAddress address = deluge::project::ParamAddress::of(
	    key.owner, {deluge::project::ParamSpace::MIDI_CC, deluge::plugin::ParamId{static_cast<uint32_t>(cc)}},
	    key.clip_id);
	return create ? deluge::bridge::lane_exact(song, address) : deluge::bridge::lane_exact_found(song, address);
}

bool MIDIInstrument::appendCCName(etl::istring& buf, int32_t cc) {
	if (cc == CC_NUMBER_NONE) {
		buf.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_PARAM));
	}
	else if (cc == CC_NUMBER_PITCH_BEND) {
		buf.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_PITCH_BEND));
	}
	else if (cc == CC_NUMBER_AFTERTOUCH) {
		buf.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CHANNEL_PRESSURE));
	}
	else if (cc == CC_EXTERNAL_MOD_WHEEL || cc == CC_NUMBER_Y_AXIS) {
		buf.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_MOD_WHEEL));
	}
	else {
		if (cc >= 0 && cc < kNumRealCCNumbers) {
			std::string_view name = getNameFromCC(cc);
			// if we have a name for this midi cc set by the user, display that instead of the cc number
			if (!name.empty()) {
				buf.append(name.data());
				return true;
			}
		}
		// if we don't have a midi cc name set, draw CC number instead
		buf.append("CC ");
		deluge::string::appendInt(buf, cc);
	}
	return false;
}

ModelStackWithAutoParam* MIDIInstrument::ccParamOnStack(int32_t cc, ModelStackWithThreeMainThings* modelStack,
                                                        bool forEdit) {
	// ensure that we are trying to create a param for a valid cc number
	bool is_cc_valid = ((cc >= 0) && (cc < kNumCCExpression));

	// if cc is not valid or param manager is null (which can happen if the user is holding down an audition pad in
	// Arranger, and we have no clips)
	if (!is_cc_valid || !modelStack->paramManager) {
noParam:
		return modelStack->addParamCollectionAndId(nullptr, nullptr, 0)->addAutoParam(nullptr); // "No param"
	}

	ParamCollectionSummary* summary;
	int32_t paramId = cc;

	switch (cc) {
	case CC_NUMBER_PITCH_BEND:
		paramId = 0;
		goto expressionParam;
	case CC_NUMBER_Y_AXIS:
		paramId = 1;
		goto expressionParam;

	case CC_NUMBER_AFTERTOUCH:
		paramId = 2;
expressionParam:
		modelStack->paramManager->ensureExpressionParamSetExists(); // Allowed to fail
		summary = modelStack->paramManager->getExpressionParamSetSummary();
		if (!summary->paramCollection) {
			goto noParam;
		}
		break;

	default:
		summary = modelStack->paramManager->getMIDIParamCollectionSummary();
		if (!forEdit && modelStack->song != nullptr && summary->paramCollection != nullptr
		    && summary->paramCollection->findAutoParam(cc) == nullptr) {
			// A display's lane (legacy makes it so the level indicator can update): the CC joins the model's list
			// with no undo step, as legacy's took none. An edit's is made below, recorded in its undo step.
			if (const std::optional<deluge::project::ParamAddress> owner =
			        deluge::edits::ownerAddressFor(*modelStack)) {
				(void)deluge::edits::midi_ccs::ensure(*modelStack->song, *owner, static_cast<uint8_t>(cc),
				                                      deluge::edits::midi_ccs::Record::No);
			}
		}
		break;
	}

	ModelStackWithParamId* modelStackWithParamId =
	    modelStack->addParamCollectionAndId(summary->paramCollection, summary, paramId);

	return summary->paramCollection->getAutoParamFromId(
	    modelStackWithParamId,
	    true); // Yes we do want to force creating it even if we're not recording - so the level indicator can update
	           // for the user
}

void MIDIInstrument::ccReceivedFromInputMIDIChannel(int32_t cc, int32_t value,
                                                    ModelStackWithTimelineCounter* modelStack) {

	int32_t valueBig = (value - 64) << 25;

	processParamFromInputMIDIChannel(cc, valueBig, modelStack);
}

int32_t MIDIInstrument::getOutputMasterChannel() {
	auto c = getChannel();
	switch (c) {
	case MIDI_CHANNEL_MPE_LOWER_ZONE:
		return 0;

	case MIDI_CHANNEL_MPE_UPPER_ZONE:
		return 15;

	default:
		return c;
	}
}

void MIDIInstrument::ccValueChanged(int32_t cc, int32_t oldValue, int32_t newValue) {
	if (oldValue >> 25 == newValue >> 25) {
		return;
	}
	sendCcValue(cc, newValue);
}

void MIDIInstrument::sendCcValue(int32_t cc, int32_t value) {
	const int32_t small = MIDIParamCollection::autoparamValueToCC(value);
	DELUGE_COUNT_REACTION(cc_send);
	midiEngine.sendCC(this, getOutputMasterChannel(), cc, small + 64, getChannel());
}

void MIDIInstrument::readPresetCcValues(Deserializer& reader) {
	presetCcValues_.clear();
	reader.match('{');
	char const* name = nullptr;
	while (*(name = reader.readNextTagOrAttributeName())) {
		// p and a CC number: a name the table does not hold is passed over
		const std::string_view key{name};
		int32_t cc = -1;
		if (key.size() > 1 && key.front() == 'p'
		    && std::ranges::all_of(key.substr(1), [](char c) { return c >= '0' && c <= '9'; })) {
			cc = stringToInt(name + 1);
		}
		if (cc >= 0 && cc < kNumRealCCNumbers) {
			const int32_t value = reader.readTagOrAttributeValueInt();
			presetCcValues_.emplace_back(static_cast<uint8_t>(cc), value);
		}
		reader.exitTag(name);
	}
	reader.exitTag(nullptr, true);
	std::ranges::sort(presetCcValues_);
}

std::vector<std::pair<uint8_t, int32_t>> MIDIInstrument::givePresetCcValues(MIDIParamCollection& ccs) const {
	std::vector<std::pair<uint8_t, int32_t>> given;
	for (const auto& [cc, value] : presetCcValues_) {
		if (ccs.params.getParamFromCC(cc) != nullptr) {
			continue; // the clip's own value stays
		}
		std::vector<deluge::project::DocMidiParam>* list = ccs.domMidi();
		if (list == nullptr) {
			D_PRINTLN("MIDI clip's CC collection reads no model list: preset CCs not given"); // a missed bind
			return given;
		}
		// The model's list is what the collection reads: the lane is made there, an offset from the CC's baseline
		const auto at = std::ranges::lower_bound(*list, cc, {}, &deluge::project::DocMidiParam::cc);
		if (at == list->end() || at->cc != cc) {
			deluge::project::DocMidiParam entry{.cc = cc, .param = {}};
			entry.param.clip_offset = int64_t{value} - ccs.baselineOf(cc);
			list->insert(at, std::move(entry));
		}
		given.emplace_back(cc, value);
		ccs.takeListAdditions();
	}
	return given;
}

void MIDIInstrument::monophonicExpressionEvent(int32_t newValue, int32_t expressionDimension) {
	lastMonoExpression[expressionDimension] = newValue;
	sendMonophonicExpressionEvent(expressionDimension);
}

void MIDIInstrument::sendMonophonicExpressionEvent(int32_t expressionDimension) {

	int32_t masterChannel = getOutputMasterChannel();

	switch (expressionDimension) {
	case X_PITCH_BEND: {
		// The stored Q31 poly and mono expression, summed saturating; the pitch bend is its top 14 bits.
		int32_t new_value = add_sat(deluge::dsp::Q<31>::from_raw(lastCombinedPolyExpression[expressionDimension]),
		                            deluge::dsp::Q<31>::from_raw(lastMonoExpression[expressionDimension]))
		                        .raw();
		int32_t value_small = (new_value >> 18) + 8192;
		midiEngine.sendPitchBend(this, masterChannel, value_small, getChannel());
		break;
	}

	case Y_SLIDE_TIMBRE: {
		// mono y expression is limited to positive values
		// this means that without sending CC1 on the master channel poly expression below 64 will
		// send as mod wheel 0. However this is better than the alternative of sending erroneous values
		// because the sound engine initializes MPE-Y as 0 (e.g. a CC value of 64)
		int32_t polyPart = (lastCombinedPolyExpression[expressionDimension] >> 24);
		int32_t monoPart = lastMonoExpression[expressionDimension] >> 24;
		int32_t newValue = std::clamp<int32_t>(polyPart + monoPart, 0, 127);
		// send CC1 for monophonic expression - monophonic synths won't do anything useful with CC74

		midiEngine.sendCC(this, masterChannel, CC_EXTERNAL_MOD_WHEEL, newValue, getChannel());
		break;
	}
	case Z_PRESSURE: {
		// The stored Q31 poly and mono expression, summed saturating; the aftertouch is its top 7 bits.
		int32_t new_value = add_sat(deluge::dsp::Q<31>::from_raw(lastCombinedPolyExpression[expressionDimension]),
		                            deluge::dsp::Q<31>::from_raw(lastMonoExpression[expressionDimension]))
		                        .raw()
		                    >> 24;
		midiEngine.sendChannelAftertouch(this, masterChannel, new_value, getChannel());
		break;
	}
	default:
		__builtin_unreachable();
	}
}

bool MIDIInstrument::setActiveClip(ModelStackWithTimelineCounter* modelStack, PgmChangeSend maySendMIDIPGMs) {
	bool shouldSendPGMs;
	if (modelStack) {
		InstrumentClip* newInstrumentClip = (InstrumentClip*)modelStack->getTimelineCounter();
		InstrumentClip* oldInstrumentClip = (InstrumentClip*)activeClip;

		shouldSendPGMs = (maySendMIDIPGMs != PgmChangeSend::NEVER && activeClip && activeClip != newInstrumentClip
		                  && (newInstrumentClip->midiPGM != oldInstrumentClip->midiPGM
		                      || newInstrumentClip->midiSub != oldInstrumentClip->midiSub
		                      || newInstrumentClip->midiBank != oldInstrumentClip->midiBank));
	}
	else {
		shouldSendPGMs = false;
	}
	bool clipChanged = NonAudioInstrument::setActiveClip(modelStack, maySendMIDIPGMs);

	if (shouldSendPGMs) {
		sendMIDIPGM();
	}
	if (clipChanged) {
		if (modelStack) {
			ParamManager* paramManager = &modelStack->getTimelineCounter()->paramManager;
			ExpressionParamSet* expressionParams = paramManager->getExpressionParamSet();
			if (expressionParams) {
				cachedBendRanges[BEND_RANGE_MAIN] = expressionParams->bendRange(BEND_RANGE_MAIN);
				cachedBendRanges[BEND_RANGE_FINGER_LEVEL] = expressionParams->bendRange(BEND_RANGE_FINGER_LEVEL);
				ratio = float(cachedBendRanges[BEND_RANGE_FINGER_LEVEL]) / float(cachedBendRanges[BEND_RANGE_MAIN]);
			}
		}
		else {
			allNotesOff();
			for (int i = 0; i < kNumExpressionDimensions; i++) {
				lastCombinedPolyExpression[i] = 0;
				sendMonophonicExpressionEvent(i);
			}
		}
	}

	return clipChanged;
}

void MIDIInstrument::sendMIDIPGM() {
	if (activeClip) {
		((InstrumentClip*)activeClip)->sendMIDIPGM();
	}
}

bool MIDIInstrument::writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) {
	// NonAudioInstrument::writeDataToFile(writer, clipForSavingOutputOnly, song); // Nope, this gets called within the
	// below call
	writeMelodicInstrumentAttributesToFile(writer, clipForSavingOutputOnly, song);
	if (clipForSavingOutputOnly == nullptr) {
		deluge::bridge::writeBaselines(writer, *song, deluge::bridge::baselineOwnerOf(*this),
		                               deluge::bridge::BaselineHolder::MIDI);
	}

	if (editedByUser || clipForSavingOutputOnly) { // Otherwise, there'll be nothing in here
		writer.writeOpeningTagEnd();
		writer.writeOpeningTag("modKnobs");
		for (int32_t m = 0; m < kNumModButtons * kNumPhysicalModKnobs; m++) {

			// The record's when bound (a knob past its end sends nothing), else the engine's own.
			int32_t cc = modKnobCCAssignments[m];
			if (docOutput_ != nullptr) {
				cc =
				    m < std::ssize(docOutput_->mod_knob_ccs) ? engineCcOf(docOutput_->mod_knob_ccs[m]) : CC_NUMBER_NONE;
			}

			writer.writeOpeningTagBeginning("modKnob");
			if (cc == CC_NUMBER_NONE) {
				writer.writeAttribute("cc", "none");
			}
			else if (cc == CC_NUMBER_PITCH_BEND) {
				writer.writeAttribute("cc", "bend");
			}
			else if (cc == CC_NUMBER_AFTERTOUCH) {
				writer.writeAttribute("cc", "aftertouch");
			}
			else {
				writer.writeAttribute("cc", cc);
			}
			writer.closeTag();
		}
		writer.writeClosingTag("modKnobs");

		// Read the identity record's collapseAftertouch/collapseMPE/outputMPEY when bound (rebuild-at-save); fall back
		// to the native fields when unbound. Stays inside the editedByUser||clipForSavingOutputOnly branch.
		writer.writeOpeningTagBeginning("polyToMonoConversion");
		writer.writeAttribute("aftertouch",
		                      (int32_t)(docOutput_ != nullptr ? docOutput_->collapse_aftertouch : collapseAftertouch));
		writer.writeAttribute("mpe", (int32_t)(docOutput_ != nullptr ? docOutput_->collapse_mpe : collapseMPE));
		writer.writeAttribute(
		    "yCC", (int32_t)(docOutput_ != nullptr ? docOutput_->output_mpe_y : static_cast<uint8_t>(outputMPEY)));
		writer.closeTag();

		writeDeviceDefinitionFile(writer, true);
	}
	else {
		if (!clipForSavingOutputOnly && !midiInput.containsSomething()) {
			// If we don't need to write a "device" tag, opt not to end the opening tag, unless we're saving the output
			// since then it's the whole tag
			return false;
		}

		writer.writeOpeningTagEnd();
	}

	if (clipForSavingOutputOnly != nullptr) {
		writePresetCcValues(writer, *clipForSavingOutputOnly, *song);
	}
	MelodicInstrument::writeMelodicInstrumentTagsToFile(writer, clipForSavingOutputOnly, song);
	return true;
}

void MIDIInstrument::writePresetCcValues(Serializer& writer, Clip& clip, const Song& song) const {
	MIDIParamCollection* ccs = clip.paramManager.getMIDIParamCollection();
	const std::vector<deluge::project::DocMidiParam> held =
	    ccs != nullptr ? deluge::bridge::toDocMidiParams(*ccs, deluge::bridge::CopyFrame::UNOWNED)
	                   : std::vector<deluge::project::DocMidiParam>{};
	const std::optional<deluge::project::OwnerId> owner = deluge::bridge::baselineOwnerOf(*this);
	// A preset records what it writes of the track, which its save makes the baselines
	const deluge::save::WrittenScope written{writer, clip.paramManager, {}};
	writer.writeOpeningTagBeginning("presetMidiValues");
	for (uint8_t cc = 0; cc < kNumRealCCNumbers; ++cc) {
		// The clip's value, or the track's for a CC the clip lacks, which a clip lacking it then gains (#5425's)
		const auto lane = std::ranges::find(held, cc, &deluge::project::DocMidiParam::cc);
		const bool holds = lane != held.end();
		const int32_t value = holds   ? deluge::project::base_value(deluge::project::kUnownedBaseline, lane->param)
		                      : owner ? song.project.baselines.cc(*owner, cc)
		                              : 0;
		if (holds || value != 0) {
			deluge::save::record_cc(writer, cc, value);
		}
		if (value != 0) {
			const std::string name = "p" + std::to_string(cc);
			writer.writeAttribute(name.c_str(), value);
		}
	}
	writer.closeTag();
}

void MIDIInstrument::writeDeviceDefinitionFile(Serializer& writer, bool writeFileNameToPresetOrSong) {
	writer.writeOpeningTagBeginning("midiDevice");
	writer.writeOpeningTagEnd();

	if (writeFileNameToPresetOrSong) {
		writeDeviceDefinitionFileNameToPresetOrSong(writer);
	}

	writeCCLabelsToFile(writer);

	writer.writeOpeningTagBeginning("hideUnlabeledCC");
	writer.writeAttribute("value", (int32_t)(docOutput_ != nullptr ? docOutput_->hide_unlabeled_cc : hideUnlabeledCC));
	writer.closeTag();

	writer.writeClosingTag("midiDevice");
}

void MIDIInstrument::writeDeviceDefinitionFileNameToPresetOrSong(Serializer& writer) {
	// Read the identity record's device_definition_file_name when bound (rebuild-at-save); fall back to the native
	// field when unbound. An empty name is still emitted.
	std::string const& nameToSave =
	    docOutput_ != nullptr ? docOutput_->device_definition_file_name : deviceDefinitionFileName;
	writer.writeOpeningTagBeginning("definitionFile");
	if (nameToSave.empty()) {
		writer.writeAttribute("name", "");
	}
	else {
		writer.writeAttribute("name", nameToSave.c_str());
	}
	writer.closeTag();
}

void MIDIInstrument::writeCCLabelsToFile(Serializer& writer) {
	writer.writeOpeningTagBeginning("ccLabels");
	for (int32_t i = 0; i < kNumRealCCNumbers; i++) {
		if (i != CC_EXTERNAL_MOD_WHEEL) {
			char ccNumber[10];
			intToString(i, ccNumber, 1);
			// The labels are the record's when the instrument has one.
			if (docOutput_ != nullptr) {
				const auto label = docOutput_->cc_labels.find(static_cast<uint8_t>(i));
				writer.writeAttribute(ccNumber, label != docOutput_->cc_labels.end() ? label->second.c_str() : "");
				continue;
			}
			auto it = labels.find(i);
			if (it != labels.end()) {
				writer.writeAttribute(ccNumber, it->second.data());
			}
			else {
				writer.writeAttribute(ccNumber, "");
			}
		}
	}
	writer.closeTag();
}

bool MIDIInstrument::readTagFromFile(Deserializer& reader, char const* tagName) {

	char const* subSlotXMLTag = getSubSlotXMLTag();

	// A preset file's CC values (#5425's): a song's are its track's baselines, read with the song's tables
	if (!strcmp(tagName, "presetMidiValues") && reader.layeredRead() == nullptr) {
		readPresetCcValues(reader);
		return true;
	}
	if (deluge::bridge::readBaselineTag(reader, tagName, static_cast<const Output*>(this),
	                                    deluge::bridge::BaselineHolder::MIDI)) {
		return true;
	}
	if (!strcmp(tagName, "modKnobs")) {
		readModKnobAssignmentsFromFile(
		    reader, kMaxSequenceLength); // Not really ideal, but we don't know the number and can't easily get
		                                 // it. I think it'd only be relevant for pre-V2.0 song file... maybe?
	}
	else if (!strcmp(tagName, "polyToMonoConversion")) {
		// A JSON tree reader descends into the object only on match('{'); without it the loop would read on into
		// the instrument's next key (its midiDevice) and swallow it.
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "aftertouch")) {
				collapseAftertouch = (bool)reader.readTagOrAttributeValueInt();
				editedByUser = true;
			}
			else if (!strcmp(tagName, "mpe")) {
				collapseMPE = (bool)reader.readTagOrAttributeValueInt();
				editedByUser = true;
			}
			else if (!strcmp(tagName, "yCC")) {
				outputMPEY = static_cast<CCNumber>(reader.readTagOrAttributeValueInt());
				editedByUser = true;
			}
			reader.exitTag(tagName);
		}
		reader.exitTag(nullptr, true);
		return true;
	}
	else if (!strcmp(tagName, "internalDest")) {
		char const* text = reader.readTagOrAttributeValue();
		if (!strcmp(text, "transpose")) {
			setChannel(MIDI_CHANNEL_TRANSPOSE);
		}
	}
	else if (!strcmp(tagName, "midiChannel")) {
		// fix for incorrect save files created on nightlies between 18/02/24 and 08/04/24
		setChannel(reader.readTagOrAttributeValueInt());
	}
	else if (!strcmp(tagName, "zone")) {
		char const* text = reader.readTagOrAttributeValue();
		if (!strcmp(text, "lower")) {
			setChannel(MIDI_CHANNEL_MPE_LOWER_ZONE);
		}
		else if (!strcmp(text, "upper")) {
			setChannel(MIDI_CHANNEL_MPE_UPPER_ZONE);
		}
	}
	else if (!strcmp(tagName, subSlotXMLTag)) {
		channelSuffix = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "midiDevice")) {
		reader.match('{');
		readDeviceDefinitionFile(reader);
		reader.exitTag(nullptr, true);
		return true;
	}
	else if (NonAudioInstrument::readTagFromFile(reader, tagName)) {
		return true;
	}
	else {
		return false;
	}

	reader.exitTag();
	return true;
}

// paramManager is sometimes NULL (when called from the above function), for reasons I've kinda forgotten, yet
// everything seems to still work...
Error MIDIInstrument::readModKnobAssignmentsFromFile(Deserializer& reader, int32_t readAutomationUpToPos,
                                                     ParamManagerForTimeline* paramManager) {
	int32_t m = 0;
	char const* tagName;
	reader.match('{'); // descend into the <modKnobs> object (needed for JSON; a no-op in XML)
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "modKnob")) {
			MIDIParamCollection* midiParamCollection = nullptr;
			if (paramManager) {
				midiParamCollection = paramManager->getMIDIParamCollection();
			}
			Error error =
			    readMIDIParamFromFile(reader, readAutomationUpToPos, midiParamCollection, &modKnobCCAssignments[m]);
			if (error != Error::NONE) {
				return error;
			}
			m++;
		}

		reader.exitTag();
		if (m >= kNumModButtons * kNumPhysicalModKnobs) {
			break;
		}
	}
	reader.match('}');

	editedByUser = true;
	return Error::NONE;
}

Error MIDIInstrument::readDeviceDefinitionFile(Deserializer& reader) {
	Error error = Error::FILE_UNREADABLE;

	char const* tagName;

	// step into any subtags
	// Each child is an object, which a JSON tree reader enters on match('{') and leaves on a closing exitTag.
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "definitionFile")) {
			// The file a preset or song names: the definition browser opens on it, and nothing reads it from here.
			reader.match('{');
			readDeviceDefinitionFileNameFromPresetOrSong(reader);
			reader.exitTag(nullptr, true);
		}
		else if (!strcmp(tagName, "ccLabels")) {
			reader.match('{');
			error = readCCLabelsFromFile(reader);
			reader.exitTag(nullptr, true);
		}
		else if (!strcmp(tagName, "hideUnlabeledCC")) {
			reader.match('{');
			error = readHideUnlabeledCCFromFile(reader);
			reader.exitTag(nullptr, true);
		}
		else {
			reader.exitTag();
		}
	}

	editedByUser = true;
	return error;
}

void MIDIInstrument::readDeviceDefinitionFileNameFromPresetOrSong(Deserializer& reader) {
	char const* tagName;

	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "name")) {
			reader.readTagOrAttributeValueString(deviceDefinitionFileName);
		}
		reader.exitTag();
	}
}

Error MIDIInstrument::readCCLabelsFromFile(Deserializer& reader) {
	Error error = Error::FILE_UNREADABLE;

	int32_t cc = 0;
	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		char ccNumber[10];
		cc = stringToInt(tagName);

		if (cc < 0 || cc >= kNumRealCCNumbers) {
			reader.exitTag();
			continue;
		}

		labels[cc] = reader.readTagOrAttributeValue();

		error = Error::NONE;

		reader.exitTag();
	}

	return error;
}

Error MIDIInstrument::readHideUnlabeledCCFromFile(Deserializer& reader) {
	Error error = Error::FILE_UNREADABLE;

	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "value")) {
			hideUnlabeledCC = (bool)reader.readTagOrAttributeValueInt();
			error = Error::NONE;
		}
		reader.exitTag();
	}

	return error;
}

// This has now mostly been replaced by an equivalent-ish function in InstrumentClip.
// Now, this will only ever be called in two scenarios:
// -- Pre-V2.0 files, so we know there's no mention of bend or aftertouch in this case where we have a ParamManager.
// -- When reading a MIDIInstrument, so we know there's no ParamManager (I checked), so no need to actually read the
// param.
Error MIDIInstrument::readMIDIParamFromFile(Deserializer& reader, int32_t readAutomationUpToPos,
                                            MIDIParamCollection* midiParamCollection, int8_t* getCC) {

	char const* tagName;
	int32_t cc = CC_NUMBER_NONE;
	reader.match('{'); // descend into the modKnob/param object (needed for JSON; a no-op in XML)
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "cc")) {
			char const* contents = reader.readTagOrAttributeValue();
			if (!strcasecmp(contents, "bend")) {
				cc = CC_NUMBER_PITCH_BEND;
			}
			else if (!strcasecmp(contents, "aftertouch")) {
				cc = CC_NUMBER_AFTERTOUCH;
			}
			else if (!strcasecmp(contents, "none")) {
				cc = CC_NUMBER_NONE;
			}
			else {
				cc = stringToInt(contents);
			}
			// will be sent as mod wheel and also map to internal mono expression
			if (cc == CC_EXTERNAL_MOD_WHEEL) {
				cc = CC_NUMBER_Y_AXIS;
			}

			reader.exitTag("cc");
		}
		else if (!strcmp(tagName, "value")) {
			if (cc != CC_NUMBER_NONE && midiParamCollection) {

				MIDIParam* midiParam = midiParamCollection->params.getOrCreateParamFromCC(cc, 0);
				if (!midiParam) {
					return Error::INSUFFICIENT_RAM;
				}

				Error error = midiParam->param.readFromFile(midiParam->nodes_, deluge::project::kUnownedBaseline,
				                                            reader, readAutomationUpToPos);
				if (error != Error::NONE) {
					return error;
				}
				midiParamCollection->noteLaneRead();
			}
			reader.exitTag("value");
		}
		else {
			reader.exitTag(tagName);
		}
	}
	reader.match('}');

	if (getCC) {
		*getCC = cc;
	}

	return Error::NONE;
}

/// This function is used when you scroll you CC's in a midi clip to assign to gold knob or when you scroll through CC's
/// in automation view If you are using midi CC labels and have "Hide Unlabeled CC" enabled in the MIDI Device
/// Definition menu, then this function will skip over any CC's that do not have a label assigned to them. By default,
/// if you haven't labeled anything and you hide unlabeled CC's, then this function will restrict you to select "NONE"
/// or the "EXPRESSION" CC's.
int32_t MIDIInstrument::getNextSelectableCC(int32_t cc, int32_t offset, bool includeNoCC) {
	if (offset == 0) {
		return cc;
	}

	int32_t newCC = cc;
	int32_t direction = (offset < 0) ? -1 : 1;
	int32_t steps = (offset < 0) ? -offset : offset;
	int32_t numSelectableCCs = includeNoCC ? kNumCCNumbersIncludingFake : kNumCCExpression;

	// Cap the search at one full pass so a step size that never lands on a selectable CC can't loop forever.
	for (int32_t attempts = 0; attempts < numSelectableCCs; attempts++) {
		// get the next CC in the direction specified by the offset
		for (int32_t i = 0; i < steps; i++) {
			newCC += direction;
			if (newCC < 0) {
				newCC += numSelectableCCs;
			}
			else if (newCC >= numSelectableCCs) {
				newCC -= numSelectableCCs;
			}
			if (newCC == CC_EXTERNAL_MOD_WHEEL) {
				// Mod wheel is represented by CC_NUMBER_Y_AXIS internally.
				newCC += direction;
			}
		}
		// do we want to hide CC's without labels?
		if (hideUnlabeledCC) {
			// these CC's do not have a label, so they are always selectable
			if (newCC == CC_NUMBER_NONE || newCC == CC_NUMBER_Y_AXIS || newCC == CC_NUMBER_PITCH_BEND
			    || newCC == CC_NUMBER_AFTERTOUCH) {
				return newCC;
			}
			// if this cc doesn't have a label, continue searching in the same direction
			else if (getNameFromCC(newCC).empty()) {
				continue;
			}
			// If the new CC is labeled, then it is selectable
			else {
				return newCC;
			}
		}
		// if we don't want to hide unlabeled CC's, then the new CC is selectable
		else {
			return newCC;
		}
	}

	return cc;
}

int32_t MIDIInstrument::changeControlNumberForModKnob(int32_t offset, int32_t whichModEncoder, int32_t modKnobMode) {
	const int32_t knob = modKnobMode * kNumPhysicalModKnobs + whichModEncoder;
	const int32_t newCC = getNextSelectableCC(modKnobCCAssignments[knob], offset, true);
	if (currentSong != nullptr && docOutput_ != nullptr) {
		(void)deluge::edits::modKnobCCFor(deluge::project::TrackAddress{currentSong->outputIdFor(*this)},
		                                  static_cast<uint8_t>(knob), modKnobCcOf(static_cast<int8_t>(newCC)));
	}
	else { // an instrument no song holds: adoption records it
		modKnobCCAssignments[knob] = static_cast<int8_t>(newCC);
		editedByUser = true;
	}
	return modKnobCCAssignments[knob];
}

static_assert(deluge::project::ModKnobCc::kYAxisNumber == CC_NUMBER_Y_AXIS);

void MIDIInstrument::markEdited() {
	editedByUser = true;
	if (docOutput_ != nullptr && docOutput_->mod_knob_ccs.empty()) {
		for (const int8_t cc : modKnobCCAssignments) {
			docOutput_->mod_knob_ccs.push_back(modKnobCcOf(cc));
		}
	}
}

void MIDIInstrument::copyModKnobCCsFrom(const MIDIInstrument& other) {
	modKnobCCAssignments = other.modKnobCCAssignments;
	editedByUser = other.editedByUser; // whether there are any assignments, which the track then saves
}

int8_t MIDIInstrument::engineCcOf(const deluge::project::ModKnobCc& cc) {
	using Kind = deluge::project::ModKnobCc::Kind;
	switch (cc.kind) {
	case Kind::NUMBER:
		return static_cast<int8_t>(cc.number);
	case Kind::BEND:
		return CC_NUMBER_PITCH_BEND;
	case Kind::AFTERTOUCH:
		return CC_NUMBER_AFTERTOUCH;
	case Kind::NONE:
		break;
	}
	return CC_NUMBER_NONE;
}

deluge::project::ModKnobCc MIDIInstrument::modKnobCcOf(int8_t cc) {
	using Kind = deluge::project::ModKnobCc::Kind;
	if (cc == CC_NUMBER_NONE) {
		return {};
	}
	if (cc == CC_NUMBER_PITCH_BEND) {
		return {.kind = Kind::BEND};
	}
	if (cc == CC_NUMBER_AFTERTOUCH) {
		return {.kind = Kind::AFTERTOUCH};
	}
	return {.kind = Kind::NUMBER, .number = static_cast<uint8_t>(cc)};
}

Error MIDIInstrument::moveAutomationToDifferentCC(::Song& song, const deluge::project::OwnerKey& key, int32_t oldCC,
                                                  int32_t newCC) {
	// A model edit (P5-4a2c3b3): the clip's CC list changes by address, and the lane's content moves, recorded in the
	// open Action.
	return deluge::edits::midi_ccs::rekey(song,
	                                      deluge::project::ParamAddress{.owner = key.owner, .clip_id = key.clip_id},
	                                      static_cast<uint8_t>(oldCC), static_cast<uint8_t>(newCC));
}

int32_t MIDIInstrument::moveKnobCCAutomation(int32_t knob, int32_t offset, Song& song, bool move) {
	const int32_t oldCC = modKnobCCAssignments[knob];
	if (oldCC >= CC_NUMBER_NONE) {
		return -1;
	}
	// Every clip of the track, each by its owner key: the session's, then the arrangement's own.
	std::vector<InstrumentClip*> clips;
	for (Clip* clip : song.live.clips.session_clips) {
		if (clip->output == this) {
			clips.push_back(static_cast<InstrumentClip*>(clip));
		}
	}
	for (const deluge::model::InstanceView instance : deluge::model::instances_of(song, *this)) {
		if (instance.clip != nullptr && instance.clip->isArrangementOnlyClip()) {
			clips.push_back(static_cast<InstrumentClip*>(instance.clip));
		}
	}
	const auto keyOf = [](InstrumentClip* clip) {
		return deluge::project::OwnerKey{.owner = deluge::project::OwnerId::clip(clip->id())};
	};
	// Whether @p clip holds @p cc's param already: a plain CC only once something set it; an expression dimension
	// (bend, aftertouch, the Y axis) always. Looking it up through the stack would make it.
	const auto holds = [&](InstrumentClip* clip, int32_t cc) {
		if (cc >= CC_NUMBER_PITCH_BEND) {
			return true;
		}
		MIDIParamCollection* ccs = clip->paramManager.getMIDIParamCollection();
		return ccs != nullptr && ccs->params.getParamFromCC(cc) != nullptr;
	};
	const auto automatedIn = [&](InstrumentClip* clip, int32_t cc) {
		if (!holds(clip, cc)) {
			return false;
		}
		return doesAutomationExistOnMIDIParam(song, keyOf(clip), cc);
	};

	// The next CC no clip of the track automates.
	int32_t newCC = getNextSelectableCC(oldCC, offset);
	for (int32_t tried = 0; std::ranges::any_of(clips, [&](InstrumentClip* clip) { return automatedIn(clip, newCC); });
	     tried++) {
		newCC = getNextSelectableCC(newCC, offset);
		if (newCC == oldCC || tried >= kNumCCExpression) { // round to the start: every other CC is automated
			return -1;
		}
	}
	if (!move) {
		return newCC;
	}
	// Each clip that holds the old CC carries it to the new one; a clip without it has nothing to carry.
	for (InstrumentClip* clip : clips) {
		if (holds(clip, oldCC)) {
			moveAutomationToDifferentCC(song, keyOf(clip), oldCC, newCC);
		}
	}
	modKnobCCAssignments[knob] = static_cast<int8_t>(newCC);
	editedByUser = true;
	return newCC;
}

void MIDIInstrument::offerReceivedNote(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                       deluge::midi::GroupRef from, bool on, int32_t receivedChannel, int32_t note,
                                       int32_t velocity, bool shouldRecordNotes, bool* doingMidiThru) {

	if (midiInput.channelOrZone == receivedChannel) {

		// If it's a MIDI Clip, and it's outputting on the same channel as this MIDI message came in, don't do MIDI
		// thru!
		if (doingMidiThru && type == OutputType::MIDI_OUT
		    && receivedChannel == getChannel()) { // We'll just say don't do anything to midi-thru if any MPE in the
			                                      // picture, for now
			*doingMidiThru = false;
		}
	}

	NonAudioInstrument::offerReceivedNote(modelStackWithTimelineCounter, from, on, receivedChannel, note, velocity,
	                                      shouldRecordNotes, doingMidiThru);
}

void MIDIInstrument::noteOnPostArp(int32_t noteCodePostArp, ArpNote* arpNote, int32_t noteIndex) {
	int32_t channel = getChannel();
	ArpeggiatorSettings* arpSettings = nullptr;
	if (activeClip) {
		arpSettings = &((InstrumentClip*)activeClip)->arpSettings;
	}

	bool arpIsOn = arpSettings != nullptr && arpSettings->mode != ArpMode::OFF;
	int32_t outputMemberChannel;

	// If no MPE, nice and simple.
	if (!sendsToMPE()) {
		outputMemberChannel = channel;
		arpNote->outputMemberChannel[noteIndex] = outputMemberChannel;
	}

	// Or if MPE, we have to decide on a member channel to assign note to...
	else {

		int32_t lowestMemberChannel = (channel == MIDI_CHANNEL_MPE_LOWER_ZONE)
		                                  ? 1
		                                  : MIDIDeviceManager::highestLastMemberChannelOfUpperZoneOnConnectedOutput;
		int32_t highestMemberChannel = (channel == MIDI_CHANNEL_MPE_LOWER_ZONE)
		                                   ? MIDIDeviceManager::lowestLastMemberChannelOfLowerZoneOnConnectedOutput
		                                   : 14;

		deluge::midi::ChannelUsage usage;

		if (!arpIsOn) {
			// Count up notes per member channel. This traversal will *not* find the new note that we're switching on,
			// which will have had its toMIDIChannel set to MIDI_CHANNEL_NONE (255) by Arpeggiator (we'll decide and set
			// it below).
			for (int32_t n = 0; n < static_cast<int32_t>(arpeggiator.notes.size()); n++) {
				ArpNote* thisArpNote = &arpeggiator.notes[n];
				for (int32_t i = 0; i < ARP_MAX_INSTRUCTION_NOTES; i++) {
					if (thisArpNote->outputMemberChannel[i] == MIDI_CHANNEL_NONE) {
						break;
					}
					if (thisArpNote->outputMemberChannel[i] >= lowestMemberChannel
					    && thisArpNote->outputMemberChannel[i] <= highestMemberChannel) {
						usage.notes_active[thisArpNote->outputMemberChannel[i]]++;

						// If this note is coming in live from the same member channel as the one we wish to switch on
						// now, that's a good clue that we should group them together at the output. (Final decision to
						// be made further below.)
						if (thisArpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::Channel)]
						    == arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::Channel)]) {
							usage.shared_input_channel = thisArpNote->outputMemberChannel[i];
						}
					}
				}
			}
		}

		// See which member channel fits criteria best, by the MPE spec's guidelines (`src/midi/protocol`): the
		// channel that last played this note, else the emptiest and longest since its note-off; and if it isn't
		// ours alone, group with note(s) which shared an input member channel.
		outputMemberChannel = memberChannelAllocator.pick(
		    static_cast<uint8_t>(lowestMemberChannel), static_cast<uint8_t>(highestMemberChannel),
		    static_cast<int16_t>(noteCodePostArp), usage, static_cast<uint16_t>(lastNoteOffOrder));

		// TODO: It'd be good to be able to group them according to them having similar MPE data, which could happen if
		// they were originally recorded via the same input member channel. This would actually be really easy to do
		// reasonably well.

		// Ok. We have our new member channel.
		arpNote->outputMemberChannel[noteIndex] = outputMemberChannel;

		int16_t mpeValuesAverage[kNumExpressionDimensions]; // We may fill this up and point to it, or not
		int16_t const* mpeValuesToUse = arpNote->mpeValues;

		// If other notes are already being output on this member channel, we'll need to average MPE values and stuff
		if (usage.notes_active[outputMemberChannel]) {
			int32_t numNotesFound = 0;
			int32_t mpeValuesSum[kNumExpressionDimensions]; // We'll be summing 16-bit values into this 32-bit
			                                                // container, so no overflowing
			memset(mpeValuesSum, 0, sizeof(mpeValuesSum));

			for (int32_t n = 0; n < static_cast<int32_t>(arpeggiator.notes.size());
			     n++) { // This traversal will include the original note, which will get counted up too
				ArpNote* lookingAtArpNote = &arpeggiator.notes[n];
				for (int32_t i = 0; i < ARP_MAX_INSTRUCTION_NOTES; i++) {
					if (lookingAtArpNote->outputMemberChannel[i] == outputMemberChannel) {
						numNotesFound++;
						for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
							mpeValuesSum[m] += lookingAtArpNote->mpeValues[m];
						}
					}
				}
			}

			// Work out averages
			for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
				mpeValuesAverage[m] = mpeValuesSum[m] / numNotesFound;
			}

			mpeValuesToUse = mpeValuesAverage; // And point to those averages, to actually use

			// And we'll carry on below, outputting those average values.
			// There's a chance that this new average will be the same as whatever previous ones were output on this
			// member channel. We could check for this and omit re-sending them in that case, but there's very little to
			// be gained by that added complexity.
		}

		// Ok, now we'll output MPE values - which will either be the values for this exact note we're outputting, or if
		// it's sharing a member channel, it'll be the average values we worked out above.
		outputAllMPEValuesOnMemberChannel(mpeValuesToUse, outputMemberChannel);
	}

	if (sendsToInternal()) {
		sendNoteToInternal(true, noteCodePostArp, arpNote->velocity, outputMemberChannel);
	}
	else {
		midiEngine.sendNote(this, true, noteCodePostArp, arpNote->velocity, outputMemberChannel, channel);
	}
}

// Will store them too. Only for when we definitely want to send all three.
// And obviously you can't call this unless you know that this Instrument sendsToMPE().
void MIDIInstrument::outputAllMPEValuesOnMemberChannel(int16_t const* mpeValuesToUse, int32_t outputMemberChannel) {
	int32_t channel = getChannel();
	{ // X
		int32_t outputValue14 = mpeValuesToUse[0] >> 2;
		mpeOutputMemberChannels[outputMemberChannel].lastXValueSent = outputValue14;
		int32_t outputValue14Unsigned = outputValue14 + 8192;
		midiEngine.sendPitchBend(this, outputMemberChannel, outputValue14Unsigned, channel);
	}

	{ // Y
		int32_t outputValue7 = mpeValuesToUse[1] >> 9;
		mpeOutputMemberChannels[outputMemberChannel].lastYAndZValuesSent[0] = outputValue7;
		midiEngine.sendCC(this, outputMemberChannel, outputMPEY, outputValue7 + 64, channel);
	}

	{ // Z
		int32_t outputValue7 = mpeValuesToUse[2] >> 8;
		mpeOutputMemberChannels[outputMemberChannel].lastYAndZValuesSent[1] = outputValue7;
		midiEngine.sendChannelAftertouch(this, outputMemberChannel, outputValue7, channel);
	}
}

void MIDIInstrument::noteOffPostArp(int32_t noteCodePostArp, int32_t oldOutputMemberChannel, int32_t velocity,
                                    int32_t noteIndex) {
	int32_t channel = getChannel();
	if (sendsToInternal()) {
		sendNoteToInternal(false, noteCodePostArp, velocity, oldOutputMemberChannel);
	}
	// If no MPE, nice and simple
	else if (!sendsToMPE()) {
		midiEngine.sendNote(this, false, noteCodePostArp, velocity, channel, kMIDIOutputFilterNoMPE);

		if (collapseAftertouch) {

			combineMPEtoMono(0, Z_PRESSURE);
		}
		// this immediately sets pitch bend and modwheel back to 0, which is not the normal MPE behaviour but
		// behaves more intuitively with multiple notes and mod wheel onto a single midi channel
		if (collapseMPE) {
			combineMPEtoMono(0, X_PITCH_BEND);
			// This is CC74 value of 0
			combineMPEtoMono(0, Y_SLIDE_TIMBRE);
		}
	}

	// Or, MPE
	else {
		// A note the arpeggiator never passed on (say, skipped by note probability) was never given a member channel,
		// so its note-off arrives with MIDI_CHANNEL_NONE: no note-on was sent, and there's no channel to update
		if (oldOutputMemberChannel < 0
		    || oldOutputMemberChannel >= static_cast<int32_t>(std::size(mpeOutputMemberChannels))) {
			return;
		}

		memberChannelAllocator.note_off(static_cast<uint8_t>(oldOutputMemberChannel),
		                                static_cast<int16_t>(noteCodePostArp),
		                                static_cast<uint16_t>(lastNoteOffOrder++));

		midiEngine.sendNote(this, false, noteCodePostArp, velocity, oldOutputMemberChannel, channel);

		// And now, if this note was sharing a member channel with any others, we want to send MPE values for those new
		// averages
		int32_t numNotesFound = 0;
		int32_t mpeValuesSum[kNumExpressionDimensions]; // We'll be summing 16-bit values into this 32-bit container, so
		                                                // no overflowing
		memset(mpeValuesSum, 0, sizeof(mpeValuesSum));

		for (int32_t n = 0; n < static_cast<int32_t>(arpeggiator.notes.size());
		     n++) { // This traversal will not include the original note, which has already been deleted from the array.
			ArpNote* lookingAtArpNote = &arpeggiator.notes[n];
			for (int32_t i = 0; i < ARP_MAX_INSTRUCTION_NOTES; i++) {
				if (lookingAtArpNote->outputMemberChannel[i] == oldOutputMemberChannel) {
					numNotesFound++;
					for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
						mpeValuesSum[m] += lookingAtArpNote->mpeValues[m];
					}
				}
			}
		}

		if (numNotesFound) {
			// Work out averages
			int16_t mpeValuesAverage[kNumExpressionDimensions];
			for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
				mpeValuesAverage[m] = mpeValuesSum[m] / numNotesFound;
			}
			outputAllMPEValuesOnMemberChannel(mpeValuesAverage, oldOutputMemberChannel);
		}
	}
}

void MIDIInstrument::allNotesOff() {
	int32_t channel = getChannel();
	arpeggiator.reset();

	// If no MPE, nice and simple
	if (!sendsToMPE()) {
		midiEngine.sendAllNotesOff(this, channel, kMIDIOutputFilterNoMPE);
	}

	// Otherwise, got to send message on all MPE member channels. At least I think that's right. The MPE spec talks
	// about sending "all *sounds* off" on just the master channel, but doesn't mention all *notes* off.
	else {
		// We'll send on the master channel as well as the member channels.
		int32_t lowestMemberChannel = (channel == MIDI_CHANNEL_MPE_LOWER_ZONE)
		                                  ? 0
		                                  : MIDIDeviceManager::highestLastMemberChannelOfUpperZoneOnConnectedOutput;
		int32_t highestMemberChannel = (channel == MIDI_CHANNEL_MPE_LOWER_ZONE)
		                                   ? MIDIDeviceManager::lowestLastMemberChannelOfLowerZoneOnConnectedOutput
		                                   : 15;

		for (int32_t c = lowestMemberChannel; c <= highestMemberChannel; c++) {
			midiEngine.sendAllNotesOff(this, c, channel);
		}
	}
}

uint8_t const shiftAmountsFrom16Bit[] = {2, 9, 8};

// The arpNote actually already contains a stored version of value32 - except it's been reduced to 16-bit, so we may as
// well use the 32-bit version here. Although, could it have even got more than 14 bits of meaningful value in the first
// place?
void MIDIInstrument::polyphonicExpressionEventPostArpeggiator(int32_t value32, int32_t noteCodeAfterArpeggiation,
                                                              int32_t expressionDimension, ArpNote* arpNote,
                                                              int32_t noteIndex) {
	int32_t channel = getChannel();
	if (sendsToInternal()) {
		// Do nothing
	}
	// If we don't have MPE output...
	else if (!sendsToMPE()) {
		if (expressionDimension == 2) {
			if (!collapseAftertouch) {
				// We can only send Z - and that's as polyphonic aftertouch
				midiEngine.sendPolyphonicAftertouch(this, channel, value32 >> 24, noteCodeAfterArpeggiation,
				                                    kMIDIOutputFilterNoMPE);
				return;
			}
			else {
				combineMPEtoMono(value32, expressionDimension);
			}
		}
		else if (collapseMPE) {
			combineMPEtoMono(value32, expressionDimension);
		}
	}

	// Or if we do have MPE output...
	else {
		int32_t memberChannel = arpNote->outputMemberChannel[noteIndex];

		// Are multiple notes sharing the same output member channel?
		ArpeggiatorSettings* settings = getArpSettings();
		if (settings == nullptr || settings->mode == ArpMode::OFF) { // Only if not arpeggiating...
			int32_t numNotesFound = 0;
			int32_t mpeValuesSum = 0; // We'll be summing 16-bit values into this 32-bit container, so no overflowing

			for (int32_t n = 0; n < static_cast<int32_t>(arpeggiator.notes.size());
			     n++) { // This traversal will include the original note, which will get counted up too
				ArpNote* lookingAtArpNote = &arpeggiator.notes[n];
				for (int32_t i = 0; i < ARP_MAX_INSTRUCTION_NOTES; i++) {
					if (lookingAtArpNote->outputMemberChannel[i] == memberChannel) {
						numNotesFound++;
						mpeValuesSum += lookingAtArpNote->mpeValues[expressionDimension];
					}
				}
			}

			// If there in fact are multiple notes sharing the channel, to combine...
			if (numNotesFound > 1) {
				int32_t averageValue16 = mpeValuesSum / numNotesFound;

				int32_t averageValue7Or14 = averageValue16 >> shiftAmountsFrom16Bit[expressionDimension];
				int32_t lastValue7Or14 =
				    expressionDimension
				        ? mpeOutputMemberChannels[memberChannel].lastYAndZValuesSent[expressionDimension - 1]
				        : mpeOutputMemberChannels[memberChannel].lastXValueSent;

				// If there's been no actual change, don't send anything
				if (averageValue7Or14 == lastValue7Or14) {
					return;
				}

				// Otherwise, do send this average value
				value32 = averageValue16 << 16;
			}
		}

		switch (expressionDimension) {
		case 0: { // X
			int32_t value14 = (value32 >> 18);
			mpeOutputMemberChannels[memberChannel].lastXValueSent = value14;
			int32_t value14Unsigned = value14 + 8192;
			midiEngine.sendPitchBend(this, memberChannel, value14Unsigned, channel);
			break;
		}

		case 1: { // Y
			int32_t value7 = value32 >> 25;
			mpeOutputMemberChannels[memberChannel].lastYAndZValuesSent[0] = value7;
			midiEngine.sendCC(this, memberChannel, outputMPEY, value7 + 64, channel);
			break;
		}

		case 2: { // Z
			int32_t value7 = value32 >> 24;
			mpeOutputMemberChannels[memberChannel].lastYAndZValuesSent[1] = value7;
			midiEngine.sendChannelAftertouch(this, memberChannel, value7, channel);
			break;
		}
		default:
			__builtin_unreachable();
		}
	}
}

void MIDIInstrument::combineMPEtoMono(int32_t value32, int32_t expressionDimension) {

	ParamManager* paramManager = getParamManager(NULL);
	if (paramManager) {
		ExpressionParamSet* expressionParams = paramManager->getExpressionParamSet();
		if (expressionParams) {
			cachedBendRanges[BEND_RANGE_MAIN] = expressionParams->bendRange(BEND_RANGE_MAIN);
			cachedBendRanges[BEND_RANGE_FINGER_LEVEL] = expressionParams->bendRange(BEND_RANGE_FINGER_LEVEL);
			ratio = float(cachedBendRanges[BEND_RANGE_FINGER_LEVEL]) / float(cachedBendRanges[BEND_RANGE_MAIN]);
		}
	}

	// Are multiple notes sharing the same output member channel?
	ArpeggiatorSettings* settings = getArpSettings();
	if (settings == nullptr || settings->mode == ArpMode::OFF) { // Only if not arpeggiating...
		int32_t numNotesFound = 0;
		int32_t mpeValuesSum = 0; // We'll be summing 16-bit values into this 32-bit container, so no overflowing
		int32_t mpeValuesMax = -std::numeric_limits<int32_t>::max();
		// This traversal will include the original note, which will get counted up too
		for (int32_t n = 0; n < static_cast<int32_t>(arpeggiator.notes.size()); n++) {
			ArpNote* lookingAtArpNote = &arpeggiator.notes[n];

			numNotesFound++;

			int32_t value = lookingAtArpNote->mpeValues[expressionDimension];
			mpeValuesSum += value;
			mpeValuesMax = std::max(mpeValuesMax, value);
		}

		// If there in fact are multiple notes sharing the channel, to combine...
		if (numNotesFound >= 1) {
			int32_t averageValue16;
			if (expressionDimension == 0) {
				averageValue16 = mpeValuesSum / numNotesFound;
			}
			else {
				averageValue16 = mpeValuesMax;
			}

			value32 = averageValue16 << 16;
		}
		if (expressionDimension == 0) {
			// this can be bigger than 2^31
			float fbend = value32 * ratio;
			// casting down will truncate
			value32 = (int32_t)fbend;
		}
		// if it's changed, we need to update the outputs
		if (value32 != lastCombinedPolyExpression[expressionDimension]) {
			lastCombinedPolyExpression[expressionDimension] = value32;
			sendMonophonicExpressionEvent(expressionDimension);
		}
	}
}

ModelStackWithAutoParam* MIDIInstrument::getModelStackWithParam(ModelStackWithTimelineCounter* modelStack, Clip* clip,
                                                                deluge::project::ParamTarget target, bool affectEntire,
                                                                bool useMenuStack, bool forEdit) {
	ModelStackWithAutoParam* modelStackWithParam = nullptr;

	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*this), &clip->paramManager);

	if (modelStackWithThreeMainThings) {
		ParamManager* paramManager = modelStackWithThreeMainThings->paramManager;

		if (paramManager && paramManager->containsAnyParamCollectionsIncludingExpression()) {

			// A MIDI output names its lanes by number, whatever the target's space.
			modelStackWithParam =
			    ccParamOnStack(static_cast<int32_t>(target.id.value), modelStackWithThreeMainThings, forEdit);
		}
	}

	return modelStackWithParam;
}

void MIDIInstrument::sendNoteToInternal(bool on, int32_t note, uint8_t velocity, uint8_t channel) {

	switch (channel) {
	case MIDI_CHANNEL_TRANSPOSE:
		MIDITranspose::doTranspose(on, note);
	}
}

std::string_view MIDIInstrument::getNameFromCC(int32_t cc) {
	if (cc < 0 || cc >= kNumRealCCNumbers) {
		// out of range
		return std::string_view{};
	}

	auto it = labels.find(cc);

	// found
	if (it != labels.end()) {
		return it->second;
	}

	// not found
	return std::string_view{};
}

void MIDIInstrument::setNameForCC(int32_t cc, std::string_view name) {
	if (cc >= 0 && cc < kNumRealCCNumbers) {
		labels[cc] = name;
	}
}
