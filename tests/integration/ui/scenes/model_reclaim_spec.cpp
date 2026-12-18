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
// AudioEngine's model retire queue: a payload let go of is freed by a reclaim once the render has begun two blocks
// since, and never by one inside a section holding the render off (a backlog would lengthen the span it is masked).

#include "libdeluge/audio_io.h"
#include "libdeluge/system.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/model_retire.h"
#include "project/model_memory.h"

#include "cppspec.hpp"

namespace {

struct Payload {
	deluge::project::RetireLink link{.destroy = &Payload::destroy};
	bool freed = false;

	static void destroy(deluge::project::RetireLink* link) noexcept { reinterpret_cast<Payload*>(link)->freed = true; }
};

/// Lets the render begin @p blocks blocks.
void render_blocks(int blocks) {
	for (int block = 0; block < blocks; block++) {
		deluge_audio_await_block();
	}
}

} // namespace

// clang-format off
describe model_reclaim("AudioEngine's model reclaim", ${
	it("frees a payload the render has begun two blocks since", _ {
		render_blocks(1);
		Payload payload;
		AudioEngine::retireModel(&payload.link);
		render_blocks(2);
		AudioEngine::reclaimRetired();
		expect(payload.freed).to_equal(true);
	});

	it("leaves the payloads to a reclaim outside a section holding the render off", _ {
		render_blocks(1);
		Payload payload;
		AudioEngine::retireModel(&payload.link);
		render_blocks(2);
		{
			AudioExcludedSection masked;
			AudioEngine::reclaimRetired();
			expect(payload.freed).to_equal(false);
		}
		AudioEngine::reclaimRetired();
		expect(payload.freed).to_equal(true);
	});
});
// clang-format on

CPPSPEC_SPEC(model_reclaim)
