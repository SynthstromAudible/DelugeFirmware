/// @file
/// @brief `TimelineState::square_edges`: each pad column's left edge and the last one's right edge, as
///        `pos_from_square` answers them one by one, for zooms from a tick to a bar, scrolls on and off a page,
///        triplets on and off.

#include "ui/scenes/timeline/timeline.h"

#include <array>
#include <cstdint>
#include <format>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace timeline = deluge::ui::scenes::timeline;

// clang-format off
describe timeline_square_edges("scenes/timeline TimelineState::square_edges", $ {
	it("answers pos_from_square for every column edge, 0 to the display's width", _ {
		for (const bool triplets : {false, true}) {
			for (const uint32_t zoom : {3U, 48U, 96U, 384U, 3072U}) {
				for (const int32_t scroll : {0, 96, 1536}) {
					timeline::TimelineState state;
					state.x_scroll = scroll;
					state.x_zoom = zoom;
					state.triplets_on = triplets;
					state.triplets_level = zoom * 4 / 3;
					const timeline::SquareEdges edges = state.square_edges();
					for (int32_t x = 0; x < std::ssize(edges); ++x) {
						expect(edges[x]).to_equal(state.pos_from_square(x),
						                          std::format("z{} s{} t{} x{}", zoom, scroll, triplets, x));
					}
				}
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(timeline_square_edges_spec, timeline_square_edges)
