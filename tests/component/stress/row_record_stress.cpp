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
// Built and run in the ThreadSanitizer tree (tests/trees/tsan) beside the other stress binaries.
#include "libdeluge/system.h"
#include "libdeluge/tier.h"
#include "playback/move_section.h"
#include "processing/engines/model_retire.h"
#include "project/chunked_pos_vector.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "util/structural_edit_probe.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>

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
struct FreeAtOnce {
	static std::size_t room_for(const Share&, const Share*) noexcept { return 0; }
	static void reserve(std::size_t) noexcept {}
	static void retire(Share* old, const Share*) noexcept { delete old; }
};

Sequence g_model;
deluge::base::concurrency::Publication<Share, FreeAtOnce> g_published;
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

} // namespace

int main() {
	std::thread render(walker);
	std::thread interaction(editor);
	interaction.join();
	render.join();
	return 0;
}
