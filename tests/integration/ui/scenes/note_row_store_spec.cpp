// The note-row store an undo step holds versions of: a bound row read as a version sharing its notes, a version put
// into a present row, an absent melodic row made under its record's id, a row dropped for no version, a version onto
// an absent kit row or a held pitch refused, and a recording clip's row read sharing every chunk.
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/record_projection.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_access.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "project/capture_stores.h"
#include "project/doc_note_row.h"
#include "project/note_address.h"
#include "project/row_access.h"
#include "project/shared.h"
#include "project/unrecorded.h"
#include "support/pattern_card.h"
#include "support/song_fixture.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
namespace project = deluge::project;
using project::NoteRowRecords;

namespace {

constexpr int32_t kPitch = 60;

/// A synth song whose clip holds notes at 0, 24 and 48 on kPitch.
spec::SongFixture three_notes() {
	spec::SongFixture f = spec::make_synth_song();
	for (const int32_t pos : {0, 24, 48}) {
		spec::add_note(f.clip, kPitch, pos, 12);
	}
	return f;
}

/// The address of @p clip's row at kPitch; empty for none.
project::NoteRowAddress address_at(InstrumentClip& clip) {
	const NoteRow* row = clip.getNoteRowForYNote(kPitch);
	return row != nullptr ? deluge::bridge::address_of(clip, *row).value_or(project::NoteRowAddress{})
	                      : project::NoteRowAddress{};
}

template <typename Notes>
std::vector<int32_t> keys_of(const Notes& notes) {
	std::vector<int32_t> keys;
	for (const auto& note : notes) {
		keys.push_back(note.pos);
	}
	return keys;
}

/// @p clip's row whose id is @p address's; null for none.
const NoteRow* row_with_id(InstrumentClip& clip, const project::NoteRowAddress& address) {
	return clip.find_row(address.row);
}

} // namespace

// clang-format off
describe note_row_store("the note rows an undo step holds versions of", ${
	it("reads a bound row as a version that shares every chunk of its notes", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->setLoopLength(3072);
		for (int32_t n = 0; n < 200; n++) {
			spec::add_note(f.clip, kPitch, n * 12, 1);
		}
		const project::NoteRowAddress address = address_at(*f.clip);
		const project::Shared<project::DocNoteRow> version = NoteRowRecords::live(f.song->project, address);
		expect(static_cast<bool>(version)).to_be_true();
		const NoteRow* row = row_with_id(*f.clip, address);
		expect(row).not_().to_be_null();
		if (!version || row == nullptr) {
			return;
		}
		const std::size_t last = row->notes().chunk_count() - 1;
		expect(last).to_be_greater_than(1UZ);
		expect(version->notes.size()).to_equal(200UZ);
		expect(std::tuple{version->notes.shares_chunk_with(row->notes(), 0),
		                  version->notes.shares_chunk_with(row->notes(), 1),
		                  version->notes.shares_chunk_with(row->notes(), last)})
		    .to_equal(std::tuple{true, true, true});
	});

	it("reads a row's squares without copying the chunks a version shares", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->setLoopLength(3072);
		for (int32_t n = 0; n < 200; n++) {
			spec::add_note(f.clip, kPitch, n * 12, 1);
		}
		const project::NoteRowAddress address = address_at(*f.clip);
		const project::Shared<project::DocNoteRow> version = NoteRowRecords::live(f.song->project, address);
		NoteRow* row = f.clip->getNoteRowForYNote(kPitch);
		expect(row).not_().to_be_null();
		if (!version || row == nullptr) {
			return;
		}
		std::array<int32_t, kDisplayWidth + 1> edges{};
		for (int32_t x = 0; x <= kDisplayWidth; x++) {
			edges[x] = x * 150;
		}
		std::array<SquareInfo, kDisplayWidth> info{};
		row->getRowSquareInfo(3072, edges, info);
		SquareInfo one{};
		row->getSquareInfo(7, 3072, edges, one);
		expect(info[7].numNotes).to_be_greater_than(0);
		expect(one.numNotes).to_equal(info[7].numNotes);
		expect(version->notes.shares_chunk_with(row->notes(), 1)).to_be_true();
		expect(version->notes.shares_chunk_with(row->notes(), 2)).to_be_true();
	});

	it("puts a version's notes and fields into a present row", _ {
		spec::SongFixture f = three_notes();
		const project::NoteRowAddress address = address_at(*f.clip);
		const project::Shared<project::DocNoteRow> live = NoteRowRecords::live(f.song->project, address);
		expect(static_cast<bool>(live)).to_be_true();
		if (!live) {
			return;
		}
		project::DocNoteRow changed = live->version();
		changed.muted = true;
		changed.notes.erase(changed.notes.begin() + 1);
		NoteRowRecords::restore(f.song->project, address, project::Shared<project::DocNoteRow>::make(changed.version()), deluge::project::kUnrecorded);
		const NoteRow* row = row_with_id(*f.clip, address);
		expect(row).not_().to_be_null();
		if (row != nullptr) {
			expect(keys_of(row->notes())).to_equal(std::vector<int32_t>{0, 48});
			expect(row->muted()).to_be_true();
		}
	});

	it("carries a restored row's fields into a copy of the row and past its unbinding", _ {
		spec::SongFixture f = three_notes();
		const project::NoteRowAddress address = address_at(*f.clip);
		const project::Shared<project::DocNoteRow> live = NoteRowRecords::live(f.song->project, address);
		expect(static_cast<bool>(live)).to_be_true();
		if (!live) {
			return;
		}
		project::DocNoteRow changed = live->version();
		changed.muted = true;
		changed.colour_offset = 7;
		changed.loop_length_if_independent = 96;
		changed.sequence_direction = SequenceDirection::REVERSE;
		NoteRowRecords::restore(f.song->project, address, project::Shared<project::DocNoteRow>::make(changed.version()), deluge::project::kUnrecorded);
		NoteRow* row = f.clip->getNoteRowForYNote(kPitch);
		expect(row).not_().to_be_null();
		if (row == nullptr) {
			return;
		}
		const NoteRow copy{*row};
		expect(copy.muted()).to_be_true();
		expect(copy.colourOffset()).to_equal(int8_t{7});
		expect(copy.loopLengthIfIndependent()).to_equal(96);
		expect(copy.sequenceDirectionMode()).to_equal(SequenceDirection::REVERSE);
		auto* record = const_cast<project::DocNoteRow*>(f.song->project.read_note_row(address));
		row->bindDocNoteRow(nullptr, nullptr);
		expect(row->muted()).to_be_true();
		expect(row->colourOffset()).to_equal(int8_t{7});
		expect(row->loopLengthIfIndependent()).to_equal(96);
		expect(row->sequenceDirectionMode()).to_equal(SequenceDirection::REVERSE);
		row->bindDocNoteRow(record, &f.song->project); // the fixture's teardown finds it bound
	});

	it("reads a bound row's fields from its record alone", _ {
		spec::SongFixture f = three_notes();
		const project::NoteRowAddress address = address_at(*f.clip);
		auto* record = const_cast<project::DocNoteRow*>(f.song->project.read_note_row(address));
		NoteRow* row = f.clip->getNoteRowForYNote(kPitch);
		expect(record).not_().to_be_null();
		expect(row).not_().to_be_null();
		if (record == nullptr || row == nullptr) {
			return;
		}
		project::NoteDefaults defaults = record->note_defaults;
		defaults.probability = 7;
		// Written into the record alone, as an undo's restore writes it
		record->muted = true;
		record->colour_offset = 9;
		record->loop_length_if_independent = 48;
		record->sequence_direction = SequenceDirection::PINGPONG;
		record->note_defaults = defaults;
		expect(std::tuple{row->muted(), row->colourOffset(), row->loopLengthIfIndependent(), row->sequenceDirectionMode(),
		                  row->note_defaults() == defaults})
		    .to_equal(std::tuple{true, int8_t{9}, int32_t{48}, SequenceDirection::PINGPONG, true});
	});

	it("makes an absent melodic row under its record's id", _ {
		spec::SongFixture f = three_notes();
		const project::NoteRowAddress address = address_at(*f.clip);
		const project::Shared<project::DocNoteRow> live = NoteRowRecords::live(f.song->project, address);
		int32_t place = 0;
		expect(f.clip->find_row(address.row, &place)).not_().to_be_null();
		(void)f.clip->detachNoteRowAtIndex(place);
		expect(row_with_id(*f.clip, address)).to_be_null();
		NoteRowRecords::restore(f.song->project, address, live, deluge::project::kUnrecorded);
		const NoteRow* row = row_with_id(*f.clip, address);
		expect(row).not_().to_be_null();
		if (row != nullptr) {
			expect(static_cast<int32_t>(row->y())).to_equal(kPitch);
			expect(keys_of(row->notes())).to_equal(std::vector<int32_t>{0, 24, 48});
		}
	});

	it("drops a row for no version", _ {
		spec::SongFixture f = three_notes();
		const project::NoteRowAddress address = address_at(*f.clip);
		NoteRowRecords::restore(f.song->project, address, project::Shared<project::DocNoteRow>{}, deluge::project::kUnrecorded);
		expect(row_with_id(*f.clip, address)).to_be_null();
		expect(static_cast<bool>(NoteRowRecords::live(f.song->project, address))).to_be_false();
	});

	it("admits a version onto an absent kit row, which its record makes", _ {
		spec::SongFixture f = spec::make_kit_song();
		spec::make_current(f.song);
		(void)spec::add_drum<SoundDrum>(f);
		expect(f.clip->noteRows.empty()).to_be_false();
		if (f.clip->noteRows.empty()) {
			return;
		}
		const project::NoteRowAddress address =
		    deluge::bridge::address_of(*f.clip, f.clip->noteRows[0]).value_or(project::NoteRowAddress{});
		const project::Shared<project::DocNoteRow> live = NoteRowRecords::live(f.song->project, address);
		(void)f.clip->detachNoteRowAtIndex(0);
		const deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::Follow<NoteRowRecords>::admits_among(ctx, address, live, {})).to_be_true();
		spec::make_current(nullptr);
	});

	it("refuses a made row whose pitch another row holds", _ {
		spec::SongFixture f = three_notes();
		const project::NoteRowAddress address = address_at(*f.clip);
		const project::Shared<project::DocNoteRow> live = NoteRowRecords::live(f.song->project, address);
		int32_t place = 0;
		expect(f.clip->find_row(address.row, &place)).not_().to_be_null();
		(void)f.clip->detachNoteRowAtIndex(place);
		spec::add_note(f.clip, kPitch, 0, 12);
		expect(address_at(*f.clip).row).not_().to_equal(address.row);
		const deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::Follow<NoteRowRecords>::admits_among(ctx, address, live, {})).to_be_false();
	});

	it("admits a made row whose pitch a row the step puts back elsewhere holds", _ {
		spec::SongFixture f = three_notes();
		const project::NoteRowAddress address = address_at(*f.clip);
		const project::Shared<project::DocNoteRow> live = NoteRowRecords::live(f.song->project, address);
		int32_t place = 0;
		expect(f.clip->find_row(address.row, &place)).not_().to_be_null();
		(void)f.clip->detachNoteRowAtIndex(place);
		spec::add_note(f.clip, kPitch, 0, 12);
		const project::NoteRowAddress holder = address_at(*f.clip);
		project::DocNoteRow elsewhere = NoteRowRecords::live(f.song->project, holder)->version();
		elsewhere.y = static_cast<int16_t>(kPitch - 1);
		project::PairsOf<NoteRowRecords> pairs;
		pairs.push_back({.key = holder,
		                 .before = project::Shared<project::DocNoteRow>::make(std::move(elsewhere)),
		                 .after = NoteRowRecords::live(f.song->project, holder)});
		pairs.push_back({.key = address, .before = live, .after = {}});
		const deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::Follow<NoteRowRecords>::admits_among(ctx, address, live, pairs)).to_be_true();
	});

	it("reads a recording clip's row sharing every chunk", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->setLoopLength(3072);
		for (int32_t n = 0; n < 200; n++) {
			spec::add_note(f.clip, kPitch, n * 12, 1);
		}
		const project::NoteRowAddress address = address_at(*f.clip);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		const project::Shared<project::DocNoteRow> version = NoteRowRecords::live(f.song->project, address);
		f.clip->abortRecording();
		const NoteRow* row = row_with_id(*f.clip, address);
		expect(static_cast<bool>(version)).to_be_true();
		expect(row).not_().to_be_null();
		if (!version || row == nullptr) {
			return;
		}
		const std::size_t last = row->notes().chunk_count() - 1;
		expect(last).to_be_greater_than(std::size_t{1});
		expect(std::tuple{version->notes.shares_chunk_with(row->notes(), 0),
		                  version->notes.shares_chunk_with(row->notes(), 1),
		                  version->notes.shares_chunk_with(row->notes(), last)})
		    .to_equal(std::tuple{true, true, true});
	});
});
// clang-format on

DELUGE_SPEC(note_row_store_spec, note_row_store)
