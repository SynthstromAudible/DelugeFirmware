// tests/unit/deluge/storage/wave_table/float_table_cache_io_spec.cpp
#include "definitions_cxx.hpp"
#include "dsp/float/osc/saw_bands.h"
#include "libdeluge/file_io.h"
#include "libdeluge/types.h"
#include "storage/audio/audio_file_format.h"
#include "storage/wave_table/float_table.h"
#include "storage/wave_table/float_table_cache.h"
#include "storage/wave_table/float_table_cache_io.h"

#include "dsp/float/wavetable/table.h"
#include "io/file.hpp"
#include "mock_file_io.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "cppspec.hpp"

namespace wt = deluge::dsp::fp::wavetable;
using deluge::storage::CacheKey;
using deluge::storage::CacheMiss;
using deluge::storage::CycleSource;
using deluge::storage::FloatTable;
using deluge::storage::TableMemory;

namespace {

void* heap_alloc(std::size_t bytes, std::size_t align) {
	return std::aligned_alloc(align, (bytes + align - 1) / align * align);
}
constexpr TableMemory kMemory{.alloc = heap_alloc, .release = std::free};

class Seeded final : public CycleSource {
public:
	Error open() override { return Error::NONE; }
	Error read_cycle(std::span<int32_t> cycle) override {
		++j_;
		for (std::size_t n = 0; n < cycle.size(); ++n) {
			uint32_t h = (j_ * 0x85EBCA77U) ^ (static_cast<uint32_t>(n) * 0xC2B2AE3DU);
			h ^= h >> 16;
			h *= 0x85EBCA6BU;
			cycle[n] = static_cast<int32_t>(h) >> 12;
		}
		return Error::NONE;
	}

private:
	uint32_t j_ = 0;
};

constexpr std::string_view kSource = "SAMPLES/WT/A.WAV";

[[nodiscard]] uint64_t hash_of(std::vector<std::byte> bytes) {
	deluge::storage::SourceHash h;
	h.update(bytes);
	return h.value;
}

[[nodiscard]] CacheKey key(wt::Kind kind, uint64_t hash = 0x1234) {
	return {.source_hash = hash,
	        .source_bytes = 4096,
	        .cycle_size = 256,
	        .source_cycles = 4,
	        .byte_depth = 2,
	        .format = RawDataFormat::NATIVE,
	        .kind = kind};
}

void build(FloatTable& t) {
	Seeded cycles;
	std::ignore = t.build(cycles, {.cycle_size = 256, .cycles = 4});
}

[[nodiscard]] std::vector<std::byte> read_all(std::string_view path) {
	auto f = deluge::io::File::open(path, DELUGE_FILE_READ);
	std::vector<std::byte> bytes(*f->size());
	std::ignore = f->read(bytes);
	return bytes;
}

void write_all(std::string_view path, std::span<const std::byte> bytes) {
	auto f = deluge::io::File::open(path, DELUGE_FILE_WRITE_CREATE);
	std::ignore = f->write(bytes);
	std::ignore = f->close();
}

[[nodiscard]] bool exists(std::string_view path) {
	return deluge::io::File::open(path, DELUGE_FILE_READ).has_value();
}

[[nodiscard]] std::vector<int16_t> samples_of(const FloatTable& t) {
	return {t.samples().begin(), t.samples().end()};
}

} // namespace

// clang-format off
describe float_table_cache_io("float table cache on the card", $ {
	before_each([] { mock_file_io_reset(); });
	it("loads what it stored", _ {
		for (const wt::Kind kind : {wt::Kind::PLAIN, wt::Kind::ROTATING}) {
			FloatTable built{kind, kMemory};
			build(built);
			expect(deluge::storage::store_cached(kSource, key(kind), built)).to_equal(Error::NONE);
			FloatTable cached{kind, kMemory};
			const auto got = deluge::storage::load_cached(kSource, key(kind), cached);
			expect(got.has_value()).to_equal(true);
			expect(samples_of(cached)).to_equal(samples_of(built));
			expect(cached.view().frames).to_equal(built.view().frames);
			for (std::size_t b = 0; b < deluge::dsp::fp::kSawBands; ++b) {
				expect(cached.view().gain[b]).to_equal(built.view().gain[b]);
			}
			expect(cached.note()).to_equal(FloatTable::LoadNote::FROM_CACHE);
		}
	});
	it("misses for a source with one byte changed", _ {
		std::vector<std::byte> source(4096, std::byte{7});
		FloatTable built{wt::Kind::ROTATING, kMemory};
		build(built);
		expect(deluge::storage::store_cached(kSource, key(wt::Kind::ROTATING, hash_of(source)), built)).to_equal(Error::NONE);
		source[1000] = std::byte{8};
		FloatTable cached{wt::Kind::ROTATING, kMemory};
		const auto got = deluge::storage::load_cached(kSource, key(wt::Kind::ROTATING, hash_of(source)), cached);
		expect(got.error()).to_equal(CacheMiss::OTHER_SOURCE);
		expect(cached.view().samples).to_equal(static_cast<const int16_t*>(nullptr));
	});
	it("misses on a truncated file and reads nothing past it", _ {
		FloatTable built{wt::Kind::PLAIN, kMemory};
		build(built);
		expect(deluge::storage::store_cached(kSource, key(wt::Kind::PLAIN), built)).to_equal(Error::NONE);
		const std::string path = deluge::storage::cache_path(kSource, wt::Kind::PLAIN);
		std::vector<std::byte> bytes = read_all(path);
		bytes.resize(bytes.size() - 2);
		write_all(path, bytes);
		FloatTable cached{wt::Kind::PLAIN, kMemory};
		expect(deluge::storage::load_cached(kSource, key(wt::Kind::PLAIN), cached).error()).to_equal(CacheMiss::SHORT);
		expect(cached.view().samples).to_equal(static_cast<const int16_t*>(nullptr));
	});
	it("misses on a stored NaN gain", _ {
		FloatTable built{wt::Kind::PLAIN, kMemory};
		build(built);
		expect(deluge::storage::store_cached(kSource, key(wt::Kind::PLAIN), built)).to_equal(Error::NONE);
		const std::string path = deluge::storage::cache_path(kSource, wt::Kind::PLAIN);
		std::vector<std::byte> bytes = read_all(path);
		const float nan = std::numeric_limits<float>::quiet_NaN();
		std::memcpy(bytes.data() + 36 + (4 * 5), &nan, 4); // band 5's gain
		write_all(path, bytes);
		FloatTable cached{wt::Kind::PLAIN, kMemory};
		expect(deluge::storage::load_cached(kSource, key(wt::Kind::PLAIN), cached).error()).to_equal(CacheMiss::BAD_GAIN);
	});
	it("leaves no file when the card refuses the write", _ {
		const std::string path = deluge::storage::cache_path(kSource, wt::Kind::PLAIN);
		const std::string tmp = path.substr(0, path.size() - 4) + ".TMP";
		FloatTable built{wt::Kind::PLAIN, kMemory};
		build(built);
		mock_file_io_inject_status(tmp.c_str(), DELUGE_ERR_WRITE_PROTECTED);
		expect(deluge::storage::store_cached(kSource, key(wt::Kind::PLAIN), built)).to_equal(Error::WRITE_FAIL);
		mock_file_io_clear_injections();
		expect(exists(tmp)).to_equal(false);
		expect(exists(path)).to_equal(false);
		mock_file_io_inject_rename_status(tmp.c_str(), DELUGE_ERR_NO_SPACE);
		expect(deluge::storage::store_cached(kSource, key(wt::Kind::PLAIN), built)).to_equal(Error::WRITE_FAIL);
		mock_file_io_clear_injections();
		expect(exists(tmp)).to_equal(false);
		expect(exists(path)).to_equal(false);
	});
	it("leaves no file when a write fails partway, as on a card that fills up", _ {
		const std::string path = deluge::storage::cache_path(kSource, wt::Kind::ROTATING);
		const std::string tmp = path.substr(0, path.size() - 4) + ".TMP";
		FloatTable built{wt::Kind::ROTATING, kMemory};
		build(built);
		mock_file_io_inject_write_status(tmp.c_str(), 40000, DELUGE_ERR_NO_SPACE);
		expect(deluge::storage::store_cached(kSource, key(wt::Kind::ROTATING), built)).to_equal(Error::WRITE_FAIL);
		mock_file_io_clear_injections();
		expect(exists(tmp)).to_equal(false);
		expect(exists(path)).to_equal(false);
	});
	it("keeps one file per kind", _ {
		FloatTable plain{wt::Kind::PLAIN, kMemory};
		FloatTable rotating{wt::Kind::ROTATING, kMemory};
		build(plain);
		build(rotating);
		expect(deluge::storage::store_cached(kSource, key(wt::Kind::PLAIN), plain)).to_equal(Error::NONE);
		expect(deluge::storage::store_cached(kSource, key(wt::Kind::ROTATING), rotating)).to_equal(Error::NONE);
		expect(deluge::storage::cache_path(kSource, wt::Kind::PLAIN))
		    .not_().to_equal(deluge::storage::cache_path(kSource, wt::Kind::ROTATING));
		FloatTable a{wt::Kind::PLAIN, kMemory};
		FloatTable b{wt::Kind::ROTATING, kMemory};
		expect(deluge::storage::load_cached(kSource, key(wt::Kind::PLAIN), a).has_value()).to_equal(true);
		expect(deluge::storage::load_cached(kSource, key(wt::Kind::ROTATING), b).has_value()).to_equal(true);
		expect(samples_of(a)).to_equal(samples_of(plain));
		expect(samples_of(b)).to_equal(samples_of(rotating));
	});
	it("hashes a file's byte range as SourceHash does, in pieces of any size", _ {
		std::vector<std::byte> bytes(300000);
		for (std::size_t i = 0; i < bytes.size(); ++i) { bytes[i] = static_cast<std::byte>((i * 31) ^ (i >> 7)); }
		write_all("SAMPLES/H.WAV", bytes);
		deluge::storage::SourceHash want;
		want.update(std::span{bytes}.subspan(1234, 250000));
		for (const std::size_t piece : {std::size_t{4096}, std::size_t{131072}, std::size_t{1 << 20}}) {
			std::vector<std::byte> buffer(piece);
			const auto got = deluge::storage::hash_file_range("SAMPLES/H.WAV", 1234, 250000, buffer);
			expect(got.has_value()).to_equal(true);
			expect(*got).to_equal(want.value);
		}
		std::vector<std::byte> buffer(4096);
		expect(deluge::storage::hash_file_range("SAMPLES/H.WAV", 100000, 250000, buffer).error())
		    .to_equal(Error::FILE_UNREADABLE); // past the end
		expect(deluge::storage::hash_file_range("SAMPLES/NONE.WAV", 0, 10, buffer).error())
		    .to_equal(Error::FILE_UNREADABLE);
	});
	it("misses when there is no cache", _ {
		FloatTable t{wt::Kind::PLAIN, kMemory};
		expect(deluge::storage::load_cached(kSource, key(wt::Kind::PLAIN), t).error()).to_equal(CacheMiss::NO_FILE);
	});
});

CPPSPEC_SPEC(float_table_cache_io)
