// The clip Edits: each applied and then undone by its inverse leaves the lists, each clip's track and the clips
// themselves as they were; their inverses hold ids and places only, and a removed clip comes back as the same object.

#include "model/clip/clip_hibernation.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/clip_edits.h"
#include "model/edits/instance_edits.h"
#include "model/song/song.h"
#include "project/topology/topology.h"

#include "support/pattern_card.h"
#include "support/song_fixture.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

#include <cstdint>
#include <vector>

using namespace deluge::ui::scenes;
using deluge::edits::AddClip;
using deluge::edits::ClipToSession;
using deluge::edits::Context;
using deluge::edits::Inverse;
using deluge::edits::MoveClip;
using deluge::edits::RemoveClip;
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
		count += row.notes.size();
	}
	return count;
}

TrackId track_of(const spec::SongFixture& f) {
	return TrackId{f.instrument->id().value_or(0)};
}

/// Applies @p edit, expecting success, and hands back its inverse.
Inverse applied(Context& ctx, deluge::edits::ReversibleEdit& edit) {
	auto inverse = edit.apply(ctx);
	return inverse ? std::move(*inverse) : Inverse{};
}

/// Adds a clone of @p f's clip, which holds three notes, at the end of the session list; its inverse is dropped.
Clip* add_clone(spec::SongFixture& f) {
	for (int32_t pos : {0, 24, 48}) {
		spec::add_note(f.clip, 60, pos, 12);
	}
	Context ctx{*f.song, f.song->project};
	AddClip add{track_of(f), 1, ClipId{f.clip->id()}};
	(void)applied(ctx, add);
	return f.song->live.clips.session_clips[1];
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
		AddClip add{track_of(f), 0, ClipId{f.clip->id()}};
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
		expect(f.song->live.clip_hibernation.holds(ClipId{id})).to_equal(true);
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
		expect(f.song->live.clip_hibernation.holds(id)).to_equal(true);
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
		expect(f.song->live.clip_hibernation.holds(id)).to_equal(false);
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

	it("refuses to add a clip from nothing: no source and no hibernated clip under its id", _ {
		spec::SongFixture f = spec::make_synth_song();
		Context ctx{*f.song, f.song->project};
		AddClip add{track_of(f), 0, std::nullopt, ClipId{0xFFFF}};
		expect(add.apply(ctx).error()).to_equal(Error::BUG);
		expect(f.song->live.clips.session_clips.size()).to_equal(std::size_t{1});
	});

	it("lets go of the hibernated clip when the undo of its removal is dropped unapplied", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clip = add_clone(f);
		const ClipId id{clip->id()};
		Context ctx{*f.song, f.song->project};
		RemoveClip remove{id};
		{
			Inverse undo = applied(ctx, remove);
			expect(f.song->live.clip_hibernation.holds(id)).to_equal(true);
			expect(undo->memory_bytes()).to_be_greater_than(sizeof(InstrumentClip));
		}
		expect(f.song->live.clip_hibernation.holds(id)).to_equal(false);
	});
});
// clang-format on

DELUGE_SPEC(clip_edits_spec, clip_edits)
