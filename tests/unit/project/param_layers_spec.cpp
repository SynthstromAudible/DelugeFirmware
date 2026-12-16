// The layers' node and arithmetic: a node is its offset from its lane's clip value, packed with its interpolation in
// 12 bytes; offsets saturate rather than wrap; a resolved value clamps to its param's range; a file's value loads
// only within 2^52 (upstream #5425's limit).
#include "model_hooks_for_tests.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
#include "project/param_node.h"

#include <cstddef>
#include <cstdint>
#include <limits>

#include <cppspec.hpp>

using deluge::project::add_saturating;
using deluge::project::clamp_to;
using deluge::project::DocAutoParam;
using deluge::project::held;
using deluge::project::kCableDepthRange;
using deluge::project::kFullRange;
using deluge::project::loadable;
using deluge::project::RelativeParamNode;

namespace {
constexpr int64_t kMaxOffset = (int64_t{1} << 62) - 1;
constexpr int64_t kMinOffset = -(int64_t{1} << 62);
constexpr int64_t kInt64Max = std::numeric_limits<int64_t>::max();
constexpr int64_t kInt64Min = std::numeric_limits<int64_t>::min();
constexpr int32_t kInt32Min = std::numeric_limits<int32_t>::min();
} // namespace

// clang-format off
describe param_layers("the layers' node and arithmetic", ${
	it("packs a node in 12 bytes, 4-byte aligned", _ {
		expect(sizeof(RelativeParamNode)).to_equal(size_t{12});
		expect(alignof(RelativeParamNode)).to_equal(size_t{4});
	});

	it("keeps a node's offset and interpolation apart", _ {
		for (const int64_t offset : {int64_t{-1}, int64_t{kInt32Min} - 1, kMaxOffset, kMinOffset}) {
			for (const bool interpolated : {false, true}) {
				RelativeParamNode node{.pos = 96};
				node.set_offset(offset);
				node.set_interpolated(interpolated);
				expect(node.offset()).to_equal(offset);
				expect(node.interpolated()).to_equal(interpolated);
				expect(node.pos).to_equal(96);
			}
		}
	});

	it("saturates an offset past 63 bits", _ {
		RelativeParamNode node;
		node.set_interpolated(true);
		node.set_offset(kInt64Max);
		expect(node.offset()).to_equal(kMaxOffset);
		node.set_offset(kInt64Min);
		expect(node.offset()).to_equal(kMinOffset);
		expect(node.interpolated()).to_equal(true);
	});

	it("adds without wrapping", _ {
		expect(add_saturating(kInt64Max, 1)).to_equal(kInt64Max);
		expect(add_saturating(kInt64Min, -1)).to_equal(kInt64Min);
		expect(add_saturating(5, -7)).to_equal(int64_t{-2});
	});

	it("clamps to a param's range", _ {
		expect(clamp_to(kCableDepthRange, int64_t{1} << 31)).to_equal(1 << 30);
		expect(clamp_to(kCableDepthRange, -(int64_t{1} << 31))).to_equal(-(1 << 30));
		expect(clamp_to(kFullRange, int64_t{kInt32Min} - 5)).to_equal(kInt32Min);
		expect(clamp_to(kFullRange, int64_t{12345})).to_equal(12345);
	});

	it("loads only values within 2^52", _ {
		expect(loadable(int64_t{1} << 52)).to_equal(true);
		expect(loadable(-(int64_t{1} << 52))).to_equal(true);
		expect(loadable((int64_t{1} << 52) + 1)).to_equal(false);
	});

	it("holds a lane only while it changes its param", _ {
		DocAutoParam lane;
		expect(held(lane)).to_equal(false);
		lane.clip_offset = -1;
		expect(held(lane)).to_equal(true);
		lane.clip_offset = 0;
		lane.write_nodes().resize(1);
		expect(held(lane)).to_equal(true);
		lane.absolute_nodes = true;
		lane.write_nodes().clear();
		expect(held(lane)).to_equal(false);
	});
});
// clang-format on

CPPSPEC_SPEC(param_layers)
