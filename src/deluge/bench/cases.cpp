#include "bench/cases.h"
#include "board_config.h" // PLACE_SDRAM_BSS

#include "dsp/fixed/bandlimited/saw.h"
#include "dsp/fixed/bandlimited/square.h"
#include "dsp/fixed/curves/param_curve.h"
#include "dsp/fixed/noise/noise.h"
#include "dsp/fixed/sync/synced_oscillator.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>

namespace deluge::bench {
namespace {

using dsp::fixed::DuckEnvelope;
using dsp::fixed::OnePole;

/// @brief The seed every input fill starts from.
constexpr uint32_t kSeed = 0x5EED'1234;

/// @brief The q31 samples of padding after each shared q31 block: 256 bytes.
constexpr std::size_t kBlockGap = 64;

/// @brief The shared blocks, in SRAM .bss: every case reads and writes these, as the voice renders into its SRAM
/// buffers.
/// @details One object, so their distances are fixed by its layout rather than by where the linker places separate
/// globals. Each q31 block is followed by kBlockGap samples of padding, so no block sits a multiple of 1 KB from
/// another: the inputs are 768 bytes apart, the output 768 bytes after input_b and 1536 after input_a, and the stereo
/// block 768 bytes after the output, 1536 after input_b and 2304 after input_a. The lanes blocks follow, 128 bytes
/// past the stereo block's end and 256 bytes apart, which leaves every pair of blocks 256, 512 or 768 bytes off a
/// multiple of 1 KB. On the Cortex-A9 a load a multiple of 1 KB from a pending store waits on it (the check compares
/// partial addresses), which costs a mono case about 1 cycle per sample whenever its output sits a multiple of 1 KB
/// from its input.
struct SharedBlocks {
	alignas(16) std::array<dsp::Q<31>, kMaxBlock> input_a;  ///< The first input.
	std::array<int32_t, kBlockGap> after_a;                 ///< Padding, never read or written.
	alignas(16) std::array<dsp::Q<31>, kMaxBlock> input_b;  ///< The second input.
	std::array<int32_t, kBlockGap> after_b;                 ///< Padding, never read or written.
	alignas(16) std::array<dsp::Q<31>, kMaxBlock> output;   ///< The output.
	std::array<int32_t, kBlockGap> after_output;            ///< Padding, never read or written.
	alignas(16) std::array<StereoSample, kMaxBlock> stereo; ///< The stereo block, read and written in place.
	std::array<int32_t, kBlockGap / 2> after_stereo;        ///< Padding, never read or written.
	alignas(16) std::array<dsp::Q<31>, kMaxBlock * kMaxLanes> lanes_input;  ///< The lanes cases' input frames.
	std::array<int32_t, kBlockGap> after_lanes_input;                       ///< Padding, never read or written.
	alignas(16) std::array<dsp::Q<31>, kMaxBlock * kMaxLanes> lanes_output; ///< The lanes cases' output frames.
};

/// @brief Whether the blocks at byte offsets @p a and @p b of SharedBlocks sit a multiple of 1 KB apart.
constexpr bool kilobyte_apart(std::size_t a, std::size_t b) {
	return ((a > b ? a - b : b - a) % 1024) == 0;
}

static_assert(!kilobyte_apart(offsetof(SharedBlocks, input_a), offsetof(SharedBlocks, input_b))
                  && !kilobyte_apart(offsetof(SharedBlocks, input_a), offsetof(SharedBlocks, output))
                  && !kilobyte_apart(offsetof(SharedBlocks, input_b), offsetof(SharedBlocks, output))
                  && !kilobyte_apart(offsetof(SharedBlocks, input_a), offsetof(SharedBlocks, stereo))
                  && !kilobyte_apart(offsetof(SharedBlocks, input_b), offsetof(SharedBlocks, stereo))
                  && !kilobyte_apart(offsetof(SharedBlocks, output), offsetof(SharedBlocks, stereo))
                  && !kilobyte_apart(offsetof(SharedBlocks, input_a), offsetof(SharedBlocks, lanes_input))
                  && !kilobyte_apart(offsetof(SharedBlocks, input_b), offsetof(SharedBlocks, lanes_input))
                  && !kilobyte_apart(offsetof(SharedBlocks, output), offsetof(SharedBlocks, lanes_input))
                  && !kilobyte_apart(offsetof(SharedBlocks, stereo), offsetof(SharedBlocks, lanes_input))
                  && !kilobyte_apart(offsetof(SharedBlocks, input_a), offsetof(SharedBlocks, lanes_output))
                  && !kilobyte_apart(offsetof(SharedBlocks, input_b), offsetof(SharedBlocks, lanes_output))
                  && !kilobyte_apart(offsetof(SharedBlocks, output), offsetof(SharedBlocks, lanes_output))
                  && !kilobyte_apart(offsetof(SharedBlocks, stereo), offsetof(SharedBlocks, lanes_output))
                  && !kilobyte_apart(offsetof(SharedBlocks, lanes_input), offsetof(SharedBlocks, lanes_output)),
              "no shared block sits a multiple of 1 KB from another");

SharedBlocks shared{};

/// @brief The wavetable's stored samples: each cycle, then its seven duplicates of the cycle's first samples.
constexpr std::size_t kWavetableStride = WavetableCase::kCycleSize + dsp::fixed::kWavetableDuplicateSamplesAtCycleEnd;
alignas(16) std::array<int16_t, WavetableCase::kCycles * kWavetableStride> wavetable_samples{};

/// @brief A band's increment limit as the loader sets it: one stored sample per output sample, times 1.25.
constexpr uint32_t kBandLimit = 0xFFFF'FFFFU >> WavetableCase::kCycleMagnitude;

/// @brief The wavetable's one band: every cycle, at the limit the loader gives a 128-sample band.
const dsp::fixed::WaveTableBand wavetable_band{
    .maxPhaseIncrement = kBandLimit + (kBandLimit / 4),
    .fromCycleNumber = 0,
    .toCycleNumber = WavetableCase::kCycles,
    .cycleSizeNoDuplicates = WavetableCase::kCycleSize,
    .cycleSizeMagnitude = WavetableCase::kCycleMagnitude,
    .dataAccessAddress = wavetable_samples.data(),
};

/// @brief Fills @p block from a fresh stream at @p seed.
void fill(std::span<dsp::Q<31>> block, uint32_t seed) {
	dsp::fixed::SeededNoise noise{seed};
	for (dsp::Q<31>& sample : block) {
		// The noise's word is a full-scale sample
		sample = dsp::Q<31>::from_raw(noise.render());
	}
}

/// @brief Fills both q31 inputs from fresh streams, so every setup fills them identically.
void fill_inputs() {
	fill(shared.input_a, kSeed);
	fill(shared.input_b, ~kSeed);
}

/// @brief The lanes blocks' first @p n frames of type F: the q31 storage viewed as frames of interleaved lanes.
template <class F>
[[nodiscard]] FrameSpans<F> frame_spans(std::size_t n) {
	static_assert(sizeof(F) % sizeof(int32_t) == 0 && sizeof(F) <= kMaxLanes * sizeof(int32_t)
	              && std::is_trivially_copyable_v<F>);
	return FrameSpans<F>{
	    .in = dsp::Signal<F>{reinterpret_cast<const F*>(shared.lanes_input.data()), n},
	    .out = dsp::Buffer<F>{reinterpret_cast<F*>(shared.lanes_output.data()), n},
	};
}

/// @return The first @p n samples of each shared q31 block.
[[nodiscard]] BlockSpans spans(std::size_t n) {
	return BlockSpans{
	    .a = std::span<const dsp::Q<31>>{shared.input_a.data(), n},
	    .b = std::span<const dsp::Q<31>>{shared.input_b.data(), n},
	    .out = std::span<dsp::Q<31>>{shared.output.data(), n},
	};
}

} // namespace

std::span<const dsp::Q<31>, kMaxBlock> input_a() {
	return shared.input_a;
}

std::span<const dsp::Q<31>, kMaxBlock> input_b() {
	return shared.input_b;
}

std::span<const dsp::Q<31>, kMaxBlock> output() {
	return shared.output;
}

std::span<const StereoSample, kMaxBlock> stereo() {
	return shared.stereo;
}

std::span<const dsp::Q<31>, kMaxBlock * kMaxLanes> lanes_input() {
	return shared.lanes_input;
}

std::span<const dsp::Q<31>, kMaxBlock * kMaxLanes> lanes_output() {
	return shared.lanes_output;
}

void CalibrationLoop::setup(std::size_t /*n*/) {
}

void CalibrationLoop::block(std::size_t n) {
	uint32_t count = static_cast<uint32_t>(n) * kIterationsPerSample;
	uint32_t product = 1;
	last_iterations_ = count;
	if (count != 0) {
#if defined(__arm__)
		asm volatile("1:\n\t"
		             "mul %1, %1, %2\n\t"
		             "mul %1, %1, %2\n\t"
		             "subs %0, %0, #1\n\t"
		             "bne 1b"
		             : "+r"(count), "+r"(product)
		             : "r"(kProductFactor)
		             : "cc");
#else
		while (count != 0) {
			product *= kProductFactor;
			asm volatile("" : "+r"(product));
			product *= kProductFactor;
			asm volatile("" : "+r"(product));
			--count;
			asm volatile("" : "+r"(count));
		}
#endif
	}
	last_product_ = product;
}

void AmplitudeCase::setup(std::size_t n) {
	spans_ = spans(n);
	fill_inputs();
	vca_ = dsp::Mono<dsp::fixed::Amplitude>{dsp::fixed::Amplitude::of(kRamp)};
}

void AmplitudeCase::block(std::size_t /*n*/) {
	vca_.render_block(spans_.a, spans_.b, spans_.out);
}

void CrudeAmplitudeCase::setup(std::size_t n) {
	spans_ = spans(n);
	fill_inputs();
	vca_ = dsp::fixed::CrudeAmplitude{kRamp};
}

void CrudeAmplitudeCase::block(std::size_t /*n*/) {
	vca_.render_block(spans_.a, spans_.b, spans_.out);
}

dsp::Mono<dsp::fixed::PulseOscillator> PulseCase::make() {
	// The voice picks a pulse's band for 0.6 times the note's increment. A fresh kernel stands at phase 0.
	const auto band_select = static_cast<uint32_t>(uint64_t{kA4Increment} * 3 / 5);
	return dsp::Mono<dsp::fixed::PulseOscillator>{{.table = dsp::fixed::square_bandlimited_table().select(band_select),
	                                               .increment = kIncrement,
	                                               .phase_offset = kPhaseOffset}};
}

void PulseCase::setup(std::size_t n) {
	spans_ = spans(n);
	pulse_ = make();
}

void PulseCase::block(std::size_t /*n*/) {
	pulse_.render_block(spans_.out);
}

dsp::Mono<dsp::fixed::BandLimitedTableOscillator> BandLimitedTableCase::make() {
	// A fresh kernel stands at phase 0
	return dsp::Mono<dsp::fixed::BandLimitedTableOscillator>{
	    {.bands = &dsp::fixed::saw_bandlimited_table(), .increment = kIncrement, .selection_increment = kIncrement}};
}

void BandLimitedTableCase::setup(std::size_t n) {
	spans_ = spans(n);
	oscillator_ = make();
}

void BandLimitedTableCase::block(std::size_t /*n*/) {
	oscillator_.render_block(spans_.out);
}

void CrudeSawCase::setup(std::size_t n) {
	spans_ = spans(n);
	saw_ = dsp::fixed::CrudeSaw{dsp::Phasor{dsp::UQ<32>{}, kIncrement}};
}

void CrudeSawCase::block(std::size_t /*n*/) {
	saw_.render_block(spans_.out);
}

void CrudeSquareCase::setup(std::size_t n) {
	spans_ = spans(n);
	square_ = dsp::fixed::CrudeSquare{dsp::Phasor{dsp::UQ<32>{}, kIncrement}, kPulseWidth};
}

void CrudeSquareCase::block(std::size_t /*n*/) {
	square_.render_block(spans_.out);
}

void CrudeTriangleCase::setup(std::size_t n) {
	spans_ = spans(n);
	triangle_ = dsp::fixed::CrudeTriangle{dsp::Phasor{dsp::UQ<32>{}, kIncrement}};
}

void CrudeTriangleCase::block(std::size_t /*n*/) {
	triangle_.render_block(spans_.out);
}

void SyncedPulseCase::setup(std::size_t n) {
	spans_ = spans(n);
	master_ = dsp::Phasor{dsp::UQ<32>{}, dsp::UQ<32>::from_raw(kMasterIncrement)};
	audible_phase_ = dsp::UQ<32>{};
}

void SyncedPulseCase::block(std::size_t n) {
	// As the voice's synced pulse: the pulse runs at half the audible phase and increment, its band picked for 0.6
	// times the audible increment, and the phase it ends on is stored back doubled.
	const dsp::UQ<32> phase = scale_shr_floor<1>(audible_phase_);
	constexpr auto kIncrement = dsp::UQ<32>::from_raw(kAudibleIncrement >> 1);
	constexpr auto kBandSelect = static_cast<uint32_t>(uint64_t{kAudibleIncrement} * 3 / 5);
	dsp::fixed::SyncedOscillator<dsp::fixed::PulseOscillator> synced{
	    {.table = dsp::fixed::square_bandlimited_table().select(kBandSelect),
		 .increment = kIncrement,
		 .phase_offset = kPhaseOffset},
	    phase,
	    kIncrement,
	    dsp::fixed::Resetter{master_.phase(), master_.increment()},
	    dsp::UQ<32>{}};
	synced.render_block(spans_.out);
	audible_phase_ = scale_shl_wrap<1>(synced.phase());
	// The master advances by the block, as the pulse's resetter does within it.
	master_.seek(dsp::advanced(master_.phase(), master_.increment(), static_cast<uint32_t>(n)));
}

dsp::fixed::WavetableOscillator WavetableCase::make() {
	// The loader rounds the transitions between cycles up to a power of two, and scales the wave index by them.
	constexpr int32_t kTransitions = kCycles - 1;
	constexpr int32_t kTransitionsMagnitude = 2;
	static_assert((1 << kTransitionsMagnitude) >= kTransitions && (1 << (kTransitionsMagnitude - 1)) < kTransitions);
	const dsp::fixed::WaveTableData table{kCycles,
	                                      kTransitionsMagnitude,
	                                      kTransitions << (31 - kTransitionsMagnitude),
	                                      &wavetable_band,
	                                      sizeof(dsp::fixed::WaveTableBand),
	                                      1};
	return dsp::fixed::WavetableOscillator{table, dsp::UQ<32>{}, kIncrement, kWaveIndex, 0};
}

void WavetableCase::setup(std::size_t n) {
	spans_ = spans(n);
	dsp::fixed::SeededNoise noise{kSeed};
	for (std::size_t cycle = 0; cycle < std::size_t{kCycles}; ++cycle) {
		const std::span<int16_t> stored{wavetable_samples.data() + (cycle * kWavetableStride), kWavetableStride};
		for (std::size_t i = 0; i < kCycleSize; ++i) {
			stored[i] = static_cast<int16_t>(noise.render() >> 16);
		}
		std::ranges::copy(stored.first(kWavetableStride - kCycleSize), stored.begin() + kCycleSize);
	}
	oscillator_ = make();
}

void WavetableCase::block(std::size_t /*n*/) {
	oscillator_.render_block(spans_.out);
}

void MonoGainCase::setup(std::size_t n) {
	spans_ = spans(n);
	fill_inputs();
	mono_.configure({.gain = kGain});
}

void MonoGainCase::block(std::size_t /*n*/) {
	mono_.render_block(spans_.a, spans_.out);
}

void MonoVecGainCase::setup(std::size_t n) {
	spans_ = spans(n);
	fill_inputs();
	mono_.configure({.gain = kGain});
}

void MonoVecGainCase::block(std::size_t /*n*/) {
	mono_.render_block(spans_.a, spans_.out);
}

void StereoGainCase::setup(std::size_t n) {
	out_ = dsp::Buffer<StereoSample>{shared.stereo.data(), n};
	in_ = out_;
	dsp::fixed::SeededNoise noise{kSeed};
	for (StereoSample& frame : shared.stereo) {
		frame.l = dsp::Q<31>::from_raw(noise.render()); // the noise's raw words
		frame.r = dsp::Q<31>::from_raw(noise.render());
	}
	stereo_.configure({.gain = kGain});
}

void StereoGainCase::block(std::size_t /*n*/) {
	stereo_.render_block(in_, out_);
}

void DuckEnvelopeCase::setup(std::size_t /*n*/) {
	level_ = shared.output.data();
	duck_.configure(kSettings);
	duck_.reset();
	duck_.on<&DuckEnvelope::hit_at>(kHitStrength, kHitSamplesAgo);
}

void DuckEnvelopeCase::block(std::size_t n) {
	duck_.configure(kSettings);
	*level_ = duck_.advance(n);
}

void ShiftTrackerCase::setup(std::size_t n) {
	spans_ = spans(n);
	fill_inputs();
	mono_.configure({.mode = Tracker::Mode::REMOVE});
	mono_.reset();
}

void ShiftTrackerCase::block(std::size_t /*n*/) {
	mono_.render_block(spans_.a, spans_.out);
}

template <OnePole::Mode M>
void OnePoleCase<M>::setup(std::size_t n) {
	spans_ = spans(n);
	fill_inputs();
	mono_.configure({.moveability = kMoveability, .mode = M});
	mono_.reset();
}

template <OnePole::Mode M>
void OnePoleCase<M>::block(std::size_t /*n*/) {
	mono_.render_block(spans_.a, spans_.out);
}

template class OnePoleCase<OnePole::Mode::LOW_PASS>;
template class OnePoleCase<OnePole::Mode::ALL_PASS>;

void AntialiasedTanhCase::setup(std::size_t n) {
	spans_ = spans(n);
	fill_inputs();
	mono_.configure({.drive = kDrive});
	mono_.reset();
}

void AntialiasedTanhCase::block(std::size_t /*n*/) {
	mono_.render_block(spans_.a, spans_.out);
}

void Tanh3Case::setup(std::size_t n) {
	spans_ = spans(n);
	fill_inputs();
}

void Tanh3Case::block(std::size_t /*n*/) {
	mono_.render_block(spans_.a, spans_.out);
}

void DryWetBlendCase::setup(std::size_t n) {
	spans_ = spans(n);
	fill_inputs();
	mono_.configure({.level = kLevel});
}

void DryWetBlendCase::block(std::size_t /*n*/) {
	mono_.render_block(spans_.a, spans_.b, spans_.out);
}

void ReleaseRateCase::setup(std::size_t n) {
	spans_ = spans(n);
	fill_inputs();
}

void ReleaseRateCase::block(std::size_t n) {
	for (std::size_t i = 0; i < n; ++i) {
		spans_.out[i] = dsp::fixed::release_rate(dsp::fixed::preset_combination(spans_.a[i]));
	}
}

void SupersawCase::setup(std::size_t n) {
	spans_ = spans(n);
	centre_phase_ = 0;
	side_phases_ = dsp::fixed::Supersaw::side_phases_from(centre_phase_);
}

void SampleInterpolateCase::setup(std::size_t n) {
	spans_ = spans(n);
	fill_inputs();
	interpolator_ = dsp::fixed::Interpolator{};
	position_ = 0;
}

void SampleInterpolateCase::block(std::size_t n) {
	for (std::size_t i = 0; i < n; ++i) {
		position_ += kRate;
		// Raw: each word's top half is the reader's 16-bit sample
		interpolator_.push_l(static_cast<int16_t>(spans_.a[i].raw() >> 16));
		interpolator_.push_r(static_cast<int16_t>(spans_.b[i].raw() >> 16));
		spans_.out[i] = interpolator_.interpolate(2, kVariant, position_ & 0xFF'FFFFU).l;
	}
}

void SupersawCase::block(std::size_t /*n*/) {
	dsp::fixed::Supersaw::render(spans_.out, kIncrement, kSpread, dsp::fixed::Supersaw::kNumSaws, centre_phase_,
	                             side_phases_, true);
}

template <std::size_t N>
void LanesOnePoleCase<N>::setup(std::size_t n) {
	spans_ = frame_spans<dsp::Frame<dsp::Q<31>, N>>(n);
	fill(shared.lanes_input, kSeed);
	lanes_.configure({.moveability = kMoveability, .mode = OnePole::Mode::LOW_PASS});
	lanes_.reset();
}

template <std::size_t N>
void LanesOnePoleCase<N>::block(std::size_t /*n*/) {
	lanes_.render_block(spans_.in, spans_.out);
}

template class LanesOnePoleCase<2>;
template class LanesOnePoleCase<4>;

template <std::size_t N>
void LanesShiftTrackerCase<N>::setup(std::size_t n) {
	spans_ = frame_spans<dsp::Frame<dsp::Q<31>, N>>(n);
	fill(shared.lanes_input, kSeed);
	lanes_.configure({.mode = ShiftTrackerCase::Tracker::Mode::REMOVE});
	lanes_.reset();
}

template <std::size_t N>
void LanesShiftTrackerCase<N>::block(std::size_t /*n*/) {
	lanes_.render_block(spans_.in, spans_.out);
}

template class LanesShiftTrackerCase<4>;
template class LanesShiftTrackerCase<8>;

void StereoAntialiasedTanhCase::setup(std::size_t n) {
	spans_ = frame_spans<StereoSample>(n);
	fill(shared.lanes_input, kSeed);
	stereo_.configure({.drive = kDrive});
	stereo_.reset();
}

void StereoAntialiasedTanhCase::block(std::size_t /*n*/) {
	stereo_.render_block(spans_.in, spans_.out);
}

void fill_delay_input() {
	fill(shared.lanes_input, kSeed);
	for (dsp::Q<31>& sample : shared.lanes_input) {
		sample = scale_shr_floor<1>(sample);
	}
}

void fill_filter_input() {
	fill(shared.lanes_input, kSeed);
	for (dsp::Q<31>& sample : shared.lanes_input) {
		sample = scale_shr_floor<4>(sample);
	}
}

void fill_compressor_input() {
	fill(shared.lanes_input, kSeed);
	for (dsp::Q<31>& sample : shared.lanes_input) {
		sample = scale_shr_floor<3>(sample);
	}
}

std::span<dsp::Q<31>> in_place_filter_block(std::size_t samples) {
	fill_filter_input();
	const std::span<dsp::Q<31>> work{shared.lanes_output.data(), samples};
	std::ranges::copy(std::span{shared.lanes_input}.first(samples), work.begin());
	return work;
}

FrameSpans<StereoSample> stereo_frame_spans(std::size_t n) {
	return frame_spans<StereoSample>(n);
}

void Chain3PassesCase::setup(std::size_t n) {
	spans_ = spans(n);
	written_ = spans_.out;
	fill_inputs();
	low_pass_.configure({.moveability = OnePoleLowPassCase::kMoveability});
	low_pass_.reset();
	high_pass_.configure({});
	high_pass_.reset();
}

void Chain3PassesCase::block(std::size_t /*n*/) {
	tanh_.render_block(spans_.a, spans_.out);
	low_pass_.render_block(written_, spans_.out);
	high_pass_.render_block(written_, spans_.out);
}

void Chain3FusedCase::setup(std::size_t n) {
	spans_ = spans(n);
	fill_inputs();
	chain_.configure(Chain3::Settings{Tanh3Case::Kernel::Settings{},
	                                  Chain3LowPass::Settings{.moveability = OnePoleLowPassCase::kMoveability},
	                                  DelayHighPass::Settings{}});
	chain_.reset();
}

void Chain3FusedCase::block(std::size_t /*n*/) {
	chain_.render_block(spans_.a, spans_.out);
}

namespace {

/// @brief The DELUGE_DSP_BENCH_ONLY filter: a case is built only if its name contains it (empty keeps every case).
#if defined(DELUGE_DSP_BENCH_ONLY)
constexpr std::string_view kBenchOnly = DELUGE_DSP_BENCH_ONLY;
#else
constexpr std::string_view kBenchOnly;
#endif
/// @brief The DELUGE_DSP_BENCH_SKIP filter: a comma-separated list; a case whose name contains any entry is not built
/// (empty skips none).
#if defined(DELUGE_DSP_BENCH_SKIP)
constexpr std::string_view kBenchSkip = DELUGE_DSP_BENCH_SKIP;
#else
constexpr std::string_view kBenchSkip;
#endif

/// @brief Whether @p name contains any entry of the comma-separated @p entries (empty entries match nothing).
[[nodiscard]] constexpr bool contains_any(std::string_view name, std::string_view entries) {
	while (!entries.empty()) {
		const std::size_t comma = entries.find(',');
		const std::string_view entry = entries.substr(0, comma);
		if (!entry.empty() && name.find(entry) != std::string_view::npos) {
			return true;
		}
		entries = comma == std::string_view::npos ? std::string_view{} : entries.substr(comma + 1);
	}
	return false;
}
static_assert(!contains_any("fp_wt_rot_quads_lanes_a45_f64_poly4", ""));
static_assert(contains_any("fp_wt_flat_fm_staged_f64_poly4", "wt_flat"));
static_assert(contains_any("fp_wt_rot_quads_lanes_a45_f64_poly4", "wt_flat,f64"));
static_assert(!contains_any("fp_table_saw_poly4", "wt_flat,f64"));
static_assert(!contains_any("delay_feedback_chain_analog", "wt_flat,,f256"));

/// @brief Whether the case named @p name is built: the calibration loop always, the rest as the filters say.
[[nodiscard]] constexpr bool case_kept(std::string_view name) {
	if (name == "calibration_loop") {
		return true;
	}
	const bool only = kBenchOnly.empty() || name.find(kBenchOnly) != std::string_view::npos;
	const bool skip = contains_any(name, kBenchSkip);
	return only && !skip;
}

/// @brief A list's cases: up to kCapacity, the ones its filters keep.
template <std::size_t kCapacity>
class CaseArray {
public:
	/// @brief Appends @p c.
	constexpr void add(Case c) {
		assert(size_ < kCapacity);
		cases_[size_++] = c;
	}
	/// @return The cases added.
	[[nodiscard]] std::span<const Case> cases() const { return {cases_.data(), size_}; }

private:
	std::array<Case, kCapacity> cases_{};
	std::size_t size_ = 0;
};

} // namespace

/// @brief Adds the case @p name, a function-local static made from the rest (a prvalue of its type), to @p list,
/// unless the filters leave it out: then the case, and its code, are not in the image.
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage): the name is both the case's identifier and its result-line string.
#define DELUGE_BENCH_CASE(list, name, ...)                                                                             \
	if constexpr (case_kept(#name)) {                                                                                  \
		static auto name = __VA_ARGS__;                                                                                \
		(list).add(make_case(#name, name));                                                                            \
	}

namespace {

/// @brief The kernels list.
std::span<const Case> kernel_list() {
	static const auto kernels = [] {
		CaseArray<23> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, amplitude, AmplitudeCase{});
		DELUGE_BENCH_CASE(list, crude_amplitude, CrudeAmplitudeCase{});
		DELUGE_BENCH_CASE(list, pulse, PulseCase{});
		DELUGE_BENCH_CASE(list, band_limited_table, BandLimitedTableCase{});
		DELUGE_BENCH_CASE(list, crude_saw, CrudeSawCase{});
		DELUGE_BENCH_CASE(list, crude_square, CrudeSquareCase{});
		DELUGE_BENCH_CASE(list, crude_triangle, CrudeTriangleCase{});
		DELUGE_BENCH_CASE(list, synced_pulse, SyncedPulseCase{});
		DELUGE_BENCH_CASE(list, wavetable, WavetableCase{});
		DELUGE_BENCH_CASE(list, mono_gain, MonoGainCase{});
		DELUGE_BENCH_CASE(list, mono_vec_gain, MonoVecGainCase{});
		DELUGE_BENCH_CASE(list, stereo_gain, StereoGainCase{});
		DELUGE_BENCH_CASE(list, duck_envelope, DuckEnvelopeCase{});
		DELUGE_BENCH_CASE(list, shift_tracker, ShiftTrackerCase{});
		DELUGE_BENCH_CASE(list, one_pole_lp, OnePoleLowPassCase{});
		DELUGE_BENCH_CASE(list, one_pole_ap, OnePoleAllPassCase{});
		DELUGE_BENCH_CASE(list, antialiased_tanh, AntialiasedTanhCase{});
		DELUGE_BENCH_CASE(list, tanh3, Tanh3Case{});
		DELUGE_BENCH_CASE(list, dry_wet_blend, DryWetBlendCase{});
		DELUGE_BENCH_CASE(list, release_rate, ReleaseRateCase{});
		DELUGE_BENCH_CASE(list, supersaw, SupersawCase{});
		DELUGE_BENCH_CASE(list, sample_interpolate, SampleInterpolateCase{});
		return list;
	}();
	return kernels.cases();
}

/// @brief The lanes list.
std::span<const Case> lanes_list() {
	static const auto lanes = [] {
		CaseArray<11> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, one_pole_lp, OnePoleLowPassCase{});
		DELUGE_BENCH_CASE(list, one_pole_x2, OnePoleX2Case{});
		DELUGE_BENCH_CASE(list, one_pole_x4, OnePoleX4Case{});
		DELUGE_BENCH_CASE(list, shift_tracker, ShiftTrackerCase{});
		DELUGE_BENCH_CASE(list, shift_tracker_x4, ShiftTrackerX4Case{});
		DELUGE_BENCH_CASE(list, shift_tracker_x8, ShiftTrackerX8Case{});
		DELUGE_BENCH_CASE(list, antialiased_tanh, AntialiasedTanhCase{});
		DELUGE_BENCH_CASE(list, stereo_antialiased_tanh, StereoAntialiasedTanhCase{});
		DELUGE_BENCH_CASE(list, mono_gain, MonoGainCase{});
		DELUGE_BENCH_CASE(list, stereo_gain, StereoGainCase{});
		return list;
	}();
	return lanes.cases();
}

/// @brief The chain list.
std::span<const Case> chain_list() {
	static const auto chain = [] {
		CaseArray<12> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, delay_feedback_legacy_analog, DelayFeedbackLegacyAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_passes_analog, DelayFeedbackPassesAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_passes_digital, DelayFeedbackPassesDigitalCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital_out_of_place, DelayFeedbackChainDigitalOutOfPlaceCase{});
		DELUGE_BENCH_CASE(list, tanh3, Tanh3Case{});
		DELUGE_BENCH_CASE(list, one_pole_lp, OnePoleLowPassCase{});
		DELUGE_BENCH_CASE(list, shift_tracker, ShiftTrackerCase{});
		DELUGE_BENCH_CASE(list, chain3_passes, Chain3PassesCase{});
		DELUGE_BENCH_CASE(list, chain3_fused, Chain3FusedCase{});
		return list;
	}();
	return chain.cases();
}

/// @brief The delay list.
std::span<const Case> delay_list() {
	static const auto delay = [] {
		CaseArray<16> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, delay_whole_native_straight_digital,
		                  DelayWholeCase{delay_whole_mode(DelayTapeForm::NATIVE, false, false)});
		DELUGE_BENCH_CASE(list, delay_whole_native_straight_analog,
		                  DelayWholeCase{delay_whole_mode(DelayTapeForm::NATIVE, false, true)});
		DELUGE_BENCH_CASE(list, delay_whole_native_cross_digital,
		                  DelayWholeCase{delay_whole_mode(DelayTapeForm::NATIVE, true, false)});
		DELUGE_BENCH_CASE(list, delay_whole_native_cross_analog,
		                  DelayWholeCase{delay_whole_mode(DelayTapeForm::NATIVE, true, true)});
		DELUGE_BENCH_CASE(list, delay_whole_res_lo_straight_digital,
		                  DelayWholeCase{delay_whole_mode(DelayTapeForm::RES_LO, false, false)});
		DELUGE_BENCH_CASE(list, delay_whole_res_lo_straight_analog,
		                  DelayWholeCase{delay_whole_mode(DelayTapeForm::RES_LO, false, true)});
		DELUGE_BENCH_CASE(list, delay_whole_res_lo_cross_digital,
		                  DelayWholeCase{delay_whole_mode(DelayTapeForm::RES_LO, true, false)});
		DELUGE_BENCH_CASE(list, delay_whole_res_lo_cross_analog,
		                  DelayWholeCase{delay_whole_mode(DelayTapeForm::RES_LO, true, true)});
		DELUGE_BENCH_CASE(list, delay_whole_res_hi_straight_digital,
		                  DelayWholeCase{delay_whole_mode(DelayTapeForm::RES_HI, false, false)});
		DELUGE_BENCH_CASE(list, delay_whole_res_hi_straight_analog,
		                  DelayWholeCase{delay_whole_mode(DelayTapeForm::RES_HI, false, true)});
		DELUGE_BENCH_CASE(list, delay_whole_res_hi_cross_digital,
		                  DelayWholeCase{delay_whole_mode(DelayTapeForm::RES_HI, true, false)});
		DELUGE_BENCH_CASE(list, delay_whole_res_hi_cross_analog,
		                  DelayWholeCase{delay_whole_mode(DelayTapeForm::RES_HI, true, true)});
		DELUGE_BENCH_CASE(list, delay_whole_growing, DelayWholeCase{kDelayWholeGrowing});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return delay.cases();
}

/// @brief The filters list.
std::span<const Case> filters_list() {
	static const auto filters = [] {
		CaseArray<35> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, filter_lp12_mono, FilterMonoCase{kFilterLow12});
		DELUGE_BENCH_CASE(list, filter_lp12_stereo, FilterStereoCase{kFilterLow12});
		DELUGE_BENCH_CASE(list, filter_lp24_mono, FilterMonoCase{kFilterLow24});
		DELUGE_BENCH_CASE(list, filter_lp24_stereo, FilterStereoCase{kFilterLow24});
		DELUGE_BENCH_CASE(list, filter_lpdrive_mono, FilterMonoCase{kFilterLowDrive});
		DELUGE_BENCH_CASE(list, filter_lpdrive_stereo, FilterStereoCase{kFilterLowDrive});
		DELUGE_BENCH_CASE(list, filter_lpdrive_os_mono, FilterMonoCase{kFilterLowDriveOs});
		DELUGE_BENCH_CASE(list, filter_lpdrive_os_stereo, FilterStereoCase{kFilterLowDriveOs});
		DELUGE_BENCH_CASE(list, filter_hp_mono, FilterMonoCase{kFilterHigh});
		DELUGE_BENCH_CASE(list, filter_hp_stereo, FilterStereoCase{kFilterHigh});
		DELUGE_BENCH_CASE(list, filter_lp12_resonant_mono, FilterMonoCase{kFilterLow12Resonant});
		DELUGE_BENCH_CASE(list, filter_lp12_resonant_stereo, FilterStereoCase{kFilterLow12Resonant});
		DELUGE_BENCH_CASE(list, filter_lp24_resonant_mono, FilterMonoCase{kFilterLow24Resonant});
		DELUGE_BENCH_CASE(list, filter_lp24_resonant_stereo, FilterStereoCase{kFilterLow24Resonant});
		DELUGE_BENCH_CASE(list, filter_lpdrive_resonant_mono, FilterMonoCase{kFilterLowDriveResonant});
		DELUGE_BENCH_CASE(list, filter_lpdrive_resonant_stereo, FilterStereoCase{kFilterLowDriveResonant});
		DELUGE_BENCH_CASE(list, filter_lp12_unresonant_mono, FilterMonoCase{kFilterLow12Unresonant});
		DELUGE_BENCH_CASE(list, filter_lp12_unresonant_stereo, FilterStereoCase{kFilterLow12Unresonant});
		DELUGE_BENCH_CASE(list, filter_lp24_unresonant_mono, FilterMonoCase{kFilterLow24Unresonant});
		DELUGE_BENCH_CASE(list, filter_lp24_unresonant_stereo, FilterStereoCase{kFilterLow24Unresonant});
		DELUGE_BENCH_CASE(list, filter_lpdrive_unresonant_mono, FilterMonoCase{kFilterLowDriveUnresonant});
		DELUGE_BENCH_CASE(list, filter_lpdrive_unresonant_stereo, FilterStereoCase{kFilterLowDriveUnresonant});
		DELUGE_BENCH_CASE(list, filter_hp_morph_mono, FilterMonoCase{kFilterHighMorph});
		DELUGE_BENCH_CASE(list, filter_hp_morph_stereo, FilterStereoCase{kFilterHighMorph});
		DELUGE_BENCH_CASE(list, filter_svf_band_mono, FilterMonoCase{kFilterSvfBand});
		DELUGE_BENCH_CASE(list, filter_svf_band_stereo, FilterStereoCase{kFilterSvfBand});
		DELUGE_BENCH_CASE(list, filter_svf_notch_mono, FilterMonoCase{kFilterSvfNotch});
		DELUGE_BENCH_CASE(list, filter_svf_notch_stereo, FilterStereoCase{kFilterSvfNotch});
		DELUGE_BENCH_CASE(list, filterset_hl_stereo,
		                  FilterStereoCase{filter_set_case(dsp::fixed::FilterRoute::HIGH_TO_LOW)});
		DELUGE_BENCH_CASE(list, filterset_lh_stereo,
		                  FilterStereoCase{filter_set_case(dsp::fixed::FilterRoute::LOW_TO_HIGH)});
		DELUGE_BENCH_CASE(list, filterset_par_stereo,
		                  FilterStereoCase{filter_set_case(dsp::fixed::FilterRoute::PARALLEL)});
		DELUGE_BENCH_CASE(list, filter_lp24_fading_stereo, FilterStereoCase{kFilterLow24Fading});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return filters.cases();
}

/// @brief The compressor list.
std::span<const Case> compressor_list() {
	static const auto compressor = [] {
		CaseArray<7> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, compressor_wet_render, CompressorCase{kCompressorWetRender});
		DELUGE_BENCH_CASE(list, compressor_wet_neutral, CompressorCase{kCompressorWetNeutral});
		DELUGE_BENCH_CASE(list, compressor_blend_render, CompressorCase{kCompressorBlendRender});
		DELUGE_BENCH_CASE(list, compressor_blend_neutral, CompressorCase{kCompressorBlendNeutral});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return compressor.cases();
}

/// @brief The mod FX list.
std::span<const Case> mod_fx_list() {
	static const auto mod_fx = [] {
		CaseArray<14> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, mod_fx_chorus_stereo, ModFxCase{kModFxChorusStereo});
		DELUGE_BENCH_CASE(list, mod_fx_chorus_mono, ModFxCase{kModFxChorusMono});
		DELUGE_BENCH_CASE(list, mod_fx_chorus_stereo_stereo, ModFxCase{kModFxChorusStereoStereo});
		DELUGE_BENCH_CASE(list, mod_fx_chorus_stereo_mono, ModFxCase{kModFxChorusStereoMono});
		DELUGE_BENCH_CASE(list, mod_fx_dimension_stereo, ModFxCase{kModFxDimensionStereo});
		DELUGE_BENCH_CASE(list, mod_fx_dimension_mono, ModFxCase{kModFxDimensionMono});
		DELUGE_BENCH_CASE(list, mod_fx_flanger_stereo, ModFxCase{kModFxFlangerStereo});
		DELUGE_BENCH_CASE(list, mod_fx_flanger_mono, ModFxCase{kModFxFlangerMono});
		DELUGE_BENCH_CASE(list, mod_fx_warble_stereo, ModFxCase{kModFxWarbleStereo});
		DELUGE_BENCH_CASE(list, mod_fx_warble_mono, ModFxCase{kModFxWarbleMono});
		DELUGE_BENCH_CASE(list, mod_fx_phaser, ModFxCase{kModFxPhaser});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return mod_fx.cases();
}

/// @brief The granular list.
std::span<const Case> granular_list() {
	static const auto granular = [] {
		CaseArray<7> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, granular_sparse_unison, GranularCase{kGranularSparseUnison});
		DELUGE_BENCH_CASE(list, granular_sparse_random, GranularCase{kGranularSparseRandom});
		DELUGE_BENCH_CASE(list, granular_dense_unison, GranularCase{kGranularDenseUnison});
		DELUGE_BENCH_CASE(list, granular_dense_random, GranularCase{kGranularDenseRandom});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return granular.cases();
}

/// @brief The stutter list.
std::span<const Case> stutter_list() {
	static const auto stutter = [] {
		CaseArray<7> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, stutter_record_native, StutterCase{{.play = false, .resampled = false}});
		DELUGE_BENCH_CASE(list, stutter_record_resampled, StutterCase{{.play = false, .resampled = true}});
		DELUGE_BENCH_CASE(list, stutter_play_native, StutterCase{{.play = true, .resampled = false}});
		DELUGE_BENCH_CASE(list, stutter_play_resampled, StutterCase{{.play = true, .resampled = true}});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return stutter.cases();
}

/// @brief The reverb list.
std::span<const Case> reverb_list() {
	static const auto reverb = [] {
		CaseArray<6> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, reverb_freeverb, ReverbCase{ReverbKind::FREEVERB});
		DELUGE_BENCH_CASE(list, reverb_mutable, ReverbCase{ReverbKind::MUTABLE});
		DELUGE_BENCH_CASE(list, reverb_digital, ReverbCase{ReverbKind::DIGITAL});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return reverb.cases();
}

/// @brief The DX7 list.
std::span<const Case> dx7_list() {
	static const auto dx7 = [] {
		CaseArray<7> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, dx7_modern_alg1, Dx7Case{kDx7ModernAlg1});
		DELUGE_BENCH_CASE(list, dx7_modern_alg32, Dx7Case{kDx7ModernAlg32});
		DELUGE_BENCH_CASE(list, dx7_mki_alg1_fb, Dx7Case{kDx7MkIAlg1Fb});
		DELUGE_BENCH_CASE(list, dx7_mki_alg4_fb3, Dx7Case{kDx7MkIAlg4Fb3});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return dx7.cases();
}

/// @brief The FM engine list.
std::span<const Case> fm_list() {
	static const auto fm = [] {
		CaseArray<12> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fm_carriers, FmCase{kFmCarriers});
		DELUGE_BENCH_CASE(list, fm_carriers_ramp, FmCase{kFmCarriersRamp});
		DELUGE_BENCH_CASE(list, fm_mod1, FmCase{kFmMod1});
		DELUGE_BENCH_CASE(list, fm_mod2_ramp, FmCase{kFmMod2Ramp});
		DELUGE_BENCH_CASE(list, fm_mod_chain, FmCase{kFmModChain});
		DELUGE_BENCH_CASE(list, fm_carrier_fb, FmCase{kFmCarrierFb});
		DELUGE_BENCH_CASE(list, fm_all_fb, FmCase{kFmAllFb});
		DELUGE_BENCH_CASE(list, fm_unison4_stereo, FmCase{kFmUnison4Stereo});
		DELUGE_BENCH_CASE(list, fm_unison4_all_fb_stereo, FmCase{kFmUnison4AllFbStereo});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return fm.cases();
}

/// @brief The effect chain list.
std::span<const Case> fx_chains_list() {
	static const auto fx_chains = [] {
		CaseArray<9> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fx_chain_sound, FxChainCase{{.home = FxChainHome::SOUND, .reference = false}});
		DELUGE_BENCH_CASE(list, fx_chain_sound_reference, FxChainCase{{.home = FxChainHome::SOUND, .reference = true}});
		DELUGE_BENCH_CASE(list, fx_chain_clip, FxChainCase{{.home = FxChainHome::CLIP, .reference = false}});
		DELUGE_BENCH_CASE(list, fx_chain_clip_reference, FxChainCase{{.home = FxChainHome::CLIP, .reference = true}});
		DELUGE_BENCH_CASE(list, fx_chain_master, FxChainCase{{.home = FxChainHome::MASTER, .reference = false}});
		DELUGE_BENCH_CASE(list, fx_chain_master_reference,
		                  FxChainCase{{.home = FxChainHome::MASTER, .reference = true}});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return fx_chains.cases();
}

/// @brief The FFT forward list.
std::span<const Case> fft_forward_list() {
	static const auto fft_forward = [] {
		CaseArray<11> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fft_fwd_16, FftCase{{.inverse = false, .magnitude = 4}});
		DELUGE_BENCH_CASE(list, fft_fwd_32, FftCase{{.inverse = false, .magnitude = 5}});
		DELUGE_BENCH_CASE(list, fft_fwd_64, FftCase{{.inverse = false, .magnitude = 6}});
		DELUGE_BENCH_CASE(list, fft_fwd_128, FftCase{{.inverse = false, .magnitude = 7}});
		DELUGE_BENCH_CASE(list, fft_fwd_256, FftCase{{.inverse = false, .magnitude = 8}});
		DELUGE_BENCH_CASE(list, fft_fwd_512, FftCase{{.inverse = false, .magnitude = 9}});
		DELUGE_BENCH_CASE(list, fft_fwd_1024, FftCase{{.inverse = false, .magnitude = 10}});
		DELUGE_BENCH_CASE(list, fft_fwd_2048, FftCase{{.inverse = false, .magnitude = 11}});
		DELUGE_BENCH_CASE(list, fft_fwd_4096, FftCase{{.inverse = false, .magnitude = 12}});
		DELUGE_BENCH_CASE(list, fft_fwd_8192, FftCase{{.inverse = false, .magnitude = 13}});
		return list;
	}();
	return fft_forward.cases();
}

/// @brief The FFT inverse list.
std::span<const Case> fft_inverse_list() {
	static const auto fft_inverse = [] {
		CaseArray<12> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fft_inv_8, FftCase{{.inverse = true, .magnitude = 3}});
		DELUGE_BENCH_CASE(list, fft_inv_16, FftCase{{.inverse = true, .magnitude = 4}});
		DELUGE_BENCH_CASE(list, fft_inv_32, FftCase{{.inverse = true, .magnitude = 5}});
		DELUGE_BENCH_CASE(list, fft_inv_64, FftCase{{.inverse = true, .magnitude = 6}});
		DELUGE_BENCH_CASE(list, fft_inv_128, FftCase{{.inverse = true, .magnitude = 7}});
		DELUGE_BENCH_CASE(list, fft_inv_256, FftCase{{.inverse = true, .magnitude = 8}});
		DELUGE_BENCH_CASE(list, fft_inv_512, FftCase{{.inverse = true, .magnitude = 9}});
		DELUGE_BENCH_CASE(list, fft_inv_1024, FftCase{{.inverse = true, .magnitude = 10}});
		DELUGE_BENCH_CASE(list, fft_inv_2048, FftCase{{.inverse = true, .magnitude = 11}});
		DELUGE_BENCH_CASE(list, fft_inv_4096, FftCase{{.inverse = true, .magnitude = 12}});
		DELUGE_BENCH_CASE(list, fft_inv_8192, FftCase{{.inverse = true, .magnitude = 13}});
		return list;
	}();
	return fft_inverse.cases();
}

/// @brief The mod-matrix list.
std::span<const Case> mod_matrix_list() {
	static const auto mod_matrix = [] {
		CaseArray<26> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, matrix_q31_typical, MatrixCase{ModMatrixKind::TYPICAL});
		DELUGE_BENCH_CASE(list, matrix_q31_all, MatrixCase{ModMatrixKind::ALL});
		DELUGE_BENCH_CASE(list, matrix_q31_initial, MatrixCase{ModMatrixKind::INITIAL});
		DELUGE_BENCH_CASE(list, envelope_attack, EnvelopeCase{EnvelopeKind::ATTACK});
		DELUGE_BENCH_CASE(list, envelope_decay, EnvelopeCase{EnvelopeKind::DECAY});
		DELUGE_BENCH_CASE(list, envelope_sustain, EnvelopeCase{EnvelopeKind::SUSTAIN});
		DELUGE_BENCH_CASE(list, envelope_release, EnvelopeCase{EnvelopeKind::RELEASE});
		DELUGE_BENCH_CASE(list, envelope_hold, EnvelopeCase{EnvelopeKind::HOLD});
		DELUGE_BENCH_CASE(list, envelope_slew, EnvelopeCase{EnvelopeKind::SLEW});
		DELUGE_BENCH_CASE(list, envelope_decay_x64, EnvelopeCase{EnvelopeKind::DECAY, 64});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		DELUGE_BENCH_CASE(list, publish_patched_set, PublishCase{});
		DELUGE_BENCH_CASE(list, lane_write_own, LaneEditCase{LaneEdit::WriteOwn});
		DELUGE_BENCH_CASE(list, lane_write_held, LaneEditCase{LaneEdit::WriteHeld});
		DELUGE_BENCH_CASE(list, lane_shift_recorded, LaneEditCase{LaneEdit::ShiftRecorded});
		DELUGE_BENCH_CASE(list, slot_read, SlotRecordCase{SlotRecord::Read});
		DELUGE_BENCH_CASE(list, slot_write_own, SlotRecordCase{SlotRecord::WriteOwn});
		DELUGE_BENCH_CASE(list, slot_write_held, SlotRecordCase{SlotRecord::WriteHeld});
		DELUGE_BENCH_CASE(list, capture_output, OutputRecordCase{OutputRecord::Capture});
		DELUGE_BENCH_CASE(list, undo_output_identity, OutputRecordCase{OutputRecord::UndoIdentity});
		DELUGE_BENCH_CASE(list, undo_output_parts, OutputRecordCase{OutputRecord::UndoParts});
		DELUGE_BENCH_CASE(list, topology_publish, TopologyPublishCase{});
		DELUGE_BENCH_CASE(list, model_retire, ModelRetireCase{});
		return list;
	}();
	return mod_matrix.cases();
}

/// @brief The virtual-analog shapes list.
std::span<const Case> va_shapes_list() {
	static const auto va_shapes = [] {
		CaseArray<9> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, va_saw_crude, VaShapeCase{kVaSawCrude});
		DELUGE_BENCH_CASE(list, va_saw_crude_sync, VaShapeCase{kVaSawCrudeSync});
		DELUGE_BENCH_CASE(list, va_square_crude_sync, VaShapeCase{kVaSquareCrudeSync});
		DELUGE_BENCH_CASE(list, va_triangle_crude_sync, VaShapeCase{kVaTriangleCrudeSync});
		DELUGE_BENCH_CASE(list, va_saw_sync, VaShapeCase{kVaSawSync});
		DELUGE_BENCH_CASE(list, va_analog_saw_sync, VaShapeCase{kVaAnalogSawSync});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return va_shapes.cases();
}

/// @brief The pitch shift list.
std::span<const Case> pitch_shift_list() {
	static const auto pitch_shift = [] {
		CaseArray<24> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, sample_read_sinc_mono, SampleReadCase{{.stereo = false, .linear = false}});
		DELUGE_BENCH_CASE(list, sample_read_sinc_stereo, SampleReadCase{{.stereo = true, .linear = false}});
		DELUGE_BENCH_CASE(list, sample_read_linear_mono, SampleReadCase{{.stereo = false, .linear = true}});
		DELUGE_BENCH_CASE(list, sample_read_linear_stereo, SampleReadCase{{.stereo = true, .linear = true}});
		DELUGE_BENCH_CASE(list, sample_read_sinc_stereo16, SampleReadCase{{.stereo = true, .byte_depth = 2}});
		DELUGE_BENCH_CASE(list, sample_read_sinc_stereo24, SampleReadCase{{.stereo = true, .byte_depth = 3}});
		DELUGE_BENCH_CASE(list, sample_read_sinc_mono16, SampleReadCase{{.byte_depth = 2}});
		DELUGE_BENCH_CASE(list, sample_read_sinc_reverse16,
		                  SampleReadCase{{.stereo = true, .byte_depth = 2, .reverse = true}});
		DELUGE_BENCH_CASE(list, sample_read_sinc_up4,
		                  SampleReadCase{{.stereo = true, .byte_depth = 2, .rate = 4u << 24}});
		DELUGE_BENCH_CASE(list, sample_read_sinc_condense16,
		                  SampleReadCase{{.stereo = true, .byte_depth = 2, .out_channels = 1}});
		DELUGE_BENCH_CASE(list, sample_read_native_mono16, SampleReadCase{{.byte_depth = 2, .native = true}});
		DELUGE_BENCH_CASE(list, sample_read_native_stereo16,
		                  SampleReadCase{{.stereo = true, .byte_depth = 2, .native = true}});
		DELUGE_BENCH_CASE(list, sample_read_native_stereo24,
		                  SampleReadCase{{.stereo = true, .byte_depth = 3, .native = true}});
		DELUGE_BENCH_CASE(list, sample_read_native_condense16,
		                  SampleReadCase{{.stereo = true, .byte_depth = 2, .out_channels = 1, .native = true}});
		DELUGE_BENCH_CASE(list, sample_read_native_condense24,
		                  SampleReadCase{{.stereo = true, .byte_depth = 3, .out_channels = 1, .native = true}});
		DELUGE_BENCH_CASE(list, stretch_voice_pitched,
		                  StretchVoiceCase{{.pitch_increment = static_cast<uint32_t>(kPitchShiftUp7)}});
		DELUGE_BENCH_CASE(list, stretch_voice_unpitched, StretchVoiceCase{{}});
		DELUGE_BENCH_CASE(list, pitch_shift_up7, PitchShiftCase{{.phase_increment = kPitchShiftUp7}});
		DELUGE_BENCH_CASE(list, pitch_shift_down12, PitchShiftCase{{.phase_increment = kPitchShiftDown12}});
		DELUGE_BENCH_CASE(list, pitch_shift_stereo_up7,
		                  PitchShiftCase{{.phase_increment = kPitchShiftUp7, .stereo = true}});
		DELUGE_BENCH_CASE(list, pitch_shift_perc_up7,
		                  PitchShiftCase{{.phase_increment = kPitchShiftUp7, .percussive = true}});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return pitch_shift.cases();
}

/// @brief The float filters list.
std::span<const Case> float_filters_list() {
	static const auto float_filters = [] {
		CaseArray<14> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fp_one_pole_mono, FloatMonoCase<FloatOnePoleSettings>{});
		DELUGE_BENCH_CASE(list, fp_one_pole_poly2, FloatPolyCase<FloatOnePoleSettings, 2>{});
		DELUGE_BENCH_CASE(list, fp_one_pole_poly4, FloatPolyCase<FloatOnePoleSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_one_pole_linked2, FloatLinkedCase<FloatOnePoleSettings, 2>{});
		DELUGE_BENCH_CASE(list, fp_smoother_mono, FloatMonoCase<FloatSmootherSettings>{});
		DELUGE_BENCH_CASE(list, fp_smoother_poly4, FloatPolyCase<FloatSmootherSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_svf_mono, FloatMonoCase<FloatSvfSettings>{});
		DELUGE_BENCH_CASE(list, fp_svf_poly2, FloatPolyCase<FloatSvfSettings, 2>{});
		DELUGE_BENCH_CASE(list, fp_svf_poly4, FloatPolyCase<FloatSvfSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_svf_linked2, FloatLinkedCase<FloatSvfSettings, 2>{});
		DELUGE_BENCH_CASE(list, fp_svf_bank4_sum, FloatBankCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return float_filters.cases();
}

/// @brief The float voice list.
std::span<const Case> float_voice_list() {
	static const auto float_voice = [] {
		CaseArray<26> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fp_blep_saw_mono, FloatSourceMonoCase<FloatBlepSettings>{});
		DELUGE_BENCH_CASE(list, fp_blep_saw_poly2, FloatSourcePolyCase<FloatBlepSettings, 2>{});
		DELUGE_BENCH_CASE(list, fp_blep_saw_poly4, FloatSourcePolyCase<FloatBlepSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_table_saw_mono, FloatSourceMonoCase<FloatTableSettings>{});
		DELUGE_BENCH_CASE(list, fp_table_saw_poly2, FloatSourcePolyCase<FloatTableSettings, 2>{});
		DELUGE_BENCH_CASE(list, fp_table_saw_poly4, FloatSourcePolyCase<FloatTableSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_envelope_mono, FloatSourceMonoCase<FloatEnvelopeSettings>{});
		DELUGE_BENCH_CASE(list, fp_envelope_poly4, FloatSourcePolyCase<FloatEnvelopeSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_envelope_sustain_poly4, FloatSourcePolyCase<FloatEnvelopeSustainSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_envelope_fade_poly4, FloatSourcePolyCase<FloatEnvelopeFadeSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_voice_blep_mono, FloatSourceMonoCase<FloatBlepVoiceSettings>{});
		DELUGE_BENCH_CASE(list, fp_voice_blep_poly2, FloatSourcePolyCase<FloatBlepVoiceSettings, 2>{});
		DELUGE_BENCH_CASE(list, fp_voice_blep_poly4, FloatSourcePolyCase<FloatBlepVoiceSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_voice_blep_sustain_mono, FloatSourceMonoCase<FloatBlepVoiceSustainSettings>{});
		DELUGE_BENCH_CASE(list, fp_voice_blep_sustain_poly4, FloatSourcePolyCase<FloatBlepVoiceSustainSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_voice_blep_linked2, FloatSourceLinkedCase<FloatBlepVoiceSettings, 2>{});
		DELUGE_BENCH_CASE(list, fp_voice_table_poly4, FloatSourcePolyCase<FloatTableVoiceSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_ladder_clean_mono, FloatMonoCase<FloatLadderCleanSettings>{});
		DELUGE_BENCH_CASE(list, fp_ladder_clean_poly4, FloatPolyCase<FloatLadderCleanSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_ladder_drive_mono, FloatMonoCase<FloatLadderDriveSettings>{});
		DELUGE_BENCH_CASE(list, fp_ladder_drive_poly4, FloatPolyCase<FloatLadderDriveSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_voice_ladder_mono, FloatSourceMonoCase<FloatLadderVoiceSettings>{});
		DELUGE_BENCH_CASE(list, fp_voice_ladder_poly4, FloatSourcePolyCase<FloatLadderVoiceSettings, 4>{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return float_voice.cases();
}

/// @brief The float warp list.
std::span<const Case> float_warp_list() {
	static const auto float_warp = [] {
		using Pack4 = dsp::Pack<dsp::f32, 4>;
		CaseArray<36> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fp_table_saw_poly4, FloatSourcePolyCase<FloatTableSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_warp_dry_x1_poly4, FloatWarpCase<4>{{.rate = dsp::fp::warp::Rate::X1}});
		DELUGE_BENCH_CASE(list, fp_warp_dry_x2_poly4, FloatWarpCase<4>{{}});
		DELUGE_BENCH_CASE(list, fp_warp_pm_poly4,
		                  FloatWarpCase<4>{{.modes = {dsp::fp::warp::Mode::FM_PHASE, dsp::fp::warp::Mode::OFF}}});
		DELUGE_BENCH_CASE(
		    list, fp_warp_pm_feedback_poly4,
		    FloatWarpCase<4>{{.modes = {dsp::fp::warp::Mode::FM_PHASE, dsp::fp::warp::Mode::OFF}, .feedback = true}});
		DELUGE_BENCH_CASE(list, fp_warp_fm_linear_poly4,
		                  FloatWarpCase<4>{{.modes = {dsp::fp::warp::Mode::FM_LINEAR, dsp::fp::warp::Mode::OFF}}});
		DELUGE_BENCH_CASE(list, fp_warp_sync_hard_poly4,
		                  FloatWarpCase<4>{{.modes = {dsp::fp::warp::Mode::SYNC_HARD, dsp::fp::warp::Mode::OFF}}});
		DELUGE_BENCH_CASE(list, fp_warp_squeeze_poly4,
		                  FloatWarpCase<4>{{.modes = {dsp::fp::warp::Mode::PW_SQUEEZE, dsp::fp::warp::Mode::OFF}}});
		DELUGE_BENCH_CASE(list, fp_warp_harmonic_poly4,
		                  FloatWarpCase<4>{{.modes = {dsp::fp::warp::Mode::PW_HARMONIC, dsp::fp::warp::Mode::OFF}}});
		DELUGE_BENCH_CASE(list, fp_warp_fold_poly4,
		                  FloatWarpCase<4>{{.modes = {dsp::fp::warp::Mode::FOLD, dsp::fp::warp::Mode::OFF}}});
		DELUGE_BENCH_CASE(
		    list, fp_warp_two_slots_poly4,
		    FloatWarpCase<4>{{.modes = {dsp::fp::warp::Mode::FM_PHASE, dsp::fp::warp::Mode::PW_SQUEEZE}}});
		DELUGE_BENCH_CASE(list, fp_warp_pm_mono,
		                  FloatWarpCase<1>{{.modes = {dsp::fp::warp::Mode::FM_PHASE, dsp::fp::warp::Mode::OFF}}});
		DELUGE_BENCH_CASE(list, fp_warp_super_x1_poly4,
		                  FloatWarpCase<4>{{.rate = dsp::fp::warp::Rate::X1,
		                                    .modes = {dsp::fp::warp::Mode::SUPER, dsp::fp::warp::Mode::OFF}}});
		DELUGE_BENCH_CASE(list, fp_warp_super_x1_mono,
		                  FloatWarpCase<1>{{.rate = dsp::fp::warp::Rate::X1,
		                                    .modes = {dsp::fp::warp::Mode::SUPER, dsp::fp::warp::Mode::OFF}}});
		DELUGE_BENCH_CASE(list, fp_warp_super_pulse_x1_poly4,
		                  FloatWarpCase<4>{{.rate = dsp::fp::warp::Rate::X1,
		                                    .modes = {dsp::fp::warp::Mode::SUPER, dsp::fp::warp::Mode::OFF},
		                                    .shape = dsp::fp::warp::Shape::PULSE}});
		DELUGE_BENCH_CASE(list, fp_warp_super_count3_x1_poly4,
		                  FloatWarpCase<4>{{.rate = dsp::fp::warp::Rate::X1,
		                                    .modes = {dsp::fp::warp::Mode::SUPER, dsp::fp::warp::Mode::OFF},
		                                    .super_count = 3}});
		DELUGE_BENCH_CASE(list, fp_warp_super_pm_poly4,
		                  FloatWarpCase<4>{{.modes = {dsp::fp::warp::Mode::SUPER, dsp::fp::warp::Mode::FM_PHASE}}});
		DELUGE_BENCH_CASE(list, fp_warp_super_pm_mono,
		                  FloatWarpCase<1>{{.modes = {dsp::fp::warp::Mode::SUPER, dsp::fp::warp::Mode::FM_PHASE}}});
		DELUGE_BENCH_CASE(list, fp_warp_super_fold_poly4,
		                  FloatWarpCase<4>{{.modes = {dsp::fp::warp::Mode::SUPER, dsp::fp::warp::Mode::FOLD}}});
		using dsp::fp::warp::Shape;
		DELUGE_BENCH_CASE(
		    list, fp_warp_wt_flat_x1_poly4,
		    FloatWarpCase<4>{{.rate = dsp::fp::warp::Rate::X1, .shape = Shape::WAVETABLE, .table_frames = 64}});
		DELUGE_BENCH_CASE(
		    list, fp_warp_wt_flat_x1_f256_poly4,
		    FloatWarpCase<4>{{.rate = dsp::fp::warp::Rate::X1, .shape = Shape::WAVETABLE, .table_frames = 256}});
		DELUGE_BENCH_CASE(
		    list, fp_warp_wt_flat_x1_mono,
		    FloatWarpCase<1>{{.rate = dsp::fp::warp::Rate::X1, .shape = Shape::WAVETABLE, .table_frames = 64}});
		DELUGE_BENCH_CASE(
		    list, fp_warp_wt2d_a45_f256_poly4,
		    FloatWarpCase<4>{
		        {.rate = dsp::fp::warp::Rate::X1, .shape = Shape::WAVETABLE_2D, .table_frames = 256, .angle = 45.f}});
		DELUGE_BENCH_CASE(
		    list, fp_warp_wt2d_a90_f256_poly4,
		    FloatWarpCase<4>{
		        {.rate = dsp::fp::warp::Rate::X1, .shape = Shape::WAVETABLE_2D, .table_frames = 256, .angle = 90.f}});
		DELUGE_BENCH_CASE(
		    list, fp_warp_wt2d_a45_f64_poly4,
		    FloatWarpCase<4>{
		        {.rate = dsp::fp::warp::Rate::X1, .shape = Shape::WAVETABLE_2D, .table_frames = 64, .angle = 45.f}});
		DELUGE_BENCH_CASE(
		    list, fp_warp_wt2d_a45_mono,
		    FloatWarpCase<1>{
		        {.rate = dsp::fp::warp::Rate::X1, .shape = Shape::WAVETABLE_2D, .table_frames = 256, .angle = 45.f}});
		DELUGE_BENCH_CASE(list, fp_warp_wt_scan_poly4,
		                  FloatWarpCase<4>{{.modes = {dsp::fp::warp::Mode::SCAN, dsp::fp::warp::Mode::OFF},
		                                    .shape = Shape::WAVETABLE,
		                                    .table_frames = 64}});
		DELUGE_BENCH_CASE(list, fp_warp_wt2d_scan_poly4,
		                  FloatWarpCase<4>{{.modes = {dsp::fp::warp::Mode::SCAN, dsp::fp::warp::Mode::OFF},
		                                    .shape = Shape::WAVETABLE_2D,
		                                    .table_frames = 256,
		                                    .angle = 45.f}});
		DELUGE_BENCH_CASE(list, fp_warp_wt_pm_poly4,
		                  FloatWarpCase<4>{{.modes = {dsp::fp::warp::Mode::FM_PHASE, dsp::fp::warp::Mode::OFF},
		                                    .shape = Shape::WAVETABLE,
		                                    .table_frames = 64}});
		DELUGE_BENCH_CASE(list, fp_halfband_allpass_poly4, FloatHalfbandCase<Pack4, dsp::fp::warp::Decimator<Pack4>>{});
		DELUGE_BENCH_CASE(list, fp_halfband_allpass_mono,
		                  FloatHalfbandCase<dsp::f32, dsp::fp::warp::Decimator<dsp::f32>>{});
		DELUGE_BENCH_CASE(list, fp_halfband_fir_poly4, FloatHalfbandCase<Pack4, dsp::fp::HalfbandDecimator<Pack4>>{});
		DELUGE_BENCH_CASE(list, fp_halfband_fir_mono,
		                  FloatHalfbandCase<dsp::f32, dsp::fp::HalfbandDecimator<dsp::f32>>{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return float_warp.cases();
}

/// @brief The Wavetable FM list: the stage's probe recipes at 1 and 4 parts, and the pool's cost recipes.
std::span<const Case> wfm_list() {
	static const auto wfm = [] {
		CaseArray<30> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, wfm_additive_split_1,
		                  WfmCase<1>{{.recipe = WfmRecipe::ADDITIVE, .schedule = synth::fp::Schedule::Split}});
		DELUGE_BENCH_CASE(list, wfm_additive_split_4,
		                  WfmCase<4>{{.recipe = WfmRecipe::ADDITIVE, .schedule = synth::fp::Schedule::Split}});
		DELUGE_BENCH_CASE(list, wfm_stack_split_1,
		                  WfmCase<1>{{.recipe = WfmRecipe::STACK, .schedule = synth::fp::Schedule::Split}});
		DELUGE_BENCH_CASE(list, wfm_stack_split_4,
		                  WfmCase<4>{{.recipe = WfmRecipe::STACK, .schedule = synth::fp::Schedule::Split}});
		DELUGE_BENCH_CASE(list, wfm_fb2_split_1,
		                  WfmCase<1>{{.recipe = WfmRecipe::FB2, .schedule = synth::fp::Schedule::Split}});
		DELUGE_BENCH_CASE(list, wfm_fb2_split_4,
		                  WfmCase<4>{{.recipe = WfmRecipe::FB2, .schedule = synth::fp::Schedule::Split}});
		DELUGE_BENCH_CASE(list, wfm_fb_all_split_1,
		                  WfmCase<1>{{.recipe = WfmRecipe::FB_ALL, .schedule = synth::fp::Schedule::Split}});
		DELUGE_BENCH_CASE(list, wfm_fb_all_split_4,
		                  WfmCase<4>{{.recipe = WfmRecipe::FB_ALL, .schedule = synth::fp::Schedule::Split}});
		DELUGE_BENCH_CASE(list, wfm_posfb_split_1,
		                  WfmCase<1>{{.recipe = WfmRecipe::POSFB, .schedule = synth::fp::Schedule::Split}});
		DELUGE_BENCH_CASE(list, wfm_posfb_split_4,
		                  WfmCase<4>{{.recipe = WfmRecipe::POSFB, .schedule = synth::fp::Schedule::Split}});
		DELUGE_BENCH_CASE(list, wfm_posmod_split_1,
		                  WfmCase<1>{{.recipe = WfmRecipe::POSMOD, .schedule = synth::fp::Schedule::Split}});
		DELUGE_BENCH_CASE(list, wfm_posmod_split_4,
		                  WfmCase<4>{{.recipe = WfmRecipe::POSMOD, .schedule = synth::fp::Schedule::Split}});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_base_1, WfmPoolCase<1, WfmPoolRecipe::BASE>{});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_base_2, WfmPoolCase<2, WfmPoolRecipe::BASE>{});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_base_4, WfmPoolCase<4, WfmPoolRecipe::BASE>{});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_held2_1, WfmPoolCase<1, WfmPoolRecipe::HELD2>{});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_held2_2, WfmPoolCase<2, WfmPoolRecipe::HELD2>{});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_held2_4, WfmPoolCase<4, WfmPoolRecipe::HELD2>{});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_fm2_1, WfmPoolCase<1, WfmPoolRecipe::FM2>{});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_fm2_2, WfmPoolCase<2, WfmPoolRecipe::FM2>{});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_fm2_4, WfmPoolCase<4, WfmPoolRecipe::FM2>{});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_fm3_1, WfmPoolCase<1, WfmPoolRecipe::FM3>{});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_fm3_2, WfmPoolCase<2, WfmPoolRecipe::FM3>{});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_fm3_4, WfmPoolCase<4, WfmPoolRecipe::FM3>{});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_moving3_1, WfmPoolCase<1, WfmPoolRecipe::MOVING3>{});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_moving3_2, WfmPoolCase<2, WfmPoolRecipe::MOVING3>{});
		DELUGE_BENCH_CASE(list, fp_pool_wfm_moving3_4, WfmPoolCase<4, WfmPoolRecipe::MOVING3>{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return wfm.cases();
}

/// @brief The float wavetable list: the read the layout probe chose.
std::span<const Case> float_wavetable_list() {
	static const auto float_wavetable = [] {
		CaseArray<4> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fp_table_saw_poly4, FloatSourcePolyCase<FloatTableSettings, 4>{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return float_wavetable.cases();
}

/// @brief The float pool list.
std::span<const Case> float_pool_list() {
	static const auto float_pool = [] {
		CaseArray<12> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fp_voice_blep_sustain_mono, FloatSourceMonoCase<FloatBlepVoiceSustainSettings>{});
		DELUGE_BENCH_CASE(list, fp_voice_blep_sustain_poly4, FloatSourcePolyCase<FloatBlepVoiceSustainSettings, 4>{});
		DELUGE_BENCH_CASE(list, fp_pool_blep_1, FloatPoolCase<1>{});
		DELUGE_BENCH_CASE(list, fp_pool_blep_2, FloatPoolCase<2>{});
		DELUGE_BENCH_CASE(list, fp_pool_blep_3, FloatPoolCase<3>{});
		DELUGE_BENCH_CASE(list, fp_pool_blep_4, FloatPoolCase<4>{});
		DELUGE_BENCH_CASE(list, fp_pool_blep_5, FloatPoolCase<5>{});
		DELUGE_BENCH_CASE(list, fp_pool_blep_8, FloatPoolCase<8>{});
		DELUGE_BENCH_CASE(list, fp_pool_blep_churn, FloatPoolChurnCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return float_pool.cases();
}

/// @brief The float pool warp list.
std::span<const Case> float_pool_warp_list() {
	static const auto float_pool_warp = [] {
		CaseArray<31> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_1, FloatWarpPoolCase<1>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_2, FloatWarpPoolCase<2>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_4, FloatWarpPoolCase<4>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_dire_4, FloatWarpPoolCase<4, true>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_super_1, FloatWarpPoolCase<1, false, WarpPoolSound::SUPER>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_super_2, FloatWarpPoolCase<2, false, WarpPoolSound::SUPER>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_super_4, FloatWarpPoolCase<4, false, WarpPoolSound::SUPER>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_super_pm_1, FloatWarpPoolCase<1, false, WarpPoolSound::SUPER_PM>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_super_pm_2, FloatWarpPoolCase<2, false, WarpPoolSound::SUPER_PM>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_super_pm_4, FloatWarpPoolCase<4, false, WarpPoolSound::SUPER_PM>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_wt_1, FloatWarpPoolCase<1, false, WarpPoolSound::WT>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_wt_2, FloatWarpPoolCase<2, false, WarpPoolSound::WT>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_wt_4, FloatWarpPoolCase<4, false, WarpPoolSound::WT>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_wt2d_1, FloatWarpPoolCase<1, false, WarpPoolSound::WT2D>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_wt2d_2, FloatWarpPoolCase<2, false, WarpPoolSound::WT2D>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_wt2d_4, FloatWarpPoolCase<4, false, WarpPoolSound::WT2D>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_wt_super_1, FloatWarpPoolCase<1, false, WarpPoolSound::WT_SUPER>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_wt_super_2, FloatWarpPoolCase<2, false, WarpPoolSound::WT_SUPER>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_wt_super_4, FloatWarpPoolCase<4, false, WarpPoolSound::WT_SUPER>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_wt_super_warped_1,
		                  FloatWarpPoolCase<1, false, WarpPoolSound::WT_SUPER_WARPED>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_wt_super_warped_2,
		                  FloatWarpPoolCase<2, false, WarpPoolSound::WT_SUPER_WARPED>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_wt_super_warped_4,
		                  FloatWarpPoolCase<4, false, WarpPoolSound::WT_SUPER_WARPED>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_entry_1, FloatWarpEntryCase<1>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_entry_2, FloatWarpEntryCase<2>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_no_fold_1, (FloatWarpPoolCase<1, false, WarpPoolSound::PLAIN_NO_FOLD>{}));
		DELUGE_BENCH_CASE(list, fp_pool_warp_no_fold_4, (FloatWarpPoolCase<4, false, WarpPoolSound::PLAIN_NO_FOLD>{}));
		DELUGE_BENCH_CASE(list, fp_pool_warp_crossfade_1, FloatWarpCrossfadeCase<1>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_crossfade_4, FloatWarpCrossfadeCase<4>{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return float_pool_warp.cases();
}

/// @brief The float instrument list. The plain warp pool's cases are the float_pool_warp list's: the instrument's pool
/// keeps a per-part state, so it is another type, and two copies of the warp render do not fit one image.
std::span<const Case> float_instrument_list() {
	static const auto float_instrument = [] {
		CaseArray<12> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fp_instrument_warp_1, (FloatInstrumentCase<1, true>{}));
		DELUGE_BENCH_CASE(list, fp_instrument_warp_4, (FloatInstrumentCase<4, true>{}));
		DELUGE_BENCH_CASE(list, fp_instrument_direct_4, (FloatInstrumentCase<4, false>{}));
		DELUGE_BENCH_CASE(list, fp_instrument_direct_4_matrix,
		                  (FloatInstrumentCase<4, false, InstrumentLoad::MATRIX>{}));
		DELUGE_BENCH_CASE(list, fp_instrument_direct_4_envelopes,
		                  (FloatInstrumentCase<4, false, InstrumentLoad::ENVELOPES>{}));
		DELUGE_BENCH_CASE(list, fp_instrument_direct_4_svf_slot,
		                  (FloatInstrumentCase<4, false, InstrumentLoad::SVF_SLOT>{}));
		DELUGE_BENCH_CASE(list, fp_instrument_direct_4_svf_fused,
		                  (FloatInstrumentCase<4, false, InstrumentLoad::SVF_FUSED>{}));
		DELUGE_BENCH_CASE(list, fp_instrument_direct_4_string_slot,
		                  (FloatInstrumentCase<4, false, InstrumentLoad::STRING_SLOT>{}));
		DELUGE_BENCH_CASE(list, fp_instrument_direct_4_modal_slot,
		                  (FloatInstrumentCase<4, false, InstrumentLoad::MODAL_SLOT>{}));
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return float_instrument.cases();
}

/// @brief The physical-modelling list.
std::span<const Case> physical_list() {
	static const auto physical = [] {
		CaseArray<30> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fp_modal_16_mono, ModalMonoCase<16>{});
		DELUGE_BENCH_CASE(list, fp_modal_32_mono, ModalMonoCase<32>{});
		DELUGE_BENCH_CASE(list, fp_modal_64_mono, ModalMonoCase<64>{});
		DELUGE_BENCH_CASE(list, fp_modal_64_poly4, ModalPolyCase{});
		DELUGE_BENCH_CASE(list, fp_modal_64_bank4, ModalBankCase{});
		DELUGE_BENCH_CASE(list, fp_modal_64_configure, ModalConfigureCase{});
		DELUGE_BENCH_CASE(list, fp_modal_resonator_64, ModalResonatorCase<false>{});
		DELUGE_BENCH_CASE(list, fp_modal_resonator_64_glide, ModalResonatorCase<true>{});
		DELUGE_BENCH_CASE(list, fp_string_plain_mono_contiguous,
		                  StringMonoCase<dsp::fp::delay::Layout::CONTIGUOUS, false>{});
		DELUGE_BENCH_CASE(list, fp_string_plain_mono_interleaved,
		                  StringMonoCase<dsp::fp::delay::Layout::INTERLEAVED, false>{});
		DELUGE_BENCH_CASE(list, fp_string_plain_poly4_contiguous,
		                  StringPolyCase<dsp::fp::delay::Layout::CONTIGUOUS, false>{});
		DELUGE_BENCH_CASE(list, fp_string_plain_poly4_interleaved,
		                  StringPolyCase<dsp::fp::delay::Layout::INTERLEAVED, false>{});
		DELUGE_BENCH_CASE(list, fp_string_dispersion_mono_contiguous,
		                  StringMonoCase<dsp::fp::delay::Layout::CONTIGUOUS, true>{});
		DELUGE_BENCH_CASE(list, fp_string_dispersion_mono_interleaved,
		                  StringMonoCase<dsp::fp::delay::Layout::INTERLEAVED, true>{});
		DELUGE_BENCH_CASE(list, fp_string_dispersion_poly4_contiguous,
		                  StringPolyCase<dsp::fp::delay::Layout::CONTIGUOUS, true>{});
		DELUGE_BENCH_CASE(list, fp_string_dispersion_poly4_interleaved,
		                  StringPolyCase<dsp::fp::delay::Layout::INTERLEAVED, true>{});
		DELUGE_BENCH_CASE(list, fp_string_low_poly4, StringPolyCase<dsp::fp::delay::Layout::CONTIGUOUS, false, true>{});
		DELUGE_BENCH_CASE(list, fp_reciprocal_hw_poly4, ReciprocalCase<true>{});
		DELUGE_BENCH_CASE(list, fp_reciprocal_portable_poly4, ReciprocalCase<false>{});
		DELUGE_BENCH_CASE(list, fp_fir_lines_sram_1, FirLinesCase<false, 1>{});
		DELUGE_BENCH_CASE(list, fp_fir_lines_sram_4, FirLinesCase<false, 4>{});
		DELUGE_BENCH_CASE(list, fp_fir_lines_sram_16, FirLinesCase<false, 16>{});
		DELUGE_BENCH_CASE(list, fp_fir_lines_sdram_1, FirLinesCase<true, 1>{});
		DELUGE_BENCH_CASE(list, fp_fir_lines_sdram_4, FirLinesCase<true, 4>{});
		DELUGE_BENCH_CASE(list, fp_fir_lines_sdram_16, FirLinesCase<true, 16>{});
		DELUGE_BENCH_CASE(list, fp_sympathetic, SympatheticCase<false>{});
		DELUGE_BENCH_CASE(list, fp_sympathetic_glide, SympatheticCase<true>{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return physical.cases();
}

/// @brief The resonator list: the resonator voice through the pool, String, Modal, Bowed and Body.
std::span<const Case> resonator_list() {
	static const auto resonator = [] {
		CaseArray<25> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_1,
		                  FloatResonatorPoolCase<1, false, synth::fp::ResonatorKind::String>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_2,
		                  FloatResonatorPoolCase<2, false, synth::fp::ResonatorKind::String>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_4,
		                  FloatResonatorPoolCase<4, false, synth::fp::ResonatorKind::String>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_glide_1,
		                  FloatResonatorPoolCase<1, true, synth::fp::ResonatorKind::String>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_glide_2,
		                  FloatResonatorPoolCase<2, true, synth::fp::ResonatorKind::String>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_glide_4,
		                  FloatResonatorPoolCase<4, true, synth::fp::ResonatorKind::String>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_modal_1,
		                  FloatResonatorPoolCase<1, false, synth::fp::ResonatorKind::Modal>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_modal_2,
		                  FloatResonatorPoolCase<2, false, synth::fp::ResonatorKind::Modal>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_modal_4,
		                  FloatResonatorPoolCase<4, false, synth::fp::ResonatorKind::Modal>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_modal_glide_1,
		                  FloatResonatorPoolCase<1, true, synth::fp::ResonatorKind::Modal>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_modal_glide_2,
		                  FloatResonatorPoolCase<2, true, synth::fp::ResonatorKind::Modal>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_modal_glide_4,
		                  FloatResonatorPoolCase<4, true, synth::fp::ResonatorKind::Modal>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_bowed_1,
		                  FloatResonatorPoolCase<1, false, synth::fp::ResonatorKind::Bowed>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_bowed_2,
		                  FloatResonatorPoolCase<2, false, synth::fp::ResonatorKind::Bowed>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_bowed_4,
		                  FloatResonatorPoolCase<4, false, synth::fp::ResonatorKind::Bowed>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_bowed_glide_1,
		                  FloatResonatorPoolCase<1, true, synth::fp::ResonatorKind::Bowed>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_bowed_glide_2,
		                  FloatResonatorPoolCase<2, true, synth::fp::ResonatorKind::Bowed>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_bowed_glide_4,
		                  FloatResonatorPoolCase<4, true, synth::fp::ResonatorKind::Bowed>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_body_1,
		                  FloatResonatorPoolCase<1, false, synth::fp::ResonatorKind::Body>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_body_2,
		                  FloatResonatorPoolCase<2, false, synth::fp::ResonatorKind::Body>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_body_4,
		                  FloatResonatorPoolCase<4, false, synth::fp::ResonatorKind::Body>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_body_glide_1,
		                  FloatResonatorPoolCase<1, true, synth::fp::ResonatorKind::Body>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_body_glide_2,
		                  FloatResonatorPoolCase<2, true, synth::fp::ResonatorKind::Body>{});
		DELUGE_BENCH_CASE(list, fp_pool_resonator_body_glide_4,
		                  FloatResonatorPoolCase<4, true, synth::fp::ResonatorKind::Body>{});
		return list;
	}();
	return resonator.cases();
}

/// @brief The memory list: the C library's memcpy, memset, memmove and strcmp, then, in a memory bench image, the
/// candidates (memory_cases.h).
std::span<const Case> memory_list() {
	static const auto memory = [] {
		CaseArray<81> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, memcpy_lib_16_a, CopyCase<std::memcpy, 16, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_lib_16_u, CopyCase<std::memcpy, 16, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_lib_64_a, CopyCase<std::memcpy, 64, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_lib_64_u, CopyCase<std::memcpy, 64, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_lib_256_a, CopyCase<std::memcpy, 256, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_lib_256_u, CopyCase<std::memcpy, 256, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_lib_1024_a, CopyCase<std::memcpy, 1024, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_lib_1024_u, CopyCase<std::memcpy, 1024, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_lib_4096_a, CopyCase<std::memcpy, 4096, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_lib_4096_u, CopyCase<std::memcpy, 4096, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_lib_4096_r, CopyCase<std::memcpy, 4096, Alignment::RESIDENT>{});
		DELUGE_BENCH_CASE(list, memset_lib_16_a, SetCase<std::memset, 16, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_lib_16_u, SetCase<std::memset, 16, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_lib_64_a, SetCase<std::memset, 64, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_lib_64_u, SetCase<std::memset, 64, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_lib_256_a, SetCase<std::memset, 256, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_lib_256_u, SetCase<std::memset, 256, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_lib_1024_a, SetCase<std::memset, 1024, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_lib_1024_u, SetCase<std::memset, 1024, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_lib_4096_a, SetCase<std::memset, 4096, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_lib_4096_u, SetCase<std::memset, 4096, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_lib_4096_r, SetCase<std::memset, 4096, Alignment::RESIDENT>{});
		DELUGE_BENCH_CASE(list, memmove_lib_16, OverlapCase<std::memmove, 16>{});
		DELUGE_BENCH_CASE(list, memmove_lib_64, OverlapCase<std::memmove, 64>{});
		DELUGE_BENCH_CASE(list, memmove_lib_256, OverlapCase<std::memmove, 256>{});
		DELUGE_BENCH_CASE(list, memmove_lib_1024, OverlapCase<std::memmove, 1024>{});
		DELUGE_BENCH_CASE(list, memmove_lib_4096, OverlapCase<std::memmove, 4096>{});
		DELUGE_BENCH_CASE(list, strcmp_lib_8, CompareCase<std::strcmp, 8>{});
		DELUGE_BENCH_CASE(list, strcmp_lib_64, CompareCase<std::strcmp, 64>{});
		DELUGE_BENCH_CASE(list, strcmp_lib_256, CompareCase<std::strcmp, 256>{});
#ifdef DELUGE_BENCH_MEMORY_CANDIDATES
		DELUGE_BENCH_CASE(list, memcpy_old_16_a, CopyCase<bench_old_memcpy, 16, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_old_16_u, CopyCase<bench_old_memcpy, 16, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_old_64_a, CopyCase<bench_old_memcpy, 64, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_old_64_u, CopyCase<bench_old_memcpy, 64, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_old_256_a, CopyCase<bench_old_memcpy, 256, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_old_256_u, CopyCase<bench_old_memcpy, 256, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_old_1024_a, CopyCase<bench_old_memcpy, 1024, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_old_1024_u, CopyCase<bench_old_memcpy, 1024, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_old_4096_a, CopyCase<bench_old_memcpy, 4096, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_old_4096_u, CopyCase<bench_old_memcpy, 4096, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_old_4096_r, CopyCase<bench_old_memcpy, 4096, Alignment::RESIDENT>{});
		DELUGE_BENCH_CASE(list, memset_old_16_a, SetCase<bench_old_memset, 16, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_old_16_u, SetCase<bench_old_memset, 16, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_old_64_a, SetCase<bench_old_memset, 64, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_old_64_u, SetCase<bench_old_memset, 64, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_old_256_a, SetCase<bench_old_memset, 256, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_old_256_u, SetCase<bench_old_memset, 256, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_old_1024_a, SetCase<bench_old_memset, 1024, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_old_1024_u, SetCase<bench_old_memset, 1024, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_old_4096_a, SetCase<bench_old_memset, 4096, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_old_4096_u, SetCase<bench_old_memset, 4096, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_old_4096_r, SetCase<bench_old_memset, 4096, Alignment::RESIDENT>{});
		DELUGE_BENCH_CASE(list, memmove_old_16, OverlapCase<bench_old_memmove, 16>{});
		DELUGE_BENCH_CASE(list, memmove_old_64, OverlapCase<bench_old_memmove, 64>{});
		DELUGE_BENCH_CASE(list, memmove_old_256, OverlapCase<bench_old_memmove, 256>{});
		DELUGE_BENCH_CASE(list, memmove_old_1024, OverlapCase<bench_old_memmove, 1024>{});
		DELUGE_BENCH_CASE(list, memmove_old_4096, OverlapCase<bench_old_memmove, 4096>{});
		DELUGE_BENCH_CASE(list, strcmp_old_8, CompareCase<bench_old_strcmp, 8>{});
		DELUGE_BENCH_CASE(list, strcmp_old_64, CompareCase<bench_old_strcmp, 64>{});
		DELUGE_BENCH_CASE(list, strcmp_old_256, CompareCase<bench_old_strcmp, 256>{});
		DELUGE_BENCH_CASE(list, memcpy_newlib_16_a, CopyCase<bench_newlib_memcpy, 16, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_newlib_16_u, CopyCase<bench_newlib_memcpy, 16, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_newlib_64_a, CopyCase<bench_newlib_memcpy, 64, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_newlib_64_u, CopyCase<bench_newlib_memcpy, 64, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_newlib_256_a, CopyCase<bench_newlib_memcpy, 256, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_newlib_256_u, CopyCase<bench_newlib_memcpy, 256, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_newlib_1024_a, CopyCase<bench_newlib_memcpy, 1024, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_newlib_1024_u, CopyCase<bench_newlib_memcpy, 1024, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_newlib_4096_a, CopyCase<bench_newlib_memcpy, 4096, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memcpy_newlib_4096_u, CopyCase<bench_newlib_memcpy, 4096, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_newlib_16_a, SetCase<bench_newlib_memset, 16, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_newlib_16_u, SetCase<bench_newlib_memset, 16, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_newlib_64_a, SetCase<bench_newlib_memset, 64, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_newlib_64_u, SetCase<bench_newlib_memset, 64, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_newlib_256_a, SetCase<bench_newlib_memset, 256, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_newlib_256_u, SetCase<bench_newlib_memset, 256, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_newlib_1024_a, SetCase<bench_newlib_memset, 1024, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_newlib_1024_u, SetCase<bench_newlib_memset, 1024, Alignment::MISALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_newlib_4096_a, SetCase<bench_newlib_memset, 4096, Alignment::ALIGNED>{});
		DELUGE_BENCH_CASE(list, memset_newlib_4096_u, SetCase<bench_newlib_memset, 4096, Alignment::MISALIGNED>{});
#endif
		return list;
	}();
	return memory.cases();
}

/// @brief The Macro primitives list.
std::span<const Case> macro_list() {
	static const auto macro = [] {
		CaseArray<34> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fp_event_saw_mono,
		                  MacroMonoCase<macro_settings::Event<dsp::fp::EventOscillator::Mode::SAW>>{});
		DELUGE_BENCH_CASE(list, fp_event_saw_poly4,
		                  MacroPolyCase<macro_settings::Event<dsp::fp::EventOscillator::Mode::SAW>>{});
		DELUGE_BENCH_CASE(list, fp_event_slope_mono,
		                  MacroMonoCase<macro_settings::Event<dsp::fp::EventOscillator::Mode::SLOPE>>{});
		DELUGE_BENCH_CASE(list, fp_event_slope_poly4,
		                  MacroPolyCase<macro_settings::Event<dsp::fp::EventOscillator::Mode::SLOPE>>{});
		DELUGE_BENCH_CASE(list, fp_event_shape_mono,
		                  MacroMonoCase<macro_settings::Event<dsp::fp::EventOscillator::Mode::SHAPE>>{});
		DELUGE_BENCH_CASE(list, fp_event_shape_poly4,
		                  MacroPolyCase<macro_settings::Event<dsp::fp::EventOscillator::Mode::SHAPE>>{});
		DELUGE_BENCH_CASE(list, fp_event_shape_sync_mono,
		                  MacroMonoCase<macro_settings::Event<dsp::fp::EventOscillator::Mode::SHAPE_SYNC>>{});
		DELUGE_BENCH_CASE(list, fp_event_shape_sync_poly4,
		                  MacroPolyCase<macro_settings::Event<dsp::fp::EventOscillator::Mode::SHAPE_SYNC>>{});
		DELUGE_BENCH_CASE(list, fp_event_phase_sync_mono,
		                  MacroMonoCase<macro_settings::Event<dsp::fp::EventOscillator::Mode::PHASE_SYNC>>{});
		DELUGE_BENCH_CASE(list, fp_event_phase_sync_poly4,
		                  MacroPolyCase<macro_settings::Event<dsp::fp::EventOscillator::Mode::PHASE_SYNC>>{});
		DELUGE_BENCH_CASE(list, fp_event_saw_notch_mono,
		                  MacroMonoCase<macro_settings::Event<dsp::fp::EventOscillator::Mode::SAW_NOTCH>>{});
		DELUGE_BENCH_CASE(list, fp_event_saw_notch_poly4,
		                  MacroPolyCase<macro_settings::Event<dsp::fp::EventOscillator::Mode::SAW_NOTCH>>{});
		DELUGE_BENCH_CASE(list, fp_fm_pair_mono, MacroMonoCase<macro_settings::Fm>{});
		DELUGE_BENCH_CASE(list, fp_fm_pair_poly4, MacroPolyCase<macro_settings::Fm>{});
		DELUGE_BENCH_CASE(list, fp_quadrature_sine_poly4, MacroPolyCase<macro_settings::Quadrature>{});
		DELUGE_BENCH_CASE(list, fp_harmonic24_mono, MacroMonoCase<macro_settings::Harmonic>{});
		DELUGE_BENCH_CASE(list, fp_harmonic24_poly4, MacroPolyCase<macro_settings::Harmonic>{});
		DELUGE_BENCH_CASE(list, fp_harmonic24_stride4, HarmonicStrideCase{});
		DELUGE_BENCH_CASE(list, fp_grainlet_poly4, MacroPolyCase<macro_settings::GrainletOsc>{});
		DELUGE_BENCH_CASE(list, fp_z_poly4, MacroPolyCase<macro_settings::ZOsc>{});
		DELUGE_BENCH_CASE(list, fp_table_shaper_folder_poly4, ShaperFolderCase{});
		DELUGE_BENCH_CASE(list, fp_terrain_poly4, TerrainCase{});
		DELUGE_BENCH_CASE(list, fp_lpg_vactrol_mono, LpgVactrolCase<1>{});
		DELUGE_BENCH_CASE(list, fp_lpg_vactrol_poly4, LpgVactrolCase<4>{});
		DELUGE_BENCH_CASE(list, fp_lpg_vactrol_alone_mono, LpgVactrolCase<1, LpgPart::VACTROL>{});
		DELUGE_BENCH_CASE(list, fp_lpg_vactrol_alone_poly4, LpgVactrolCase<4, LpgPart::VACTROL>{});
		DELUGE_BENCH_CASE(list, fp_lpg_gate_alone_mono, LpgVactrolCase<1, LpgPart::GATE>{});
		DELUGE_BENCH_CASE(list, fp_lpg_gate_alone_poly4, LpgVactrolCase<4, LpgPart::GATE>{});
		DELUGE_BENCH_CASE(list, fp_svf_low_high_poly4, SvfLowHighCase{});
		DELUGE_BENCH_CASE(list, fp_rsqrt_hw_poly4, RsqrtCase<true>{});
		DELUGE_BENCH_CASE(list, fp_rsqrt_portable_poly4, RsqrtCase<false>{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return macro.cases();
}

/// @brief The pool stages list: the warp voice on today's chain and on the tone chain per tone.
std::span<const Case> float_pool_stages_list() {
	using Kind = synth::fp::ShaperKind;
	using Path = synth::fp::FilterAmpPath;
	static const auto stages = [] {
		CaseArray<33> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_1, FloatWarpPoolCase<1>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_2, FloatWarpPoolCase<2>{});
		DELUGE_BENCH_CASE(list, fp_pool_warp_4, FloatWarpPoolCase<4>{});
		DELUGE_BENCH_CASE(list, fp_tone_plain_1, FloatTonePoolCase<1, Kind::None, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_plain_2, FloatTonePoolCase<2, Kind::None, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_plain_4, FloatTonePoolCase<4, Kind::None, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_follow_1, FloatTonePoolCase<1, Kind::None, Path::LpgFollow>{});
		DELUGE_BENCH_CASE(list, fp_tone_follow_2, FloatTonePoolCase<2, Kind::None, Path::LpgFollow>{});
		DELUGE_BENCH_CASE(list, fp_tone_follow_4, FloatTonePoolCase<4, Kind::None, Path::LpgFollow>{});
		DELUGE_BENCH_CASE(list, fp_tone_strike_1, FloatTonePoolCase<1, Kind::None, Path::LpgStrike>{});
		DELUGE_BENCH_CASE(list, fp_tone_strike_2, FloatTonePoolCase<2, Kind::None, Path::LpgStrike>{});
		DELUGE_BENCH_CASE(list, fp_tone_strike_4, FloatTonePoolCase<4, Kind::None, Path::LpgStrike>{});
		DELUGE_BENCH_CASE(list, fp_tone_fold_1, FloatTonePoolCase<1, Kind::Fold, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_fold_2, FloatTonePoolCase<2, Kind::Fold, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_fold_4, FloatTonePoolCase<4, Kind::Fold, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_fold2_1, FloatTonePoolCase<1, Kind::Fold2, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_fold2_2, FloatTonePoolCase<2, Kind::Fold2, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_fold2_4, FloatTonePoolCase<4, Kind::Fold2, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_parabolic_1, FloatTonePoolCase<1, Kind::Parabolic, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_parabolic_2, FloatTonePoolCase<2, Kind::Parabolic, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_parabolic_4, FloatTonePoolCase<4, Kind::Parabolic, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_table_1, FloatTonePoolCase<1, Kind::Table, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_table_2, FloatTonePoolCase<2, Kind::Table, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_table_4, FloatTonePoolCase<4, Kind::Table, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_crush_1, FloatTonePoolCase<1, Kind::Crush, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_crush_2, FloatTonePoolCase<2, Kind::Crush, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_crush_4, FloatTonePoolCase<4, Kind::Crush, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_drive_1, FloatTonePoolCase<1, Kind::Drive, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_drive_2, FloatTonePoolCase<2, Kind::Drive, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, fp_tone_drive_4, FloatTonePoolCase<4, Kind::Drive, Path::SvfAmp>{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_analog, DelayFeedbackChainAnalogCase{});
		DELUGE_BENCH_CASE(list, delay_feedback_chain_digital, DelayFeedbackChainDigitalCase{});
		return list;
	}();
	return stages.cases();
}

/// @brief The look_ahead list: each SvfAmp voice's Mono bank exact and ahead, warm then cold, and the splits.
std::span<const Case> look_ahead_list() {
	using Voice = LookAheadVoice;
	using synth::fp::LookAhead;
	static const auto look_ahead = [] {
		CaseArray<24> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, la_warm_blep_exact, LookAheadMonoCase<Voice::Blep, LookAhead::Off, false>{});
		DELUGE_BENCH_CASE(list, la_warm_blep_ahead, LookAheadMonoCase<Voice::Blep, LookAhead::On, false>{});
		DELUGE_BENCH_CASE(list, la_warm_warp_exact, LookAheadMonoCase<Voice::Warp, LookAhead::Off, false>{});
		DELUGE_BENCH_CASE(list, la_warm_warp_ahead, LookAheadMonoCase<Voice::Warp, LookAhead::On, false>{});
		DELUGE_BENCH_CASE(list, la_warm_wfm_exact, LookAheadMonoCase<Voice::Wfm, LookAhead::Off, false>{});
		DELUGE_BENCH_CASE(list, la_warm_wfm_ahead, LookAheadMonoCase<Voice::Wfm, LookAhead::On, false>{});
		DELUGE_BENCH_CASE(list, la_warm_res_exact, LookAheadMonoCase<Voice::Resonator, LookAhead::Off, false>{});
		DELUGE_BENCH_CASE(list, la_warm_res_ahead, LookAheadMonoCase<Voice::Resonator, LookAhead::On, false>{});
		DELUGE_BENCH_CASE(list, la_cold_sweep, CacheSweepCase{});
		DELUGE_BENCH_CASE(list, la_cold_blep_exact, LookAheadMonoCase<Voice::Blep, LookAhead::Off, true>{});
		DELUGE_BENCH_CASE(list, la_cold_blep_ahead, LookAheadMonoCase<Voice::Blep, LookAhead::On, true>{});
		DELUGE_BENCH_CASE(list, la_cold_warp_exact, LookAheadMonoCase<Voice::Warp, LookAhead::Off, true>{});
		DELUGE_BENCH_CASE(list, la_cold_warp_ahead, LookAheadMonoCase<Voice::Warp, LookAhead::On, true>{});
		DELUGE_BENCH_CASE(list, la_cold_wfm_exact, LookAheadMonoCase<Voice::Wfm, LookAhead::Off, true>{});
		DELUGE_BENCH_CASE(list, la_cold_wfm_ahead, LookAheadMonoCase<Voice::Wfm, LookAhead::On, true>{});
		DELUGE_BENCH_CASE(list, la_cold_res_exact, LookAheadMonoCase<Voice::Resonator, LookAhead::Off, true>{});
		DELUGE_BENCH_CASE(list, la_cold_res_ahead, LookAheadMonoCase<Voice::Resonator, LookAhead::On, true>{});
		DELUGE_BENCH_CASE(list, la_split_blep_2, LookAheadSplitCase<Voice::Blep, 2>{});
		DELUGE_BENCH_CASE(list, la_split_blep_3, LookAheadSplitCase<Voice::Blep, 3>{});
		DELUGE_BENCH_CASE(list, la_split_blep_4, LookAheadSplitCase<Voice::Blep, 4>{});
		DELUGE_BENCH_CASE(list, la_split_warp_2, LookAheadSplitCase<Voice::Warp, 2>{});
		DELUGE_BENCH_CASE(list, la_split_warp_3, LookAheadSplitCase<Voice::Warp, 3>{});
		DELUGE_BENCH_CASE(list, la_split_warp_4, LookAheadSplitCase<Voice::Warp, 4>{});
		return list;
	}();
	return look_ahead.cases();
}

/// @brief The sample_lanes list: the shaper's layout breakover, warm and cold, the sweep's control and the placement.
std::span<const Case> sample_lanes_list() {
	using Kind = synth::fp::ShaperKind;
	using Layout = synth::fp::LaneLayout;
	static const auto sample_lanes = [] {
		CaseArray<155> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, sl_warm_fold_1_voice, SampleLanesToneCase<1, Kind::Fold, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold_1_sample,
		                  SampleLanesToneCase<1, Kind::Fold, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold_2_voice, SampleLanesToneCase<2, Kind::Fold, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold_2_sample,
		                  SampleLanesToneCase<2, Kind::Fold, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold_3_voice, SampleLanesToneCase<3, Kind::Fold, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold_3_sample,
		                  SampleLanesToneCase<3, Kind::Fold, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold_4_voice, SampleLanesToneCase<4, Kind::Fold, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold_4_sample,
		                  SampleLanesToneCase<4, Kind::Fold, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold_5_voice, SampleLanesToneCase<5, Kind::Fold, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold_5_sample,
		                  SampleLanesToneCase<5, Kind::Fold, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold_8_voice, SampleLanesToneCase<8, Kind::Fold, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold_8_sample,
		                  SampleLanesToneCase<8, Kind::Fold, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold2_1_voice,
		                  SampleLanesToneCase<1, Kind::Fold2, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold2_1_sample,
		                  SampleLanesToneCase<1, Kind::Fold2, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold2_2_voice,
		                  SampleLanesToneCase<2, Kind::Fold2, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold2_2_sample,
		                  SampleLanesToneCase<2, Kind::Fold2, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold2_3_voice,
		                  SampleLanesToneCase<3, Kind::Fold2, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold2_3_sample,
		                  SampleLanesToneCase<3, Kind::Fold2, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold2_4_voice,
		                  SampleLanesToneCase<4, Kind::Fold2, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold2_4_sample,
		                  SampleLanesToneCase<4, Kind::Fold2, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold2_5_voice,
		                  SampleLanesToneCase<5, Kind::Fold2, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold2_5_sample,
		                  SampleLanesToneCase<5, Kind::Fold2, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold2_8_voice,
		                  SampleLanesToneCase<8, Kind::Fold2, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_fold2_8_sample,
		                  SampleLanesToneCase<8, Kind::Fold2, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_parabolic_1_voice,
		                  SampleLanesToneCase<1, Kind::Parabolic, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_parabolic_1_sample,
		                  SampleLanesToneCase<1, Kind::Parabolic, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_parabolic_2_voice,
		                  SampleLanesToneCase<2, Kind::Parabolic, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_parabolic_2_sample,
		                  SampleLanesToneCase<2, Kind::Parabolic, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_parabolic_3_voice,
		                  SampleLanesToneCase<3, Kind::Parabolic, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_parabolic_3_sample,
		                  SampleLanesToneCase<3, Kind::Parabolic, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_parabolic_4_voice,
		                  SampleLanesToneCase<4, Kind::Parabolic, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_parabolic_4_sample,
		                  SampleLanesToneCase<4, Kind::Parabolic, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_parabolic_5_voice,
		                  SampleLanesToneCase<5, Kind::Parabolic, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_parabolic_5_sample,
		                  SampleLanesToneCase<5, Kind::Parabolic, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_parabolic_8_voice,
		                  SampleLanesToneCase<8, Kind::Parabolic, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_parabolic_8_sample,
		                  SampleLanesToneCase<8, Kind::Parabolic, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_table_1_voice,
		                  SampleLanesToneCase<1, Kind::Table, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_table_1_sample,
		                  SampleLanesToneCase<1, Kind::Table, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_table_2_voice,
		                  SampleLanesToneCase<2, Kind::Table, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_table_2_sample,
		                  SampleLanesToneCase<2, Kind::Table, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_table_3_voice,
		                  SampleLanesToneCase<3, Kind::Table, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_table_3_sample,
		                  SampleLanesToneCase<3, Kind::Table, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_table_4_voice,
		                  SampleLanesToneCase<4, Kind::Table, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_table_4_sample,
		                  SampleLanesToneCase<4, Kind::Table, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_table_5_voice,
		                  SampleLanesToneCase<5, Kind::Table, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_table_5_sample,
		                  SampleLanesToneCase<5, Kind::Table, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_table_8_voice,
		                  SampleLanesToneCase<8, Kind::Table, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_table_8_sample,
		                  SampleLanesToneCase<8, Kind::Table, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_crush_1_voice,
		                  SampleLanesToneCase<1, Kind::Crush, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_crush_1_sample,
		                  SampleLanesToneCase<1, Kind::Crush, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_crush_2_voice,
		                  SampleLanesToneCase<2, Kind::Crush, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_crush_2_sample,
		                  SampleLanesToneCase<2, Kind::Crush, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_crush_3_voice,
		                  SampleLanesToneCase<3, Kind::Crush, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_crush_3_sample,
		                  SampleLanesToneCase<3, Kind::Crush, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_crush_4_voice,
		                  SampleLanesToneCase<4, Kind::Crush, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_crush_4_sample,
		                  SampleLanesToneCase<4, Kind::Crush, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_crush_5_voice,
		                  SampleLanesToneCase<5, Kind::Crush, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_crush_5_sample,
		                  SampleLanesToneCase<5, Kind::Crush, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_crush_8_voice,
		                  SampleLanesToneCase<8, Kind::Crush, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_crush_8_sample,
		                  SampleLanesToneCase<8, Kind::Crush, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_drive_1_voice,
		                  SampleLanesToneCase<1, Kind::Drive, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_drive_1_sample,
		                  SampleLanesToneCase<1, Kind::Drive, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_drive_2_voice,
		                  SampleLanesToneCase<2, Kind::Drive, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_drive_2_sample,
		                  SampleLanesToneCase<2, Kind::Drive, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_drive_3_voice,
		                  SampleLanesToneCase<3, Kind::Drive, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_drive_3_sample,
		                  SampleLanesToneCase<3, Kind::Drive, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_drive_4_voice,
		                  SampleLanesToneCase<4, Kind::Drive, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_drive_4_sample,
		                  SampleLanesToneCase<4, Kind::Drive, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_drive_5_voice,
		                  SampleLanesToneCase<5, Kind::Drive, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_drive_5_sample,
		                  SampleLanesToneCase<5, Kind::Drive, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_drive_8_voice,
		                  SampleLanesToneCase<8, Kind::Drive, Layout::VoiceLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_warm_drive_8_sample,
		                  SampleLanesToneCase<8, Kind::Drive, Layout::SampleLanes, false>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold_1_voice, SampleLanesToneCase<1, Kind::Fold, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold_1_sample, SampleLanesToneCase<1, Kind::Fold, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold_2_voice, SampleLanesToneCase<2, Kind::Fold, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold_2_sample, SampleLanesToneCase<2, Kind::Fold, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold_3_voice, SampleLanesToneCase<3, Kind::Fold, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold_3_sample, SampleLanesToneCase<3, Kind::Fold, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold_4_voice, SampleLanesToneCase<4, Kind::Fold, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold_4_sample, SampleLanesToneCase<4, Kind::Fold, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold_5_voice, SampleLanesToneCase<5, Kind::Fold, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold_5_sample, SampleLanesToneCase<5, Kind::Fold, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold_8_voice, SampleLanesToneCase<8, Kind::Fold, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold_8_sample, SampleLanesToneCase<8, Kind::Fold, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold2_1_voice, SampleLanesToneCase<1, Kind::Fold2, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold2_1_sample,
		                  SampleLanesToneCase<1, Kind::Fold2, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold2_2_voice, SampleLanesToneCase<2, Kind::Fold2, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold2_2_sample,
		                  SampleLanesToneCase<2, Kind::Fold2, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold2_3_voice, SampleLanesToneCase<3, Kind::Fold2, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold2_3_sample,
		                  SampleLanesToneCase<3, Kind::Fold2, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold2_4_voice, SampleLanesToneCase<4, Kind::Fold2, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold2_4_sample,
		                  SampleLanesToneCase<4, Kind::Fold2, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold2_5_voice, SampleLanesToneCase<5, Kind::Fold2, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold2_5_sample,
		                  SampleLanesToneCase<5, Kind::Fold2, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold2_8_voice, SampleLanesToneCase<8, Kind::Fold2, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_fold2_8_sample,
		                  SampleLanesToneCase<8, Kind::Fold2, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_parabolic_1_voice,
		                  SampleLanesToneCase<1, Kind::Parabolic, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_parabolic_1_sample,
		                  SampleLanesToneCase<1, Kind::Parabolic, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_parabolic_2_voice,
		                  SampleLanesToneCase<2, Kind::Parabolic, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_parabolic_2_sample,
		                  SampleLanesToneCase<2, Kind::Parabolic, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_parabolic_3_voice,
		                  SampleLanesToneCase<3, Kind::Parabolic, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_parabolic_3_sample,
		                  SampleLanesToneCase<3, Kind::Parabolic, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_parabolic_4_voice,
		                  SampleLanesToneCase<4, Kind::Parabolic, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_parabolic_4_sample,
		                  SampleLanesToneCase<4, Kind::Parabolic, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_parabolic_5_voice,
		                  SampleLanesToneCase<5, Kind::Parabolic, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_parabolic_5_sample,
		                  SampleLanesToneCase<5, Kind::Parabolic, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_parabolic_8_voice,
		                  SampleLanesToneCase<8, Kind::Parabolic, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_parabolic_8_sample,
		                  SampleLanesToneCase<8, Kind::Parabolic, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_table_1_voice, SampleLanesToneCase<1, Kind::Table, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_table_1_sample,
		                  SampleLanesToneCase<1, Kind::Table, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_table_2_voice, SampleLanesToneCase<2, Kind::Table, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_table_2_sample,
		                  SampleLanesToneCase<2, Kind::Table, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_table_3_voice, SampleLanesToneCase<3, Kind::Table, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_table_3_sample,
		                  SampleLanesToneCase<3, Kind::Table, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_table_4_voice, SampleLanesToneCase<4, Kind::Table, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_table_4_sample,
		                  SampleLanesToneCase<4, Kind::Table, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_table_5_voice, SampleLanesToneCase<5, Kind::Table, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_table_5_sample,
		                  SampleLanesToneCase<5, Kind::Table, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_table_8_voice, SampleLanesToneCase<8, Kind::Table, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_table_8_sample,
		                  SampleLanesToneCase<8, Kind::Table, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_crush_1_voice, SampleLanesToneCase<1, Kind::Crush, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_crush_1_sample,
		                  SampleLanesToneCase<1, Kind::Crush, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_crush_2_voice, SampleLanesToneCase<2, Kind::Crush, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_crush_2_sample,
		                  SampleLanesToneCase<2, Kind::Crush, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_crush_3_voice, SampleLanesToneCase<3, Kind::Crush, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_crush_3_sample,
		                  SampleLanesToneCase<3, Kind::Crush, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_crush_4_voice, SampleLanesToneCase<4, Kind::Crush, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_crush_4_sample,
		                  SampleLanesToneCase<4, Kind::Crush, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_crush_5_voice, SampleLanesToneCase<5, Kind::Crush, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_crush_5_sample,
		                  SampleLanesToneCase<5, Kind::Crush, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_crush_8_voice, SampleLanesToneCase<8, Kind::Crush, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_crush_8_sample,
		                  SampleLanesToneCase<8, Kind::Crush, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_drive_1_voice, SampleLanesToneCase<1, Kind::Drive, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_drive_1_sample,
		                  SampleLanesToneCase<1, Kind::Drive, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_drive_2_voice, SampleLanesToneCase<2, Kind::Drive, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_drive_2_sample,
		                  SampleLanesToneCase<2, Kind::Drive, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_drive_3_voice, SampleLanesToneCase<3, Kind::Drive, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_drive_3_sample,
		                  SampleLanesToneCase<3, Kind::Drive, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_drive_4_voice, SampleLanesToneCase<4, Kind::Drive, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_drive_4_sample,
		                  SampleLanesToneCase<4, Kind::Drive, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_drive_5_voice, SampleLanesToneCase<5, Kind::Drive, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_drive_5_sample,
		                  SampleLanesToneCase<5, Kind::Drive, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_drive_8_voice, SampleLanesToneCase<8, Kind::Drive, Layout::VoiceLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_drive_8_sample,
		                  SampleLanesToneCase<8, Kind::Drive, Layout::SampleLanes, true>{});
		DELUGE_BENCH_CASE(list, sl_cold_sweep, CacheSweepCase{});
		DELUGE_BENCH_CASE(list, sl_kernel_clip_mono,
		                  SampleLanesKernelCase<sample_lanes_settings::Clip, KernelPlacement::Mono>{});
		DELUGE_BENCH_CASE(list, sl_kernel_clip_lanes,
		                  SampleLanesKernelCase<sample_lanes_settings::Clip, KernelPlacement::SampleLanes>{});
		DELUGE_BENCH_CASE(list, sl_kernel_clip_poly,
		                  SampleLanesKernelCase<sample_lanes_settings::Clip, KernelPlacement::Poly>{});
		DELUGE_BENCH_CASE(list, sl_kernel_parabolic_mono,
		                  SampleLanesKernelCase<sample_lanes_settings::Parabolic, KernelPlacement::Mono>{});
		DELUGE_BENCH_CASE(list, sl_kernel_parabolic_lanes,
		                  SampleLanesKernelCase<sample_lanes_settings::Parabolic, KernelPlacement::SampleLanes>{});
		DELUGE_BENCH_CASE(list, sl_kernel_parabolic_poly,
		                  SampleLanesKernelCase<sample_lanes_settings::Parabolic, KernelPlacement::Poly>{});
		DELUGE_BENCH_CASE(list, sl_kernel_fold_mono,
		                  SampleLanesKernelCase<sample_lanes_settings::Fold, KernelPlacement::Mono>{});
		DELUGE_BENCH_CASE(list, sl_kernel_fold_lanes,
		                  SampleLanesKernelCase<sample_lanes_settings::Fold, KernelPlacement::SampleLanes>{});
		DELUGE_BENCH_CASE(list, sl_kernel_fold_poly,
		                  SampleLanesKernelCase<sample_lanes_settings::Fold, KernelPlacement::Poly>{});
		return list;
	}();
	return sample_lanes.cases();
}

/// @brief The layered-drum kernels list.
std::span<const Case> layered_drum_list() {
	static const auto layered_drum = [] {
		CaseArray<16> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fp_feedback_comb_mono, LayeredDrumResonatorCase<layered_drum_settings::Comb, 1>{});
		DELUGE_BENCH_CASE(list, fp_feedback_comb_poly4, LayeredDrumResonatorCase<layered_drum_settings::Comb, 4>{});
		DELUGE_BENCH_CASE(list, fp_saturating_loop_mono, LayeredDrumResonatorCase<layered_drum_settings::Loop, 1>{});
		DELUGE_BENCH_CASE(list, fp_saturating_loop_poly4, LayeredDrumResonatorCase<layered_drum_settings::Loop, 4>{});
		DELUGE_BENCH_CASE(list, fp_bore_mono, LayeredDrumResonatorCase<layered_drum_settings::Tube, 1>{});
		DELUGE_BENCH_CASE(list, fp_bore_poly4, LayeredDrumResonatorCase<layered_drum_settings::Tube, 4>{});
		DELUGE_BENCH_CASE(list, fp_tzfm_sine_mono, TzfmCase<dsp::fp::TzfmOscillator::Mode::SINE, 1>{});
		DELUGE_BENCH_CASE(list, fp_tzfm_sine_poly4, TzfmCase<dsp::fp::TzfmOscillator::Mode::SINE, 4>{});
		DELUGE_BENCH_CASE(list, fp_tzfm_saw_mono, TzfmCase<dsp::fp::TzfmOscillator::Mode::SAW, 1>{});
		DELUGE_BENCH_CASE(list, fp_tzfm_saw_poly4, TzfmCase<dsp::fp::TzfmOscillator::Mode::SAW, 4>{});
		DELUGE_BENCH_CASE(list, fp_random_slope_poly4, RandomSlopeCase{});
		DELUGE_BENCH_CASE(list, fp_chamberlin_svf_mono, ChamberlinCase<1>{});
		DELUGE_BENCH_CASE(list, fp_chamberlin_svf_poly4, ChamberlinCase<4>{});
		DELUGE_BENCH_CASE(list, fp_layered_drum_part_stage_poly4, PartStageCase{});
		DELUGE_BENCH_CASE(list, fp_envelope_offset_poly4, EnvelopeOffsetCase{});
		return list;
	}();
	return layered_drum.cases();
}

/// @brief The analog-drum kernels list.
std::span<const Case> analog_drum_list() {
	static const auto analog_drum = [] {
		CaseArray<13> list;
		DELUGE_BENCH_CASE(list, calibration_loop, CalibrationLoop{});
		DELUGE_BENCH_CASE(list, fixed_strike, StrikeCase{});
		DELUGE_BENCH_CASE(list, fixed_chamberlin_svf_band1, AnalogDrumSvfCase<1>{});
		DELUGE_BENCH_CASE(list, fixed_chamberlin_svf_high2_punch, AnalogDrumSvfCase<2>{});
		DELUGE_BENCH_CASE(list, fixed_square_cluster6, SquareClusterCase{});
		DELUGE_BENCH_CASE(list, fixed_leaky_integrator, LeakyIntegratorCase{});
		DELUGE_BENCH_CASE(list, fixed_expo_decay, ExpoDecayCase{});
		DELUGE_BENCH_CASE(list, analog_bass_drum, AnalogDrumCase<analog_drum::BassDrum>{});
		DELUGE_BENCH_CASE(list, analog_snare_drum, AnalogDrumCase<analog_drum::SnareDrum>{});
		DELUGE_BENCH_CASE(list, analog_hat, AnalogDrumCase<analog_drum::Hat>{});
		DELUGE_BENCH_CASE(list, analog_fm_drum, AnalogDrumCase<analog_drum::FmDrum>{});
		DELUGE_BENCH_CASE(list, analog_fm_drum_overdrive, AnalogDrumCase<analog_drum::FmDrum, 16384>{});
		DELUGE_BENCH_CASE(list, analog_fm_drum_noise, AnalogDrumCase<analog_drum::FmDrum, 49152>{});
		return list;
	}();
	return analog_drum.cases();
}

/// @brief The cases of @p L.
template <CaseList L>
std::span<const Case> list_cases() {
	if constexpr (L == CaseList::FLOAT_POOL_WARP) {
		return float_pool_warp_list();
	}
	else if constexpr (L == CaseList::FLOAT_INSTRUMENT) {
		return float_instrument_list();
	}
	else if constexpr (L == CaseList::FLOAT_POOL) {
		return float_pool_list();
	}
	else if constexpr (L == CaseList::FLOAT_WARP) {
		return float_warp_list();
	}
	else if constexpr (L == CaseList::FLOAT_WAVETABLE) {
		return float_wavetable_list();
	}
	else if constexpr (L == CaseList::FLOAT_VOICE) {
		return float_voice_list();
	}
	else if constexpr (L == CaseList::PHYSICAL) {
		return physical_list();
	}
	else if constexpr (L == CaseList::MACRO) {
		return macro_list();
	}
	else if constexpr (L == CaseList::FLOAT_POOL_STAGES) {
		return float_pool_stages_list();
	}
	else if constexpr (L == CaseList::LAYERED_DRUM) {
		return layered_drum_list();
	}
	else if constexpr (L == CaseList::SAMPLE_LANES) {
		return sample_lanes_list();
	}
	else if constexpr (L == CaseList::LOOK_AHEAD) {
		return look_ahead_list();
	}
	else if constexpr (L == CaseList::ANALOG_DRUM) {
		return analog_drum_list();
	}
	else if constexpr (L == CaseList::FLOAT_FILTERS) {
		return float_filters_list();
	}
	else if constexpr (L == CaseList::PITCH_SHIFT) {
		return pitch_shift_list();
	}
	else if constexpr (L == CaseList::VA_SHAPES) {
		return va_shapes_list();
	}
	else if constexpr (L == CaseList::MOD_MATRIX) {
		return mod_matrix_list();
	}
	else if constexpr (L == CaseList::FFT_FORWARD) {
		return fft_forward_list();
	}
	else if constexpr (L == CaseList::FFT_INVERSE) {
		return fft_inverse_list();
	}
	else if constexpr (L == CaseList::FX_CHAINS) {
		return fx_chains_list();
	}
	else if constexpr (L == CaseList::STUTTER) {
		return stutter_list();
	}
	else if constexpr (L == CaseList::REVERB) {
		return reverb_list();
	}
	else if constexpr (L == CaseList::DX7) {
		return dx7_list();
	}
	else if constexpr (L == CaseList::FM) {
		return fm_list();
	}
	else if constexpr (L == CaseList::WFM) {
		return wfm_list();
	}
	else if constexpr (L == CaseList::RESONATOR) {
		return resonator_list();
	}
	else if constexpr (L == CaseList::GRANULAR) {
		return granular_list();
	}
	else if constexpr (L == CaseList::MOD_FX) {
		return mod_fx_list();
	}
	else if constexpr (L == CaseList::COMPRESSOR) {
		return compressor_list();
	}
	else if constexpr (L == CaseList::FILTERS) {
		return filters_list();
	}
	else if constexpr (L == CaseList::DELAY) {
		return delay_list();
	}
	else if constexpr (L == CaseList::LANES) {
		return lanes_list();
	}
	else if constexpr (L == CaseList::CHAIN) {
		return chain_list();
	}
	else if constexpr (L == CaseList::MEMORY) {
		return memory_list();
	}
	else {
		return kernel_list();
	}
}

} // namespace

std::span<const Case> cases(CaseList list) {
#if defined(DELUGE_DSP_BENCH)
	// A bench image runs only its own list: building only that list's cases keeps the others' code out of on-chip
	// SRAM, which the image fills.
	return list == kBenchCaseList ? list_cases<kBenchCaseList>() : std::span<const Case>{};
#else
	switch (list) {
	case CaseList::DELAY:
		return list_cases<CaseList::DELAY>();
	case CaseList::LANES:
		return list_cases<CaseList::LANES>();
	case CaseList::CHAIN:
		return list_cases<CaseList::CHAIN>();
	case CaseList::FILTERS:
		return list_cases<CaseList::FILTERS>();
	case CaseList::COMPRESSOR:
		return list_cases<CaseList::COMPRESSOR>();
	case CaseList::MOD_FX:
		return list_cases<CaseList::MOD_FX>();
	case CaseList::GRANULAR:
		return list_cases<CaseList::GRANULAR>();
	case CaseList::STUTTER:
		return list_cases<CaseList::STUTTER>();
	case CaseList::PITCH_SHIFT:
		return list_cases<CaseList::PITCH_SHIFT>();
	case CaseList::REVERB:
		return list_cases<CaseList::REVERB>();
	case CaseList::DX7:
		return list_cases<CaseList::DX7>();
	case CaseList::FM:
		return list_cases<CaseList::FM>();
	case CaseList::FX_CHAINS:
		return list_cases<CaseList::FX_CHAINS>();
	case CaseList::FFT_FORWARD:
		return list_cases<CaseList::FFT_FORWARD>();
	case CaseList::MOD_MATRIX:
		return list_cases<CaseList::MOD_MATRIX>();
	case CaseList::FFT_INVERSE:
		return list_cases<CaseList::FFT_INVERSE>();
	case CaseList::VA_SHAPES:
		return list_cases<CaseList::VA_SHAPES>();
	case CaseList::FLOAT_VOICE:
		return list_cases<CaseList::FLOAT_VOICE>();
	case CaseList::FLOAT_WARP:
		return list_cases<CaseList::FLOAT_WARP>();
	case CaseList::FLOAT_WAVETABLE:
		return list_cases<CaseList::FLOAT_WAVETABLE>();
	case CaseList::FLOAT_POOL:
		return list_cases<CaseList::FLOAT_POOL>();
	case CaseList::FLOAT_POOL_WARP:
		return list_cases<CaseList::FLOAT_POOL_WARP>();
	case CaseList::FLOAT_INSTRUMENT:
		return list_cases<CaseList::FLOAT_INSTRUMENT>();
	case CaseList::FLOAT_FILTERS:
		return list_cases<CaseList::FLOAT_FILTERS>();
	case CaseList::PHYSICAL:
		return list_cases<CaseList::PHYSICAL>();
	case CaseList::MACRO:
		return list_cases<CaseList::MACRO>();
	case CaseList::FLOAT_POOL_STAGES:
		return list_cases<CaseList::FLOAT_POOL_STAGES>();
	case CaseList::LAYERED_DRUM:
		return list_cases<CaseList::LAYERED_DRUM>();
	case CaseList::ANALOG_DRUM:
		return list_cases<CaseList::ANALOG_DRUM>();
	case CaseList::WFM:
		return list_cases<CaseList::WFM>();
	case CaseList::RESONATOR:
		return list_cases<CaseList::RESONATOR>();
	case CaseList::SAMPLE_LANES:
		return list_cases<CaseList::SAMPLE_LANES>();
	case CaseList::LOOK_AHEAD:
		return list_cases<CaseList::LOOK_AHEAD>();
	case CaseList::MEMORY:
		return list_cases<CaseList::MEMORY>();
	case CaseList::KERNELS:
		break;
	}
	return list_cases<CaseList::KERNELS>();
#endif
}

} // namespace deluge::bench
