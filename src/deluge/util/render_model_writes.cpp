#include "util/render_model_writes.h"

#include "definitions.h"
#include "memory/heaps.h"

import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge {
namespace {
std::array<std::atomic<uint32_t>, static_cast<size_t>(ModelWriteSite::COUNT_)> render_writes_{};
std::atomic<uint32_t> render_allocations_{0};
std::atomic<uint32_t> probed_note_rows_{0};
std::atomic<uint32_t> row_reads_{0};
std::atomic<uint32_t> row_read_faults_{0};
std::atomic<uint32_t> row_list_reads_{0};
std::atomic<uint32_t> row_list_read_faults_{0};
std::atomic<int32_t> read_probes_{0};
std::atomic<int32_t> off_limits_{0};
std::atomic<int32_t> published_probes_{0};
std::atomic<void (*)()> row_read_hook_{nullptr};
std::atomic<uint32_t> clip_field_reads_{0};
std::atomic<uint32_t> clip_field_read_faults_{0};
std::atomic<void (*)()> clip_field_read_hook_{nullptr};
std::atomic<uint32_t> clip_list_reads_{0};
std::atomic<uint32_t> output_list_reads_{0};
std::atomic<uint32_t> settings_reads_{0};
std::atomic<uint32_t> settings_read_faults_{0};
std::atomic<void (*)()> settings_read_hook_{nullptr};
#ifdef DELUGE_HOST
std::atomic<uint32_t> plays_unseeded_{0};
#endif

/// @brief A render read counted in @p reads, and in @p faults outside a probe, running @p hook there (@p fail on a
///        device image).
/// @return Whether the caller reads the published value.
template <class Fail>
bool note_record_read([[maybe_unused]] std::atomic<uint32_t>& reads, [[maybe_unused]] std::atomic<uint32_t>& faults,
                      [[maybe_unused]] std::atomic<void (*)()>& hook, [[maybe_unused]] Fail fail) {
	if (!memory::onRenderTier()) {
		return false;
	}
#if ALPHA_OR_BETA_VERSION
	reads.fetch_add(1, std::memory_order_relaxed);
	if (read_probes_.load(std::memory_order_relaxed) != 0) {
		return false; // a read made on purpose: of the model
	}
	if (published_probes_.load(std::memory_order_relaxed) != 0) {
		return true; // a read made on purpose: of what a fault reads
	}
	faults.fetch_add(1, std::memory_order_relaxed);
#if defined(DELUGE_HOST)
	if (void (*run)() = hook.load(std::memory_order_relaxed); run != nullptr) {
		run();
	}
#else
	fail();
#endif
#endif
	return true;
}
} // namespace

namespace detail {
void clip_fields_record_read() noexcept {
	static_cast<void>(note_record_read(clip_field_reads_, clip_field_read_faults_, clip_field_read_hook_,
	                                   [] { contract::fail("E495"_f); }));
}

void count_clip_list_read() noexcept {
	if (memory::onRenderTier()) {
		clip_list_reads_.fetch_add(1, std::memory_order_relaxed);
	}
}

void count_output_list_read() noexcept {
	if (memory::onRenderTier()) {
		output_list_reads_.fetch_add(1, std::memory_order_relaxed);
	}
}
} // namespace detail

RenderReads render_reads() noexcept {
	return {.clip_fields = clip_field_reads_.load(std::memory_order_relaxed),
	        .clip_lists = clip_list_reads_.load(std::memory_order_relaxed),
	        .outputs = output_list_reads_.load(std::memory_order_relaxed)};
}

bool note_row_record_read() {
	return note_record_read(row_reads_, row_read_faults_, row_read_hook_, [] { contract::fail("E485"_f); });
}

bool note_settings_record_read() {
	return note_record_read(settings_reads_, settings_read_faults_, settings_read_hook_,
	                        [] { contract::fail("E492"_f); });
}

uint32_t render_clip_field_read_faults() noexcept {
	return clip_field_read_faults_.load(std::memory_order_relaxed);
}

void (*set_clip_field_read_hook(void (*hook)()) noexcept)() {
	return clip_field_read_hook_.exchange(hook, std::memory_order_relaxed);
}

void excuse_clip_field_read_faults(uint32_t faults) noexcept {
	clip_field_read_faults_.fetch_sub(faults, std::memory_order_relaxed);
}

uint32_t render_settings_read_faults() {
	return settings_read_faults_.load(std::memory_order_relaxed);
}

uint32_t render_settings_reads() {
	return settings_reads_.load(std::memory_order_relaxed);
}

void set_settings_read_hook(void (*hook)()) noexcept {
	settings_read_hook_.store(hook, std::memory_order_relaxed);
}

#ifdef DELUGE_HOST
void note_plays_unseeded() noexcept {
	if (memory::onRenderTier()) {
		plays_unseeded_.fetch_add(1, std::memory_order_relaxed);
	}
}

uint32_t render_plays_unseeded() noexcept {
	return plays_unseeded_.load(std::memory_order_relaxed);
}
#endif

uint32_t render_row_read_faults() {
	return row_read_faults_.load(std::memory_order_relaxed);
}

void render_row_list_read() noexcept {
	row_list_reads_.fetch_add(1, std::memory_order_relaxed);
	if (read_probes_.load(std::memory_order_relaxed) == 0 && published_probes_.load(std::memory_order_relaxed) == 0) {
		row_list_read_faults_.fetch_add(1, std::memory_order_relaxed);
	}
}

RowListOffLimits::RowListOffLimits() noexcept {
	off_limits_.fetch_add(1, std::memory_order_relaxed);
}

RowListOffLimits::~RowListOffLimits() {
	off_limits_.fetch_sub(1, std::memory_order_relaxed);
}

bool row_list_off_limits() noexcept {
	return off_limits_.load(std::memory_order_relaxed) != 0;
}

uint32_t render_row_list_read_faults() noexcept {
	return row_list_read_faults_.load(std::memory_order_relaxed);
}

uint32_t render_row_list_reads() noexcept {
	return row_list_reads_.load(std::memory_order_relaxed);
}

uint32_t render_row_reads() {
	return row_reads_.load(std::memory_order_relaxed);
}

void set_row_read_hook(void (*hook)()) noexcept {
	row_read_hook_.store(hook, std::memory_order_relaxed);
}

RenderReadProbe::RenderReadProbe(Reads reads) : reads_{reads} {
	(reads_ == Reads::Model ? read_probes_ : published_probes_).fetch_add(1, std::memory_order_relaxed);
}

RenderReadProbe::~RenderReadProbe() {
	(reads_ == Reads::Model ? read_probes_ : published_probes_).fetch_sub(1, std::memory_order_relaxed);
}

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

namespace {
/// The render's note-row record writes: a row's notes, or a take row's length.
uint32_t note_row_writes() {
	return render_model_writes(ModelWriteSite::NOTE_ROW) + render_model_writes(ModelWriteSite::ROW_LENGTH);
}
} // namespace

uint32_t render_note_row_faults() {
	return note_row_writes() - probed_note_rows_.load(std::memory_order_relaxed);
}

RenderWriteProbe::RenderWriteProbe() : note_rows_at_{note_row_writes()} {
}

RenderWriteProbe::~RenderWriteProbe() {
	probed_note_rows_.fetch_add(note_row_writes() - note_rows_at_, std::memory_order_relaxed);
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

extern "C" uint32_t deluge_render_clip_field_reads(void) {
	return deluge::render_reads().clip_fields;
}

extern "C" uint32_t deluge_render_clip_field_read_faults(void) {
	return deluge::render_clip_field_read_faults();
}

extern "C" uint32_t deluge_render_clip_list_reads(void) {
	return deluge::render_reads().clip_lists;
}

extern "C" uint32_t deluge_render_output_list_reads(void) {
	return deluge::render_reads().outputs;
}

extern "C" uint32_t deluge_render_row_read_faults(void) {
	return deluge::render_row_read_faults();
}

extern "C" uint32_t deluge_render_row_list_read_faults(void) {
	return deluge::render_row_list_read_faults();
}

extern "C" uint32_t deluge_render_settings_read_faults(void) {
	return deluge::render_settings_read_faults();
}

#ifdef DELUGE_HOST
extern "C" uint32_t deluge_render_plays_unseeded(void) {
	return deluge::render_plays_unseeded();
}
#endif

extern "C" uint32_t deluge_render_note_row_faults(void) {
	return deluge::render_note_row_faults();
}
