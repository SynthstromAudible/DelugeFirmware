/*
 * Copyright © 2027 Synthstrom Audible Limited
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
// Lanes ride the song batch: a job's lane writes reach the render in the block that takes the job's batch, with the
// rows the same operations changed, and publishing them holds the render off no more.

#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/clip/clip_array.h"
#include "model/clip/instrument_clip.h"
#include "model/note/row_publication.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "processing/players/player_block.h"
#include "processing/sound/sound_instrument.h"
#include "project/doc_note_row.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/param_automation.h"
#include "project/topology/ids.h"
#include "support/current_song.h"
#include "support/row_playing.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <tuple>
#include <utility>

#include "cppspec.hpp"

namespace {

namespace spec = deluge::ui::scenes::spec;
namespace modulation = deluge::modulation;
using namespace spec::row_playing;

/// The param the legs write: the synth's first patched param.
constexpr int32_t kParam = 0;

/// @return @p f's clip's patched param set.
PatchedParamSet& set_of(spec::SongFixture& f) {
	return *f.clip->paramManager.getPatchedParamSet();
}

/// @brief Writes @p value as the base of @p f's kParam and marks its set changed, as a knob turn's record write does.
void write_base(spec::SongFixture& f, int32_t value) {
	PatchedParamSet& set = set_of(f);
	{
		const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Fresh};
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
		deluge::project::set_base(*set.docForParam(kParam), set.baselineOf(kParam), value);
	}
	modulation::markLanesChanged(set);
}

/// @return The base the render plays for @p f's kParam: the played snapshot's, or none before its first.
std::optional<int32_t> played_base(spec::SongFixture& f) {
	const modulation::LaneSnapshot* played = set_of(f).played();
	return played != nullptr ? played->base_value(kParam) : std::nullopt;
}

/// @return How many notes the table the render plays for @p f's clip holds for @p row.
std::size_t played_notes(spec::SongFixture& f, const NoteRow& row) {
	const deluge::model::ClipRows* rows = deluge::model::played_rows(*f.clip);
	const std::optional<deluge::project::NoteRowId> id = row.heard_row_id();
	if (rows == nullptr || !id) {
		return 0;
	}
	for (const deluge::model::ClipRows::Entry& entry : rows->entries()) {
		if (entry.id == *id) {
			return entry.record->notes.size();
		}
	}
	return 0;
}

/// The end of a job, as the app loop's service ends it: the lanes the jobs changed, the topology, then the batch.
bool end_job(spec::SongFixture& f) {
	modulation::publishDirtyLanes(true);
	deluge::bridge::refresh_topology_if_dirty(*f.song);
	return f.song->live.rows.publish(*f.song);
}

/// @return @p f's song's session clip other than its own, and where it is listed.
std::pair<InstrumentClip*, int32_t> other_clip(spec::SongFixture& f) {
	ClipArray& clips = f.song->live.clips.session_clips;
	for (std::size_t i = 0; i < clips.size(); ++i) {
		if (clips[i] != f.clip) {
			return {static_cast<InstrumentClip*>(clips[i]), static_cast<int32_t>(i)};
		}
	}
	return {nullptr, -1};
}

/// @brief Writes @p value as the base of kParam in @p clip's patched set and marks it changed.
void write_clip_base(InstrumentClip& clip, int32_t value) {
	PatchedParamSet& set = *clip.paramManager.getPatchedParamSet();
	{
		const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Fresh};
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
		deluge::project::set_base(*set.docForParam(kParam), set.baselineOf(kParam), value);
	}
	modulation::markLanesChanged(set);
}

/// @brief Builds @p f's set's next repeat from its own lanes, for repeat @p built_for.
bool stage_repeat(spec::SongFixture& f, uint32_t built_for) {
	PatchedParamSet& set = set_of(f);
	return modulation::LanePublication::stage(
	    set, [&](modulation::LaneVisit visit) { set.forEachLane(visit); }, set.newestPublications(), built_for);
}

/// @p f's song current (its lanes installed as a load's swap installs them), and a job's batch taken: each collection
/// made since plays its first snapshot.
void settled_song(spec::SongFixture& f) {
	deluge::test::make_current(f.song);
	static_cast<void>(end_job(f));
	settled(f);
}

/// @brief Binds @p f's synth's player to @p f's clip's sets, or to none.
void bind_clip_sets(spec::SongFixture& f, bool bound) {
	deluge::players::bindTo(static_cast<SoundInstrument*>(f.clip->output)->player(),
	                        bound ? &f.clip->paramManager : nullptr, bound, {}, std::nullopt);
}

} // namespace

// clang-format off
describe lane_batch("lanes, published to the render in the song batch", ${
	it("plays an operation's lane write only once its job's batch is taken, with the rows the operation changed", _ {
		spec::SongFixture f = spec::make_synth_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		settled_song(f);
		const std::optional<int32_t> before = played_base(f);
		{
			const modulation::LaneOperation operation;
			write_base(f, 1 << 27);
			add_note(*row, 12);
		}
		const bool operation_end = played_base(f) == before;
		static_cast<void>(end_job(f));
		const bool job_end = played_base(f) == before;
		const std::size_t notes_at_job_end = played_notes(f, *row);
		start_window(f);
		expect(std::tuple{operation_end, job_end, notes_at_job_end, played_base(f), played_notes(f, *row)})
		    .to_equal(std::tuple{true, true, std::size_t{0}, std::optional<int32_t>{1 << 27}, std::size_t{1}});
		deluge::test::make_current(nullptr);
	});

	it("publishes a job's lane writes with no install in the render's reach", _ {
		spec::SongFixture f = spec::make_synth_song();
		settled_song(f);
		const uint32_t in_reach = modulation::directInstallsInReach();
		write_base(f, 1 << 26);
		static_cast<void>(end_job(f));
		start_window(f);
		expect(std::tuple{modulation::directInstallsInReach() - in_reach, played_base(f)})
		    .to_equal(std::tuple{uint32_t{0}, std::optional<int32_t>{1 << 26}});
		deluge::test::make_current(nullptr);
	});

	it("holds a job's lane writes back while the last batch is untaken, and hands them over at the next", _ {
		spec::SongFixture f = spec::make_synth_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		settled_song(f);
		add_note(*row, 12);
		static_cast<void>(end_job(f)); // a batch the render has yet to take
		write_base(f, 1 << 25);
		static_cast<void>(end_job(f)); // held back: its lanes wait
		start_window(f);
		const std::optional<int32_t> first_take = played_base(f);
		static_cast<void>(end_job(f));
		start_window(f);
		expect(std::tuple{first_take == std::optional<int32_t>{1 << 25}, played_base(f)})
		    .to_equal(std::tuple{false, std::optional<int32_t>{1 << 25}});
		deluge::test::make_current(nullptr);
	});

	it("finds every played snapshot equal to its model once a job's batch is taken", _ {
		spec::SongFixture f = spec::make_synth_song();
		settled_song(f);
		write_base(f, 1 << 24);
		static_cast<void>(end_job(f));
		start_window(f);
		expect(modulation::checkPublished(*f.song)).to_equal(0);
		deluge::test::make_current(nullptr);
	});

	it("withdraws a going collection's lanes from the batch, and hands the rest over", _ {
		spec::SongFixture f = spec::make_synth_song();
		(void)spec::add_session_synth(f, "SECOND");
		settled_song(f);
		const auto [other, index] = other_clip(f);
		InstrumentClip& second = *other;
		const uint32_t dropped = modulation::laneEntriesDropped();
		write_base(f, 1 << 23);
		write_clip_base(second, 1 << 23);
		static_cast<void>(end_job(f)); // both sets' lanes wait in the batch
		f.song->removeSessionClipLowLevel(&second, index);
		f.song->deleteClipObject(&second, false, InstrumentRemoval::NONE);
		start_window(f);
		static_cast<void>(end_job(f));
		start_window(f);
		expect(std::tuple{modulation::laneEntriesDropped() - dropped, played_base(f)})
		    .to_equal(std::tuple{uint32_t{1}, std::optional<int32_t>{1 << 23}});
		deluge::test::make_current(nullptr);
	});

	it("swaps a next repeat in only once a batch has taken it, and only for the repeat it was built for", _ {
		spec::SongFixture f = spec::make_synth_song();
		settled_song(f);
		PatchedParamSet& set = set_of(f);
		expect(stage_repeat(f, 0)).to_be_true();
		const bool before_take = modulation::LanePublication::canSwap(set, 0);
		static_cast<void>(end_job(f));
		start_window(f);
		const std::tuple taken{modulation::LanePublication::canSwap(set, 0), modulation::LanePublication::canSwap(set, 1)};
		expect(std::tuple{before_take, taken}).to_equal(std::tuple{false, std::tuple{true, false}});
		deluge::test::make_current(nullptr);
	});

	it("reclaims the snapshot a swap hands back once, before the collection next publishes", _ {
		spec::SongFixture f = spec::make_synth_song();
		settled_song(f);
		PatchedParamSet& set = set_of(f);
		expect(stage_repeat(f, 0)).to_be_true();
		static_cast<void>(end_job(f));
		start_window(f);
		const modulation::LaneSnapshot* repeat = nullptr;
		{
			const deluge::memory::RenderBlock on_render; // a loop end's swap
			modulation::LanePublication::swap(set);
			repeat = set.played();
		}
		const int32_t handed_back = modulation::stagedSnapshotsLeft(*f.song);
		write_base(f, 1 << 22);
		static_cast<void>(end_job(f));
		start_window(f);
		expect(std::tuple{handed_back, modulation::stagedSnapshotsLeft(*f.song), repeat != set.played(), played_base(f)})
		    .to_equal(std::tuple{1, 0, true, std::optional<int32_t>{1 << 22}});
		deluge::test::make_current(nullptr);
	});

	it("installs a song not yet current at once, out of the render's reach", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::test::make_current(nullptr); // as a load's song before its swap
		write_base(f, 1 << 21);
		const uint32_t in_reach = modulation::directInstallsInReach();
		uint32_t collections = 0;
		const bool installed = modulation::publishSongLanes(*f.song, collections);
		expect(std::tuple{installed, collections != 0, played_base(f), modulation::checkPublished(*f.song),
		                  modulation::directInstallsInReach() - in_reach})
		    .to_equal(std::tuple{true, true, std::optional<int32_t>{1 << 21}, 0, uint32_t{0}});
	});

	it("gives a clone its first snapshots before anything binds it", _ {
		spec::SongFixture f = spec::make_synth_song();
		settled_song(f);
		ParamManagerForTimeline clone;
		expect(clone.cloneParamCollectionsFrom(&f.clip->paramManager, false)).to_equal(Error::NONE);
		const uint32_t in_reach = modulation::directInstallsInReach();
		const bool installed = modulation::installUnreached(clone);
		const modulation::LaneSnapshot* played = clone.getPatchedParamSet()->played();
		expect(std::tuple{installed, played != nullptr && played == clone.getPatchedParamSet()->newest(),
		                  modulation::directInstallsInReach() - in_reach})
		    .to_equal(std::tuple{true, true, uint32_t{0}});
		deluge::test::make_current(nullptr);
	});

	it("installs a set a bind reaches first inside the bind's hold, in place of the lanes its batch held", _ {
		spec::SongFixture f = spec::make_synth_song();
		settled_song(f);
		bind_clip_sets(f, false); // the render reaches its sets no more
		write_base(f, 1 << 20);
		static_cast<void>(end_job(f)); // its lanes wait in a batch the render has yet to take
		const uint32_t in_reach = modulation::directInstallsInReach();
		bind_clip_sets(f, true);
		const std::optional<int32_t> at_bind = played_base(f);
		start_window(f);
		expect(std::tuple{at_bind, played_base(f), modulation::checkPublished(*f.song),
		                  modulation::directInstallsInReach() - in_reach})
		    .to_equal(std::tuple{std::optional<int32_t>{1 << 20}, std::optional<int32_t>{1 << 20}, 0, uint32_t{0}});
		deluge::test::make_current(nullptr);
	});

	it("leaves a set the render reaches already to the batch, when its player binds again", _ {
		spec::SongFixture f = spec::make_synth_song();
		settled_song(f);
		bind_clip_sets(f, true);
		const std::optional<int32_t> before = played_base(f);
		write_base(f, 1 << 19);
		static_cast<void>(end_job(f));
		bind_clip_sets(f, true);
		const std::optional<int32_t> at_bind = played_base(f);
		start_window(f);
		expect(std::tuple{at_bind == before, played_base(f)}).to_equal(std::tuple{true, std::optional<int32_t>{1 << 19}});
		deluge::test::make_current(nullptr);
	});
});
// clang-format on

CPPSPEC_SPEC(lane_batch)
