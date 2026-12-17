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
// deluge::model::for_each_output: the render walks only its song's published snapshot; the interaction tier, which
// owns the lists, walks them when its song has none published (a retire with no spare, a swap whose publish failed).

#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/render_walk.h"
#include "model/topology/topology_publication.h"

#include "support/song_fixture.h"

#include "cppspec.hpp"

#include "support/current_song.h"
#include "support/spec_main.h"

#include <cstdint>

using namespace deluge::ui::scenes;

namespace {

int32_t outputs_walked(const Song& song) {
	int32_t walked = 0;
	deluge::model::for_each_output(song, [&](Output& /*output*/) { walked++; });
	return walked;
}

} // namespace

// clang-format off
describe render_walk("for_each_output", ${
	it("walks the published snapshot's outputs", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::test::make_current(f.song);
		expect(deluge::model::render_topology(*f.song)).not_().to_be_null();
		expect(outputs_walked(*f.song)).to_equal(1);
		deluge::test::make_current(nullptr);
	});

	it("on the interaction tier walks the lists when its song has no snapshot", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::test::make_current(f.song);
		deluge::model::clear_published_topology();
		expect(deluge::model::render_topology(*f.song)).to_be_null();
		expect(outputs_walked(*f.song)).to_equal(1);
		deluge::test::make_current(nullptr);
	});
});
// clang-format on

CPPSPEC_SPEC(render_walk)
