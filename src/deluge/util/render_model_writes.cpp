#include "util/render_model_writes.h"

#include "definitions.h"
#include "memory/heaps.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace deluge {
namespace {
std::array<std::atomic<uint32_t>, static_cast<size_t>(ModelWriteSite::COUNT_)> render_writes_{};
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

} // namespace deluge
