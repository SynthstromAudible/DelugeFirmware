/*
 * Copyright © 2026 Mark Adams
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

#include "model/time_signature.h"

namespace {

bool isUnit(int32_t unit) {
	return unit == 2 || unit == 4 || unit == 8 || unit == 16;
}

/// Reads a decimal number of up to two digits from the front of text, consuming it.
std::optional<int32_t> readNumber(std::string_view& text) {
	int32_t value = 0;
	size_t digits = 0;
	while (digits < text.size() && text[digits] >= '0' && text[digits] <= '9') {
		if (digits == 2) {
			return std::nullopt;
		}
		value = value * 10 + (text[digits] - '0');
		digits++;
	}
	if (digits == 0) {
		return std::nullopt;
	}
	text.remove_prefix(digits);
	return value;
}

/// Appends a number of up to two digits, if there's room for it and a NUL.
void appendNumber(char* buffer, size_t size, size_t& at, int32_t value) {
	char digits[2];
	int32_t count = 0;
	do {
		digits[count++] = static_cast<char>('0' + value % 10);
		value /= 10;
	} while (value != 0 && count < 2);
	while (count > 0) {
		if (at + 1 < size) {
			buffer[at] = digits[count - 1];
		}
		at++;
		count--;
	}
}

void appendChar(char* buffer, size_t size, size_t& at, char c) {
	if (at + 1 < size) {
		buffer[at] = c;
	}
	at++;
}

} // namespace

bool TimeSignature::isValid() const {
	if (beats < kMinTimeSignatureBeats || beats > kMaxTimeSignatureBeats || !isUnit(unit)
	    || numGroups > kMaxTimeSignatureGroups) {
		return false;
	}
	if (numGroups == 0) {
		return true;
	}
	int32_t sum = 0;
	for (int32_t i = 0; i < numGroups; i++) {
		if (groups[i] == 0) {
			return false;
		}
		sum += groups[i];
	}
	return sum == beats;
}

int32_t TimeSignature::countdownFromSixteenths(int32_t sixteenths) const {
	// A 4/4 bar is 16 sixteenths
	const auto bar = static_cast<int32_t>(barLength(16));
	if (sixteenths > bar) {
		return (sixteenths - 1) / bar + 1;
	}
	const int32_t beat = 16 / unit;
	return -((sixteenths - 1) / beat + 1);
}

size_t TimeSignature::toString(char* buffer, size_t size) const {
	size_t at = 0;
	appendNumber(buffer, size, at, beats);
	appendChar(buffer, size, at, '/');
	appendNumber(buffer, size, at, unit);
	for (int32_t i = 0; i < numGroups; i++) {
		appendChar(buffer, size, at, i == 0 ? ':' : '+');
		appendNumber(buffer, size, at, groups[i]);
	}
	if (size > 0) {
		buffer[at < size ? at : size - 1] = '\0';
	}
	return at < size ? at : size - 1;
}

std::optional<TimeSignature> TimeSignature::parse(std::string_view text) {
	TimeSignature signature;
	auto beats = readNumber(text);
	if (!beats || text.empty() || text.front() != '/') {
		return std::nullopt;
	}
	text.remove_prefix(1);
	auto unit = readNumber(text);
	if (!unit) {
		return std::nullopt;
	}
	signature.beats = static_cast<uint8_t>(*beats);
	signature.unit = static_cast<uint8_t>(*unit);

	if (!text.empty()) {
		if (text.front() != ':') {
			return std::nullopt;
		}
		do {
			text.remove_prefix(1); // ':' or '+'
			if (signature.numGroups == kMaxTimeSignatureGroups) {
				return std::nullopt;
			}
			auto group = readNumber(text);
			if (!group) {
				return std::nullopt;
			}
			signature.groups[signature.numGroups++] = static_cast<uint8_t>(*group);
		} while (!text.empty() && text.front() == '+');
		if (!text.empty()) {
			return std::nullopt;
		}
	}

	if (!signature.isValid()) {
		return std::nullopt;
	}
	return signature;
}
