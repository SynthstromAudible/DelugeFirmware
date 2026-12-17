/// @file
/// @brief `deluge_app_bench`: the boot hook that runs the DSP benchmarks when the app is built with DELUGE_DSP_BENCH.

#include <libdeluge/app.h>

#if DELUGE_DSP_BENCH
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

#include <array>
#include <cstddef>
#include <cstdint>
#include <libdeluge/system.h>
#include <string_view>
#include <tuple>

namespace {

/// @brief CPSR.I, the IRQ mask bit: bit 7, set while IRQs are masked (ARMv7-A ARM, DDI 0406C.b, B1.3.3).
constexpr uint32_t kCpsrIrqMask = uint32_t{1} << 7;

/// @return True if IRQs are masked: CPSR.I, read with `mrs`.
[[nodiscard]] bool irqs_masked() {
	uint32_t cpsr = 0;
	asm volatile("mrs %0, cpsr" : "=r"(cpsr));
	return (cpsr & kCpsrIrqMask) != 0;
}

/// @brief Prints one line over the log channel, then its newline.
/// @details deluge_log takes a NUL-terminated string, and a line is a view into the runner's buffer, so it is copied
/// into one with room for the terminator.
void log_line(std::string_view line) {
	std::array<char, deluge::bench::kLineCapacity + 1> text{};
	line.copy(text.data(), deluge::bench::kLineCapacity);
	deluge_log(text.data());
	deluge_log("\n");
}

/// @brief Prints the debug authentication status, which says whether the event counters can count.
/// @details See read_dbgauthstatus().
void log_dbgauthstatus() {
	// A plain line first: a fault or hang in the CP14 read below then shows where the run stopped.
	log_line("bench: reading debug authentication");
	std::array<char, deluge::bench::kLineCapacity> buffer{};
	log_line(deluge::bench::format_info_line(buffer, "dbgauthstatus", deluge::bench::read_dbgauthstatus()));
}

} // namespace

extern "C" bool deluge_app_bench(void) noexcept {
	// The protocol times every case with IRQs masked, since an interrupt inside a timed run would land in its
	// counts. The bench masks them itself rather than rely on its caller, and restores the mask it found.
	const bool were_masked = irqs_masked();
	asm volatile("cpsid i" ::: "memory");
	log_dbgauthstatus();
#ifdef DELUGE_RUNTIME_CHECK
	deluge::bench::runtime_check(log_line);
#endif
	deluge::bench::PmuA9 pmu;
#if defined(DELUGE_DSP_BENCH_FLOAT_VOICE) || defined(DELUGE_DSP_BENCH_FLOAT_WARP)                                      \
    || defined(DELUGE_DSP_BENCH_FLOAT_POOL_WARP)
	// The saw bands are built once at boot, before any table oscillator renders: time that one build, caches cold.
	pmu.start();
	const deluge::bench::Sample before = pmu.read();
	deluge::dsp::fp::build_saw_bands();
	const deluge::bench::Sample after = pmu.read();
	{
		std::array<char, deluge::bench::kLineCapacity> buffer{};
		log_line(deluge::bench::format_info_line(buffer, "build_saw_bands_cycles", after.cycles - before.cycles));
	}
#endif
#if defined(DELUGE_DSP_BENCH_FLOAT_WARP) || defined(DELUGE_DSP_BENCH_FLOAT_POOL_WARP)
	// The triangle bands too, timed the same way.
	{
		const deluge::bench::Sample tri_before = pmu.read();
		deluge::dsp::fp::build_tri_bands();
		const deluge::bench::Sample tri_after = pmu.read();
		std::array<char, deluge::bench::kLineCapacity> buffer{};
		log_line(
		    deluge::bench::format_info_line(buffer, "build_tri_bands_cycles", tri_after.cycles - tri_before.cycles));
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
			std::array<char, deluge::bench::kLineCapacity> buffer{};
			log_line(
			    deluge::bench::format_info_line(buffer, b.key, built ? build_after.cycles - build_before.cycles : 0));
		}
	}
	// The build's parts alone: the 256-frame map, and 256 transforms each way at 2048 points.
	{
		const auto timed = [&](std::string_view key, auto&& part) {
			const deluge::bench::Sample part_before = pmu.read();
			part();
			const deluge::bench::Sample part_after = pmu.read();
			std::array<char, deluge::bench::kLineCapacity> buffer{};
			log_line(deluge::bench::format_info_line(buffer, key, part_after.cycles - part_before.cycles));
		};
		timed("wavetable_map_256_cycles", [] { deluge::bench::float_wavetable_map_256(); });
		timed("wavetable_forward_2048_x256_cycles", [] { deluge::bench::float_wavetable_transforms(false, 256); });
		timed("wavetable_inverse_2048_x256_cycles", [] { deluge::bench::float_wavetable_transforms(true, 256); });
	}
#endif
	std::ignore = deluge::bench::run(deluge::bench::cases(deluge::bench::kBenchCaseList),
	                                 {.block_sizes = deluge::bench::kBlockSizes}, pmu, log_line);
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
