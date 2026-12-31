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

#include "io/debug/log.h"
#include "model/output.h"
#include "modulation/automation/auto_param_data.h"
#include "modulation/automation/auto_param_snapshot.h"
#include "modulation/params/param_node.h"
#include "storage/preset_save_values.h"
#include "storage/storage_manager.h"
#include "util/d_stringbuf.h"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <optional>
#include <utility>

PLACE_SDRAM_TEXT bool AutoParamSnapshot::take(AutoParam& live, const ClipParamValue* clip) {
	UnannouncedParameterChanges unannounced;
	if (clip != nullptr) {
		clip_ = *clip;
		clip_.bindPreset(nullptr);
		param_.bindClipValue(&clip_);
	}
	param_.cloneFrom(&live, true);
	if (clip != nullptr) {
		// Against the baseline as a song's write began, which a held edit may have changed since. The curve's
		// offsets are from the clip value, so it moves with it, as it does with the baseline.
		int64_t value = Output::SongWrite::clipValueToSave(*clip);
		if (value != clip_.getUnclampedValue()) {
			clip_.setUnclampedValue(value);
		}
	}
	return param_.nodeCount() == live.nodeCount();
}

int32_t AutoParamData::writeToFile(Serializer& writer, bool writeAutomation, const int32_t* valueForOverride) {
	std::array<char, 9> buffer_storage{};
	char* buffer = buffer_storage.data();

	writer.write("0x");

	// A preset save writes the clip's value under any automation, not where the curve is playing, so the value saved,
	// which becomes the baseline of every clip of the instrument, is the same wherever playback is.
	int32_t value_now = !writeAutomation                                   ? getClipValue()
	                    : ((valueForOverride != nullptr) && isAutomated()) ? *valueForOverride
	                                                                       : getCurrentValue();

	intToHex(value_now, buffer);
	writer.write(buffer);

	if (writeAutomation) {

		for (int32_t i = 0; i < nodes.getNumElements(); i++) {
			ParamNode* this_node = nodes.getElement(i);
			intToHex(getNodeValue(this_node), buffer);
			writer.write(buffer);

			uint32_t pos = this_node->pos;
			if (this_node->interpolated) {
				pos |= ((uint32_t)1 << 31);
			}
			intToHex(pos, buffer);
			writer.write(buffer);
		}
	}
	return value_now;
}

// Returns error code.
// If you're gonna call this, you probably need to tell the ParamSet that this Param has automation now, if it does.
// Or, to make things easier, you should just call the ParamSet instead, if possible.
Error AutoParamData::readFromFile(Deserializer& reader, int32_t readAutomationUpToPos) {

	// Must first delete any automation because sometimes, due to that annoying support I have to do for late-2016
	// files, we'll be overwriting a cloned ParamManager, which might have had automation.
	deleteAutomationBasicForSetup();

	if (!reader.prepareToReadTagOrAttributeValueOneCharAtATime()) {
		return Error::NONE;
	}

	char const* first_chars = reader.readNextCharsOfTagOrAttributeValue(2);
	if (first_chars == nullptr) {
		return Error::NONE;
	}

	// If a decimal, then read the rest of the digits
	if (first_chars[0] != '0' || first_chars[1] != 'x') {
		std::array<char, 12> buffer_storage{};
		char* buffer = buffer_storage.data();
		buffer[0] = first_chars[0];
		buffer[1] = first_chars[1];

		for (int32_t i = 2; i < 12 && ((buffer[i] = reader.readNextCharOfTagOrAttributeValue()) != 0); i++) {}
		buffer[11] = 0;
		setCurrentValueBasicForSetup(stringToInt(buffer));
		return Error::NONE;
	}

	// Or, normal case - hex and automation...

	// First, read the current value
	char const* hex_chars = reader.readNextCharsOfTagOrAttributeValue(8);
	if (hex_chars == nullptr) {
		return Error::NONE;
	}
	setCurrentValueBasicForSetup(static_cast<int32_t>(hexToIntFixedLength(hex_chars, 8)));

	return readAutomationFromFile(reader, readAutomationUpToPos);
}

Error AutoParamData::readAutomationFromFile(Deserializer& reader, int32_t readAutomationUpToPos) {
	const char* hex_chars = nullptr;

	// And now read in the automation
	int32_t num_elements_to_allocate_for = 0;

	if (readAutomationUpToPos == 0) {
		return Error::NONE;
	}
	{

		int32_t prev_pos = -1;

		while (true) {

			// Every time we've reached the end of a cluster...
			if (num_elements_to_allocate_for <= 0) {

				// See how many more chars before the end of the cluster. If there are any...
				uint32_t chars_remaining = reader.getNumCharsRemainingInValueBeforeEndOfCluster();
				if (chars_remaining != 0u) {

					// Allocate space for the right number of notes, and remember how long it'll be before we need to do
					// this check again
					num_elements_to_allocate_for = static_cast<int32_t>(((chars_remaining - 1) / 16) + 1);
					nodes.ensureEnoughSpaceAllocated(
					    num_elements_to_allocate_for); // If it returns false... oh well. We'll fail later
				}
			}

			hex_chars = reader.readNextCharsOfTagOrAttributeValue(16);
			if (hex_chars == nullptr) {
				return Error::NONE;
			}
			auto value = static_cast<int32_t>(hexToIntFixedLength(hex_chars, 8));
			auto pos = static_cast<int32_t>(hexToIntFixedLength(&hex_chars[8], 8));

			bool interpolated = (pos & ((uint32_t)1 << 31)) != 0u;
			if (interpolated) {
				pos &= ~((uint32_t)1 << 31);
			}

			// Ensure there isn't some problem where nodes are out of order...
			if (pos <= prev_pos) {
				// Firmware logging uses a printf-compatible interface.
				// NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
				D_PRINTLN("Automation nodes out of order");
				continue;
			}

			// If we've reached the end of our allowed timeline length for automation...
			if (pos >= readAutomationUpToPos) {

				// If there's a node actually right on the end-point - well, firmware <= 3.1.5 sometimes put one there
				// when it should have been at pos 0. So, reinterpret that data to make it right.
				if (pos == readAutomationUpToPos) {
					return readLegacyAutomationEndpoint(value, interpolated);
				}
				break;
			}

			prev_pos = pos;

			int32_t node_i = nodes.insertAtKey(pos, true);
			if (node_i == -1) {
				return Error::INSUFFICIENT_RAM;
			}
			ParamNode* node = nodes.getElement(node_i);
			setNodeValue(node, value);
			node->interpolated = interpolated;

			num_elements_to_allocate_for--;
		}
	}

	return Error::NONE;
}

Error AutoParamData::readLegacyAutomationEndpoint(int32_t value, bool interpolated) {
	auto* first_node = nodes.getElement(0);
	if (first_node != nullptr && first_node->pos == 0) {
		return Error::NONE;
	}
	Error error = nodes.insertAtIndex(0);
	if (error != Error::NONE) {
		return error;
	}
	first_node = nodes.getElement(0);
	first_node->pos = 0;
	setNodeValue(first_node, value);
	first_node->interpolated = interpolated;
	return Error::NONE;
}

namespace {
// A value in a parameter string: 8 hex digits when it fits in 32 bits, else 'w' and 16, as two's complement.
void writeLayeredValue(Serializer& writer, int64_t value) {
	std::array<char, 9> buffer{};
	if (value == static_cast<int32_t>(value)) {
		intToHex(static_cast<int32_t>(value), buffer.data());
		writer.write(buffer.data());
		return;
	}
	auto bits = static_cast<uint64_t>(value);
	writer.write("w");
	intToHex(static_cast<int32_t>(bits >> 32), buffer.data());
	writer.write(buffer.data());
	intToHex(static_cast<int32_t>(bits), buffer.data());
	writer.write(buffer.data());
}

enum class ValueRead { OK, END, INVALID };

// END means the string has ended, and its closing quote has been read.
// 8 hex digits, in either case, as 32 bits. Anything else, e.g. a song editor's typo, is corrupt, rather than read as
// some other value.
std::optional<uint32_t> readHex32(const char* chars) {
	uint32_t value = 0;
	auto [end, error] = std::from_chars(chars, chars + 8, value, 16);
	return (error == std::errc{} && end == chars + 8) ? std::optional(value) : std::nullopt;
}

ValueRead readLayeredValue(Deserializer& reader, int64_t& value) {
	const char* first = reader.readNextCharsOfTagOrAttributeValue(1);
	if (first == nullptr) {
		return ValueRead::END;
	}
	if (*first == 'w') {
		const char* chars = reader.readNextCharsOfTagOrAttributeValue(16);
		if (chars == nullptr) {
			return ValueRead::END;
		}
		std::optional<uint32_t> high = readHex32(chars);
		std::optional<uint32_t> low = readHex32(chars + 8);
		if (!high.has_value() || !low.has_value()) {
			return ValueRead::INVALID;
		}
		value = std::bit_cast<int64_t>((uint64_t{*high} << 32) | *low);
	}
	else {
		std::array<char, 8> digits{};
		digits[0] = *first;
		const char* rest = reader.readNextCharsOfTagOrAttributeValue(7);
		if (rest == nullptr) {
			return ValueRead::END;
		}
		std::copy_n(rest, 7, digits.begin() + 1);
		std::optional<uint32_t> bits = readHex32(digits.data());
		if (!bits.has_value()) {
			return ValueRead::INVALID;
		}
		value = std::bit_cast<int32_t>(*bits);
	}
	// Valid layer values fit comfortably here. Reject corrupt values which could overflow node storage,
	// interpolation or baseline arithmetic.
	constexpr int64_t limit = ParamNodeOffset::kMax / 8;
	return (value >= -limit && value <= limit) ? ValueRead::OK : ValueRead::INVALID;
}

// Reads the rest of a string which hasn't ended, so the next field can be read.
void skipRestOfValue(Deserializer& reader) {
	while (reader.readNextCharsOfTagOrAttributeValue(1) != nullptr) {}
}
} // namespace

// A song's parameter string, version 1: "1:", the clip value, then each node's position, with bit 31 set if it's
// interpolated, as 8 hex digits, and its offset from the clip value. It holds all of the parameter's saved state.
void AutoParamData::writeLayeredToFile(Serializer& writer) const {
	writer.write("1:");
	writeLayeredValue(writer, getUnclampedClipValue());
	for (int32_t i = 0; i < nodes.getNumElements(); ++i) {
		const ParamNode* node = nodes.getElement(i);
		std::array<char, 9> position{};
		uint32_t pos = node->pos;
		if (node->interpolated) {
			pos |= uint32_t{1} << 31;
		}
		intToHex(static_cast<int32_t>(pos), position.data());
		writer.write(position.data());
		writeLayeredValue(writer, node->offset);
	}
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
Error AutoParamData::readLayeredFromFile(Deserializer& reader, int32_t readAutomationUpToPos) {
	if (!reader.prepareToReadTagOrAttributeValueOneCharAtATime()) {
		return Error::FILE_UNSUPPORTED;
	}
	const char* version = reader.readNextCharsOfTagOrAttributeValue(2);
	if (version == nullptr) {
		return Error::FILE_UNSUPPORTED;
	}
	int64_t clip_value = 0;
	ValueRead read =
	    (version[0] == '1' && version[1] == ':') ? readLayeredValue(reader, clip_value) : ValueRead::INVALID;
	if (read != ValueRead::OK) {
		// A later version, or a corrupt string, leaves the parameter as it was.
		if (read == ValueRead::INVALID) {
			skipRestOfValue(reader);
		}
		return Error::FILE_UNSUPPORTED;
	}
	deleteAutomationBasicForSetup();
	if (clipValue() != nullptr) {
		clipValue()->setUnclampedValue(clip_value);
	}
	else {
		setStandaloneValue(ClipParamValue::resolve(clip_value));
	}
	Error error = Error::NONE;
	bool ended = false;
	int32_t prev_pos = -1;
	// How many more nodes there's room reserved for. A node is 16 characters, or 25 with a wide offset, so the
	// characters left before the end of the cluster bound the nodes it still holds. Reserving room for them at once,
	// as the legacy reader does, saves growing the curve as each is read. It's more than the curve needs if its
	// offsets are wide or the read stops at readAutomationUpToPos, so what's left over is given back below.
	int32_t reserved = 0;
	while (readAutomationUpToPos != 0) {
		if (reserved <= 0) {
			int32_t chars_remaining = reader.getNumCharsRemainingInValueBeforeEndOfCluster();
			if (chars_remaining > 0) {
				reserved = ((chars_remaining - 1) / 16) + 1;
				// Without the memory, inserting a node fails below.
				static_cast<void>(nodes.ensureEnoughSpaceAllocated(reserved));
			}
		}
		--reserved;
		const char* position = reader.readNextCharsOfTagOrAttributeValue(8);
		if (position == nullptr) {
			ended = true;
			break;
		}
		std::optional<uint32_t> read_pos = readHex32(position);
		if (!read_pos.has_value()) {
			break;
		}
		uint32_t pos = *read_pos;
		bool interpolated = (pos & (uint32_t{1} << 31)) != 0;
		pos &= ~(uint32_t{1} << 31);
		int64_t offset = 0;
		read = readLayeredValue(reader, offset);
		if (read != ValueRead::OK) {
			ended = read == ValueRead::END;
			break;
		}
		if (std::cmp_less_equal(pos, prev_pos)) {
			continue;
		}
		if (std::cmp_greater_equal(pos, readAutomationUpToPos)) {
			break;
		}
		prev_pos = static_cast<int32_t>(pos);
		int32_t node_i = nodes.insertAtKey(prev_pos, true);
		if (node_i == -1) {
			error = Error::INSUFFICIENT_RAM;
			break;
		}
		ParamNode* node = nodes.getElement(node_i);
		node->offset = offset;
		node->interpolated = interpolated;
	}
	if (!ended) {
		skipRestOfValue(reader);
	}
	// Playback sets the value from the curve wherever it starts; until then, use the loop's start.
	if (isAutomated()) {
		// Normal growth keeps a few spare nodes too, so a few left over aren't worth a copy.
		constexpr int32_t spare_nodes_kept = 8;
		if (reserved > spare_nodes_kept) {
			nodes.releaseUnusedSpace();
		}
		setCurveValue(getOffsetAtPos(0, readAutomationUpToPos));
	}
	else {
		// Room reserved for nodes which weren't read, e.g. all past the read limit, goes again.
		deleteAutomationBasicForSetup();
	}
	return error;
}
