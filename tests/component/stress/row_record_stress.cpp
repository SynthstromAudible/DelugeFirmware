// ThreadSanitizer stress harness for a note row's notes edited with the render running: the real
// deluge::project::ChunkedPosVector (the type of a row's notes) over an element tagged as a row record's (as Note is),
// whose edits the real model hooks (model_hooks.cpp) run without excluding the render (ModelEdit::RowRecord).
//
// Models the real split: an [interaction] editor inserts, erases and rewrites notes in the model's sequence and, each
// round, stages a share of it for the render (as model::RowPublishing hands a clip's rows over); a [render] walker, in
// an AudioExcludedSection as the host render block runs, takes the waiting share and reads every note of it. A write
// that finds its chunk shared copies it first, so the editor's writes and the walker's reads never meet: a write into a
// chunk a share holds is a race, which TSan reports. With STRESS_WALK_MODEL defined the walker reads the model's
// sequence instead, the red case for the harness itself.
//
// With the argument "rows" it runs the row-list leg instead: the editor inserts, erases and swaps the rows of a list
// the render does not walk (a melodic clip's, whose edits report ModelEdit::RowListUnwalked) and stages a copy of its
// records each round, as a clip publishes its row table; the walker plays each table it takes, never the list. With
// STRESS_WALK_MODEL the walker reads the list instead.
//
// With the argument "clips" it runs the clip-record leg: the editor writes, restores and erases the records of a store
// of the clip records' kind (ModelEdit::ClipRecord, as a clip's fields and an audio clip's records are), and stages
// every clip's view (model::ClipView) each round, as a clip's view rides the batch; the walker reads each view it
// takes, never the store, and writes none of the records. That is the render W4 leaves: today's render still writes
// clip records on its tick, so ClipRecord holds it, and W4 flips holdsRender(CLIP_RECORD) with this leg as its proof.
// With STRESS_WALK_MODEL the walker reads the store instead.
//
// Built and run in the ThreadSanitizer tree (tests/trees/tsan) beside the other stress binaries.
#include "libdeluge/system.h"
#include "libdeluge/tier.h"
#include "model/clip/clip_view.h"
#include "playback/move_section.h"
#include "processing/engines/model_retire.h"
#include "project/chunked_pos_vector.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/ordered_pos_vector.h"
#include "project/record_store.h"
#include "project/shared.h"
#include "util/structural_edit_probe.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

import deluge.base.concurrency.publication;

namespace {
std::recursive_mutex g_critical_section;
}

extern "C" void ENTER_CRITICAL_SECTION() noexcept {
	g_critical_section.lock();
}
extern "C" void EXIT_CRITICAL_SECTION() noexcept {
	g_critical_section.unlock();
}
extern "C" bool deluge_in_audio_context() noexcept {
	return false;
}
// The model's retire hook: every thread here is the storage tier, whose payloads go at once.
extern "C" bool deluge_model_row_lists_walked() noexcept {
	return false; // no recording: a list's own flag decides
}
extern "C" DelugeTier deluge_tier_current() noexcept {
	return DELUGE_TIER_STORAGE;
}
void AudioEngine::retireModel(deluge::project::RetireLink* link) noexcept {
	link->destroy(link);
}

namespace deluge::memory {
void* alloc_fast(std::size_t size, std::size_t) {
	return std::malloc(size);
}
void* alloc_sdram(std::size_t size, std::size_t) {
	return std::malloc(size);
}
void* alloc_external(std::size_t size, std::size_t) {
	return std::malloc(size);
}
void* alloc_stealable(std::size_t size, std::size_t) {
	return std::malloc(size);
}
void dealloc(void* p) {
	std::free(p);
}
} // namespace deluge::memory

namespace deluge {
void noteStructuralEdit(StructuralContainer) {
}
void noteIndexedNodeEdit(int32_t) {
}
// The render's model allocations model_hooks.cpp counts: uncounted here
void note_model_allocation() {
}
} // namespace deluge

// The held-edit timing model_hooks.cpp records: unmeasured here
namespace deluge::playback {
void MaskedSpan::record(const char*, uint32_t, const char*, uint32_t) {
}
uint64_t MaskedSpan::nowUs() {
	return 0;
}
} // namespace deluge::playback

namespace {

constexpr uint32_t kMagic = 0x5EED'F00Du;
constexpr int32_t kRounds = 100'000;

/// A note's shape: a row record's element, so its sequence's edits are ModelEdit::RowRecord's.
struct StressNote {
	static constexpr bool kRowRecordElement = true;
	int32_t pos = 0;
	int32_t length = 0;
	uint32_t magic = kMagic;
};
using Sequence = deluge::project::ChunkedPosVector<StressNote>;
static_assert(!deluge::holdsRender(deluge::StructuralContainer::ROW_RECORD));

/// A share of the model's sequence, as a published row holds its notes.
struct Share {
	Sequence notes;
};

/// Frees a share at once: the walker takes the waiting share itself, at the start of a block, so it never reads one
/// displaced.
template <class T>
struct FreeAtOnce {
	static std::size_t room_for(const T&, const T*) noexcept { return 0; }
	static void reserve(std::size_t) noexcept {}
	static void retire(T* old, const T*) noexcept { delete old; }
};

Sequence g_model;
deluge::base::concurrency::Publication<Share, FreeAtOnce<Share>> g_published;

/// A row's shape: a row list's element, so its list's edits are ModelEdit::RowList's.
struct StressRow {
	static constexpr bool kRowListElement = true;
	int32_t pos = 0;
	int32_t notes = 0;
	uint32_t magic = kMagic;
};

/// A list the render does not walk, as a melodic clip's rows: its edits hold nothing.
class RowList : public deluge::project::OrderedPosVector<StressRow> {
public:
	RowList() { set_walks(false); }
	using OrderedPosVector::walks;
};
static_assert(!deluge::holdsRender(deluge::StructuralContainer::ROW_LIST));

/// A clip's published row table: its rows' records, copied.
struct Table {
	std::vector<StressRow> rows;
};

RowList g_rows;
deluge::base::concurrency::Publication<Table, FreeAtOnce<Table>> g_tables;
std::atomic<bool> g_done{false};

void editor() {
	for (int32_t round = 0; round < kRounds; ++round) {
		const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
		const int32_t key = (round * 37) % 4096;
		if (const auto at = g_model.insert_sorted(key)) {
			g_model[static_cast<std::size_t>(*at)] = {.pos = key, .length = round, .magic = kMagic};
		}
		if (g_model.size() > 0) {
			g_model[static_cast<std::size_t>(round) % g_model.size()].length = round; // a write in place, or a copy
		}
		while (g_model.size() > 256) {
			g_model.erase(g_model.begin() + static_cast<std::ptrdiff_t>(g_model.size() / 2));
		}
		g_published.reserve_stage();
		g_published.stage(std::make_unique<Share>(Share{.notes = g_model.share()}));
	}
	g_done.store(true, std::memory_order_release);
}

void walker() {
	uint64_t sum = 0;
	while (!g_done.load(std::memory_order_acquire)) {
		const AudioExcludedSection section;
		(void)g_published.take_staged([](const Share&) { return true; });
#ifdef STRESS_WALK_MODEL
		const Sequence& notes = g_model;
#else
		const Share* share = g_published.current();
		if (share == nullptr) {
			continue;
		}
		const Sequence& notes = share->notes;
#endif
		for (const StressNote& note : notes) {
			if (note.magic != kMagic) {
				std::fprintf(stderr, "row_record_stress: a note read mid-write\n");
				std::abort();
			}
			sum += static_cast<uint64_t>(note.length);
		}
	}
	std::fprintf(stderr, "row_record_stress: %llu\n", static_cast<unsigned long long>(sum));
}

void row_editor() {
	for (int32_t round = 0; round < kRounds; ++round) {
		const int32_t key = (round * 37) % 4096;
		if (const auto at = g_rows.insertSorted(key)) {
			g_rows[static_cast<std::size_t>(*at)] = {.pos = key, .notes = round, .magic = kMagic};
		}
		if (g_rows.size() > 1) {
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::RowList, g_rows.walks()};
			std::swap(g_rows[0], g_rows[g_rows.size() - 1]); // a row drag
		}
		while (g_rows.size() > 128) {
			g_rows.erase(g_rows.begin() + static_cast<std::ptrdiff_t>(g_rows.size() / 2));
		}
		auto table = std::make_unique<Table>();
		table->rows.assign(g_rows.begin(), g_rows.end());
		g_tables.reserve_stage();
		g_tables.stage(std::move(table));
	}
	g_done.store(true, std::memory_order_release);
}

void row_walker() {
	uint64_t sum = 0;
	while (!g_done.load(std::memory_order_acquire)) {
		const AudioExcludedSection section;
		(void)g_tables.take_staged([](const Table&) { return true; });
#ifdef STRESS_WALK_MODEL
		const RowList& rows = g_rows;
#else
		const Table* table = g_tables.current();
		if (table == nullptr) {
			continue;
		}
		const std::vector<StressRow>& rows = table->rows;
#endif
		for (const StressRow& row : rows) {
			if (row.magic != kMagic) {
				std::fprintf(stderr, "row_record_stress: a row read mid-edit\n");
				std::abort();
			}
			sum += static_cast<uint64_t>(row.notes);
		}
	}
	std::fprintf(stderr, "row_record_stress rows: %llu\n", static_cast<unsigned long long>(sum));
}

/// A kit row's params box: no row-list edit moves it, and it outlives every table naming it (RowParams).
///
/// The kit leg models the protocol, not the code: the real row list (OrderedPosVector, unwalked) and the real
/// Publication carry it, but the box, its retire after the render's take and the table stand in for model::RowParams,
/// retire_row_params() and RowPublishing, which need a song. What it shows under TSan is that a row-list edit holding
/// nothing races no render read of a box a taken table names; the real retire queue is covered by the scene specs.
struct StressBox {
	uint32_t magic = kMagic;
	int32_t value = 0;
};

/// A kit row: a row list's element naming its params box.
struct StressKitRow {
	static constexpr bool kRowListElement = true;
	int32_t pos = 0;
	StressBox* params = nullptr;
	uint32_t magic = kMagic;
};

/// A kit's rows, which the render no longer walks: their edits hold nothing.
class KitRowList : public deluge::project::OrderedPosVector<StressKitRow> {
public:
	KitRowList() { set_walks(false); }
	using OrderedPosVector::walks;
};

/// A kit clip's published row table, numbered so the editor knows which tables the render has taken.
struct KitTable {
	uint64_t serial = 0;
	std::vector<StressKitRow> rows;
};

/// A deleted row's box, freed once the render has taken the table that drops it.
struct RetiredBox {
	StressBox* box;
	uint64_t after;
};

KitRowList g_kit_rows;
deluge::base::concurrency::Publication<KitTable, FreeAtOnce<KitTable>> g_kit_tables;
std::atomic<uint64_t> g_kit_taken{0};
std::vector<RetiredBox> g_retired;

void kit_editor() {
	uint64_t serial = 0;
	for (int32_t round = 0; round < kRounds; ++round) {
		const int32_t key = (round * 37) % 4096;
		if (const auto at = g_kit_rows.insertSorted(key)) {
			g_kit_rows[static_cast<std::size_t>(*at)] = {
			    .pos = key, .params = new StressBox{.magic = kMagic, .value = round}, .magic = kMagic};
		}
		if (g_kit_rows.size() > 1) {
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::RowList, g_kit_rows.walks()};
			std::swap(g_kit_rows[0], g_kit_rows[g_kit_rows.size() - 1]); // a row move
		}
		if (!g_kit_rows.empty()) {
			// A relink (NoteRow::setDrum): the row takes a new box, built after the swap and before any table names
			// it, and the old box is retired whole, the render reading it until it takes a table past it
			StressKitRow& relinked = g_kit_rows[static_cast<std::size_t>(round) % g_kit_rows.size()];
			auto* fresh = new StressBox{.magic = kMagic, .value = 0};
			g_retired.push_back({.box = std::exchange(relinked.params, fresh), .after = serial + 1});
			fresh->value = round; // the new drum's params, built with the render live
		}
		while (g_kit_rows.size() > 64) {
			const auto doomed = g_kit_rows.begin() + static_cast<std::ptrdiff_t>(g_kit_rows.size() / 2);
			g_retired.push_back({.box = doomed->params, .after = serial + 1}); // the next table drops it
			g_kit_rows.erase(doomed);
		}
		auto table = std::make_unique<KitTable>();
		table->serial = ++serial;
		table->rows.assign(g_kit_rows.begin(), g_kit_rows.end());
		g_kit_tables.reserve_stage();
		g_kit_tables.stage(std::move(table));
		const uint64_t taken = g_kit_taken.load(std::memory_order_acquire);
		std::erase_if(g_retired, [taken](const RetiredBox& retired) {
			if (retired.after > taken) {
				return false;
			}
			delete retired.box;
			return true;
		});
	}
	g_done.store(true, std::memory_order_release);
}

void kit_walker() {
	uint64_t sum = 0;
	while (!g_done.load(std::memory_order_acquire)) {
		const AudioExcludedSection section;
		(void)g_kit_tables.take_staged([](const KitTable&) { return true; });
		const KitTable* table = g_kit_tables.current();
		if (table == nullptr) {
			continue;
		}
		g_kit_taken.store(table->serial, std::memory_order_release);
		for (const StressKitRow& row : table->rows) {
			if (row.magic != kMagic || row.params->magic != kMagic) {
				std::fprintf(stderr, "row_record_stress: a kit row or its params read mid-edit\n");
				std::abort();
			}
			sum += static_cast<uint64_t>(row.params->value);
		}
	}
	std::fprintf(stderr, "row_record_stress kit rows: %llu\n", static_cast<unsigned long long>(sum));
}

/// A clip's record: plain values, as a clip's fields and an audio clip's record are.
struct StressClip {
	int32_t loop_length = 0;
	int32_t attack = 0;
	uint32_t magic = kMagic;
};
/// A store of clip records, as AudioClipStructure: its map's edits and its records' swaps are of the clip records'
/// kind, which holds the render until W4 (and then holds nothing).
using ClipStore = deluge::project::RecordStore<uint32_t, StressClip, deluge::project::ModelEdit::ClipRecord,
                                               deluge::project::ModelEdit::ClipRecord>;
constexpr uint32_t kClips = 16;

/// A clip's view as the render reads it, and whether it was copied whole.
struct StressView {
	deluge::model::ClipView view;
	uint32_t magic = kMagic;
};
/// One batch's views.
struct Views {
	std::vector<StressView> views;
};

ClipStore g_clips;
deluge::base::concurrency::Publication<Views, FreeAtOnce<Views>> g_views;

void clip_editor() {
	deluge::project::Shared<StressClip> held; // a version an undo step holds: the next write copies it
	for (int32_t round = 0; round < kRounds; ++round) {
		const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
		const auto key = static_cast<uint32_t>(round) % kClips;
		if (round % 3 == 0) {
			held = g_clips.version(key);
		}
		{
			auto record = g_clips.write(key, {});
			record->loop_length = round;
			record->attack = -round;
		}
		if (round % 5 == 0 && held) {
			g_clips.restore(key, held, {}); // an undo puts a version back
		}
		if (round % 7 == 0) {
			g_clips.erase((key + 1) % kClips, {}); // a clip that goes takes its record
		}
		auto views = std::make_unique<Views>();
		views->views.reserve(kClips);
		for (uint32_t k = 0; k < kClips; ++k) {
			if (const StressClip* clip = g_clips.find(k)) {
				views->views.push_back(
				    {.view = {.loop_length = clip->loop_length, .attack = clip->attack}, .magic = clip->magic});
			}
		}
		g_views.reserve_stage();
		g_views.stage(std::move(views));
	}
	held = {};
	g_done.store(true, std::memory_order_release);
}

void clip_walker() {
	uint64_t sum = 0;
	while (!g_done.load(std::memory_order_acquire)) {
		const AudioExcludedSection section;
		(void)g_views.take_staged([](const Views&) { return true; });
#ifdef STRESS_WALK_MODEL
		for (uint32_t k = 0; k < kClips; ++k) {
			const StressClip* clip = g_clips.find(k);
			if (clip == nullptr) {
				continue;
			}
			const StressView view{.view = {.loop_length = clip->loop_length, .attack = clip->attack},
			                      .magic = clip->magic};
#else
		const Views* views = g_views.current();
		if (views == nullptr) {
			continue;
		}
		for (const StressView& view : views->views) {
#endif
			if (view.magic != kMagic) {
				std::fprintf(stderr, "row_record_stress: a clip's view read mid-write\n");
				std::abort();
			}
			sum += static_cast<uint64_t>(view.view.loop_length - view.view.attack);
		}
	}
	std::fprintf(stderr, "row_record_stress clips: %llu\n", static_cast<unsigned long long>(sum));
}

} // namespace

int main(int argc, char** argv) {
	const std::string_view mode = argc > 1 ? std::string_view{argv[1]} : std::string_view{};
	const bool rows = mode == "rows";
	const bool kit = mode == "kit";
	const bool clips = mode == "clips";
	std::thread render(clips ? clip_walker : kit ? kit_walker : rows ? row_walker : walker);
	std::thread interaction(clips ? clip_editor : kit ? kit_editor : rows ? row_editor : editor);
	interaction.join();
	render.join();
	for (const StressKitRow& row : g_kit_rows) {
		delete row.params;
	}
	for (const RetiredBox& retired : g_retired) {
		delete retired.box;
	}
	return 0;
}
