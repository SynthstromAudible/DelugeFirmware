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

#include "util/cfunctions.h"

int32_t getNumDecimalDigits(uint32_t number) {
	uint32_t size_test = 10;
	int32_t total_num_digits = 1;
	while (number >= size_test) {
		total_num_digits++;
		if (total_num_digits == 10) {
			break;
		}
		size_test *= 10;
	}
	return total_num_digits;
}

void intToString(int32_t number, char* __restrict__ buffer, int32_t minNumDigits) {

	int32_t is_negative = (number < 0);
	// Written from its magnitude, unsigned: the most negative number has no positive counterpart in 32 bits.
	uint32_t magnitude = is_negative ? (uint32_t)0 - (uint32_t)number : (uint32_t)number;

	int32_t total_num_digits = getNumDecimalDigits(magnitude);

	if (total_num_digits < minNumDigits) {
		total_num_digits = minNumDigits;
	}

	if (is_negative) {
		total_num_digits++;
		buffer[0] = '-';
	}

	buffer[total_num_digits] = 0;
	int32_t char_pos = total_num_digits - 1;
	while (1) {
		if (char_pos == is_negative) {
			buffer[char_pos] = (char)('0' + magnitude);
			break;
		}
		uint32_t divided = magnitude / 10;
		buffer[char_pos--] = (char)('0' + (magnitude - (divided * 10)));
		magnitude = divided;
	}
}
