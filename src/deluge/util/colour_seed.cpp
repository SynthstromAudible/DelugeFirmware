#include "util/colour_seed.h"

#include "project/colour_key.h"

#include <atomic>
#include <cstdint>
#include <optional>

#if !defined(DELUGE_HOST) && defined(__arm__)
#include "libdeluge/clock.h" // deluge_clock_now
#endif

namespace deluge {
namespace {
/// The pin: bit 32 set when pinned, the seed in the low 32 bits. One word, so a load on a storage task reads it whole.
std::atomic<uint64_t> g_pin{0};
constexpr uint64_t kPinned = uint64_t{1} << 32;
} // namespace

uint32_t initial_colour_seed() {
	const uint64_t pin = g_pin.load(std::memory_order_relaxed);
	if ((pin & kPinned) != 0) {
		return static_cast<uint32_t>(pin);
	}
#if !defined(DELUGE_HOST) && defined(__arm__)
	return static_cast<uint32_t>(deluge_clock_now());
#else
	return project::kHostColourSeed;
#endif
}

void pin_colour_seed(std::optional<uint32_t> seed) {
	g_pin.store(seed ? (kPinned | *seed) : 0, std::memory_order_relaxed);
}

} // namespace deluge
