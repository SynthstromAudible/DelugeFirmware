#pragma once

/// @file
/// @brief The DSP benchmark runner: the measurement protocol every case is timed by, and the results it reports.
///
/// **The protocol.** For each block size n, and for each case at that size:
///  1. the case's `setup` configures its component for n, fills its inputs and leaves it in the state it documents;
///  2. the counters are restarted, and the case renders RunConfig::warmup_blocks(n) blocks untimed: at least
///     kWarmupSamples samples, so its code, tables and buffers are resident at every block size, and at least
///     `min_warmup_blocks` blocks, so its state settles into the steady state it documents;
///  3. the counters are read, the case renders `timed_blocks` (K) consecutive blocks, and the counters are read again;
///  4. the difference of the two readings, modulo 2^32, is the case's raw delta; where a counter counted 2^32 or more
///     since the restart (Counters::wrapped()), the delta may be short, so steps 2 to 4 run again at half the blocks,
///     until none does or one block is timed, and K in the result is the blocks timed;
///  5. the calibration's delta at the same n and K is subtracted from it, each counter saturating at zero;
///  6. the result is reported to the caller's sink.
///
/// **The calibration** is a case made by make_case() over an EmptyComponent, timed first at each block size through
/// the same loop, the same indirect call, the same trampoline into the component's `block` and the same two reads as
/// every other case. Its delta is the cost of the measurement itself, so subtracting it leaves the cost of the
/// component's blocks alone. It is reported raw, named `calibration`, so the table shows how much was subtracted. A
/// real case can measure under it by a few cycles of noise; that counter is reported as zero rather than wrapping to
/// near 2^32.
///
/// **The discarded calibration.** Before the first block size, run() times the calibration once more at that size and
/// discards the result. The image starts with its caches cold, so the first measurement runs the counter reads and
/// the timing loop from memory; timed as the first size's calibration, that cost would be subtracted from no case
/// and every row at the first size would keep part of the measurement's own cost. The discarded run takes it, so
/// every calibration, the first size's included, is measured warm.
///
/// **The results.** Each measurement is reported as a Result: the case's name, the block size n, the blocks timed K,
/// the case's lane count N and the counter deltas, less the calibration's. A case of N lanes renders blocks of n
/// frames, N samples each; its counts stay totals per block of frames, and a reader divides them by K·n·N for figures
/// per channel-sample. run() returns how many results it reported, the calibration's included. The runner formats
/// nothing and allocates nothing: the device's caller logs each result as a `BENCH` event (app_bench.cpp), which
/// tools/dsp_bench.py tabulates.
///
/// **Interrupts and events.** The runner does not mask interrupts: its caller does so before calling run(). Nor does
/// its caller choose the events: the Counters do. run() calls Counters::start() at the start of every measurement,
/// and start() programs the events, zeroes every counter and enables them (PmuA9::start() on the device).

#include "bench/counters.h"

import std.compat;

namespace deluge::bench {

/// @brief One measurement: a case at a block size.
struct Result {
	std::string_view name; ///< The case's name.
	std::size_t n;         ///< The block size, in samples (frames, for several lanes).
	std::size_t k;         ///< The blocks timed.
	std::size_t lanes;     ///< The case's lane count.
	Sample delta;          ///< The counts over the K blocks, less the calibration's (the calibration's own: raw).
};

/// @brief Receives each result, in the order run() measures them.
using ResultSink = void (*)(const Result& result);

/// @brief Receives one value of metadata about a run: a register, a hash or a count, under a name without spaces.
/// The device logs each as a `BENCH-INFO` event; none is a measurement.
using InfoSink = void (*)(std::string_view key, uint32_t value);

/// @brief The longest case name a BENCH event carries whole, in bytes: the device logs a name as text of at most this
/// many bytes, so every case's name is held to it.
inline constexpr std::size_t kMaxCaseNameBytes = 48;

/// @brief A case: a name, and the functions that prepare and render one block of its component.
///
/// The component is reached through `context`, so the case table is an array of plain structs whose every call goes
/// through one indirect call, as the calibration's does; make_case() builds one from a typed component, so no caller
/// writes the cast.
struct Case {
	std::string_view name;                       ///< The case's name in its results; no spaces.
	void* context;                               ///< The component the functions act on.
	void (*setup)(void* context, std::size_t n); ///< Configures for blocks of n, fills inputs, leaves it ready.
	void (*block)(void* context, std::size_t n); ///< Renders one block of n samples (frames, for several lanes).
	std::size_t lanes = 1;                       ///< The channel-samples in each of the n: a frame's lane count.
};

/// @brief Whether a component declares a member named `kLanes`, of any type.
template <typename Component>
concept declares_lanes = requires { Component::kLanes; };

/// @brief A component a case can time: it prepares for a block size, then renders blocks of that size. A `kLanes` it
/// declares is a `std::size_t`, so that one of another type is rejected rather than read as one lane.
template <typename Component>
concept Benchable = requires(Component& component, std::size_t n) {
	{ component.setup(n) } -> std::same_as<void>;
	{ component.block(n) } -> std::same_as<void>;
} && (!declares_lanes<Component> || std::same_as<std::remove_cv_t<decltype(Component::kLanes)>, std::size_t>);

/// @brief A component's lane count: its `kLanes` when it declares one, else 1.
template <typename Component>
inline constexpr std::size_t lanes_of = 1;

/// @brief A component's lane count: its `kLanes` when it declares one, else 1.
template <declares_lanes Component>
inline constexpr std::size_t lanes_of<Component> = Component::kLanes;

/// @brief Builds a case that times `component`.
/// @param name The case's name in its results; no spaces.
/// @param component The component; it must outlive every run() of the case. A component renders frames of N lanes
/// when it declares `static constexpr std::size_t kLanes = N`.
/// @return A case whose `setup` and `block` call the component's own, with the component's lane count.
template <Benchable Component>
[[nodiscard]] constexpr Case make_case(std::string_view name, Component& component) {
	static_assert(lanes_of<Component> >= 1, "a case renders at least one lane");
	return Case{
	    .name = name,
	    .context = &component,
	    .setup = [](void* context, std::size_t n) { static_cast<Component*>(context)->setup(n); },
	    .block = [](void* context, std::size_t n) { static_cast<Component*>(context)->block(n); },
	    .lanes = lanes_of<Component>,
	};
}

/// @brief The calibration's component: a `setup` and a `block` that do nothing.
/// @details Both are defined out of line, as every case's are, so the calibration's trampoline makes the same call
/// a case's makes. Each body is an empty `asm volatile`, which emits no instruction but keeps the optimiser from
/// proving the call has no effect and removing it.
class EmptyComponent {
public:
	/// @brief Does nothing.
	void setup(std::size_t n);
	/// @brief Does nothing.
	void block(std::size_t n);
};

/// @brief The calibration case.
/// @return make_case() over an EmptyComponent, named `calibration`: the case run() times first at each block size.
[[nodiscard]] const Case& calibration();

/// @brief The fewest samples a case renders untimed before its timed blocks, at any block size.
/// @details Counted in samples rather than blocks so that a small block size warms up as far as a large one: a fixed
/// count of blocks would leave the smallest size's case touching only a few hundred samples' worth of its tables
/// before it is timed, while larger sizes inherit them resident.
inline constexpr std::size_t kWarmupSamples = 512;

/// @brief What run() measures: the block sizes, and how many blocks warm up and are timed at each.
struct RunConfig {
	std::span<const std::size_t> block_sizes;    ///< The block sizes, in samples; the device runs {32, 64, 128}.
	std::size_t warmup_samples = kWarmupSamples; ///< The fewest samples rendered untimed before the timed blocks.
	std::size_t min_warmup_blocks = 4;           ///< The fewest blocks rendered untimed before the timed blocks.
	std::size_t timed_blocks = 64;               ///< Blocks timed together: K.

	/// @brief The blocks rendered untimed at a block size.
	/// @param n The block size, in samples.
	/// @return max(`min_warmup_blocks`, ⌈`warmup_samples` ÷ n⌉); `min_warmup_blocks` when n is 0.
	[[nodiscard]] constexpr std::size_t warmup_blocks(std::size_t n) const {
		const std::size_t by_samples = n == 0 ? 0 : (warmup_samples + n - 1) / n;
		return by_samples > min_warmup_blocks ? by_samples : min_warmup_blocks;
	}

	/// @brief The blocks a case renders from its setup to the end of its timed blocks at a block size.
	/// @param n The block size, in samples.
	/// @return warmup_blocks(n) + `timed_blocks`.
	[[nodiscard]] constexpr std::size_t blocks_per_run(std::size_t n) const { return warmup_blocks(n) + timed_blocks; }
};

/// @brief Times every case at every block size by the protocol above.
/// @param cases The cases, in the order they are measured at each block size.
/// @param config The block sizes and block counts.
/// @param counters The counters to time with; run() calls their start(), which programs and enables their events,
/// before every measurement.
/// @param sink Receives each result.
/// @return The number of results reported, the calibration's included.
std::size_t run(std::span<const Case> cases, const RunConfig& config, Counters& counters, ResultSink sink);

} // namespace deluge::bench
