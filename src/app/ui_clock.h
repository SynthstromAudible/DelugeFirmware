#pragma once

/// @file
/// @brief `deluge::app::UiClock`: the UI's milliseconds, counted off the audio sample counter.

import std.compat;

namespace deluge::app {

/// @brief Milliseconds on the UI's clock: the audio sample counter at 44 samples a millisecond, carried across the
///        counter's wrap. The UI's timers stop when the audio does, as `main`'s did.
class UiClock {
public:
	/// @brief The samples in a millisecond.
	static constexpr uint32_t kSamplesPerMs = 44;

	/// @brief The milliseconds counted by @p samples, the counter's value now.
	/// @details Monotonic: the samples since the last reading are added, so a wrap of the counter carries the count
	///          on rather than restarting it, and the samples short of a millisecond wait for the next reading.
	uint32_t advance(uint32_t samples) {
		const uint64_t pending = uint64_t{pending_} + (samples - last_);
		last_ = samples;
		const uint32_t whole = whole_ms(pending);
		ms_ += whole;
		pending_ = static_cast<uint32_t>(pending - (uint64_t{whole} * kSamplesPerMs));
		return ms_;
	}

private:
	/// @brief `samples / kSamplesPerMs`, without a divide (the A9 has none): a reciprocal's estimate, then the one step
	///        either way it can be off.
	/// @param samples At most a full turn of the counter plus a millisecond short.
	[[nodiscard]] static constexpr uint32_t whole_ms(uint64_t samples) {
		// ⌈2^32 / 44⌉: the estimate is at most one over.
		constexpr uint64_t kReciprocal = ((uint64_t{1} << 32) + kSamplesPerMs - 1) / kSamplesPerMs;
		auto q = static_cast<uint32_t>((samples * kReciprocal) >> 32);
		if (uint64_t{q} * kSamplesPerMs > samples) {
			--q;
		}
		if ((uint64_t{q} + 1) * kSamplesPerMs <= samples) {
			++q;
		}
		return q;
	}

	uint32_t last_ = 0;    ///< The counter at the last reading.
	uint32_t pending_ = 0; ///< Samples counted but short of a millisecond: under `kSamplesPerMs`.
	uint32_t ms_ = 0;      ///< The milliseconds counted.
};

} // namespace deluge::app
