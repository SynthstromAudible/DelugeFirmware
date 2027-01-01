/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include "model/instrument/cv_instrument.h"
#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/drum/drum.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/model_stack.h"
#include "model/timeline_counter.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param_set.h"
#include "processing/engines/cv_engine.h"
#include "processing/players/playing_value.h"
#include "project/cv_mode.h"
#include "project/doc_output.h" // complete DocOutput type for seedDocOutputIdentity + setters
#include "storage/storage_manager.h"
import std.compat;
import deluge.dsp.core;

CVInstrument::CVInstrument() : NonAudioInstrument(OutputType::CV) {
	monophonicPitchBendValue = 0;
	polyPitchBendValue = 0;
}

void CVInstrument::recordUnboundSettings() {
	NonAudioInstrument::recordUnboundSettings();
	if (doc() != nullptr) {
		writeDoc()->device.write().cv2_source = modesUnbound_.cv[1];
	}
}

// A channel change sets the second CV's source as the channel leaves it (project::cv_channel_modes).
void CVInstrument::setChannel(int channel) {
	const int played = channel <= both ? channel : 0;
	const deluge::project::CvPlayModes modes = deluge::project::cv_channel_modes(static_cast<CVInstrumentMode>(played));
	NonAudioInstrument::setChannel(played);
	if (doc() != nullptr) {
		writeDoc()->device.write().cv2_source = modes.cv[1];
	}
	else {
		modesUnbound_ = modes;
	}
}

deluge::project::CvPlayModes CVInstrument::playModes() const {
	if (deluge::memory::onRenderTier()) {
		return played().cv;
	}
	if (doc() == nullptr) {
		return modesUnbound_;
	}
	const int32_t channel = getChannel();
	return deluge::project::cv_play_modes(channel <= both ? channel : 0, doc()->device->cv2_source);
}

void CVInstrument::noteOnPostArp(int32_t noteCodePostArp, ArpNote* arpNote, int32_t noteIndex) {
	// First update pitch bend for the new note
	const NoteSettings settings = noteSettings(); // read once per note: each read is a tier check
	polyPitchBendValue = (int32_t)arpNote->mpeValues[0] << 16;
	updatePitchBendOutput(false, settings.pitch_channel);
	const int32_t channel = settings.pitch_channel;
	arpNote->outputMemberChannel[noteIndex] = {.channel = static_cast<uint8_t>(channel)};

	cvEngine.sendNote(true, channel, noteCodePostArp);
	if (settings.cv2 == CVMode::VELOCITY) {
		cvEngine.sendVoltageOut(1, arpNote->velocity << 8);
	}
}

void CVInstrument::noteOffPostArp(int32_t noteCodePostArp, ArpNoteOutput sentOn, int32_t velocity, int32_t noteIndex) {
	// The gate goes off where its note-on stored it went, so a channel change while the note sounds doesn't leave it
	// on; on the track's own pitch channel where none is stored
	cvEngine.sendNote(false, sentOn.sent() ? sentOn.channel : getPitchChannel(), noteCodePostArp);
}

void CVInstrument::polyphonicExpressionEventPostArpeggiator(int32_t newValue, int32_t noteCodeAfterArpeggiation,
                                                            int32_t expressionDimension, ArpNote* arpNote,
                                                            int32_t noteIndex) {
	// The note's bend goes to the pitch channel its note-on went to, whatever the track's channel is now
	const ArpNoteOutput out = arpNote->outputMemberChannel[noteIndex];
	const int32_t pitchChannel = out.sent() ? out.channel : getPitchChannel();
	if (cvEngine.isNoteOn(pitchChannel, noteCodeAfterArpeggiation)) {
		if (!expressionDimension) { // Pitch bend only, handles different polyphonic vs mpe pitch scales
			polyPitchBendValue = newValue;
			updatePitchBendOutput(true, pitchChannel);
		}
		else {
			// send the combined mono and poly expression
			lastCombinedPolyExpression[expressionDimension] = newValue;
			sendMonophonicExpressionEvent(expressionDimension);
		}
	}
}

void CVInstrument::monophonicExpressionEvent(int32_t newValue, int32_t expressionDimension) {
	if (!expressionDimension) { // Pitch bend only
		monophonicPitchBendValue = newValue;
		updatePitchBendOutput();
	}
	else {
		lastMonoExpression[expressionDimension] = newValue;
		sendMonophonicExpressionEvent(expressionDimension);
	}
}

void CVInstrument::updatePitchBendOutput(bool outputToo, int32_t pitchChannel) {

	ParamManager* paramManager = getParamManager(nullptr);
	if (paramManager) {
		ExpressionParamSet* expressionParams = paramManager->getExpressionParamSet();
		if (expressionParams) {
			cachedBendRanges[BEND_RANGE_MAIN] = expressionParams->bendRange(BEND_RANGE_MAIN);
			cachedBendRanges[BEND_RANGE_FINGER_LEVEL] = expressionParams->bendRange(BEND_RANGE_FINGER_LEVEL);
		}
	}

	// If couldn't update bend ranges that way, no worries - we'll keep our cached ones, cos the user probably intended
	// that.

	int32_t totalBendAmount = // (1 << 23) represents one semitone. So full 32-bit range can be +-256 semitones. This is
	                          // different to the equivalent calculation in Voice, which needs to get things into a
	                          // number of octaves.
	    (monophonicPitchBendValue >> 8) * cachedBendRanges[BEND_RANGE_MAIN]
	    + (polyPitchBendValue >> 8) * cachedBendRanges[BEND_RANGE_FINGER_LEVEL];

	cvEngine.setCVPitchBend(pitchChannel, totalBendAmount, outputToo);
}

bool CVInstrument::writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) {
	// NonAudioInstrument::writeDataToFile(clipForSavingOutputOnly, song); // Nope, this gets called within the below
	// call
	writeMelodicInstrumentAttributesToFile(writer, clipForSavingOutputOnly, song);
	// Read the identity record's cv2_source when bound (rebuild-at-save); fall back to the native field when
	// unbound.
	writer.writeAttribute("cv2Source", std::to_underlying(getCV2Mode()));
	if (clipForSavingOutputOnly || !midiInput.containsSomething()) {
		return false; // If we don't need to write a "device" tag, opt not to end the opening tag
	}

	writer.writeOpeningTagEnd();
	MelodicInstrument::writeMelodicInstrumentTagsToFile(writer, clipForSavingOutputOnly, song);
	return true;
}
bool CVInstrument::readTagFromFile(Deserializer& reader, char const* tagName) {

	if (NonAudioInstrument::readTagFromFile(reader, tagName)) {
		return true;
	}
	else if (!strcmp(tagName, "cv2Source")) {
		setCV2Mode(static_cast<CVMode>(reader.readTagOrAttributeValueInt()));
	}
	else {
		return false;
	}

	reader.exitTag();
	return true;
}

bool CVInstrument::setActiveClip(ModelStackWithTimelineCounter* modelStack, PgmChangeSend maySendMIDIPGMs) {
	bool clipChanged = NonAudioInstrument::setActiveClip(modelStack, maySendMIDIPGMs);

	if (clipChanged) {
		if (modelStack) {

			ParamManager* paramManager = &modelStack->getTimelineCounter()->paramManager;
			ExpressionParamSet* expressionParams = paramManager->getExpressionParamSet();
			if (expressionParams) {
				monophonicPitchBendValue = deluge::players::shownValue(*expressionParams, 0); // what plays

				cachedBendRanges[BEND_RANGE_MAIN] = expressionParams->bendRange(BEND_RANGE_MAIN);
				cachedBendRanges[BEND_RANGE_FINGER_LEVEL] = expressionParams->bendRange(BEND_RANGE_FINGER_LEVEL);
			}
			else {
				monophonicPitchBendValue = 0;
			}
		}
		else {
			monophonicPitchBendValue = 0;
		}
		// Don't change the CV output voltage right now (we could, but this Clip-change might come with a
		// note that's going to sound "now" anyway...)
		// - but make it so the next note which sounds will have our new correct bend value / range.
		updatePitchBendOutput(false);
	}

	return clipChanged;
}

void CVInstrument::setupWithoutActiveClip(ModelStack* modelStack) {
	NonAudioInstrument::setupWithoutActiveClip(modelStack);

	monophonicPitchBendValue = 0;
}
void CVInstrument::sendMonophonicExpressionEvent(int32_t dimension) {
	// The poly and mono Q31 expression summed saturating, at the CV's 16 bits (Q15)
	int32_t new_value =
	    as_floor<deluge::dsp::Q<15>>(add_sat(deluge::dsp::Q<31>::from_raw(lastCombinedPolyExpression[dimension]),
		                                     deluge::dsp::Q<31>::from_raw(lastMonoExpression[dimension])))
	        .raw();
	switch (cvMode(1)) {

	case CVMode::OFF:
		break;
	case CVMode::PITCH:
		break;
	case CVMode::MOD:
		if (dimension == Expression::Y_SLIDE_TIMBRE) {
			cvEngine.sendVoltageOut(1, std::max<int32_t>(new_value, 0));
		}
		break;
	case CVMode::AFTERTOUCH:
		if (dimension == Expression::Z_PRESSURE) {
			cvEngine.sendVoltageOut(1, new_value);
		}
		break;
	case CVMode::VELOCITY:
		break;
	}
}
void CVInstrument::setCV2Mode(CVMode mode) {
	if (doc() != nullptr) {
		writeDoc()->device.write().cv2_source = mode;
	}
	else {
		modesUnbound_.cv[1] = mode;
	}
}

CVInstrument::NoteSettings CVInstrument::noteSettings() const {
	if (deluge::memory::onRenderTier()) {
		const deluge::model::OutputPlays& plays = played();
		return {pitchChannelFor(plays.channel), plays.cv.cv[1]};
	}
	return {pitchChannelFor(getChannel()), playModes().cv[1]};
}

CVMode CVInstrument::cvMode(std::size_t i) const {
	return deluge::memory::onRenderTier() ? played().cv.cv[i] : playModes().cv[i];
}
