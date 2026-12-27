#include "util/render_model_writes.h"

#include "definitions.h"
#include "memory/heaps.h"

import std.compat;

namespace deluge {
namespace {
std::array<std::atomic<uint32_t>, static_cast<size_t>(ModelWriteSite::COUNT_)> render_writes_{};
std::atomic<uint32_t> render_allocations_{0};
std::atomic<uint32_t> probed_note_rows_{0};
} // namespace

void note_model_write([[maybe_unused]] ModelWriteSite site) {
#if ALPHA_OR_BETA_VERSION
	if (memory::onRenderTier()) {
		render_writes_[static_cast<size_t>(site)].fetch_add(1, std::memory_order_relaxed);
	}
#endif
}

uint32_t render_model_writes(ModelWriteSite site) {
	return render_writes_[static_cast<size_t>(site)].load(std::memory_order_relaxed);
}

uint32_t render_record_writes() {
	return render_model_writes(ModelWriteSite::NOTE_ROW) + render_model_writes(ModelWriteSite::CLIP_FIELDS);
}

uint32_t render_note_row_faults() {
	return render_model_writes(ModelWriteSite::NOTE_ROW) - probed_note_rows_.load(std::memory_order_relaxed);
}

RenderWriteProbe::RenderWriteProbe() : note_rows_at_{render_model_writes(ModelWriteSite::NOTE_ROW)} {
}

RenderWriteProbe::~RenderWriteProbe() {
	probed_note_rows_.fetch_add(render_model_writes(ModelWriteSite::NOTE_ROW) - note_rows_at_,
	                            std::memory_order_relaxed);
}

void note_model_allocation() {
#if ALPHA_OR_BETA_VERSION
	if (memory::onRenderTier()) {
		render_allocations_.fetch_add(1, std::memory_order_relaxed);
	}
#endif
}

uint32_t render_model_allocations() {
	return render_allocations_.load(std::memory_order_relaxed);
}

} // namespace deluge

extern "C" uint32_t deluge_render_note_row_writes(void) {
	return deluge::render_model_writes(deluge::ModelWriteSite::NOTE_ROW);
}

extern "C" uint32_t deluge_render_note_row_faults(void) {
	return deluge::render_note_row_faults();
}
