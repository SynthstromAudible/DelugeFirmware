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

#include "storage/wave_table/float_table.h"

#include "base/error.h"
#include "dsp/core/sample.h"
#include "dsp/fixed/wavetable/band_builder.h" // kCycleHeadroomBits
#include "dsp/float/fft/complex.h"
#include "dsp/float/fft/twiddles.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/build_transforms.h"
#include "dsp/float/wavetable/table.h"
#include "dsp/float/wavetable/table_builder.h"
#include "storage/wave_table/float_table_cache.h"

#include <algorithm>
#include <array>
#include <bit>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>

namespace deluge::storage {

namespace {

namespace wt = dsp::fp::wavetable;
namespace fft = dsp::fp::fft;

[[nodiscard]] constexpr std::size_t aligned16(std::size_t bytes) {
	return (bytes + 15) & ~std::size_t{15};
}

/// One block's carving: each part at a 16-byte boundary.
class Carver {
public:
	explicit Carver(std::byte* base) : base_{base} {}
	template <class T>
	std::span<T> take(std::size_t count) {
		auto* p = reinterpret_cast<T*>(base_ + at_); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): carving
		at_ += aligned16(count * sizeof(T));
		return {p, count};
	}
	[[nodiscard]] static std::size_t bytes_for(const wt::ScratchSizes& s, int32_t cycle_size, std::size_t transforms) {
		return aligned16(s.spectra_in * 4) + aligned16(s.spectra_out * 4) + aligned16(s.weights * 4)
		       + aligned16(s.block * 4) + aligned16(s.cycle * 4) + aligned16(s.bins * sizeof(fft::Complex))
		       + aligned16(static_cast<std::size_t>(cycle_size) * 4) + aligned16(transforms);
	}

private:
	std::byte* base_;
	std::size_t at_ = 0;
};

/// A block from @p memory, released when this goes out of scope.
class Block {
public:
	Block(const TableMemory& memory, std::size_t bytes) : memory_{memory}, p_{memory.alloc(bytes, 16)} {}
	~Block() { memory_.release(p_); }
	Block(const Block&) = delete;
	Block& operator=(const Block&) = delete;
	Block(Block&&) = delete;
	Block& operator=(Block&&) = delete;
	[[nodiscard]] std::byte* get() const { return static_cast<std::byte*>(p_); }

private:
	const TableMemory& memory_;
	void* p_;
};

} // namespace

std::expected<wt::Source, Error> wavetable_source(int32_t cycle_size, uint32_t length_samples) {
	cycle_size = std::min(cycle_size, static_cast<int32_t>(std::min<uint32_t>(length_samples, INT32_MAX)));
	if (cycle_size <= 0) {
		return std::unexpected(Error::FILE_NOT_LOADABLE_AS_WAVETABLE);
	}
	const auto cycle = static_cast<uint32_t>(cycle_size);
	const uint32_t cycles = std::has_single_bit(cycle) || length_samples >= 2 * cycle ? length_samples / cycle : 1;
	const wt::Source source{.cycle_size = cycle_size, .cycles = cycles};
	if (wt::check(source) != wt::BuildError::NONE) {
		return std::unexpected(Error::FILE_NOT_LOADABLE_AS_WAVETABLE);
	}
	return source;
}

FloatTable::FloatTable(wt::Kind kind, TableMemory memory) : kind_{kind}, memory_{memory} {
}

FloatTable::~FloatTable() {
	release_table();
}

void FloatTable::release_table() {
	memory_.release(block_);
	block_ = nullptr;
	block_samples_ = 0;
	view_ = {};
	note_ = LoadNote::NONE;
}

std::span<const int16_t> FloatTable::samples() const {
	return view_.samples != nullptr ? std::span<const int16_t>{block_, block_samples_} : std::span<const int16_t>{};
}

CacheHeader FloatTable::header(const CacheKey& key) const {
	return {
	    .key = key, .frames = view_.frames, .gains = view_.gain, .sample_count = static_cast<uint32_t>(block_samples_)};
}

Error FloatTable::build(CycleSource& cycles, wt::Source source) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	release_table();
	if (wt::BuildTransforms::Scope::active()) {
		return Error::BUG; // one build at a time: the transforms' slot is the running build's
	}
	if (wt::check(source) != wt::BuildError::NONE) {
		return Error::FILE_NOT_LOADABLE_AS_WAVETABLE;
	}
	const uint32_t frames = wt::frames_for(kind_, source.cycles);
	const std::size_t count = wt::table_samples(frames);
	auto* table = static_cast<int16_t*>(memory_.alloc(2 * count, 16));
	if (table == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	const auto drop = [&](Error e) {
		memory_.release(table);
		return e;
	};
	const wt::ScratchSizes sizes = wt::scratch_sizes(source, kind_);
	const std::size_t transform_bytes = wt::BuildTransforms::storage_bytes(source, kind_);
	const Block scratch{memory_, Carver::bytes_for(sizes, source.cycle_size, transform_bytes)};
	if (scratch.get() == nullptr) {
		return drop(Error::INSUFFICIENT_RAM);
	}
	Carver carve{scratch.get()};
	const wt::Scratch parts{.spectra_in = carve.take<dsp::f32>(sizes.spectra_in),
	                        .spectra_out = carve.take<dsp::f32>(sizes.spectra_out),
	                        .weights = carve.take<dsp::f32>(sizes.weights),
	                        .block = carve.take<dsp::f32>(sizes.block),
	                        .cycle = carve.take<dsp::f32>(sizes.cycle),
	                        .bins = carve.take<fft::Complex>(sizes.bins)};
	const std::span<int32_t> raw = carve.take<int32_t>(static_cast<std::size_t>(source.cycle_size));
	wt::BuildTransforms arena{carve.take<std::byte>(transform_bytes)};
	const wt::BuildTransforms::Scope scope{arena};
	wt::TableBuilder builder{source, kind_, parts, wt::BuildTransforms::Scope::function()};
	if (const Error e = cycles.open(); e != Error::NONE) {
		return drop(e);
	}
	constexpr dsp::f32 kScale = 1.f / static_cast<dsp::f32>(1U << (31 - dsp::fixed::kCycleHeadroomBits));
	for (uint32_t j = 0; j < source.cycles; ++j) {
		if (const Error e = cycles.read_cycle(raw); e != Error::NONE) {
			return drop(e);
		}
		const std::span<dsp::f32> in = builder.cycle_input();
		for (std::size_t n = 0; n < in.size(); ++n) {
			in[n] = static_cast<dsp::f32>(raw[n]) * kScale;
		}
		if (builder.add_cycle() != wt::BuildError::NONE) {
			return drop(Error::BUG); // the arena serves every transform the build asks for
		}
	}
	std::array<dsp::f32, dsp::fp::kSawBands> gains{};
	if (builder.finish({table, count}, gains) != wt::BuildError::NONE) {
		return drop(Error::BUG);
	}
	block_ = table;
	block_samples_ = count;
	view_ = {.samples = table, .frames = frames, .gain = gains};
	note_ = LoadNote::BUILT;
	return Error::NONE;
}

std::expected<std::span<int16_t>, Error> FloatTable::allocate_for(const CacheHeader& header) {
	release_table();
	auto* table = static_cast<int16_t*>(memory_.alloc(2 * std::size_t{header.sample_count}, 16));
	if (table == nullptr) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}
	block_ = table;
	block_samples_ = header.sample_count;
	return std::span<int16_t>{table, block_samples_};
}

void FloatTable::commit(const CacheHeader& header) {
	view_ = {.samples = block_, .frames = header.frames, .gain = header.gains};
	note_ = LoadNote::FROM_CACHE;
}

void FloatTable::discard() {
	release_table();
}

Error FloatTable::adopt(const CacheHeader& header, std::span<const int16_t> samples) {
	const auto block = allocate_for(header);
	if (!block) {
		return block.error();
	}
	std::copy_n(samples.begin(), std::min(samples.size(), block->size()), block->begin());
	commit(header);
	return Error::NONE;
}

} // namespace deluge::storage
