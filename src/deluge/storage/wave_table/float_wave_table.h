/*
 * Copyright © 2026 Synthstrom Audible Limited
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

/// @file
/// @brief A float wavetable as an audio file: the file manager finds, keys (by file and kind), leases and evicts it;
/// its table comes from the card cache or a build of the WAV.

#include "base/error.h"
#include "definitions_cxx.hpp" // AudioFileType
#include "storage/audio/audio_file.h"
#include "storage/audio/audio_file_format.h"
#include "storage/wave_table/float_table.h"

import std.compat;
import deluge.dsp.fp.wavetable;

class FileByteSource;

namespace deluge::storage {

/// @brief The file type of a float wavetable of @p kind.
[[nodiscard]] constexpr AudioFileType float_file_type(dsp::fp::wavetable::Kind kind) {
	return kind == dsp::fp::wavetable::Kind::PLAIN ? AudioFileType::FLOAT_WAVETABLE : AudioFileType::FLOAT_WAVETABLE_2D;
}
/// @brief The kind a float wavetable file type holds, or nothing for another type.
[[nodiscard]] constexpr std::optional<dsp::fp::wavetable::Kind> float_kind_of(AudioFileType type) {
	if (type == AudioFileType::FLOAT_WAVETABLE) {
		return dsp::fp::wavetable::Kind::PLAIN;
	}
	if (type == AudioFileType::FLOAT_WAVETABLE_2D) {
		return dsp::fp::wavetable::Kind::ROTATING;
	}
	return std::nullopt;
}

/// @brief A float wavetable of one kind, loaded from a WAV the q31 wavetable loader accepts. A holder keeps its view
/// valid by holding a reason (addReason), as for every audio file.
class FloatWaveTable final : public AudioFile {
public:
	/// @brief How long each part of the last load took, in microseconds (0 for a part that did not run).
	struct LoadTimes {
		uint64_t hash_us = 0;  ///< Reading and hashing the source's audio data.
		uint64_t read_us = 0;  ///< Reading the cached record.
		uint64_t build_us = 0; ///< Building the table from the source.
		uint64_t store_us = 0; ///< Writing the record.
	};

	explicit FloatWaveTable(dsp::fp::wavetable::Kind kind);
	/// @brief Forgets the table's drawing frames.
	~FloatWaveTable() override;

	/// @brief Loads the table: hashes the source's audio data, adopts the card's record when it is this source's,
	/// else builds from the source (read again from its start) and stores the record. A failed store is noted
	/// (BUILT_CACHE_NOT_WRITTEN), not an error.
	/// @param source The file, positioned past its header; its deserializer file is rewound for the build.
	/// @return NONE, or the build's refusal (FILE_UNSUPPORTED, INSUFFICIENT_RAM) or the read's error.
	[[nodiscard]] Error setupFromFile(FileByteSource& source, int32_t cycleSize, uint32_t audioDataStartPosBytes,
	                                  uint32_t audioDataLengthBytes, int32_t byteDepth, RawDataFormat rawDataFormat);

	[[nodiscard]] const dsp::fp::wavetable::View& view() const { return table_.view(); }
	[[nodiscard]] dsp::fp::wavetable::Kind kind() const { return table_.kind(); }
	[[nodiscard]] FloatTable::LoadNote load_note() const { return table_.note(); }
	[[nodiscard]] const LoadTimes& load_times() const { return times_; }
	[[nodiscard]] size_t allocatedSize() const override { return sizeof(FloatWaveTable); }

private:
	/// @brief [interaction] Hands the loaded table's drawing frames to its frame cache
	/// (instruments/classic/audio/engines/drawing).
	void cache_drawing_frames();

	FloatTable table_;
	LoadTimes times_{};
};

} // namespace deluge::storage
