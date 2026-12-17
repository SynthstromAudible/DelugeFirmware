/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include "storage/audio/audio_file_vector.h"
#include "definitions_cxx.hpp"
#include "storage/audio/audio_file.h"
#include "util/exceptions.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <strings.h>

int32_t AudioFileVector::search(char const* searchString, bool* foundExact) const {
	auto it = std::ranges::lower_bound(
	    *this, searchString, [](char const* a, char const* b) { return strcasecmp(a, b) < 0; },
	    [](AudioFile const* file) { return file->filePath.c_str(); });
	if (foundExact != nullptr) {
		*foundExact = (it != end() && strcasecmp((*it)->filePath.c_str(), searchString) == 0);
	}
	return static_cast<int32_t>(it - begin());
}

int32_t AudioFileVector::searchForType(char const* filePath, AudioFileType type) const {
	for (auto i = static_cast<std::size_t>(search(filePath)); i < size(); ++i) {
		AudioFile* file = (*this)[i];
		if (strcasecmp(file->filePath.c_str(), filePath) != 0) {
			break;
		}
		if (file->type == type) {
			return static_cast<int32_t>(i);
		}
	}
	return -1;
}

int32_t AudioFileVector::searchForExactObject(AudioFile* audioFile) const {
	// Every file of one path (one per type) sits in one run from search()'s index: look through all of it.
	const char* path = audioFile->filePath.c_str();
	for (auto i = static_cast<std::size_t>(search(path)); i < size(); ++i) {
		AudioFile* file = (*this)[i];
		if (file == audioFile) {
			return static_cast<int32_t>(i);
		}
		if (strcasecmp(file->filePath.c_str(), path) != 0) {
			break;
		}
	}
	return -1;
}

std::expected<void, Error> AudioFileVector::insertElement(AudioFile* audioFile) {
	int32_t i = search(audioFile->filePath.c_str());
	try {
		insert(begin() + i, audioFile);
	} catch (deluge::exception&) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}
	return {};
}
