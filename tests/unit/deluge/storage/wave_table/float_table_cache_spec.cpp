// tests/unit/deluge/storage/wave_table/float_table_cache_spec.cpp
#include "dsp/float/wavetable/table.h"
#include "storage/audio/audio_file_format.h"
#include "storage/wave_table/float_table_cache.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <span>
#include <string>
#include <string_view>

#include "cppspec.hpp"

namespace wt = deluge::dsp::fp::wavetable;
using deluge::storage::CacheHeader;
using deluge::storage::CacheKey;
using deluge::storage::CacheMiss;
using deluge::storage::kCacheHeaderBytes;

namespace {

[[nodiscard]] uint64_t hash_of(std::string_view s) {
	deluge::storage::SourceHash h;
	h.update(std::as_bytes(std::span{s.data(), s.size()}));
	return h.value;
}

[[nodiscard]] CacheKey key(wt::Kind kind = wt::Kind::ROTATING) {
	return {.source_hash = 0x0123456789abcdefULL,
	        .source_bytes = 1048576,
	        .cycle_size = 2048,
	        .source_cycles = 256,
	        .byte_depth = 2,
	        .format = RawDataFormat::NATIVE,
	        .kind = kind};
}

[[nodiscard]] CacheHeader header(wt::Kind kind = wt::Kind::ROTATING) {
	CacheHeader h{.key = key(kind), .frames = wt::frames_for(kind, 256), .gains = {}, .sample_count = 0};
	for (std::size_t b = 0; b < h.gains.size(); ++b) {
		h.gains[b] = 1.f / static_cast<float>(b + 1);
	}
	h.sample_count = static_cast<uint32_t>(wt::table_samples(h.frames));
	return h;
}

[[nodiscard]] uint32_t file_bytes(const CacheHeader& h) {
	return static_cast<uint32_t>(kCacheHeaderBytes + (2 * std::size_t{h.sample_count}));
}

[[nodiscard]] std::expected<CacheHeader, CacheMiss> round(const CacheHeader& h, const CacheKey& want, uint32_t bytes) {
	std::array<std::byte, kCacheHeaderBytes> buf{};
	deluge::storage::encode_header(h, buf);
	return deluge::storage::decode_header(buf, want, bytes);
}

[[nodiscard]] bool same(const CacheHeader& a, const CacheHeader& b) {
	return std::memcmp(&a.gains, &b.gains, sizeof(a.gains)) == 0 && a.frames == b.frames
	       && a.sample_count == b.sample_count && a.key == b.key;
}

} // namespace

// clang-format off
describe float_table_cache("float table cache record", $ {
	it("hashes as FNV-1a 64", _ {
		expect(hash_of("")).to_equal(0xcbf29ce484222325ULL);
		expect(hash_of("a")).to_equal(0xaf63dc4c8601ec8cULL);
		expect(hash_of("foobar")).to_equal(0x85944171f73967e8ULL);
		deluge::storage::SourceHash split;
		const std::string_view s = "foobar";
		split.update(std::as_bytes(std::span{s.data(), 2}));
		split.update(std::as_bytes(std::span{s.data() + 2, 4}));
		expect(split.value).to_equal(hash_of("foobar"));
	});
	it("round-trips a header", _ {
		for (const wt::Kind kind : {wt::Kind::PLAIN, wt::Kind::ROTATING}) {
			const CacheHeader h = header(kind);
			const auto got = round(h, h.key, file_bytes(h));
			expect(got.has_value()).to_be_true();
			expect(same(*got, h)).to_be_true();
		}
	});
	it("misses on another source, version or kind", _ {
		const CacheHeader h = header();
		const auto miss = [&](CacheKey want) {
			const auto got = round(h, want, file_bytes(h));
			return got.has_value() ? CacheMiss::NO_FILE : got.error();
		};
		CacheKey k = h.key;
		k.source_hash ^= 1;
		expect(miss(k)).to_equal(CacheMiss::OTHER_SOURCE);
		k = h.key;
		k.source_bytes += 1;
		expect(miss(k)).to_equal(CacheMiss::OTHER_SOURCE);
		k = h.key;
		k.cycle_size = 1024;
		expect(miss(k)).to_equal(CacheMiss::OTHER_SOURCE);
		k = h.key;
		k.source_cycles = 255;
		expect(miss(k)).to_equal(CacheMiss::OTHER_SOURCE);
		k = h.key;
		k.byte_depth = 3;
		expect(miss(k)).to_equal(CacheMiss::OTHER_SOURCE);
		k = h.key;
		k.format = RawDataFormat::FLOAT;
		expect(miss(k)).to_equal(CacheMiss::OTHER_SOURCE);
		k = h.key;
		k.kind = wt::Kind::PLAIN;
		expect(miss(k)).to_equal(CacheMiss::OTHER_SOURCE);
		std::array<std::byte, kCacheHeaderBytes> buf{};
		deluge::storage::encode_header(h, buf);
		std::array<std::byte, kCacheHeaderBytes> rev = buf;
		rev[6] = static_cast<std::byte>(static_cast<uint8_t>(rev[6]) + 1); // the build revision's low byte
		expect(deluge::storage::decode_header(rev, h.key, file_bytes(h)).error()).to_equal(CacheMiss::OTHER_VERSION);
		std::array<std::byte, kCacheHeaderBytes> ver = buf;
		ver[4] = static_cast<std::byte>(2); // the format version's low byte
		expect(deluge::storage::decode_header(ver, h.key, file_bytes(h)).error()).to_equal(CacheMiss::OTHER_VERSION);
		std::array<std::byte, kCacheHeaderBytes> magic = buf;
		magic[0] = std::byte{'X'};
		expect(deluge::storage::decode_header(magic, h.key, file_bytes(h)).error()).to_equal(CacheMiss::BAD_MAGIC);
	});
	it("misses on a shape that is not the kind's", _ {
		const auto shape = [](CacheHeader h) {
			const auto got = round(h, h.key, file_bytes(h));
			return got.has_value() ? CacheMiss::NO_FILE : got.error();
		};
		CacheHeader h = header();
		h.frames = 128;
		expect(shape(h)).to_equal(CacheMiss::BAD_SHAPE);
		h = header();
		h.sample_count -= 1;
		expect(shape(h)).to_equal(CacheMiss::BAD_SHAPE);
		for (const uint32_t frames : {0U, 257U}) {
			h = header();
			h.frames = frames;
			expect(shape(h)).to_equal(CacheMiss::BAD_SHAPE);
		}
	});
	it("misses on a file shorter or longer than its samples", _ {
		const CacheHeader h = header();
		expect(round(h, h.key, file_bytes(h) - 1).error()).to_equal(CacheMiss::SHORT);
		expect(round(h, h.key, file_bytes(h) + 1).error()).to_equal(CacheMiss::BAD_SHAPE);
	});
	it("misses on a gain that is not finite or not in [0, 2]", _ {
		for (const float g : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -0.5f,
		                      2.5f}) {
			CacheHeader h = header();
			h.gains[3] = g;
			expect(round(h, h.key, file_bytes(h)).error()).to_equal(CacheMiss::BAD_GAIN);
		}
		for (const float g : {0.f, 2.f}) {
			CacheHeader h = header();
			h.gains[3] = g;
			expect(round(h, h.key, file_bytes(h)).has_value()).to_be_true();
		}
	});
	it("names one 8.3 file per source path and kind", _ {
		const std::string plain = deluge::storage::cache_path("SAMPLES/A.WAV", wt::Kind::PLAIN);
		const std::string rotating = deluge::storage::cache_path("SAMPLES/A.WAV", wt::Kind::ROTATING);
		expect(plain.size()).to_equal(std::string_view{"DELUGE/WTCACHE/"}.size() + 8 + 4);
		expect(plain.starts_with("DELUGE/WTCACHE/")).to_be_true();
		expect(plain.ends_with(".WTP")).to_be_true();
		expect(std::string_view{plain}.substr(15, 8).find_first_not_of("0123456789ABCDEF")).to_equal(std::string_view::npos);
		expect(rotating.substr(0, rotating.size() - 4)).to_equal(plain.substr(0, plain.size() - 4));
		expect(rotating.ends_with(".WTR")).to_be_true();
		expect(deluge::storage::cache_path("SAMPLES/B.WAV", wt::Kind::PLAIN)).not_().to_equal(plain);
	});
});

CPPSPEC_SPEC(float_table_cache)
