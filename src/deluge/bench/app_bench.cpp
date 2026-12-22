/// @file
/// @brief `deluge_app_bench`: the boot hook that runs the DSP benchmarks when the app is built with DELUGE_DSP_BENCH.

#include <libdeluge/app.h>

#if DELUGE_DSP_BENCH
#include "bench/bench_log.h"
#include "bench/cases.h"
#include "bench/pmu_a9.h"
#include "bench/runner.h"
#ifdef DELUGE_RUNTIME_CHECK
#include "bench/runtime_check.h"
#endif
#if defined(DELUGE_DSP_BENCH_FLOAT_VOICE) || defined(DELUGE_DSP_BENCH_FLOAT_WARP)                                      \
    || defined(DELUGE_DSP_BENCH_FLOAT_POOL_WARP)
#include "dsp/float/osc/saw_bands.h"
#endif
#if defined(DELUGE_DSP_BENCH_FLOAT_WARP) || defined(DELUGE_DSP_BENCH_FLOAT_POOL_WARP)
#include "dsp/float/osc/tri_bands.h"
#endif
#if defined(DELUGE_DSP_BENCH_FLOAT_WAVETABLE)
#include "dsp/float/wavetable/table.h"
#endif
#if defined(DELUGE_DSP_BENCH_PROFILE)
#include "libdeluge/trace.h"
#endif

import std.compat;
import deluge.base.log;
import deluge.base.site;
#if defined(DELUGE_DSP_BENCH_PROFILE)
import deluge.base.profile;
#endif

namespace {

using namespace deluge::log::literals;
using deluge::bench::bench_log;
using deluge::site::capped;

/// @brief CPSR.I, the IRQ mask bit: bit 7, set while IRQs are masked (ARMv7-A ARM, DDI 0406C.b, B1.3.3).
constexpr uint32_t kCpsrIrqMask = uint32_t{1} << 7;

/// @return True if IRQs are masked: CPSR.I, read with `mrs`.
[[nodiscard]] bool irqs_masked() {
	uint32_t cpsr = 0;
	asm volatile("mrs %0, cpsr" : "=r"(cpsr));
	return (cpsr & kCpsrIrqMask) != 0;
}

/// @brief One measurement as a BENCH event; a case of several lanes names its lane count.
void report(const deluge::bench::Result& r) {
	using deluge::bench::Event;
	const auto count = [&](Event which) { return r.delta.events[std::to_underlying(which)]; };
	const auto n = static_cast<uint32_t>(r.n);
	const auto k = static_cast<uint32_t>(r.k);
	if (r.lanes > 1) {
		bench_log::info("BENCH case={case} n={n} lanes={lanes} k={k} cycles={cycles} l1d_refill={l1d_refill} "
		                "inst={inst} dc_stall={dc_stall} issue_empty={issue_empty} neon={neon}"_f,
		                capped<deluge::bench::kMaxCaseNameBytes>(r.name), n, static_cast<uint32_t>(r.lanes), k,
		                r.delta.cycles, count(Event::L1D_REFILL), count(Event::INSTRUCTIONS), count(Event::DC_STALL),
		                count(Event::ISSUE_EMPTY), count(Event::NEON));
	}
	else {
		bench_log::info("BENCH case={case} n={n} k={k} cycles={cycles} l1d_refill={l1d_refill} inst={inst} "
		                "dc_stall={dc_stall} issue_empty={issue_empty} neon={neon}"_f,
		                capped<deluge::bench::kMaxCaseNameBytes>(r.name), n, k, r.delta.cycles,
		                count(Event::L1D_REFILL), count(Event::INSTRUCTIONS), count(Event::DC_STALL),
		                count(Event::ISSUE_EMPTY), count(Event::NEON));
	}
}

/// @brief One value of metadata as a BENCH-INFO event.
void info(std::string_view key, uint32_t value) {
	bench_log::info("BENCH-INFO key={key} value={value:x}"_f, capped<48>(key), value);
}

/// @brief Reports the debug authentication status, which says whether the event counters can count.
/// @details See read_dbgauthstatus().
void log_dbgauthstatus() {
	// An event first: a fault or hang in the CP14 read below then shows where the run stopped.
	bench_log::info("BENCH-STEP reading debug authentication"_f);
	info("dbgauthstatus", deluge::bench::read_dbgauthstatus());
}

#if defined(DELUGE_DSP_BENCH_PROFILE)
/// @brief What the event stream's calls cost a caller: each timed over kCalls calls, less an empty loop of as many,
///        reported as BENCH-INFO cycles for all kCalls. A span is its begin and its end. The audio channel is at trace
///        for the written paths and at info for the gated ones. The stat is reported at the end, so its count shows
///        the adds landed.
void time_emits(deluge::bench::PmuA9& pmu) {
	static_assert(deluge::profile::kCompiled, "build the profile bench at DELUGE_LOG_FLOOR=trace");
	constexpr uint32_t kCalls = 200;
	using audio_log = deluge::log::Channel<"audio">;
	const auto timed = [&](std::string_view key, auto&& call) {
		const deluge::bench::Sample before = pmu.read();
		for (uint32_t i = 0; i < kCalls; ++i) {
			call(i);
		}
		const deluge::bench::Sample after = pmu.read();
		info(key, after.cycles - before.cycles);
	};
	pmu.start();
	timed("emit_empty_x200_cycles", [](uint32_t i) { asm volatile("" ::"r"(i)); });
	timed("trace_now_x200_cycles", [](uint32_t /*i*/) {
		const uint64_t now = deluge_trace_now();
		asm volatile("" ::"r"(static_cast<uint32_t>(now)));
	});
	const uint8_t was = audio_log::level().load();
	// Gated: a log line below the runtime level, and a span below trace.
	audio_log::level().store(std::to_underlying(deluge::log::Level::Info));
	timed("emit_log_gated_x200_cycles", [](uint32_t i) { audio_log::debug("bench gated {n}"_f, i); });
	timed("emit_span_gated_x200_cycles",
	      [](uint32_t /*i*/) { const auto span = deluge::profile::audio::span("bench gated"_f); });
	// Written.
	audio_log::level().store(std::to_underlying(deluge::log::Level::Trace));
	timed("emit_log_x200_cycles", [](uint32_t i) { audio_log::debug("bench log {n}"_f, i); });
	timed("emit_span_x200_cycles",
	      [](uint32_t /*i*/) { const auto span = deluge::profile::audio::span("bench span"_f); });
	timed("emit_counter_x200_cycles", [](uint32_t i) { deluge::profile::audio::count("bench counter"_f, i); });
	timed("stat_add_x200_cycles", [](uint32_t i) { deluge::profile::add<"audio", "bench stat">(i); });
	// The platform's own (Rust) sites: each run is one call that makes kCalls of them, on the platform's `bench`
	// channel, the stat last so the report below shows its adds landed.
	const auto platform = [&](std::string_view key, uint32_t kind) {
		const deluge::bench::Sample before = pmu.read();
		deluge_trace_bench_platform(kind, kCalls);
		const deluge::bench::Sample after = pmu.read();
		info(key, after.cycles - before.cycles);
	};
	platform("rust_empty_x200_cycles", DELUGE_TRACE_BENCH_EMPTY);
	platform("rust_log_gated_x200_cycles", DELUGE_TRACE_BENCH_LOG_GATED);
	platform("rust_span_gated_x200_cycles", DELUGE_TRACE_BENCH_SPAN_GATED);
	platform("rust_log_x200_cycles", DELUGE_TRACE_BENCH_LOG);
	platform("rust_span_x200_cycles", DELUGE_TRACE_BENCH_SPAN);
	platform("rust_counter_x200_cycles", DELUGE_TRACE_BENCH_COUNTER);
	platform("rust_stat_add_x200_cycles", DELUGE_TRACE_BENCH_STAT);
	deluge_stats_report_now();
	audio_log::level().store(was);
}
#endif

} // namespace

extern "C" bool deluge_app_bench(void) noexcept {
	// The protocol times every case with IRQs masked, since an interrupt inside a timed run would land in its
	// counts. The bench masks them itself rather than rely on its caller, and restores the mask it found.
	const bool were_masked = irqs_masked();
	asm volatile("cpsid i" ::: "memory");
	log_dbgauthstatus();
#ifdef DELUGE_RUNTIME_CHECK
	deluge::bench::runtime_check(info);
#endif
	deluge::bench::PmuA9 pmu;
#if defined(DELUGE_DSP_BENCH_FLOAT_VOICE) || defined(DELUGE_DSP_BENCH_FLOAT_WARP)                                      \
    || defined(DELUGE_DSP_BENCH_FLOAT_POOL_WARP)
	// The saw bands are built once at boot, before any table oscillator renders: time that one build, caches cold.
	pmu.start();
	const deluge::bench::Sample before = pmu.read();
	deluge::dsp::fp::build_saw_bands();
	const deluge::bench::Sample after = pmu.read();
	info("build_saw_bands_cycles", after.cycles - before.cycles);
#endif
#if defined(DELUGE_DSP_BENCH_FLOAT_WARP) || defined(DELUGE_DSP_BENCH_FLOAT_POOL_WARP)
	// The triangle bands too, timed the same way.
	{
		const deluge::bench::Sample tri_before = pmu.read();
		deluge::dsp::fp::build_tri_bands();
		const deluge::bench::Sample tri_after = pmu.read();
		info("build_tri_bands_cycles", tri_after.cycles - tri_before.cycles);
	}
#endif
#if defined(DELUGE_DSP_BENCH_FLOAT_WAVETABLE)
	// The float wavetable build, four ways, the transforms built first: each build's cycles, from its first source
	// cycle (generated, standing in for the file's) to its last gain, caches as the previous build left them.
	pmu.start();
	deluge::bench::prepare_float_wavetable_build();
	{
		using deluge::dsp::fp::wavetable::Kind;
		struct Build {
			std::string_view key;
			Kind kind;
			uint32_t frames;
		};
		for (const Build& b : {Build{"build_wavetable_plain_256_cycles", Kind::PLAIN, 256},
		                       Build{"build_wavetable_rotating_256_cycles", Kind::ROTATING, 256},
		                       Build{"build_wavetable_rotating_8_cycles", Kind::ROTATING, 8},
		                       Build{"build_wavetable_plain_300_cycles", Kind::PLAIN, 300}}) {
			const deluge::bench::Sample build_before = pmu.read();
			const bool built = deluge::bench::build_float_wavetable(b.kind, b.frames);
			const deluge::bench::Sample build_after = pmu.read();
			info(b.key, built ? build_after.cycles - build_before.cycles : 0);
		}
	}
	// The build's parts alone: the 256-frame map, and 256 transforms each way at 2048 points.
	{
		const auto timed = [&](std::string_view key, auto&& part) {
			const deluge::bench::Sample part_before = pmu.read();
			part();
			const deluge::bench::Sample part_after = pmu.read();
			info(key, part_after.cycles - part_before.cycles);
		};
		timed("wavetable_map_256_cycles", [] { deluge::bench::float_wavetable_map_256(); });
		timed("wavetable_forward_2048_x256_cycles", [] { deluge::bench::float_wavetable_transforms(false, 256); });
		timed("wavetable_inverse_2048_x256_cycles", [] { deluge::bench::float_wavetable_transforms(true, 256); });
	}
#endif
#if defined(DELUGE_DSP_BENCH_PROFILE)
	time_emits(pmu);
	const std::size_t results = 0;
#else
	const std::size_t results = deluge::bench::run(deluge::bench::cases(deluge::bench::kBenchCaseList),
	                                               {.block_sizes = deluge::bench::kBlockSizes}, pmu, report);
#endif
	bench_log::info("BENCH-DONE cases={cases}"_f, static_cast<uint32_t>(results));
	if (!were_masked) {
		asm volatile("cpsie i" ::: "memory");
	}
	return true;
}

#else

extern "C" bool deluge_app_bench(void) noexcept {
	return false;
}

#endif
