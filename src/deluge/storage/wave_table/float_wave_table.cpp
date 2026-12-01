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

#include "storage/wave_table/float_wave_table.h"

#include "memory/heaps.h"
#include "runtime/app_loop.h" // runtime::nowUs
#include "storage/audio/file_byte_source.h"
#include "storage/cluster/cluster.h"
#include "storage/wave_table/float_table_cache_io.h"
#include "storage/wave_table/indexed_block_reader.h"
#include "storage/wave_table/wave_table_cycle_reader.h"

#include <algorithm>
#include <array>
#include <bit>
#include <memory>

namespace deluge::storage {

namespace {

namespace wt = dsp::fp::wavetable;

void* table_alloc(std::size_t bytes, std::size_t align) {
	return memory::alloc_external(bytes, align);
}
void table_release(void* block) {
	if (block != nullptr) {
		memory::dealloc(block);
	}
}

/// WaveTableCycleReader as a CycleSource.
class ReaderCycles final : public CycleSource {
public:
	explicit ReaderCycles(WaveTableCycleReader& reader) : reader_{reader} {}
	Error open() override { return reader_.open(); }
	Error read_cycle(std::span<int32_t> cycle) override { return reader_.read_cycle(cycle); }

private:
	WaveTableCycleReader& reader_;
};

/// Hashes the @p length bytes at @p start of @p source.
[[nodiscard]] std::expected<uint64_t, Error> hash_audio_data(FileByteSource& source, uint32_t start, uint32_t length) {
	source.seekForwardTo(start);
	SourceHash hash;
	std::array<std::byte, 1024> piece{};
	while (length > 0) {
		const std::span<std::byte> part = std::span{piece}.first(std::min<std::size_t>(length, piece.size()));
		if (const Error e = source.read(part); e != Error::NONE) {
			return std::unexpected(e);
		}
		hash.update(part);
		length -= static_cast<uint32_t>(part.size());
	}
	return hash.value;
}

} // namespace

FloatWaveTable::FloatWaveTable(wt::Kind kind)
    : AudioFile(float_file_type(kind)), table_{kind, {.alloc = table_alloc, .release = table_release}} {
}

Error FloatWaveTable::setupFromFile(FileByteSource& source, int32_t cycleSize, uint32_t audioDataStartPosBytes,
                                    uint32_t audioDataLengthBytes, int32_t byteDepth, RawDataFormat rawDataFormat) {
	times_ = {};
	const uint32_t frame_bytes = static_cast<uint32_t>(byteDepth) * numChannels;
	const std::expected<wt::Source, Error> built_from =
	    wavetable_source(cycleSize, frame_bytes != 0 ? audioDataLengthBytes / frame_bytes : 0);
	if (!built_from) {
		return built_from.error(); // before the hash: the browser falls back to a sample at once
	}
	cycleSize = built_from->cycle_size;
	const uint32_t cycles = built_from->cycles;

	runtime::Micros t = runtime::nowUs();
	const std::expected<uint64_t, Error> hash = hash_audio_data(source, audioDataStartPosBytes, audioDataLengthBytes);
	times_.hash_us = runtime::nowUs() - t;
	if (!hash) {
		return hash.error();
	}
	const CacheKey key{.source_hash = *hash,
	                   .source_bytes = audioDataLengthBytes,
	                   .cycle_size = cycleSize,
	                   .source_cycles = cycles,
	                   .byte_depth = static_cast<uint8_t>(byteDepth),
	                   .format = rawDataFormat,
	                   .kind = table_.kind()};

	t = runtime::nowUs();
	const bool cached = load_cached(filePath, key, table_).has_value();
	times_.read_us = runtime::nowUs() - t;
	if (cached) {
		return Error::NONE;
	}

	// The source again, through a file of its own and a reader that reads the cluster each index names: the header
	// parse's byte source reads only forward, and its deserializer reader reads blocks in sequence, so a source whose
	// audio starts a cluster or more in would be skipped to the wrong bytes.
	const std::string& path = loadedFromAlternatePath.empty() ? filePath : loadedFromAlternatePath;
	auto file = io::File::open(path, DELUGE_FILE_READ);
	if (!file) {
		return Error::FILE_UNREADABLE;
	}
	void* block = memory::alloc_external(Cluster::size, 16);
	if (block == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	struct Free {
		void* p;
		~Free() { memory::dealloc(p); }
	} const free_block{block};
	FileByteSource again{
	    std::make_unique<IndexedBlockReader>(*file, std::span{static_cast<std::byte*>(block), Cluster::size}),
	    source.size()};
	WaveTableCycleReader reader{again,
	                            {.cycle_size = cycleSize,
	                             .byte_depth = byteDepth,
	                             .num_channels = numChannels,
	                             .raw_data_format = rawDataFormat,
	                             .audio_data_start_bytes = audioDataStartPosBytes,
	                             .audio_data_length_bytes = audioDataLengthBytes}};
	ReaderCycles cycle_source{reader};
	t = runtime::nowUs();
	const Error built = table_.build(cycle_source, *built_from);
	times_.build_us = runtime::nowUs() - t;
	if (built != Error::NONE) {
		return built;
	}
	t = runtime::nowUs();
	if (store_cached(filePath, key, table_) != Error::NONE) {
		table_.set_note(FloatTable::LoadNote::BUILT_CACHE_NOT_WRITTEN);
	}
	times_.store_us = runtime::nowUs() - t;
	return Error::NONE;
}

} // namespace deluge::storage
