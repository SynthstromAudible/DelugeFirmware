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
/// @brief The card cache of built float wavetables: its record (a fixed header, then the table's samples) and where a
/// source's record lives.

#include "dsp/core/sample.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/table.h"
#include "storage/audio/audio_file_format.h" // RawDataFormat

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>

namespace deluge::storage {

/// @brief FNV-1a 64 over a stream of bytes: the source's audio data, fed in any pieces.
struct SourceHash {
	uint64_t value = 0xcbf29ce484222325ULL; ///< The hash so far (the offset basis before any byte).
	/// @brief Folds @p bytes in.
	void update(std::span<const std::byte> bytes);
};

/// @brief What a cached table was built from: a record whose key differs is another source's, or another build's.
struct CacheKey {
	uint64_t source_hash;          ///< SourceHash of the source's audio data bytes.
	uint32_t source_bytes;         ///< Their count.
	int32_t cycle_size;            ///< Samples per source cycle.
	uint32_t source_cycles;        ///< Source cycles.
	uint8_t byte_depth;            ///< Bytes per source sample.
	RawDataFormat format;          ///< The source samples' encoding.
	dsp::fp::wavetable::Kind kind; ///< The table's kind.
	bool operator==(const CacheKey&) const = default;
};

/// @brief A record's header: its key, the table's shape and gains.
struct CacheHeader {
	CacheKey key;                                   ///< What it was built from.
	uint32_t frames;                                ///< The table's frames.
	std::array<dsp::f32, dsp::fp::kSawBands> gains; ///< Each band's gain.
	uint32_t sample_count;                          ///< The int16 samples after the header.
};

/// @brief The header's size on the card; the samples follow it.
inline constexpr std::size_t kCacheHeaderBytes = 96;

/// @brief Why a record is not adopted; every one means "build the table again".
enum class CacheMiss : uint8_t {
	NO_FILE,       ///< No record for this source and kind.
	BAD_MAGIC,     ///< Not a record.
	OTHER_VERSION, ///< Another record format or build revision.
	OTHER_SOURCE,  ///< Another source (its key differs).
	BAD_SHAPE,     ///< Frames or samples that are not the kind's for its source, or a file longer than its samples.
	BAD_GAIN,      ///< A gain not finite or outside [0, 2].
	SHORT,         ///< A file shorter than its header and samples (a torn write).
	NO_MEMORY,     ///< No block for the samples (the build that follows may still find one).
};

/// @brief Writes @p header little-endian: magic "DWTC", u16 format version, u16 build revision, u8 kind, u8 byte depth,
/// u8 raw format, u8 0, u32 frames, i32 cycle size, u32 source cycles, u32 source bytes, u64 source hash, 11 f32 gains,
/// u32 sample count, zeros to kCacheHeaderBytes.
void encode_header(const CacheHeader& header, std::span<std::byte, kCacheHeaderBytes> out);

/// @brief Reads a header for @p want from @p bytes, the first kCacheHeaderBytes of a record @p file_bytes long, and
/// checks it: magic, version and revision, key, shape (frames == frames_for(kind, source_cycles), 1 … kMaxFrames;
/// sample_count == table_samples(frames)), the file's length (exactly the header and the samples), and the gains.
[[nodiscard]] std::expected<CacheHeader, CacheMiss> decode_header(std::span<const std::byte, kCacheHeaderBytes> bytes,
                                                                  const CacheKey& want, uint32_t file_bytes);

/// @brief The folder every record lives in, card-relative.
inline constexpr std::string_view kCacheDir = "DELUGE/WTCACHE";

/// @brief Where @p source_path's record of @p kind lives: kCacheDir/<8 upper-case hex>.WTP (plain) or .WTR
/// (rotating), the hex FNV-1a 64 of the path folded to 32 bits, an 8.3 name as the peak sidecars use.
[[nodiscard]] std::string cache_path(std::string_view source_path, dsp::fp::wavetable::Kind kind);

} // namespace deluge::storage
