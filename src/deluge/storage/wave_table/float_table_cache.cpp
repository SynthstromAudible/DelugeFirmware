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

#include "storage/wave_table/float_table_cache.h"

#include "dsp/core/sample.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/table.h"
#include "dsp/float/wavetable/table_builder.h"
#include "storage/audio/audio_file_format.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <string>
#include <string_view>

namespace deluge::storage {

namespace {

namespace wt = dsp::fp::wavetable;

constexpr std::array<char, 4> kMagic{'D', 'W', 'T', 'C'};
constexpr uint16_t kFormatVersion = 1;

template <class T>
void put(std::span<std::byte, kCacheHeaderBytes> out, std::size_t at, T value) {
	static_assert(std::endian::native == std::endian::little);
	std::memcpy(out.data() + at, &value, sizeof(T));
}

template <class T>
[[nodiscard]] T get(std::span<const std::byte, kCacheHeaderBytes> in, std::size_t at) {
	T value;
	std::memcpy(&value, in.data() + at, sizeof(T));
	return value;
}

// The header's offsets.
constexpr std::size_t kVersionAt = 4;
constexpr std::size_t kRevisionAt = 6;
constexpr std::size_t kKindAt = 8;
constexpr std::size_t kDepthAt = 9;
constexpr std::size_t kFormatAt = 10;
constexpr std::size_t kFramesAt = 12;
constexpr std::size_t kCycleAt = 16;
constexpr std::size_t kCyclesAt = 20;
constexpr std::size_t kBytesAt = 24;
constexpr std::size_t kHashAt = 28;
constexpr std::size_t kGainsAt = 36;
constexpr std::size_t kCountAt = kGainsAt + (4 * dsp::fp::kSawBands);
static_assert(kCountAt + 4 <= kCacheHeaderBytes);

} // namespace

void SourceHash::update(std::span<const std::byte> bytes) {
	for (const std::byte b : bytes) {
		value = (value ^ static_cast<uint8_t>(b)) * 0x100000001b3ULL;
	}
}

void encode_header(const CacheHeader& header, std::span<std::byte, kCacheHeaderBytes> out) {
	std::ranges::fill(out, std::byte{0});
	std::memcpy(out.data(), kMagic.data(), kMagic.size());
	put<uint16_t>(out, kVersionAt, kFormatVersion);
	put<uint16_t>(out, kRevisionAt, wt::kBuildRevision);
	put<uint8_t>(out, kKindAt, static_cast<uint8_t>(header.key.kind));
	put<uint8_t>(out, kDepthAt, header.key.byte_depth);
	put<uint8_t>(out, kFormatAt, static_cast<uint8_t>(header.key.format));
	put<uint32_t>(out, kFramesAt, header.frames);
	put<int32_t>(out, kCycleAt, header.key.cycle_size);
	put<uint32_t>(out, kCyclesAt, header.key.source_cycles);
	put<uint32_t>(out, kBytesAt, header.key.source_bytes);
	put<uint64_t>(out, kHashAt, header.key.source_hash);
	for (std::size_t b = 0; b < header.gains.size(); ++b) {
		put<dsp::f32>(out, kGainsAt + (4 * b), header.gains[b]);
	}
	put<uint32_t>(out, kCountAt, header.sample_count);
}

std::expected<CacheHeader, CacheMiss> decode_header(std::span<const std::byte, kCacheHeaderBytes> bytes,
                                                    const CacheKey& want, uint32_t file_bytes) {
	if (std::memcmp(bytes.data(), kMagic.data(), kMagic.size()) != 0) {
		return std::unexpected(CacheMiss::BAD_MAGIC);
	}
	if (get<uint16_t>(bytes, kVersionAt) != kFormatVersion || get<uint16_t>(bytes, kRevisionAt) != wt::kBuildRevision) {
		return std::unexpected(CacheMiss::OTHER_VERSION);
	}
	CacheHeader h{};
	h.key = {.source_hash = get<uint64_t>(bytes, kHashAt),
	         .source_bytes = get<uint32_t>(bytes, kBytesAt),
	         .cycle_size = get<int32_t>(bytes, kCycleAt),
	         .source_cycles = get<uint32_t>(bytes, kCyclesAt),
	         .byte_depth = get<uint8_t>(bytes, kDepthAt),
	         .format = static_cast<RawDataFormat>(get<uint8_t>(bytes, kFormatAt)),
	         .kind = static_cast<wt::Kind>(get<uint8_t>(bytes, kKindAt))};
	if (!(h.key == want)) {
		return std::unexpected(CacheMiss::OTHER_SOURCE);
	}
	h.frames = get<uint32_t>(bytes, kFramesAt);
	h.sample_count = get<uint32_t>(bytes, kCountAt);
	if (h.frames == 0 || h.frames > wt::kMaxFrames || h.frames != wt::frames_for(want.kind, want.source_cycles)
	    || h.sample_count != wt::table_samples(h.frames)) {
		return std::unexpected(CacheMiss::BAD_SHAPE);
	}
	const uint64_t whole = kCacheHeaderBytes + (2 * uint64_t{h.sample_count});
	if (file_bytes < whole) {
		return std::unexpected(CacheMiss::SHORT);
	}
	if (file_bytes > whole) {
		return std::unexpected(CacheMiss::BAD_SHAPE);
	}
	for (std::size_t b = 0; b < h.gains.size(); ++b) {
		const dsp::f32 g = get<dsp::f32>(bytes, kGainsAt + (4 * b));
		if (!std::isfinite(g) || g < 0.f || g > 2.f) {
			return std::unexpected(CacheMiss::BAD_GAIN);
		}
		h.gains[b] = g;
	}
	return h;
}

std::string cache_path(std::string_view source_path, dsp::fp::wavetable::Kind kind) {
	SourceHash h;
	h.update(std::as_bytes(std::span{source_path.data(), source_path.size()}));
	const auto folded = static_cast<uint32_t>(h.value ^ (h.value >> 32));
	constexpr std::string_view kHex = "0123456789ABCDEF";
	std::string path{kCacheDir};
	path += '/';
	for (int32_t shift = 28; shift >= 0; shift -= 4) {
		path += kHex[(folded >> shift) & 15U];
	}
	path += kind == wt::Kind::PLAIN ? ".WTP" : ".WTR";
	return path;
}

} // namespace deluge::storage
