// The clip Edits: each applied and then undone by its inverse leaves the lists, each clip's track and the clips
// themselves as they were; their inverses hold ids and places only, and a removed clip comes back as the same object.

#include "definitions_cxx.hpp"
#include "model/clip/audio_clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/unlisted_clips.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/model_stack.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "project/arrangement.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

#include "support/pattern_card.h"
#include "support/song_fixture.h"

#include "modulation/params/lane_publication.h"
#include "processing/players/playing_value.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::edits::AddClip;
using deluge::edits::ClipToSession;
using deluge::edits::Context;
using deluge::edits::Inverse;
using deluge::edits::MoveClip;
using deluge::edits::RemoveClip;
using deluge::edits::SetClipTrack;
using deluge::project::ClipId;
using deluge::project::TrackId;

namespace {

std::vector<uint32_t> ids_of(const ClipArray& array) {
	std::vector<uint32_t> ids;
	for (const Clip* clip : array) {
		ids.push_back(clip->id());
	}
	return ids;
}

/// How many notes @p clip holds, over all its rows.
size_t notes_of(const Clip* clip) {
	size_t count = 0;
	for (const NoteRow& row : static_cast<const InstrumentClip*>(clip)->noteRows) {
		count += row.notes().size();
	}
	return count;
}

TrackId track_of(const spec::SongFixture& f) {
	return TrackId{f.instrument->id().value_or(0)};
}

/// Applies @p edit, expecting success, and hands back its inverse.
Inverse applied(Context& ctx, deluge::edits::ReversibleEdit& edit) {
	const deluge::project::LaneWriteScope seed1{deluge::project::LaneWrite::Fresh}; // the spec's seed
	auto inverse = edit.apply(ctx);
	return inverse ? std::move(*inverse) : Inverse{};
}

/// Adds a clone of @p f's clip, which holds three notes, at the end of the session list; its inverse is dropped.
Clip* add_clone(spec::SongFixture& f) {
	for (int32_t pos : {0, 24, 48}) {
		spec::add_note(f.clip, 60, pos, 12);
	}
	Context ctx{*f.song, f.song->project};
	AddClip add{track_of(f), deluge::model::ClipList::SESSION, 1, ClipId{f.clip->id()}};
	(void)applied(ctx, add);
	return f.song->live.clips.session_clips[1];
}

/// Makes @p clip arrangement-only: an arrangement instance plays it at @p pos, then it leaves the session.
/// @return The instance's id.
deluge::project::InstanceId to_arrangement_only(spec::SongFixture& f, Clip* clip, int32_t pos) {
	Context ctx{*f.song, f.song->project};
	deluge::edits::AddInstance instance{track_of(f),
	                                    {.clip = ClipId{clip->id()}, .pos = pos, .length = clip->loopLength()}};
	(void)applied(ctx, instance);
	RemoveClip remove{ClipId{clip->id()}, static_cast<int32_t>(f.song->live.clips.arrangement_only_clips.size())};
	(void)applied(ctx, remove);
	return instance.added().value_or(deluge::project::InstanceId{0});
}

/// A clone of @p f's clip built unlisted, as a maker with its own recipe builds one: on the clip's output, in no list.
Clip* made_clip(spec::SongFixture& f) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
	(void)f.clip->clone(stack, false);
	return static_cast<Clip*>(stack->getTimelineCounter());
}

/// A second audio output for @p f's song, known to the records.
AudioOutput* second_audio_output(spec::AudioSongFixture& f) {
	AudioOutput* output = f.song->createNewAudioOutput();
	deluge::bridge::refresh_topology(*f.song);
	return output;
}

/// The track @p output is.
TrackId track_of(const Output& output) {
	return TrackId{output.id().value_or(0)};
}

/// The first session clip of @p song on @p output, or null.
Clip* session_clip_on(Song& song, const Output& output) {
	for (Clip* clip : song.live.clips.session_clips) {
		if (clip->output == &output) {
			return clip;
		}
	}
	return nullptr;
}

} // namespace

// clang-format off
describe clip_edits("the clip Edits and their inverses", ${
	it("adds a clone of a clip, and its inverse removes it", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->setLoopLength(f.clip->loopLength() * 2);
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 64, 24, 12);
		Context ctx{*f.song, f.song->project};
		AddClip add{track_of(f), deluge::model::ClipList::SESSION, 0, ClipId{f.clip->id()}};
		Inverse undo = applied(ctx, add);
		expect(undo.get()).not_().to_be_null();
		expect(add.id().has_value()).to_equal(true);
		const uint32_t id = std::to_underlying(*add.id());
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{id, f.clip->id()});
		Clip* clone = f.song->live.clips.session_clips[0];
		expect(clone->loopLength()).to_equal(f.clip->loopLength());
		expect(notes_of(clone)).to_equal(size_t{2});
		expect(std::to_underlying(f.song->project.topology.track_of(ClipId{id}).value_or(TrackId{0})))
		    .to_equal(std::to_underlying(track_of(f)));
		Inverse redo = applied(ctx, *undo);
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id()});
		expect(f.song->live.unlisted_clips.holds(ClipId{id})).to_equal(true);
		Inverse again = applied(ctx, *redo);
		expect(f.song->live.clips.session_clips[0]).to_equal(clone);
	});

	it("removes a clip, and its inverse brings the same clip back at its place on its track", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clip = add_clone(f);
		const ClipId id{clip->id()};
		Context ctx{*f.song, f.song->project};
		RemoveClip remove{id};
		Inverse undo = applied(ctx, remove);
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id()});
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(true);
		Inverse redo = applied(ctx, *undo);
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id(), clip->id()});
		expect(f.song->live.clips.session_clips[1]).to_equal(clip);
		expect(notes_of(clip)).to_equal(size_t{3});
		expect(clip->output).to_equal(static_cast<Output*>(f.instrument));
		expect(std::to_underlying(f.song->project.topology.track_of(id).value_or(TrackId{0})))
		    .to_equal(std::to_underlying(track_of(f)));
	});

	it("moves a clip with arrangement instances to the arrangement-only list, and its inverse back to its place", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clip = add_clone(f);
		const ClipId id{clip->id()};
		Context ctx{*f.song, f.song->project};
		deluge::edits::AddInstance instance{track_of(f), {.clip = id, .pos = 0, .length = clip->loopLength()}};
		(void)applied(ctx, instance);
		RemoveClip remove{id};
		Inverse undo = applied(ctx, remove);
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id()});
		expect(ids_of(f.song->live.clips.arrangement_only_clips)).to_equal(std::vector<uint32_t>{clip->id()});
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(false);
		Inverse redo = applied(ctx, *undo);
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id(), clip->id()});
		expect(f.song->live.clips.arrangement_only_clips.size()).to_equal(std::size_t{0});
	});

	it("points the session macros that launched a removed clip at it again when the removal is undone", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clip = add_clone(f);
		auto& macros = f.song->project.arrangement.session_macros;
		macros[2].kind = deluge::project::SessionMacroKind::CLIP_LAUNCH;
		macros[2].clip_id = clip->id();
		Context ctx{*f.song, f.song->project};
		RemoveClip remove{ClipId{clip->id()}};
		Inverse undo = applied(ctx, remove);
		expect(static_cast<int32_t>(macros[2].kind))
		    .to_equal(static_cast<int32_t>(deluge::project::SessionMacroKind::NO_MACRO));
		(void)applied(ctx, *undo);
		expect(static_cast<int32_t>(macros[2].kind))
		    .to_equal(static_cast<int32_t>(deluge::project::SessionMacroKind::CLIP_LAUNCH));
		expect(macros[2].clip_id.value_or(0)).to_equal(clip->id());
	});

	it("moves a clip within the session list, and its inverse moves it back", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clip = add_clone(f);
		Context ctx{*f.song, f.song->project};
		MoveClip move{ClipId{clip->id()}, 0};
		Inverse undo = applied(ctx, move);
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{clip->id(), f.clip->id()});
		Inverse redo = applied(ctx, *undo);
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id(), clip->id()});
	});

	it("moves an arrangement-only clip into the session, and its inverse back to its place in that list", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* first = add_clone(f);
		Clip* second = add_clone(f);
		Context ctx{*f.song, f.song->project};
		int32_t pos = 0;
		for (Clip* clip : {first, second}) {
			deluge::edits::AddInstance instance{track_of(f), {.clip = ClipId{clip->id()}, .pos = pos, .length = clip->loopLength()}};
			pos += clip->loopLength();
			(void)applied(ctx, instance);
			RemoveClip remove{ClipId{clip->id()}, 1};
			(void)applied(ctx, remove);
		}
		expect(ids_of(f.song->live.clips.arrangement_only_clips)).to_equal(std::vector<uint32_t>{first->id(), second->id()});
		expect(static_cast<int32_t>(first->section())).to_equal(int32_t{RemoveClip::kNoSection});
		ClipToSession to_session{ClipId{first->id()}, 0, 3};
		Inverse undo = applied(ctx, to_session);
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{first->id(), f.clip->id()});
		expect(static_cast<int32_t>(first->section())).to_equal(3);
		(void)applied(ctx, *undo);
		expect(ids_of(f.song->live.clips.arrangement_only_clips)).to_equal(std::vector<uint32_t>{first->id(), second->id()});
		expect(static_cast<int32_t>(first->section())).to_equal(int32_t{RemoveClip::kNoSection});
	});

	it("removes an arrangement-only clip, and its inverse brings the same clip back at its place", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* first = add_clone(f);
		Clip* second = add_clone(f);
		const deluge::project::InstanceId instance = to_arrangement_only(f, first, 0);
		to_arrangement_only(f, second, first->loopLength());
		const ClipId id{first->id()};
		Context ctx{*f.song, f.song->project};
		deluge::edits::RemoveInstance last{track_of(f), instance}; // its last instance first, as a gesture removes it
		(void)applied(ctx, last);
		RemoveClip remove{id};
		Inverse undo = applied(ctx, remove);
		expect(undo.get()).not_().to_be_null();
		expect(ids_of(f.song->live.clips.arrangement_only_clips)).to_equal(std::vector<uint32_t>{second->id()});
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(true);
		Inverse redo = applied(ctx, *undo);
		expect(ids_of(f.song->live.clips.arrangement_only_clips))
		    .to_equal(std::vector<uint32_t>{first->id(), second->id()});
		expect(f.song->live.clips.arrangement_only_clips[0]).to_equal(first);
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id()});
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(false);
		expect(first->output).to_equal(static_cast<Output*>(f.instrument));
	});

	it("adds a made clip handed in under its id to the arrangement-only list, the same object", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* made = made_clip(f);
		const ClipId id{made->id()};
		f.song->live.unlisted_clips.keep_made(id, made);
		Context ctx{*f.song, f.song->project};
		AddClip add{track_of(f), deluge::model::ClipList::ARRANGEMENT_ONLY, 0, std::nullopt, id};
		Inverse undo = applied(ctx, add);
		expect(undo.get()).not_().to_be_null();
		expect(ids_of(f.song->live.clips.arrangement_only_clips)).to_equal(std::vector<uint32_t>{made->id()});
		expect(f.song->live.clips.arrangement_only_clips[0]).to_equal(made);
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id()});
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(false);
		expect(made->output).to_equal(static_cast<Output*>(f.instrument));
		Inverse redo = applied(ctx, *undo);
		expect(f.song->live.clips.arrangement_only_clips.size()).to_equal(std::size_t{0});
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(true);
		(void)applied(ctx, *redo);
		expect(f.song->live.clips.arrangement_only_clips[0]).to_equal(made);
	});

	it("hands in a made clip: listed under its own id, which it returns, and its undo keeps it unlisted", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* made = made_clip(f);
		Context ctx{*f.song, f.song->project};
		const auto handed =
		    deluge::edits::hand_in(ctx, *made, deluge::model::ClipList::ARRANGEMENT_ONLY, 0, static_cast<Action*>(nullptr));
		expect(handed.has_value()).to_equal(true);
		expect(std::to_underlying(handed.value_or(ClipId{0}))).to_equal(made->id());
		expect(ids_of(f.song->live.clips.arrangement_only_clips)).to_equal(std::vector<uint32_t>{made->id()});
		expect(f.song->live.unlisted_clips.holds(ClipId{made->id()})).to_equal(false);
	});

	it("removes a clip with no undo when its inverse is dropped: neither listed nor kept, handed to the render to free", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clip = add_clone(f);
		const ClipId id{clip->id()};
		Context ctx{*f.song, f.song->project};
		AudioEngine::reclaimRetired();
		const std::size_t before = AudioEngine::retiredPending();
		{
			RemoveClip remove{id};
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
				(void)remove.apply(ctx); // its inverse dropped here
			}
		}
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id()});
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(false);
		expect(AudioEngine::retiredPending()).to_be_greater_than(before);
	});

	it("refuses to add a clip from nothing: no source and no unlisted clip under its id", _ {
		spec::SongFixture f = spec::make_synth_song();
		Context ctx{*f.song, f.song->project};
		AddClip add{track_of(f), deluge::model::ClipList::SESSION, 0, std::nullopt, ClipId{0xFFFF}};
		const deluge::project::LaneWriteScope seed2{deluge::project::LaneWrite::Fresh}; // the spec's seed
		expect(add.apply(ctx).error()).to_equal(Error::BUG);
		expect(f.song->live.clips.session_clips.size()).to_equal(std::size_t{1});
	});

	it("lets go of the unlisted clip when the undo of its removal is dropped unapplied", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clip = add_clone(f);
		const ClipId id{clip->id()};
		Context ctx{*f.song, f.song->project};
		RemoveClip remove{id};
		{
			Inverse undo = applied(ctx, remove);
			expect(f.song->live.unlisted_clips.holds(id)).to_equal(true);
			expect(undo->memory_bytes()).to_be_greater_than(sizeof(InstrumentClip));
		}
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(false);
	});
	it("moves an audio clip to another audio track, its params with it, and its inverse moves it back", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		AudioOutput* other = second_audio_output(f);
		Context ctx{*f.song, f.song->project};
		const ParamSet* params = f.clip->paramManager.getUnpatchedParamSet();
		constexpr int32_t kVolume = 123456789; // not the default: one the clip's own params hold
		UnpatchedParamSet& unpatched = *f.clip->paramManager.getUnpatchedParamSet();
		unpatched.params[deluge::modulation::params::UNPATCHED_VOLUME].setBase(
		    *unpatched.docForParam(deluge::modulation::params::UNPATCHED_VOLUME), unpatched.baselineOf(deluge::modulation::params::UNPATCHED_VOLUME), kVolume);
		deluge::modulation::markLanesChanged(unpatched); // the render plays it from its next publish, as an edit's
		deluge::modulation::publishDirtyLanes(true);
		const int32_t volume = kVolume;
		SetClipTrack move{ClipId{f.clip->id()}, track_of(*other)};
		Inverse undo = applied(ctx, move);
		expect(f.clip->output).to_equal(static_cast<Output*>(other));
		expect(f.song->project.topology.track_of(ClipId{f.clip->id()})).to_equal(std::optional{track_of(*other)});
		expect(f.output->getActiveClip()).to_be_null();
		Inverse redo = applied(ctx, *undo);
		expect(f.clip->output).to_equal(static_cast<Output*>(f.output));
		expect(f.song->project.topology.track_of(ClipId{f.clip->id()})).to_equal(std::optional{track_of(*f.output)});
		expect(static_cast<const ParamSet*>(f.clip->paramManager.getUnpatchedParamSet())).to_equal(params);
		expect(deluge::players::shownValue(*f.clip->paramManager.getUnpatchedParamSet(),
		                                   deluge::modulation::params::UNPATCHED_VOLUME))
		    .to_equal(volume);
	});

	it("gives the output a moved clip left its other clip as its active clip, and the clip's new output it", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		AudioOutput* other = second_audio_output(f);
		Context ctx{*f.song, f.song->project};
		AddClip copy{track_of(*f.output), deluge::model::ClipList::SESSION, 1, ClipId{f.clip->id()}};
		(void)applied(ctx, copy);
		Clip* stays = f.song->live.clips.session_clips[1];
		SetClipTrack move{ClipId{f.clip->id()}, track_of(*other)};
		Inverse undo = applied(ctx, move);
		expect(f.output->getActiveClip()).to_equal(stays);
		expect(other->getActiveClip()).to_equal(static_cast<Clip*>(f.clip));
		Inverse redo = applied(ctx, *undo);
		expect(f.clip->output).to_equal(static_cast<Output*>(f.output));
		expect(other->getActiveClip()).to_be_null();
	});

	it("refuses an unknown clip, an unknown track, a non-audio track and a non-audio clip, changing nothing", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		AudioOutput* other = second_audio_output(f);
		Context ctx{*f.song, f.song->project};
		const auto refusal = [&](SetClipTrack& edit) {
			const deluge::project::LaneWriteScope seed3{deluge::project::LaneWrite::Fresh}; // the spec's seed
			auto result = edit.apply(ctx);
			return result.has_value() ? Error::NONE : result.error();
		};
		SetClipTrack unknown_clip{ClipId{f.clip->id() + 1000}, track_of(*other)};
		expect(refusal(unknown_clip)).to_equal(Error::BUG);
		SetClipTrack unknown_track{ClipId{f.clip->id()}, TrackId{999999}};
		expect(refusal(unknown_track)).to_equal(Error::BUG);
		expect(f.song->project.topology.track_of(ClipId{f.clip->id()})).to_equal(std::optional{track_of(*f.output)});
		spec::SongFixture synth_song{.song = f.song};
		SoundInstrument* synth = spec::add_session_synth(synth_song, "S"); // a synth track with a clip of its own
		f.song->setCurrentClip(f.clip);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::clip_writes::adopt_all(*f.song);
		}
		deluge::bridge::refresh_topology(*f.song);
		SetClipTrack to_synth{ClipId{f.clip->id()}, track_of(*synth)};
		expect(refusal(to_synth)).to_equal(Error::UNSPECIFIED);
		expect(f.song->project.topology.track_of(ClipId{f.clip->id()})).to_equal(std::optional{track_of(*f.output)});
		Clip* synth_clip = session_clip_on(*f.song, *synth);
		expect(synth_clip).not_().to_be_null();
		if (synth_clip != nullptr) {
			SetClipTrack not_audio{ClipId{synth_clip->id()}, track_of(*other)};
			expect(refusal(not_audio)).to_equal(Error::UNSPECIFIED);
			expect(synth_clip->output).to_equal(static_cast<Output*>(synth));
		}
		expect(f.clip->output).to_equal(static_cast<Output*>(f.output));
		expect(f.song->project.topology.track_of(ClipId{f.clip->id()})).to_equal(std::optional{track_of(*f.output)});
	});

	it("refuses an audio clip recording linearly, changing nothing", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		AudioOutput* other = second_audio_output(f);
		Context ctx{*f.song, f.song->project};
		alignas(std::max_align_t) std::byte stand_in[64]{}; // never dereferenced
		f.clip->recorder = reinterpret_cast<SampleRecorder*>(stand_in); // only read as "recording"
		SetClipTrack move{ClipId{f.clip->id()}, track_of(*other)};
		const deluge::project::LaneWriteScope seed4{deluge::project::LaneWrite::Fresh}; // the spec's seed
		const bool refused = !move.apply(ctx).has_value();
		f.clip->recorder = nullptr;
		expect(refused).to_equal(true);
		expect(f.clip->output).to_equal(static_cast<Output*>(f.output));
	});

	it("answers a move to the track a clip is on with the same move, so the step it records undoes nothing", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		Context ctx{*f.song, f.song->project};
		SetClipTrack stay{ClipId{f.clip->id()}, track_of(*f.output)};
		const deluge::project::LaneWriteScope seed5{deluge::project::LaneWrite::Fresh}; // the spec's seed
		auto inverse = stay.apply(ctx);
		expect(inverse.has_value()).to_equal(true);
		if (inverse.has_value()) {
			expect(inverse->get()).not_().to_be_null();
		}
		expect(f.clip->output).to_equal(static_cast<Output*>(f.output));
	});
});
// clang-format on

DELUGE_SPEC(clip_edits_spec, clip_edits)
