/*
 * Copyright © 2020-2023 Synthstrom Audible Limited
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

#include "oled.h"
#include <cstdint>
#include <util/containers.h>

namespace deluge::hid::display {

const uint8_t OLED::folderIcon[] = {
    0b11111000, //<
    0b10001000, //<
    0b10001100, //<
    0b10001010, //<
    0b10000110, //<
    0b10000010, //<
    0b10000010, //<
    0b11111100, //<
};

const uint8_t OLED::waveIcon[] = {
    0b00010000, //<
    0b11111110, //<
    0b00111000, //<
    0b00010000, //<
    0b00111000, //<
    0b01111100, //<
    0b00111000, //<
    0b00010000, //<
};

const uint8_t OLED::songIcon[] = {
    0b00000000, //<
    0b01100000, //<
    0b11110000, //<
    0b11110000, //<
    0b01111110, //<
    0b00000110, //<
    0b00000110, //<
    0b00000011, //<
    0b00000011, //<
};

const uint8_t OLED::synthIcon[] = {
    0b11111110, //<
    0b11100000, //<
    0b00000000, //<
    0b11111110, //<
    0b00000000, //<
    0b11100000, //<
    0b11111110, //<
    0b00000000, //<
};

const uint8_t OLED::kitIcon[] = {
    0b00111100, //<
    0b01001010, //<
    0b11110001, //<
    0b10010001, //<
    0b10010001, //<
    0b11110001, //<
    0b01001010, //<
    0b00111100, //<
};

// midi icon is 9 pixels wide, icons are normally 8 pixels wide
// to accomodate rendering that right edge, a second icon is added below
// to be rendered right after this one
const uint8_t OLED::midiIcon[] = {
    0b01111100, //<
    0b10000010, //<
    0b00101001, //<
    0b10000001, //<
    0b10000101, //<
    0b10000001, //<
    0b00101001, //<
    0b10000010, //<
};

const uint8_t OLED::midiIconPt2[] = {
    0b01111100, //<
    0b00000000, //<
    0b00000000, //<
    0b00000000, //<
    0b00000000, //<
    0b00000000, //<
    0b00000000, //<
    0b00000000, //<
};

const uint8_t OLED::downArrowIcon[] = {
    0b00010000, //<
    0b00100000, //<
    0b01111111, //<
    0b00100000, //<
    0b00010000, //<
};

const uint8_t OLED::upgradedIcon[] = {
    0b00000100, //<
    0b00000010, //<
    0b01111111, //<
    0b00000010, //<
    0b00000100, //<
};

const uint8_t OLED::rightArrowIcon[] = {
    0b00010101, //<
    0b00001110, //<
    0b00000100, //<
};

// This icon is missing the bottom row because it's 9 pixels tall and bytes only have 8 bits. Remember to draw a
// rectangle under it so it looks correct
const uint8_t OLED::lockIcon[] = {
    0b11111000, //<
    0b11111110, //<
    0b00001001, //<
    0b01111001, //<
    0b01111001, //<
    0b11111110, //<
    0b11111000, //<
};

const uint8_t OLED::checkedBoxIcon[] = {
    0b11111110, //<
    0b10000010, //<
    0b10011010, //<
    0b10110010, //<
    0b10011010, //<
    0b10001100, //<
    0b11100110, //<
};

const uint8_t OLED::uncheckedBoxIcon[] = {
    0b11111110, //<
    0b10000010, //<
    0b10000010, //<
    0b10000010, //<
    0b10000010, //<
    0b10000010, //<
    0b11111110, //<
};

const uint8_t OLED::submenuArrowIcon[] = {
    0b00000000, //<
    0b00000000, //<
    0b01000100, //<
    0b00101000, //<
    0b00010000, //<
    0b00000000, //<
    0b00000000, //<
};

const uint8_t OLED::submenuArrowIconBold[] = {
    0b00000000, //<
    0b00000000, //<
    0b11000110, //<
    0b01101100, //<
    0b00111000, //<
    0b00010000, //<
    0b00000000, //<
};

const uint8_t OLED::metronomeIcon[] = {
    0b11100000, //<
    0b11011100, //<
    0b11000011, //<
    0b11100001, //<
    0b11010011, //<
    0b11011000, //<
    0b11100100, //<
};

} // namespace deluge::hid::display
