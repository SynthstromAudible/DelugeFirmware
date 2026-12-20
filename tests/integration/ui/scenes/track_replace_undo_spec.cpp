/// @file
/// @brief A replaced track: its own state (colour, default velocity, arranger mute, solo and arm, Track Link) moves to
///        its new instrument record to record, and every output, parked ones too, follows its record.

#include "definitions_cxx.hpp"
#include "model/edits/edit.h"
#include "model/edits/record_projection.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/project_bridge/param_held.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "processing/sound/sound_instrument.h"
#include "project/capture_stores.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/version_capture.h"
#include "storage/storage_manager.h"

#include "support/song_fixture.h"
#include "support/track_digests.h"

#include <cstdint>
#include <optional>
#include <string>
#include <tuple>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace spec = deluge::ui::scenes::spec;
using deluge::project::TrackId;

namespace {

/// @return A blank synth, made as a preset load makes one, with its params held for its first clip.
Instrument* fresh_synth() {
	ParamManagerForTimeline params;
	Instrument* fresh = StorageManager::createNewInstrument(OutputType::SYNTH, &params);
	if (fresh == nullptr) {
		return nullptr;
	}
	static_cast<SoundInstrument*>(fresh)->setupAsBlankSynth(&params, false);
	deluge::bridge::hold_params(*fresh, nullptr, &params, true);
	return fresh;
}

/// @brief Gives @p output a state of its own that is the track's: a colour, a default velocity, muted and armed in the
///        arranger, and Track Link on; marks it edited, so a replace parks it.
void give_track_state(Instrument& output) {
	const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
	output.setColour(40);
	output.setDefaultVelocity(99);
	output.mutedInArrangementMode = true;
	output.armedForRecording = true;
	output.seedDocOutputIdentity();
	if (output.doc() != nullptr) {
		output.writeDoc()->track_link = true;
	}
	output.editedByUser = true;
}

/// @return @p f, its synth playing its clip as a song's own does (the fixture leaves it with no active clip).
spec::SongFixture& with_active_clip(spec::SongFixture& f) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip));
	return f;
}

} // namespace

// clang-format off
describe track_replace_undo("a replaced track's state and its undo", ${
	it("a replace hands the track's state over, and the old instrument's record keeps nothing", _ {
		spec::SongFixture made = spec::make_synth_song();
		spec::SongFixture& f = with_active_clip(made);
		const uint32_t old_id = f.instrument->id().value_or(0);
		give_track_state(*f.instrument);
		Instrument* fresh = fresh_synth();
		expect(fresh != nullptr ? 1 : 0).to_equal(1);
		if (fresh == nullptr) {
			return;
		}
		f.song->replaceInstrument(f.instrument, fresh);
		const uint32_t new_id = fresh->id().value_or(0);
		expect(spec::track_state_digest(*f.song, new_id))
		    .to_equal(std::string{fresh->name} + " colour=40 muted=true solo=false armed=true link=true velocity=99 input=255/255");
		const deluge::project::DocOutput* old_record = f.song->project.output_structure.find(old_id);
		expect(old_record != nullptr ? std::tuple{old_record->identity->colour, old_record->arrangement->muted_in_arrangement,
		                                          old_record->arrangement->armed_for_recording, old_record->track_link}
		                             : std::tuple{int16_t{-1}, true, true, true})
		    .to_equal(std::tuple{int16_t{0}, false, false, false});
		spec::make_current(nullptr);
	});

	it("a parked output's restored record reaches its fields", _ {
		spec::SongFixture made = spec::make_synth_song();
		spec::SongFixture& f = with_active_clip(made);
		const uint32_t old_id = f.instrument->id().value_or(0);
		give_track_state(*f.instrument);
		const deluge::project::Shared<deluge::project::DocOutput> before =
		    deluge::project::OutputRecords::live(f.song->project, old_id);
		Instrument* fresh = fresh_synth();
		if (fresh == nullptr) {
			return;
		}
		f.song->replaceInstrument(f.instrument, fresh);
		expect(f.song->live.parked.find(TrackId{old_id}) != nullptr ? 1 : 0).to_equal(1);
		deluge::project::CapturedVersions restored;
		restored.of<deluge::project::OutputRecords>().push_back(
		    {.key = old_id, .before = deluge::project::OutputRecords::live(f.song->project, old_id), .after = before});
		{
			const deluge::project::LaneWriteScope undo{deluge::project::LaneWrite::Undo};
			deluge::edits::Context ctx{*f.song, f.song->project};
			deluge::edits::restore_and_follow(ctx, restored);
		}
		expect(spec::track_state_digest(*f.song, old_id))
		    .to_equal(std::string{f.instrument->name} + " colour=40 muted=true solo=false armed=true link=true velocity=99 input=255/255");
		spec::make_current(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(track_replace_undo_spec, track_replace_undo)
