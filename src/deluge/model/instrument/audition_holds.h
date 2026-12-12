#pragma once
/// @file
/// @brief The clip grid's audition holds: the drum each display row's audition pad holds, so a choking drum spares
///        the drums the user is auditioning. The slots are lock-free: a choke runs where a note-on does, on the audio
///        tier, and a drum may be freed on any tier.

#include "board_layout.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

class Drum;

namespace deluge::model::live_note {

namespace detail {
/// @brief Each display row's held drum; null when the row holds none.
inline std::array<std::atomic<const Drum*>, kDisplayHeight> audition_slots{};
} // namespace detail

/// @brief Marks @p drum held by the clip grid's audition on display row @p y. Called on the UI tier.
inline void audition_hold(uint8_t y, const Drum& drum) {
	if (y < detail::audition_slots.size()) {
		detail::audition_slots[y].store(&drum, std::memory_order_release);
	}
}

/// @brief Ends row @p y's audition hold. Called on the UI tier.
inline void audition_release(uint8_t y) {
	if (y < detail::audition_slots.size()) {
		detail::audition_slots[y].store(nullptr, std::memory_order_release);
	}
}

/// @brief Ends every audition hold.
inline void audition_release_all() {
	for (std::atomic<const Drum*>& slot : detail::audition_slots) {
		slot.store(nullptr, std::memory_order_release);
	}
}

/// @brief Ends every hold of @p drum: a drum being freed. Safe on any tier.
inline void audition_forget(const Drum& drum) {
	for (std::atomic<const Drum*>& slot : detail::audition_slots) {
		const Drum* held = &drum;
		(void)slot.compare_exchange_strong(held, nullptr, std::memory_order_acq_rel);
	}
}

/// @return True while any row's audition holds @p drum. Safe on the audio tier.
[[nodiscard]] inline bool auditioned(const Drum& drum) {
	return std::ranges::any_of(detail::audition_slots, [&drum](const std::atomic<const Drum*>& slot) {
		return slot.load(std::memory_order_acquire) == &drum;
	});
}

} // namespace deluge::model::live_note
