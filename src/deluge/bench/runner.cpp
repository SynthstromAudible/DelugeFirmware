#include "bench/runner.h"

import std.compat;

namespace deluge::bench {
namespace {

/// @brief `measured - calibration`, each counter saturating at zero.
[[nodiscard]] Sample less_calibration(const Sample& measured, const Sample& calibration) {
	const auto less = [](uint32_t value, uint32_t subtrahend) -> uint32_t {
		return value > subtrahend ? value - subtrahend : 0;
	};
	Sample result{.cycles = less(measured.cycles, calibration.cycles), .events = {}};
	for (std::size_t i = 0; i < kEventCount; ++i) {
		result.events[i] = less(measured.events[i], calibration.events[i]);
	}
	return result;
}

/// @brief Steps 2 to 4 of the protocol: restart the counters, warm up, and time @p k blocks.
/// @return The raw delta of the timed blocks.
[[nodiscard]] Sample measure(const Case& c, std::size_t n, std::size_t k, const RunConfig& config, Counters& counters) {
	counters.start();
	const std::size_t warmup_blocks = config.warmup_blocks(n);
	for (std::size_t i = 0; i < warmup_blocks; ++i) {
		c.block(c.context, n);
	}
	const Sample before = counters.read();
	for (std::size_t i = 0; i < k; ++i) {
		c.block(c.context, n);
	}
	const Sample after = counters.read();
	return after - before;
}

/// A case's timed blocks and their delta.
struct Timed {
	std::size_t k;
	Sample delta;
};

/// @brief Times @p c at K blocks, halving them while a counter counts past 2^32 from the restart, where a delta modulo
/// 2^32 may be short; one block is reported as it counts.
[[nodiscard]] Timed measure_fitting(const Case& c, std::size_t n, const RunConfig& config, Counters& counters) {
	std::size_t k = config.timed_blocks;
	Sample delta = measure(c, n, k, config, counters);
	while (counters.wrapped() && k > 1) {
		k /= 2;
		delta = measure(c, n, k, config, counters);
	}
	return {.k = k, .delta = delta};
}

/// @brief The calibration's component.
EmptyComponent empty_component;

/// @brief The calibration: the timing loop around an empty block, through the same trampoline as every case.
constinit const Case kCalibration = make_case("calibration", empty_component);

} // namespace

void EmptyComponent::setup(std::size_t /*n*/) {
	asm volatile("");
}

void EmptyComponent::block(std::size_t /*n*/) {
	asm volatile("");
}

const Case& calibration() {
	return kCalibration;
}

std::size_t run(std::span<const Case> cases, const RunConfig& config, Counters& counters, ResultSink sink) {
	std::size_t results = 0;
	// The first measurement runs the counter reads and the timing loop for the first time, from cold caches; its
	// result is discarded, so the first block size's calibration is measured warm, as every later one is.
	if (!config.block_sizes.empty()) {
		const std::size_t first = config.block_sizes.front();
		kCalibration.setup(kCalibration.context, first);
		std::ignore = measure(kCalibration, first, config.timed_blocks, config, counters);
	}
	for (const std::size_t n : config.block_sizes) {
		kCalibration.setup(kCalibration.context, n);
		const Sample calibration_delta = measure(kCalibration, n, config.timed_blocks, config, counters);
		sink({.name = kCalibration.name,
		      .n = n,
		      .k = config.timed_blocks,
		      .lanes = kCalibration.lanes,
		      .delta = calibration_delta});
		++results;

		for (const Case& c : cases) {
			c.setup(c.context, n);
			const Timed timed = measure_fitting(c, n, config, counters);
			// Fewer blocks than K: the calibration at those blocks, so the loop's own cost subtracted is theirs
			const Sample calibration_at_k = timed.k == config.timed_blocks
			                                    ? calibration_delta
			                                    : measure(kCalibration, n, timed.k, config, counters);
			const Sample delta = less_calibration(timed.delta, calibration_at_k);
			sink({.name = c.name, .n = n, .k = timed.k, .lanes = c.lanes, .delta = delta});
			++results;
		}
	}
	return results;
}

} // namespace deluge::bench
