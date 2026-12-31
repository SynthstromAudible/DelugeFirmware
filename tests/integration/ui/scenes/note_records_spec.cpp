// A row's notes live in its model record: a bound row reads and writes them there, a clone's rows hold copies of their
// own, a kit row deleted and brought back keeps them, an unbound row holds its own, a take records
// past one chunk and into the middle of a dense row, and a song with a long row saves and loads it unchanged.
#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/record_note.h"
#include "model/edits/reversible_edit.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "ports/clip_edits.h"
#include "project/capture_stores.h"
#include "project/doc_clip.h"
#include "project/doc_note_row.h"
#include "project/lane_write_scope.h"
#include "project/note_address.h"
#include "project/note_probability.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/unrecorded.h"
#include "storage/document_format.h"
#include "support/live_notes.h"
#include "support/note_edit_rig.h"
#include "support/pattern_card.h"
#include "support/song_fixture.h"
#include "support/song_load.h"
#include "ui/scenes/root_kinds.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
namespace ne = deluge::ui::test::note_edit;
namespace project = deluge::project;

namespace {

/// The pitch every melodic leg writes on.
constexpr int32_t kPitch = 60;

/// The positions of @p notes, in order.
template <typename Notes>
std::vector<int32_t> keys_of(const Notes& notes) {
	std::vector<int32_t> keys;
	for (const Note& note : notes) {
		keys.push_back(note.pos);
	}
	return keys;
}

/// The record of @p row in its clip's records, found by the row's id; null for none.
const project::DocNoteRow* record_of(const InstrumentClip& clip, const NoteRow& row) {
	if (clip.docClip_ == nullptr || !row.row_id()) {
		return nullptr;
	}
	for (const project::DocNoteRow& record : clip.docClip_->note_rows) {
		if (record.row_id == row.row_id()) {
			return &record;
		}
	}
	return nullptr;
}

/// @p clip's row at @p pitch; null for none.
NoteRow* row_at(InstrumentClip& clip, int32_t pitch = kPitch) {
	return clip.getNoteRowForYNote(pitch);
}

/// A synth song whose clip holds notes at 0, 24 and 48 on kPitch.
spec::SongFixture three_notes() {
	spec::SongFixture f = spec::make_synth_song();
	for (const int32_t pos : {0, 24, 48}) {
		spec::add_note(f.clip, kPitch, pos, 12);
	}
	return f;
}

/// A synth song whose clip's kPitch row holds @p count notes, 24 ticks apart: past several chunks.
spec::SongFixture long_row(int32_t count) {
	spec::SongFixture f = spec::make_synth_song();
	for (int32_t i = 0; i < count; i++) {
		spec::add_note(f.clip, kPitch, i * 24, 12);
	}
	return f;
}

/// A clone of @p f's clip, added after it in the session list.
InstrumentClip* clone_of(spec::SongFixture& f) {
	deluge::edits::Context ctx{*f.song, f.song->project};
	const project::LaneWriteScope fresh{project::LaneWrite::Fresh};
	deluge::edits::AddClip add{project::TrackId{f.instrument->id().value_or(0)}, deluge::model::ClipList::SESSION, 1,
	                           project::ClipId{f.clip->id()}};
	(void)add.apply(ctx);
	return static_cast<InstrumentClip*>(f.song->live.clips.session_clips[1]);
}

/// The kit clip's row on pad row @p y, by its address.
project::NoteRowAddress kit_row_address(uint8_t y) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	const NoteRow* row = clip->getNoteRowOnScreen(y, currentSong);
	return row != nullptr ? deluge::bridge::address_of(*clip, *row).value_or(project::NoteRowAddress{})
	                      : project::NoteRowAddress{};
}

/// The current clip's row whose id is @p id; null for none.
const NoteRow* row_with_id(project::NoteRowId id) {
	for (const NoteRow& row : getCurrentInstrumentClip()->noteRows) {
		if (row.row_id() == id) {
			return &row;
		}
	}
	return nullptr;
}

} // namespace

// clang-format off
describe note_records("a row's notes, held in its model record", ${
	it("holds a bound row's notes in its record", _ {
		spec::SongFixture f = three_notes();
		NoteRow* row = row_at(*f.clip);
		expect(row).not_().to_be_null();
		const project::DocNoteRow* record = row != nullptr ? record_of(*f.clip, *row) : nullptr;
		expect(record).not_().to_be_null();
		if (row == nullptr || record == nullptr) {
			return;
		}
		expect(keys_of(record->notes)).to_equal(std::vector<int32_t>{0, 24, 48});
		expect(static_cast<const void*>(&row->notes())).to_equal(static_cast<const void*>(&record->notes));
	});

	it("clones a clip's notes once and keeps them apart", _ {
		spec::SongFixture f = three_notes();
		InstrumentClip* clone = clone_of(f);
		spec::add_note(clone, kPitch, 72, 12);
		NoteRow* original = row_at(*f.clip);
		NoteRow* copy = row_at(*clone);
		expect(copy).not_().to_be_null();
		if (original == nullptr || copy == nullptr) {
			return;
		}
		expect(keys_of(original->notes())).to_equal(std::vector<int32_t>{0, 24, 48});
		const project::DocNoteRow* record = record_of(*clone, *copy);
		expect(record).not_().to_be_null();
		if (record != nullptr) {
			expect(keys_of(record->notes)).to_equal(std::vector<int32_t>{0, 24, 48, 72});
			expect(static_cast<const void*>(&copy->notes())).to_equal(static_cast<const void*>(&record->notes));
		}
	});

	it("a captured row version shares its end chunks", _ {
		spec::SongFixture f = long_row(300);
		NoteRow* row = row_at(*f.clip);
		const project::DocNoteRow* record = row != nullptr ? record_of(*f.clip, *row) : nullptr;
		expect(record).not_().to_be_null();
		if (record == nullptr) {
			return;
		}
		const project::NoteRowAddress address = deluge::bridge::address_of(*f.clip, *row).value_or(project::NoteRowAddress{});
		const project::Shared<project::DocNoteRow> version = f.song->project.note_row_version(address);
		expect(static_cast<bool>(version)).to_be_true();
		if (!version) {
			return;
		}
		const std::size_t last = record->notes.chunk_count() - 1;
		expect(std::pair{version->notes.shares_chunk_with(record->notes, 0),
		                 version->notes.shares_chunk_with(record->notes, last)})
		    .to_equal(std::pair{true, true});
	});

	it("a restore shares the version's chunks", _ {
		spec::SongFixture f = long_row(300);
		NoteRow* row = row_at(*f.clip);
		const project::DocNoteRow* record = row != nullptr ? record_of(*f.clip, *row) : nullptr;
		expect(record).not_().to_be_null();
		if (record == nullptr) {
			return;
		}
		const project::NoteRowAddress address = deluge::bridge::address_of(*f.clip, *row).value_or(project::NoteRowAddress{});
		const project::Shared<project::DocNoteRow> version = project::Shared<project::DocNoteRow>::make(record->version());
		project::NoteRowRecords::restore(f.song->project, address, version, deluge::project::kUnrecorded);
		const project::DocNoteRow* restored = record_of(*f.clip, *row);
		expect(restored).not_().to_be_null();
		if (restored == nullptr) {
			return;
		}
		const std::size_t last = restored->notes.chunk_count() - 1;
		expect(std::pair{restored->notes.shares_chunk_with(version->notes, 0),
		                 restored->notes.shares_chunk_with(version->notes, last)})
		    .to_equal(std::pair{true, true});
	});

	it("a clone's rows share chunks until one writes", _ {
		spec::SongFixture f = long_row(300);
		InstrumentClip* clone = clone_of(f);
		NoteRow* original = row_at(*f.clip);
		NoteRow* copy = clone != nullptr ? row_at(*clone) : nullptr;
		expect(copy).not_().to_be_null();
		if (original == nullptr || copy == nullptr) {
			return;
		}
		const project::DocNoteRow* from = record_of(*f.clip, *original);
		const project::DocNoteRow* cloned = record_of(*clone, *copy);
		expect(cloned).not_().to_be_null();
		if (from == nullptr || cloned == nullptr) {
			return;
		}
		const bool shared_at_clone = cloned->notes.shares_chunk_with(from->notes, 0);
		spec::add_note(f.clip, kPitch, 1, 6);
		expect(std::tuple{shared_at_clone, keys_of(cloned->notes).size(), cloned->notes.shares_chunk_with(from->notes, 0)})
		    .to_equal(std::tuple{true, std::size_t{300}, false});
	});

	it("copies a bound row with no notes of its own, so a clone's record copy is the notes' one copy", _ {
		spec::SongFixture f = three_notes();
		NoteRow* original = row_at(*f.clip);
		expect(original).not_().to_be_null();
		if (original == nullptr) {
			return;
		}
		const NoteRow copy{*original};
		expect(copy.notes().empty()).to_be_true();
		expect(keys_of(original->notes())).to_equal(std::vector<int32_t>{0, 24, 48});
	});

	it("keeps a deleted kit row's notes through its undo", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const project::NoteRowAddress address = kit_row_address(2);
		const NoteRow* before = row_with_id(address.row);
		expect(before).not_().to_be_null();
		const std::vector<int32_t> keys = before != nullptr ? keys_of(before->notes()) : std::vector<int32_t>{};
		expect(keys.empty()).to_be_false();
		expect(deluge::ports::clip_edits().delete_kit_row(address)).to_be_true();
		expect(row_with_id(address.row)).to_be_null();
		(void)actionLogger.undo();
		const NoteRow* after = row_with_id(address.row);
		expect(after).not_().to_be_null();
		if (after != nullptr) {
			expect(keys_of(after->notes())).to_equal(keys);
		}
	});

	it("keeps an unbound row's notes in the row, and hands them to a record it binds and back", _ {
		NoteRow row{kPitch};
		expect(row.write_notes().insert_sorted(10).has_value()).to_be_true();
		expect(keys_of(row.notes())).to_equal(std::vector<int32_t>{10});
		project::DocNoteRow record;
		row.bindDocNoteRow(&record);
		expect(keys_of(record.notes)).to_equal(std::vector<int32_t>{10});
		expect(static_cast<const void*>(&row.notes())).to_equal(static_cast<const void*>(&record.notes));
		row.bindDocNoteRow(nullptr);
		expect(keys_of(row.notes())).to_equal(std::vector<int32_t>{10});
		expect(record.notes.empty()).to_be_true();
	});

	it("records a take into a row past one chunk, and its undo takes every note back", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, kPitch, 0, 1);
		f.clip->setLoopLength(1536);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{*f.song, f.song->project};
		NoteRow* row = row_at(*f.clip);
		const project::NoteRowAddress address =
		    row != nullptr ? deluge::bridge::address_of(*f.clip, *row).value_or(project::NoteRowAddress{})
		                   : project::NoteRowAddress{};
		std::vector<int32_t> taken{0};
		for (int32_t n = 1; n <= 80; n++) {
			expect(spec::record_live_note(*f.song, *f.clip, kPitch, n * 12)).not_().to_equal(0);
			taken.push_back(n * 12);
		}
		row = row_at(*f.clip);
		expect(row != nullptr ? keys_of(row->notes()) : std::vector<int32_t>{}).to_equal(taken);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		row = row_at(*f.clip);
		expect(row != nullptr ? keys_of(row->notes()) : std::vector<int32_t>{}).to_equal(std::vector<int32_t>{0});
		actionLogger.deleteAllLogs();
	});

	it("overdubs a take into the middle of a dense row, splitting its full chunks, and its undo takes it back", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->setLoopLength(1536);
		std::vector<int32_t> before;
		for (int32_t n = 0; n < 120; n++) {
			spec::add_note(f.clip, kPitch, n * 12, 1);
			before.push_back(n * 12);
		}
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{*f.song, f.song->project};
		NoteRow* row = row_at(*f.clip);
		const project::NoteRowAddress address =
		    row != nullptr ? deluge::bridge::address_of(*f.clip, *row).value_or(project::NoteRowAddress{})
		                   : project::NoteRowAddress{};
		std::vector<int32_t> taken = before;
		for (int32_t n = 10; n < 100; n++) {
			expect(spec::record_live_note(*f.song, *f.clip, kPitch, n * 12 + 6)).not_().to_equal(0);
			taken.push_back(n * 12 + 6);
		}
		std::ranges::sort(taken);
		row = row_at(*f.clip);
		expect(row != nullptr ? keys_of(row->notes()) : std::vector<int32_t>{}).to_equal(taken);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		row = row_at(*f.clip);
		expect(row != nullptr ? keys_of(row->notes()) : std::vector<int32_t>{}).to_equal(before);
		actionLogger.deleteAllLogs();
	});

	it("saves and loads a 2,001-note row unchanged, the load holding no room past its notes", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->setLoopLength(8192);
		std::vector<int32_t> keys;
		for (int32_t n = 0; n < 2001; n++) {
			spec::add_note(f.clip, kPitch, n * 4, 2);
			keys.push_back(n * 4);
		}
		// Whole notes, as a load makes them, so the text a reload saves is the text saved
		for (Note& note : row_at(*f.clip)->write_notes()) {
			note.probability = static_cast<uint8_t>(project::kProbabilityValueCount);
			note.lift = project::kDefaultLift;
		}
		const std::string text = spec::saved_json(*f.song);
		expect(text.empty()).to_be_false();
		Song* loaded = spec::load_song(text, deluge::storage::DocumentFormat::JSON);
		expect(loaded).not_().to_be_null();
		if (loaded == nullptr) {
			return;
		}
		auto* clip = static_cast<InstrumentClip*>(loaded->live.clips.session_clips[0]);
		NoteRow* row = clip != nullptr ? row_at(*clip) : nullptr;
		expect(row != nullptr ? keys_of(row->notes()) : std::vector<int32_t>{}).to_equal(keys);
		// A load holds the notes it read and no room past them
		expect(row != nullptr ? row->notes().capacity() : 0).to_equal(keys.size());
		expect(spec::saved_json(*loaded)).to_equal(text);
	});
});
// clang-format on

DELUGE_SPEC(note_records_spec, note_records)
