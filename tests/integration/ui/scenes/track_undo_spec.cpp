/// @file
/// @brief A new track and a deleted track are undo steps: the arranger's new track and its delete, the session's new
///        clip on its new track and the delete of a track's last clip (one step for each pair), undone and redone; the
///        output a step takes off the list waits parked, held by the step. On `tests/fixtures/card-preset-load.card`.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/clip/unlisted_clips.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/edits/track_edits.h"
#include "model/instrument/instrument.h"
#include "model/output.h"
#include "model/song/clip_iterators.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "ports/session_edits.h"
#include "ports/track_edits.h"
#include "processing/audio_output.h"
#include "project/arrangement.h"
#include "project/clip_address.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "project/track_kind.h"
#include "storage/document_format.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/track_edits.h"

#include "support/arranger_rig.h"
#include "support/param_store_digest.h"
#include "support/preset_card.h"
#include "support/session_rig.h"
#include "support/session_song.h"
#include "support/song_fixture.h"
#include "support/song_load.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

import deluge.serialization.value;

namespace ss = deluge::ui::test::session;
namespace ar = deluge::ui::test::arranger;
using deluge::project::TrackId;
using deluge::project::TrackKind;
using deluge::ui::scenes::bind::ClipPlace;
using deluge::ui::scenes::bind::EditRefusal;

namespace {

/// @return The song's listed outputs, in order.
std::vector<Output*> listed() {
	std::vector<Output*> out;
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		out.push_back(output);
	}
	return out;
}

/// @return The session's clips, in order.
std::vector<Clip*> session_clips() {
	std::vector<Clip*> out;
	for (Clip* clip : currentSong->live.clips.session_clips) {
		out.push_back(clip);
	}
	return out;
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// @return The output the arranger's new track at @p place made, once its preset landed; null when none did.
Output* create_at(int32_t place) {
	const auto made = deluge::ports::track_edits().create_track(place);
	if (made || made.error() != EditRefusal::Pending) {
		return nullptr;
	}
	ar::settle_loads();
	const std::vector<Output*> now = listed();
	return place < std::ssize(now) ? now[place] : nullptr;
}

/// @return The first session clip on a MIDI track, or null.
Clip* first_midi_clip() {
	for (Clip* clip : currentSong->live.clips.session_clips) {
		if (clip->output != nullptr && clip->output->type == OutputType::MIDI_OUT) {
			return clip;
		}
	}
	return nullptr;
}

/// @return The names of @p song's listed outputs, in order.
std::vector<std::string> names(Song& song) {
	std::vector<std::string> out;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		out.emplace_back(output->name);
	}
	return out;
}

/// @return The ids of @p song's listed outputs, in order.
std::vector<uint32_t> ids(Song& song) {
	std::vector<uint32_t> out;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		out.push_back(output->id().value_or(0));
	}
	return out;
}

/// @return The first listed audio output, or null.
AudioOutput* first_audio() {
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == OutputType::AUDIO) {
			return static_cast<AudioOutput*>(output);
		}
	}
	return nullptr;
}

/// @return The first session clip whose track has no other clip and no arrangement instance, or null.
Clip* lone_session_clip() {
	for (Clip* clip : currentSong->live.clips.session_clips) {
		bool alone = !clip->output->clipHasInstance(*currentSong, clip);
		for (Clip* other : AllClips::everywhere(currentSong)) {
			alone = alone && (other == clip || other->output != clip->output);
		}
		if (alone) {
			return clip;
		}
	}
	return nullptr;
}

/// @brief An arranger song with a new track at place 2 and no history; its output, or null.
Output* made_track() {
	deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
	Output* made = create_at(2);
	actionLogger.deleteAllLogs();
	return made;
}

/// @return The topology's track ids, in the song's order.
std::vector<uint32_t> order() {
	std::vector<uint32_t> out;
	for (const deluge::project::Track& track : currentSong->project.topology.tracks()) {
		out.push_back(std::to_underlying(track.id));
	}
	return out;
}

/// @brief @p track held and turned @p turns detents of @p direction, as the arranger moves a held track: a place a
///        detent while it can move, the rows scrolling as far as it moved, then let go.
/// @return How many places it moved.
int32_t hold_and_turn(TrackId track, int8_t direction, int32_t turns) {
	deluge::ui::scenes::bind::TrackEdits& tracks = deluge::ports::track_edits();
	int32_t moved = 0;
	for (int32_t turn = 0; turn < turns && tracks.move_track(track, direction); ++turn) {
		currentSong->persistentView.arrangementYScroll += direction;
		tracks.track_moves_scrolled(track);
		++moved;
	}
	tracks.end_track_moves(track);
	return moved;
}

/// @return @p ids with the one at @p from moved to @p to.
std::vector<uint32_t> moved(std::vector<uint32_t> ids, std::size_t from, std::size_t to) {
	const uint32_t id = ids[from];
	ids.erase(ids.begin() + static_cast<std::ptrdiff_t>(from));
	ids.insert(ids.begin() + static_cast<std::ptrdiff_t>(to), id);
	return ids;
}

/// @return The arranger's delete of @p output's track went through.
bool delete_track(Output& output) {
	return deluge::ports::track_edits().delete_track(TrackId{output.id().value_or(0)}).has_value();
}

} // namespace

// clang-format off
describe track_undo("a new track, an undo step", $ {
	deluge::ui::scenes::spec::write_load_presets();

	it("undoes an arranger track create and the track list is as it was", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		const std::vector<Output*> before = listed();
		Output* made = create_at(2);
		expect(made).not_().to_be_null();
		expect(ar::undo_depth()).to_equal(1);
		expect(undo()).to_equal(true);
		expect(listed()).to_equal(before);
		if (made == nullptr) {
			return;
		}
		const TrackId id{made->id().value_or(0)};
		expect(currentSong->live.parked.find(id)).to_equal(made);
		expect(currentSong->live.parked.held(*made)).to_be_true();
	});

	it("redoes it and the same output is listed at its place", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		Output* made = create_at(2);
		const std::vector<Output*> after = listed();
		expect(undo()).to_equal(true);
		expect(redo()).to_equal(true);
		expect(listed()).to_equal(after);
		expect(listed()[2]).to_equal(made);
	});

	it("undoes a session new MIDI clip and its track as one step", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		actionLogger.deleteAllLogs();
		const std::vector<Output*> outputs = listed();
		const std::vector<Clip*> clips = session_clips();
		const auto made = deluge::ports::session_edits().create_clip(TrackKind::MIDI_OUT, ClipPlace{.row = 8});
		expect(made.has_value()).to_equal(true);
		const std::vector<Output*> made_outputs = listed();
		const std::vector<Clip*> made_clips = session_clips();
		expect(made_outputs.size()).to_equal(outputs.size() + 1);
		expect(ss::undo_steps()).to_equal(1);
		expect(undo()).to_equal(true);
		expect(listed()).to_equal(outputs);
		expect(session_clips()).to_equal(clips);
		expect(redo()).to_equal(true);
		expect(listed()).to_equal(made_outputs);
		expect(session_clips()).to_equal(made_clips);
	});

	it("undoes a session new audio clip and its track as one step", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		actionLogger.deleteAllLogs();
		const std::vector<Output*> outputs = listed();
		const std::vector<Clip*> clips = session_clips();
		const auto made = deluge::ports::session_edits().create_clip(TrackKind::AUDIO, ClipPlace{.row = 8});
		expect(made.has_value()).to_equal(true);
		const std::vector<Output*> made_outputs = listed();
		expect(made_outputs.size()).to_equal(outputs.size() + 1);
		expect(ss::undo_steps()).to_equal(1);
		expect(undo()).to_equal(true);
		expect(listed()).to_equal(outputs);
		expect(session_clips()).to_equal(clips);
		expect(redo()).to_equal(true);
		expect(listed()).to_equal(made_outputs);
	});

	it("undoes a grid clone onto a new track as one step", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		actionLogger.deleteAllLogs();
		Clip* source = first_midi_clip();
		expect(source).not_().to_be_null();
		if (source == nullptr) {
			return;
		}
		const std::vector<Output*> outputs = listed();
		const std::vector<Clip*> clips = session_clips();
		const auto made = deluge::ports::session_edits().clone_clip(
		    deluge::project::ClipAddress{.clip_id = source->id()}, ClipPlace{.section = 1});
		expect(made.has_value()).to_equal(true);
		expect(listed().size()).to_equal(outputs.size() + 1);
		expect(ss::undo_steps()).to_equal(1);
		expect(undo()).to_equal(true);
		expect(listed()).to_equal(outputs);
		expect(session_clips()).to_equal(clips);
	});

	it("undoes a setting step on a new track, then the create", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		const std::vector<Output*> before = listed();
		Output* made = create_at(2);
		expect(made).not_().to_be_null();
		if (made == nullptr) {
			return;
		}
		deluge::edits::trackSettingFor(
		    *made, "name", deluge::serialization::Value::make_text("RENAMED"),
		    deluge::edits::StepOpening{.type = ActionType::MISC, .addition = ActionAddition::NOT_ALLOWED});
		expect(ar::undo_depth()).to_equal(2);
		expect(undo()).to_equal(true);
		expect(undo()).to_equal(true);
		expect(listed()).to_equal(before);
		expect(redo()).to_equal(true);
		expect(redo()).to_equal(true);
		expect(listed()[2]).to_equal(made);
		expect(made->name).to_equal(std::string{"RENAMED"});
	});

	it("undoes and redoes a track made at the top with the arrangement's scroll as the gesture left it", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		int32_t& scroll = currentSong->persistentView.arrangementYScroll;
		const int32_t before = scroll;
		Output* made = create_at(0);
		expect(made).not_().to_be_null();
		const int32_t after = scroll;
		expect(after).to_equal(before + 1);
		expect(actionLogger.revert(BEFORE, false, true)).to_equal(true); // BACK: the view goes back too
		expect(scroll).to_equal(before);
		expect(actionLogger.revert(AFTER, false, true)).to_equal(true);
		expect(scroll).to_equal(after);
		if (made == nullptr) {
			return;
		}
		actionLogger.deleteAllLogs();
		const int32_t kept = scroll;
		expect(delete_track(*made)).to_equal(true);
		const int32_t left = scroll;
		expect(actionLogger.revert(BEFORE, false, true)).to_equal(true); // BACK: the view goes back too
		expect(scroll).to_equal(kept);
		expect(actionLogger.revert(AFTER, false, true)).to_equal(true);
		expect(scroll).to_equal(left);
	});

	it("undoes a held track moved up the order three detents in one step, stopping at the end", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		const std::vector<uint32_t> before = order();
		const std::size_t last = before.size() - 1;
		expect(hold_and_turn(ar::track(static_cast<int32_t>(last - 2)), 1, 3)).to_equal(2);
		const std::vector<uint32_t> after = moved(before, last - 2, last);
		expect(order()).to_equal(after);
		expect(ids(*currentSong)).to_equal(after);
		expect(ar::undo_depth()).to_equal(1);
		expect(actionLogger.revert(BEFORE, false, true)).to_equal(true);
		expect(order()).to_equal(before);
		expect(ids(*currentSong)).to_equal(before);
	});

	it("redoes the held track's moves", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		const std::vector<uint32_t> before = order();
		const std::size_t last = before.size() - 1;
		expect(hold_and_turn(ar::track(static_cast<int32_t>(last - 2)), 1, 3)).to_equal(2);
		expect(actionLogger.revert(BEFORE, false, true)).to_equal(true);
		expect(actionLogger.revert(AFTER, false, true)).to_equal(true);
		const std::vector<uint32_t> after = moved(before, last - 2, last);
		expect(order()).to_equal(after);
		expect(ids(*currentSong)).to_equal(after);
	});

	it("makes a second hold of the same track a step of its own", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		const TrackId held = ar::track(1);
		expect(hold_and_turn(held, 1, 1)).to_equal(1);
		const std::vector<uint32_t> first = order();
		expect(hold_and_turn(held, 1, 1)).to_equal(1);
		expect(ar::undo_depth()).to_equal(2);
		expect(undo()).to_equal(true);
		expect(order()).to_equal(first);
		expect(ids(*currentSong)).to_equal(first);
	});

	it("brings the arrangement's scroll back on undo, and the turns' scroll on redo", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		int32_t& scroll = currentSong->persistentView.arrangementYScroll;
		const int32_t before = scroll;
		expect(hold_and_turn(ar::track(1), 1, 3)).to_equal(3);
		const int32_t after = scroll;
		expect(after).to_equal(before + 3);
		expect(actionLogger.revert(BEFORE, false, true)).to_equal(true); // BACK: the view goes back too
		expect(scroll).to_equal(before);
		expect(actionLogger.revert(AFTER, false, true)).to_equal(true);
		expect(scroll).to_equal(after);
	});

	it("keeps an older step through a move: undoing both takes the new track away and the order back", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		const std::vector<uint32_t> before = order();
		Output* made = create_at(2);
		expect(made).not_().to_be_null();
		if (made == nullptr) {
			return;
		}
		expect(hold_and_turn(TrackId{made->id().value_or(0)}, 1, 1)).to_equal(1);
		expect(ar::undo_depth()).to_equal(2);
		expect(undo()).to_equal(true);
		expect(undo()).to_equal(true);
		expect(order()).to_equal(before);
		expect(ids(*currentSong)).to_equal(before);
	});

	it("makes a hold's moves one step", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		const std::vector<uint32_t> before = order();
		expect(hold_and_turn(ar::track(0), 1, 2)).to_equal(2);
		expect(ar::undo_depth()).to_equal(1);
		expect(undo()).to_equal(true);
		expect(order()).to_equal(before);
	});

	it("makes a hold's moves after another gesture's step a step of their own", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		deluge::ui::scenes::bind::TrackEdits& tracks = deluge::ports::track_edits();
		const TrackId held = ar::track(0);
		expect(tracks.move_track(held, 1)).to_equal(true);
		const std::vector<uint32_t> first = order();
		Output* made = create_at(0);
		expect(made).not_().to_be_null();
		const std::vector<uint32_t> made_order = order();
		expect(tracks.move_track(held, 1)).to_equal(true);
		tracks.end_track_moves(held);
		expect(ar::undo_depth()).to_equal(3);
		expect(undo()).to_equal(true);
		expect(order()).to_equal(made_order);
		expect(undo()).to_equal(true);
		expect(order()).to_equal(first);
	});

	it("makes the next hold's moves a step of its own once released", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		expect(hold_and_turn(ar::track(0), 1, 1)).to_equal(1);
		const std::vector<uint32_t> first = order();
		expect(hold_and_turn(ar::track(2), -1, 1)).to_equal(1);
		expect(ar::undo_depth()).to_equal(2);
		expect(undo()).to_equal(true);
		expect(order()).to_equal(first);
	});

	it("takes the arranger back to its scroll before a hold's first move", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		int32_t& scroll = currentSong->persistentView.arrangementYScroll;
		scroll += 2; // a scroll of the hold's own, not the song's first
		const int32_t before = scroll;
		expect(hold_and_turn(ar::track(1), 1, 2)).to_equal(2);
		expect(actionLogger.revert(BEFORE, false, true)).to_equal(true);
		expect(scroll).to_equal(before);
	});

	it("keeps the scroll of a hold's last move for its redo", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		int32_t& scroll = currentSong->persistentView.arrangementYScroll;
		expect(hold_and_turn(ar::track(1), 1, 2)).to_equal(2);
		const int32_t after = scroll;
		expect(actionLogger.revert(BEFORE, false, true)).to_equal(true);
		expect(actionLogger.revert(AFTER, false, true)).to_equal(true);
		expect(scroll).to_equal(after);
	});

	it("undoes an arranger track delete and the track is back at its place", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		Output* made = made_track();
		expect(made).not_().to_be_null();
		if (made == nullptr) {
			return;
		}
		const std::vector<Output*> before = listed();
		const std::string name{made->name};
		expect(delete_track(*made)).to_equal(true);
		expect(listed().size()).to_equal(before.size() - 1);
		expect(ar::undo_depth()).to_equal(1);
		const Action* step = actionLogger.firstAction[BEFORE];
		expect(step != nullptr ? step->type : ActionType::MISC).to_equal(ActionType::TRACK_EDIT);
		expect(undo()).to_equal(true);
		expect(listed()).to_equal(before);
		expect(listed()[2]).to_equal(made);
		expect(std::string{made->name}).to_equal(name);
	});

	it("redoes it and the output is parked again", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		Output* made = made_track();
		expect(made).not_().to_be_null();
		if (made == nullptr) {
			return;
		}
		expect(delete_track(*made)).to_equal(true);
		const std::vector<Output*> after = listed();
		expect(undo()).to_equal(true);
		expect(redo()).to_equal(true);
		expect(listed()).to_equal(after);
		const TrackId id{made->id().value_or(0)};
		expect(currentSong->live.parked.find(id)).to_equal(made);
		expect(currentSong->live.parked.held(*made)).to_be_true();
	});

	it("undoes deleting a session track's last clip: the clip and the track come back as one step", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		actionLogger.deleteAllLogs();
		Clip* clip = lone_session_clip();
		expect(clip).not_().to_be_null();
		if (clip == nullptr) {
			return;
		}
		Output* output = clip->output;
		const std::vector<Output*> outputs = listed();
		const std::vector<Clip*> clips = session_clips();
		const auto deleted =
		    deluge::ports::session_edits().delete_clip(deluge::project::ClipAddress{.clip_id = clip->id()});
		expect(deleted.has_value()).to_equal(true);
		expect(listed().size()).to_equal(outputs.size() - 1);
		expect(ss::undo_steps()).to_equal(1);
		expect(undo()).to_equal(true);
		expect(listed()).to_equal(outputs);
		expect(session_clips()).to_equal(clips);
		expect(clip->output).to_equal(output);
	});

	it("undoes a delete of a track an audio track records from, and it records from it again", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		Output* made = made_track();
		AudioOutput* audio = first_audio();
		expect(made).not_().to_be_null();
		expect(audio).not_().to_be_null();
		if (made == nullptr || audio == nullptr) {
			return;
		}
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load}; // the song as given
			audio->setOutputRecordingFrom(made);
		}
		expect(audio->getOutputRecordingFrom()).to_equal(made);
		expect(delete_track(*made)).to_equal(true);
		expect(audio->getOutputRecordingFrom()).to_be_null();
		expect(undo()).to_equal(true);
		expect(audio->getOutputRecordingFrom()).to_equal(made);
		expect(redo()).to_equal(true);
		expect(audio->getOutputRecordingFrom()).to_be_null();
	});

	it("gives a deleted sampler's monitoring back to the track it records from, and takes it again on undo", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		Output* made = made_track();
		AudioOutput* sampler = currentSong->createNewAudioOutput(nullptr, false);
		expect(made).not_().to_be_null();
		expect(sampler).not_().to_be_null();
		if (made == nullptr || sampler == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::CreateTrack create{deluge::edits::park_new_output(*currentSong, *sampler), 1};
		expect(deluge::edits::apply(ctx, create, nullptr)).to_equal(Error::NONE);
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load}; // the song as given
			sampler->setInputChannel(AudioInputChannel::SPECIFIC_OUTPUT);
			sampler->setOutputRecordingFrom(made);
			sampler->setMode(AudioOutputMode::sampler);
		}
		actionLogger.deleteAllLogs();
		expect(made->shouldRenderInSong()).to_be_false(); // the sampler renders it, monitoring
		expect(delete_track(*sampler)).to_equal(true);
		expect(made->shouldRenderInSong()).to_be_true();
		expect(undo()).to_equal(true);
		expect(sampler->getOutputRecordingFrom()).to_equal(made);
		expect(made->shouldRenderInSong()).to_be_false();
		expect(redo()).to_equal(true);
		expect(made->shouldRenderInSong()).to_be_true();
	});

	it("saves with a deleted track held: the file has no such track, and reloads with the others", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		actionLogger.deleteAllLogs();
		Clip* clip = lone_session_clip();
		expect(clip).not_().to_be_null();
		if (clip == nullptr) {
			return;
		}
		Output* output = clip->output;
		deluge::ui::scenes::spec::seed_session_macro(
		    *currentSong, 0, {.kind = deluge::project::SessionMacroKind::OUTPUT_CYCLE, .output_id = output->id()});
		const auto deleted =
		    deluge::ports::session_edits().delete_clip(deluge::project::ClipAddress{.clip_id = clip->id()});
		expect(deleted.has_value()).to_equal(true);
		expect(currentSong->live.parked.held(*output)).to_be_true();
		const std::vector<std::string> kept = names(*currentSong);
		const std::vector<uint32_t> kept_ids = ids(*currentSong);
		const std::string text = deluge::ui::scenes::spec::saved_json(*currentSong);
		Song* again = deluge::ui::scenes::spec::load_song(text, deluge::storage::DocumentFormat::JSON);
		expect(again).not_().to_be_null();
		if (again == nullptr) {
			return;
		}
		expect(names(*again)).to_equal(kept);
		expect(ids(*again)).to_equal(kept_ids);
		// The macro named a track the file has not: it is no macro, as a dead pad no step could clear would be
		expect(again->project.session_macros.get()->slots[0].kind).to_equal(deluge::project::SessionMacroKind::NO_MACRO);
	});

	it("clears the session macros naming a deleted track in its step, and its undo puts them back", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		Output* made = made_track();
		expect(made).not_().to_be_null();
		if (made == nullptr || made->type == OutputType::AUDIO || made->type == OutputType::CV) {
			return;
		}
		static_cast<Instrument*>(made)->editedByUser = false;
		deluge::ui::scenes::spec::seed_session_macro(
		    *currentSong, 0, {.kind = deluge::project::SessionMacroKind::OUTPUT_CYCLE, .output_id = made->id()});
		const auto macro = [] { return currentSong->project.session_macros.get()->slots[0]; };
		expect(delete_track(*made)).to_equal(true);
		expect(macro().kind).to_equal(deluge::project::SessionMacroKind::NO_MACRO);
		expect(undo()).to_equal(true);
		expect(macro().kind).to_equal(deluge::project::SessionMacroKind::OUTPUT_CYCLE);
		expect(macro().output_id).to_equal(made->id());
		expect(redo()).to_equal(true);
		expect(macro().kind).to_equal(deluge::project::SessionMacroKind::NO_MACRO);
	});

	it("undoes deleting a clip whose track keeps another: its param manager and lanes come back, and go with the redo", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		actionLogger.deleteAllLogs();
		Clip* clip = nullptr;
		for (Clip* candidate : currentSong->live.clips.session_clips) {
			for (Clip* other : currentSong->live.clips.session_clips) {
				if (clip == nullptr && other != candidate && other->output == candidate->output) {
					clip = candidate;
				}
			}
		}
		expect(clip).not_().to_be_null();
		if (clip == nullptr) {
			return;
		}
		const std::string before = deluge::ui::scenes::spec::param_store_digest(currentSong->project);
		const auto deleted =
		    deluge::ports::session_edits().delete_clip(deluge::project::ClipAddress{.clip_id = clip->id()});
		expect(deleted.has_value()).to_equal(true);
		expect(ss::undo_steps()).to_equal(1);
		const std::string after = deluge::ui::scenes::spec::param_store_digest(currentSong->project);
		expect(undo()).to_equal(true);
		expect(deluge::ui::scenes::spec::param_store_digest(currentSong->project)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(deluge::ui::scenes::spec::param_store_digest(currentSong->project)).to_equal(after);
	});

	it("lets go of a deleted clip the budget drops as a lifetime write, which no step holds", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		actionLogger.deleteAllLogs();
		std::vector<Clip*> doomed;
		for (Clip* candidate : currentSong->live.clips.session_clips) {
			for (Clip* other : currentSong->live.clips.session_clips) {
				if (doomed.size() < 2 && other != candidate && other->output == candidate->output
				    && std::ranges::find(doomed, other) == doomed.end()) {
					doomed.push_back(candidate);
					break;
				}
			}
		}
		expect(doomed.size()).to_equal(2UZ);
		if (doomed.size() != 2) {
			return;
		}
		const uint32_t first = doomed[0]->id();
		for (Clip* clip : doomed) {
			(void)deluge::ports::session_edits().delete_clip(deluge::project::ClipAddress{.clip_id = clip->id()});
			actionLogger.closeAction(ActionType::MISC);
		}
		expect(ss::undo_steps()).to_equal(2);
		deluge::project::reset_unscoped_record_writes();
		deluge::project::reset_unheld_record_edits();
		actionLogger.set_budget_for_test(1); // the newest step kept, the first delete's dropped
		actionLogger.enforce_budget();
		actionLogger.reset_budget_for_test();
		expect(std::tuple{ss::undo_steps(), currentSong->live.unlisted_clips.holds(deluge::project::ClipId{first}),
		                  deluge::project::unscoped_record_writes(), deluge::project::unheld_record_edits()})
		    .to_equal(std::tuple{int32_t{1}, false, uint32_t{0}, uint32_t{0}});
		actionLogger.deleteAllLogs();
	});
});
// clang-format on

CPPSPEC_SPEC(track_undo)
