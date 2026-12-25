#pragma once

/// @file
/// @brief When the ui pass wants running again: its absolute deadline, as the delay a scheduler arms.
///
/// @par An absolute deadline against a duration
///
/// The pass answers an **absolute** millisecond deadline (`Shell::next_wake`), recomputed at the bottom of every tick.
/// A scheduler arms a **delay**, so the rule is `deadline - now` in the wrap-safe difference form `Shell` itself uses:
/// a plain `<` across the ~49.7-day `uint32_t` wrap picks the wrong one of two straddling deadlines.
///
///  - **A deadline already past arms the floor, not zero.** It is routine, not an error: the shell asks for `now` for a
///    repaint armed at a zero-millisecond deadline or a fact raised mid-tick, and the tick that just ran was the one it
///    was waiting for.
///  - **Arming earlier than asked is always safe; arming later is not.** The next pass recomputes its deadline from
///    scratch, so an early wake costs one pass and corrects itself. That is why the ceiling may exist at all: a
///    deadline further out is woken early.
///
/// @par Why the floor is 1 ms and not 0
///
/// A zero delay is a busy loop: a pass that keeps asking for `now` would run on every turn of the scheduler. One
/// millisecond runs it at most once a millisecond, and keeps no latency off a press's repaint that matters: frame
/// animations are paced by the shell's frame period, not by this floor.
///
/// @par Nothing due
///
/// With no deadline the pass sleeps until input wakes it, except while the SD routine's lock holds input back: that
/// is a fact outside the shell, which no deadline can express, so the pass polls at the floor until it lets go.

import std.compat;

namespace deluge::app {

/// @brief The shortest delay the pass asks for, in milliseconds: see the file's note on why the floor is 1 ms and not
/// 0.
inline constexpr uint32_t kUiMinRearmMs = 1;
/// @brief The longest, in milliseconds: a deadline further out is woken early, which is always safe.
inline constexpr uint32_t kUiMaxRearmMs = 1000;

/// @brief The delay before the pass runs again.
/// @param deadline The pass's absolute deadline, in milliseconds on its clock; none for nothing due.
/// @param now_ms The clock the pass ran on.
/// @param sd_busy Whether the SD routine's lock holds input back.
/// @return Milliseconds, `kUiMinRearmMs` to `kUiMaxRearmMs`; none to wait for input.
[[nodiscard]] constexpr std::optional<uint32_t> rearm_in_ms(std::optional<uint32_t> deadline, uint32_t now_ms,
                                                            bool sd_busy) {
	if (!deadline) {
		return sd_busy ? std::optional<uint32_t>{kUiMinRearmMs} : std::nullopt;
	}
	const auto in = static_cast<int32_t>(*deadline - now_ms);
	return static_cast<uint32_t>(
	    std::clamp<int32_t>(in, static_cast<int32_t>(kUiMinRearmMs), static_cast<int32_t>(kUiMaxRearmMs)));
}

} // namespace deluge::app
