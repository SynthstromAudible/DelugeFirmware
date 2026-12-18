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
// What the render does that once reached the model's lanes or stores, done now from what is published to it.

#include "memory/heaps.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"

#include <cstdint>

#include "support/song_fixture.h"

#include "cppspec.hpp"

namespace spec = deluge::ui::scenes::spec;

// clang-format off
describe render_model_reads("the render's reads of a song's lanes", ${
	it("switches the song's automation mode on the render without reading the model", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		f.song->setParamsInAutomationMode(true);
		const uint32_t reads = deluge::modulation::renderModelReads;
		{
			// A song swap into an arranger song at a launch event runs setupPlayback on the render
			const deluge::memory::RenderBlock block;
			f.song->setParamsInAutomationMode(false);
		}
		expect(deluge::modulation::renderModelReads - reads).to_equal(0u);
		spec::make_current(nullptr);
	});
});
// clang-format on

CPPSPEC_SPEC(render_model_reads)
