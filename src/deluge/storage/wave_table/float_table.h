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
/// @brief A float wavetable's table, built from a source's cycles or adopted from the card cache: the storage-free core
/// of FloatWaveTable, which the audio file manager owns.

#include "base/error.h"
#include "dsp/float/wavetable/table.h"
#include "dsp/float/wavetable/table_builder.h"
#include "storage/wave_table/float_table_cache.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace deluge::storage {

/// @brief A source's cycles, one at a time: Q31 values >> kCycleHeadroomBits, as WaveTableCycleReader yields them.
class CycleSource {
public:
	CycleSource() = default;
	virtual ~CycleSource() = default;
	CycleSource(const CycleSource&) = delete;
	CycleSource& operator=(const CycleSource&) = delete;
	CycleSource(CycleSource&&) = delete;
	CycleSource& operator=(CycleSource&&) = delete;
	/// @brief Prepares the first read.
	[[nodiscard]] virtual Error open() = 0;
	/// @brief The next cycle, @p cycle.size() samples.
	[[nodiscard]] virtual Error read_cycle(std::span<int32_t> cycle) = 0;
};

/// @brief The source a file of @p length_samples samples (one channel's) with cycles of @p cycle_size makes, counted
/// as the q31 wavetable counts it: the cycle clamped to the file; whole cycles of a power-of-two cycle, else the
/// file's one cycle.
/// @return The source, or FILE_NOT_LOADABLE_AS_WAVETABLE when the builder refuses it (check()): the browser's cue to
/// load the file as a sample instead.
[[nodiscard]] std::expected<dsp::fp::wavetable::Source, Error> wavetable_source(int32_t cycle_size,
                                                                                uint32_t length_samples);

/// @brief Where a table's blocks come from: alloc_external and dealloc in the firmware, a counting fake in specs.
struct TableMemory {
	void* (*alloc)(std::size_t bytes, std::size_t align); ///< A block, or null.
	void (*release)(void* block);                         ///< Frees a block alloc gave (null is ignored).
};

/// @brief One table of one kind. Nothing is visible (view().samples is null) until a build or an adoption completes;
/// a refusal keeps no table and holds no block.
class FloatTable {
public:
	/// @brief How the table came to be.
	enum class LoadNote : uint8_t {
		NONE,                    ///< No table.
		FROM_CACHE,              ///< Adopted from the card cache.
		BUILT,                   ///< Built from the source (and cached, when the caller stored it).
		BUILT_CACHE_NOT_WRITTEN, ///< Built; the card refused the cache write.
	};

	FloatTable(dsp::fp::wavetable::Kind kind, TableMemory memory);
	~FloatTable();
	FloatTable(const FloatTable&) = delete;
	FloatTable& operator=(const FloatTable&) = delete;
	FloatTable(FloatTable&&) = delete;
	FloatTable& operator=(FloatTable&&) = delete;

	/// @brief Builds the table from @p cycles, @p source's cycles in order. The scratch and transforms are allocated
	/// for the build and freed before it returns. One build runs at a time (the loader's, off the audio tier): the
	/// transforms are served through one slot (BuildTransforms::Scope), and a build started while it is held is
	/// refused with BUG.
	/// @return NONE; FILE_NOT_LOADABLE_AS_WAVETABLE when check(@p source) refuses; INSUFFICIENT_RAM when a block cannot
	/// be had; or
	/// @p cycles' own error; BUG when another build is running.
	[[nodiscard]] Error build(CycleSource& cycles, dsp::fp::wavetable::Source source);

	/// @brief A writable block for @p header's samples, not yet visible: commit() makes it the table, discard() frees
	/// it. Replaces any table held.
	[[nodiscard]] std::expected<std::span<int16_t>, Error> allocate_for(const CacheHeader& header);
	/// @brief Makes the block allocate_for() gave the table, with @p header's frames and gains: FROM_CACHE.
	void commit(const CacheHeader& header);
	/// @brief Frees the block allocate_for() gave, keeping no table.
	void discard();
	/// @brief allocate_for(), a copy of @p samples, commit().
	[[nodiscard]] Error adopt(const CacheHeader& header, std::span<const int16_t> samples);

	/// @brief The table's view (samples null when there is none).
	[[nodiscard]] const dsp::fp::wavetable::View& view() const { return view_; }
	/// @brief The table's samples (empty when there is none).
	[[nodiscard]] std::span<const int16_t> samples() const;
	/// @brief The record header for this table under @p key.
	[[nodiscard]] CacheHeader header(const CacheKey& key) const;
	[[nodiscard]] dsp::fp::wavetable::Kind kind() const { return kind_; }
	[[nodiscard]] LoadNote note() const { return note_; }
	void set_note(LoadNote note) { note_ = note; }

private:
	void release_table();

	dsp::fp::wavetable::Kind kind_;
	TableMemory memory_;
	dsp::fp::wavetable::View view_{};
	int16_t* block_ = nullptr; ///< The table's block (or allocate_for's, before commit).
	std::size_t block_samples_ = 0;
	LoadNote note_ = LoadNote::NONE;
};

} // namespace deluge::storage
