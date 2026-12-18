#include "util/structural_edit_probe.h"

#include "definitions.h"
#include "libdeluge/system.h"
#include "memory/heaps.h"

import std.compat;

namespace deluge {
namespace {
std::array<std::atomic<uint32_t>, static_cast<size_t>(StructuralContainer::COUNT_)> unguarded_{};
std::array<std::atomic<uint32_t>, static_cast<size_t>(StructuralContainer::COUNT_)> noted_{};
std::array<std::atomic<uint32_t>, static_cast<size_t>(StructuralContainer::COUNT_)> render_{};
std::atomic<uint32_t> loneIndexed_{0};
/// @brief Whether an edit of @p kind must hold the render off: the render reads lanes and param stores only through
/// what is published to it, so theirs are noted and never unguarded.
constexpr bool holdsRender(StructuralContainer kind) {
	return kind != StructuralContainer::LANE_NODES && kind != StructuralContainer::PARAM_STORE
	       && kind != StructuralContainer::NODE_KERNEL;
}

} // namespace

void noteStructuralEdit([[maybe_unused]] StructuralContainer kind) {
#if ALPHA_OR_BETA_VERSION
	noted_[static_cast<size_t>(kind)].fetch_add(1, std::memory_order_relaxed);
	// The render's own edits need no section: nothing that edits these preempts it. On the host it renders on a
	// thread deluge_in_audio_context() does not see, so the render tier is told by onRenderTier().
	if (deluge::memory::onRenderTier()) {
		render_[static_cast<size_t>(kind)].fetch_add(1, std::memory_order_relaxed);
	}
	else if (holdsRender(kind) && deluge_audio_excluded_depth() == 0) {
		unguarded_[static_cast<size_t>(kind)].fetch_add(1, std::memory_order_relaxed);
	}
#endif
}

void noteIndexedNodeEdit(int32_t editDepth) {
#if ALPHA_OR_BETA_VERSION
	// Called from inside the op's own guard, which is one level of the depth; a compound edit around it is a second.
	if (!deluge::memory::onRenderTier() && editDepth < 2) {
		loneIndexed_.fetch_add(1, std::memory_order_relaxed);
	}
#endif
}

uint32_t loneIndexedNodeEdits() {
	return loneIndexed_.load(std::memory_order_relaxed);
}

uint32_t unguardedStructuralEdits(StructuralContainer kind) {
	return unguarded_[static_cast<size_t>(kind)].load(std::memory_order_relaxed);
}

uint32_t notedStructuralEdits(StructuralContainer kind) {
	return noted_[static_cast<size_t>(kind)].load(std::memory_order_relaxed);
}

uint32_t renderStructuralEdits(StructuralContainer kind) {
	return render_[static_cast<size_t>(kind)].load(std::memory_order_relaxed);
}

uint32_t unguardedStructuralEditsTotal() {
	uint32_t total = 0;
	for (const auto& count : unguarded_) {
		total += count.load(std::memory_order_relaxed);
	}
	return total;
}

} // namespace deluge

/// [task] C ABI for the host harnesses' exit report: deluge::unguardedStructuralEditsTotal().
extern "C" uint32_t deluge_unguarded_structural_edits_total(void) {
	return deluge::unguardedStructuralEditsTotal();
}
