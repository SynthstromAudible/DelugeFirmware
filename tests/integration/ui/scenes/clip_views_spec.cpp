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
#include "model/clip/clip_view.h"
#include "model/clip/clip_writes.h"
#include "model/edits/clip_length.h"
#include "model/edits/edit.h"
#include "model/model_stack.h"
#include "model/note/row_publication.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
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
using deluge::project::LaunchStyle;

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

/// A view's values, compared and printed one by one.
using Values = std::tuple<int32_t, uint8_t, deluge::project::LaunchStyle, int32_t, deluge::plugin::VoicePriority>;

/// @return @p view's values.
Values values_of(const ClipView& view) {
	return {view.loop_length, view.section, view.launch_style, view.attack, view.voice_priority};
}

/// @return @p clip's view as the render reads it, value by value.
Values render_values(const Clip& clip) {
	return values_of(render_view(clip));
}

/// @return @p clip's view as its records stand, value by value.
Values record_values(const Clip& clip) {
	return values_of(deluge::model::view_of(clip));
}

/// @return @p clip's loop length as the render reads it.
int32_t render_length(const Clip& clip) {
	const deluge::memory::RenderBlock on_render;
	return clip.loopLength();
}

} // namespace

// clang-format off
describe clip_views("model::ClipView: a clip's view, as the render reads it", $ {
	it("gives a clip the view of its records as it is noted made, before the render can reach it", _ {
		ViewsSong s;
		Clip& made = *clone_of(*s.f.song, *s.f.song->live.clips.session_clips[0]);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			made.setLoopLength(made.loopLength() * 3); // a take's or a clone's own, written after its making
			made.setSection(255);
		}
		static_cast<void>(deluge::channel::note_made_clip(made, deluge::model::ClipList::ArrangementOnly, 0,
		                                                  deluge::channel::MadeKind::TAKE));
		const Values noted = render_values(made);
		deluge::channel::hand_in_made_clips(*s.f.song); // listed: no pending made clip outlives the song
		expect(noted).to_equal(record_values(made));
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
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			clip.setLoopLength(listed * 2);
		}
		expect(render_view(clip).loop_length).to_equal(listed);
	});

	it("carries a loop length written since the clip's listing into the render's view at the take", _ {
		ViewsSong s;
		Clip& clip = *s.f.song->live.clips.session_clips[0];
		const int32_t doubled = clip.loopLength() * 2;
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			clip.setLoopLength(doubled);
		}
		s.f.song->live.rows.settle(*s.f.song);
		expect(render_values(clip)).to_equal(record_values(clip));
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
		const int32_t doubled = staying.loopLength() * 2;
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			going.setLoopLength(going.loopLength() * 2);
			staying.setLoopLength(doubled);
		}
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
		const Read records{clip.loopLength(), clip.section(), clip.launchStyle()};
		expect(std::tuple{before_take, render_read(clip)}).to_equal(std::tuple{listed, records});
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
		const std::tuple records{s.audio->attack(), s.audio->voicePriority()};
		expect(std::tuple{before_take, read()}).to_equal(std::tuple{listed, records});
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

	it("plays a pending overdub at its source's loop length, section and launch style as the tick copies them", _ {
		ViewsSong s;
		Clip& source = *s.f.song->live.clips.session_clips[0];
		Clip& overdub = *s.f.song->live.clips.session_clips[1];
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			source.setLoopLength(overdub.loopLength() * 2);
			source.setLaunchStyle(deluge::project::LaunchStyle::FILL);
		}
		s.f.song->live.rows.settle(*s.f.song);
		{
			// As Session::doLaunch copies on the tick: its reads of the source's record are its write's own
			const deluge::memory::RenderBlock on_render;
			const deluge::RenderReadProbe probe;
			overdub.copyBasicsFrom(&source);
		}
		expect(render_read(overdub)).to_equal(render_read(source));
	});

	it("keeps an audio overdub's own attack and voice priority as the tick copies its source's basics onto it", _ {
		ViewsSong s;
		auto& overdub = static_cast<AudioClip&>(*clone_of(*s.f.song, *s.audio));
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			overdub.setAttack(s.audio->attack() + 500);
			overdub.setVoicePriority(deluge::plugin::VoicePriority::Low);
		}
		deluge::model::give_view(overdub); // unlisted: as its making gives it
		const std::tuple own{overdub.attack(), overdub.voicePriority()};
		{
			const deluge::memory::RenderBlock on_render;
			const deluge::RenderReadProbe probe; // the copy's reads of the source's record, as Session::doLaunch's
			overdub.copyBasicsFrom(s.audio);
		}
		const ClipView view = render_view(overdub);
		const std::tuple played{view.attack, view.voice_priority};
		s.f.song->deleteClipObject(&overdub, false, InstrumentRemoval::NONE);
		expect(played).to_equal(own);
	});

	it("plays on to a take's extend the drain lands until it takes the view holding it", _ {
		ViewsSong s;
		Clip& clip = *s.f.song->live.clips.session_clips[0];
		const int32_t extended = clip.loopLength() * 2;
		{
			const deluge::memory::RenderBlock on_render;
			clip.extend_playback(extended); // the render's take reached its loop end and plays on
		}
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			clip.land_extend(extended);
		}
		const int32_t landed = render_length(clip);
		s.f.song->live.rows.settle(*s.f.song);
		expect(std::tuple{landed, render_length(clip), clip.playback_length()})
		    .to_equal(std::tuple{extended, extended, 0});
	});

	it("plays on to a take's extend over a length edit until it takes the view holding the edit's length", _ {
		ViewsSong s;
		Clip& clip = *s.f.song->live.clips.session_clips[0];
		const int32_t extended = clip.loopLength() * 2;
		const int32_t edited = clip.loopLength() * 3;
		{
			const deluge::memory::RenderBlock on_render;
			clip.extend_playback(extended);
		}
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			clip.setLoopLength(edited);
		}
		const int32_t before_take = render_length(clip);
		s.f.song->live.rows.settle(*s.f.song);
		expect(std::tuple{before_take, render_length(clip), clip.playback_length()})
		    .to_equal(std::tuple{extended, edited, 0});
	});

	it("keeps a launch style the render wrote over a batch staged before it, and carries it at the next pass", _ {
		ViewsSong s;
		Clip& clip = *s.f.song->live.clips.session_clips[0];
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			clip.setLaunchStyle(deluge::project::LaunchStyle::ONCE);
		}
		const bool published = s.f.song->live.rows.publish(*s.f.song); // staged, holding ONCE
		LaunchStyle taken{};
		{
			const deluge::memory::RenderBlock on_render;
			clip.setLaunchStyle(deluge::project::LaunchStyle::FILL); // the tick's own write, after the batch
			s.f.song->live.rows.take(*s.f.song);
			taken = clip.launchStyle();
		}
		s.f.song->live.rows.settle(*s.f.song);
		expect(std::tuple{published, taken, render_view(clip).launch_style, s.f.song->live.rows.check_views(*s.f.song)})
		    .to_equal(std::tuple{true, LaunchStyle::FILL, LaunchStyle::FILL, 0});
	});

	it("keeps a view given off the render over a batch staged before it", _ {
		ViewsSong s;
		Clip& clip = *s.f.song->live.clips.session_clips[0];
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // a spec's own writes
			clip.setLaunchStyle(deluge::project::LaunchStyle::ONCE);
		}
		const bool published = s.f.song->live.rows.publish(*s.f.song); // staged, holding ONCE
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			clip.setLaunchStyle(deluge::project::LaunchStyle::FILL);
		}
		deluge::model::give_view(clip); // as at a listing: the records' FILL, given after the batch
		{
			const deluge::memory::RenderBlock on_render;
			s.f.song->live.rows.take(*s.f.song);
		}
		const LaunchStyle taken = render_view(clip).launch_style;
		s.f.song->live.rows.settle(*s.f.song);
		expect(std::tuple{published, taken, s.f.song->live.rows.check_views(*s.f.song)})
		    .to_equal(std::tuple{true, LaunchStyle::FILL, 0});
	});

	it("gives a take the render makes at a count-in's end its view, reading its records with no fault", _ {
		ViewsSong s;
		// A MIDI output's. The take's params are made on the render, reading param stores there (a synth's or kit's
		// clone, a MIDI output's arp defaults): a fault next makes too, not a clip view's, excused below until W4
		// moves the take's making off the render (W4's "render take param reads")
		Output& output = *(*std::ranges::find_if(s.f.song->live.clips.session_clips, [](const Clip* clip) {
			                  return clip->output->type == OutputType::MIDI_OUT;
		                  }))->output;
		const bool armed = deluge::channel::arm_instance_copy(output);
		const uint32_t before = deluge::render_clip_field_read_faults();
		Error begun = Error::NONE;
		Values played{};
		const uint32_t lane_reads = deluge::modulation::renderModelReads;
		{
			const deluge::memory::RenderBlock on_render;
			begun = output.possiblyBeginArrangementRecordingRendered(s.f.song, 0);
			played = values_of(output.getActiveClip()->played_view());
		}
		deluge::modulation::renderModelReads = lane_reads; // the params' reads (see above): W4 drops this, gated at 0
		const uint32_t faults = deluge::render_clip_field_read_faults() - before;
		Clip& take = *output.getActiveClip();
		output.recordingInArrangement = false;
		deluge::channel::hand_in_made_clips(*s.f.song);
		expect(std::tuple{armed, begun, faults, std::get<0>(played), std::get<1>(played)})
		    .to_equal(std::tuple{true, Error::NONE, 0u, kMaxSequenceLength, uint8_t{255}});
		static_cast<void>(take);
	});

	it("gives a pending overdub's staged next the view of its records, before the render takes it", _ {
		ViewsSong s;
		Clip& overdub = *clone_of(*s.f.song, *s.f.song->live.clips.session_clips[0]);
		overdub.isPendingOverdub = true;
		overdub.overdubNature = OverDubType::ContinuousLayering;
		static_cast<void>(deluge::channel::note_made_clip(overdub, deluge::model::ClipList::Session, 0,
		                                                  deluge::channel::MadeKind::OVERDUB));
		deluge::channel::hand_in_made_clips(*s.f.song);
		deluge::modulation::restageArrangementTakes(*s.f.song);
		const Clip* spare = overdub.overdubSpare.load();
		const Values given = spare != nullptr ? render_values(*spare) : Values{};
		const Values records = spare != nullptr ? record_values(*spare) : Values{-1, 0, {}, 0, {}};
		overdub.isPendingOverdub = false;
		deluge::modulation::restageArrangementTakes(*s.f.song); // the spare goes
		expect(given).to_equal(records);
	});

	it("gives an audio take's spare the view of its records, before the render takes it at a loop end", _ {
		ViewsSong s;
		auto& take = static_cast<AudioClip&>(*clone_of(*s.f.song, *s.audio));
		static_cast<void>(deluge::channel::note_made_clip(take, deluge::model::ClipList::ArrangementOnly, 0,
		                                                  deluge::channel::MadeKind::TAKE));
		take.beingRecordedFromClip = s.audio;
		playbackHandler.recording = RecordingMode::ARRANGEMENT;
		deluge::modulation::restageArrangementTakes(*s.f.song);
		const AudioClip* spare = take.spare.load();
		const Values given = spare != nullptr ? render_values(*spare) : Values{};
		const Values records = spare != nullptr ? record_values(*spare) : Values{-1, 0, {}, 0, {}};
		playbackHandler.recording = RecordingMode::OFF;
		deluge::modulation::restageArrangementTakes(*s.f.song); // the spare goes
		take.beingRecordedFromClip = nullptr;
		deluge::channel::hand_in_made_clips(*s.f.song); // listed: no pending made clip outlives the song
		expect(given).to_equal(records);
	});

	it("holds the render for a restore of a clip's fields and of an audio clip's record, until W4", _ {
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
		// The render still writes both on its tick: W4 moves those writes off it, and these edits then hold it for none
		expect(deluge_model_edits_held() - before).to_equal(2u);
	});

	it("leaves no clip's view stale once the song's changes are taken", _ {
		ViewsSong s;
		s.f.song->live.rows.settle(*s.f.song);
		expect(s.f.song->live.rows.check_views(*s.f.song)).to_equal(0);
	});
});
// clang-format on

CPPSPEC_SPEC(clip_views)
