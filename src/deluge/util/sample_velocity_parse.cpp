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

#include "util/sample_velocity_parse.h"
#include <cstring>
#include <initializer_list>

namespace {
char toLowerAscii(char c) {
	return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

bool isAsciiAlpha(char c) {
	char lower = toLowerAscii(c);
	return lower >= 'a' && lower <= 'z';
}

bool isAsciiDigit(char c) {
	return c >= '0' && c <= '9';
}

bool isSeparator(char c) {
	return c == '_' || c == '-' || c == ' ';
}

bool isAsciiLower(char c) {
	return c >= 'a' && c <= 'z';
}

bool isAsciiUpper(char c) {
	return c >= 'A' && c <= 'Z';
}

/// Whether a tag at `p` starts a word of its own, rather than sitting inside one - the "vel" in "Level 3"
/// or "Novel2" is no velocity tag. It does at the start of the name, after anything that isn't a letter,
/// and at a lower-to-upper case change ("SnareVel100").
bool startsAWord(char const* filename, char const* p) {
	if (p == filename || !isAsciiAlpha(p[-1])) {
		return true;
	}
	return isAsciiLower(p[-1]) && isAsciiUpper(p[0]);
}

/// A tag in a sample's file name, such as "vel100" or "rr2".
struct FilenameTag {
	char const* start; // the tag's first letter
	char const* end;   // just past its last digit
	int32_t value;
};

/// Finds the first tag at or after `from`: `marker` (matched case-insensitively) starting a word, more letters
/// if `moreLettersAllowed` ("velocity"), any '_', '-' or ' ' separators, then a number of 1-3 digits.
bool findTag(char const* filename, char const* from, char const* marker, bool moreLettersAllowed, FilenameTag* tag) {
	int32_t markerLength = (int32_t)strlen(marker);
	for (char const* p = from; *p != '\0'; p++) {
		int32_t matched = 0;
		while (matched < markerLength && toLowerAscii(p[matched]) == marker[matched]) {
			matched++;
		}
		if (matched < markerLength || !startsAWord(filename, p)) {
			continue;
		}

		char const* q = p + markerLength;
		if (moreLettersAllowed) {
			while (isAsciiAlpha(*q)) {
				q++;
			}
		}
		while (isSeparator(*q)) {
			q++;
		}

		if (!isAsciiDigit(*q)) {
			continue;
		}

		int32_t value = 0;
		int32_t numDigits = 0;
		while (isAsciiDigit(*q) && numDigits < 3) {
			value = value * 10 + (*q - '0');
			q++;
			numDigits++;
		}
		// A 4th consecutive digit means this is a longer number than a plausible tag value
		// (e.g. part of a date or catalogue number) - reject it rather than truncate.
		if (isAsciiDigit(*q)) {
			continue;
		}

		*tag = {p, q, value};
		return true;
	}
	return false;
}

/// A velocity tag: "vel" or "velocity" and a value in Deluge's 1-127 velocity range.
bool findVelocityTag(char const* filename, char const* from, FilenameTag* tag) {
	while (findTag(filename, from, "vel", true, tag)) {
		if (tag->value >= 1 && tag->value <= 127) {
			return true;
		}
		from = tag->start + 1;
	}
	return false;
}

/// A round-robin take tag: "rr", or "var", "vari" or "variation", and a take number. The first one there is.
bool findRoundRobinTag(char const* filename, char const* from, FilenameTag* tag) {
	bool found = false;
	for (char const* marker : {"rr", "var", "vari", "variation"}) {
		FilenameTag candidate;
		if (findTag(filename, from, marker, false, &candidate) && (!found || candidate.start < tag->start)) {
			*tag = candidate;
			found = true;
		}
	}
	return found;
}

bool equalIgnoringCase(char const* a, char const* b) {
	while (*a != '\0' && toLowerAscii(*a) == toLowerAscii(*b)) {
		a++;
		b++;
	}
	return toLowerAscii(*a) == toLowerAscii(*b);
}
} // namespace

bool tryParseVelocityFromFilename(char const* filename, uint8_t* outVelocity) {
	bool found = false;
	FilenameTag tag;
	// A later velocity tag in the same filename wins.
	for (char const* from = filename; findVelocityTag(filename, from, &tag); from = tag.start + 1) {
		found = true;
		*outVelocity = (uint8_t)tag.value;
	}
	return found;
}

int32_t getSampleTakeName(char const* filename, char* out, int32_t outSize) {
	char const* dot = strrchr(filename, '.');
	char const* nameEnd = (dot != nullptr) ? dot : filename + strlen(filename);
	int32_t length = 0;

	char const* p = filename;
	while (p < nameEnd) {
		// the next tag, whichever kind comes first
		FilenameTag velocityTag;
		FilenameTag roundRobinTag;
		bool haveVelocityTag = findVelocityTag(filename, p, &velocityTag) && velocityTag.end <= nameEnd;
		bool haveRoundRobinTag = findRoundRobinTag(filename, p, &roundRobinTag) && roundRobinTag.end <= nameEnd;
		char const* copyEnd = nameEnd;
		char const* tagEnd = nameEnd;
		if (haveVelocityTag && (!haveRoundRobinTag || velocityTag.start < roundRobinTag.start)) {
			copyEnd = velocityTag.start;
			tagEnd = velocityTag.end;
		}
		else if (haveRoundRobinTag) {
			copyEnd = roundRobinTag.start;
			tagEnd = roundRobinTag.end;
		}

		for (; p < copyEnd; p++) {
			if (length < outSize - 1) {
				out[length++] = *p;
			}
		}
		if (tagEnd == nameEnd && copyEnd == nameEnd) {
			break;
		}

		// Take the tag out along with the separator that joined it on: the one before it, or after it if it
		// started the name.
		while (length > 0 && isSeparator(out[length - 1])) {
			length--;
		}
		p = tagEnd;
		if (length == 0) {
			while (p < nameEnd && isSeparator(*p)) {
				p++;
			}
		}
	}

	out[length] = '\0';
	return length;
}

bool isTakeOfSample(char const* takeName, char const* filename) {
	char name[kMaxSampleTakeNameLength + 1];
	getSampleTakeName(filename, name, sizeof(name));
	return equalIgnoringCase(takeName, name);
}

uint32_t getSampleTakeKey(char const* filename) {
	char name[kMaxSampleTakeNameLength + 1];
	getSampleTakeName(filename, name, sizeof(name));
	// FNV-1a
	uint32_t key = 2166136261u;
	for (char const* c = name; *c != '\0'; c++) {
		key = (key ^ (uint8_t)toLowerAscii(*c)) * 16777619u;
	}
	return key;
}

bool areTakesOfSameSample(char const* filenameA, char const* filenameB) {
	char nameA[kMaxSampleTakeNameLength + 1];
	getSampleTakeName(filenameA, nameA, sizeof(nameA));
	return isTakeOfSample(nameA, filenameB);
}

int32_t computeVelocityLayerBoundaries(const uint8_t* velocities, int32_t count, uint8_t* outMin, uint8_t* outMax) {
	if (count <= 1) {
		return count;
	}

	// count is at most kMaxSampleTable + 1 (4) - a plain insertion sort is simplest and
	// plenty fast for an array this small.
	int32_t order[kMaxSampleTable + 1];
	for (int32_t i = 0; i < count; i++) {
		order[i] = i;
	}
	for (int32_t i = 1; i < count; i++) {
		int32_t key = order[i];
		int32_t j = i - 1;
		while (j >= 0 && velocities[order[j]] > velocities[key]) {
			order[j + 1] = order[j];
			j--;
		}
		order[j + 1] = key;
	}

	// Walk the sorted order a layer at a time: a run of equal values is one layer, and every slot in
	// it gets that layer's band.
	int32_t numLayers = 0;
	int32_t runStart = 0;
	while (runStart < count) {
		uint8_t layerVelocity = velocities[order[runStart]];
		int32_t runEnd = runStart;
		while (runEnd + 1 < count && velocities[order[runEnd + 1]] == layerVelocity) {
			runEnd++;
		}

		uint8_t layerMin = (runStart == 0) ? MultisampleRange::kDefaultVelocityMin
		                                   : (uint8_t)((velocities[order[runStart - 1]] + layerVelocity) / 2 + 1);
		uint8_t layerMax = (runEnd == count - 1) ? MultisampleRange::kDefaultVelocityMax
		                                         : (uint8_t)((layerVelocity + velocities[order[runEnd + 1]]) / 2);
		for (int32_t rank = runStart; rank <= runEnd; rank++) {
			outMin[order[rank]] = layerMin;
			outMax[order[rank]] = layerMax;
		}

		numLayers++;
		runStart = runEnd + 1;
	}
	return numLayers;
}
