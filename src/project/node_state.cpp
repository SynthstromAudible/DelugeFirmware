#include "project/node_state.h"

#include <atomic>

namespace deluge::project {

NodeStateId next_node_state() noexcept {
	static std::atomic<uint32_t> last{0};
	uint32_t id = last.fetch_add(1, std::memory_order_relaxed) + 1;
	if (id == 0) { // the counter wrapped: skip the id that means "never written"
		id = last.fetch_add(1, std::memory_order_relaxed) + 1;
	}
	return NodeStateId{id};
}

void note_lane_write() noexcept {
}

} // namespace deluge::project
