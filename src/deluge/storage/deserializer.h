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

#pragma once

#include "definitions_cxx.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace deluge::storage {
class ValueTreeDeserializer;
}
namespace deluge::bridge {
struct LayeredRead;
}

class Deserializer {
public:
	virtual bool prepareToReadTagOrAttributeValueOneCharAtATime() = 0;
	virtual char readNextCharOfTagOrAttributeValue() = 0;
	virtual int32_t getNumCharsRemainingInValueBeforeEndOfCluster() = 0;

	virtual char const* readNextTagOrAttributeName() = 0;
	virtual char const* readTagOrAttributeValue() = 0;
	virtual int32_t readTagOrAttributeValueInt() = 0;
	virtual int32_t readTagOrAttributeValueHex(int32_t errorValue) = 0;
	virtual int readTagOrAttributeValueHexBytes(uint8_t* bytes, int32_t maxLen) = 0;
	virtual Error tryReadingFirmwareTagFromFile(char const* tagName, bool ignoreIncorrectFirmware = false) = 0;

	virtual char const* readNextCharsOfTagOrAttributeValue(int32_t numChars) = 0;
	virtual Error readTagOrAttributeValueString(std::string& string) = 0;
	virtual bool match(char const ch) = 0;
	virtual void exitTag(char const* exitTagName = NULL, bool closeObject = false) = 0;

	virtual void reset() = 0;

	/// @brief The tree reader behind this interface, or null for a streaming reader.
	///
	/// Readers that take a tag's fields from its Value node reach it through deluge::storage::treeReaderOf(),
	/// which checks.
	/// @return The tree reader, or `nullptr` for a streaming reader.
	[[nodiscard]] virtual deluge::storage::ValueTreeDeserializer* asTreeReader() { return nullptr; }

	/// @brief The layers a song file being read saves (bridge::LayeredRead), or null where it saves none (an older
	/// song, a preset): its lanes are then values, and its baselines are taken from them.
	[[nodiscard]] deluge::bridge::LayeredRead* layeredRead() const { return layeredRead_; }
	void setLayeredRead(deluge::bridge::LayeredRead* read) { layeredRead_ = read; }

private:
	deluge::bridge::LayeredRead* layeredRead_{nullptr};
};
