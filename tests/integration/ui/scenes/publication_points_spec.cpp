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
// Where the render's publications change: a song swap makes the incoming song's snapshot and table the render's, and
// the interaction tier's next publish point retires the ones they replaced, even one with nothing new to publish; a
// failed incoming publish leaves nothing incoming; a clip replaced in place is in the snapshot when the replace ends.

#include "memory/heaps.h"
#include "model/clip/clip.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/session/session_model.h"
#include "model/song/song.h"
#include "model/topology/topology_publication.h"
#include "model/topology/topology_snapshot.h"
#include "ui/scenes/bind/ports/session_edits.h"

#include <cstddef>

#include "support/song_fixture.h"

#include "support/current_song.h"

#include "cppspec.hpp"

using namespace deluge::ui::scenes;

namespace {

/// The first model allocation an incoming publish makes on host: a project::Track's shared block, as its refresh adds
/// the song's track to the records (found by tracing the publish; the host's operator new takes no injected failure).
constexpr std::size_t kTrackRecordAllocation = 104;

} // namespace

// clang-format off
describe publication_points("the render's publication points", ${
	it("retires what the swap replaced at the next publish point", _ {
		spec::SongFixture outgoing = spec::make_synth_song();
		spec::SongFixture incoming = spec::make_synth_song();
		deluge::test::make_current(outgoing.song);
		deluge::bridge::refresh_topology_if_dirty(*outgoing.song);
		deluge::test::make_current(incoming.song);
		expect(deluge::model::render_topology(*incoming.song)).not_().to_be_null();
		deluge::bridge::refresh_topology_if_dirty(*incoming.song);
		expect(deluge::model::swapped_out_held()).to_equal(false);
		deluge::test::make_current(nullptr);
	});

	it("takes an incoming snapshot only for the song swapped in", _ {
		spec::SongFixture current = spec::make_synth_song();
		spec::SongFixture other = spec::make_synth_song();
		deluge::test::make_current(current.song);
		expect(deluge::bridge::publish_incoming(*other.song)).to_equal(true);
		deluge::model::promote_incoming(*current.song); // not the incoming song: nothing taken
		expect(deluge::model::incoming_held()).to_equal(true);
		expect(deluge::model::swapped_out_held()).to_equal(false);
		deluge::model::discard_incoming();
		expect(deluge::model::incoming_held()).to_equal(false);
		deluge::test::make_current(nullptr);
	});

	it("leaves nothing incoming when an incoming publish fails", _ {
		spec::SongFixture current = spec::make_synth_song();
		spec::SongFixture first = spec::make_synth_song();
		spec::SongFixture second = spec::make_synth_song();
		deluge::test::make_current(current.song);
		expect(deluge::bridge::publish_incoming(*first.song)).to_equal(true);
		expect(deluge::model::incoming_held()).to_equal(true);
		// Its records' refresh runs out of memory
		deluge::memory::failNextAllocationOfSize(kTrackRecordAllocation);
		expect(deluge::bridge::publish_incoming(*second.song)).to_equal(false);
		expect(deluge::memory::allocationFailurePending()).to_equal(false);
		expect(deluge::model::incoming_held()).to_equal(false);
		deluge::test::make_current(nullptr);
	});

	it("names a clip replaced in place when the replace ends", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::test::make_current(f.song);
		const std::expected<Clip*, deluge::ui::scenes::bind::EditRefusal> converted =
		    deluge::model::session_model::convert_to_audio(*f.clip);
		Clip* const replaced = converted.value_or(nullptr);
		expect(replaced).not_().to_be_null();
		const deluge::model::TopologySnapshot* const snapshot = deluge::model::render_topology(*f.song);
		expect(snapshot).not_().to_be_null();
		expect(snapshot->session_clips.size()).to_equal(std::size_t{1});
		expect(snapshot->session_clips[0]).to_equal(replaced);
		deluge::test::make_current(nullptr);
	});
});
// clang-format on

CPPSPEC_SPEC(publication_points)
