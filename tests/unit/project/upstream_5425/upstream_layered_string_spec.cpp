// #5425's tests/unit/parameters/auto_param_tests.cpp (upstream-pr/5425 at 9bdd98940), its layered string tests, as
// legs over decode_layered_string with upstream's values: each string is the one #5425's writer makes from the test's
// setup. We read #5425's string and never write it. README.md in this directory lists every upstream test and where it
// went.

#include "project/automation_codec.h"
#include "project/param_node.h"

#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <string>

#include <cppspec.hpp>

using namespace deluge::project;

namespace {
constexpr int32_t kLoop = 32;
constexpr int32_t kNodes = 200;
constexpr int64_t kInt32Max = std::numeric_limits<int32_t>::max();
constexpr int64_t kInt32Min = std::numeric_limits<int32_t>::min();

/// A value as #5425 writes it: 8 hex digits when it fits 32 bits, else `w` and 16.
std::string value(int64_t v) {
	if (v == static_cast<int32_t>(v)) {
		return std::format("{:08X}", static_cast<uint32_t>(v));
	}
	return std::format("w{:016X}", static_cast<uint64_t>(v));
}

/// A node as #5425 writes it: its position (bit 31 interpolated), then its offset from the clip value.
std::string node(int32_t pos, int64_t offset, bool interpolated) {
	return std::format("{:08X}", static_cast<uint32_t>(pos) | (interpolated ? 0x80000000U : 0U)) + value(offset);
}

/// upstream's addCurve() over its fixture's clip value of 125: 135 at 0, 155 at 16 interpolated.
std::string curve() {
	return "1:" + value(125) + node(0, 10, false) + node(16, 30, true);
}
} // namespace

// clang-format off
describe upstream_layered_string("#5425's layered string tests over decode_layered_string", ${
	it("keeps a clip value past 32 bits and each node's offset and interpolation", _ {
		// upstream's LayeredStringRoundTripsSaturatedCurveAndScalar: a clip value of INT32_MAX - 100 written after its
		// preset rose by 1000, with nodes at INT32_MAX and (16, interpolated) INT32_MAX - 50
		const int64_t clip = kInt32Max + 900;
		const auto read = decode_layered_string("1:" + value(clip) + node(0, 100, false) + node(16, 50, true), kLoop);
		expect(read.has_value()).to_equal(true);
		expect(read->clip_value).to_equal(clip);
		expect(read->nodes.size()).to_equal(size_t{2});
		expect(read->nodes[0].pos).to_equal(0);
		expect(read->nodes[0].offset()).to_equal(int64_t{100});
		expect(read->nodes[0].interpolated()).to_equal(false);
		expect(read->nodes[1].pos).to_equal(16);
		expect(read->nodes[1].offset()).to_equal(int64_t{50});
		expect(read->nodes[1].interpolated()).to_equal(true);
	});

	it("reads a narrow value and a wide one", _ {
		// upstream's LayeredStringUsesNarrowValuesUnlessTheyOverflow, its two strings
		const auto narrow = decode_layered_string("1:0000007D800000100000000A", kLoop);
		expect(narrow->clip_value).to_equal(int64_t{125});
		expect(narrow->nodes[0].pos).to_equal(16);
		expect(narrow->nodes[0].offset()).to_equal(int64_t{10});
		expect(narrow->nodes[0].interpolated()).to_equal(true);
		const auto wide = decode_layered_string("1:w0000000080000000800000100000000A", kLoop);
		expect(wide->clip_value).to_equal(kInt32Max + 1);
		expect(wide->nodes[0].offset()).to_equal(int64_t{10});
	});

	it("holds exactly the nodes it read, room for no more", _ {
		// upstream's LayeredStringReservesRoomForItsNodesAtOnce: 200 nodes of 135 + i, odd ones interpolated
		std::string text = "1:" + value(125);
		for (int32_t i = 0; i < kNodes; ++i) {
			text += node(i, 10 + i, (i % 2) != 0);
		}
		const auto read = decode_layered_string(text, kNodes);
		expect(read->nodes.size()).to_equal(size_t{kNodes});
		expect(read->nodes.capacity()).to_equal(size_t{kNodes});
		expect(read->nodes[kNodes - 1].offset()).to_equal(int64_t{10 + kNodes - 1});
		expect(read->nodes[kNodes - 1].interpolated()).to_equal(true);
	});

	it("holds exactly its nodes when their offsets are wide", _ {
		// upstream's LayeredStringOfWideOffsetsKeepsOnlyItsNodes: a clip value of INT32_MAX, nodes at INT32_MIN + i
		std::string text = "1:" + value(kInt32Max);
		for (int32_t i = 0; i < kNodes; ++i) {
			text += node(i, kInt32Min + i - kInt32Max, false);
		}
		expect(text.size()).to_equal(size_t{10 + 25 * kNodes});
		const auto read = decode_layered_string(text, kNodes);
		expect(read->nodes.size()).to_equal(size_t{kNodes});
		expect(read->nodes.capacity()).to_equal(size_t{kNodes});
		expect(read->nodes[kNodes - 1].offset()).to_equal(kInt32Min + kNodes - 1 - kInt32Max);
	});

	it("cut short by its read limit, holds only the nodes it read", _ {
		// upstream's LayeredStringCutShortKeepsOnlyTheNodesItRead: 200 nodes of i + 100, read up to 1
		std::string text = "1:" + value(125);
		for (int32_t i = 0; i < kNodes; ++i) {
			text += node(i, i - 25, false);
		}
		const auto read = decode_layered_string(text, 1);
		expect(read->nodes.size()).to_equal(size_t{1});
		expect(read->nodes.capacity()).to_equal(size_t{1});
		expect(read->nodes[0].offset()).to_equal(int64_t{-25});
	});

	it("drops nodes at or past the read limit, keeping the clip value and the nodes before", _ {
		// upstream's LayeredStringDropsNodesPastTheReadLimit: a clip value of INT32_MIN + 100, nodes at INT32_MIN and
		// (16, interpolated) INT32_MIN + 50, read up to 8
		const auto read =
		    decode_layered_string("1:" + value(kInt32Min + 100) + node(0, -100, false) + node(16, -50, true), 8);
		expect(read->clip_value).to_equal(kInt32Min + 100);
		expect(read->nodes.size()).to_equal(size_t{1});
		expect(read->nodes[0].offset()).to_equal(int64_t{-100});
	});

	it("reads no nodes with a read limit of zero, only the clip value", _ {
		// upstream's LayeredStringReadsNoNodesWhenAutomationIsNotRead
		const auto read = decode_layered_string(curve(), 0);
		expect(read->clip_value).to_equal(int64_t{125});
		expect(read->nodes.size()).to_equal(size_t{0});
		expect(read->nodes.capacity()).to_equal(size_t{0});
	});

	it("reads hex digits in either case, and a character that is none is unsupported", _ {
		// upstream's LayeredStringsReadHexDigitsInEitherCase
		expect(decode_layered_string("1:0000000f", kLoop)->clip_value).to_equal(int64_t{15});
		expect(decode_layered_string("1:000000FF", kLoop)->clip_value).to_equal(int64_t{255});
		expect(decode_layered_string("1:000000ff", kLoop)->clip_value).to_equal(int64_t{255});
		expect(decode_layered_string("1:0000000g", kLoop).error()).to_equal(LayeredStringError::Unsupported);
	});

	it("is unsupported when cut short, of a later version, legacy or wide and cut", _ {
		// upstream's MalformedLayeredStringDoesNotChangeLoadedValue: the caller leaves the param as it was
		for (const char* text : {"1:0000", "2:0000007D", "0x0000007D", "1:w00000000", "1:", ""}) {
			expect(decode_layered_string(text, kLoop).error()).to_equal(LayeredStringError::Unsupported);
		}
	});

	it("keeps a cable's clip value past 32 bits and its node's offset", _ {
		// upstream's LayeredStringSurvivesCableLoadAndClone, its string; the cable's load is Task 5's (amountLayered)
		const auto read = decode_layered_string("1:" + value(kInt32Max + 1000) + node(0, -1030, false), kLoop);
		expect(read->clip_value).to_equal(kInt32Max + 1000);
		expect(read->nodes[0].offset()).to_equal(int64_t{-1030});
	});

	it("keeps a clip value and an offset far past any difference of two 32-bit values", _ {
		// upstream's LayeredStringRetainsValuesBeyondEndpointDifferences: 2^40 and -2^40
		constexpr int64_t kWide = int64_t{1} << 40;
		const auto read = decode_layered_string("1:" + value(kWide) + node(0, -kWide, false), kLoop);
		expect(read->clip_value).to_equal(kWide);
		expect(read->nodes[0].offset()).to_equal(-kWide);
	});

	it("ends the curve at an offset past what it holds, keeping the clip value", _ {
		// upstream's LayeredStringStopsAtOffsetsBeyondNodeStorage: the node's offset replaced by 2^56
		const auto read = decode_layered_string("1:" + value(125) + "00000000w0100000000000000", kLoop);
		expect(read->clip_value).to_equal(int64_t{125});
		expect(read->nodes.size()).to_equal(size_t{0});
	});

	it("reads magnitudes up to 2^52 - 1, and one of 2^52 is unsupported", _ {
		expect(decode_layered_string("1:w0000000100000000", kLoop)->clip_value).to_equal(int64_t{1} << 32);
		expect(decode_layered_string("1:w000FFFFFFFFFFFFF", kLoop)->clip_value).to_equal((int64_t{1} << 52) - 1);
		expect(decode_layered_string("1:wFFF0000000000001", kLoop)->clip_value).to_equal(1 - (int64_t{1} << 52));
		expect(decode_layered_string("1:w0010000000000000", kLoop).error()).to_equal(LayeredStringError::Unsupported);
	});

	it("skips a node at or before the one before it and reads on", _ {
		const auto read = decode_layered_string(
		    "1:" + value(0) + node(16, 1, false) + node(8, 2, false) + node(16, 3, false) + node(24, 4, false), kLoop);
		expect(read->nodes.size()).to_equal(size_t{2});
		expect(read->nodes[0].pos).to_equal(16);
		expect(read->nodes[0].offset()).to_equal(int64_t{1});
		expect(read->nodes[1].pos).to_equal(24);
		expect(read->nodes[1].offset()).to_equal(int64_t{4});
	});

	it("ends the curve at a position that is not hex, keeping the nodes before", _ {
		const auto read = decode_layered_string("1:" + value(0) + node(0, 1, false) + "0000001g00000002", kLoop);
		expect(read->nodes.size()).to_equal(size_t{1});
		expect(read->nodes[0].offset()).to_equal(int64_t{1});
	});

	it("ends the curve at an offset cut short, keeping the nodes before", _ {
		const auto read = decode_layered_string("1:" + value(0) + node(0, 1, false) + "00000010w0000", kLoop);
		expect(read->nodes.size()).to_equal(size_t{1});
		expect(read->nodes.capacity()).to_equal(size_t{1});
	});

	it("names a string of #5425's grammar by its version", _ {
		expect(is_layered_string("1:0000007D")).to_equal(true);
		expect(is_layered_string("1:")).to_equal(true);
		// A version it cannot read is still its grammar: the param is left as it was, never read as a legacy number
		expect(is_layered_string("2:40000000")).to_equal(true);
		expect(is_layered_string("12:0")).to_equal(true);
		expect(is_layered_string(":0")).to_equal(false);
		expect(is_layered_string("1x:0")).to_equal(false);
		expect(is_layered_string("0x0000007D")).to_equal(false);
		expect(is_layered_string("125")).to_equal(false);
		expect(is_layered_string("1")).to_equal(false);
		expect(is_layered_string("")).to_equal(false);
	});
});
// clang-format on

CPPSPEC_SPEC(upstream_layered_string)
