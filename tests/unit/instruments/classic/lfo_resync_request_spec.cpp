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

// The global LFO resync asked for off the render: held in one word until the render's next block takes it, a reset
// outranking a keep, and nothing lost or taken twice when the asking and the taking race.

#include "support/spec_main.h"
#include <cppspec.hpp>

import std.compat;
import deluge.instruments.classic.types;

using deluge::instruments::classic::types::LfoResync;
using deluge::instruments::classic::types::LfoResyncRequest;

namespace {
/// A sound's blocks as the render runs them: each takes the request first, then renders with the LFO it has.
struct Render {
	LfoResyncRequest request;
	std::atomic<int> resyncs{0};
	std::optional<LfoResync> last;

	void block() {
		if (const auto kind = request.take()) {
			last = kind;
			resyncs.fetch_add(1, std::memory_order_release);
		}
	}
};
} // namespace

// clang-format off
describe lfo_resync_request_body("LfoResyncRequest", ${
	it("holds a request until the next block takes it, and applies it once", _ {
		Render render;
		render.block();
		render.request.request(LfoResync::KeepState);
		expect(render.resyncs.load()).to_equal(0); // asked between blocks: nothing applied yet
		render.block();
		expect(render.resyncs.load()).to_equal(1);
		expect(render.last).to_equal(std::optional{LfoResync::KeepState});
		render.block();
		expect(render.resyncs.load()).to_equal(1);
	});

	it("applies a request made on the render tier at once, and holds one made off it for the render", _ {
		LfoResyncRequest request;
		std::vector<LfoResync> applied;
		const auto apply = [&](LfoResync kind) { applied.push_back(kind); };
		request.ask(LfoResync::ResetState, true, apply);
		expect(applied.size()).to_equal(1U);
		expect(request.take()).to_equal(std::optional<LfoResync>{});

		request.ask(LfoResync::KeepState, false, apply);
		expect(applied.size()).to_equal(1U); // off the render: nothing written mid-block
		request.apply_waiting(true, apply);  // the sound's next block
		expect(applied.size()).to_equal(2U);
		expect(applied.back()).to_equal(LfoResync::KeepState);
	});

	it("leaves a waiting request for the render when a take comes from off the render tier", _ {
		LfoResyncRequest request;
		int applied = 0;
		const auto apply = [&](LfoResync) { ++applied; };
		request.ask(LfoResync::ResetState, false, apply);
		request.apply_waiting(false, apply); // a skip ended from a note-on off the render
		expect(applied).to_equal(0);
		request.apply_waiting(true, apply);
		expect(applied).to_equal(1);
	});

	it("lets a reset outrank a keep, whichever came first", _ {
		LfoResyncRequest keep_then_reset;
		keep_then_reset.request(LfoResync::KeepState);
		keep_then_reset.request(LfoResync::ResetState);
		expect(keep_then_reset.take()).to_equal(std::optional{LfoResync::ResetState});

		LfoResyncRequest reset_then_keep;
		reset_then_keep.request(LfoResync::ResetState);
		reset_then_keep.request(LfoResync::KeepState);
		expect(reset_then_keep.take()).to_equal(std::optional{LfoResync::ResetState});
		expect(reset_then_keep.take()).to_equal(std::optional<LfoResync>{});
	});

	it("takes each request made while the blocks run on another thread exactly once", _ {
		Render render;
		std::atomic<bool> done{false};
		std::thread renderer([&] {
			while (!done.load(std::memory_order_acquire)) {
				render.block();
			}
		});
		constexpr int kRequests = 2000;
		for (int i = 0; i < kRequests; ++i) {
			render.request.request(i % 2 == 0 ? LfoResync::KeepState : LfoResync::ResetState);
			while (render.resyncs.load(std::memory_order_acquire) == i) {
				std::this_thread::yield(); // the next block takes it
			}
		}
		done.store(true, std::memory_order_release);
		renderer.join();
		expect(render.resyncs.load()).to_equal(kRequests);
		expect(render.last).to_equal(std::optional{LfoResync::ResetState});
		expect(render.request.take()).to_equal(std::optional<LfoResync>{});
	});
});
// clang-format on

DELUGE_SPEC(lfo_resync_request_spec, lfo_resync_request_body)
