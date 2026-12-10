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

#include "definitions_cxx.hpp"
#include "gui/ui_timer_manager.h"
#include "hid/display/display.h"
#include "io/debug/log.h"
#include "memory/general_memory_allocator.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "serialization/json_escape.h"
#include "serialization/release_version.h"
#include "serialization/value.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include "util/try.h"
#include <string.h>
#include <string>

// The writers run at file save and SysEx reply, on the task tier, so their methods run from SDRAM (PLACE_SDRAM_TEXT):
// on-chip SRAM is kept for the audio tier.

/*******************************************************************************

    JsonSerializer

********************************************************************************/

JsonSerializer::JsonSerializer() {
	reset();
}

PLACE_SDRAM_TEXT void JsonSerializer::reset() {
	resetWriter();
	// Reset formatting as well as comma state when reusing a writer.
	indentAmount = 0;
	firstItemHasBeenWritten = false;
	sevenBit_ = false;
}

PLACE_SDRAM_TEXT void JsonSerializer::write(char const* output) {

	writeChars(output);
}

PLACE_SDRAM_TEXT void JsonSerializer::writeTag(char const* tag, int32_t number, bool box) {
	char buffer[12];
	intToString(number, buffer);
	writeTag(tag, buffer, box, false);
}

PLACE_SDRAM_TEXT void JsonSerializer::writeTag(char const* tag, char const* contents, bool box, bool quote) {
	insertCommaIfNeeded();
	write("\n");
	printIndents();
	if (box)
		write("{");
	write("\"");
	write(tag);
	write("\": ");
	if (quote) {
		write("\"");
		writeEscaped(contents);
		write("\"");
	}
	else {
		write(contents);
	}
	if (box)
		write("}");
	firstItemHasBeenWritten = true;
}

// Unlike other attributes, numbers in Json should not be quoted.
// So we don't.
PLACE_SDRAM_TEXT void JsonSerializer::writeAttribute(char const* name, int32_t number, bool onNewLine) {

	char buffer[12];
	intToString(number, buffer);

	insertCommaIfNeeded();
	if (onNewLine) {
		write("\n");
		printIndents();
	}
	else {
		write(" ");
	}
	write("\"");
	write(name);
	write("\": ");
	write(buffer);

	firstItemHasBeenWritten = true;
}

// numChars may be up to 8
PLACE_SDRAM_TEXT void JsonSerializer::writeAttributeHex(char const* name, int32_t number, int32_t numChars,
                                                        bool onNewLine) {

	char buffer[11];
	buffer[0] = '0';
	buffer[1] = 'x';
	intToHex(number, &buffer[2], numChars);
	writeAttribute(name, buffer, onNewLine);
}

// numChars may be up to 8
PLACE_SDRAM_TEXT void JsonSerializer::writeAttributeHexBytes(char const* name, uint8_t* data, int32_t numBytes,
                                                             bool onNewLine) {

	insertCommaIfNeeded();

	if (onNewLine) {
		write("\n");
		printIndents();
	}
	else {
		write(" ");
	}
	write("\""); // JSON keys must be quoted
	write(name);
	write("\": \"");

	char buffer[3];
	for (int i = 0; i < numBytes; i++) {
		intToHex(data[i], &buffer[0], 2);
		write(buffer);
	}
	write("\"");
	firstItemHasBeenWritten = true;
}

PLACE_SDRAM_TEXT void JsonSerializer::writeAttribute(char const* name, char const* value, bool onNewLine) {

	insertCommaIfNeeded();
	if (onNewLine) {
		write("\n");
		printIndents();
	}
	else {
		write(" ");
	}
	write("\"");
	write(name);
	write("\": \"");
	writeEscaped(value);
	write("\"");
	firstItemHasBeenWritten = true;
}

PLACE_SDRAM_TEXT void JsonSerializer::writeEscaped(char const* text) {
	if (sevenBit_) {
		std::string escaped;
		deluge::serialization::append_json_escaped(escaped, text);
		write(escaped.c_str());
		return;
	}
	// Characters a JSON string holds as they are go out in chunks; the rest are escaped.
	char chunk[64];
	size_t used = 0;
	const auto flush = [&] {
		chunk[used] = 0;
		write(chunk);
		used = 0;
	};
	for (char const* c = text; *c != 0; c++) {
		const auto byte = static_cast<unsigned char>(*c);
		char const* escape = nullptr;
		char unicode[7];
		switch (byte) {
		case '"':
			escape = "\\\"";
			break;
		case '\\':
			escape = "\\\\";
			break;
		case '\n':
			escape = "\\n";
			break;
		case '\r':
			escape = "\\r";
			break;
		case '\t':
			escape = "\\t";
			break;
		default:
			if (byte < 0x20) {
				unicode[0] = '\\';
				unicode[1] = 'u';
				unicode[2] = '0';
				unicode[3] = '0';
				unicode[4] = "0123456789abcdef"[byte >> 4];
				unicode[5] = "0123456789abcdef"[byte & 15];
				unicode[6] = 0;
				escape = unicode;
			}
		}
		if (escape == nullptr) {
			chunk[used++] = *c;
			if (used == sizeof chunk - 1) {
				flush();
			}
			continue;
		}
		if (used > 0) {
			flush();
		}
		write(escape);
	}
	if (used > 0) {
		flush();
	}
}

PLACE_SDRAM_TEXT void JsonSerializer::writeValue(const deluge::serialization::Value& members) {
	for (const auto& [name, value] : members.entries()) {
		writeMember(name.c_str(), value);
	}
}

PLACE_SDRAM_TEXT void JsonSerializer::writeMember(char const* name, const deluge::serialization::Value& value) {
	using deluge::serialization::ScalarKind;
	if (value.isMap()) {
		writeOpeningTagBeginning(name);
		writeValue(value);
		writeClosingTag(name);
		return;
	}
	if (value.isArray()) {
		writeArrayStart(name);
		for (const auto& item : value.items()) {
			writeMember(nullptr, item);
		}
		writeArrayEnding(name);
		return;
	}
	insertCommaIfNeeded();
	write("\n");
	printIndents();
	if (name != nullptr) {
		write("\"");
		write(name);
		write("\": ");
	}
	if (value.scalarKind() == ScalarKind::TEXT) {
		write("\"");
		writeEscaped(value.str().c_str());
		write("\"");
	}
	else {
		write(value.str().c_str());
	}
	firstItemHasBeenWritten = true;
}

PLACE_SDRAM_TEXT void JsonSerializer::writeTagNameAndSeperator(char const* tag) {
	write("\"");
	write(tag);
	write("\":");
}

PLACE_SDRAM_TEXT void JsonSerializer::writeOpeningTag(char const* tag, bool startNewLineAfter, bool box) {
	writeOpeningTagBeginning(tag, box, false);
	writeOpeningTagEnd(startNewLineAfter);
}

// If passed NULL for the tag, then don't write one. Just start a new object.
PLACE_SDRAM_TEXT void JsonSerializer::writeOpeningTagBeginning(char const* tag, bool box, bool newLineBefore) {
	insertCommaIfNeeded();
	if (newLineBefore) // prepend newLine almost always.
		write("\n");
	printIndents();
	if (box || !tag) {
		write("{");
	}
	if (tag) {
		write("\"");
		write(tag);
		write("\": {");
	}
	indentAmount++;
	firstItemHasBeenWritten = false;
}

PLACE_SDRAM_TEXT void JsonSerializer::closeTag(bool box) {
	// printIndents();
	write("}");
	if (box)
		write("}");
	indentAmount--;
	firstItemHasBeenWritten = true;
}

PLACE_SDRAM_TEXT void JsonSerializer::writeOpeningTagEnd(bool startNewLineAfter) {
}

PLACE_SDRAM_TEXT void JsonSerializer::writeClosingTag(char const* tag, bool shouldPrintIndents, bool box) {
	indentAmount--;
	firstItemHasBeenWritten = true;
	write("}");
	if (box)
		write("}");
}

PLACE_SDRAM_TEXT void JsonSerializer::printIndents() {
	if (memoryBased)
		return;
	for (int32_t i = 0; i < indentAmount; i++) {
		write("\t");
	}
}

PLACE_SDRAM_TEXT Error JsonSerializer::closeFileAfterWriting(char const* path, char const* beginningString,
                                                             char const* endString) {
	return closeAfterWriting(path, beginningString, NULL);
}

PLACE_SDRAM_TEXT void JsonSerializer::writeArrayStart(char const* tag, bool startNewLineAfter, bool box) {

	insertCommaIfNeeded();
	write("\n");
	printIndents();
	if (box)
		write("{");
	write("\"");
	write(tag);
	write("\": [");
	indentAmount++;
	firstItemHasBeenWritten = false;
}

PLACE_SDRAM_TEXT void JsonSerializer::writeArrayEnding(char const* tag, bool shouldPrintIndents, bool box) {
	indentAmount--;
	firstItemHasBeenWritten = true;
	if (shouldPrintIndents) {
		write("\n");
		printIndents();
	}
	write("]");
	if (box)
		write("}");
}

PLACE_SDRAM_TEXT void JsonSerializer::insertCommaIfNeeded() {
	if (firstItemHasBeenWritten) {
		write(",");
	}
	else {
		firstItemHasBeenWritten = true;
	}
}