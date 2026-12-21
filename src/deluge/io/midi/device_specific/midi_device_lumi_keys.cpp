/*
 * Copyright (c) 2023 Aria Burrell (litui)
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

#include "io/midi/device_specific/midi_device_lumi_keys.h"
#include "definitions_cxx.hpp"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_engine.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/melodic_instrument.h"
#include "model/note/note_row.h"
#include "model/song/song.h"

import std.compat;

import deluge.midi.protocol;
import deluge.music.core;
import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;

using deluge::ui::gfx::Color;

using deluge::midi::Device;

namespace lumi_keys {

// Determine whether the current device is a Lumi Keys
bool matches_vendor_product(uint16_t vendorId, uint16_t productId) {
	for (uint8_t pair = 0; pair < MIDI_DEVICE_LUMI_KEYS_VP_COUNT; pair++) {
		if (lumiKeysVendorProductPairs[pair][0] == vendorId && lumiKeysVendorProductPairs[pair][1] == productId) {
			return true;
		}
	}

	return false;
}

namespace {

uint8_t sysexChecksum(uint8_t* chkBytes, uint8_t size) {
	uint8_t c = size;
	for (uint8_t i = 0; i < size; i++) {
		c = (c * 3 + chkBytes[i]) & 0xff;
	}
	return c & 0x7f;
}

void sendLumiCommand(Device& device, uint8_t* command, uint8_t length) {
	uint8_t sysexMsg[16] = {0};
	sysexMsg[0] = MIDI_DEVICE_LUMI_KEYS_SYSEX_START;
	memcpy(&sysexMsg[1], sysexManufacturer, 3);
	sysexMsg[4] = MIDI_DEVICE_LUMI_KEYS_SYSEX_SPACER;
	sysexMsg[5] = MIDI_DEVICE_LUMI_KEYS_DEVICE;
	memcpy(&sysexMsg[6], command, length);
	sysexMsg[14] = sysexChecksum(&sysexMsg[6], 8);
	sysexMsg[15] = MIDI_DEVICE_LUMI_KEYS_SYSEX_END;

	midiEngine.send_sysex(device, sysexMsg, 16);
}

/// @brief Fills the first 6 values at the pointer location with a 7-bit, offset representation of the 32-bit signed
/// index
/// @param destination A pointer with space for 6 bytes
/// @param index The index of the value we want to generate
/// @param value_offset The offset for the resultant values (eg: 0x00 + value_offset, 0x20 + value_offset, etc.)
void getCounterCodes(uint8_t* destination, int32_t index, uint8_t valueOffset) {
	destination[0] = (index % (uint32_t)4 * 32) + valueOffset;
	int32_t tens = index / (uint32_t)4;
	destination[1] = tens & 0x7f;
	destination[2] = (tens >> 7) & 0x7f;
	destination[3] = (tens >> 14) & 0x7f;
	destination[4] = (tens >> 21) & 0x7f;
	destination[5] = (tens >> 28) & 0x7f;
}

void setMIDIMode(Device& device, MIDIMode midiMode) {
	uint8_t command[8];
	command[0] = MIDI_DEVICE_LUMI_KEYS_CONFIG_PREFIX;
	command[1] = MIDI_DEVICE_LUMI_KEYS_MIDI_MODE_PREFIX;
	getCounterCodes(&command[2], (uint8_t)midiMode, MIDI_DEVICE_LUMI_KEYS_MIDI_MODE_OFFSET);

	sendLumiCommand(device, command, 8);
}

void setMPEZone(Device& device, MPEZone mpeZone) {
	uint8_t command[8];
	command[0] = MIDI_DEVICE_LUMI_KEYS_CONFIG_PREFIX;
	command[1] = MIDI_DEVICE_LUMI_KEYS_MPE_ZONE_PREFIX;
	getCounterCodes(&command[2], (uint8_t)mpeZone, MIDI_DEVICE_LUMI_KEYS_MPE_ZONE_OFFSET);

	sendLumiCommand(device, command, 8);
}

void setMPENumChannels(Device& device, uint8_t numChannels) {
	uint8_t command[8];
	command[0] = MIDI_DEVICE_LUMI_KEYS_CONFIG_PREFIX;
	command[1] = MIDI_DEVICE_LUMI_KEYS_MPE_CHANNELS_PREFIX;
	getCounterCodes(&command[2], numChannels - 1, MIDI_DEVICE_LUMI_KEYS_MPE_CHANNELS_OFFSET);

	sendLumiCommand(device, command, 8);
}

void setRootNote(Device& device, int16_t rootNote) {
	uint8_t command[8];
	command[0] = MIDI_DEVICE_LUMI_KEYS_CONFIG_PREFIX;
	command[1] = MIDI_DEVICE_LUMI_KEYS_ROOT_NOTE_PREFIX;
	getCounterCodes(&command[2], (uint8_t)rootNote, MIDI_DEVICE_LUMI_KEYS_ROOT_NOTE_OFFSET);

	sendLumiCommand(device, command, 8);
}

// Efficient binary comparison of notes to Lumi builtin scales
Scale determineScaleAndRootNoteOffsetFromNotes(deluge::music::PitchClassSet& modeNotes) {
	// Turn notes in octave into 12 bit binary
	const uint16_t noteInt = modeNotes.bits();
	// Compare with Lumis pre-built binary list of scales
	for (uint8_t scale = 0; scale < MIDI_DEVICE_LUMI_KEYS_SCALE_COUNT; scale++) {
		if (noteInt == scaleNotes[scale]) {
			return Scale(scale);
		}
	}

	return Scale::CHROMATIC;
}

void setScale(Device& device, Scale scale) {
	uint8_t command[8];
	command[0] = MIDI_DEVICE_LUMI_KEYS_CONFIG_PREFIX;
	command[1] = MIDI_DEVICE_LUMI_KEYS_SCALE_PREFIX;
	getCounterCodes(&command[2], (uint8_t)scale, MIDI_DEVICE_LUMI_KEYS_SCALE_OFFSET);

	sendLumiCommand(device, command, 8);
}

void setColour(Device& device, ColourZone zone, Color rgb) {
	uint64_t colourBits = 0b00100 | rgb.b << 6 | rgb.g << 15 | rgb.r << 24 | (uint64_t)0b11111100 << 32;

	uint8_t command[7];
	command[0] = MIDI_DEVICE_LUMI_KEYS_CONFIG_PREFIX;
	command[1] = zone == ColourZone::ROOT ? MIDI_DEVICE_LUMI_KEYS_CONFIG_ROOT_COLOUR_PREFIX
	                                      : MIDI_DEVICE_LUMI_KEYS_CONFIG_GLOBAL_COLOUR_PREFIX;
	command[2] = (uint8_t)colourBits;
	command[3] = (uint8_t)(colourBits >> 8);
	command[4] = (uint8_t)(colourBits >> 16);
	command[5] = (uint8_t)(colourBits >> 24);
	command[6] = (uint8_t)(colourBits >> 32);

	sendLumiCommand(device, command, 7);
}
} // namespace

void on_connected(Device& device, bool colours_follow_clip) {
	uint8_t upperZoneLastChannel = device.expression_config().zones(deluge::midi::Direction::In).upper_last_member();
	uint8_t lowerZoneLastChannel = device.expression_config().zones(deluge::midi::Direction::In).lower_last_member();

	Scale currentScale = determineScaleAndRootNoteOffsetFromNotes(currentSong->project.scale.key.mode);

	if (lowerZoneLastChannel != 0 || upperZoneLastChannel != 15) {
		setMIDIMode(device, MIDIMode::MPE);

		// Lumi Keys seems to only allow either Lower or Upper modes
		// We'll default to Lower mode for now unless Upper is enabled.

		if (upperZoneLastChannel != 15) {
			setMPEZone(device, MPEZone::UPPER);
		}
		else {
			setMPEZone(device, MPEZone::LOWER);
		}

		setMPENumChannels(device, 15); // Max out to 15 since we can't do split config.
	}
	else {
		// Fall back to single-channel mode if MPE is off
		setMIDIMode(device, MIDIMode::SINGLE);
	}

	// Since we're in the neighbourhood, set the root and scale
	setRootNote(device, currentSong->project.scale.key.root % kOctaveSize);
	setScale(device, currentScale);

	// Run colour-setting hook.
	on_recalculate_colour(device, colours_follow_clip);
}

void on_write_hosted_device_to_file(Device& device, bool colours_follow_clip) {
	// Just call hookOnConnected as the same logic applies.
	on_connected(device, colours_follow_clip);
}

void on_change_root_note(Device& device) {
	setRootNote(device, currentSong->project.scale.key.root % kOctaveSize);
}

void on_change_scale(Device& device) {
	Scale scale = determineScaleAndRootNoteOffsetFromNotes(currentSong->project.scale.key.mode);
	setScale(device, scale);
}

void on_enter_scale_mode(Device& device) {
	on_change_root_note(device);
	on_change_scale(device);
}

void on_exit_scale_mode(Device& device) {
	on_change_root_note(device);
	setScale(device, Scale::CHROMATIC);
}

void on_midi_learn(Device& device, bool colours_follow_clip) {
	on_recalculate_colour(device, colours_follow_clip);
}

void on_transition_to_session_view(Device& device, bool colours_follow_clip) {
	on_recalculate_colour(device, colours_follow_clip);
}

void on_transition_to_clip_view(Device& device) {
	// recalculate colour already runs on this transition
	// on_recalculate_colour(device);
}

void on_transition_to_arranger_view(Device& device, bool colours_follow_clip) {
	on_recalculate_colour(device, colours_follow_clip);
}

void on_recalculate_colour(Device& device, bool colours_follow_clip) {
	InstrumentClip* clip = getCurrentInstrumentClip();

	bool learnedToCurrentClip = false;

	if (clip) {
		// Determine if learned device on the current clip is the same as this one
		LearnedMIDI* midiInput = &(((MelodicInstrument*)clip->output)->midiInput);
		if (midiInput->containsSomething() && midiInput->cable) {
			if (midiInput->cable == &device) {
				learnedToCurrentClip = true;
			}
		}

		if (learnedToCurrentClip && colours_follow_clip) {
			uint32_t yPos = 0;
			uint32_t offset = 0;
			NoteRow* noteRow = clip->getNoteRowOnScreen(yPos, currentSong);

			if (noteRow) {
				offset = noteRow->getColourOffset(clip);
			}

			Color rgb_main;
			// uint8_t rgb_tail[3];
			Color rgb_blur;

			rgb_main = clip->getMainColourFromY(clip->getYNoteFromYDisplay(yPos, currentSong), offset);
			// getTailColour(rgb_tail, rgb_main);
			rgb_blur = rgb_main.for_blur();

			setColour(device, ColourZone::ROOT, rgb_main);
			setColour(device, ColourZone::GLOBAL, rgb_blur);

			return;
		}
	}

	setColour(device, ColourZone::ROOT, deluge::ui::gfx::colors::black);
	setColour(device, ColourZone::GLOBAL, deluge::ui::gfx::colors::black);
}

} // namespace lumi_keys
