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
#include "plugin/resources/resource_provider.h"

#include "dsp/core/sample.h"
#include "dsp/float/fft/complex.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/build_transforms.h"
#include "dsp/float/wavetable/builtin/builtin.h"
#include "dsp/float/wavetable/table.h"
#include "dsp/float/wavetable/table_builder.h"
#include "plugin/instrument.h"
#include "plugin/resources/seams.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::plugin::resources {

namespace wt = dsp::fp::wavetable;

/// One table: its samples and the view published over them once built.
struct ResourceProvider::Entry {
	static constexpr std::size_t kAlign = 64;

	explicit Entry(Memory& memory) : memory{&memory} {}
	~Entry() {
		if (samples != nullptr) {
			memory->free(samples, kAlign);
		}
	}
	Entry(const Entry&) = delete;
	Entry& operator=(const Entry&) = delete;
	Entry(Entry&&) = delete;
	Entry& operator=(Entry&&) = delete;

	Memory* memory;
	Key key;
	uint32_t leases = 0;                ///< Main thread.
	std::atomic<bool> abandoned{false}; ///< Set when the last lease goes: a build not yet run skips.
	std::atomic<bool> failed{false};    ///< Set when its build published nothing: the next request builds afresh.
	bool builtin = false;               ///< A built-in: kept, once built, after its last lease.
	std::atomic<const wt::View*> published{nullptr}; ///< &table once built.
	wt::View table{};
	void* samples = nullptr; ///< The table's samples, from memory.
};

namespace {

/// Memory from the seam for one build, returned when it goes.
class Block {
public:
	Block(Memory& memory, std::size_t bytes) : memory_{memory} {
		if (bytes > 0) {
			p_ = memory_.allocate(bytes, kAlign);
		}
		ok_ = bytes == 0 || p_ != nullptr;
	}
	~Block() {
		if (p_ != nullptr) {
			memory_.free(p_, kAlign);
		}
	}
	Block(const Block&) = delete;
	Block& operator=(const Block&) = delete;
	Block(Block&&) = delete;
	Block& operator=(Block&&) = delete;

	[[nodiscard]] bool ok() const { return ok_; }
	template <class T>
	[[nodiscard]] std::span<T> as(std::size_t count) const {
		return p_ != nullptr ? std::span<T>{static_cast<T*>(p_), count} : std::span<T>{};
	}

private:
	static constexpr std::size_t kAlign = 64;
	Memory& memory_;
	void* p_ = nullptr;
	bool ok_ = false;
};

/// What a build reads: a built-in's recipe or a file's samples.
struct Input {
	std::optional<wt::BuiltinRequest> builtin;
	std::optional<FileSource::Samples> file;
	wt::Source source{};
};

[[nodiscard]] std::optional<Input> input_for(const std::string& path, FileSource& files) {
	Input in;
	in.builtin = wt::parse_builtin(path);
	if (in.builtin) {
		in.source = {.cycle_size = wt::kBuiltinCycle, .cycles = wt::builtin_cycles(in.builtin->which)};
		return in;
	}
	if (path.starts_with("builtin:")) {
		return std::nullopt; // an unknown built-in is no file
	}
	in.file = files.read(path);
	if (!in.file || in.file->cycle_size == 0) {
		return std::nullopt;
	}
	const auto cycles = static_cast<uint32_t>(in.file->samples.size() / in.file->cycle_size);
	in.source = {.cycle_size = static_cast<int32_t>(in.file->cycle_size), .cycles = cycles};
	if (cycles == 0 || wt::check(in.source) != wt::BuildError::NONE) {
		return std::nullopt;
	}
	return in;
}

[[nodiscard]] wt::BuildError build_file(const FileSource::Samples& file, wt::Source source, wt::Kind kind,
                                        std::span<int16_t> table, std::span<dsp::f32, dsp::fp::kSawBands> gains,
                                        wt::Scratch scratch, wt::TransformFor transforms) {
	wt::TableBuilder builder{source, kind, scratch, transforms};
	const auto size = static_cast<std::size_t>(source.cycle_size);
	for (uint32_t j = 0; j < source.cycles; ++j) {
		const std::span<dsp::f32> cycle = builder.cycle_input();
		std::copy_n(file.samples.begin() + static_cast<std::ptrdiff_t>(j * size), size, cycle.begin());
		if (const wt::BuildError e = builder.add_cycle(); e != wt::BuildError::NONE) {
			return e;
		}
	}
	return builder.finish(table, gains);
}

/// Builds @p entry 's table (@p kind, @p path) and publishes its view; on any failure publishes nothing.
void build(ResourceProvider::Entry& entry, ResourceKind kind, const std::string& path, FileSource& files,
           Memory& memory) {
	if (entry.abandoned.load(std::memory_order_acquire)) {
		return;
	}
	const std::optional<Input> in = input_for(path, files);
	if (!in) {
		return;
	}
	const wt::Kind wkind = kind == ResourceKind::FloatWavetable2D ? wt::Kind::ROTATING : wt::Kind::PLAIN;
	const uint32_t frames = wt::frames_for(wkind, in->source.cycles);
	const std::size_t samples = wt::table_samples(frames);
	const wt::ScratchSizes sizes = wt::scratch_sizes(in->source, wkind);
	const bool vowels = in->builtin && in->builtin->which == wt::Builtin::Vowels;
	const Block spectra_in{memory, sizes.spectra_in * sizeof(dsp::f32)};
	const Block spectra_out{memory, sizes.spectra_out * sizeof(dsp::f32)};
	const Block weights{memory, sizes.weights * sizeof(dsp::f32)};
	const Block block{memory, sizes.block * sizeof(dsp::f32)};
	const Block cycle{memory, sizes.cycle * sizeof(dsp::f32)};
	const Block bins{memory, sizes.bins * sizeof(dsp::fp::fft::Complex)};
	const std::size_t transform_bytes = wt::BuildTransforms::storage_bytes(in->source, wkind);
	const Block transform_storage{memory, transform_bytes};
	const Block band_scratch{memory, vowels ? samples * sizeof(int16_t) : 0};
	void* table = memory.allocate(samples * sizeof(int16_t), ResourceProvider::Entry::kAlign);
	if (table == nullptr || !spectra_in.ok() || !spectra_out.ok() || !weights.ok() || !block.ok() || !cycle.ok()
	    || !bins.ok() || !transform_storage.ok() || !band_scratch.ok()) {
		if (table != nullptr) {
			memory.free(table, ResourceProvider::Entry::kAlign);
		}
		return;
	}
	entry.samples = table; // the entry frees it from here on
	const wt::Scratch scratch{.spectra_in = spectra_in.as<dsp::f32>(sizes.spectra_in),
	                          .spectra_out = spectra_out.as<dsp::f32>(sizes.spectra_out),
	                          .weights = weights.as<dsp::f32>(sizes.weights),
	                          .block = block.as<dsp::f32>(sizes.block),
	                          .cycle = cycle.as<dsp::f32>(sizes.cycle),
	                          .bins = bins.as<dsp::fp::fft::Complex>(sizes.bins)};
	wt::BuildTransforms arena{transform_storage.as<std::byte>(transform_bytes)};
	const wt::BuildTransforms::Scope scope{arena};
	const std::span<int16_t> out{static_cast<int16_t*>(table), samples};
	std::array<dsp::f32, dsp::fp::kSawBands> gains{};
	wt::BuildError e = wt::BuildError::NOT_LOADABLE;
	if (in->builtin) {
		e = wt::build_builtin(in->builtin->which, wkind, static_cast<dsp::f32>(in->builtin->rate_hz), out, gains,
		                      band_scratch.as<int16_t>(vowels ? samples : 0), scratch,
		                      wt::BuildTransforms::Scope::function());
	}
	else if (in->file) {
		e = build_file(*in->file, in->source, wkind, out, gains, scratch, wt::BuildTransforms::Scope::function());
	}
	if (e != wt::BuildError::NONE) {
		return;
	}
	entry.table = {.samples = static_cast<const int16_t*>(table), .frames = frames, .gain = gains};
	entry.published.store(&entry.table, std::memory_order_release);
}

/// The key a path builds under: a rate-independent built-in's without its rate.
[[nodiscard]] std::string key_path(std::string_view path) {
	if (const auto builtin = wt::parse_builtin(path); builtin && !wt::rate_dependent(builtin->which)) {
		return std::string{path.substr(0, path.find('@'))};
	}
	return std::string{path};
}

} // namespace

ResourceProvider::ResourceProvider(JobRunner& runner, FileSource& files, Memory& memory)
    : runner_{runner}, files_{files}, memory_{memory} {
}

ResourceProvider::~ResourceProvider() {
	for (const std::shared_ptr<Entry>& entry : owners_) {
		if (entry) {
			entry->abandoned.store(true, std::memory_order_release);
		}
	}
}

ResourceHandle ResourceProvider::request(ResourceKind kind, std::string_view path) {
	// A free slot, and the handle that names it: counting up, skipping kNoResource and slots still held.
	std::size_t slot = kMaxLeases;
	ResourceHandle handle = kNoResource;
	for (std::size_t tries = 0; tries < kMaxLeases; ++tries) {
		const ResourceHandle h = next_++;
		if (h == kNoResource) {
			continue;
		}
		if (!owners_[h % kMaxLeases]) {
			slot = h % kMaxLeases;
			handle = h;
			break;
		}
	}
	if (handle == kNoResource) {
		return kNoResource;
	}
	Key key{kind, key_path(path)};
	std::shared_ptr<Entry>& entry = entries_[key];
	// A failed build (a file not there yet, say) is not shared: this request builds afresh, the old entry held only
	// by the leases that have it
	if (entry && entry->failed.load(std::memory_order_acquire)) {
		entry.reset();
	}
	if (!entry) {
		entry = std::make_shared<Entry>(memory_);
		entry->builtin = wt::parse_builtin(path).has_value();
		entry->key = std::move(key);
		runner_.run([e = entry, kind, p = std::string{path}, &files = files_, &memory = memory_] {
			build(*e, kind, p, files, memory);
			if (e->published.load(std::memory_order_relaxed) == nullptr) {
				e->failed.store(true, std::memory_order_release);
			}
		});
	}
	++entry->leases;
	owners_[slot] = entry;
	slots_[slot].entry.store(entry.get(), std::memory_order_release);
	slots_[slot].handle.store(handle, std::memory_order_release);
	return handle;
}

void ResourceProvider::release(ResourceHandle handle) {
	if (handle == kNoResource) {
		return;
	}
	const std::size_t slot = handle % kMaxLeases;
	if (slots_[slot].handle.load(std::memory_order_relaxed) != handle) {
		return;
	}
	slots_[slot].handle.store(kNoResource, std::memory_order_release);
	slots_[slot].entry.store(nullptr, std::memory_order_release);
	const std::shared_ptr<Entry> entry = std::move(owners_[slot]);
	owners_[slot].reset();
	if (--entry->leases == 0) {
		if (entry->builtin && entry->published.load(std::memory_order_acquire) != nullptr) {
			return; // kept for the next request: entries_ holds it
		}
		entry->abandoned.store(true, std::memory_order_release);
		// Only if the key still names this entry: a failed one may have been replaced
		if (const auto found = entries_.find(entry->key); found != entries_.end() && found->second == entry) {
			entries_.erase(found);
		}
	}
}

const void* ResourceProvider::view(ResourceHandle handle) const {
	if (handle == kNoResource) {
		return nullptr;
	}
	const Slot& slot = slots_[handle % kMaxLeases];
	if (slot.handle.load(std::memory_order_acquire) != handle) {
		return nullptr;
	}
	const Entry* entry = slot.entry.load(std::memory_order_acquire);
	return entry != nullptr ? entry->published.load(std::memory_order_acquire) : nullptr;
}

} // namespace deluge::plugin::resources
