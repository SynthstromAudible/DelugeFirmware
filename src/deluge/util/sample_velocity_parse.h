/*
 * Copyright (c) 2024-2026 Synthstrom Audible Limited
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

#include "storage/multi_range/multisample_range.h"
#include <cstdint>

/// Scans `filename` (just the file's own name, not a full path) for the last case-insensitive
/// occurrence of "vel" - allowing it to be followed by more letters, so "velocity" matches too -
/// followed (after skipping any run of '_', '-' or ' ' separators) by 1-3 digits forming a value in
/// [1, 127]. On a match, writes the value to *outVelocity and returns true; otherwise returns false
/// and leaves *outVelocity untouched.
///
/// The "vel" has to start a word: at the start of the name, after anything that isn't a letter, or at
/// a lower-to-upper case change. Without that, the "vel" inside "Level 3" or "Novel2" would read as a
/// velocity, and a set of files numbered that way would import with nonsense bands.
///
/// Deliberately requires the "vel" marker rather than a bare digit run or a bare "v" prefix, since a
/// bare "v" collides with common version-tag conventions ("Kick_v2.wav" meaning "version 2", not
/// velocity 2). Examples that match: "Kick_C1_vel100.wav" -> 100, "Snare-VEL64.wav" -> 64,
/// "HatVelocity1.wav" -> 1. Examples that don't: "Kick_v2.wav" (no "vel"), "Tom_vel200.wav" (200 is
/// out of Deluge's real 1-127 velocity range), "Ride_velvet.wav" (letters follow "vel", digits never
/// found before the next non-digit), "Level 3.wav" (the "vel" is inside a word).
bool tryParseVelocityFromFilename(char const* filename, uint8_t* outVelocity);

/// The longest name getSampleTakeName() needs room for: FatFS's longest file name.
constexpr int32_t kMaxSampleTakeNameLength = 255;

/// Writes into `out` (`outSize` bytes, including the terminating null) the name of the sound a sample file is a
/// take of: its file name without the extension, velocity tags (as tryParseVelocityFromFilename() reads them) or
/// round-robin tags ("rr", "var", "vari" or "variation" starting a word, then optional '_', '-' or ' ' separators
/// and a 1-3 digit take number), along with the separator that joined each tag on. Returns the name's length.
///
/// Examples: "Snare_rr2.wav" -> "Snare", "Snare_vel40_RR1.wav" -> "Snare", "rr3 Kick.wav" -> "Kick",
/// "Clap_var2.wav", "Clap Variation 2.wav" -> "Clap", "Tom1.wav" -> "Tom1" (a bare number is no tag: Tom1 and Tom2
/// are different drums).
int32_t getSampleTakeName(char const* filename, char* out, int32_t outSize);

/// Whether two sample files are takes of the same sound: their getSampleTakeName()s match, ignoring case.
bool areTakesOfSameSample(char const* filenameA, char const* filenameB);

/// Whether a sample file is a take of the sound whose getSampleTakeName() is `takeName`. For checking many files
/// against one, without working out its name each time.
bool isTakeOfSample(char const* takeName, char const* filename);

/// A number worked out from a sample file's getSampleTakeName(), ignoring case, so it's the same for every take of a
/// sound. Files whose numbers differ are not takes of one sound, which is quick to check across a whole folder. Two
/// different sounds can have the same number too, so isTakeOfSample() has the last word.
uint32_t getSampleTakeKey(char const* filename);

/// Given `count` (1..kMaxSampleTable + 1) velocity values - one per round-robin slot, in
/// slot order - fills outMin/outMax (each `count` entries, indexed the same as `velocities`) with
/// each slot's band, and returns how many distinct layers there are.
///
/// Each distinct value is one layer. The layers partition 1-127: sorted ascending, with a boundary
/// at the midpoint between each neighbouring pair (rounded down, the layer below keeps the boundary
/// value itself), so they are contiguous and don't overlap whatever order the input is in. Slots
/// with the same value are takes of the same layer and get the same band, which Velocity mode then
/// alternates between.
///
/// Used to turn folder-import velocity tags into round-robin slot ranges (see
/// MultisampleRange::setVelocityRange()). `count` <= 1 leaves the outputs alone and returns `count`.
int32_t computeVelocityLayerBoundaries(const uint8_t* velocities, int32_t count, uint8_t* outMin, uint8_t* outMax);
