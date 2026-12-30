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

// Reseeds the record's cv2_source field (and, via the base, channel) from the current native values.
void CVInstrument::seedDocOutputIdentity() {
	NonAudioInstrument::seedDocOutputIdentity();
	if (doc() != nullptr) {
		writeDoc()->device.write().cv2_source = getCV2Mode();
	}
}

void CVInstrument::projectRecord(Song& song) {
	NonAudioInstrument::projectRecord(song);
	if (doc() != nullptr) {
		modes_ = deluge::project::cv_play_modes(getChannel() <= both ? getChannel() : 0, doc()->device->cv2_source);
	}
}

// setMode (called below) mutates modes_.cv[1] (= cv2_source) as a side effect of a channel change, so reseed
// cv2_source here too — not just channel — after delegating to the base setter.
void CVInstrument::setChannel(int channel) {
	if (channel <= both) {
		NonAudioInstrument::setChannel(channel);
		setMode(static_cast<CVInstrumentMode>(channel));
	}
	else {
		NonAudioInstrument::setChannel(0);
		setMode(static_cast<CVInstrumentMode>(0));
	}
	if (doc() != nullptr) {
		writeDoc()->device.write().cv2_source = getCV2Mode();
	}
}

void CVInstrument::noteOnPostArp(int32_t noteCodePostArp, ArpNote* arpNote, int32_t noteIndex) {
	// First update pitch bend for the new note
	polyPitchBendValue = (int32_t)arpNote->mpeValues[0] << 16;
	updatePitchBendOutput(false);
	auto channel = getPitchChannel();
	arpNote->outputMemberChannel[noteIndex] = channel;

	cvEngine.sendNote(true, channel, noteCodePostArp);
	if (cvMode(1) == CVMode::VELOCITY) {
		cvEngine.sendVoltageOut(1, arpNote->velocity << 8);
	}
}

void CVInstrument::noteOffPostArp(int32_t noteCodePostArp, int32_t oldMIDIChannel, int32_t velocity,
                                  int32_t noteIndex) {

	cvEngine.sendNote(false, getPitchChannel(), noteCodePostArp);
}

void CVInstrument::polyphonicExpressionEventPostArpeggiator(int32_t newValue, int32_t noteCodeAfterArpeggiation,
                                                            int32_t expressionDimension, ArpNote* arpNote,
                                                            int32_t noteIndex) {
	if (cvEngine.isNoteOn(getPitchChannel(), noteCodeAfterArpeggiation)) {
		if (!expressionDimension) { // Pitch bend only, handles different polyphonic vs mpe pitch scales
			polyPitchBendValue = newValue;
			updatePitchBendOutput();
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

void CVInstrument::updatePitchBendOutput(bool outputToo) {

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

	cvEngine.setCVPitchBend(getPitchChannel(), totalBendAmount, outputToo);
}

bool CVInstrument::writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) {
	// NonAudioInstrument::writeDataToFile(clipForSavingOutputOnly, song); // Nope, this gets called within the below
	// call
	writeMelodicInstrumentAttributesToFile(writer, clipForSavingOutputOnly, song);
	// Read the identity record's cv2_source when bound (rebuild-at-save); fall back to the native field when
	// unbound.
	writer.writeAttribute("cv2Source", std::to_underlying(doc() != nullptr ? doc()->device->cv2_source : modes_.cv[1]));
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
		modes_.cv[1] = static_cast<CVMode>(reader.readTagOrAttributeValueInt());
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
	modes_.cv[1] = mode;
	if (doc() != nullptr) {
		writeDoc()->device.write().cv2_source = mode;
	}
}

CVMode CVInstrument::cvMode(std::size_t i) const {
	return deluge::memory::onRenderTier() ? played().cv.cv[i] : modes_.cv[i];
}
