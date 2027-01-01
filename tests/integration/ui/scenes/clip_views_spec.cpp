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
// A clip's view as the render reads it (model/clip/clip_view.h): given before the render can reach the clip, and
// changed only by a take.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/channel/instance_copy.h"
#include "model/channel/recording_changes.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_view.h"
#include "model/clip/clip_writes.h"
#include "model/edits/clip_length.h"
#include "model/edits/edit.h"
#include "model/model_stack.h"
#include "model/note/row_publication.h"
#include "model/song/song.h"
#include "modulation/params/staged_repeat.h"
#include "playback/playback_handler.h"
#include "plugin/types/voice_priority.h"
#include "project/capture_stores.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/launch_style.h"
#include "project/topology/ids.h"
#include "support/session_song.h"
#include "support/song_fixture.h"
#include "ui/scenes/root_kinds.h"
#include "util/render_model_writes.h"

#include <cstdint>
#include <tuple>

#include "cppspec.hpp"

namespace {

namespace spec = deluge::ui::scenes::spec;
namespace ss = deluge::ui::test::session;
using deluge::model::ClipView;

/// @brief The eight-clip song, made current, and its audio clip.
struct ViewsSong {
	spec::SongFixture f;
	AudioClip* audio{nullptr};

	ViewsSong() {
		ss::build_song(f, ss::SongKind::EightClips);
		for (Clip* clip : f.song->live.clips.session_clips) {
			if (clip->type == ClipType::AUDIO) {
				audio = static_cast<AudioClip*>(clip);
			}
		}
	}
};

/// A synth song made current with the session view up and no history: torn down in reverse.
struct UndoSong {
	spec::SongFixture f{spec::make_synth_song()};
	Song* saved = currentSong;
	UndoSong() {
		spec::make_current(f.song);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		deluge::channel::forget_recording_changes_of(*f.song);
		actionLogger.deleteAllLogs();
	}
	~UndoSong() {
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
		spec::make_current(saved);
	}
	UndoSong(const UndoSong&) = delete;
	UndoSong& operator=(const UndoSong&) = delete;
	UndoSong(UndoSong&&) = delete;
	UndoSong& operator=(UndoSong&&) = delete;
};

/// Sets @p clip's length as the clip-length gesture does, a step of its own.
Error set_length(Song& song, Clip& clip, uint32_t length) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetClipLength edit{{clip.id()}, length};
	return deluge::edits::apply_clip_length(ctx, edit, deluge::project::ClipId{clip.id()}, length);
}

/// What the render reads of a clip through its accessors: its loop length, section and launch style.
using Read = std::tuple<int32_t, uint8_t, deluge::project::LaunchStyle>;

/// @return @p clip's values as the render reads them through its accessors.
Read render_read(const Clip& clip) {
	const deluge::memory::RenderBlock on_render;
	return {clip.loopLength(), clip.section(), clip.launchStyle()};
}

/// @return @p clip's view as the render reads it.
ClipView render_view(const Clip& clip) {
	const deluge::memory::RenderBlock on_render;
	return clip.played_view();
}

/// @return A clone of @p clip, unlisted, as a take or an overdub is made.
Clip* clone_of(Song& song, Clip& clip) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, &song, &clip);
	static_cast<void>(clip.clone(stack, false));
	return static_cast<Clip*>(stack->getTimelineCounter());
}

} // namespace

// clang-format off
describe clip_views("model::ClipView: a clip's view, as the render reads it", $ {
	it("gives a clip the view of its records as it is listed", _ {
		ViewsSong s;
		Clip& clip = *s.f.song->live.clips.session_clips[0];
		clip.setLoopLength(clip.loopLength() + 96); // written while listed: the render keeps its view until a take
		const ClipView kept = render_view(clip);
		ClipArray list;
		static_cast<void>(list.insertClipAt(&clip, 0)); // listed again: the render may reach it as it stands
		const ClipView listed = render_view(clip);
		const std::tuple got{kept == deluge::model::view_of(clip), listed == deluge::model::view_of(clip)};
		expect(got).to_equal(std::tuple{false, true});
	});

	it("gives an audio clip's view its record's attack and voice priority", _ {
		ViewsSong s;
		const ClipView view = render_view(*s.audio);
		expect(std::tuple{view.attack, view.voice_priority})
		    .to_equal(std::tuple{s.audio->attack(), s.audio->voicePriority()});
	});

	it("keeps the view a clip was listed with until a take, its record written since", _ {
		ViewsSong s;
		Clip& clip = *s.f.song->live.clips.session_clips[0];
		const int32_t listed = render_view(clip).loop_length;
		clip.setLoopLength(listed * 2);
		expect(render_view(clip).loop_length).to_equal(listed);
	});

	it("carries a loop length written since the clip's listing into the render's view at the take", _ {
		ViewsSong s;
		Clip& clip = *s.f.song->live.clips.session_clips[0];
		const int32_t doubled = clip.loopLength() * 2;
		clip.setLoopLength(doubled);
		s.f.song->live.rows.settle(*s.f.song);
		const ClipView view = render_view(clip);
		expect(std::tuple{view.loop_length, view == deluge::model::view_of(clip)}).to_equal(std::tuple{doubled, true});
	});

	it("carries an audio clip's attack and voice priority written since its listing into its view at the take", _ {
		ViewsSong s;
		const int32_t attack = s.audio->attack() + 1000;
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			s.audio->setAttack(attack);
			s.audio->setVoicePriority(deluge::plugin::VoicePriority::High);
		}
		s.f.song->live.rows.settle(*s.f.song);
		const ClipView view = render_view(*s.audio);
		expect(std::tuple{view.attack, view.voice_priority})
		    .to_equal(std::tuple{attack, deluge::plugin::VoicePriority::High});
	});

	it("carries the length an undo restores into the render's view at the take", _ {
		UndoSong u;
		Clip& clip = *u.f.clip;
		const int32_t length = clip.loopLength();
		u.f.song->live.rows.settle(*u.f.song);
		const Error set = set_length(*u.f.song, clip, static_cast<uint32_t>(length / 2));
		u.f.song->live.rows.settle(*u.f.song);
		const int32_t halved = render_view(clip).loop_length;
		const bool undone = actionLogger.revert(BEFORE, false, false);
		u.f.song->live.rows.settle(*u.f.song);
		expect(std::tuple{set, halved, undone, render_view(clip).loop_length})
		    .to_equal(std::tuple{Error::NONE, length / 2, true, length});
	});

	it("carries again at the next pass the views of a batch withdrawn for a clip that goes", _ {
		ViewsSong s;
		Clip& going = *s.f.song->live.clips.session_clips[0];
		Clip& staying = *s.f.song->live.clips.session_clips[1];
		going.setLoopLength(going.loopLength() * 2);
		const int32_t doubled = staying.loopLength() * 2;
		staying.setLoopLength(doubled);
		const bool published = s.f.song->live.rows.publish(*s.f.song);
		s.f.song->live.rows.gone(going); // withdrawn: the render takes nothing of it
		const int32_t withdrawn = render_view(staying).loop_length;
		s.f.song->live.rows.settle(*s.f.song);
		expect(std::tuple{published, withdrawn, render_view(staying).loop_length})
		    .to_equal(std::tuple{true, doubled / 2, doubled});
	});

	it("reads on the render a clip's loop length, section and launch style from its view, until the take", _ {
		ViewsSong s;
		Clip& clip = *s.f.song->live.clips.session_clips[0];
		const Read listed = render_read(clip);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			clip.setLoopLength(clip.loopLength() * 2);
			clip.setSection(static_cast<uint8_t>(clip.section() + 1));
			clip.setLaunchStyle(deluge::project::LaunchStyle::ONCE);
		}
		const Read before_take = render_read(clip);
		s.f.song->live.rows.settle(*s.f.song);
		const Read taken = render_read(clip);
		const Read records{clip.loopLength(), clip.section(), clip.launchStyle()};
		expect(std::tuple{before_take == listed, taken == records}).to_equal(std::tuple{true, true});
	});

	it("reads on the render an audio clip's attack and voice priority from its view, until the take", _ {
		ViewsSong s;
		const auto read = [&] {
			const deluge::memory::RenderBlock on_render;
			return std::tuple{s.audio->attack(), s.audio->voicePriority()};
		};
		const auto listed = read();
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			s.audio->setAttack(s.audio->attack() + 1000);
			s.audio->setVoicePriority(deluge::plugin::VoicePriority::Low);
		}
		const auto before_take = read();
		s.f.song->live.rows.settle(*s.f.song);
		const auto taken = read();
		const std::tuple records{s.audio->attack(), s.audio->voicePriority()};
		expect(std::tuple{before_take == listed, taken == records}).to_equal(std::tuple{true, true});
	});

	it("reads a clip's five values on the render with no clip-field fault", _ {
		ViewsSong s;
		Clip& clip = *s.f.song->live.clips.session_clips[0];
		const uint32_t before = deluge::render_clip_field_read_faults();
		{
			const deluge::memory::RenderBlock on_render;
			(void)clip.loopLength();
			(void)clip.section();
			(void)clip.isArrangementOnlyClip();
			(void)clip.launchStyle();
			(void)s.audio->attack();
			(void)s.audio->voicePriority();
		}
		expect(deluge::render_clip_field_read_faults() - before).to_equal(0u);
	});

	it("gives a pending overdub its source's view as the tick copies the source's basics onto it", _ {
		ViewsSong s;
		Clip& source = *s.f.song->live.clips.session_clips[0];
		Clip& overdub = *s.f.song->live.clips.session_clips[1];
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			source.setLoopLength(overdub.loopLength() * 2);
			source.setLaunchStyle(deluge::project::LaunchStyle::FILL);
		}
		s.f.song->live.rows.settle(*s.f.song);
		const uint32_t before = deluge::render_clip_field_read_faults();
		{
			// As Session::doLaunch copies on the tick: its reads of the source's record are its write's own
			const deluge::memory::RenderBlock on_render;
			const deluge::RenderReadProbe probe;
			overdub.copyBasicsFrom(&source);
		}
		expect(std::tuple{render_read(overdub) == render_read(source), deluge::render_clip_field_read_faults() - before})
		    .to_equal(std::tuple{true, 0u});
	});

	it("gives a pending overdub's staged next the view of its records, before the render takes it", _ {
		ViewsSong s;
		Clip& overdub = *clone_of(*s.f.song, *s.f.song->live.clips.session_clips[0]);
		overdub.isPendingOverdub = true;
		overdub.overdubNature = OverDubType::ContinuousLayering;
		static_cast<void>(deluge::channel::note_made_clip(overdub, deluge::model::ClipList::SESSION, 0,
		                                                  deluge::channel::MadeKind::OVERDUB));
		deluge::channel::hand_in_made_clips(*s.f.song);
		deluge::modulation::restageArrangementTakes(*s.f.song);
		const Clip* spare = overdub.overdubSpare.load();
		const bool given = spare != nullptr && render_view(*spare) == deluge::model::view_of(*spare);
		overdub.isPendingOverdub = false;
		deluge::modulation::restageArrangementTakes(*s.f.song); // the spare goes
		expect(given).to_equal(true);
	});

	it("gives an audio take's spare the view of its records, before the render takes it at a loop end", _ {
		ViewsSong s;
		auto& take = static_cast<AudioClip&>(*clone_of(*s.f.song, *s.audio));
		static_cast<void>(deluge::channel::note_made_clip(take, deluge::model::ClipList::ARRANGEMENT_ONLY, 0,
		                                                  deluge::channel::MadeKind::TAKE));
		take.beingRecordedFromClip = s.audio;
		playbackHandler.recording = RecordingMode::ARRANGEMENT;
		deluge::modulation::restageArrangementTakes(*s.f.song);
		const AudioClip* spare = take.spare.load();
		const bool given = spare != nullptr && render_view(*spare) == deluge::model::view_of(*spare);
		playbackHandler.recording = RecordingMode::OFF;
		deluge::modulation::restageArrangementTakes(*s.f.song); // the spare goes
		take.beingRecordedFromClip = nullptr;
		deluge::channel::hand_in_made_clips(*s.f.song); // listed: no pending made clip outlives the song
		expect(given).to_equal(true);
	});

	it("restores a clip's fields and an audio clip's record holding the render for no edit", _ {
		ViewsSong s;
		deluge::project::Song& model = s.f.song->project;
		const Clip& clip = *s.f.song->live.clips.session_clips[0];
		const auto fields = model.clip_fields_version(deluge::project::ClipId{clip.id()});
		const auto record = model.audio_clip_structure.version(s.audio->id());
		const uint32_t before = deluge_model_edits_held();
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			deluge::project::ClipFieldRecords::restore(model, clip.id(), fields, {});
			deluge::project::AudioClipRecords::restore(model, s.audio->id(), record, {});
		}
		expect(deluge_model_edits_held() - before).to_equal(0u);
	});

	it("writes an audio clip's record another version holds, holding the render for no edit", _ {
		ViewsSong s;
		const auto held = s.f.song->project.audio_clip_structure.version(s.audio->id()); // the write copies it
		const uint32_t before = deluge_model_edits_held();
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			s.audio->setAttack(s.audio->attack() + 1);
		}
		expect(deluge_model_edits_held() - before).to_equal(0u);
	});

	it("leaves no clip's view stale once the song's changes are taken", _ {
		ViewsSong s;
		s.f.song->live.rows.settle(*s.f.song);
		expect(s.f.song->live.rows.check_views(*s.f.song)).to_equal(0);
	});
});
// clang-format on

CPPSPEC_SPEC(clip_views)
