#pragma once

/// @file
/// @brief The DSP benchmark's case list: one case per DSP library component, each configured as the voice configures
/// it.
///
/// **Buffers.** Every case reads and writes the same statically allocated SRAM blocks: two q31 input blocks and one
/// q31 output block of kMaxBlock samples, one stereo block of kMaxBlock frames, and a lanes input and output block of
/// kMaxBlock frames of up to kMaxLanes lanes. Each case's `setup` fills the inputs it reads from a fixed-seed
/// SeededNoise, so every run times the same data, and a case measures the SRAM working set the voice renders in.
///
/// **Lanes.** A case of N lanes declares `kLanes = N` and renders blocks of n frames, N samples each; the runner
/// divides its cycles by N as well, so its cps is per channel-sample, comparable with the mono case of its kernel.
///
/// **Seven lists.** The device prints about 70 lines over RTT before it drops some, so the cases come in seven lists,
/// each run at every block size: the kernels (one case per component), the lanes (each `Linked` case beside the mono
/// case of its kernel), the chain (stages run as separate passes beside the same stages as one `Chain`), the delay
/// (the whole delay block over real tapes), the filters (each filter and the filter set, as a voice runs them) and the
/// compressor (fully wet and blended, as its owners call it) and the mod FX (each type as its owners render it through
/// `effects::ModFx`). A bench image runs one, chosen by the CMake cache string DELUGE_DSP_BENCH_CASES, and builds only
/// that list's cases.
///
/// **State at timing.** The runner warms each case up before timing it, so what is timed is the case's steady
/// state. Each case's documentation says what that state is; the host spec checks each through its component's
/// public accessors.
///
/// **Rates.** Phase increments are UQ0.32 cycles per sample at 44.1 kHz: `frequency · 2^32 / 44100`.

#include "bench/analog_drum_cases.h"
#include "bench/layered_drum_cases.h"
#include "bench/macro_cases.h"
#include "bench/memory_cases.h"
#include "bench/physical_cases.h"
#include "bench/reference_impulse_response.h"
#include "bench/runner.h"
#include "bench/serialization_cases.h"
import deluge.instruments.modern.audio.pool;

import std.compat;
import deluge.dsp.core;
import argon;
import deluge.dsp.vector;
import deluge.dsp.drivers;
import deluge.dsp.fixed.mix;
import deluge.dsp.fixed.vca;
import deluge.dsp.fixed.interpolation;
import deluge.dsp.fixed.shaping;
import deluge.dsp.fixed.osc;
import deluge.dsp.fixed.filter;
import deluge.dsp.fixed.wavetable;
import deluge.dsp.fixed.delay;
import deluge.dsp.fixed.dynamics;
import deluge.dsp.fp.math;
import deluge.dsp.fp.osc;
import deluge.dsp.fp.filter;
import deluge.dsp.fp.vca;
import deluge.dsp.fp.mod;
import deluge.dsp.fp.envelope;
import deluge.dsp.fp.wavetable;
import deluge.dsp.fp.warp;

namespace deluge::bench {

using dsp::StereoSample;

/// @brief The block sizes the device times every case at, in samples.
inline constexpr std::array<std::size_t, 3> kBlockSizes{32, 64, 128};

/// @brief The largest block a case renders, in samples (or frames): the buffers' size.
inline constexpr std::size_t kMaxBlock = 128;
static_assert(std::ranges::max(kBlockSizes) == kMaxBlock);

/// @brief The most samples a case renders from its setup to the end of its timed blocks, over kBlockSizes at the
/// runner's defaults: the warm-up and the K timed blocks, at the size where they come to most.
/// @details A case whose state drifts across a run stays representative for this many samples. At the defaults the
/// sizes run 80 blocks of 32 (2,560 samples), 72 of 64 (4,608) and 68 of 128 (8,704).
inline constexpr std::size_t kSamplesPerRun = [] {
	std::size_t most = 0;
	for (const std::size_t n : kBlockSizes) {
		most = std::max(most, RunConfig{}.blocks_per_run(n) * n);
	}
	return most;
}();
static_assert(kSamplesPerRun == 8'704);

/// @brief A4, 440 Hz: the mid-range pitch the band-limited and wavetable cases play at.
inline constexpr uint32_t kA4Increment = 42'852'282;
/// @brief A3, 220 Hz.
inline constexpr uint32_t kA3Increment = 21'426'141;
/// @brief A1, 55 Hz: inside the crude saw and square region (band index below 6, increments up to 7,040,929).
inline constexpr uint32_t kA1Increment = 5'356'535;

/// @brief The post-effect volume a mod FX or granular block starts from, Q27: half full scale, just under 8× unity.
inline constexpr dsp::Q<27> kEffectStartVolume = scale_shr_floor<1>(dsp::Q<27>::max());

/// @brief The input block every case's first input reads.
/// @return kMaxBlock samples, filled by the case's setup.
[[nodiscard]] std::span<const dsp::Q<31>, kMaxBlock> input_a();

/// @brief The input block a mixer's second input reads.
/// @return kMaxBlock samples, filled by the case's setup.
[[nodiscard]] std::span<const dsp::Q<31>, kMaxBlock> input_b();

/// @brief The block every mono case writes.
/// @return kMaxBlock samples.
[[nodiscard]] std::span<const dsp::Q<31>, kMaxBlock> output();

/// @brief The stereo block the stereo case processes in place.
/// @return kMaxBlock frames, filled by the case's setup.
[[nodiscard]] std::span<const StereoSample, kMaxBlock> stereo();

/// @brief The most lanes a lanes case renders.
inline constexpr std::size_t kMaxLanes = 8;

/// @brief The block every lanes case reads: kMaxBlock frames of kMaxLanes lanes, interleaved.
/// @return kMaxBlock · kMaxLanes samples, filled by the case's setup.
[[nodiscard]] std::span<const dsp::Q<31>, kMaxBlock * kMaxLanes> lanes_input();

/// @brief The block every lanes case writes: kMaxBlock frames of kMaxLanes lanes, interleaved.
/// @return kMaxBlock · kMaxLanes samples.
[[nodiscard]] std::span<const dsp::Q<31>, kMaxBlock * kMaxLanes> lanes_output();

/// @brief The lanes blocks' first n frames of N lanes: the spans a lanes case's component renders between.
/// @details Built at setup, as BlockSpans are. The blocks are q31 storage viewed as frames, whose layout is N q31 in
/// lane order (deluge.dsp.core's Frame), as `as_frames` views the app's interleaved buffers.
template <class F>
struct FrameSpans {
	dsp::Signal<F> in;  ///< lanes_input's first n frames.
	dsp::Buffer<F> out; ///< lanes_output's first n frames.
};

/// @brief The shared blocks' first n samples: the spans a mono case's component renders between.
/// @details A case builds these at setup, for the block size it is set up for, so that its timed `block` passes them
/// by copy and makes no call besides its component's own: whether building a span inlines is the app inliner's choice,
/// and a call there is one the calibration would not cancel.
struct BlockSpans {
	std::span<const dsp::Q<31>> a; ///< input_a's first n samples.
	std::span<const dsp::Q<31>> b; ///< input_b's first n samples.
	std::span<dsp::Q<31>> out;     ///< The output block's first n samples.
};

/// @brief A Q31 gain: the reference processor kernel, as in the Mono and Stereo unit specs.
struct Gain {
	using value_type = dsp::Q<31>; ///< A sample.
	using step_type = dsp::Q<31>;  ///< One sample per step.
	/// @brief The gain to apply.
	struct Settings {
		dsp::Q<31> gain; ///< In [-1, 1); Q<31>::max() is unity.
	};
	/// @brief The gain, as configured.
	struct Coefficients {
		dsp::Q<31> gain; ///< In [-1, 1).
	};
	/// @brief A gain is stateless.
	struct State {};
	/// @param s The settings.
	/// @return The gain, unchanged.
	static Coefficients coefficients(const Settings& s) { return {.gain = s.gain}; }
	/// @return @p x · gain, Q31: the Q30 high word moved to Q31, wrapping at −1 · −1.
	[[gnu::always_inline]] static dsp::Q<31> step(const Coefficients& c, const dsp::EmptyBlock& /*block*/,
	                                              State& /*state*/, dsp::Q<31> x) {
		return mul_as_wrap<dsp::Q<31>>(x, c.gain);
	}
};
static_assert(dsp::processor_kernel<Gain>);

/// @brief Gain on four lanes at a time: the reference Argon processor kernel.
/// @details One saturating doubling high multiply (`vqdmulh`) per vector: the high word of 2 · x · gain, so it keeps
/// the bit Gain's shift clears and differs from Gain in the LSB wherever that bit is set; it saturates −1 · −1, which
/// Gain wraps.
struct VecGain {
	using value_type = dsp::Q<31>;   ///< A sample.
	using step_type = dsp::QVec<31>; ///< One vector of four samples per step.
	using Settings = Gain::Settings;
	using Coefficients = Gain::Coefficients;
	/// @brief A gain is stateless.
	struct State {};
	/// @param s The settings.
	/// @return The gain, unchanged.
	static Coefficients coefficients(const Settings& s) { return {.gain = s.gain}; }
	/// @return Each lane of @p x · gain, Q31.
	[[gnu::always_inline]] static dsp::QVec<31> step(const Coefficients& c, const dsp::EmptyBlock& /*block*/,
	                                                 State& /*state*/, dsp::QVec<31> x) {
		return mul_doubling_sat(x, c.gain);
	}
};
static_assert(dsp::processor_kernel<VecGain>);

/// @brief A loop of known instruction and cycle counts: the sanity case for the instruction and cycle counters.
/// @details Each block runs kIterationsPerSample · n iterations of a four-instruction loop, written in assembly on ARM
/// so that the compiler cannot change it: two `mul`s, each multiplying the product by kProductFactor and so consuming
/// the other's result, then `subs` and `bne`.
///
/// **Instructions.** One timed run of K = 64 blocks renames `K · 4 · kIterationsPerSample · n = 1024 · n` loop
/// instructions: 32,768 at n = 32, 65,536 at n = 64 and 131,072 at n = 128. The calibration runs the same trampoline
/// into an empty `block`, so it cancels the calls; beyond the loop, each block adds a small constant it does not
/// cancel: the count's and the product's setup and stores, the frame `block` keeps, and the instructions renamed down
/// the predicted path when the loop's last `bne` mispredicts. That constant is under 32 instructions, so the reported
/// `inst` lies in [1024 · n, 1024 · n + 2048].
///
/// **Cycles.** The A9 TRM (r4p1, Table B.5) gives `MUL` a result latency of 4 cycles. Each `mul` waits for the one
/// before it, so an iteration takes at least 8 cycles: a run takes at least `K · 8 · kIterationsPerSample · n =
/// 2048 · n` cycles (65,536, 131,072 and 262,144), and `cps` is at least 32.00. The loop thus retires at most one
/// instruction per two cycles, so an event counting cycles in place of instructions reads at least twice the `inst`
/// band's bottom (2 · 1024 · n), which is above the band's top, and the band check fails for it.
///
/// Off ARM the loop is plain C++, with empty asms keeping the count and the product live.
///
/// **Timed state:** stateless; every block runs the same loop from a product of 1.
class CalibrationLoop {
public:
	/// @brief Loop iterations per sample of the block.
	static constexpr uint32_t kIterationsPerSample = 4;
	/// @brief What each `mul` multiplies the product by: odd, and 3 mod 8, so its powers repeat only every 2^30.
	static constexpr uint32_t kProductFactor = 3;

	/// @brief Nothing to configure or fill.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Runs kIterationsPerSample · @p n iterations.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The iterations the last block ran.
	[[nodiscard]] uint32_t last_iterations() const { return last_iterations_; }
	/// @return The product the last block's multiplies ended on: kProductFactor^(2 · iterations), modulo 2^32.
	[[nodiscard]] uint32_t last_product() const { return last_product_; }

private:
	uint32_t last_iterations_ = 0;
	uint32_t last_product_ = 1;
};

/// @brief The band-limited VCA, `Amplitude`, mixing input_a (the raw wave) into input_b (the mix) into the output.
/// @details **Timed state:** a mid-level ramp, a quarter of full scale (2^29) rising 1,024 per sample. The VCA is built
/// from it at setup, and each block starts the ramp again from there, as the voice's VCA starts each of its blocks. The
/// ramp rises by under 9 · 10^6 even over a whole run's samples (kSamplesPerRun), so it stays mid-level and never
/// saturates: every block is the same arithmetic on the same inputs.
class AmplitudeCase {
public:
	/// @brief The ramp the VCA is built from: a start of 2^29, a quarter of full scale (Q31), rising 1,024 per sample.
	static constexpr dsp::Ramp kRamp{dsp::q<31>(0.25), dsp::Q<31>::from_raw(1024)};

	/// @brief Builds the VCA from kRamp, fills both inputs and takes the blocks' spans for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Mixes one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The ramp the VCA was built from.
	[[nodiscard]] static constexpr dsp::Ramp ramp() { return kRamp; }

private:
	dsp::Mono<dsp::fixed::Amplitude> vca_{dsp::fixed::Amplitude::of(kRamp)};
	BlockSpans spans_{};
};
static_assert(AmplitudeCase::kRamp.value().raw() > 0 && AmplitudeCase::kRamp.increment().raw() > 0);
static_assert(int64_t{AmplitudeCase::kRamp.value().raw()}
                  + (int64_t{AmplitudeCase::kRamp.increment().raw()} * int64_t{kSamplesPerRun})
              < int64_t{std::numeric_limits<int32_t>::max() / 2});

/// @brief The crude VCA, `CrudeAmplitude`, mixing input_a into input_b into the output.
/// @details **Timed state:** the same mid-level ramp as AmplitudeCase, built at setup and run every block from there;
/// it rises by under 9 · 10^6 over a whole run, so it neither overflows nor saturates.
class CrudeAmplitudeCase {
public:
	/// @brief The ramp the VCA is built from.
	static constexpr dsp::Ramp kRamp = AmplitudeCase::kRamp;

	/// @brief Builds the VCA from kRamp, fills both inputs and takes the blocks' spans for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Mixes one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The ramp the VCA was built from.
	[[nodiscard]] static constexpr dsp::Ramp ramp() { return kRamp; }

private:
	dsp::fixed::CrudeAmplitude vca_{kRamp};
	BlockSpans spans_{};
};
static_assert(CrudeAmplitudeCase::kRamp.value().raw() > 0 && CrudeAmplitudeCase::kRamp.increment().raw() > 0);
static_assert(int64_t{CrudeAmplitudeCase::kRamp.value().raw()}
                  + (int64_t{CrudeAmplitudeCase::kRamp.increment().raw()} * int64_t{kSamplesPerRun})
              < int64_t{std::numeric_limits<int32_t>::max() / 2});

/// @brief The perfect pulse, `PulseOscillator`, rendering into the output.
/// @details The voice renders a square through PulseOscillator only at a non-zero pulse width; at 50% it plays the
/// band-limited square table. The case uses the 50% width's offset, -(2^31 / 2) = 0xC0000000 between the two squares,
/// to stand in for any non-zero width: the pulse's arithmetic is the same whatever the offset. The rest is as the
/// voice configures a pulse: half the note's increment (the pulse runs at half rate), and the square band picked for
/// 0.6 times the note's increment.
///
/// **Timed state:** free-running at A4 from phase 0. The pulse renders whole vectors, and every block size is a
/// multiple of four, so each block advances the phase by exactly n · increment and the phase wraps freely.
class PulseCase {
public:
	/// @brief The pulse's increment: half of A4's.
	static constexpr dsp::UQ<32> kIncrement = dsp::UQ<32>::from_raw(kA4Increment >> 1);
	/// @brief The phase between the two squares: the 50% width's, standing in for any width.
	static constexpr dsp::UQ<32> kPhaseOffset = dsp::uq<32>(0.75);

	/// @brief Restarts the pulse at phase 0, and takes the output's span for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Renders one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The pulse's phase.
	[[nodiscard]] dsp::UQ<32> phase() const { return pulse_.state().phase; }

private:
	dsp::Mono<dsp::fixed::PulseOscillator> pulse_{make()};
	BlockSpans spans_{};
	[[nodiscard]] static dsp::Mono<dsp::fixed::PulseOscillator> make();
};

/// @brief The band-limited saw, `BandLimitedTableOscillator`, rendering into the output.
/// @details **Timed state:** free-running at A4 from phase 0, on the saw band A4 selects (band 11, 2^11 samples). Each
/// block advances the phase by n · increment.
class BandLimitedTableCase {
public:
	/// @brief The oscillator's increment: A4.
	static constexpr dsp::UQ<32> kIncrement = dsp::UQ<32>::from_raw(kA4Increment);

	/// @brief Restarts the oscillator at phase 0, and takes the output's span for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Renders one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The oscillator's phase.
	[[nodiscard]] dsp::UQ<32> phase() const { return oscillator_.state().phase; }

private:
	dsp::Mono<dsp::fixed::BandLimitedTableOscillator> oscillator_{make()};
	BlockSpans spans_{};
	[[nodiscard]] static dsp::Mono<dsp::fixed::BandLimitedTableOscillator> make();
};

/// @brief The crude saw, `CrudeSaw<Phasor>`, rendering into the output.
/// @details **Timed state:** free-running at A1, inside the voice's crude saw region, from phase 0. Each block advances
/// the phase by n · increment.
class CrudeSawCase {
public:
	/// @brief The saw's increment: A1.
	static constexpr dsp::UQ<32> kIncrement = dsp::UQ<32>::from_raw(kA1Increment);

	/// @brief Restarts the saw at phase 0, and takes the output's span for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Renders one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The saw's phase.
	[[nodiscard]] dsp::UQ<32> phase() const { return saw_.phase(); }

private:
	dsp::fixed::CrudeSaw<dsp::Phasor> saw_{dsp::Phasor{dsp::UQ<32>{}, kIncrement}};
	BlockSpans spans_{};
};

/// @brief The crude square, `CrudeSquare<Phasor>`, rendering into the output.
/// @details At a 50% width: the voice's threshold for a width of 0 is half a cycle, 2^31.
///
/// **Timed state:** free-running at A1, inside the voice's crude square region, from phase 0. Each block advances the
/// phase by n · increment.
class CrudeSquareCase {
public:
	/// @brief The square's increment: A1.
	static constexpr dsp::UQ<32> kIncrement = dsp::UQ<32>::from_raw(kA1Increment);
	/// @brief The square's threshold phase: half a cycle.
	static constexpr uint32_t kPulseWidth = 0x8000'0000;

	/// @brief Restarts the square at phase 0, and takes the output's span for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Renders one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The square's phase.
	[[nodiscard]] dsp::UQ<32> phase() const { return square_.phase(); }

private:
	dsp::fixed::CrudeSquare<dsp::Phasor> square_{dsp::Phasor{dsp::UQ<32>{}, kIncrement}, kPulseWidth};
	BlockSpans spans_{};
};

/// @brief The crude triangle, `CrudeTriangle<Phasor>`, rendering into the output.
/// @details **Timed state:** free-running at A4, from phase 0: the voice renders the triangle crude below 69,273,666
/// (about 711 Hz), so A4 is inside its crude region. Each block advances the phase by n · increment.
class CrudeTriangleCase {
public:
	/// @brief The triangle's increment: A4.
	static constexpr dsp::UQ<32> kIncrement = dsp::UQ<32>::from_raw(kA4Increment);

	/// @brief Restarts the triangle at phase 0, and takes the output's span for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Renders one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The triangle's phase.
	[[nodiscard]] dsp::UQ<32> phase() const { return triangle_.phase(); }

private:
	dsp::fixed::CrudeTriangle<dsp::Phasor> triangle_{dsp::Phasor{dsp::UQ<32>{}, kIncrement}};
	BlockSpans spans_{};
};

/// @brief The hard-synced perfect pulse, `SyncedOscillator<PulseOscillator>`, rendering into the output.
/// @details Built every block, as the voice's synced pulse arm builds it: the pulse at half the audible increment and
/// half its phase, synced to the master's phase and increment, and the audible phase stored back doubled. The master
/// is a Phasor the case advances by the block after rendering it, as the master oscillator's own render would. A
/// SyncedOscillator never advances its resetter, so one kept across blocks would restart every block from the same
/// master phase and replay the same windows; building it every block makes the crossovers fall where the master's
/// phase puts them.
///
/// **Timed state:** the audible pulse at 2.5 times the master's pitch (A3), so a crossover every
/// 2^32 / kMasterIncrement ≈ 200 samples. Over the K timed blocks that is about K · n / 200 crossovers: 10 at n = 32,
/// 20 at n = 64 and 41 at n = 128.
class SyncedPulseCase {
public:
	/// @brief The master's increment: A3.
	static constexpr uint32_t kMasterIncrement = kA3Increment;
	/// @brief The audible increment: 2.5 times the master's.
	static constexpr uint32_t kAudibleIncrement = kMasterIncrement * 5 / 2;
	/// @brief The phase between the pulse's two squares for a 50% width.
	static constexpr dsp::UQ<32> kPhaseOffset = PulseCase::kPhaseOffset;

	/// @brief Restarts the master and the audible phase at 0, and takes the output's span for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Renders one block of the size it was set up for, then advances the master by it.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The master's phase.
	[[nodiscard]] dsp::UQ<32> master_phase() const { return master_.phase(); }
	/// @return The audible oscillator's phase, at the full (not halved) rate.
	[[nodiscard]] dsp::UQ<32> audible_phase() const { return audible_phase_; }

private:
	dsp::Phasor master_{dsp::UQ<32>{}, dsp::UQ<32>::from_raw(kMasterIncrement)};
	dsp::UQ<32> audible_phase_{};
	BlockSpans spans_{};
};

/// @brief The wavetable oscillator, `WavetableOscillator`, over a small morphing wavetable built in SRAM, rendering
/// into the output.
/// @details The wavetable has four cycles of 128 samples (plus the seven duplicate samples each stored cycle carries)
/// in one band, filled from the noise stream. Its band covers increments up to (2^32 - 1 >> 7) · 1.25 = 41,943,038,
/// as the loader sets a 128-sample band's limit. The wave index is the voice's middle position, 2^30, which scales to
/// halfway between cycles 1 and 2.
///
/// **Timed state:** free-running at A3 from phase 0, morphing between cycles 1 and 2 at a fixed blend (no wave-index
/// sweep), so every block is one chunk and advances the phase by n · increment.
class WavetableCase {
public:
	/// @brief The oscillator's increment: A3.
	static constexpr dsp::UQ<32> kIncrement = dsp::UQ<32>::from_raw(kA3Increment);
	/// @brief The cycles in the wavetable.
	static constexpr int32_t kCycles = 4;
	/// @brief log2 of a cycle's samples.
	static constexpr uint8_t kCycleMagnitude = 7;
	/// @brief A cycle's samples, without the duplicates.
	static constexpr uint16_t kCycleSize = uint16_t{1} << kCycleMagnitude;
	/// @brief The wave index: the voice's middle position.
	static constexpr int32_t kWaveIndex = int32_t{1} << 30;

	/// @brief Fills the wavetable and restarts the oscillator at phase 0, and takes the output's span for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Renders one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The oscillator's phase.
	[[nodiscard]] dsp::UQ<32> phase() const { return oscillator_.phase(); }

private:
	dsp::fixed::WavetableOscillator oscillator_{make()};
	BlockSpans spans_{};
	[[nodiscard]] static dsp::fixed::WavetableOscillator make();
};

/// @brief `Mono<Gain>`: a scalar q31 kernel, from input_a into the output.
/// @details **Timed state:** stateless, at -3 dB (0x5A82799A); every block is the same arithmetic on the same input.
class MonoGainCase {
public:
	/// @brief The gain: -3 dB, Q31.
	static constexpr dsp::Q<31> kGain = dsp::q<31>(1.0 / std::numbers::sqrt2);

	/// @brief Configures the gain, fills input_a and takes the blocks' spans for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const dsp::Mono<Gain>& component() const { return mono_; }

private:
	dsp::Mono<Gain> mono_;
	BlockSpans spans_{};
};

/// @brief `Mono<VecGain>`: an Argon q31 kernel, from input_a into the output.
/// @details **Timed state:** stateless, at -3 dB; every block is the same arithmetic on the same input.
class MonoVecGainCase {
public:
	/// @brief The gain: -3 dB, Q31.
	static constexpr dsp::Q<31> kGain = MonoGainCase::kGain;

	/// @brief Configures the gain, fills input_a and takes the blocks' spans for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const dsp::Mono<VecGain>& component() const { return mono_; }

private:
	dsp::Mono<VecGain> mono_;
	BlockSpans spans_{};
};

/// @brief `Stereo<Gain>`: a scalar q31 kernel on both channels, processing the stereo block in place, as the app's
/// stereo buffers are processed.
/// @details **Timed state:** stateless, at unity (0x7FFFFFFF). In place, each pass lowers a sample by at most two
/// LSBs, so the frames keep their level for the whole run and every block is the same arithmetic on full-scale data.
class StereoGainCase {
public:
	static constexpr std::size_t kLanes = 2; ///< Left and right.
	/// @brief The gain: unity, Q31.
	static constexpr dsp::Q<31> kGain = dsp::Q<31>::max();

	/// @brief Configures the gain, fills the stereo block and takes its span for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for, in place.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const dsp::Stereo<Gain>& component() const { return stereo_; }

private:
	dsp::Stereo<Gain> stereo_;
	dsp::Signal<StereoSample> in_{};  ///< The stereo block's first n frames, read.
	dsp::Buffer<StereoSample> out_{}; ///< The same frames, written.
};

/// @brief `Mono<ShiftTracker<11>>` in REMOVE: the delay's DC blocker, from input_a into the output.
/// @details **Timed state:** the memory carries from block to block, from silence at setup, tracking the slow part of
/// the one input block the case repeats. Every block is the same arithmetic: one subtract, shift and add to update the
/// memory, and one subtract for the output.
class ShiftTrackerCase {
public:
	/// @brief The kernel: the delay's blocker, at a shift of 11.
	using Tracker = dsp::fixed::ShiftTracker<11>;

	/// @brief Configures the tracker in REMOVE from silence, fills input_a and takes the blocks' spans for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const dsp::Mono<Tracker>& component() const { return mono_; }

private:
	dsp::Mono<Tracker> mono_;
	BlockSpans spans_{};
};

/// @brief `Mono<OnePole>` in mode @p M at the granular kernel's moveability, from input_a into the output.
/// @details **Timed state:** the memory carries from block to block, from silence at setup, following the one input
/// block the case repeats. Every block is the same arithmetic: a subtract, a rounding multiply and two shifted adds to
/// update the memory, and in ALL_PASS one reverse subtract for the output.
/// @tparam M The mode: LOW_PASS for `one_pole_lp`, ALL_PASS for `one_pole_ap`.
template <dsp::fixed::OnePole::Mode M>
class OnePoleCase {
public:
	/// @brief The moveability, Q31: the granular kernel's wet low-pass. m = 1/4 gives tan(πf/fs) = 1/3, a cutoff of
	/// about 4.5 kHz at 44.1 kHz.
	static constexpr dsp::Q<31> kMoveability = dsp::q<31>(0.25);

	/// @brief Configures the pole in @p M from silence, fills input_a and takes the blocks' spans for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const dsp::Mono<dsp::fixed::OnePole>& component() const { return mono_; }

private:
	dsp::Mono<dsp::fixed::OnePole> mono_;
	BlockSpans spans_{};
};

/// @brief `one_pole_lp`: the low-pass.
using OnePoleLowPassCase = OnePoleCase<dsp::fixed::OnePole::Mode::LOW_PASS>;
/// @brief `one_pole_ap`: the all-pass.
using OnePoleAllPassCase = OnePoleCase<dsp::fixed::OnePole::Mode::ALL_PASS>;

/// @brief `Mono<AntialiasedTanh>` at drive 3, the compressor's, from input_a into the output.
/// @details **Timed state:** the position carries from block to block, from the centre at setup, following the one
/// input block the case repeats. Every block is the same arithmetic: a saturating shift for the position, two linear
/// reads of the 2-D table and their blend, and the output shift.
class AntialiasedTanhCase {
public:
	/// @brief The drive as a power of two: the compressor's.
	static constexpr uint32_t kDrive = 3;

	/// @brief Configures the drive from the centre, fills input_a and takes the blocks' spans for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const dsp::Mono<dsp::fixed::AntialiasedTanh>& component() const { return mono_; }

private:
	dsp::Mono<dsp::fixed::AntialiasedTanh> mono_;
	BlockSpans spans_{};
};

/// @brief `Mono<Tanh<3>>`: tanh at drive 3, stateless, from input_a into the output.
/// @details **Timed state:** none. Every block is the same arithmetic: a saturating shift for the position, one linear
/// read of the small table, and the output shift.
class Tanh3Case {
public:
	/// @brief The kernel: tanh at drive 3.
	using Kernel = dsp::fixed::Tanh<3>;

	/// @brief Fills input_a and takes the blocks' spans for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const dsp::Mono<Kernel>& component() const { return mono_; }

private:
	dsp::Mono<Kernel> mono_;
	BlockSpans spans_{};
};

/// @brief `Mono<DryWetBlend>` as a mixer at a mid level, blending input_a (dry) with input_b (wet) into the output.
/// @details **Timed state:** none. Every block is the same arithmetic in BLEND: a truncating multiply for the wet
/// product, a rounding multiply-accumulate of the dry one, and the doubling.
class DryWetBlendCase {
public:
	/// @brief The wet level, Q31: a half.
	static constexpr dsp::Q<31> kLevel = dsp::q<31>(0.5);

	/// @brief Configures the level, fills the inputs and takes the blocks' spans for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Mixes one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const dsp::Mono<dsp::fixed::DryWetBlend>& component() const { return mono_; }

private:
	dsp::Mono<dsp::fixed::DryWetBlend> mono_;
	BlockSpans spans_{};
};

/// @brief `fixed::release_rate`, the release-table curve, once per sample: input_a's samples, scaled to the table's
/// span, into the output.
/// @details **Timed state:** stateless; every block is the same lookups on the same input. Each input is a sample
/// shifted right by two, so its table position spans the 64 interpolated steps around the middle entry. It is a
/// control-rate function, timed per sample to measure its call.
class ReleaseRateCase {
public:
	/// @brief Fills input_a and takes the blocks' spans for @p n.
	/// @param n Block size to set up for, in samples.
	void setup(std::size_t n);
	/// @brief Looks up one block of the size it was set up for.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	BlockSpans spans_{};
};

/// @brief The supersaw, `Supersaw`, rendering into the output as a voice sets it up: seven saws at A3, half spread,
/// band limited.
/// @details **Timed state:** free-running from the centre phase 0 and the side phases a voice retriggers at; each
/// block carries every saw's phase on.
class SupersawCase {
public:
	/// @brief The centre saw's increment: A3, a word as the supersaw takes it.
	static constexpr uint32_t kIncrement = kA3Increment;
	/// @brief Half the spread range (the bipolar wave-index param, ±2^30).
	static constexpr int32_t kSpread = int32_t{1} << 29;

	/// @brief Restarts every saw at its retrigger phase, and takes the output's span for @p n.
	/// @param n Block size to set up for, in samples.
	void setup(std::size_t n);
	/// @brief Renders one block of the size it was set up for.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	uint32_t centre_phase_ = 0;
	dsp::fixed::Supersaw::SidePhases side_phases_{};
	BlockSpans spans_{};
};

/// @brief The sample interpolator, `Interpolator`, as sample playback runs it: each sample advances both tap windows
/// by one (input_a and input_b's top halves) and interpolates the stereo frame, its left channel into the output.
/// @details **Timed state:** the windows and the play position carry from block to block; the position steps at
/// kRate, so the sub-sample phase and the kernel row change every sample.
class SampleInterpolateCase {
public:
	/// @brief The play rate, UQ8.24: about three semitones up.
	static constexpr uint32_t kRate = 20'000'000;
	/// @brief The kernel variant sample playback picks at kRate.
	static constexpr int32_t kVariant = dsp::fixed::WindowedSincKernel::variant_for(static_cast<int32_t>(kRate));

	/// @brief Fills both inputs, empties the windows, restarts the position, and takes the blocks' spans for @p n.
	/// @param n Block size to set up for, in samples.
	void setup(std::size_t n);
	/// @brief Interpolates one block of the size it was set up for.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	dsp::fixed::Interpolator interpolator_{};
	uint32_t position_ = 0;
	BlockSpans spans_{};
};

/// @brief `Linked<OnePole, N>` in LOW_PASS at the granular kernel's moveability, op-major: N streams through one
/// pole, from the lanes input into the lanes output.
/// @details **Timed state:** every lane's memory carries from block to block, from silence at setup, following its
/// own stream of the one input block the case repeats. Every frame is the same arithmetic: per lane a subtract, a
/// rounding multiply and two shifted adds.
/// @tparam N The lane count: 2 for `one_pole_x2`, 4 for `one_pole_x4`.
template <std::size_t N>
class LanesOnePoleCase {
public:
	static constexpr std::size_t kLanes = N; ///< The lanes per frame.
	/// @brief The moveability, Q31: the mono case's.
	static constexpr dsp::Q<31> kMoveability = OnePoleLowPassCase::kMoveability;
	using Component = dsp::Linked<dsp::fixed::OnePole, N>; ///< The component timed.

	/// @brief Configures the pole from silence, fills the lanes input and takes the blocks' spans for @p n frames.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const Component& component() const { return lanes_; }

private:
	Component lanes_;
	FrameSpans<dsp::Frame<dsp::Q<31>, N>> spans_{};
};

/// @brief `one_pole_x2`.
using OnePoleX2Case = LanesOnePoleCase<2>;
/// @brief `one_pole_x4`.
using OnePoleX4Case = LanesOnePoleCase<4>;

/// @brief `Linked<ShiftTracker<11>, N>` in REMOVE, op-major: N streams through the delay's DC blocker, from the lanes
/// input into the lanes output.
/// @details **Timed state:** every lane's memory carries from block to block, from silence at setup, tracking its own
/// stream of the one input block the case repeats. Every frame is the same arithmetic: per lane a subtract, a shifted
/// add and a subtract.
/// @tparam N The lane count: 4 for `shift_tracker_x4`, 8 for `shift_tracker_x8`.
template <std::size_t N>
class LanesShiftTrackerCase {
public:
	static constexpr std::size_t kLanes = N;                     ///< The lanes per frame.
	using Component = dsp::Linked<ShiftTrackerCase::Tracker, N>; ///< The component timed.

	/// @brief Configures the tracker in REMOVE from silence, fills the lanes input and takes the blocks' spans for @p n
	/// frames.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const Component& component() const { return lanes_; }

private:
	Component lanes_;
	FrameSpans<dsp::Frame<dsp::Q<31>, N>> spans_{};
};

/// @brief `shift_tracker_x4`.
using ShiftTrackerX4Case = LanesShiftTrackerCase<4>;
/// @brief `shift_tracker_x8`.
using ShiftTrackerX8Case = LanesShiftTrackerCase<8>;

/// @brief `Stereo<AntialiasedTanh>` at drive 3, lane by lane: the lanes input's first 2·n words, read as n
/// consecutive left/right frames, into the lanes output's first 2·n words.
/// @details **Timed state:** each channel's position carries from block to block, from the centre at setup, following
/// its channel of the one input block the case repeats. Every frame is the mono case's arithmetic twice, left then
/// right.
class StereoAntialiasedTanhCase {
public:
	static constexpr std::size_t kLanes = 2; ///< Left and right.
	/// @brief The drive as a power of two: the mono case's.
	static constexpr uint32_t kDrive = AntialiasedTanhCase::kDrive;

	/// @brief Configures the drive from the centre, fills the lanes input and takes the blocks' spans for @p n frames.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const dsp::Stereo<dsp::fixed::AntialiasedTanh>& component() const { return stereo_; }

private:
	dsp::Stereo<dsp::fixed::AntialiasedTanh> stereo_;
	FrameSpans<StereoSample> spans_{};
};

/// @brief `Control<DuckEnvelope>`: the sidechain's duck, configured then advanced once per block, as its owner does.
/// @details The rates are as the owner resolves them: the spec's attack of 37,640 per sample (222 samples), and a
/// release of 472 per sample (the release table's entry 40, 59 << 3: 17,772 samples), at the middle shape (fully
/// curved at the release's start). Setup places a hit of 0x60000000 4,665 samples ago: 222 samples of attack, then
/// 4,443 into the release, at position 4,443 · 472 = 2,097,096, a quarter of the stage.
///
/// **Timed state:** mid-release. Over a whole run the position rises by at most kSamplesPerRun · 472 = 8,704 · 472 =
/// 4,108,288, to 6,205,384, short of the stage's end at 2^23 = 8,388,608, and its curvedness, 65,536 - position / 128,
/// stays above zero: every block is the same curved-release arithmetic. Its cycles per sample, like every case's,
/// divide the block's cost by n, though the duck does its work once per block.
class DuckEnvelopeCase {
public:
	/// @brief The rates and shape, as the owner resolves them.
	static constexpr dsp::fixed::DuckEnvelope::Settings kSettings{
	    .attack = 37'640, .release = 472, .shape = dsp::Q<31>{}, .instant_attack = false};
	/// @brief The hit's strength, Q31.
	static constexpr dsp::Q<31> kHitStrength = dsp::q<31>(0.75);
	/// @brief How long ago the hit landed, in samples.
	static constexpr uint32_t kHitSamplesAgo = 4'665;

	/// @brief Configures the duck, places the hit and takes the output block's first sample for the level.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Configures the duck and advances it by one block, writing its level to the output block's first sample.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const dsp::Control<dsp::fixed::DuckEnvelope>& component() const { return duck_; }

private:
	dsp::Control<dsp::fixed::DuckEnvelope> duck_;
	dsp::Q<31>* level_ = nullptr; ///< The output block's first sample, which receives the level.
};

/// @brief Fills the lanes input with stereo noise at under half of full scale: each sample of the noise halved.
void fill_delay_input();

/// @brief The lanes blocks' first @p n frames, viewed as stereo frames.
/// @return The spans a stereo case renders between, built at setup.
[[nodiscard]] FrameSpans<StereoSample> stereo_frame_spans(std::size_t n);

/// @brief The delay's high-pass, as its feedback chain pins it: the shift tracker taking its memory out.
using DelayHighPass = dsp::WithMode<ShiftTrackerCase::Tracker, ShiftTrackerCase::Tracker::Mode::REMOVE>;
/// @brief The delay's feedback chain, as the delay processor builds it: shaped, then high-passed.
using DelayFeedbackChain = dsp::Chain<dsp::fixed::FeedbackShaper, DelayHighPass>;

/// @brief The delay feedback cases' feedback amount, Q31: a half.
inline constexpr int32_t kDelayFeedback = 1 << 30;
/// @brief The delay feedback cases' tanh drive, as a power of two: a sound's.
inline constexpr uint32_t kDelayDrive = 8;

/// @brief The delay feedback cases' settings for one mode: kDelayFeedback at kDelayDrive.
/// @param analog Through the impulse response and a tanh; else clipped digitally.
[[nodiscard]] constexpr dsp::fixed::FeedbackShaper::Settings delay_feedback_settings(bool analog) {
	return {.feedback = dsp::Q<31>::from_raw(kDelayFeedback), .analog = analog, .drive = kDelayDrive};
}

/// @brief Where a delay feedback case renders its blocks.
enum class Placement : uint8_t {
	/// In the lanes output, as the delay renders the owner's block in place: setup copies the lanes input's first n
	/// frames there,
	/// and each block renders the block before's output.
	IN_PLACE,
	/// From the lanes input's first n frames into the lanes output, every block.
	OUT_OF_PLACE,
};

/// @brief The delay's feedback stages as two passes over the block, each in place in the lanes output:
/// `Stereo<FeedbackShaper>`, then `Stereo<DelayHighPass>`.
/// @details Setup copies the lanes input's first n frames into the lanes output, and every block renders the block
/// before's output, as the delay renders the owner's block (Placement::IN_PLACE).
///
/// **Timed state:** the response's history (analog) and each channel's high-pass memory carry from block to block,
/// from silence at setup, and each block's input is the block before's output. Every frame is the same arithmetic,
/// whatever the samples: in ANALOG the 26-tap response, the feedback multiply and the tanh at the drive; in DIGITAL
/// the multiply and the 29-bit clip; then the high-pass's subtract, shifted add and subtract.
/// @tparam Analog The shaper's mode: true for `delay_feedback_passes_analog`, false for `_digital`.
template <bool Analog>
class DelayFeedbackPassesCase {
public:
	static constexpr std::size_t kLanes = 2; ///< Left and right.

	/// @brief Configures both passes from silence, fills the lanes input, copies its first @p n frames into the lanes
	/// output and takes that block's span.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for, in place: the shaper's pass, then the high-pass's.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The shaper's component.
	[[nodiscard]] const dsp::Stereo<dsp::fixed::FeedbackShaper>& shaper() const { return shaper_; }
	/// @return The high-pass's component.
	[[nodiscard]] const dsp::Stereo<DelayHighPass>& high_pass() const { return high_pass_; }

private:
	dsp::Stereo<dsp::fixed::FeedbackShaper> shaper_;
	dsp::Stereo<DelayHighPass> high_pass_;
	dsp::Buffer<StereoSample> work_{}; ///< The lanes output's first n frames, which both passes render in place.
};

/// @brief `delay_feedback_passes_analog`.
using DelayFeedbackPassesAnalogCase = DelayFeedbackPassesCase<true>;
/// @brief `delay_feedback_passes_digital`.
using DelayFeedbackPassesDigitalCase = DelayFeedbackPassesCase<false>;

/// @brief The delay's feedback as one pass of `Stereo<DelayFeedbackChain>`.
/// @details In place (Placement::IN_PLACE) it is the delay's own render, `render_block(work, work)`: the loop the delay
/// ships, whose one frame pointer is stepped after the frame's store. Out of place it renders the lanes input into the
/// lanes output, a loop with an input pointer and an output pointer; `delay_feedback_chain_digital_out_of_place` times
/// that form against the in-place one.
///
/// **Timed state:** as DelayFeedbackPassesCase's, the same arithmetic per frame in one pass; out of place, every block
/// reads the same input.
/// @tparam Analog The shaper's mode: true for `delay_feedback_chain_analog`, false for `_digital`.
/// @tparam P Where it renders.
template <bool Analog, Placement P = Placement::IN_PLACE>
class DelayFeedbackChainCase {
public:
	static constexpr std::size_t kLanes = 2; ///< Left and right.

	/// @brief Configures the chain from silence, fills the lanes input and takes the blocks' spans for @p n frames; in
	/// place, copies the input's frames into the lanes output and takes that block's span alone.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const dsp::Stereo<DelayFeedbackChain>& component() const { return chain_; }

private:
	dsp::Stereo<DelayFeedbackChain> chain_;
	dsp::Buffer<StereoSample> work_{}; ///< In place: the lanes output's first n frames, passed as input and output.
	FrameSpans<StereoSample> spans_{}; ///< Out of place: the lanes blocks' first n frames.
};

/// @brief `delay_feedback_chain_analog`.
using DelayFeedbackChainAnalogCase = DelayFeedbackChainCase<true>;
/// @brief `delay_feedback_chain_digital`.
using DelayFeedbackChainDigitalCase = DelayFeedbackChainCase<false>;
/// @brief `delay_feedback_chain_digital_out_of_place`.
using DelayFeedbackChainDigitalOutOfPlaceCase = DelayFeedbackChainCase<false, Placement::OUT_OF_PLACE>;

/// @brief The delay's analog feedback with the response stepping both channels in one tap loop: the stereo reference
/// response, then a tanh pass and a high-pass pass, each a plain loop over both channels in place in the lanes
/// output, as the delay ran them.
/// @details The baseline the chain's analog cost is measured against: its output is bit for bit
/// `delay_feedback_chain_analog`'s, so the two time the same work in two forms, and the difference is the per-channel
/// response's tap loop against the stereo one, less the two passes the chain fuses. Its response's adds wrap, as the
/// target's `add` computes them, since in place a block's input is the block before's output, which can be near full
/// scale. The drive is read from a member, as the processor read it from its settings, so the tanh's shift stays a
/// run-time one.
///
/// **Timed state:** as DelayFeedbackPassesCase's in ANALOG.
class DelayFeedbackLegacyAnalogCase {
public:
	static constexpr std::size_t kLanes = 2; ///< Left and right.

	/// @brief Clears the response and the memories, fills the lanes input, copies its first @p n frames into the lanes
	/// output and takes that block's span.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for, in place: the response's pass, the tanh's and the
	/// high-pass's.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The left high-pass memory, Q31.
	[[nodiscard]] int32_t high_pass_l() const { return high_pass_l_; }
	/// @return The right high-pass memory, Q31.
	[[nodiscard]] int32_t high_pass_r() const { return high_pass_r_; }
	/// @return The feedback amount, Q31.
	[[nodiscard]] int32_t feedback() const { return feedback_; }
	/// @return The tanh drive, as a power of two.
	[[nodiscard]] uint32_t drive() const { return drive_; }

private:
	reference::WrappingReferenceImpulseResponse response_;
	int32_t high_pass_l_ = 0;
	int32_t high_pass_r_ = 0;
	int32_t feedback_ = kDelayFeedback;
	uint32_t drive_ = kDelayDrive;
	std::span<StereoSample> work_{};
};

/// @brief The chain3 cases' low-pass, pinned: the one-pole at the granular moveability.
using Chain3LowPass = dsp::WithMode<dsp::fixed::OnePole, dsp::fixed::OnePole::Mode::LOW_PASS>;
/// @brief Three stages as one kernel: tanh at drive 3, the low-pass, then the delay's high-pass.
using Chain3 = dsp::Chain<Tanh3Case::Kernel, Chain3LowPass, DelayHighPass>;

/// @brief Tanh at drive 3, the one-pole low-pass and the delay's high-pass as three `Mono` passes: the first from
/// input_a into the output, the others over the output in place.
/// @details **Timed state:** every block reads the same input; the low-pass's and the high-pass's memories carry from
/// block to block, from silence at setup. Every sample is the same arithmetic: the tanh's table read, the low-pass's
/// subtract, rounding multiply and two shifted adds, and the high-pass's subtract, shifted add and subtract.
class Chain3PassesCase {
public:
	/// @brief Configures the stages from silence, fills input_a and takes the blocks' spans for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for: each stage's pass in turn.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The low-pass's component.
	[[nodiscard]] const dsp::Mono<Chain3LowPass>& low_pass() const { return low_pass_; }
	/// @return The high-pass's component.
	[[nodiscard]] const dsp::Mono<DelayHighPass>& high_pass() const { return high_pass_; }

private:
	dsp::Mono<Tanh3Case::Kernel> tanh_;
	dsp::Mono<Chain3LowPass> low_pass_;
	dsp::Mono<DelayHighPass> high_pass_;
	BlockSpans spans_{};
	std::span<const dsp::Q<31>> written_{}; ///< The output's first n samples, read by the later passes.
};

/// @brief `Mono<Chain3>`: the three stages in one pass from input_a into the output.
/// @details **Timed state:** as Chain3PassesCase's, the same arithmetic per sample in one pass.
class Chain3FusedCase {
public:
	/// @brief Configures the chain from silence, fills input_a and takes the blocks' spans for @p n.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const dsp::Mono<Chain3>& component() const { return chain_; }

private:
	dsp::Mono<Chain3> chain_;
	BlockSpans spans_{};
};

/// @brief How a delay whole case's primary tape plays.
enum class DelayTapeForm : uint8_t {
	NATIVE, ///< At its native rate: one step per sample, the write kWriteLag behind the read.
	RES_LO, ///< Resampled at kDelayResLoRate, below its native rate: the slowed-down four-sample write.
	RES_HI, ///< Resampled at kDelayResHiRate, above its native rate: the sped-up triangle write.
};

/// @brief The delay's neutral rate (8.24 of the neutral tape speed): a tape of DelayTape::kNeutralSize samples, the
/// primary tape's native rate in every delay whole case.
inline constexpr int32_t kDelayNeutralRate = 16'777'216;
/// @brief The res_lo cases' rate: three quarters of the native rate, between half of it (below which the owner grows a
/// new tape at once) and the native rate.
inline constexpr int32_t kDelayResLoRate = kDelayNeutralRate / 4 * 3;
/// @brief The res_hi and growing cases' rate: one and a half times the native rate, below double it (at which the owner
/// grows a new tape at once).
inline constexpr int32_t kDelayResHiRate = kDelayNeutralRate / 2 * 3;
/// @brief The storage each delay tape is given, in samples: the largest the app allocates, kMaxSize plus the write's
/// run-off.
inline constexpr std::size_t kDelayStorageSize =
    dsp::fixed::DelayTape::kMaxSize + static_cast<std::size_t>(dsp::fixed::DelayTape::kWriteLag);

/// @brief One delay whole case's configuration.
struct DelayWholeConfig {
	DelayTapeForm tape; ///< How the primary tape plays.
	bool cross;         ///< Ping-pong in a stereo render, so the feedback crosses; else straight.
	bool analog;        ///< The analog shaper (impulse response and tanh); else the digital clip.
	bool growing;       ///< A secondary tape grows alongside, as the owner grows one while the rate settles.
};

/// @brief The block settings a delay whole case renders every block with: kDelayFeedback, a sound's drive
/// (kDelayDrive), in a stereo render.
/// @param config The case's configuration.
[[nodiscard]] constexpr dsp::fixed::DelayBlock delay_whole_block(const DelayWholeConfig& config) {
	const int32_t rate = config.tape == DelayTapeForm::RES_LO   ? kDelayResLoRate
	                     : config.tape == DelayTapeForm::RES_HI ? kDelayResHiRate
	                                                            : kDelayNeutralRate;
	return {.rate = rate,
	        .feedback = dsp::Q<31>::from_raw(kDelayFeedback),
	        .analog = config.analog,
	        .analog_saturation = static_cast<int32_t>(kDelayDrive),
	        .ping_pong = config.cross,
	        .render_in_stereo = true};
}

/// @brief Fills a tape's storage with stereo noise at 2^-10 of full scale: a block's sum of its own input and every
/// delayed sample the case's run adds to it stays inside q31.
/// @param storage The tape's storage.
void fill_delay_tape(std::span<StereoSample> storage);

/// @brief What every delay whole case renders with: one processor and one pair of tapes, over the two storage blocks
/// in SDRAM, as the app allocates its delay tapes. The cases run one after another, so they share it; each case's
/// setup builds it afresh, so it fits on-chip SRAM beside every other case.
struct DelayRig {
	dsp::fixed::DelayProcessor processor;        ///< The delay's block, as a Sound's Delay holds it.
	dsp::fixed::DelayTape primary;               ///< The tape read and written back.
	dsp::fixed::DelayTape secondary;             ///< The tape grown alongside; inactive unless the case grows one.
	dsp::fixed::DelayTape* growing = nullptr;    ///< &secondary when the case grows one, else null.
	dsp::fixed::DelayBlock settings{};           ///< The case's block settings.
	dsp::fixed::DelayBlockResult result{};       ///< The last block's result.
	dsp::Buffer<StereoSample> work{};            ///< The lanes output's first n frames, rendered in place.
	std::span<StereoSample> primary_storage{};   ///< The primary's storage, kDelayStorageSize samples in SDRAM.
	std::span<StereoSample> secondary_storage{}; ///< The secondary's storage, kDelayStorageSize samples in SDRAM.
};

/// @return The rig the delay whole cases render with.
[[nodiscard]] const DelayRig& delay_rig();

/// @brief The whole delay block, `DelayProcessor::process`, over real tapes, as a Sound's Delay renders it: one fused
/// frame loop that reads the tape, shapes and high-passes the feedback, mixes and writes the tapes, frame by frame.
/// @details The primary tape is the neutral rate's (DelayTape::kNeutralSize samples, native at kDelayNeutralRate),
/// filled with fill_delay_tape(), and plays at the case's rate. Growing, a secondary tape sized for kDelayResHiRate is
/// grown alongside, native there, zeroed, the primary's native rate made precise relative to it: the owner's tapes in
/// the block after its rate settled at kDelayResHiRate. The block is the lanes output's first n frames, a quarter of
/// the lanes input copied there at setup, rendered in place, as the delay renders its owner's block.
///
/// **Timed state:** the feedback chain from silence at setup; the read head walks the noise the tape was filled with
/// (no run reaches the end of a tape, so nothing it wrote is read back), and every frame is the same work for the
/// tape's form: in NATIVE one step, one read and one write; in RES_LO and RES_HI the long position's step, the
/// interpolated read and the triangle write (four samples slowed down, about six sped up at 1.5); between them the
/// feedback (the 26-tap response and the tanh in ANALOG, the clip in DIGITAL), the high-pass and the mix (crossed or
/// straight). Growing adds the secondary's native write, clearing ahead of its head, which never wraps in a run.
///
/// One class serves every configuration, which each case holds as data, so the image carries one setup and one block
/// for all of them.
class DelayWholeCase {
public:
	static constexpr std::size_t kLanes = 2; ///< Left and right.

	/// @brief A case of @p config.
	/// @param config The case's configuration.
	constexpr explicit DelayWholeCase(DelayWholeConfig config) : config_{config} {}

	/// @brief Builds the rig for @p n frames: a fresh processor, the tapes and the block.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Renders one block of the size it was set up for, in place.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The case's configuration.
	[[nodiscard]] constexpr const DelayWholeConfig& config() const { return config_; }

private:
	DelayWholeConfig config_;
};

/// @brief The configuration of `delay_whole_<tape>_<mix>_<shaper>`, with no secondary.
/// @param tape How the primary tape plays.
/// @param cross Ping-pong in a stereo render, so the feedback crosses; else straight.
/// @param analog The analog shaper (impulse response and tanh); else the digital clip.
/// @return The configuration.
[[nodiscard]] constexpr DelayWholeConfig delay_whole_mode(DelayTapeForm tape, bool cross, bool analog) {
	return {.tape = tape, .cross = cross, .analog = analog, .growing = false};
}
/// @brief The configuration of `delay_whole_growing`: res_hi, straight, digital, with a secondary growing.
inline constexpr DelayWholeConfig kDelayWholeGrowing{
    .tape = DelayTapeForm::RES_HI, .cross = false, .analog = false, .growing = true};

/// @brief The filter cases' seed for the synth-wide noise generator (`deluge::synth_noise`, util/synth_noise.h), which
/// the low-pass ladder draws from: the app's boot value.
inline constexpr uint32_t kFilterNoiseSeed = 380'116'160;
/// @brief The gain going into every filter case's set, Q31: a quarter.
inline constexpr int32_t kFilterGain = 536'870'912;

/// @brief The low-pass settings the filter cases run at: the cutoff at 2^23 (Q31), half resonance (2^28 of Q29's
/// 2^29), no morph. The drive ladder does not oversample here: the cutoff's quick_log is 50 · 2^24, below the 52 at
/// which oversampling starts (2^24 would reach it, and oversample at this resonance). The resonance is high enough that
/// the ladders saturate their input.
inline constexpr dsp::fixed::FilterConfig kFilterLowSettings{.frequency = dsp::q<31>(0.00390625),
                                                             .resonance = dsp::q<29>(0.5),
                                                             .morph = dsp::Q<29>{},
                                                             .allow_oversampling = true};
/// @brief The drive ladder's oversampling settings: a bright cutoff (50,000,000, Q31) at high resonance (500,000,000,
/// Q29), past the threshold above which the drive ladder runs at twice the rate.
inline constexpr dsp::fixed::FilterConfig kFilterBrightSettings{.frequency = dsp::Q<31>::from_raw(50'000'000),
                                                                .resonance = dsp::Q<29>::from_raw(500'000'000),
                                                                .morph = dsp::Q<29>{},
                                                                .allow_oversampling = true};
/// @brief The high-pass settings the filter cases run at: the cutoff at 2^23 (Q31), a quarter resonance (2^27 of Q29's
/// 2^29), no morph. The ladder's processed resonance stays below the level at which it saturates: the high-pass
/// ladder's unsaturated path, where most sounds run it.
inline constexpr dsp::fixed::FilterConfig kFilterHighSettings{.frequency = dsp::q<31>(0.00390625),
                                                              .resonance = dsp::q<29>(0.25),
                                                              .morph = dsp::Q<29>{},
                                                              .allow_oversampling = true};

/// @brief One filter case's configuration: what each slot of the set runs, the route, and each filter's settings.
struct FilterCaseConfig {
	dsp::fixed::LowPassSlot low;          ///< What the low-pass slot runs.
	dsp::fixed::HighPassSlot high;        ///< What the high-pass slot runs.
	dsp::fixed::FilterRoute route;        ///< The order the two run in.
	dsp::fixed::FilterConfig low_config;  ///< The low-pass's settings.
	dsp::fixed::FilterConfig high_config; ///< The high-pass's settings.
	/// Each block switches the low-pass off and back on before it filters, so the low-pass fades in from dry over the
	/// whole block.
	bool fading = false;
};

/// @brief The configuration of a case of the low-pass slot alone, running @p low at @p settings.
[[nodiscard]] constexpr FilterCaseConfig
filter_low_case(dsp::fixed::LowPassSlot low, const dsp::fixed::FilterConfig& settings = kFilterLowSettings) {
	return {.low = low,
	        .high = {},
	        .route = dsp::fixed::FilterRoute::HIGH_TO_LOW,
	        .low_config = settings,
	        .high_config = kFilterHighSettings};
}

/// @brief `filter_lp12_*`: the 12 dB ladder.
inline constexpr FilterCaseConfig kFilterLow12 = filter_low_case(
    {.kind = dsp::fixed::LowPassSlot::Kind::LADDER, .ladder = dsp::fixed::LowPassLadderMode::TRANSISTOR_12DB});
/// @brief `filter_lp24_*`: the 24 dB ladder.
inline constexpr FilterCaseConfig kFilterLow24 = filter_low_case(
    {.kind = dsp::fixed::LowPassSlot::Kind::LADDER, .ladder = dsp::fixed::LowPassLadderMode::TRANSISTOR_24DB});
/// @brief `filter_lpdrive_*`: the drive ladder at the rate of the block.
inline constexpr FilterCaseConfig kFilterLowDrive = filter_low_case(
    {.kind = dsp::fixed::LowPassSlot::Kind::LADDER, .ladder = dsp::fixed::LowPassLadderMode::TRANSISTOR_24DB_DRIVE});
/// @brief `filter_lpdrive_os_*`: the drive ladder oversampled, at kFilterBrightSettings.
inline constexpr FilterCaseConfig kFilterLowDriveOs = filter_low_case(
    {.kind = dsp::fixed::LowPassSlot::Kind::LADDER, .ladder = dsp::fixed::LowPassLadderMode::TRANSISTOR_24DB_DRIVE},
    kFilterBrightSettings);
/// @brief The low-pass settings of the `*_resonant_*` cases: kFilterLowSettings at a resonance (2^25, Q29) that
/// keeps every ladder's processed resonance below its input's saturation threshold.
inline constexpr dsp::fixed::FilterConfig kFilterLowResonantSettings{.frequency = dsp::q<31>(0.00390625),
                                                                     .resonance = dsp::q<29>(0.0625),
                                                                     .morph = dsp::Q<29>{},
                                                                     .allow_oversampling = true};
/// @brief The low-pass settings of the `*_unresonant_*` cases: kFilterLowSettings at no resonance, so nothing is fed
/// back.
inline constexpr dsp::fixed::FilterConfig kFilterLowUnresonantSettings{
    .frequency = dsp::q<31>(0.00390625), .resonance = dsp::Q<29>{}, .morph = dsp::Q<29>{}, .allow_oversampling = true};
/// @brief `filter_lp12_resonant_*`: the 12 dB ladder fed back, its input not saturated.
inline constexpr FilterCaseConfig kFilterLow12Resonant = filter_low_case(kFilterLow12.low, kFilterLowResonantSettings);
/// @brief `filter_lp24_resonant_*`: the 24 dB ladder fed back, its input not saturated.
inline constexpr FilterCaseConfig kFilterLow24Resonant = filter_low_case(kFilterLow24.low, kFilterLowResonantSettings);
/// @brief `filter_lpdrive_resonant_*`: the drive ladder fed back, its input not saturated.
inline constexpr FilterCaseConfig kFilterLowDriveResonant =
    filter_low_case(kFilterLowDrive.low, kFilterLowResonantSettings);
/// @brief `filter_lp12_unresonant_*`: the 12 dB ladder with nothing fed back.
inline constexpr FilterCaseConfig kFilterLow12Unresonant =
    filter_low_case(kFilterLow12.low, kFilterLowUnresonantSettings);
/// @brief `filter_lp24_unresonant_*`: the 24 dB ladder with nothing fed back.
inline constexpr FilterCaseConfig kFilterLow24Unresonant =
    filter_low_case(kFilterLow24.low, kFilterLowUnresonantSettings);
/// @brief `filter_lpdrive_unresonant_*`: the drive ladder with nothing fed back.
inline constexpr FilterCaseConfig kFilterLowDriveUnresonant =
    filter_low_case(kFilterLowDrive.low, kFilterLowUnresonantSettings);
/// @brief `filter_svf_band_*`: the SVF in band mode, in the low-pass slot.
inline constexpr FilterCaseConfig kFilterSvfBand =
    filter_low_case({.kind = dsp::fixed::LowPassSlot::Kind::SVF, .svf = dsp::fixed::SvfMode::BAND});
/// @brief `filter_svf_notch_*`: the SVF in notch mode, in the low-pass slot.
inline constexpr FilterCaseConfig kFilterSvfNotch =
    filter_low_case({.kind = dsp::fixed::LowPassSlot::Kind::SVF, .svf = dsp::fixed::SvfMode::NOTCH});
/// @brief `filter_hp_*`: the high-pass ladder alone.
inline constexpr FilterCaseConfig kFilterHigh{.low = {},
                                              .high = {.kind = dsp::fixed::HighPassSlot::Kind::LADDER},
                                              .route = dsp::fixed::FilterRoute::HIGH_TO_LOW,
                                              .low_config = kFilterLowSettings,
                                              .high_config = kFilterHighSettings};

/// @brief `filter_hp_morph_*`: the high-pass ladder with its morph up (2^26, Q29), each sample's cutoff nudged by its
/// input.
inline constexpr FilterCaseConfig kFilterHighMorph{.low = {},
                                                   .high = {.kind = dsp::fixed::HighPassSlot::Kind::LADDER},
                                                   .route = dsp::fixed::FilterRoute::HIGH_TO_LOW,
                                                   .low_config = kFilterLowSettings,
                                                   .high_config = {.frequency = dsp::q<31>(0.00390625),
                                                                   .resonance = dsp::q<29>(0.25),
                                                                   .morph = dsp::q<29>(0.125),
                                                                   .allow_oversampling = true}};

/// @brief The configuration of `filterset_<hl|lh|par>_stereo`: the 24 dB ladder and the high-pass ladder (a sound's
/// default modes) on @p route.
/// @param route The filter set's route.
/// @return The configuration.
[[nodiscard]] constexpr FilterCaseConfig filter_set_case(dsp::fixed::FilterRoute route) {
	return {.low = kFilterLow24.low,
	        .high = kFilterHigh.high,
	        .route = route,
	        .low_config = kFilterLowSettings,
	        .high_config = kFilterHighSettings};
}

/// @brief `filter_lp24_fading_stereo`: the 24 dB ladder fading in over every block. Against `filter_lp24_stereo`, it
/// times the fade pass while it is active: the dry copy and the blend, with the level stepped per channel-sample.
inline constexpr FilterCaseConfig kFilterLow24Fading = [] {
	FilterCaseConfig config = kFilterLow24;
	config.fading = true;
	return config;
}();

/// @brief Fills the lanes input with noise at 2^-4 of full scale, about an oscillator's level going into a voice's
/// filters.
void fill_filter_input();

/// @brief Fills the lanes input (fill_filter_input()) and copies its first @p samples samples into the lanes output.
/// @param samples How many samples to copy.
/// @return Those output samples: the block a filter case renders first, in place.
[[nodiscard]] std::span<dsp::Q<31>> in_place_filter_block(std::size_t samples);

/// @brief What every filter case renders with: one filter set, as a voice holds it. The cases run one after another,
/// so they share it; each case's setup resets it.
struct FilterRig {
	dsp::fixed::FilterSet set;    ///< The set, as a Voice's filterSet.
	int32_t gain{};               ///< The last configure's gain.
	std::span<dsp::Q<31>> work{}; ///< The lanes output's first n samples (2n in stereo), filtered in place.
};

/// @return The rig the filter cases render with.
[[nodiscard]] const FilterRig& filter_rig();

/// @brief A filter set's block as a voice renders it, `FilterSet::configure` then `render_mono` or `render_stereo`, in
/// place over the lanes output, for a configuration the case holds as data.
/// @details Setup resets the set, as a new voice's, and seeds the synth-wide noise at kFilterNoiseSeed; the block is
/// the lanes input's first n samples (2n interleaved in stereo, as fill_filter_input() fills it) copied into the lanes
/// output. Each block configures the set (the voice configures it every block) and filters the block in place, over
/// the block before's output.
///
/// **Timed state:** every slot that runs holds its filter from the first block (a reset set holds ladders, and an SVF
/// takes over the slot without a fade), so no fade runs and every block is the steady state of its filters: the
/// low-pass ladder drawing one noise sample per channel-sample (two when the drive ladder oversamples), the high-pass
/// ladder on its unsaturated path, the SVF's two passes per sample, and in the parallel route the copy of the block
/// and the wrapping sum. A fading configuration (FilterCaseConfig::fading) is the exception: each block first
/// configures the low-pass off, then on, which resets the ladder's sections and restarts its fade, so every block
/// runs the fade pass from its start (the level's arithmetic costs the same at every level).
/// @tparam Stereo Interleaved L/R frames, `render_stereo`; else mono, `render_mono`.
template <bool Stereo>
class FilterCase {
public:
	static constexpr std::size_t kLanes = Stereo ? 2 : 1; ///< A frame's samples.

	/// @brief A case of @p config.
	/// @param config The case's configuration.
	constexpr explicit FilterCase(const FilterCaseConfig& config) : config_{config} {}

	/// @brief Resets the set, seeds the noise and fills the block for @p n frames.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Configures the set and filters one block of the size it was set up for, in place.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The case's configuration.
	[[nodiscard]] constexpr const FilterCaseConfig& config() const { return config_; }

private:
	FilterCaseConfig config_;
};

/// @brief A filter case over mono blocks.
using FilterMonoCase = FilterCase<false>;
/// @brief A filter case over interleaved stereo blocks.
using FilterStereoCase = FilterCase<true>;

/// @brief The compressor cases' threshold knob, Q31 of its travel: half, where the compressor reduces the cases' level.
inline constexpr dsp::Q<31> kCompressorThreshold = dsp::q<31>(0.5);
/// @brief The blended cases' blend knob, Q31: half, which the menu shows as 50%.
inline constexpr dsp::Q<31> kCompressorHalfBlend = dsp::q<31>(0.5);
/// @brief The channels' gain in the `render` cases, 4.27 signed: the song master's neutral post-FX volume
/// (167,763,968), halved as the master halves it.
inline constexpr dsp::Q<27> kCompressorVolume = dsp::Q<27>::from_raw(83'881'984);
/// @brief The final volume, 3.29: GLOBAL_VOLUME_POST_FX's neutral value, as a sound passes it to
/// `render_volume_neutral`. The `render` cases pass it shifted down by 3, as `render_volume_neutral` does.
inline constexpr dsp::Q<29> kCompressorFinalVolume = dsp::q<29>(0.25);

/// @brief One compressor case's configuration.
struct CompressorCaseConfig {
	dsp::Q<31> blend; ///< The blend knob: Q<31>::max() fully wet.
	bool neutral; ///< `render_volume_neutral`, as a sound and a track chain call it; else `render`, as the song master
	              ///< does.
};

/// @brief `compressor_wet_render`: fully wet, through `render`.
inline constexpr CompressorCaseConfig kCompressorWetRender{.blend = dsp::Q<31>::max(), .neutral = false};
/// @brief `compressor_wet_neutral`: fully wet, through `render_volume_neutral`.
inline constexpr CompressorCaseConfig kCompressorWetNeutral{.blend = dsp::Q<31>::max(), .neutral = true};
/// @brief `compressor_blend_render`: half blended, through `render`.
inline constexpr CompressorCaseConfig kCompressorBlendRender{.blend = kCompressorHalfBlend, .neutral = false};
/// @brief `compressor_blend_neutral`: half blended, through `render_volume_neutral`.
inline constexpr CompressorCaseConfig kCompressorBlendNeutral{.blend = kCompressorHalfBlend, .neutral = true};

/// @param config The case's configuration.
/// @return The knobs a compressor case configures: the defaults, with kCompressorThreshold and @p config's blend.
[[nodiscard]] constexpr dsp::fixed::CompressorKnobs compressor_knobs(const CompressorCaseConfig& config) {
	return {.threshold = kCompressorThreshold, .blend = config.blend};
}

/// @brief Fills the lanes input with noise at 2^-3 of full scale: loud, yet a blended block's level sum stays inside
/// q31.
void fill_compressor_input();

/// @brief What every compressor case renders with: one compressor, as a sound holds it. The cases run one after
/// another, so they share it; each case's setup replaces it with a fresh one.
struct CompressorRig {
	dsp::fixed::RmsFeedbackCompressor compressor; ///< The compressor, as a Sound's.
	dsp::Buffer<StereoSample> work{};             ///< The lanes output's first n frames, compressed in place.
};

/// @return The rig the compressor cases render with.
[[nodiscard]] const CompressorRig& compressor_rig();

/// @brief The compressor's block as its owners render it today: `RmsFeedbackCompressor::render` (the song master) or
/// `render_volume_neutral` (a sound, a track chain), in place over the lanes output, fully wet or blended.
/// @details Setup replaces the compressor with a fresh one at compressor_knobs(), and copies the lanes input's first n
/// frames (fill_compressor_input()) into the lanes output. Each block compresses that block in place, over the block
/// before's output.
///
/// **Timed state:** from the second block the output is the saturation's, within ±2^26, plus in the blended cases half
/// the block before's: every block ramps both gains, saturates both channels, blends when below fully wet (reading each
/// input frame in place), then measures the level through the detector. The level is past the threshold, so the
/// compressor reduces the gain, and the level's sum never wraps.
///
/// One class serves every configuration, which each case holds as data, so the image carries one setup and one block
/// for all of them.
class CompressorCase {
public:
	static constexpr std::size_t kLanes = 2; ///< Left and right.

	/// @brief A case of @p config.
	/// @param config The case's configuration.
	constexpr explicit CompressorCase(const CompressorCaseConfig& config) : config_{config} {}

	/// @brief A fresh compressor at the cases' knobs, and the block for @p n frames.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Compresses one block of the size it was set up for, in place.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The case's configuration.
	[[nodiscard]] constexpr const CompressorCaseConfig& config() const { return config_; }

private:
	CompressorCaseConfig config_;
};

/// @brief The mod FX cases' LFO rate: a fast LFO, UQ0.32-style phase increment, so the delay tap moves within a block.
inline constexpr dsp::UQ<32> kModFxRate = dsp::UQ<32>::from_raw(0x00a00000);
/// @brief The mod FX cases' depth knob, Q31 of its travel: half.
inline constexpr dsp::Q<31> kModFxDepth = dsp::q<31>(0.5);
/// @brief The mod FX cases' offset and feedback params, Q31 of their travel: a quarter.
inline constexpr dsp::Q<31> kModFxParam = dsp::q<31>(0.25);

/// @brief The mod FX effects the cases time. mod_fx_cases.cpp maps each to the app's `ModFxType`, which this header
/// leaves out so that the host specs build it without the app's headers.
enum class ModFxKind : uint8_t {
	CHORUS,        ///< `ModFxType::Chorus`
	CHORUS_STEREO, ///< `ModFxType::ChorusStereo`
	DIMENSION,     ///< `ModFxType::Dimension`
	FLANGER,       ///< `ModFxType::Flanger`
	PHASER,        ///< `ModFxType::Phaser`
	WARBLE,        ///< `ModFxType::Warble`
};

/// @brief One mod FX case's configuration.
struct ModFxConfig {
	ModFxKind kind; ///< The effect.
	bool stereo;    ///< The stereo flag the owner hands the component, as `AudioEngine::renderInStereo` sets it.
};

// Each effect with the engine rendering in stereo and in mono, named for its case.
inline constexpr ModFxConfig kModFxChorusStereo{.kind = ModFxKind::CHORUS, .stereo = true};
inline constexpr ModFxConfig kModFxChorusMono{.kind = ModFxKind::CHORUS, .stereo = false};
inline constexpr ModFxConfig kModFxChorusStereoStereo{.kind = ModFxKind::CHORUS_STEREO, .stereo = true};
inline constexpr ModFxConfig kModFxChorusStereoMono{.kind = ModFxKind::CHORUS_STEREO, .stereo = false};
inline constexpr ModFxConfig kModFxDimensionStereo{.kind = ModFxKind::DIMENSION, .stereo = true};
inline constexpr ModFxConfig kModFxDimensionMono{.kind = ModFxKind::DIMENSION, .stereo = false};
inline constexpr ModFxConfig kModFxFlangerStereo{.kind = ModFxKind::FLANGER, .stereo = true};
inline constexpr ModFxConfig kModFxFlangerMono{.kind = ModFxKind::FLANGER, .stereo = false};
inline constexpr ModFxConfig kModFxWarbleStereo{.kind = ModFxKind::WARBLE, .stereo = true};
inline constexpr ModFxConfig kModFxWarbleMono{.kind = ModFxKind::WARBLE, .stereo = false};
/// @brief `mod_fx_phaser`: the phaser ignores the stereo flag.
inline constexpr ModFxConfig kModFxPhaser{.kind = ModFxKind::PHASER, .stereo = true};

/// @brief The mod FX block as its owner renders it: `effects::ModFx::render` in place over the lanes output, in the
/// configuration's stereo mode.
/// @details Setup makes the component anew (its LFOs at rest, and a zeroed ring taken through prepare, commit and
/// finish for the effects that run over one), restores the volume and copies the lanes input's first n frames
/// (fill_compressor_input()'s sounding block) into the lanes output. Each block processes that block in place, over
/// the block before's output, so the signal is not a steady tone after the first blocks; the timing does not depend
/// on the data.
class ModFxCase {
public:
	static constexpr std::size_t kLanes = 2; ///< Left and right.

	/// @brief A case of @p config.
	/// @param config The case's configuration.
	constexpr explicit ModFxCase(const ModFxConfig& config) : config_{config} {}

	/// @brief A fresh component at the cases' knobs, and the block for @p n frames.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for, in place.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The case's configuration.
	[[nodiscard]] constexpr const ModFxConfig& config() const { return config_; }

private:
	ModFxConfig config_;
};

/// @brief The granular cases' rate knob, a signed Q31 param value: 0x10000 maps (on the kernel's prepare's log curve)
/// to about 71 grain starts per second at 44.1 kHz, one every 1,242 frames, a mid setting of the knob's range. It
/// differs from the kernel's initial knob position (0), so the first call applies it.
inline constexpr dsp::Q<31> kGranularRate = dsp::q<31>(0x1p-15);
/// @brief The granular cases' mix knob, signed Q31: 0x40000000 gives the cubic mix curve a wet volume of 0.875
/// (0x70000000) and a full dry volume. It differs from the kernel's initial knob position (0), so the first call
/// applies it; at 0 the wet volume would stay at the constructor's silence.
inline constexpr dsp::Q<31> kGranularMix = dsp::q<31>(0.5);
/// @brief The sparse cases' density knob, signed Q31: grains of about 3,000 frames (the kernel's prepare scales the
/// length by the knob's 0..1 position, here 1/8), so two or three of the eight grains sound at a time.
inline constexpr dsp::Q<31> kGranularDensityLow = dsp::q<31>(-0.75);
/// @brief The dense cases' density knob, signed Q31: grains of about 10,600 frames (position 7/8), so all eight
/// grains sound nearly all the time.
inline constexpr dsp::Q<31> kGranularDensityHigh = dsp::q<31>(0.75);
/// @brief The unison cases' pitch randomness, signed Q31: none, so every grain is at the original pitch (some play
/// reversed).
inline constexpr dsp::Q<31> kGranularRandomnessNone{};
/// @brief The random cases' pitch randomness, signed Q31: the maximum, so grains draw their pitch from the full
/// range.
inline constexpr dsp::Q<31> kGranularRandomnessMax = dsp::Q<31>::max();
/// @brief The granular cases' reverb send knob, Q31: an eighth. With the rig's volume, 8× unity, the send it makes is
/// one Q26 LSB under full scale, just short of where it saturates. Each block turns it into the component's
/// argument with the post-effect volume, as an owner's chain does (effects::ChainCore::render_fx).
inline constexpr dsp::Q<31> kGranularVerbAmount = dsp::q<31>(0.125);
/// @brief The frames of untimed setup blocks: more than one full 65,536-frame ring. The kernel wraps its write index
/// lazily, inside the per-sample step, and sets its initialised state only when a call starts with the index exactly at
/// 65,536; that happens when the block length divides 65,536 (the bench's 32, 64 and 128 do). From then on grains draw
/// random pitches and start points, the steady state, and the ring is more than half full, so grains start.
inline constexpr std::size_t kGranularFillFrames = 66'000;

/// @brief One granular case's configuration.
struct GranularConfig {
	dsp::Q<31> density;    ///< The density knob.
	dsp::Q<31> randomness; ///< The pitch randomness knob.
};

// Each density with each pitch randomness, named for its case.
inline constexpr GranularConfig kGranularSparseUnison{.density = kGranularDensityLow,
                                                      .randomness = kGranularRandomnessNone};
inline constexpr GranularConfig kGranularSparseRandom{.density = kGranularDensityLow,
                                                      .randomness = kGranularRandomnessMax};
inline constexpr GranularConfig kGranularDenseUnison{.density = kGranularDensityHigh,
                                                     .randomness = kGranularRandomnessNone};
inline constexpr GranularConfig kGranularDenseRandom{.density = kGranularDensityHigh,
                                                     .randomness = kGranularRandomnessMax};

/// @brief The granular block as its owner renders it: `effects::Granular::render` in place over the lanes output, with
/// the reverb feed going to the rig's send buffer.
/// @details Setup makes the component anew, takes its State and ring, and reseeds the noise generator, then runs
/// untimed blocks past one full ring, so grains are live and initialised before the timed region. Each block processes
/// the lanes input's sounding block in place, as the mod FX cases do.
class GranularCase {
public:
	static constexpr std::size_t kLanes = 2; ///< Left and right.

	/// @brief A case of @p config.
	/// @param config The case's configuration.
	constexpr explicit GranularCase(const GranularConfig& config) : config_{config} {}

	/// @brief A fresh component run past one full ring, and the block for @p n frames.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for, in place.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);
	/// @return The case's configuration.
	[[nodiscard]] constexpr const GranularConfig& config() const { return config_; }

private:
	GranularConfig config_;
};

/// @brief The stutter cases' tick magnitude and tick inverse: a song at its default resolution near 120 bpm (229.7
/// samples a tick), which gives the knob's middle a tape of about 900 frames.
inline constexpr int32_t kStutterMagnitude = 1;
inline constexpr uint32_t kStutterTickInverse = 18'700'000;
/// @brief The stutter-rate param (signed Q31) a recording case begins at: a tape of about 14,700 frames, longer than a
/// case's warm-up and timed blocks, so it records throughout. The slowest param would clamp the tape to its largest
/// size, whose native rate is made precise, so it would resample from the first frame.
inline constexpr int32_t kStutterRateRecord = -0x40000000;
/// @brief The param a playing case begins at: the knob's middle, a tape of about 900 frames, recorded untimed.
inline constexpr int32_t kStutterRatePlay = 0;
/// @brief How far a resampled case moves the param off the tape's native rate.
inline constexpr int32_t kStutterRateNudge = 0x08000000;
/// @brief Frames a playing case records untimed: past the tape kStutterRatePlay makes.
inline constexpr std::size_t kStutterRecordFrames = 20'000;

/// @brief One stutter case's configuration.
struct StutterConfig {
	bool play = false;      ///< Played back; otherwise recording.
	bool resampled = false; ///< The rate moved off the tape's native rate.
};

/// @brief The stutter block as its owner renders it, in place over the lanes output.
/// @details Setup begins a stutter anew as the gold knob's press begins one. A playing case records its tape untimed
/// first; a resampled case then moves the rate off the tape's native one.
class StutterCase {
public:
	static constexpr std::size_t kLanes = 2; ///< Left and right.

	/// @brief A case of @p config.
	/// @param config The case's configuration.
	constexpr explicit StutterCase(const StutterConfig& config) : config_{config} {}

	/// @brief A stutter begun anew, and the block for @p n frames.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for, in place.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);

private:
	StutterConfig config_;
};

/// @brief One sample reader case's configuration.
struct SampleReadConfig {
	bool stereo = false;        ///< Two channels; otherwise one.
	bool linear = false;        ///< Two-tap linear interpolation; otherwise the windowed sinc.
	int8_t byte_depth = 4;      ///< Bytes per channel-sample of the region read.
	bool reverse = false;       ///< Played backwards, from the region's last frame.
	uint32_t rate = (3u << 23); ///< Source frames per output frame, 8.24.
	int8_t out_channels = 0;    ///< The output's channels; 0 is the source's (1 condenses a stereo source).
	bool native = false;        ///< The unpitched read, `ReadHead::read_native`; rate and linear unused.
};

/// @brief A sample voice's read of one block over a resident region of its byte depth: by default
/// `ReadHead::read_resampled` at a rate of 1.5 over 32-bit frames, the interpolator's window fed by one- and two-sample
/// jumps.
class SampleReadCase {
public:
	/// @brief A case of @p config.
	/// @param config The case's configuration.
	constexpr explicit SampleReadCase(const SampleReadConfig& config) : config_{config} {}

	/// @brief The reader over the bench region, at its start.
	/// @param n Block size to set up for, in samples.
	void setup(std::size_t n);
	/// @brief Reads one block of the size it was set up for, from the region's start.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	SampleReadConfig config_;
};

/// @brief One whole stretched voice case's configuration.
struct StretchVoiceConfig {
	uint32_t pitch_increment = 1u << 24; ///< The heads' rate, 8.24: 2^24 is unpitched (the native read).
	uint32_t ratio = 13'421'773;         ///< The stretch ratio, 8.24: 0.8, the source read slower than it plays.
};

/// @brief A sample voice's stretched render minus the app: `SampleStretcher` driving both read heads through a port
/// over a resident 16-bit stereo region, chunks of 4,096 frames walked as a sample's are.
/// @details Setup seats the newer head, begins plainly and renders a second untimed so the hops are in their steady
/// pattern; each block then prepares and renders one part.
class StretchVoiceCase {
public:
	/// @brief A case of @p config.
	/// @param config The case's configuration.
	constexpr explicit StretchVoiceCase(const StretchVoiceConfig& config) : config_{config} {}

	/// @brief The voice afresh, warmed up.
	/// @param n Block size to set up for, in frames.
	void setup(std::size_t n);
	/// @brief Renders one block.
	/// @param n Block size, in frames; the size passed to setup().
	void block(std::size_t n);

private:
	StretchVoiceConfig config_;
};

/// @brief One live pitch shifter case's configuration.
struct PitchShiftConfig {
	int32_t phase_increment = 1 << 24; ///< The shift, 8.24: 2^24 is unshifted.
	bool stereo = false;               ///< A stereo input; otherwise the left channel.
	bool percussive = false;           ///< The harness's percussive signal; otherwise its saw.
};

/// @brief One voice's live pitch shifter as the input source renders it, the shared live input ingesting each block.
/// @details Setup fills the codec ring with the case's signal, makes the input and the shifter afresh, and renders a
/// second of blocks untimed so the hops are in their steady pattern.
class PitchShiftCase {
public:
	/// @brief A case of @p config.
	/// @param config The case's configuration.
	constexpr explicit PitchShiftCase(const PitchShiftConfig& config) : config_{config} {}

	/// @brief The shifter afresh, warmed up.
	/// @param n Block size to set up for, in samples.
	void setup(std::size_t n);
	/// @brief Renders one block of the size it was set up for.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	PitchShiftConfig config_;
};

/// @brief The pitch shift cases' rates, 8.24: up 7 semitones, down an octave.
inline constexpr int32_t kPitchShiftUp7 = 25137421;
inline constexpr int32_t kPitchShiftDown12 = 8388608;

/// @brief The reverb models the cases time. reverb_cases.cpp maps each to the engine's model, which this header
/// leaves out so that the host specs build it without the app's headers.
enum class ReverbKind : uint8_t {
	FREEVERB, ///< Freeverb
	MUTABLE,  ///< The Mutable plate
	DIGITAL,  ///< The Digital (Dattorro) plate
};

/// @brief The song's reverb block as the engine renders it (renderReverb, through effects::Reverb): the model at the
/// boot song's knobs, centred and unducked (both return levels 2^29), over the lanes output in place, fed from its own
/// send block.
/// @details Setup rebuilds the component at the model, as a song load does (zeroed memory), publishes the boot song's
/// knobs, copies the lanes input's first n frames (fill_compressor_input()) into the lanes output and fills the send
/// with a tone. Each block renders over the block before's output, from the same send, which the reverb reads and
/// leaves as it is. The timing does not depend on the data.
class ReverbCase {
public:
	static constexpr std::size_t kLanes = 2; ///< Left and right.

	/// @brief A case of @p kind.
	/// @param kind The model the case times.
	constexpr explicit ReverbCase(ReverbKind kind) : kind_{kind} {}

	/// @brief The model built afresh at the boot song's knobs, and the block for @p n frames.
	/// @param n Block size to set up for, in frames.
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for, in place.
	/// @param n Block size, in frames; the size passed to setup().
	void block(std::size_t n);

private:
	ReverbKind kind_;
};

/// @brief One DX7 case's patch and engine.
struct Dx7Config {
	uint8_t algorithm; ///< The algorithm index, 0 to 31.
	uint8_t feedback;  ///< 0 to 7.
	uint8_t engine;    ///< The patch's engine mode: 1 modern, 2 MkI.
	bool lfo;          ///< The LFO patch: wave 4 at rate 35, pitch and amplitude modulation, AMS 3 on every op.
};

/// @brief Modern engine, algorithm 1 at full feedback.
inline constexpr Dx7Config kDx7ModernAlg1{.algorithm = 0, .feedback = 7, .engine = 1, .lfo = false};
/// @brief Modern engine, algorithm 32 with the LFO patch.
inline constexpr Dx7Config kDx7ModernAlg32{.algorithm = 31, .feedback = 0, .engine = 1, .lfo = true};
/// @brief MkI engine, algorithm 1 at full feedback.
inline constexpr Dx7Config kDx7MkIAlg1Fb{.algorithm = 0, .feedback = 7, .engine = 2, .lfo = false};
/// @brief MkI engine, algorithm 4 at full feedback: the three-op feedback loop.
inline constexpr Dx7Config kDx7MkIAlg4Fb3{.algorithm = 3, .feedback = 7, .engine = 2, .lfo = false};

/// @brief A DX7 voice's block as a sound renders it: the patch's LFO, then the voice adapter's render (pitch, control,
/// compute), mono.
/// @details Setup builds a patch from the init voice with every op sounding (output level 90, rates 99/50/40/30, levels
/// 99/80/60/0, coarse 1 to 6), sets its algorithm, feedback and engine, and starts a note (60, velocity 100). Each
/// block renders the next n samples of that held note.
class Dx7Case {
public:
	/// @brief A case of @p config.
	/// @param config The case's configuration.
	constexpr explicit Dx7Case(const Dx7Config& config) : config_{config} {}

	/// @brief Rebuilds the rig's patch for this case and starts a fresh note, for blocks of @p n samples.
	/// @param n Block size to set up for, in samples.
	void setup(std::size_t n);
	/// @brief Renders one block of the size it was set up for.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	Dx7Config config_;
};

/// @brief Which virtual-analog shape a @ref VaShapeCase renders.
enum class VaWave : uint8_t { SAW, SQUARE, TRIANGLE, ANALOG_SAW };

/// @brief One virtual-analog shape case's wave, pitch and sync.
struct VaShapeConfig {
	VaWave wave;        ///< The shape.
	uint32_t increment; ///< The audible increment, UQ0.32.
	bool sync;          ///< Hard-synced to a master at two fifths of the audible pitch.
};

/// @brief The crude saw at A1, free-running.
inline constexpr VaShapeConfig kVaSawCrude{.wave = VaWave::SAW, .increment = kA1Increment, .sync = false};
/// @brief The crude saw at A1, hard-synced.
inline constexpr VaShapeConfig kVaSawCrudeSync{.wave = VaWave::SAW, .increment = kA1Increment, .sync = true};
/// @brief The crude square at A1, hard-synced.
inline constexpr VaShapeConfig kVaSquareCrudeSync{.wave = VaWave::SQUARE, .increment = kA1Increment, .sync = true};
/// @brief The crude triangle at A1, hard-synced.
inline constexpr VaShapeConfig kVaTriangleCrudeSync{.wave = VaWave::TRIANGLE, .increment = kA1Increment, .sync = true};
/// @brief The band-limited saw at A3, hard-synced (the windowed sync oscillator).
inline constexpr VaShapeConfig kVaSawSync{.wave = VaWave::SAW, .increment = kA3Increment, .sync = true};
/// @brief The analog saw at A3, hard-synced.
inline constexpr VaShapeConfig kVaAnalogSawSync{.wave = VaWave::ANALOG_SAW, .increment = kA3Increment, .sync = true};

/// @brief A virtual-analog shape's block as a voice renders it: `sources::va`'s render, its VCA mixing into the
/// output at a fixed amplitude of a quarter, with the CPU not dire.
/// @details Setup restarts the shape and its master at phase 0. A synced case's master runs at two fifths of the
/// audible increment and advances by the block after each render, as the voice's master oscillator does; at A1 that
/// is a crossover about every 2,000 samples, at A3 about every 500.
class VaShapeCase {
public:
	/// @brief A case of @p config.
	/// @param config The case's configuration.
	constexpr explicit VaShapeCase(const VaShapeConfig& config) : config_{config} {}

	/// @brief Restarts the shape and its master, for blocks of @p n samples.
	/// @param n Block size to set up for, in samples.
	void setup(std::size_t n);
	/// @brief Renders one block of the size it was set up for.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	VaShapeConfig config_;
};

/// @brief One FM engine case's operators, feedback, unison and levels.
/// @details Each field picks the kernel paths a block runs through, so each case times a different mix of them: the
/// NEON sine and FM loops (no feedback), the scalar feedback loops, the scalar modulator chain, and the stereo pan.
struct FmConfig {
	uint8_t modulators; ///< How many modulators sound: 0 (plain carriers), 1 (modulator 0) or 2.
	bool chain;         ///< Modulator 1 modulates modulator 0 rather than the carriers.
	bool carrier_fb;    ///< The carriers have feedback.
	bool modulator_fb;  ///< The modulators have feedback.
	uint8_t unison;     ///< Unison parts, 1 to 8.
	bool stereo;        ///< The unison parts spread across the stereo field.
	bool ramp;          ///< Every level changes each block, so the amplitudes ramp rather than hold.
};

/// @brief Two carriers alone, held: the NEON sine.
inline constexpr FmConfig kFmCarriers{.modulators = 0,
                                      .chain = false,
                                      .carrier_fb = false,
                                      .modulator_fb = false,
                                      .unison = 1,
                                      .stereo = false,
                                      .ramp = false};
/// @brief Two carriers alone, ramping: the NEON sine with the ramp's lanes.
inline constexpr FmConfig kFmCarriersRamp{.modulators = 0,
                                          .chain = false,
                                          .carrier_fb = false,
                                          .modulator_fb = false,
                                          .unison = 1,
                                          .stereo = false,
                                          .ramp = true};
/// @brief Modulator 0 into two carriers, held: the NEON sine, then the NEON FM.
inline constexpr FmConfig kFmMod1{.modulators = 1,
                                  .chain = false,
                                  .carrier_fb = false,
                                  .modulator_fb = false,
                                  .unison = 1,
                                  .stereo = false,
                                  .ramp = false};
/// @brief Both modulators beside each other into two carriers, ramping.
inline constexpr FmConfig kFmMod2Ramp{.modulators = 2,
                                      .chain = false,
                                      .carrier_fb = false,
                                      .modulator_fb = false,
                                      .unison = 1,
                                      .stereo = false,
                                      .ramp = true};
/// @brief Modulator 1 into modulator 0 into two carriers, no feedback: modulator 0 takes the scalar FM loop.
inline constexpr FmConfig kFmModChain{.modulators = 2,
                                      .chain = true,
                                      .carrier_fb = false,
                                      .modulator_fb = false,
                                      .unison = 1,
                                      .stereo = false,
                                      .ramp = false};
/// @brief Both modulators into two carriers with feedback: the carriers take the scalar feedback loop.
inline constexpr FmConfig kFmCarrierFb{.modulators = 2,
                                       .chain = false,
                                       .carrier_fb = true,
                                       .modulator_fb = false,
                                       .unison = 1,
                                       .stereo = false,
                                       .ramp = false};
/// @brief The chain with feedback on every operator: all four operators take the scalar feedback loops.
inline constexpr FmConfig kFmAllFb{.modulators = 2,
                                   .chain = true,
                                   .carrier_fb = true,
                                   .modulator_fb = true,
                                   .unison = 1,
                                   .stereo = false,
                                   .ramp = false};
/// @brief Both modulators into two carriers, no feedback, in four unison parts spread in stereo.
inline constexpr FmConfig kFmUnison4Stereo{.modulators = 2,
                                           .chain = false,
                                           .carrier_fb = false,
                                           .modulator_fb = false,
                                           .unison = 4,
                                           .stereo = true,
                                           .ramp = false};
/// @brief The chain with feedback on every operator, in four unison parts spread in stereo: the heaviest FM voice.
inline constexpr FmConfig kFmUnison4AllFbStereo{.modulators = 2,
                                                .chain = true,
                                                .carrier_fb = true,
                                                .modulator_fb = true,
                                                .unison = 4,
                                                .stereo = true,
                                                .ramp = false};

/// @brief An FM voice's block as the voice renders it: `engines::FMEngine::render` over a held note (60) at the case's
/// operators, feedback and unison, then the modulator levels stored for the next block as the voice stores them.
/// @details Setup works out the note's phase increments through the engine (as a note-on does, without starting the
/// sources, which FM does not render) and clears the levels' de-zipper. A ramping case swaps every level between two
/// values each block, so every block ramps; a held case keeps them, so after the first block every level holds.
class FmCase {
public:
	/// @brief A case of @p config.
	/// @param config The case's configuration.
	constexpr explicit FmCase(const FmConfig& config) : config_{config} {}

	/// @brief Sets up the rig's engine, voice and levels for this case, for blocks of @p n samples.
	/// @param n Block size to set up for, in samples.
	void setup(std::size_t n);
	/// @brief Renders one block of the size it was set up for.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	FmConfig config_;
};

/// @brief One FFT case's transform.
struct FftConfig {
	bool inverse;      ///< Inverse (bins to samples) rather than forward.
	int32_t magnitude; ///< log2 of the real transform's length.
};

/// @brief One int32 real transform of 2^magnitude points per block, whatever the block size: the figure to compare is
/// cycles per block, not per sample.
/// @details Setup takes the transform from FFTConfigManager::getConfig, built once and cached as the app does, and on
/// first use allocates the input and output and fills the input from a fixed-seed noise stream, scaled as the FFT pin's
/// random set (forward samples >> 12, inverse words >> 8). A transform that cannot be built prints BENCH-ERROR.
class FftCase {
public:
	/// @brief A case of @p config.
	/// @param config The case's configuration.
	constexpr explicit FftCase(const FftConfig& config) : config_{config} {}

	/// @brief Takes the transform and its buffers.
	/// @param n Block size; the transform's length does not depend on it.
	void setup(std::size_t n);
	/// @brief Runs one transform.
	/// @param n Block size; unused.
	void block(std::size_t n);

private:
	FftConfig config_;
};

/// @brief Which home an effect chain case renders.
enum class FxChainHome : uint8_t {
	SOUND,  ///< A sound's FxSection after its voices.
	CLIP,   ///< A kit's or an audio track's chain.
	MASTER, ///< The song's master, both halves, with nothing mixed in between.
};

/// @brief One effect chain case's configuration.
struct FxChainConfig {
	FxChainHome home;
	/// The home's sequence written out over its components (bench/reference_chains.h); otherwise its runtime.
	bool reference;
};

/// @brief One block of a home's effect chain at typical settings, in place over the lanes output: the chorus, a
/// ringing digital delay, the EQ moved off flat, the bitcrush on, and the compressor on (a track chain's filter and
/// saturation too, and the master's filter); the owner's delay working state set up each block, as its owner does.
/// @details The runtime and the reference cases render the same components the same way, so their difference is the
/// cost of the runtime's call layer.
class FxChainCase {
public:
	static constexpr std::size_t kLanes = 2; ///< Left and right.

	/// @brief A case of @p config.
	/// @param config The case's configuration.
	constexpr explicit FxChainCase(const FxChainConfig& config) : config_{config} {}

	/// @brief The home's chain anew, its settings handed over as an owner hands them over, and the block for @p n
	/// frames.
	/// @param n Block size to set up for, in samples (frames for the stereo and lanes cases).
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for, in place.
	/// @param n Block size, in samples (frames for the stereo and lanes cases); the size passed to setup().
	void block(std::size_t n);

private:
	FxChainConfig config_;
};

/// @brief Which stage an envelope case times.
enum class EnvelopeKind : uint8_t {
	ATTACK,
	DECAY,
	SUSTAIN,
	RELEASE,
	HOLD, ///< an AHD's
	SLEW, ///< an AR's, toward its level
};

/// @brief Classic's `Envelope` (deluge.instruments.classic.audio.modulation) rendered once per block, as a voice
/// renders each of its four.
/// @details Classic ADSR but for the last two kinds, in one stage for the whole run: at 64 position steps a sample a
/// stage lasts 131,072 samples, and a run is 8,704. Its cycles per sample divide the block's cost by n, though it works
/// once per block. The case of 64 is sixteen voices' envelopes, whose state the block walks.
class EnvelopeCase {
public:
	/// @param kind  The stage.
	/// @param count How many envelopes a block renders, at most 64.
	constexpr explicit EnvelopeCase(EnvelopeKind kind, std::size_t count = 1) : kind_{kind}, count_{count} {}
	/// @brief Puts the envelopes in the stage.
	void setup(std::size_t n);
	/// @brief Renders each envelope's block.
	void block(std::size_t n);

private:
	EnvelopeKind kind_;
	std::size_t count_;
};

/// @brief Which patching a matrix case times.
enum class ModMatrixKind : uint8_t {
	TYPICAL, ///< a block's patching with a held note's moving sources: envelopes 1 and 2, the LFOs, the sidechain.
	ALL,     ///< a block's patching with every source changed.
	INITIAL, ///< the initial patching, as eight note-ons would.
};

/// @brief One block of the q31 matrix's patching for the mod-matrix workload (bench/mod_matrix_workload.h): the
/// instrument's pass, then eight voices' passes, each voice taking the instrument's sources first, as Voice::render
/// does.
/// @details The PatchCableSet is built by hand (no ModelStack) and its setupPatching compiles the program. The figure
/// to compare is cycles per block (cycles / k): the block size does not change the work.
class MatrixCase {
public:
	constexpr explicit MatrixCase(ModMatrixKind kind) : kind_{kind} {}
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	ModMatrixKind kind_;
};

/// @brief What one base edit costs to publish: a synth's patched set with one automated lane, snapshotted after each
/// base change and the snapshot freed (the publish's build, without the swap or the retire).
/// @details The figure to compare is cycles per block (cycles / k): the block size does not change the work.
class PublishCase {
public:
	void setup(std::size_t n);
	void block(std::size_t n);
};

/// @brief Which lane edit a LaneEditCase times.
enum class LaneEdit : uint8_t {
	WriteOwn,  ///< one node rewritten in a lane whose version nothing else holds: in place
	WriteHeld, ///< the same after a snapshot of the lane, as an undo step takes one, which the case then drops
	Shift,     ///< a shift by one: a copy, the shift, the old version freed
};

/// @brief The lane edit cases: what one edit of a 64-node lane costs, with and without an undo step's hold on it.
/// @details The figure to compare is cycles per block (cycles / k): the block size does not change the work.
class LaneEditCase {
public:
	explicit LaneEditCase(LaneEdit kind) : kind_{kind} {}
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	LaneEdit kind_;
	int64_t value_{0};
};

/// @brief What a SlotRecordCase times.
enum class SlotRecord : uint8_t {
	Read,      ///< a synth track's slot found by its id among a song's records: what a sound's state() costs
	WriteOwn,  ///< a write of a slot whose record nothing else holds: in place
	WriteHeld, ///< the same after taking the record's version, as an undo step will, which the case then drops
};

/// @brief The slot record cases: what finding a synth track's instrument slot by id costs, and one write of it with and
/// without a held version, in a song of kSlotOutputs synth tracks.
/// @details The figure to compare is cycles per block (cycles / k): the block size does not change the work.
class SlotRecordCase {
public:
	explicit SlotRecordCase(SlotRecord kind) : kind_{kind} {}
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	SlotRecord kind_;
	int32_t value_{0};
};

/// @brief The param store case: the first write of a synth clip's param manager while an undo step holds its version,
/// in a song of kSlotOutputs clip managers of kParamStoreCables cables each: the manager's structure copied (its lanes
/// shared), as a versioned edit's first write of it pays. The figure to compare is cycles per block, beside
/// slot_write_held's.
class ParamStoreWriteHeldCase {
public:
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	uint8_t value_{0};
};

/// @brief What an OutputRecordCase times.
enum class OutputRecord : uint8_t {
	Capture,      ///< a recorded edit's first write of a synth output's name: the record and its part copied, noted
	UndoIdentity, ///< an undo of one output pair whose record is still at its after version: the before put back
	UndoParts,    ///< the same after a write no step holds to another part: the parts merged back (restore3)
};

/// @brief The output record pair cases: what a step holding an output's versions either side costs to record and to
/// undo, in a song of kSlotOutputs synth tracks.
/// @details The figure to compare is cycles per block (cycles / k): the block size does not change the work. The undo
/// cases make their pair in the block too (a write of the name, and for UndoParts one of the mute): compare the two.
class OutputRecordCase {
public:
	explicit OutputRecordCase(OutputRecord kind) : kind_{kind} {}
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	OutputRecord kind_;
	int32_t value_{0};
};

/// @brief What one publish of the song's topology costs at an operation's end: the snapshot built from the records and
/// the runtime lists of a song of kTopologyOutputs outputs, and freed (the build, without the swap or the retire).
/// @details The figure to compare is cycles per block (cycles / k): the block size does not change the work. The song
/// is a blank song of the case's own (the bench runs before the app has one) holding kTopologyOutputs MIDI outputs.
class TopologyPublishCase {
public:
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	std::size_t built_{0};
};

/// @brief What the render-epoch retire of model payloads costs: kRetiredPayloads payloads let go of, then reclaimed
/// once two render blocks have begun since, through a queue of the case's own (their destroy counts, frees nothing).
/// @details The figure to compare is cycles per block (cycles / k): the block size does not change the work.
class ModelRetireCase {
public:
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	std::size_t destroyed_{0};
};

/// @brief What the render's take of a track table costs (model::apply_plays): kPlaysTracks tracks' plays, kPlaysKits of
///        them kits of kPlaysKitRows rows, copied into what the render plays; the take alternates two tables that
///        differ in one track's channel and one row's note, as a pass that wrote one of each stages one.
/// @details The figure to compare is cycles per block (cycles / k): the block size does not change the work.
class PlaysTakeCase {
public:
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	std::size_t taken_{0};
};

/// @brief What a MIDI track's post-arp note-on and note-off, then a CV track's, cost on the render tier, where they
///        read the track's settings (its channel, its MPE settings, its CV modes).
/// @details The figure to compare is cycles per block (cycles / k): one pair of each per block.
class MidiNotePlaysCase {
public:
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	std::size_t played_{0};
};

/// @brief What a LongRowCase times.
enum class LongRow : uint8_t {
	Walk,        ///< the render's walk of the row: each note found from the play position and read, once round
	InsertErase, ///< one note inserted in the row's middle and erased again
	Undo,    ///< an undo of a one-note insert in the row record's middle, a note at its start changed since: per note
	Play,    ///< the row played once round in a CV clip, as the render plays it: each note's start and end processed
	KitPlay, ///< the same notes across eight gate drum rows of a kit clip, played once round as the render plays them
};

/// @brief The long-row cases: a row of 2,000 notes, walked as the render walks it, or edited in its middle; or its
///        record's pair for a one-note insert put back, note by note (restore3); or played in a clip by the clip's
///        own sequencing (InstrumentClip::processCurrentPos), at each note's start and end; or spread across a kit
///        clip's eight rows and played the same way.
/// @details The figure to compare is cycles per block (cycles / k): the block size does not change the work. The undo
///          case makes its pair in the block too (the record's versions either side of the insert, and the later
///          write).
class LongRowCase {
public:
	explicit LongRowCase(LongRow kind) : kind_{kind} {}
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	LongRow kind_;
	int64_t sink_{0};
};

/// @brief The float kernels' bench settings, one struct per kernel: the kernel, its settings for a lane and block, and
/// whether the settings change every block.
struct FloatOnePoleSettings {
	using Kernel = dsp::fp::OnePole;          ///< The kernel timed.
	static constexpr bool kRetargets = false; ///< Configured once, at setup.
	/// @return Cutoff 0.01 + 0.02 per lane, LOW_PASS.
	[[nodiscard]] static Kernel::Settings settings(std::size_t lane, std::size_t /*block*/) {
		return {.cutoff = 0.01f + 0.02f * static_cast<dsp::f32>(lane), .mode = Kernel::Mode::LOW_PASS};
	}
};

/// @brief The smoother's bench settings; see FloatOnePoleSettings.
struct FloatSmootherSettings {
	using Kernel = dsp::fp::Smoother;        ///< The kernel timed.
	static constexpr bool kRetargets = true; ///< Configured every block, as its owner sets the target.
	/// @return EXPONENTIAL, time 64, the target +0.5 on even blocks and -0.5 on odd ones.
	[[nodiscard]] static Kernel::Settings settings(std::size_t /*lane*/, std::size_t block) {
		return {.target = (block % 2 == 0) ? 0.5f : -0.5f, .time = 64.f, .mode = Kernel::Mode::EXPONENTIAL};
	}
};

/// @brief The SVF's bench settings; see FloatOnePoleSettings.
struct FloatSvfSettings {
	using Kernel = dsp::fp::Svf;              ///< The kernel timed.
	static constexpr bool kRetargets = false; ///< Configured once, at setup.
	/// @return Cutoff 0.01 per lane + 1, Q 2, LOW_PASS.
	[[nodiscard]] static Kernel::Settings settings(std::size_t lane, std::size_t /*block*/) {
		return {.cutoff = 0.01f * static_cast<dsp::f32>(lane + 1), .q = 2.f, .mode = Kernel::Mode::LOW_PASS};
	}
};

/// @brief The ladder's bench settings in flavour @p M; see FloatOnePoleSettings.
template <dsp::fp::Ladder::Mode M>
struct FloatLadderSettings {
	using Kernel = dsp::fp::Ladder;           ///< The kernel timed.
	static constexpr bool kRetargets = false; ///< Configured once, at setup.
	/// @return Lane @p lane's response LP24, LP12, HP and BP in turn, cutoff 0.02 + 0.03 per lane, resonance 2,
	/// drive 2, compensated, flavour M.
	[[nodiscard]] static Kernel::Settings settings(std::size_t lane, std::size_t /*block*/) {
		using Response = Kernel::Response;
		constexpr std::array kResponses{Response::LP24, Response::LP12, Response::HP, Response::BP};
		return {.cutoff = 0.02f + (0.03f * static_cast<dsp::f32>(lane)),
		        .resonance = 2.f,
		        .drive = 2.f,
		        .compensate = true,
		        .response = kResponses[lane % 4],
		        .mode = M};
	}
};
using FloatLadderCleanSettings = FloatLadderSettings<dsp::fp::Ladder::Mode::CLEAN>; ///< The CLEAN flavour.
using FloatLadderDriveSettings = FloatLadderSettings<dsp::fp::Ladder::Mode::DRIVE>; ///< The DRIVE flavour.

/// @brief The SVF bank's bench settings; see FloatOnePoleSettings.
struct FloatSvfBandSettings {
	using Kernel = dsp::fp::Svf;              ///< The kernel timed.
	static constexpr bool kRetargets = false; ///< Configured once, at setup.
	/// @return The bank's band: cutoff 0.01 · 2^lane, Q 5, BAND_PASS.
	[[nodiscard]] static Kernel::Settings settings(std::size_t lane, std::size_t /*block*/) {
		return {.cutoff = 0.01f * static_cast<dsp::f32>(1U << lane), .q = 5.f, .mode = Kernel::Mode::BAND_PASS};
	}
};

/// @brief Flush-to-zero for a float case's blocks, which the float instrument runs under.
/// @details **On the device** (a DELUGE_DSP_BENCH image) `enable` sets it at the case's first setup and never restores
/// it, so the warm-up, the timed blocks and every later case run with FPSCR.FZ set, and `scope` costs nothing. **On the
/// host** `enable` does nothing and `scope` holds it for one block, so no later spec runs with it set.
class FloatBenchFlush {
public:
#if defined(DELUGE_DSP_BENCH)
	/// @brief Sets flush-to-zero, once, for the rest of the run.
	void enable() {
		if (!flush_) {
			flush_.emplace();
		}
	}
	/// @brief Nothing: flush-to-zero is already set.
	[[nodiscard]] static std::nullopt_t scope() { return std::nullopt; }

private:
	std::optional<dsp::fp::FlushToZero> flush_;
#else
	/// @brief Nothing: each block sets it for its own span.
	static void enable() {}
	/// @brief Flush-to-zero until the returned object ends.
	[[nodiscard]] static dsp::fp::FlushToZero scope() { return dsp::fp::FlushToZero{}; }
#endif
};

/// @brief `Mono<K>` over one stream of f32: the float input into the float output.
/// @details **Timed state:** the kernel's state carries from block to block from rest at setup, following the one
/// input block the case repeats, under flush-to-zero (FloatBenchFlush). A kernel that retargets
/// (the smoother) is configured again at the start of every block, inside the timed region, as its owner does.
/// @tparam S The kernel's settings: FloatOnePoleSettings, FloatSmootherSettings or FloatSvfSettings.
template <class S>
class FloatMonoCase {
public:
	using Component = dsp::Mono<typename S::Kernel>; ///< The component timed.

	/// @brief Configures from rest, fills the f32 input and takes the blocks' spans for @p n samples.
	/// @param n Block size to set up for, in samples.
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const Component& component() const { return mono_; }

private:
	Component mono_;
	FloatBenchFlush flush_;
	dsp::fp::Signal in_;
	dsp::fp::Buffer out_;
	std::size_t block_ = 0;
};

/// @brief `Poly<K, N>`: N independent streams of f32, one per NEON lane, each with its own settings.
/// @details **Timed state:** as FloatMonoCase for every lane, each lane following its own slice of the f32 input and
/// writing its own slice of the output. Cycles are per channel-sample (`kLanes = N`).
/// @tparam S The kernel's settings, as FloatMonoCase.
/// @tparam N The lane count: 2 or 4.
template <class S, std::size_t N>
class FloatPolyCase {
public:
	static constexpr std::size_t kLanes = N;            ///< The streams per block.
	using Component = dsp::Poly<typename S::Kernel, N>; ///< The component timed.

	/// @brief Configures every lane from rest, fills the f32 input and takes the blocks' spans for @p n samples.
	/// @param n Block size to set up for, in samples per lane.
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in samples per lane; the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const Component& component() const { return poly_; }

private:
	Component poly_;
	FloatBenchFlush flush_;
	std::array<dsp::fp::Signal, N> in_;
	std::array<dsp::fp::Buffer, N> out_;
	std::size_t block_ = 0;
};

/// @brief `Linked<K, N, Frame<f32, N>>`: N streams of interleaved f32 frames through one kernel configuration.
/// @details **Timed state:** as FloatMonoCase for every lane, the lanes sharing lane 0's settings, the frames
/// interleaved in one input block and one output block. Cycles are per channel-sample (`kLanes = N`).
/// @tparam S The kernel's settings, as FloatMonoCase (never a retargeting one).
/// @tparam N The lane count.
template <class S, std::size_t N>
class FloatLinkedCase {
public:
	static constexpr std::size_t kLanes = N;                                       ///< The lanes per frame.
	using Component = dsp::Linked<typename S::Kernel, N, dsp::Frame<dsp::f32, N>>; ///< The component timed.

	/// @brief Configures from rest, fills the f32 input and takes the blocks' spans for @p n frames.
	/// @param n Block size to set up for, in frames.
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in frames; the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const Component& component() const { return linked_; }

private:
	Component linked_;
	FloatBenchFlush flush_;
	dsp::Signal<dsp::Frame<dsp::f32, N>> in_;
	dsp::Buffer<dsp::Frame<dsp::f32, N>> out_;
};

/// @brief `Bank<Svf, 4, mix::Sum>`: one stream of f32 into four band-pass filters, summed.
/// @details **Timed state:** four band-pass states carry from block to block from rest at setup, all four reading
/// the one input block the case repeats, under flush-to-zero (FloatBenchFlush). One input sample is one
/// block sample, so the figure is cycles per input sample (no `kLanes`): four filters' work.
class FloatBankCase {
public:
	using Component = dsp::Bank<dsp::fp::Svf, 4, dsp::mix::Sum>; ///< The component timed.

	/// @brief Configures the four bands from rest, fills the f32 input and takes the blocks' spans for @p n samples.
	/// @param n Block size to set up for, in samples.
	void setup(std::size_t n);
	/// @brief Processes one block of the size it was set up for.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const Component& component() const { return bank_; }

private:
	Component bank_;
	FloatBenchFlush flush_;
	dsp::fp::Signal in_;
	dsp::fp::Buffer out_;
};

/// @brief A lane's gate event in a block of the float voice cases.
enum class FloatGate : uint8_t {
	NONE, ///< No event.
	ON,   ///< gate-on.
	OFF,  ///< gate-off.
};

/// @brief The gate schedule of the float voice cases: every lane is gated on once in 8 blocks and off 4 blocks later,
/// lane l's schedule l · 2 blocks behind lane 0's, so at any block the lanes sit in different stages and a stage
/// change falls inside the timed region.
/// @param lane The lane.
/// @param block The block's number since setup.
/// @return The event to run at the start of that block.
[[nodiscard]] constexpr FloatGate float_gate_at(std::size_t lane, std::size_t block) {
	switch ((block + (2 * lane)) % 8) {
	case 0:
		return FloatGate::ON;
	case 4:
		return FloatGate::OFF;
	default:
		return FloatGate::NONE;
	}
}

/// @brief Lane @p lane's envelope program in the float voice cases: ADSR, four-segment and ASR in turn, each with
/// lengths (in samples) that differ by lane. A rise of time constant t to 1 aiming at 1.2 lasts t·ln 6 and bends by
/// log2 6 octaves; a fall of one to within 1e-5 of it lasts t·ln 1e5 and bends by log2 1e5: the same shapes, as
/// segments.
[[nodiscard]] inline dsp::fp::Program float_voice_program(std::size_t lane) {
	const auto t = static_cast<dsp::f32>(lane);
	constexpr dsp::f32 kRise = 1.791759f;         // ln 6
	constexpr dsp::f32 kRiseOctaves = 2.5849625f; // log2 6
	constexpr dsp::f32 kFall = 11.512925f;        // ln 1e5
	constexpr dsp::f32 kFallOctaves = 16.609640f; // log2 1e5
	constexpr dsp::fp::Curves kCurves{.attack = kRiseOctaves, .decay = kFallOctaves, .release = kFallOctaves};
	switch (lane % 3) {
	case 0:
		return dsp::fp::adsr((20.f + (7.f * t)) * kRise, 40.f * kFall, 0.5f, (60.f + (11.f * t)) * kFall, kCurves);
	case 1:
		return dsp::fp::four_segment({0.9f, 0.4f, 0.6f, 0.1f}, {30.f, 25.f + t, 40.f, 50.f});
	default:
		return dsp::fp::asr((15.f + t) * kRise, 90.f * kFall, kCurves);
	}
}

/// @brief The BLEP oscillator's bench settings: a sawtooth, 0.0041 + 0.0137 per lane of the sample rate (lane 3 sits
/// in a sparser band than lane 0); never gated.
struct FloatBlepSettings {
	using Kernel = dsp::fp::BlepOscillator;  ///< The kernel timed.
	static constexpr bool kSawBands = false; ///< Whether the kernel reads the saw bands (build_saw_bands).
	static constexpr bool kGated = false;    ///< No gate events.
	static constexpr bool kHeld = false;     ///< Not held in sustain at setup.
	static constexpr auto kGateOn = 0;       ///< Unused.
	static constexpr auto kGateOff = 0;      ///< Unused.
	/// @return Lane @p lane's saw.
	[[nodiscard]] static Kernel::Settings settings(std::size_t lane) {
		return {.frequency = 0.0041f + (0.0137f * static_cast<dsp::f32>(lane)), .mode = Kernel::Mode::SAW};
	}
};

/// @brief The table oscillator's bench settings: the same pitches as FloatBlepSettings.
struct FloatTableSettings {
	using Kernel = dsp::fp::TableOscillator; ///< The kernel timed.
	static constexpr bool kSawBands = true;  ///< Whether the kernel reads the saw bands (build_saw_bands).
	static constexpr bool kGated = false;    ///< No gate events.
	static constexpr bool kHeld = false;     ///< Not held in sustain at setup.
	static constexpr auto kGateOn = 0;       ///< Unused.
	static constexpr auto kGateOff = 0;      ///< Unused.
	/// @return Lane @p lane's saw.
	[[nodiscard]] static Kernel::Settings settings(std::size_t lane) {
		return {.frequency = 0.0041f + (0.0137f * static_cast<dsp::f32>(lane))};
	}
};

/// @brief The envelope's bench settings: float_voice_program(lane), gated by float_gate_at.
struct FloatEnvelopeSettings {
	using Kernel = dsp::fp::Envelope;                   ///< The kernel timed.
	static constexpr bool kSawBands = false;            ///< Whether the kernel reads the saw bands (build_saw_bands).
	static constexpr bool kGated = true;                ///< Gate events run at each block's start.
	static constexpr bool kHeld = false;                ///< Not held in sustain at setup.
	static constexpr auto kGateOn = &Kernel::gate_on;   ///< The gate-on event.
	static constexpr auto kGateOff = &Kernel::gate_off; ///< The gate-off event.
	/// @return Lane @p lane's program.
	[[nodiscard]] static Kernel::Settings settings(std::size_t lane) { return {.program = float_voice_program(lane)}; }
};

/// @brief An envelope into a gain: the voice's amplifier, with the envelope's gate events reached through the chain.
using FloatVoiceVca = dsp::fp::Vca<dsp::fp::Envelope>;

/// @brief The voice of a BLEP saw, a low-pass SVF and an envelope amplifier.
struct FloatBlepVoiceSettings {
	using Kernel = dsp::Chain<dsp::fp::BlepOscillator, dsp::fp::Svf, FloatVoiceVca>; ///< The kernel timed.
	static constexpr bool kSawBands = false; ///< Whether the kernel reads the saw bands (build_saw_bands).
	static constexpr bool kGated = true;     ///< Gate events run at each block.
	static constexpr bool kHeld = false;     ///< Not held in sustain at setup.
	static constexpr auto kGateOn = dsp::part_event<2, &FloatVoiceVca::gate_on>;   ///< The gate-on event.
	static constexpr auto kGateOff = dsp::part_event<2, &FloatVoiceVca::gate_off>; ///< The gate-off event.
	/// @return Lane @p lane's voice: its own pitch, cutoff 0.03 + 0.05 per lane, Q 0.8 + 1 per lane, program and gain.
	[[nodiscard]] static Kernel::Settings settings(std::size_t lane) {
		const auto t = static_cast<dsp::f32>(lane);
		return Kernel::Settings{
		    FloatBlepSettings::settings(lane),
		    dsp::fp::Svf::Settings{.cutoff = 0.03f + (0.05f * t), .q = 0.8f + t, .mode = dsp::fp::Svf::Mode::LOW_PASS},
		    FloatVoiceVca::Settings{.envelope = {.program = float_voice_program(lane)}, .gain = 0.3f + (0.2f * t)}};
	}
};

/// @brief The same voice over the table oscillator.
struct FloatTableVoiceSettings {
	using Kernel = dsp::Chain<dsp::fp::TableOscillator, dsp::fp::Svf, FloatVoiceVca>; ///< The kernel timed.
	static constexpr bool kSawBands = true; ///< Whether the kernel reads the saw bands (build_saw_bands).
	static constexpr bool kGated = true;    ///< Gate events run at each block.
	static constexpr bool kHeld = false;    ///< Not held in sustain at setup.
	static constexpr auto kGateOn = dsp::part_event<2, &FloatVoiceVca::gate_on>;   ///< The gate-on event.
	static constexpr auto kGateOff = dsp::part_event<2, &FloatVoiceVca::gate_off>; ///< The gate-off event.
	/// @return Lane @p lane's voice, as FloatBlepVoiceSettings::settings.
	[[nodiscard]] static Kernel::Settings settings(std::size_t lane) {
		const auto t = static_cast<dsp::f32>(lane);
		return Kernel::Settings{
		    FloatTableSettings::settings(lane),
		    dsp::fp::Svf::Settings{.cutoff = 0.03f + (0.05f * t), .q = 0.8f + t, .mode = dsp::fp::Svf::Mode::LOW_PASS},
		    FloatVoiceVca::Settings{.envelope = {.program = float_voice_program(lane)}, .gain = 0.3f + (0.2f * t)}};
	}
};

/// @brief The ladder voice: FloatBlepVoiceSettings' saw and amplifier through a CLEAN LP24 ladder, every lane drifting.
/// @details Each lane has its own fp::Drift (time 32 blocks, seeded by lane), stepped once per block and applied as its
/// owner would: the pitch by 3 cents and the cutoff by 5% at full deflection, linearised (inc·(1 + d·depth)).
struct FloatLadderVoiceSettings {
	using Kernel = dsp::Chain<dsp::fp::BlepOscillator, dsp::fp::Ladder, FloatVoiceVca>; ///< The kernel timed.
	static constexpr bool kSawBands = false; ///< Whether the kernel reads the saw bands (build_saw_bands).
	static constexpr bool kGated = true;     ///< Gate events run at each block.
	static constexpr bool kHeld = false;     ///< Not held in sustain at setup.
	static constexpr auto kGateOn = dsp::part_event<2, &FloatVoiceVca::gate_on>;   ///< The gate-on event.
	static constexpr auto kGateOff = dsp::part_event<2, &FloatVoiceVca::gate_off>; ///< The gate-off event.
	static constexpr dsp::f32 kDriftTime = 32.f; ///< The drift's time constant, in blocks.
	static constexpr dsp::f32 kPitchDepth = static_cast<dsp::f32>(3.0 * std::numbers::ln2 / 1200.0); ///< 3 cents.
	static constexpr dsp::f32 kCutoffDepth = 0.05f;                                                  ///< 5%.
	/// @return Lane @p lane's voice: its own pitch, cutoff 0.03 + 0.05 per lane, resonance 2, program and gain.
	[[nodiscard]] static Kernel::Settings settings(std::size_t lane) { return drifted(lane, 0.f); }
	/// @return Lane @p lane's voice with its pitch and cutoff moved by the drift value @p d ∈ [−1, 1].
	[[nodiscard]] static Kernel::Settings drifted(std::size_t lane, dsp::f32 d) {
		const auto t = static_cast<dsp::f32>(lane);
		auto osc = FloatBlepSettings::settings(lane);
		osc.frequency = osc.frequency * (1.f + (d * kPitchDepth));
		return Kernel::Settings{
		    osc,
		    dsp::fp::Ladder::Settings{
		        .cutoff = (0.03f + (0.05f * t)) * (1.f + (d * kCutoffDepth)), .resonance = 2.f, .compensate = true},
		    FloatVoiceVca::Settings{.envelope = {.program = float_voice_program(lane)}, .gain = 0.3f + (0.2f * t)}};
	}
};

/// @brief A float generator's settings that drift: each lane is configured again every block from its fp::Drift.
template <class S>
concept drifting_source = requires(std::size_t lane, dsp::f32 d) {
	{ S::drifted(lane, d) } -> std::same_as<typename S::Kernel::Settings>;
};

/// @brief The envelope held in sustain: FloatEnvelopeSettings' programs, gated on once at setup and rendered until
/// every stage before the sustain has finished, with no gate event in the timed region.
struct FloatEnvelopeSustainSettings : FloatEnvelopeSettings {
	static constexpr bool kGated = false; ///< No gate events in the timed region.
	static constexpr bool kHeld = true;   ///< Gated on at setup and rendered into sustain.
};

/// @brief The envelope fading: every lane at full level starts a fade of kFadeSamples as the last one ends, so every
/// lane is always in one.
struct FloatEnvelopeFadeSettings : FloatEnvelopeSettings {
	static constexpr bool kGated = false;            ///< No gate events in the timed region.
	static constexpr std::size_t kFadeSamples = 128; ///< A soft cull's length.
	/// @brief The event that starts a lane's fade.
	static void fade(const Kernel::Coefficients& c, Kernel::State& s) {
		Kernel::gate_on(c, s);
		s.v = 1.f;
		Kernel::fade(s, static_cast<dsp::f32>(kFadeSamples));
	}
};

/// @brief The BLEP voice held in sustain, as FloatEnvelopeSustainSettings.
struct FloatBlepVoiceSustainSettings : FloatBlepVoiceSettings {
	static constexpr bool kGated = false; ///< No gate events in the timed region.
	static constexpr bool kHeld = true;   ///< Gated on at setup and rendered into sustain.
};

/// @brief `Mono<K>` of a float generator (oscillator, envelope or voice) into one f32 stream.
/// @details **Timed state:** the kernel renders from rest at setup under flush-to-zero (FloatBenchFlush), its state
/// carrying from block to block. A gated kernel gets float_gate_at(0, block)'s event at the start of every block,
/// inside the timed region: the gate cycle is 8 blocks with the gate-off 4 blocks after the gate-on and the programs'
/// stages are 15 to 93 samples long, so the cases are transition-heavy. A held kernel (kHeld) is gated on at setup and
/// rendered until it sits in sustain, and gets no event while timed: the steady state a held note is in between its
/// stage changes. A drifting kernel (drifting_source) steps its lane's fp::Drift and is configured again from it at the
/// start of every block, inside the timed region, as a voice's owner does.
/// @tparam S The kernel's settings: FloatBlepSettings, FloatTableSettings, FloatEnvelopeSettings or a voice's.
template <class S>
class FloatSourceMonoCase {
public:
	using Component = dsp::Mono<typename S::Kernel>; ///< The component timed.

	/// @brief Configures from rest, builds the saw bands when the kernel reads them and takes the output span.
	/// @param n Block size to set up for, in samples.
	void setup(std::size_t n);
	/// @brief Runs the block's gate event, then renders one block of the size it was set up for.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const Component& component() const { return mono_; }

private:
	Component mono_;
	FloatBenchFlush flush_;
	dsp::fp::Buffer out_;
	std::size_t block_ = 0;
	dsp::fp::Drift drift_; ///< Stepped only for a drifting_source.
};

/// @brief `Poly<K, N>` of a float generator: N independent streams, one per NEON lane, each with its own settings.
/// @details **Timed state:** as FloatSourceMonoCase for every lane, lane l gated by float_gate_at(l, block) so the
/// lanes are in different stages. Cycles are per channel-sample (`kLanes = N`).
/// @tparam S The kernel's settings, as FloatSourceMonoCase.
/// @tparam N The lane count: 2 or 4.
template <class S, std::size_t N>
class FloatSourcePolyCase {
public:
	static constexpr std::size_t kLanes = N;            ///< The streams per block.
	using Component = dsp::Poly<typename S::Kernel, N>; ///< The component timed.

	/// @brief Configures every lane from rest, builds the saw bands when the kernel reads them and takes the spans.
	/// @param n Block size to set up for, in samples per lane.
	void setup(std::size_t n);
	/// @brief Runs each lane's gate event, then renders one block of the size it was set up for.
	/// @param n Block size, in samples per lane; the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const Component& component() const { return poly_; }

private:
	Component poly_;
	FloatBenchFlush flush_;
	std::array<dsp::fp::Buffer, N> out_;
	std::size_t block_ = 0;
	std::array<dsp::fp::Drift, N> drift_; ///< Stepped only for a drifting_source.
};

/// @brief `Linked<K, N, Frame<f32, N>>` of a float generator: N streams as interleaved f32 frames through one kernel
/// configuration.
/// @details **Timed state:** as FloatSourceMonoCase for every lane, the lanes sharing lane 0's settings and gated
/// together by float_gate_at(0, block), so every lane is in the same stage. Cycles are per channel-sample
/// (`kLanes = N`).
/// @tparam S The kernel's settings, as FloatSourceMonoCase.
/// @tparam N The lane count.
template <class S, std::size_t N>
class FloatSourceLinkedCase {
public:
	static constexpr std::size_t kLanes = N;                                       ///< The lanes per frame.
	using Component = dsp::Linked<typename S::Kernel, N, dsp::Frame<dsp::f32, N>>; ///< The component timed.

	/// @brief Configures from rest, builds the saw bands when the kernel reads them and takes the output span.
	/// @param n Block size to set up for, in frames.
	void setup(std::size_t n);
	/// @brief Runs the block's gate event, then renders one block of the size it was set up for.
	/// @param n Block size, in frames; the size passed to setup().
	void block(std::size_t n);
	/// @return The component.
	[[nodiscard]] const Component& component() const { return linked_; }

private:
	Component linked_;
	FloatBenchFlush flush_;
	dsp::Buffer<dsp::Frame<dsp::f32, N>> out_;
	std::size_t block_ = 0;
};

/// @brief A float_warp case's configuration: the rate; the slots' modes, the depth and feedback; the shape; SUPER's
/// copies.
struct FloatWarpSettings {
	dsp::fp::warp::Rate rate = dsp::fp::warp::Rate::X2;                                           ///< The render rate.
	std::array<dsp::fp::warp::Mode, 2> modes{dsp::fp::warp::Mode::OFF, dsp::fp::warp::Mode::OFF}; ///< The slots.
	bool feedback = false;                                  ///< Slot 0 FM_PHASE with feedback.
	dsp::f32 depth = 0.6f;                                  ///< Every slot's depth.
	dsp::fp::warp::Shape shape = dsp::fp::warp::Shape::SAW; ///< The wave.
	std::size_t super_count = dsp::fp::warp::kSuperCopies;  ///< SUPER's copies.
	/// WAVETABLE(_2D): the built table's frames (float_wavetable_built: PLAIN, or ROTATING for the 2D shape); lane l
	/// at position 0.35 + 0.15·l.
	uint32_t table_frames = 0;
	dsp::f32 angle = 0.f; ///< WAVETABLE_2D: every lane's angle in degrees.
};

/// @brief One warped oscillator (fp::warp::Osc) over N voices, with its decimator at 2x.
/// @details **Timed state:** each lane at its own pitch (110 Hz · 1.5^lane), the slots at `depth`, the modulator a
/// fixed triangle at twice lane 0's pitch and a hard sync's master a phasor at lane 0's pitch, both filled at setup and
/// repeated every block; the phasors and the decimator carry from block to block from rest at setup, under
/// flush-to-zero. The oscillator and decimator live in float_warp_cases.cpp's per-lane-type statics, which every case
/// sets up afresh, so the case set holds only the settings. Cycles are per voice-sample at the output rate
/// (`kLanes = N`).
/// @tparam N 1 for the scalar stage, 4 for Pack<f32, 4>.
template <std::size_t N>
class FloatWarpCase {
public:
	static constexpr std::size_t kLanes = N; ///< The voices per block.
	/// @brief The signal type: f32 or Pack<f32, N>.
	using V = std::conditional_t<N == 1, dsp::f32, dsp::Pack<dsp::f32, N>>;

	/// @brief A case of @p settings.
	explicit FloatWarpCase(FloatWarpSettings settings) : settings_{settings} {}
	/// @brief Builds both band sets, configures every lane and fills the modulator and master blocks.
	/// @param n Block size, in output samples.
	void setup(std::size_t n);
	/// @brief Renders one block at the render rate, then decimates it at 2x.
	/// @param n Block size, in output samples; the size passed to setup().
	void block(std::size_t n);

private:
	FloatWarpSettings settings_;
	FloatBenchFlush flush_;
};

/// @brief A half-band decimator alone: a fixed 2x block in, one output block out.
/// @details **Timed state:** the decimator's state carries from block to block from rest at setup. Cycles are per
/// voice-sample at the output rate (`kLanes`: 1 for f32, 4 for Pack<f32, 4>).
/// @tparam V The voice type: f32 or Pack<f32, 4>.
/// @tparam D The decimator over V: the warp engine's (fp::warp::Decimator), or the 47-tap fp::HalfbandDecimator.
template <class V, class D>
class FloatHalfbandCase {
public:
	static constexpr std::size_t kLanes = sizeof(V) / sizeof(dsp::f32); ///< The voices per block.
	/// @brief Resets the history and fills the 2x input block.
	/// @param n Block size, in output samples.
	void setup(std::size_t n);
	/// @brief Decimates one block.
	/// @param n Block size, in output samples; the size passed to setup().
	void block(std::size_t n);

private:
	D decimator_;
	FloatBenchFlush flush_;
};

/// @brief A Wavetable FM recipe the wfm list times (the probe of the Wavetable FM design, §5.1).
enum class WfmRecipe : uint8_t {
	ADDITIVE, ///< Six operators heard, no cells: 1×.
	STACK,    ///< A DX-style chain 1 → 2 → … → 6, operator 6 the carrier: every send current.
	FB2,      ///< A two-operator loop (1 ↔ 2) feeding a chain of four.
	FB_ALL,   ///< All six in one loop (a ring, and operator 4 into itself).
	POSFB,    ///< Position feedback on two wavetable operators, each phase-modulated by a sine.
	POSMOD,   ///< Four sines moving two wavetable carriers' positions.
};

/// @brief One wfm case: a recipe under a schedule.
struct WfmConfig {
	WfmRecipe recipe = WfmRecipe::ADDITIVE;
	instruments::modern::audio::pool::Schedule schedule = instruments::modern::audio::pool::Schedule::Split;
};

/// @brief The Wavetable FM stage (instruments::modern::audio::pool::WfmStage) over N parts, a block at a time.
/// @details **Timed state:** each lane at its own pitch (110 Hz · 1.5^lane), position 0.35 + 0.15·lane, every
/// depth 0.5; the operators' envelopes gated on in the first block and held at their sustain after it; phases, levels
/// and the decimator carry from block to block from rest at setup, under flush-to-zero. Its WAVETABLE operators read a
/// 64-frame table in the built layout whose samples are a hash (no table builder linked). The stage's state lives in
/// wfm_cases.cpp's per-lane-type statics, set up afresh by every case. Cycles are per voice-sample at the output rate
/// (`kLanes = N`).
/// @tparam N 1, 2 or 4 parts.
template <std::size_t N>
class WfmCase {
public:
	static constexpr std::size_t kLanes = N; ///< The parts per block.

	/// @brief A case of @p config.
	explicit WfmCase(WfmConfig config) : config_{config} {}
	/// @brief Builds the saw bands and the table, the sound's Shared and the block's values, and the state at rest.
	/// @param n Block size, in output samples.
	void setup(std::size_t n);
	/// @brief Renders one block.
	/// @param n Block size, in output samples; the size passed to setup().
	void block(std::size_t n);
	/// @return The largest magnitude in the last block rendered, over every lane (the specs' check that it sounds).
	[[nodiscard]] dsp::f32 peak() const;

private:
	WfmConfig config_;
	FloatBenchFlush flush_;
	std::size_t n_ = 0;
};

/// @brief The wfm list's pool recipes: what each adds over the one before, so the cost tables are differences.
enum class WfmPoolRecipe : uint8_t {
	BASE,    ///< One sine operator heard, no cells: 1×.
	HELD2,   ///< BASE and a wavetable operator holding its frame: 1×.
	FM2,     ///< Two sines, 2 into 1: 2×.
	FM3,     ///< FM2 and a third sine, 3 into 2: 2×.
	MOVING3, ///< FM3 with operator 1 a wavetable whose position operator 3 moves: 2×.
};

/// @brief The wfm cases' pool: the Wavetable FM voice, up to 4 parts, blocks up to kMaxBlock.
using FloatWfmPool =
    instruments::modern::audio::pool::OwnedPool<instruments::modern::audio::pool::WfmVoiceChain, 4, kMaxBlock>;

/// @brief The Wavetable FM voice (its operators, the SVF and the amplifier) through audio::pool::VoicePool with kParts
/// parts held.
/// @details **Timed state:** kRecipe's sound (WfmPoolRecipe), parts p = 0 … kParts − 1 noted on at setup (note
/// 60 + p) and rendered into sustain; while timed the pool writes every part's block values and renders. The wavetable
/// operators read the wfm cases' hashed 64-frame table. Cycles are per voice-sample.
/// @tparam kParts 1, 2 or 4.
/// @tparam kRecipe The sound.
template <std::size_t kParts, WfmPoolRecipe kRecipe>
class WfmPoolCase {
public:
	static constexpr std::size_t kLanes = kParts; ///< The parts per block.
	/// @brief Sets the pool up afresh for the recipe and renders its parts into sustain.
	/// @param n Block size, in samples.
	void setup(std::size_t n);
	/// @brief Renders one block.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	FloatBenchFlush flush_;
};

/// @return @p c 's WfmCase's peak (WfmCase::peak), by its lane count.
[[nodiscard]] dsp::f32 wfm_case_peak(const Case& c);

/// @brief Lays out the float wavetable build's transforms (2^9 … 2^11 points) in the list's SDRAM scratch, builds
/// their tables and the source's two cycles: call once before timing build_float_wavetable().
void prepare_float_wavetable_build();
/// @brief Builds a table of @p kind from @p frames synthetic 2048-sample cycles (a sine morphing to a naive saw, mixed
/// from two cycles computed by prepare_float_wavetable_build) into the list's table, with the scratch in SDRAM.
/// @return Whether it built.
bool build_float_wavetable(dsp::fp::wavetable::Kind kind, uint32_t frames);
/// @brief The list's table built as @p kind from @p frames cycles (as build_float_wavetable), building it only when the
/// last build was of another frame count or kind, with the transforms prepared on first use; nullptr if it does not
/// build.
[[nodiscard]] const dsp::fp::wavetable::View* float_wavetable_built(uint32_t frames, dsp::fp::wavetable::Kind kind);

/// @brief The build's parts alone, for the bench's split: the 256 → 256 frame map (weights and application), and
/// @p count forward or inverse 2048-point transforms over the scratch. After prepare_float_wavetable_build().
void float_wavetable_map_256();
void float_wavetable_transforms(bool inverse, uint32_t count);

/// @brief The float_pool cases' pool: the BLEP voice, up to 8 parts (two Poly4 banks), blocks up to kMaxBlock.
using FloatPool =
    instruments::modern::audio::pool::OwnedPool<instruments::modern::audio::pool::BlepVoiceChain, 8, kMaxBlock>;

/// @brief The BLEP voice through audio::pool::VoicePool with kParts parts held: one bank shape's steady cost.
/// @details **Timed state:** parts p = 0 … kParts − 1 noted on at setup (note 60 + p; its block values those of
/// FloatBlepVoiceSettings' lane p: pitch, cutoff, Q and gain; every part on float_voice_program(0), the sound's
/// program) and rendered into sustain under flush-to-zero; while timed the pool writes every part's block values and
/// renders. Cycles are per voice-sample (`kLanes = kParts`); one bank's cost per sample is the figure times its parts.
/// @tparam kParts 1 to 8.
template <std::size_t kParts>
class FloatPoolCase {
public:
	static constexpr std::size_t kLanes = kParts; ///< The parts per block.
	/// @brief Sets the shared pool up afresh, notes kParts parts on and renders them into sustain.
	/// @param n Block size, in samples.
	void setup(std::size_t n);
	/// @brief Renders one block.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	FloatBenchFlush flush_;
};

/// @brief The BLEP voice through audio::pool::VoicePool, its shapes changing: two parts held, a third noted on,
/// released and culled in turn.
/// @details **Timed state:** two parts held in sustain from setup, as FloatPoolCase<2>, and a three-block cycle: a
/// note on (admitted at the next edge: Poly2 → Poly4, two lanes moved, a part started), a release and a cull (it fades
/// over that block), a block after its retirement (Poly4 → Poly2, two lanes moved). The cycle's blocks render 3, 3
/// and 2 parts. Cycles are per pool-sample (`kLanes = 1`).
class FloatPoolChurnCase {
public:
	static constexpr std::size_t kLanes = 1; ///< Per pool-sample.
	/// @brief Sets the shared pool up afresh with two parts held in sustain.
	/// @param n Block size, in samples.
	void setup(std::size_t n);
	/// @brief The cycle's event for this block, then one block.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	FloatBenchFlush flush_;
	std::size_t block_ = 0;
	uint32_t order_ = 0;
	FloatPool::VoiceId third_ = 0;
};

/// @brief The float_pool warp cases' pool: the warp voice, up to 4 parts, blocks up to kMaxBlock.
using FloatWarpPool =
    instruments::modern::audio::pool::OwnedPool<instruments::modern::audio::pool::WarpVoiceChain, 4, kMaxBlock>;

/// @brief The sound a float_pool_warp case plays.
enum class WarpPoolSound : uint8_t {
	PLAIN,         ///< Osc 1 a saw with FM phase from osc 2 and a fold, osc 2 a triangle: 2×.
	PLAIN_NO_FOLD, ///< PLAIN without osc 1's fold: 2×; fp_pool_warp_crossfade_kParts alternates the two.
	SUPER,         ///< Osc 1 a saw with SUPER (seven copies) alone, osc 2 a triangle: 1×.
	SUPER_PM,      ///< Osc 1 a saw with SUPER (seven copies) and FM phase from osc 2, osc 2 a triangle: 2×.
	/// Osc 1 the WAVETABLE shape (64 frames, position 0.5) with FM linear from osc 2 at wet 0.5 and SCAN from osc 2
	/// (a dry read beside a moving position, the shape's costliest), osc 2 a triangle: 2×.
	WT,
	WT2D,            ///< WT with osc 1 the WAVETABLE_2D shape (256 frames) at 45°: 2×.
	WT_SUPER,        ///< Osc 1 WAVETABLE_2D (256 frames, 45°) with SUPER (seven copies) alone: 1×.
	WT_SUPER_WARPED, ///< WT_SUPER with FM linear from osc 2 at wet 0.5 too (each copy's dry read): 2×.
};

/// @brief The warp voice through audio::pool::VoicePool with kParts parts held.
/// @details **Timed state:** the sound of float_pool_cases.cpp's warp_sound(kSound) (WarpPoolSound; osc 1 and osc 2
/// both mixed) at its rate, or at 1× with its warps when kDire; parts p = 0 … kParts − 1
/// noted on at setup (note 60 + p, osc 1 at FloatBlepVoiceSettings' lane p pitch, osc 2 at half of it) and rendered
/// into sustain; while timed the pool writes every part's block values and renders. Cycles are per voice-sample.
/// @tparam kParts 1, 2 or 4.
/// @tparam kDire Render at 1× with the warps kept (CPU pressure).
/// @tparam kSound The sound.
template <std::size_t kParts, bool kDire = false, WarpPoolSound kSound = WarpPoolSound::PLAIN>
class FloatWarpPoolCase {
public:
	static constexpr std::size_t kLanes = kParts; ///< The parts per block.
	/// @brief Builds both band sets, sets the shared warp pool up afresh and renders its parts into sustain.
	/// @param n Block size, in samples.
	void setup(std::size_t n);
	/// @brief Renders one block.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	FloatBenchFlush flush_;
};

/// @brief The float_pool_stages cases' pool: the warp row's voice (the warp source, the shaper slot, the filter/amp).
using FloatTonePool =
    instruments::modern::audio::pool::OwnedPool<instruments::modern::audio::pool::WarpToneChain, 4, kMaxBlock>;

/// @brief The warp voice's PLAIN sound through audio::pool::VoicePool on the tone chain, its shaper kind @p kShaper
/// (amount 0.6) and filter/amp path @p kPath (the LPG at level 0.8, colour 1, decay 1, so a struck part stays open
/// through the timing), kParts parts held as FloatWarpPoolCase holds them. Cycles are per voice-sample.
template <std::size_t kParts, instruments::modern::audio::pool::ShaperKind kShaper,
          instruments::modern::audio::pool::FilterAmpPath kPath>
class FloatTonePoolCase {
public:
	static constexpr std::size_t kLanes = kParts; ///< The parts per block.
	/// @brief Builds the band sets and the curves, sets the tone pool up afresh and renders its parts into sustain.
	void setup(std::size_t n);
	/// @brief Renders one block.
	void block(std::size_t n);

private:
	FloatBenchFlush flush_;
};

/// @brief The tone chain's pool with room for 8 parts: the sample_lanes cases' (1 to 8 parts, one pool type).
using SampleLanesTonePool =
    instruments::modern::audio::pool::OwnedPool<instruments::modern::audio::pool::WarpToneChain, 8, kMaxBlock>;

/// @brief The bytes sweep_cache walks: twice the RZ/A1L's 128 KB L2 (an L2C-310; the RZ/A1L hardware manual's
/// overview), so no line of the case's state survives a sweep in L1 or L2.
inline constexpr std::size_t kCacheSweepBytes = std::size_t{256} * 1024;

/// @brief Reads and writes one word in every 32-byte line of kCacheSweepBytes of SDRAM, evicting every line a case
/// last touched from both caches (the lines come back dirty, so the case's refills also pay the sweep's write-backs,
/// as a render after other sounds does).
void sweep_cache();

/// @brief The breakover bench's tone voice: FloatTonePoolCase on SvfAmp with shaper kind @p kShaper, its shaper laid
/// out as @p kLayout, at kParts parts (1, 2, 3, 4, 5 or 8: the pool's bank shapes). With @p kCold each block first
/// sweeps the caches (sweep_cache), whose own cost CacheSweepCase measures for the reader to subtract.
template <std::size_t kParts, instruments::modern::audio::pool::ShaperKind kShaper,
          instruments::modern::audio::pool::LaneLayout kLayout, bool kCold>
class SampleLanesToneCase {
public:
	static constexpr std::size_t kLanes = kParts; ///< The parts per block.
	/// @brief Sets the tone pool up afresh as FloatTonePoolCase does, the shaper laid out as kLayout.
	void setup(std::size_t n);
	/// @brief Renders one block, after a sweep when cold.
	void block(std::size_t n);

private:
	FloatBenchFlush flush_;
};

/// @brief sweep_cache alone: the cold cases' control, whose cycles a cold case's less give its own.
class CacheSweepCase {
public:
	static constexpr std::size_t kLanes = 1; ///< One sweep a block.
	void setup(std::size_t /*n*/) {}
	void block(std::size_t /*n*/) { sweep_cache(); }
};

/// @brief The voices the look_ahead list times on SvfAmp: the slice's BLEP voice (BlepVoiceChain) and the warp, WFM
/// and resonator tone chains (shaper at NONE, a String for the resonator).
enum class LookAheadVoice : uint8_t {
	Blep,
	Warp,
	Wfm,
	Resonator,
};

/// @brief One part of @p kVoice alone in a Mono bank, its tail stepped as @p kLook forces
/// (instruments::modern::audio::pool::LookAhead::Off, exact, or On, four samples at a time in closed form): the
/// breakover of look-ahead. With @p kCold each block first sweeps the caches (sweep_cache), whose cost CacheSweepCase
/// measures for the reader to subtract.
/// @details **Timed state:** the voice's pool case's sound and block values (FloatPoolCase's, the tone cases' on
/// SvfAmp, WfmPoolCase's BASE, FloatResonatorPoolCase's String), one part noted on and rendered into sustain under
/// flush-to-zero. Cycles are per voice-sample.
template <LookAheadVoice kVoice, instruments::modern::audio::pool::LookAhead kLook, bool kCold>
class LookAheadMonoCase {
public:
	static constexpr std::size_t kLanes = 1; ///< One part.
	/// @brief Sets the voice's pool up afresh with its part held into sustain.
	void setup(std::size_t n);
	/// @brief Renders one block, after a sweep when cold.
	void block(std::size_t n);

private:
	FloatBenchFlush flush_;
};

/// @brief Measurement only: @p kParts parts of @p kVoice (Blep or Warp), each alone in its own pool's Mono bank on
/// look-ahead, rendered one after another; per voice-sample, the price of a wider sample-laned tail, against the
/// Poly2/Poly4 banks' figures (fp_pool_blep_2/4, fp_tone_plain_2/4).
template <LookAheadVoice kVoice, std::size_t kParts>
class LookAheadSplitCase {
public:
	static constexpr std::size_t kLanes = kParts; ///< The parts per block.
	/// @brief Sets kParts pools up afresh, a part each held into sustain.
	void setup(std::size_t n);
	/// @brief Renders each pool's block.
	void block(std::size_t n);

private:
	FloatBenchFlush flush_;
};

/// @brief The WFM tone chain's one-part pool on SvfAmp, forced to @p look, for LookAheadMonoCase<Wfm>: set up afresh
/// (WfmPoolCase's BASE sound and operator values, the tone blocks at a cutoff of 0.2 and Q 0.8), and one block of it.
void wfm_tone_setup(std::size_t n, instruments::modern::audio::pool::LookAhead look);
void wfm_tone_render(std::size_t n, instruments::modern::audio::pool::LookAhead look);
/// @brief Frees the WFM tone pools, if any: release_look_ahead_pools' part for the WFM case's pools.
void release_wfm_tone_pools();

/// @brief The resonator voice (ResonatorRow's chain) through audio::pool::VoicePool, a part per voice of @p kKind: a
/// burst-struck FIR string, a mallet-struck modal voice (16 modes, marimba), a bowed string (the Bow) or a
/// mallet-struck body (the four-line FDN), its line in
/// on-chip SRAM as the pool's RENDER placement gives it, the shaper at NONE and the SVF and amp.
using FloatResonatorPool =
    instruments::modern::audio::pool::OwnedPool<instruments::modern::audio::pool::ResonatorToneChain, 4, kMaxBlock>;
/// @details **Timed state:** kParts parts held into sustain, each rendering its exciter (String's a 2,000-sample burst,
/// Modal's a mallet, Bowed's bow, whose ~9,800-sample attack is still rising when timing starts after the 8,192-sample
/// warm-up: it is a per-block value, so the cost doesn't depend on it) and its resonator; with @p kGlide every part's
/// pitch moves each block (vibrato), so the string glides as any pitch movement makes it. Cycles are per voice-sample:
/// the engine's per-bank costs are these times the bank's parts.
template <std::size_t kParts, bool kGlide,
          instruments::modern::audio::pool::ResonatorKind kKind =
              instruments::modern::audio::pool::ResonatorKind::String>
class FloatResonatorPoolCase {
public:
	static constexpr std::size_t kLanes = kParts; ///< The parts per block.
	/// @brief Sets the resonator pool up afresh, its lines in on-chip SRAM, and renders its parts into sustain.
	void setup(std::size_t n);
	/// @brief Renders one block.
	void block(std::size_t n);

private:
	FloatBenchFlush flush_;
};

/// @brief The warp voice through audio::pool::VoicePool with kParts notes starting mid-block every block.
/// @details **Timed state:** the PLAIN sound of FloatWarpPoolCase; each block chokes the last block's kParts notes
/// (they fade over the block in their bank) and notes on kParts more at sample 37 (n − 1 for a shorter block), which
/// run ahead alone from there: against fp_pool_warp_kParts, the cost of starting notes mid-block. The timed block
/// includes the chokes and note-ons, the fading notes' render and the run-ahead (`render`, which keeps no block of a
/// part running ahead). Cycles are per voice-sample of the kParts parts. The fading notes take the pool's fade slots
/// beside the new ones, and the steady state needs each fade (one block) to end in its block.
/// @tparam kParts 1 or 2.
template <std::size_t kParts>
class FloatWarpEntryCase {
public:
	static constexpr std::size_t kLanes = kParts; ///< The notes started per block.
	/// @brief Sets the shared warp pool up afresh and brings it to its steady state of starts and fades.
	/// @param n Block size, in samples.
	void setup(std::size_t n);
	/// @brief Chokes the last notes, starts the next ones and renders one block.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	FloatBenchFlush flush_;
	std::array<uint32_t, kParts> voices_{}; ///< The notes started last block.
	uint32_t order_ = 0;                    ///< The last note's order.
};

/// @brief The warp voice through audio::pool::VoicePool with kParts parts held and its Shared edited every 8th block.
/// @details **Timed state:** FloatWarpPoolCase's PLAIN sound and parts; every 8th block the sound alternates between
/// PLAIN and PLAIN_NO_FOLD (the same rate), set as an edit, so that block crosses every part over: each bank renders a
/// copy under the old Shared, then itself under the new. Against the mean of fp_pool_warp_kParts and
/// fp_pool_warp_no_fold_kParts, eight times the difference is one crossfade's cost. Cycles are per voice-sample.
/// @tparam kParts 1 or 4.
template <std::size_t kParts>
class FloatWarpCrossfadeCase {
public:
	static constexpr std::size_t kLanes = kParts; ///< The parts per block.
	/// @brief Sets the shared warp pool up afresh and renders its parts into sustain.
	/// @param n Block size, in samples.
	void setup(std::size_t n);
	/// @brief Renders one block, after editing the sound every 8th.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	FloatBenchFlush flush_;
	uint32_t blocks_ = 0; ///< Blocks rendered since setup.
	bool folded_ = true;  ///< The sound has osc 1's fold.
};

/// @brief What a float instrument case's layer carries in its mod matrix.
enum class InstrumentLoad : uint8_t {
	PLAIN,       ///< A new layer's two cables.
	MATRIX,      ///< 16 cables.
	ENVELOPES,   ///< Its two and four envelope cables.
	SVF_SLOT,    ///< PLAIN, through a post-sum SVF slot (low-pass at 1.2 kHz).
	SVF_FUSED,   ///< PLAIN, the same SVF run by hand on its output inside the timed block: no chain, no boundary.
	STRING_SLOT, ///< PLAIN, through a post-sum string slot at its defaults.
	MODAL_SLOT,  ///< PLAIN, through a post-sum modal slot at its defaults.
};

/// @brief The modern instrument (ModernInstrument, its warp row playing) with kParts notes of the float_pool_warp
/// list's PLAIN sound, one block at a time.
/// @details **Timed state:** the instrument activated at the block size, its params set as the pool cases' controls set
/// theirs (slot depths 0.6 and 0.3, levels 0.6 and 0.4), kParts notes (keys 60 …) rendered into sustain; while timed it
/// processes one block with no events: its pool, its controls, its mixdown, and with kViaClap the CLAP boundary
/// (Hosted → clap_plugin_t → the adapter) around them. Cycles are per voice-sample, as the pool cases'.
/// With InstrumentLoad::MATRIX the layer carries 16 cables (velocity and ENV 1 onto the gain, the four LFOs, the
/// note's sources, macros, a depth cable on another's depth, an LFO on level so the mix gains glide every block) and
/// its depth and macro params set: against the plain case, the mod matrix's cost. With ENVELOPES it carries its two
/// and ENV 2 to 4, per note, on the cutoff, a slot's depth and the pan, and velocity onto ENV 1's attack: the block
/// envelopes' cost. SVF_SLOT runs the layer through a post-sum SVF slot (the layer buffer, the slot program and one
/// CLAP effect call a block); SVF_FUSED runs the same SVF by hand on the output, so their difference is the chain's and
/// the boundary's cost; STRING_SLOT and MODAL_SLOT a resonator slot's.
/// @tparam kParts 1 or 4.
/// @tparam kViaClap Through CLAP's ABI, as the host calls an instrument; else the C++ instrument directly.
/// @tparam kLoad What the layer's matrix carries.
template <std::size_t kParts, bool kViaClap, InstrumentLoad kLoad = InstrumentLoad::PLAIN>
class FloatInstrumentCase {
public:
	static constexpr std::size_t kLanes = kParts; ///< The voices per block.
	/// @brief Activates the instrument afresh and renders its notes into sustain.
	/// @param n Block size, in samples.
	void setup(std::size_t n);
	/// @brief Processes one block.
	/// @param n Block size, in samples; the size passed to setup().
	void block(std::size_t n);

private:
	FloatBenchFlush flush_;
};

/// @brief The cases' components, built on first use.

/// @brief Which case list a run prints.
enum class CaseList : uint8_t {
	KERNELS, ///< One case per component: the calibration loop, then each kernel in its Mono, Stereo or Control.
	LANES,   ///< The calibration loop, then each `Linked` case beside the mono case of its kernel.
	CHAIN,   ///< The calibration loop, then stages run as separate passes beside the same stages as one `Chain`.
	/// The calibration loop, the whole delay block in every tape form, mix and shaper, then the feedback chain's
	/// two cases from the chain list, unchanged code that bounds how much an image's code placement moves the rest.
	DELAY,
	/// The calibration loop, each filter mono and stereo, the filter set on each route, then the feedback chain's two
	/// cases from the chain list, as in the delay list.
	FILTERS,
	/// The calibration loop, the compressor fully wet and blended through `render` and `render_volume_neutral`, then
	/// the feedback chain's two cases from the chain list, as in the delay list.
	COMPRESSOR,
	/// The calibration loop, each mod FX type as its owners render it through `effects::ModFx`, in stereo and in mono
	/// (the phaser once), then the feedback chain's two cases from the chain list, as in the delay list.
	MOD_FX,
	/// The calibration loop, the granular effect as its owners render it through `effects::Granular`, with sparse and
	/// dense grains at no and full pitch randomness, then the feedback chain's two cases from the chain list, as in the
	/// delay list.
	GRANULAR,
	/// The calibration loop, the stutter as its owners render it, recording and playing over a native and a resampled
	/// tape, then the feedback chain's two cases from the chain list, as in the delay list.
	STUTTER,
	/// The calibration loop, each reverb model as the engine renders it, then the feedback chain's two cases from
	/// the chain list, as in the delay list.
	REVERB,
	/// The calibration loop, a DX7 voice's block through the voice adapter in each engine, then the feedback chain's
	/// two cases from the chain list, as in the delay list.
	DX7,
	/// The calibration loop, the 4-op FM engine's block (`engines::FMEngine::render`) over each mix of its kernel
	/// paths: plain carriers, modulators beside each other and chained, feedback on the carriers and on every operator,
	/// and four unison parts in stereo, then the feedback chain's two cases from the chain list, as in the delay list.
	FM,
	/// The calibration loop, each home's effect chain runtime beside its sequence written out over the same
	/// components, then the feedback chain's two cases from the chain list, as in the delay list.
	FX_CHAINS,
	/// The calibration loop, then the int32 real FFT forward at every size the firmware transforms, 16 to 8192 points.
	FFT_FORWARD,
	/// The calibration loop, then the int32 real FFT inverse at every size the firmware transforms, 8 to 8192 points.
	FFT_INVERSE,
	/// The calibration loop, the q31 matrix on the mod-matrix workload (a held note, every source changed,
	/// note-ons), then the feedback chain's two cases from the chain list.
	MOD_MATRIX,
	/// The calibration loop, the virtual-analog shapes as a voice renders them (crude and band-limited, free-running
	/// and hard-synced), then the feedback chain's two cases from the chain list, as in the delay list.
	VA_SHAPES,
	/// The calibration loop, the sample reader's resampled read in each interpolation and width, the live pitch
	/// shifter up and down, in stereo and on a percussive input, then the feedback chain's two cases from the chain
	/// list, as in the delay list.
	PITCH_SHIFT,
	/// The calibration loop, each float kernel in Mono, Poly at 2 and 4 lanes, Linked at 2 and the SVF bank, then the
	/// feedback chain's two cases from the chain list, as in the delay list.
	FLOAT_FILTERS,
	/// The calibration loop, the float oscillators (BLEP and table saws) in Mono and Poly at 2 and 4 lanes, the
	/// envelope in Mono and Poly at 4 (also held in sustain), a whole voice (oscillator, SVF, envelope amplifier) in
	/// Mono, Poly at 2 and 4 lanes and Linked at 2, then the feedback chain's two cases from the chain list, as in the
	/// delay list.
	FLOAT_VOICE,
	/// The calibration loop, the float table saw for reference, one warped oscillator over four voices with no slots at
	/// 1x and 2x, each of seven modes and two slots at 2x with its decimator, the phase-mod case on one voice, the
	/// engine's decimator and the 47-tap FIR alone over four voices and one, then the feedback chain's two cases from
	/// the chain list, as in the delay list.
	FLOAT_WARP,
	/// The calibration loop, the float table saw for reference, the wavetable read the layout probe chose (T0 of the
	/// float warp wavetable design) at 1×: the flat read at 64 and 256 frames, the rotated read at 0°, 20°, 45° and
	/// 90°, each over four voices and one, then the feedback chain's two cases from the chain list, as in the delay
	/// list.
	FLOAT_WAVETABLE,
	/// The calibration loop, the float voice slice's held voice in Mono and Poly4 for reference, the BLEP voice through
	/// the voice pool held at 1, 2, 3, 4, 5 and 8 parts and with its shapes churning, then the feedback chain's two
	/// cases from the chain list, as in the delay list.
	FLOAT_POOL,
	/// The calibration loop, the warp voice through the voice pool held at 1, 2 and 4 parts and at 1x under CPU
	/// pressure, then the feedback chain's two cases from the chain list, as in the delay list. Its own list, so the
	/// BLEP pool is not linked beside the warp pool.
	FLOAT_POOL_WARP,
	/// The calibration loop, the float instrument with 1 and 4 notes through CLAP's ABI and with 4 directly, the bare
	/// warp pool with 1 and 4 parts beside them (the shell's and the boundary's costs are differences within one
	/// image), then the feedback chain's two cases from the chain list, as in the delay list.
	FLOAT_INSTRUMENT,
	/// The calibration loop, the modal bank at 16, 32 and 64 modes in Mono, at 64 in Poly at 4 lanes (lanes as voices)
	/// and as a Bank of four 16-mode lanes (lanes as modes), its per-block voicing and configure, the string in both
	/// modes and both line layouts in Mono and Poly at 4, the reduced-rate string, and the reciprocal two ways, then
	/// the feedback chain's two cases from the chain list, as in the delay list.
	PHYSICAL,
	/// The calibration loop, the Macro engine's primitives: the event oscillator in six modes, the FM pair, the
	/// quadrature sine, the harmonic bank in both placements, the grainlet and Z oscillators, the shaper and folder,
	/// the terrain, the vactrol and low-pass gate, the low/high SVF, and rsqrt two ways, in Mono and Poly at 4, then
	/// the feedback chain's two cases from the chain list, as in the delay list.
	MACRO,
	/// The calibration loop, the warp voice's PLAIN sound through the pool at 1, 2 and 4 parts on today's chain
	/// (fp_pool_warp_N) and on the tone chain per tone: None and SvfAmp, the LPG followed and struck, each shaper kind
	/// on SvfAmp; then the feedback chain's two cases from the chain list.
	FLOAT_POOL_STAGES,
	/// The calibration loop, the layered drum's kernels: the input comb, the saturating loop and the bore in Mono and
	/// Poly at 4, the through-zero FM carrier (sine, saw) in Mono and Poly at 4, the random slope, the Chamberlin
	/// filter, the part stage (fold, BIT, drive) and the envelope's offset gates in Poly at 4.
	LAYERED_DRUM,
	/// The calibration loop, the analog drum kernels in Mono (Strike, the Chamberlin SVF in its two placements, the six
	/// squares, the leaky integrator, the expo decay), then the four drums assembled from them, the FM drum also
	/// overdriven and with noise.
	ANALOG_DRUM,
	/// The calibration loop, the Wavetable FM stage's probe recipes (additive, a DX-style stack, a two-operator loop,
	/// all six in a loop, position feedback, position modulation) at 1 and 4 parts, the voice through the pool for the
	/// cost tables' recipes (WfmPoolRecipe) at 1, 2 and 4 parts, then the feedback chain's two cases from the chain
	/// list, as in the delay list.
	WFM,
	/// The calibration loop, then the resonator voice through the pool, String and Modal, at 1, 2 and 4 parts, held
	/// and gliding: the resonator engine's cost tables.
	RESONATOR,
	/// The calibration loop, then the shaper's layout breakover: the tone voice on SvfAmp per shaper kind at 1, 2, 3,
	/// 4, 5 and 8 parts, its shaper as voice lanes and as sample lanes, warm and cold (each block after a cache
	/// sweep); the sweep alone; and three kernels in Mono, as sample lanes and in Poly at 4. Too long for one capture:
	/// run it in batches (DELUGE_DSP_BENCH_ONLY, tools/sample_lanes_breakover.py).
	SAMPLE_LANES,
	/// The calibration loop, then look-ahead's breakover: each SvfAmp voice (LookAheadVoice) alone in a Mono bank,
	/// exact and looking ahead, warm then cold (the sweep alone first among the cold); then 2, 3 and 4 BLEP and warp
	/// parts each in its own look-ahead Mono bank. Run in batches (tools/sample_lanes_breakover.py look-ahead).
	LOOK_AHEAD,
	/// The calibration loop, then the firmware's own memcpy, memset and memmove and the C library's strcmp per call at
	/// 16 to 4,096 bytes (strcmp at 8, 64 and 256), aligned, misaligned, and at 4 KB with the destination resident
	/// (bench/memory_cases.h). Too long for one capture: run it in batches (DELUGE_DSP_BENCH_ONLY=memcpy_lib, …).
	MEMORY,
	/// The calibration loop, then a MIDI settings mappings file (64 bindings) and a device file decoded on the tree
	/// backend and on the streaming backend, n decodes a block (bench/serialization_cases.h).
	SERIALIZATION,
};

/// @brief The case list a bench image runs: DELUGE_DSP_BENCH_CASES, as src/deluge/CMakeLists.txt defines it.
#if defined(DELUGE_DSP_BENCH_LANES)
inline constexpr CaseList kBenchCaseList = CaseList::LANES;
#elif defined(DELUGE_DSP_BENCH_CHAIN)
inline constexpr CaseList kBenchCaseList = CaseList::CHAIN;
#elif defined(DELUGE_DSP_BENCH_DELAY)
inline constexpr CaseList kBenchCaseList = CaseList::DELAY;
#elif defined(DELUGE_DSP_BENCH_FILTERS)
inline constexpr CaseList kBenchCaseList = CaseList::FILTERS;
#elif defined(DELUGE_DSP_BENCH_COMPRESSOR)
inline constexpr CaseList kBenchCaseList = CaseList::COMPRESSOR;
#elif defined(DELUGE_DSP_BENCH_MOD_FX)
inline constexpr CaseList kBenchCaseList = CaseList::MOD_FX;
#elif defined(DELUGE_DSP_BENCH_GRANULAR)
inline constexpr CaseList kBenchCaseList = CaseList::GRANULAR;
#elif defined(DELUGE_DSP_BENCH_STUTTER)
inline constexpr CaseList kBenchCaseList = CaseList::STUTTER;
#elif defined(DELUGE_DSP_BENCH_REVERB)
inline constexpr CaseList kBenchCaseList = CaseList::REVERB;
#elif defined(DELUGE_DSP_BENCH_DX7)
inline constexpr CaseList kBenchCaseList = CaseList::DX7;
#elif defined(DELUGE_DSP_BENCH_FM)
inline constexpr CaseList kBenchCaseList = CaseList::FM;
#elif defined(DELUGE_DSP_BENCH_FX_CHAINS)
inline constexpr CaseList kBenchCaseList = CaseList::FX_CHAINS;
#elif defined(DELUGE_DSP_BENCH_FFT_FORWARD)
inline constexpr CaseList kBenchCaseList = CaseList::FFT_FORWARD;
#elif defined(DELUGE_DSP_BENCH_FFT_INVERSE)
inline constexpr CaseList kBenchCaseList = CaseList::FFT_INVERSE;
#elif defined(DELUGE_DSP_BENCH_MOD_MATRIX)
inline constexpr CaseList kBenchCaseList = CaseList::MOD_MATRIX;
#elif defined(DELUGE_DSP_BENCH_VA_SHAPES)
inline constexpr CaseList kBenchCaseList = CaseList::VA_SHAPES;
#elif defined(DELUGE_DSP_BENCH_PITCH_SHIFT)
inline constexpr CaseList kBenchCaseList = CaseList::PITCH_SHIFT;
#elif defined(DELUGE_DSP_BENCH_FLOAT_FILTERS)
inline constexpr CaseList kBenchCaseList = CaseList::FLOAT_FILTERS;
#elif defined(DELUGE_DSP_BENCH_FLOAT_VOICE)
inline constexpr CaseList kBenchCaseList = CaseList::FLOAT_VOICE;
#elif defined(DELUGE_DSP_BENCH_FLOAT_WARP)
inline constexpr CaseList kBenchCaseList = CaseList::FLOAT_WARP;
#elif defined(DELUGE_DSP_BENCH_FLOAT_WAVETABLE)
inline constexpr CaseList kBenchCaseList = CaseList::FLOAT_WAVETABLE;
#elif defined(DELUGE_DSP_BENCH_FLOAT_POOL)
inline constexpr CaseList kBenchCaseList = CaseList::FLOAT_POOL;
#elif defined(DELUGE_DSP_BENCH_FLOAT_POOL_WARP)
inline constexpr CaseList kBenchCaseList = CaseList::FLOAT_POOL_WARP;
#elif defined(DELUGE_DSP_BENCH_FLOAT_INSTRUMENT)
inline constexpr CaseList kBenchCaseList = CaseList::FLOAT_INSTRUMENT;
#elif defined(DELUGE_DSP_BENCH_PHYSICAL)
inline constexpr CaseList kBenchCaseList = CaseList::PHYSICAL;
#elif defined(DELUGE_DSP_BENCH_MACRO)
inline constexpr CaseList kBenchCaseList = CaseList::MACRO;
#elif defined(DELUGE_DSP_BENCH_FLOAT_POOL_STAGES)
inline constexpr CaseList kBenchCaseList = CaseList::FLOAT_POOL_STAGES;
#elif defined(DELUGE_DSP_BENCH_LAYERED_DRUM)
inline constexpr CaseList kBenchCaseList = CaseList::LAYERED_DRUM;
#elif defined(DELUGE_DSP_BENCH_ANALOG_DRUM)
inline constexpr CaseList kBenchCaseList = CaseList::ANALOG_DRUM;
#elif defined(DELUGE_DSP_BENCH_WFM)
inline constexpr CaseList kBenchCaseList = CaseList::WFM;
#elif defined(DELUGE_DSP_BENCH_RESONATOR)
inline constexpr CaseList kBenchCaseList = CaseList::RESONATOR;
#elif defined(DELUGE_DSP_BENCH_SAMPLE_LANES)
inline constexpr CaseList kBenchCaseList = CaseList::SAMPLE_LANES;
#elif defined(DELUGE_DSP_BENCH_LOOK_AHEAD)
inline constexpr CaseList kBenchCaseList = CaseList::LOOK_AHEAD;
#elif defined(DELUGE_DSP_BENCH_MEMORY)
inline constexpr CaseList kBenchCaseList = CaseList::MEMORY;
#elif defined(DELUGE_DSP_BENCH_SERIALIZATION)
inline constexpr CaseList kBenchCaseList = CaseList::SERIALIZATION;
#else
inline constexpr CaseList kBenchCaseList = CaseList::KERNELS;
#endif

/// @brief A case list, in the order each block size prints it.
/// @param list Which list.
/// @return The list's cases, each a static its list owns, built on first use. Each list starts with `calibration_loop`,
/// which the host script's sanity check reads. A bench image builds only its own list (kBenchCaseList), and of it only
/// the cases DELUGE_DSP_BENCH_ONLY and DELUGE_DSP_BENCH_SKIP keep, and returns no cases for any other list: the rest's
/// code and data stay out of on-chip SRAM.
[[nodiscard]] std::span<const Case> cases(CaseList list);

} // namespace deluge::bench
