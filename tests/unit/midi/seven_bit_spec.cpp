// deluge.midi.seven_bit: 8-bit data packed into SysEx's 7-bit bytes, plain and run-length. The bytes are pinned to
// the formats host tools read.
#include "support/spec_main.h"
#include <cppspec.hpp>

import std;
import deluge.midi.seven_bit;

namespace {

namespace seven_bit = deluge::midi::seven_bit;
using Bytes = std::vector<std::uint8_t>;
using Span = std::span<std::uint8_t>;
using Input = std::span<const std::uint8_t>;

constexpr auto pack = [](Span o, Input i) { return seven_bit::pack(o, i); };
constexpr auto pack_rle = [](Span o, Input i) { return seven_bit::pack_rle(o, i); };
constexpr auto unpack = [](Span o, Input i) { return seven_bit::unpack(o, i); };
constexpr auto unpack_rle = [](Span o, Input i) { return seven_bit::unpack_rle(o, i); };

/// @brief Whether @p fn packs @p in to exactly @p want, at compile time or run time.
template <std::size_t In, std::size_t Want, class Fn>
constexpr bool packs_to(Fn fn, const std::array<std::uint8_t, In>& in, const std::array<std::uint8_t, Want>& want) {
	std::array<std::uint8_t, Want + 8> out{};
	const std::optional<std::size_t> n = fn(Span{out}, Input{in});
	return n == Want && std::ranges::equal(Span{out}.first(Want), want);
}

template <std::size_t N>
constexpr std::array<std::uint8_t, N> filled(std::uint8_t value) {
	std::array<std::uint8_t, N> a{};
	a.fill(value);
	return a;
}

template <std::size_t N>
constexpr std::array<std::uint8_t, N> times17() {
	std::array<std::uint8_t, N> a{};
	for (std::size_t i = 0; i < N; ++i) {
		a[i] = static_cast<std::uint8_t>(i * 17);
	}
	return a;
}

// Plain, pinned to pack.c.
static_assert(packs_to(pack, std::array<std::uint8_t, 1>{0x00}, std::array<std::uint8_t, 2>{0x00, 0x00}));
static_assert(packs_to(pack, std::array<std::uint8_t, 1>{0x80}, std::array<std::uint8_t, 2>{0x01, 0x00}));
static_assert(packs_to(pack, std::array<std::uint8_t, 7>{0x01, 0x82, 0x03, 0x84, 0x05, 0x86, 0xFF},
                       std::array<std::uint8_t, 8>{0x6A, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x7F}));
static_assert(packs_to(pack, std::array<std::uint8_t, 8>{0x80, 0, 0, 0, 0, 0, 0, 0x81},
                       std::array<std::uint8_t, 10>{0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01}));
static_assert(packs_to(pack, times17<16>(),
                       std::array<std::uint8_t, 19>{0x00, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x7E, 0x77, 0x08,
                                                    0x19, 0x2A, 0x3B, 0x4C, 0x5D, 0x03, 0x6E, 0x7F}));

// Run-length, pinned to pack.c.
static_assert(packs_to(pack_rle, std::array<std::uint8_t, 1>{0x05}, std::array<std::uint8_t, 2>{0x42, 0x05}));
static_assert(packs_to(pack_rle, std::array<std::uint8_t, 2>{0x85, 0x05},
                       std::array<std::uint8_t, 3>{0x01, 0x05, 0x05}));
static_assert(packs_to(pack_rle, std::array<std::uint8_t, 9>{1, 2, 3, 4, 5, 6, 7, 8, 9},
                       std::array<std::uint8_t, 11>{0x1C, 0x01, 0x02, 0x03, 0x04, 0x05, 0x0C, 0x06, 0x07, 0x08, 0x09}));
static_assert(packs_to(pack_rle, filled<10>(0x00), std::array<std::uint8_t, 2>{0x54, 0x00}));
static_assert(packs_to(pack_rle, filled<40>(0xAA), std::array<std::uint8_t, 3>{0x7F, 0x09, 0x2A}));
static_assert(packs_to(pack_rle, filled<200>(0x7F), std::array<std::uint8_t, 6>{0x7E, 0x7F, 0x7F, 0x7E, 0x0B, 0x7F}));
static_assert(packs_to(pack_rle, std::array<std::uint8_t, 11>{0x10, 0x10, 0x90, 1, 2, 0xF0, 0xF0, 0xF0, 0xF0, 0xF0, 3},
                       std::array<std::uint8_t, 10>{0x44, 0x10, 0x05, 0x10, 0x01, 0x02, 0x4B, 0x70, 0x42, 0x03}));

static_assert(seven_bit::packed_size(0) == 0);
static_assert(seven_bit::packed_size(1) == 2);
static_assert(seven_bit::packed_size(7) == 8);
static_assert(seven_bit::packed_size(8) == 10);
static_assert(seven_bit::packed_size(768) == 878);

/// @brief @p in through @p fn into 4 KiB, trimmed; empty when it failed.
template <class Fn>
Bytes run(Fn fn, const Bytes& in) {
	Bytes out(4096);
	out.resize(fn(Span{out}, Input{in}).value_or(0));
	return out;
}

/// @brief FNV-1a, 32 bits: pins a long packing without listing it.
std::uint32_t fnv1a(const Bytes& bytes) {
	std::uint32_t h = 2166136261U;
	for (const std::uint8_t b : bytes) {
		h = (h ^ b) * 16777619U;
	}
	return h;
}

/// 768 bytes of i * 37 + 11.
Bytes ramp() {
	Bytes b(768);
	for (std::size_t i = 0; i < b.size(); ++i) {
		b[i] = static_cast<std::uint8_t>((i * 37) + 11);
	}
	return b;
}

/// An OLED-like frame of 768 bytes: blank margins, solid bands and noise, so RLE finds runs and dense groups.
Bytes oled_like() {
	Bytes b(768);
	for (std::size_t i = 0; i < b.size(); ++i) {
		b[i] = (i % 128 < 16) ? 0 : (((i / 128) % 2) != 0 ? static_cast<std::uint8_t>(i * 13) : 0xFF);
	}
	return b;
}

template <class P, class U>
Bytes round_trip(P packer, U unpacker, const Bytes& in) {
	const Bytes packed = run(packer, in);
	Bytes back(in.size() + 16);
	back.resize(unpacker(Span{back}, Input{packed}).value_or(0));
	return back;
}

std::optional<std::size_t> unpack_into(std::size_t room, const Bytes& in, bool rle) {
	Bytes out(room);
	return rle ? seven_bit::unpack_rle(out, in) : seven_bit::unpack(out, in);
}

} // namespace

// clang-format off
describe seven_bit_spec_group("deluge.midi.seven_bit", ${
	it("packs a 768-byte image as the OLED stream does", _ {
		expect(run(pack, ramp()).size()).to_equal(std::size_t{878});
		expect(fnv1a(run(pack, ramp()))).to_equal(0x57102576U);
		expect(fnv1a(run(pack, oled_like()))).to_equal(0x579E2148U);
		expect(run(pack_rle, oled_like()).size()).to_equal(std::size_t{426});
		expect(fnv1a(run(pack_rle, oled_like()))).to_equal(0xD2DCB1E8U);
	});

	it("packs nothing into nothing", _ {
		std::array<std::uint8_t, 0> out{};
		expect(seven_bit::pack(out, Bytes{}).value_or(99)).to_equal(std::size_t{0});
		expect(seven_bit::pack_rle(out, Bytes{}).value_or(99)).to_equal(std::size_t{0});
	});

	it("refuses an output too small to pack into", _ {
		std::array<std::uint8_t, 7> seven{};
		expect(seven_bit::pack(seven, Bytes(7, 1))).not_().to_have_value();
		std::array<std::uint8_t, 8> eight{};
		expect(seven_bit::pack(eight, Bytes(7, 1)).value_or(0)).to_equal(std::size_t{8});
		std::array<std::uint8_t, 1> one{};
		expect(seven_bit::pack_rle(one, Bytes{1, 2, 3, 4, 5, 6, 7, 8, 9})).not_().to_have_value();
		std::array<std::uint8_t, 2> two{};
		expect(seven_bit::pack_rle(two, Bytes(40, 0xAA))).not_().to_have_value();
		std::array<std::uint8_t, 3> three{};
		expect(seven_bit::pack_rle(three, Bytes(40, 0xAA)).value_or(0)).to_equal(std::size_t{3});
	});

	it("unpacks what it packs", _ {
		expect(round_trip(pack, unpack, ramp())).to_equal(ramp());
		expect(round_trip(pack, unpack, oled_like())).to_equal(oled_like());
		expect(round_trip(pack_rle, unpack_rle, ramp())).to_equal(ramp());
		expect(round_trip(pack_rle, unpack_rle, oled_like())).to_equal(oled_like());
		expect(round_trip(pack_rle, unpack_rle, Bytes(200, 0x7F))).to_equal(Bytes(200, 0x7F));
	});

	it("unpacks a short last group", _ {
		Bytes out(16);
		expect(seven_bit::unpack(out, Bytes{0x01, 0x05, 0x7F}).value_or(0)).to_equal(std::size_t{2});
		expect(Bytes(out.begin(), out.begin() + 2)).to_equal(Bytes{0x85, 0x7F});
	});

	it("refuses input no packer writes", _ {
		expect(unpack_into(16, Bytes{0x01}, false)).not_().to_have_value();                       // a lone high-bits byte
		expect(unpack_into(16, Bytes{0x00, 1, 2, 3, 4, 5, 6, 7, 0x00}, false)).not_().to_have_value();
		expect(unpack_into(200, Bytes{0x3C, 0x00}, true)).not_().to_have_value();               // no dense size at 60
		expect(unpack_into(200, Bytes{0x04, 0x01}, true)).not_().to_have_value();               // a dense 3 cut short
		expect(unpack_into(200, Bytes{0x7E, 0x05}, true)).not_().to_have_value();               // a long run's value missing
		expect(unpack_into(200, Bytes{0x44, 0x05, 0x00}, true)).not_().to_have_value();         // a lone trailing byte
	});

	it("refuses an output too small to unpack into", _ {
		expect(unpack_into(6, Bytes{0x00, 1, 2, 3, 4, 5, 6, 7}, false)).not_().to_have_value();
		expect(unpack_into(3, Bytes{0x48, 0x05}, true)).not_().to_have_value(); // a run of 4
	});
});
// clang-format on

DELUGE_SPEC(seven_bit_spec, seven_bit_spec_group)
