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

#include "const_functions.h"
#include "definitions_cxx.hpp"
#include "fatfs/ff.h"
#include "gui/colour/colour.h" // IWYU pragma: export todo: this probably shouldn't be exported from here
#include "util/cfunctions.h"   // IWYU pragma: export - minimal set of functions which need c linkage
#include "util/d_string.h"
#include "util/db_shift.h"
#include "util/fast_pythag.h"
#include "util/fixedpoint.h"
#include "util/lookuptables/lookuptables.h"
#include "util/name_compare.h" // IWYU pragma: export - strcmpspecial and friends used to live here
#include "util/waves.h"
#include <bit>
#include <cstdint>
#include <cstring>
#include <string>

namespace deluge::gui {
class UI;
UI* getCurrentUI();
} // namespace deluge::gui
using deluge::gui::getCurrentUI;
using deluge::gui::UI;

extern const uint8_t modButtonX[];
extern const uint8_t modButtonY[];

extern uint8_t subModeToReturnTo;

extern int32_t paramRanges[];
extern int32_t paramNeutralValues[];

void functionsInit();

char const* getThingName(OutputType outputType);
char const* getOutputTypeName(OutputType outputType, int32_t channel);

// bits must be *less* than 32! I.e. 31 or less
[[gnu::always_inline]] inline int32_t signed_saturate_operand_unknown(int32_t val, int32_t bits) {

	// Despite having this switch at the per-audio-sample level, it doesn't introduce any slowdown compared to just
	// always saturating by the same amount!
	switch (bits) {
	case 31:
		return signed_saturate<31>(val);
	case 30:
		return signed_saturate<30>(val);
	case 29:
		return signed_saturate<29>(val);
	case 28:
		return signed_saturate<28>(val);
	case 27:
		return signed_saturate<27>(val);
	case 26:
		return signed_saturate<26>(val);
	case 25:
		return signed_saturate<25>(val);
	case 24:
		return signed_saturate<24>(val);
	case 23:
		return signed_saturate<23>(val);
	case 22:
		return signed_saturate<22>(val);
	case 21:
		return signed_saturate<21>(val);
	case 20:
		return signed_saturate<20>(val);
	case 19:
		return signed_saturate<19>(val);
	case 18:
		return signed_saturate<18>(val);
	case 17:
		return signed_saturate<17>(val);
	case 16:
		return signed_saturate<16>(val);
	case 15:
		return signed_saturate<15>(val);
	case 14:
		return signed_saturate<14>(val);
	case 13:
		return signed_saturate<13>(val);
	default:
		return signed_saturate<12>(val);
	}
}

template <uint8_t lshift>
[[gnu::always_inline]] inline int32_t lshiftAndSaturate(int32_t val) {
	return signed_saturate<32 - lshift>(val) << lshift;
}

// lshift must be greater than 0! Not 0
[[gnu::always_inline]] inline int32_t lshiftAndSaturateUnknown(int32_t val, uint8_t lshift) {
	return signed_saturate_operand_unknown(val, 32 - lshift) << lshift;
}

[[gnu::always_inline]] constexpr uint32_t charsToIntegerConstant(char a, char b, char c, char d) {
	return (static_cast<uint32_t>(a)) | (static_cast<uint32_t>(b) << 8) | (static_cast<uint32_t>(c) << 16)
	       | (static_cast<uint32_t>(d) << 24);
}

[[gnu::always_inline]] constexpr uint16_t charsToIntegerConstant(char a, char b) {
	return (static_cast<uint16_t>(a)) | (static_cast<uint16_t>(b) << 8);
}

/// A string's first four characters as one number, which a switch compares with charsToIntegerConstant()'s. They're
/// copied out, as the string needn't be aligned for a 32-bit read.
[[gnu::always_inline]] inline uint32_t firstFourChars(char const* string) {
	uint32_t chars = 0;
	std::memcpy(&chars, string, sizeof(chars));
	return chars;
}

/// Whether a value read from a file begins "0x", as a hex number does.
[[gnu::always_inline]] inline bool startsHex(char const* chars) {
	return std::memcmp(chars, "0x", 2) == 0;
}
/**
 * replace single asterix with a single digit
 * single asterix works for single digits only
 * replace double asterix with a double digit
 * double asterix works with single and double digits only
 */
[[gnu::always_inline]] constexpr void asterixToInt(char* str, int32_t i) {
	while (*str != 0) {
		// if double asterix (two digits)
		if (*str == '*' && *(str + 1) == '*') {
			intToString(i, str, 2);
			break;
		}
		// if single asterix (single digit)
		else if (*str == '*') {
			*str = (char)('0' + i);
			break;
		}
		str++;
	}
}

void replace_char(char* str, const char* in_str, char find, char replace);

/// pads a string up to a num of characters if the current string size is shorter than num
[[gnu::always_inline]] constexpr void padStringTo(std::string& str, const size_t num) {
	if (num > str.size()) {
		str.insert(0, num - str.size(), ' ');
	}
}

int32_t stringToInt(char const* string);
int32_t stringToUIntOrError(char const* mem);
int32_t memToUIntOrError(char const* mem, char const* const memEnd);
void getInstrumentPresetFilename(char const* filePrefix, int16_t presetNumber, int8_t presetSubslotNumber,
                                 char* fileName);
char const* oscTypeToString(OscType osctype);
OscType stringToOscType(char const* string);

char const* lfoTypeToString(LFOType oscType);
LFOType stringToLFOType(char const* string);

char const* synthModeToString(SynthMode synthMode);
SynthMode stringToSynthMode(char const* string);

char const* polyphonyModeToString(PolyphonyMode synthMode);
PolyphonyMode stringToPolyphonyMode(char const* string);

char const* fxTypeToString(ModFXType fxType);
ModFXType stringToFXType(char const* string);

char const* modFXParamToString(ModFXParam fxType);
ModFXParam stringToModFXParam(char const* string);

char const* filterTypeToString(FilterType fxType);
FilterType stringToFilterType(char const* string);

ArpMode oldModeToArpMode(OldArpMode oldMode);
ArpNoteMode oldModeToArpNoteMode(OldArpMode oldMode);
ArpOctaveMode oldModeToArpOctaveMode(OldArpMode oldMode);

char const* oldArpModeToString(OldArpMode mode);
OldArpMode stringToOldArpMode(char const* string);

char const* arpModeToString(ArpMode mode);
ArpMode stringToArpMode(char const* string);

char const* arpNoteModeToString(ArpNoteMode mode);
ArpNoteMode stringToArpNoteMode(char const* string);

char const* arpOctaveModeToString(ArpOctaveMode mode);
ArpOctaveMode stringToArpOctaveMode(char const* string);

char const* arpMpeModSourceToString(ArpMpeModSource modSource);
ArpMpeModSource stringToArpMpeModSource(char const* string);

char const* inputChannelToString(AudioInputChannel inputChannel);
AudioInputChannel stringToInputChannel(char const* string);

char const* sequenceDirectionModeToString(SequenceDirection sequenceDirectionMode);
SequenceDirection stringToSequenceDirectionMode(char const* string);
char const* launchStyleToString(LaunchStyle launchStyle);
LaunchStyle stringToLaunchStyle(char const* string);

char const* getInstrumentFolder(OutputType outputType);

int32_t getExp(int32_t presetValue, int32_t adjustment);

bool isAudioFilename(char const* filename);
bool isAiffFilename(char const* filename);

char const* getFileNameFromEndOfPath(char const* filePathChars);

int32_t lookupReleaseRate(int32_t input);
int32_t getParamFromUserValue(uint8_t p, int8_t userValue);
int32_t getLookupIndexFromValue(int32_t value, const int32_t* table, int32_t maxIndex);
int32_t instantTan(int32_t input);

int32_t combineHitStrengths(int32_t strength1, int32_t strength2);

int32_t cableToLinearParamShortcut(int32_t sourceValue);
int32_t cableToExpParamShortcut(int32_t sourceValue);

class Sound;
struct StereoSample;
[[gnu::always_inline]] inline int32_t getFinalParameterValueHybrid(int32_t paramNeutralValue, int32_t patchedValue) {
	// Allows for max output values of +- 1073741824, which the panning code understands as the full range from left to
	// right
	int32_t preLimits = (paramNeutralValue >> 2) + (patchedValue >> 1);
	return signed_saturate<32 - 3>(preLimits) << 2;
}

[[gnu::always_inline]] inline int32_t getFinalParameterValueVolume(int32_t paramNeutralValue, int32_t patchedValue) {
	// moved from cpp file to inline, comments preserved from rohan

	// patchedValue's range is ideally +- 536870912, but may get up to 1610612736 due to multiple patch cables having
	// been multiplied

	// No need for max/min here - it's already been taken care of in patchAllCablesToParameter(),
	// ... or if we got here from patchSourceToAllExclusiveCables(), there's no way it could have been too big
	int32_t positivePatchedValue = patchedValue + 536870912;

	// positivePatchedValue's range is ideally 0 ("0") to 1073741824 ("2"), but potentially up to 2147483647 ("4").
	// 536870912 represents "1".

	// If this parameter is a volume one, then apply a parabola curve to the patched value, at this late stage
	/*
	if (isVolumeParam) {
	    // But, our output value can't get bigger than 2147483647 ("4"), which means we have to clip our input off at
	1073741824 ("2") if (positivePatchedValue >= 1073741824) positivePatchedValue = 2147483647; else {
	        //int32_t madeSmaller = positivePatchedValue >> 15;
	        //positivePatchedValue = (madeSmaller * madeSmaller) << 1;
	        positivePatchedValue = (positivePatchedValue >> 15) * (positivePatchedValue >> 14);
	    }
	}
	*/

	// This is a temporary (?) fix I've done to allow FM modulator amounts to get past where I clipped off volume
	// params. So now volumes can get higher too. Problem? Not sure.

	// But, our output value can't get bigger than 2147483647 ("4"), which means we have to clip our input off at
	// 1073741824 ("2")
	positivePatchedValue = (positivePatchedValue >> 16) * (positivePatchedValue >> 15);

	// return multiply_32x32_rshift32(positivePatchedValue, paramNeutralValue) << 5;

	// Must saturate, otherwise mod fx depth can easily overflow
	return lshiftAndSaturate<5>(multiply_32x32_rshift32(positivePatchedValue, paramNeutralValue));
}

[[gnu::always_inline]] inline int32_t getFinalParameterValueLinear(int32_t paramNeutralValue, int32_t patchedValue) {
	// moved from cpp file to inline, comments preserved from rohan

	// patchedValue's range is ideally +- 536870912 ('1'), but may get up to 1610612736 ('3') due to multiple patch
	// cables having been multiplied

	// No need for max/min here - it's already been taken care of in patchAllCablesToParameter(),
	// ... or if we got here from patchSourceToAllExclusiveCables(), there's no way it could have been too big
	int32_t positivePatchedValue = patchedValue + 536870912;

	// positivePatchedValue's range is ideally 0 ("0") to 1073741824 ("2"), but potentially up to 2147483647 ("4").
	// 536870912 represents "1".

	// Must saturate, otherwise sustain level can easily overflow
	return lshiftAndSaturate<3>(multiply_32x32_rshift32(positivePatchedValue, paramNeutralValue));
}
int32_t getFinalParameterValueExp(int32_t paramNeutralValue, int32_t patchedValue);
int32_t getFinalParameterValueExpWithDumbEnvelopeHack(int32_t paramNeutralValue, int32_t patchedValue, int32_t p);

char const* getSourceDisplayNameForOLED(PatchSource s);

char const* sourceToString(PatchSource source);
PatchSource stringToSource(char const* string);
char const* sourceToStringShort(PatchSource source);

int32_t quickLog(uint32_t input);

// Inline so that the shifts are constants wherever the numbers of bits are
[[gnu::always_inline]] inline int32_t interpolateTable(uint32_t input, int32_t numBitsInInput, const uint16_t* table,
                                                       int32_t numBitsInTableSize = 8) {
	int32_t whichValue = input >> (numBitsInInput - numBitsInTableSize);
	int32_t value1 = table[whichValue];
	int32_t value2 = table[whichValue + 1];

	int32_t rshiftAmount = numBitsInInput - 15 - numBitsInTableSize;
	uint32_t rshifted;
	if (rshiftAmount >= 0) {
		rshifted = input >> rshiftAmount;
	}
	else {
		rshifted = input << (-rshiftAmount);
	}

	int32_t strength2 = rshifted & 32767;
	return (value1 << 15) + (value2 - value1) * strength2;
}
uint32_t interpolateTableInverse(int32_t tableValueBig, int32_t numBitsInLookupOutput, const uint16_t* table,
                                 int32_t numBitsInTableSize = 8);

// input must not have any extra bits set than numBitsInInput specifies
// Output of this function (unlike the regular 1d one) is only +- 1073741824
[[gnu::always_inline]] inline int32_t interpolateTableSigned2d(uint32_t inputX, uint32_t inputY,
                                                               int32_t numBitsInInputX, int32_t numBitsInInputY,
                                                               const int16_t* table, int32_t numBitsInTableSizeX,
                                                               int32_t numBitsInTableSizeY) {

	int32_t whichValue = inputY >> (numBitsInInputY - numBitsInTableSizeY);

	int32_t tableSizeOneRow = (1 << numBitsInTableSizeX) + 1;

	int32_t value1 =
	    interpolateTableSigned(inputX, numBitsInInputX, &table[whichValue * tableSizeOneRow], numBitsInTableSizeX);
	int32_t value2 = interpolateTableSigned(inputX, numBitsInInputX, &table[(whichValue + 1) * tableSizeOneRow],
	                                        numBitsInTableSizeX);

	int32_t lshiftAmount = 31 + numBitsInTableSizeY - numBitsInInputY;

	uint32_t strength2;

	if (lshiftAmount >= 0)
		strength2 = (inputY << lshiftAmount) & 2147483647;
	else
		strength2 = (inputY >> (0 - lshiftAmount)) & 2147483647;

	uint32_t strength1 = 2147483647 - strength2;
	return multiply_32x32_rshift32(value1, strength1) + multiply_32x32_rshift32(value2, strength2);
}

template <unsigned saturationAmount>
[[gnu::always_inline]] inline int32_t getTanH(int32_t input) {
	uint32_t workingValue;

	if (saturationAmount)
		workingValue = (uint32_t)lshiftAndSaturate<saturationAmount>(input) + 2147483648u;
	else
		workingValue = (uint32_t)input + 2147483648u;

	return interpolateTableSigned(workingValue, 32, tanHSmall, 8) >> (saturationAmount + 2);
}

[[gnu::always_inline]] inline int32_t getTanHUnknown(int32_t input, uint32_t saturationAmount) {
	uint32_t workingValue;

	if (saturationAmount)
		workingValue = (uint32_t)lshiftAndSaturateUnknown(input, saturationAmount) + 2147483648u;
	else
		workingValue = (uint32_t)input + 2147483648u;

	return interpolateTableSigned(workingValue, 32, tanHSmall, 8) >> (saturationAmount + 2);
}

[[gnu::always_inline]] inline int32_t getTanHAntialiased(int32_t input, uint32_t* lastWorkingValue,
                                                         uint32_t saturationAmount) {

	uint32_t workingValue = (uint32_t)lshiftAndSaturateUnknown(input, saturationAmount) + 2147483648u;

	int32_t toReturn = interpolateTableSigned2d(workingValue, *lastWorkingValue, 32, 32, &tanH2d[0][0], 7, 6)
	                   >> (saturationAmount + 1);
	*lastWorkingValue = workingValue;
	return toReturn;
}

int32_t getDecay8(uint32_t input, uint8_t numBitsInInput);
int32_t getDecay4(uint32_t input, uint8_t numBitsInInput);

#define znew (z = 36969 * (z & 65535) + (z >> 16))
#define wnew (w = 18000 * (w & 65535) + (w >> 16))
#define MWC (int32_t)((znew << 16) + wnew)

[[gnu::always_inline]] inline uint8_t getRandom255() {
	return CONG >> 24;
}

[[gnu::always_inline]] inline int32_t getNoise() {
	return CONG;
}

/// generates a triangle distribution from -1q31 to 1q31 centered on 0 (Irwin-Hall)
inline q31_t sampleTriangleDistribution() {
	auto u1 = getNoise();
	auto u2 = getNoise();
	auto s = add_saturate(u1, u2);
	return s;
}

void seedRandom();

int32_t random(int32_t upperLimit);
bool shouldDoPanning(int32_t panAmount, int32_t* amplitudeL, int32_t* amplitudeR);

uint32_t getOscInitialPhaseForZero(OscType waveType);
int32_t doLanczos(int32_t* data, int32_t pos, uint32_t posWithinPos, int32_t memoryNumElements);
int32_t doLanczosCircular(int32_t* data, int32_t pos, uint32_t posWithinPos, int32_t memoryNumElements);

// intensity is out of 65536 now
// occupancyMask is out of 64 now
inline RGB drawSquare(const RGB& squareColour, int32_t intensity, const RGB& square, uint8_t* occupancyMask,
                      int32_t occupancyFromWhichColourCame) {

	int32_t modifiedIntensity = intensity; //(intensity * occupancyFromWhichColourCame) >> 6; // Out of 65536

	// Make new colour being drawn into this square marginalise the colour already in the square
	int32_t colourRemainingAmount = 65536;

	// We know how much colour we want to add to this square, so constrain any existing colour to the remaining "space"
	// that it may still occupy
	int32_t maxOldOccupancy = (65536 - modifiedIntensity) >> 10;

	// If the square has more colour in it than it's allowed to retain, then plan to reduce it
	if (*occupancyMask > maxOldOccupancy) {
		colourRemainingAmount = (maxOldOccupancy << 16) / *occupancyMask; // out of 65536
	}

	// Add the new colour, reducing the old if that's what we're doing
	int32_t newOccupancyMaskValue =
	    rshift_round(*occupancyMask * colourRemainingAmount, 16) + rshift_round(modifiedIntensity, 10);
	*occupancyMask = std::min<int32_t>(64, newOccupancyMaskValue);

	return RGB::blend2(square, squareColour, colourRemainingAmount, modifiedIntensity);
}

[[gnu::always_inline]] inline int32_t increaseMagnitude(int32_t number, int32_t magnitude) {
	if (magnitude >= 0) {
		return number << magnitude;
	}
	return number >> (-magnitude);
}

[[gnu::always_inline]] inline int32_t increaseMagnitudeAndSaturate(int32_t number, int32_t magnitude) {
	if (magnitude > 0) {
		return lshiftAndSaturateUnknown(number, magnitude);
	}
	return number >> (-magnitude);
}

int32_t howMuchMoreMagnitude(uint32_t to, uint32_t from);
/// Fits noteCodeToString() output for any int32_t note code (e.g. "A#-178956973"). Transposition isn't clamped, so
/// note codes can reach octaves needing more than one digit.
constexpr size_t kNoteCodeStringBufferSize = 13;
/// Pass useSharpsForNoteNames() (model/song/note_spelling.h) for useSharps to follow the song key. Nothing is
/// defaulted, so that no caller gets a spelling it didn't choose.
void noteCodeToString(int32_t noteCode, char* buffer, int32_t* getLengthWithoutDot, bool appendOctaveNo,
                      bool useSharps);
void concatenateLines(const char* lines[], size_t numLines, char* resultString);
double ConvertFromIeeeExtended(unsigned char* bytes /* LCN */);
int32_t divide_round_negative(int32_t dividend, int32_t divisor);

[[gnu::always_inline]] inline uint32_t swapEndianness32(uint32_t input) {
#if defined(__arm__)
	int32_t out;
	asm("rev %0, %1" : "=r"(out) : "r"(input));
	return out;
#else
	return __builtin_bswap32(input);
#endif
}

[[gnu::always_inline]] inline uint32_t swapEndianness2x16(uint32_t input) {
#if defined(__arm__)
	int32_t out;
	asm("rev16 %0, %1" : "=r"(out) : "r"(input));
	return out;
#else
	return ((input & 0xFF00FF00U) >> 8) | ((input & 0x00FF00FFU) << 8);
#endif
}

[[gnu::always_inline]] inline int32_t getMagnitudeOld(uint32_t input) {
	return 32 - clz(input);
}

[[gnu::always_inline]] inline int32_t getMagnitude(uint32_t input) {
	return 31 - clz(input);
}

[[gnu::always_inline]] inline bool isPowerOfTwo(uint32_t input) {
	return (input == 1 << getMagnitude(input));
}

int32_t getWhichKernel(int32_t phaseIncrement);

int32_t memcasecmp(char const* first, char const* second, int32_t size);
int32_t getHowManyCharsAreTheSame(char const* a, char const* b);
void dimColour(uint8_t colour[3]);
bool charCaseEqual(char firstChar, char secondChar);
bool shouldAbortLoading();
int32_t getNoteMagnitudeFfromNoteLength(uint32_t noteLength, int32_t tickMagnitude);
/// buffer must have at least 5 characters on 7seg, or 30 for OLED
void getNoteLengthNameFromMagnitude(StringBuf& buf, int32_t magnitude, char const* durrationSuffix = "-notes",
                                    bool clarifyPerColumn = false);
bool doesFilenameFitPrefixFormat(char const* fileName, char const* filePrefix, int32_t prefixLength);
Error fresultToDelugeErrorCode(FRESULT result);
namespace FatFS {
enum class Error;
}
Error fatfsErrorToDelugeError(FatFS::Error result);

[[gnu::always_inline]] inline void writeInt16(char** address, uint16_t number) {
	*(uint16_t*)*address = number;
	*address += 2;
}

[[gnu::always_inline]] inline void writeInt32(char** address, uint32_t number) {
	*(uint32_t*)*address = number;
	*address += 4;
}

extern char miscStringBuffer[];

constexpr size_t kShortStringBufferSize = 64;
extern char shortStringBuffer[];

struct StereoFloatSample {
	float l;
	float r;
};

float sigmoidLikeCurve(const float x, const float xMax, const float softening);
