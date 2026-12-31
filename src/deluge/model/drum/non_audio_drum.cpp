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

#include "model/drum/non_audio_drum.h"
#include "definitions.h"
#include "memory/heaps.h"
#include "model/model_stack.h"
#include "model/project_bridge/arp_bridge.h"
#include "project/doc_drum.h"
#include "project/lane_write_scope.h"
#include "storage/deserializer.h"
#include "storage/storage_manager.h"
import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;

// The record's channel (the drum is bound before any read: adopt precedes tag reads at load; runtime drums bind on
// addDrum). The ALPHA guard makes any stray unbound read fail loudly.
uint8_t NonAudioDrum::channel() const {
	if constexpr (ALPHA_OR_BETA_VERSION) {
		deluge::contract::check(model() != nullptr, "Dr3C"_f);
	}
	const deluge::project::DocDrum* record = doc();
	// Unbound (removed from its kit, or not yet adopted), it plays what it last took
	return deluge::memory::onRenderTier() || record == nullptr ? played().channel : record->identity->channel;
}

void NonAudioDrum::setChannel(uint8_t newChannel) {
	writeDoc()->identity.write().channel = newChannel;
}

void NonAudioDrum::killAllVoices() {
	if (hasActiveVoices()) {
		noteOff(nullptr);
	}
	arpeggiator.reset();
}

bool NonAudioDrum::modEncoderAction(ModelStackWithThreeMainThings* modelStack, int8_t offset, uint8_t whichModEncoder) {
	if (whichModEncoder == 0) {
		return modChange(modelStack, offset, &channelEncoderCurrentOffset, &deluge::project::DrumIdentity::channel,
		                 getNumChannels());
	}
	return false;
}

extern int16_t zeroMPEValues[];

bool NonAudioDrum::modChange(ModelStackWithThreeMainThings* modelStack, int32_t offset, int8_t* encoderOffset,
                             uint8_t deluge::project::DrumIdentity::* field, int32_t numValues) {
	*encoderOffset += offset;

	int32_t valueChange;
	if (*encoderOffset >= 4) {
		valueChange = 1;
	}
	else if (*encoderOffset <= -4) {
		valueChange = -1;
	}
	else {
		return false;
	}

	bool wasOn = state_;
	if (wasOn) {
		noteOff(nullptr);
	}

	*encoderOffset = 0;

	int32_t newValue = static_cast<int32_t>((*doc()->identity).*field) + valueChange;
	if (newValue < 0) {
		newValue += numValues;
	}
	else if (newValue >= numValues) {
		newValue -= numValues;
	}

	{
		// A knob turn on a drum's channel or note: no Edit records it yet, and the history stays
		const deluge::project::DefaultWriteScope record_scope{deluge::project::LaneWrite::Runtime};
		auto record = writeDoc();
		record->identity.write().*field = static_cast<uint8_t>(newValue);
	}
	// The render plays the turned value at once, not from the take: the note-off it sends for the note-on below goes
	// where that note-on went
	seedPlayed();

	if (wasOn) {
		noteOn(modelStack, lastVelocity, zeroMPEValues);
	}
	return true;
}

void NonAudioDrum::writeArpeggiatorToFile(Serializer& writer) {
	writer.writeOpeningTagBeginning("arpeggiator");
	deluge::bridge::writeArpAttributes(writer, arpAsSaved(), doc() != nullptr && doc()->arp ? &*doc()->arp : nullptr,
	                                   true, std::nullopt);
	writer.closeTag();
}

bool NonAudioDrum::readDrumTagFromFile(Deserializer& reader, char const* tagName) {

	if (!strcmp(tagName, "channel")) {
		setChannel(reader.readTagOrAttributeValueInt());
		reader.exitTag("channel");
	}
	else if (!strcmp(tagName, "arpeggiator")) {
		// A bound drum's arp is the render's: the read starts from the arp as saved (its record, and what it generated:
		// a file may hold some of that alone) and goes to the record, which the take
		// brings to the arp. An unbound drum's arp holds what is read until its adoption records it.
		const bool bound = doc() != nullptr;
		ArpeggiatorSettings read = bound ? arpAsSaved() : ArpeggiatorSettings{ArpeggiatorSettings::UndrawnPattern{}};
		ArpeggiatorSettings& arp = bound ? read : arpSettings;
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			bool readAndExited = arp.readCommonTagsFromFile(reader, tagName, nullptr);
			if (!readAndExited) {
				readAndExited = arp.readNonAudioTagsFromFile(reader, tagName);
			}
			if (!readAndExited) {
				reader.exitTag(tagName);
			}
		}
		reader.match('}'); // End arpeggiator value object.
		if (bound) {
			writeDoc()->arp.write() = deluge::bridge::arpRecordOf(read, true);
		}
	}
	else if (Drum::readDrumTagFromFile(reader, tagName)) {}
	else {
		return false;
	}

	return true;
}
