// The clip Edits: each applied and then undone by the pairs it wrote leaves the lists, each clip's track and the clips
// themselves as they were; a removed clip comes back as the same object.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/action/step_label.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/unlisted_clips.h"
#include "model/edits/clip_edits.h"
#include "model/edits/commit.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/session_macro_edits.h"
#include "model/model_stack.h"
#include "model/project_bridge/setting_projection.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "project/arp_record.h"
#include "project/arrangement.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "ui/scenes/root_kinds.h"

#include "support/pattern_card.h"
#include "support/song_fixture.h"

#include "modulation/params/lane_publication.h"
#include "processing/players/playing_value.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.project.transaction;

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

/// The history's undo (or redo) of its newest step, as an inverse: its own inverse is the other way.
class HistoryRevert final : public deluge::edits::ReversibleEdit {
public:
	explicit HistoryRevert(TimeType time) : time_{time} {}
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& /*ctx*/) override {
		if (!actionLogger.revert(time_, false, false)) {
			return std::unexpected(Error::UNSPECIFIED);
		}
		return deluge::edits::make_inverse<HistoryRevert>(time_ == BEFORE ? AFTER : BEFORE);
	}
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	TimeType time_;
};

/// Applies @p edit, expecting success, and hands back what undoes it: a versioned edit as a step of its own, undone by
/// the history (its pairs); any other (the spec's own HistoryRevert, or a seed) by what its apply returns.
Inverse applied(Context& ctx, deluge::edits::ReversibleEdit& edit) {
	if (dynamic_cast<HistoryRevert*>(&edit) != nullptr) {
		auto back = edit.apply(ctx);
		return back ? std::move(*back) : Inverse{};
	}
	if (!edit.versioned()) {
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		auto inverse = edit.apply(ctx);
		return inverse ? std::move(*inverse) : Inverse{};
	}
	deluge::app::seat_root(deluge::ui::scenes::root_kind::kSession); // a root a step opens under
	actionLogger.closeAction(ActionType::CLIP_EDIT);                 // a step of its own
	if (deluge::edits::apply(ctx, edit, deluge::model::StepLabel{.type = ActionType::CLIP_EDIT}) != Error::NONE) {
		return Inverse{};
	}
	actionLogger.closeAction(ActionType::CLIP_EDIT);
	return deluge::edits::make_inverse<HistoryRevert>(BEFORE);
}

/// Adds a clone of @p f's clip, which holds three notes, at the end of the session list; its undo is dropped.
Clip* add_clone(spec::SongFixture& f) {
	for (int32_t pos : {0, 24, 48}) {
		spec::add_note(f.clip, 60, pos, 12);
	}
	Context ctx{*f.song, f.song->project};
	AddClip add{track_of(f), deluge::model::ClipList::Session, 1, ClipId{f.clip->id()}};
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
describe clip_edits("the clip Edits and their undo", ${
	before_each([] { actionLogger.deleteAllLogs(); }); // each example's song starts with no steps
	after_each([] { actionLogger.deleteAllLogs(); });

	it("adds a clone of a clip, and its undo removes it", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->setLoopLength(f.clip->loopLength() * 2);
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 64, 24, 12);
		Context ctx{*f.song, f.song->project};
		AddClip add{track_of(f), deluge::model::ClipList::Session, 0, ClipId{f.clip->id()}};
		Inverse undo = applied(ctx, add);
		expect(undo.get()).not_().to_be_null();
		expect(add.id().has_value()).to_equal(true);
		const uint32_t id = std::to_underlying(*add.id());
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{id, f.clip->id()});
		Clip* clone = f.song->live.clips.session_clips[0];
		expect(clone->loopLength()).to_equal(f.clip->loopLength());
		expect(notes_of(clone)).to_equal(size_t{2});
		expect(std::to_underlying(f.song->project.track_of(ClipId{id}).value_or(TrackId{0})))
		    .to_equal(std::to_underlying(track_of(f)));
		Inverse redo = applied(ctx, *undo);
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id()});
		expect(f.song->live.unlisted_clips.holds(ClipId{id})).to_equal(true);
		Inverse again = applied(ctx, *redo);
		expect(f.song->live.clips.session_clips[0]).to_equal(clone);
	});

	it("removes a clip, and its undo brings the same clip back at its place on its track", _ {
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
		expect(std::to_underlying(f.song->project.track_of(id).value_or(TrackId{0})))
		    .to_equal(std::to_underlying(track_of(f)));
	});

	it("moves a clip with arrangement instances to the arrangement-only list, and its undo back to its place", _ {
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
		Context ctx{*f.song, f.song->project};
		deluge::edits::SetSessionMacro assign{
		    2, {.kind = deluge::project::SessionMacroKind::CLIP_LAUNCH, .clip_id = clip->id()}};
		(void)applied(ctx, assign);
		const auto macro = [&] { return f.song->project.session_macros.get()->slots[2]; };
		RemoveClip remove{ClipId{clip->id()}};
		Inverse undo = applied(ctx, remove);
		expect(macro().kind).to_equal(deluge::project::SessionMacroKind::NO_MACRO);
		(void)applied(ctx, *undo);
		expect(macro().kind).to_equal(deluge::project::SessionMacroKind::CLIP_LAUNCH);
		expect(macro().clip_id.value_or(0)).to_equal(clip->id());
	});

	it("moves a clip within the session list, and its undo moves it back", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clip = add_clone(f);
		Context ctx{*f.song, f.song->project};
		MoveClip move{ClipId{clip->id()}, 0};
		Inverse undo = applied(ctx, move);
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{clip->id(), f.clip->id()});
		Inverse redo = applied(ctx, *undo);
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id(), clip->id()});
	});

	it("moves an arrangement-only clip into the session, and its undo back to its place in that list", _ {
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

	it("removes an arrangement-only clip, and its undo brings the same clip back at its place", _ {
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
		AddClip add{track_of(f), deluge::model::ClipList::ArrangementOnly, 0, std::nullopt, id};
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
		    deluge::edits::hand_in(ctx, *made, deluge::model::ClipList::ArrangementOnly, 0, static_cast<Action*>(nullptr));
		expect(handed.has_value()).to_equal(true);
		expect(std::to_underlying(handed.value_or(ClipId{0}))).to_equal(made->id());
		expect(ids_of(f.song->live.clips.arrangement_only_clips)).to_equal(std::vector<uint32_t>{made->id()});
		expect(f.song->live.unlisted_clips.holds(ClipId{made->id()})).to_equal(false);
	});

	it("removes a clip into no step: once no step names it, neither listed nor kept, handed to the render to free", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clip = add_clone(f);
		const ClipId id{clip->id()};
		Context ctx{*f.song, f.song->project};
		actionLogger.deleteAllLogs(); // the clone's step goes: no step names the clip
		AudioEngine::reclaimRetired();
		const std::size_t before = AudioEngine::retiredPending();
		{
			RemoveClip remove{id};
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
				(void)remove.apply(ctx); // into no step
			}
		}
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(true); // until the no-step sweep
		f.song->live.unlisted_clips.let_go_unheld(*f.song);
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id()});
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(false);
		expect(AudioEngine::retiredPending()).to_be_greater_than(before);
	});

	it("refuses to add a clip from nothing: no source and no unlisted clip under its id", _ {
		spec::SongFixture f = spec::make_synth_song();
		Context ctx{*f.song, f.song->project};
		AddClip add{track_of(f), deluge::model::ClipList::Session, 0, std::nullopt, ClipId{0xFFFF}};
		const deluge::project::LaneWriteScope seed2{deluge::project::LaneWrite::Fresh}; // the spec's seed
		expect(add.apply(ctx).error()).to_equal(Error::BUG);
		expect(f.song->live.clips.session_clips.size()).to_equal(std::size_t{1});
	});

	it("lets go of the unlisted clip when the step that removed it goes unapplied", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clip = add_clone(f);
		const ClipId id{clip->id()};
		Context ctx{*f.song, f.song->project};
		RemoveClip remove{id};
		const std::size_t held = actionLogger.undo_memory_bytes();
		(void)applied(ctx, remove);
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(true);
		expect(actionLogger.undo_memory_bytes() - held).to_be_greater_than(sizeof(InstrumentClip)); // the step counts it
		actionLogger.deleteAllLogs(); // the step goes unapplied
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(false);
	});
	it("moves an audio clip to another audio track, its params with it, and its undo moves it back", _ {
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
		expect(f.song->project.track_of(ClipId{f.clip->id()})).to_equal(std::optional{track_of(*other)});
		expect(f.output->getActiveClip()).to_be_null();
		Inverse redo = applied(ctx, *undo);
		expect(f.clip->output).to_equal(static_cast<Output*>(f.output));
		expect(f.song->project.track_of(ClipId{f.clip->id()})).to_equal(std::optional{track_of(*f.output)});
		expect(static_cast<const ParamSet*>(f.clip->paramManager.getUnpatchedParamSet())).to_equal(params);
		expect(deluge::players::shownValue(*f.clip->paramManager.getUnpatchedParamSet(),
		                                   deluge::modulation::params::UNPATCHED_VOLUME))
		    .to_equal(volume);
	});

	it("gives the output a moved clip left its other clip as its active clip, and the clip's new output it", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		AudioOutput* other = second_audio_output(f);
		Context ctx{*f.song, f.song->project};
		AddClip copy{track_of(*f.output), deluge::model::ClipList::Session, 1, ClipId{f.clip->id()}};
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
		expect(f.song->project.track_of(ClipId{f.clip->id()})).to_equal(std::optional{track_of(*f.output)});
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
		expect(f.song->project.track_of(ClipId{f.clip->id()})).to_equal(std::optional{track_of(*f.output)});
		Clip* synth_clip = session_clip_on(*f.song, *synth);
		expect(synth_clip).not_().to_be_null();
		if (synth_clip != nullptr) {
			SetClipTrack not_audio{ClipId{synth_clip->id()}, track_of(*other)};
			expect(refusal(not_audio)).to_equal(Error::UNSPECIFIED);
			expect(synth_clip->output).to_equal(static_cast<Output*>(synth));
		}
		expect(f.clip->output).to_equal(static_cast<Output*>(f.output));
		expect(f.song->project.track_of(ClipId{f.clip->id()})).to_equal(std::optional{track_of(*f.output)});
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

	it("writes nothing for a move to the track a clip is on, so the step it records undoes nothing", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		Context ctx{*f.song, f.song->project};
		SetClipTrack stay{ClipId{f.clip->id()}, track_of(*f.output)};
		deluge::project::Transaction transaction{f.song->project};
		std::expected<Inverse, Error> inverse = std::unexpected(Error::BUG);
		{
			const deluge::edits::RecordInto recording{transaction};
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Fresh}; // the spec's seed
			inverse = stay.apply(ctx);
		}
		expect(inverse.has_value()).to_equal(true);
		expect(transaction.take().of<deluge::project::ClipPlaceRecords>().size()).to_equal(0UZ);
		expect(f.clip->output).to_equal(static_cast<Output*>(f.output));
	});

	it("undoes SetClipTrack's arp with the clip fields' pairs", _ {
		spec::SongFixture f = spec::make_synth_song();
		SoundInstrument* other = spec::add_session_synth(f, "OTHER");
		Context ctx{*f.song, f.song->project};
		std::optional<deluge::project::ArpRecord> own = f.clip->fields().values.arp;
		if (own) {
			own->num_octaves = 5; // the clip's own, not the synth's
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::bridge::put_clip_arp(*f.song, *f.clip, own);
		}
		expect(own.has_value()).to_be_true();
		SetClipTrack move{ClipId{f.clip->id()}, TrackId{other->id().value_or(0)}};
		Inverse undo = applied(ctx, move);
		expect(f.clip->output).to_equal(static_cast<Output*>(other));
		expect(f.clip->fields().values.arp).not_().to_equal(own);
		(void)applied(ctx, *undo);
		expect(f.clip->output).to_equal(static_cast<Output*>(f.instrument));
		expect(f.clip->fields().values.arp).to_equal(own);
	});

	it("holds no inverse in a clip edit's step: each is undone by its pairs", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clip = add_clone(f);
		const ClipId id{clip->id()};
		Context ctx{*f.song, f.song->project};
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		MoveClip move{id, 0};
		RemoveClip remove{id};
		AddClip add{track_of(f), deluge::model::ClipList::Session, 0, ClipId{f.clip->id()}};
		std::vector<bool> empty;
		for (deluge::edits::ReversibleEdit* edit : {static_cast<deluge::edits::ReversibleEdit*>(&move),
		                                            static_cast<deluge::edits::ReversibleEdit*>(&remove),
		                                            static_cast<deluge::edits::ReversibleEdit*>(&add)}) {
			auto inverse = edit->apply(ctx);
			empty.push_back(inverse.has_value() && *inverse == nullptr && edit->versioned());
		}
		expect(empty).to_equal(std::vector<bool>{true, true, true});
	});
});
// clang-format on

DELUGE_SPEC(clip_edits_spec, clip_edits)
