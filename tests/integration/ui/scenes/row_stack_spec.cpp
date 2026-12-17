// The row bridge: a clip row's address is its clip's id and its own, and the stack the bridge builds for an address
// is that row's, wherever the row has moved.

#include "definitions_cxx.hpp"
#include "model/drum/drum.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"

#include "project/note_address.h"
#include "project/topology/ids.h"
#include "support/printers/project_address_printer.h"
#include "support/song_fixture.h"

#include <cstdint>
#include <optional>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::bridge::address_of;
using deluge::bridge::row_stack_at;
using deluge::project::NoteRowAddress;

namespace {

/// The row the bridge's stack for @p address holds, or nullptr when it builds none.
NoteRow* row_through_stack(Song& song, NoteRowAddress address) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = row_stack_at(memory, song, address);
	return stack != nullptr ? stack->getNoteRowAllowNull() : nullptr;
}

/// What the bridge gives for @p row of @p clip: its address, and the row the stack for that address holds.
struct Addressed {
	std::optional<NoteRowAddress> address;
	NoteRow* through_stack{nullptr};
};

Addressed addressed(Song& song, InstrumentClip& clip, NoteRow& row) {
	const std::optional<NoteRowAddress> address = address_of(clip, row);
	return {.address = address, .through_stack = address ? row_through_stack(song, *address) : nullptr};
}

/// The address @p row of @p clip should have: its clip's id and its own.
std::optional<NoteRowAddress> expected_address(const InstrumentClip& clip, const NoteRow& row) {
	return NoteRowAddress{.clip = deluge::project::ClipId{clip.id()},
	                      .row = row.row_id().value_or(deluge::project::NoteRowId{})};
}

/// A sound drum added to @p f's kit with its params backed up in the song, and no row in the clip.
SoundDrum* add_rowless_sound(spec::SongFixture& f) {
	auto* drum = spec::detail::place<SoundDrum>();
	ParamManagerForTimeline params;
	params.setupWithPatching();
	Sound::initParams(&params);
	drum->setupAsSample(&params);
	deluge::bridge::hold_params(drum, f.clip, &params, true);
	static_cast<Kit*>(f.instrument)->addDrum(drum);
	return drum;
}

/// What the bridge's drum stack for @p drum in @p clip holds: its row, its owner's drum and its params.
struct DrumStack {
	bool built{false};
	NoteRow* row{nullptr};
	ParamManager* params{nullptr};
};

DrumStack drum_stack_of(spec::SongFixture& f, InstrumentClip* clip, deluge::project::KitRowId lane) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* stack =
	    deluge::bridge::drum_stack_at(memory, *f.song, *static_cast<Kit*>(f.instrument), clip, lane);
	if (stack == nullptr) {
		return {};
	}
	return {.built = true, .row = stack->getNoteRowAllowNull(), .params = stack->paramManager};
}

} // namespace

// clang-format off
describe row_stack("the row bridge", ${
	it("addresses a kit row of each drum kind by its id, and builds its stack", _ {
		spec::SongFixture f = spec::make_kit_song();
		Drum* drums[] = {spec::add_drum<SoundDrum>(f), spec::add_drum<MIDIDrum>(f), spec::add_drum<GateDrum>(f)};
		for (Drum* drum : drums) {
			NoteRow& row = *f.clip->getNoteRowForDrum(drum);
			const Addressed got = addressed(*f.song, *f.clip, row);
			expect(row.row_id().has_value()).to_be_true();
			expect(got.address).to_equal(expected_address(*f.clip, row));
			expect(got.through_stack).to_equal(&row);
		}
	});

	it("addresses a synth's row by its id, and builds its stack", _ {
		spec::SongFixture f = spec::make_synth_song();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		NoteRow* row = f.clip->getOrCreateNoteRowForYNote(60, setupModelStackWithTimelineCounter(memory, f.song, f.clip))
		                   ->getNoteRow();
		const Addressed got = addressed(*f.song, *f.clip, *row);
		expect(row->row_id().has_value()).to_be_true();
		expect(got.address).to_equal(expected_address(*f.clip, *row));
		expect(got.through_stack).to_equal(row);
	});

	it("builds no stack for a row id or a clip id the song does not hold", _ {
		spec::SongFixture f = spec::make_kit_song();
		Drum* drum = spec::add_drum<SoundDrum>(f);
		const NoteRowAddress held = *address_of(*f.clip, *f.clip->getNoteRowForDrum(drum));
		expect(row_through_stack(*f.song, {.clip = held.clip, .row = deluge::project::NoteRowId{std::to_underlying(held.row) + 1000}}))
		    .to_be_null();
		expect(row_through_stack(*f.song, {.clip = deluge::project::ClipId{f.clip->id() + 1000}, .row = held.row}))
		    .to_be_null();
	});

	it("gives no address for a row with no id", _ {
		spec::SongFixture f = spec::make_kit_song();
		NoteRow loose;
		expect(address_of(*f.clip, loose)).to_equal(std::optional<NoteRowAddress>{});
	});

	it("finds a moved row at the address it had", _ {
		spec::SongFixture f = spec::make_kit_song();
		Drum* first = spec::add_drum<SoundDrum>(f);
		Drum* second = spec::add_drum<SoundDrum>(f);
		NoteRow* row = f.clip->getNoteRowForDrum(second);
		const NoteRowAddress address = *address_of(*f.clip, *row);
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::MoveNoteRow move{address.clip, address.row, 0};
		expect(deluge::edits::apply(ctx, move, nullptr)).to_equal(Error::NONE);
		int32_t index = -1;
		expect(f.clip->getNoteRowForDrum(second, &index)).to_equal(row_through_stack(*f.song, address));
		expect(index).to_equal(0);
		expect(row_through_stack(*f.song, address)).not_().to_equal(f.clip->getNoteRowForDrum(first));
	});
});

describe drum_stack("the row bridge's drum stacks", ${
	it("holds a lane's row in the clip and the row's params, for each drum kind", _ {
		spec::SongFixture f = spec::make_kit_song();
		Drum* drums[] = {spec::add_drum<SoundDrum>(f), spec::add_drum<MIDIDrum>(f), spec::add_drum<GateDrum>(f)};
		for (Drum* drum : drums) {
			NoteRow* row = f.clip->getNoteRowForDrum(drum);
			const DrumStack got = drum_stack_of(f, f.clip, *drum->lane());
			expect(got.built).to_be_true();
			expect(got.row).to_equal(row);
			expect(got.params).to_equal(static_cast<ParamManager*>(&row->paramManager));
		}
	});

	it("holds no row and the song's backup of a sound lane's params when the clip has no row for it", _ {
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = add_rowless_sound(f);
		const DrumStack got = drum_stack_of(f, f.clip, *drum->lane());
		expect(got.built).to_be_true();
		expect(got.row).to_be_null();
		expect(got.params).to_equal(deluge::bridge::held_params(*drum, nullptr));
		expect(got.params).not_().to_be_null();
	});

	it("holds no row with no clip", _ {
		spec::SongFixture f = spec::make_kit_song();
		Drum* drum = spec::add_drum<MIDIDrum>(f);
		const DrumStack got = drum_stack_of(f, nullptr, *drum->lane());
		expect(got.built).to_be_true();
		expect(got.row).to_be_null();
		expect(got.params).to_be_null();
	});

	it("builds nothing for a lane the kit does not hold", _ {
		spec::SongFixture f = spec::make_kit_song();
		Drum* drum = spec::add_drum<SoundDrum>(f);
		expect(drum_stack_of(f, f.clip, deluge::project::KitRowId{std::to_underlying(*drum->lane()) + 1000}).built)
		    .to_be_false();
	});
});

describe row_lookups("the row bridge's lookups for a row or a clip in hand", ${
	it("builds the stack for a row in hand, and none for a row its clip does not hold", _ {
		spec::SongFixture f = spec::make_kit_song();
		Drum* drum = spec::add_drum<SoundDrum>(f);
		NoteRow* row = f.clip->getNoteRowForDrum(drum);
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = deluge::bridge::row_stack_of(memory, *f.song, *f.clip, *row);
		expect(stack).not_().to_be_null();
		if (stack != nullptr) {
			expect(stack->getNoteRowAllowNull()).to_equal(row);
			expect(stack->getTimelineCounterAllowNull()).to_equal(static_cast<TimelineCounter*>(f.clip));
		}
		NoteRow loose;
		expect(deluge::bridge::row_stack_of(memory, *f.song, *f.clip, loose)).to_be_null();
	});

	it("finds an instrument clip by its id, and nothing for an id the song does not hold", _ {
		spec::SongFixture f = spec::make_kit_song();
		expect(deluge::bridge::instrument_clip_at(*f.song, deluge::project::ClipId{f.clip->id()})).to_equal(f.clip);
		expect(deluge::bridge::instrument_clip_at(*f.song, deluge::project::ClipId{f.clip->id() + 1000})).to_be_null();
	});

	it("means the current clip for a kit's lanes when it is the kit's, else the kit's active clip", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* kit = static_cast<Kit*>(f.instrument);
		expect(deluge::bridge::lane_clip(*f.song, *kit)).to_equal(f.clip);
		f.song->setCurrentClip(nullptr);
		expect(deluge::bridge::lane_clip(*f.song, *kit)).to_equal(static_cast<InstrumentClip*>(kit->getActiveClip()));
		f.song->setCurrentClip(f.clip);
	});

	it("builds a lane's stack over a clip stack, keeping that stack's clip", _ {
		spec::SongFixture f = spec::make_kit_song();
		Drum* drum = spec::add_drum<MIDIDrum>(f);
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* clip_stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		ModelStackWithThreeMainThings* stack =
		    deluge::bridge::drum_stack_on(*clip_stack, *static_cast<Kit*>(f.instrument), f.clip, *drum->lane());
		expect(stack).not_().to_be_null();
		if (stack != nullptr) {
			expect(stack->getNoteRowAllowNull()).to_equal(f.clip->getNoteRowForDrum(drum));
			expect(stack->getTimelineCounterAllowNull()).to_equal(static_cast<TimelineCounter*>(f.clip));
		}
	});
});

DELUGE_SPEC(row_stack_spec, row_stack, drum_stack, row_lookups)
