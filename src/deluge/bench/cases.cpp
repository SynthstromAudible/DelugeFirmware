#include "bench/cases.h"

#include "dsp/fixed/bandlimited/saw.h"
#include "dsp/fixed/bandlimited/square.h"
#include "dsp/fixed/curves/param_curve.h"
#include "dsp/fixed/noise/noise.h"
#include "dsp/fixed/sync/synced_oscillator.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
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
	vca_ = dsp::fixed::Amplitude{kRamp};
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

dsp::fixed::PulseOscillator PulseCase::make() {
	// The voice picks a pulse's band for 0.6 times the note's increment.
	const auto band_select = static_cast<uint32_t>(uint64_t{kA4Increment} * 3 / 5);
	return dsp::fixed::PulseOscillator{dsp::fixed::square_bandlimited_table().select(band_select), dsp::UQ<32>{},
	                                   kIncrement, kPhaseOffset};
}

void PulseCase::setup(std::size_t n) {
	spans_ = spans(n);
	pulse_ = make();
}

void PulseCase::block(std::size_t /*n*/) {
	pulse_.render_block(spans_.out);
}

dsp::fixed::BandLimitedTableOscillator BandLimitedTableCase::make() {
	return dsp::fixed::BandLimitedTableOscillator{dsp::fixed::saw_bandlimited_table(), dsp::UQ<32>{}, kIncrement};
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
	const dsp::fixed::PulseOscillator pulse{dsp::fixed::square_bandlimited_table().select(kBandSelect), phase,
	                                        kIncrement, kPhaseOffset};
	dsp::fixed::SyncedOscillator synced{pulse, phase, kIncrement,
	                                    dsp::fixed::Resetter{master_.phase(), master_.increment()}, dsp::UQ<32>{}};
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

CaseSet& case_set() {
	static CaseSet set;
	return set;
}

namespace {

/// @brief The kernels list.
std::span<const Case> kernel_list(CaseSet& s) {
	static const std::array kernels{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("amplitude", s.amplitude),
	    make_case("crude_amplitude", s.crude_amplitude),
	    make_case("pulse", s.pulse),
	    make_case("band_limited_table", s.band_limited_table),
	    make_case("crude_saw", s.crude_saw),
	    make_case("crude_square", s.crude_square),
	    make_case("crude_triangle", s.crude_triangle),
	    make_case("synced_pulse", s.synced_pulse),
	    make_case("wavetable", s.wavetable),
	    make_case("mono_gain", s.mono_gain),
	    make_case("mono_vec_gain", s.mono_vec_gain),
	    make_case("stereo_gain", s.stereo_gain),
	    make_case("duck_envelope", s.duck_envelope),
	    make_case("shift_tracker", s.shift_tracker),
	    make_case("one_pole_lp", s.one_pole_lp),
	    make_case("one_pole_ap", s.one_pole_ap),
	    make_case("antialiased_tanh", s.antialiased_tanh),
	    make_case("tanh3", s.tanh3),
	    make_case("dry_wet_blend", s.dry_wet_blend),
	    make_case("release_rate", s.release_rate),
	    make_case("supersaw", s.supersaw),
	    make_case("sample_interpolate", s.sample_interpolate),
	};
	return kernels;
}

/// @brief The lanes list.
std::span<const Case> lanes_list(CaseSet& s) {
	static const std::array lanes{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("one_pole_lp", s.one_pole_lp),
	    make_case("one_pole_x2", s.one_pole_x2),
	    make_case("one_pole_x4", s.one_pole_x4),
	    make_case("shift_tracker", s.shift_tracker),
	    make_case("shift_tracker_x4", s.shift_tracker_x4),
	    make_case("shift_tracker_x8", s.shift_tracker_x8),
	    make_case("antialiased_tanh", s.antialiased_tanh),
	    make_case("stereo_antialiased_tanh", s.stereo_antialiased_tanh),
	    make_case("mono_gain", s.mono_gain),
	    make_case("stereo_gain", s.stereo_gain),
	};
	return lanes;
}

/// @brief The chain list.
std::span<const Case> chain_list(CaseSet& s) {
	static const std::array chain{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("delay_feedback_legacy_analog", s.delay_feedback_legacy_analog),
	    make_case("delay_feedback_passes_analog", s.delay_feedback_passes_analog),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_passes_digital", s.delay_feedback_passes_digital),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	    make_case("delay_feedback_chain_digital_out_of_place", s.delay_feedback_chain_digital_out_of_place),
	    make_case("tanh3", s.tanh3),
	    make_case("one_pole_lp", s.one_pole_lp),
	    make_case("shift_tracker", s.shift_tracker),
	    make_case("chain3_passes", s.chain3_passes),
	    make_case("chain3_fused", s.chain3_fused),
	};
	return chain;
}

/// @brief The delay list.
std::span<const Case> delay_list(CaseSet& s) {
	static const std::array delay{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("delay_whole_native_straight_digital", s.delay_whole_native_straight_digital),
	    make_case("delay_whole_native_straight_analog", s.delay_whole_native_straight_analog),
	    make_case("delay_whole_native_cross_digital", s.delay_whole_native_cross_digital),
	    make_case("delay_whole_native_cross_analog", s.delay_whole_native_cross_analog),
	    make_case("delay_whole_res_lo_straight_digital", s.delay_whole_res_lo_straight_digital),
	    make_case("delay_whole_res_lo_straight_analog", s.delay_whole_res_lo_straight_analog),
	    make_case("delay_whole_res_lo_cross_digital", s.delay_whole_res_lo_cross_digital),
	    make_case("delay_whole_res_lo_cross_analog", s.delay_whole_res_lo_cross_analog),
	    make_case("delay_whole_res_hi_straight_digital", s.delay_whole_res_hi_straight_digital),
	    make_case("delay_whole_res_hi_straight_analog", s.delay_whole_res_hi_straight_analog),
	    make_case("delay_whole_res_hi_cross_digital", s.delay_whole_res_hi_cross_digital),
	    make_case("delay_whole_res_hi_cross_analog", s.delay_whole_res_hi_cross_analog),
	    make_case("delay_whole_growing", s.delay_whole_growing),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return delay;
}

/// @brief The filters list.
std::span<const Case> filters_list(CaseSet& s) {
	static const std::array filters{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("filter_lp12_mono", s.filter_lp12_mono),
	    make_case("filter_lp12_stereo", s.filter_lp12_stereo),
	    make_case("filter_lp24_mono", s.filter_lp24_mono),
	    make_case("filter_lp24_stereo", s.filter_lp24_stereo),
	    make_case("filter_lpdrive_mono", s.filter_lpdrive_mono),
	    make_case("filter_lpdrive_stereo", s.filter_lpdrive_stereo),
	    make_case("filter_lpdrive_os_mono", s.filter_lpdrive_os_mono),
	    make_case("filter_lpdrive_os_stereo", s.filter_lpdrive_os_stereo),
	    make_case("filter_hp_mono", s.filter_hp_mono),
	    make_case("filter_hp_stereo", s.filter_hp_stereo),
	    make_case("filter_lp12_resonant_mono", s.filter_lp12_resonant_mono),
	    make_case("filter_lp12_resonant_stereo", s.filter_lp12_resonant_stereo),
	    make_case("filter_lp24_resonant_mono", s.filter_lp24_resonant_mono),
	    make_case("filter_lp24_resonant_stereo", s.filter_lp24_resonant_stereo),
	    make_case("filter_lpdrive_resonant_mono", s.filter_lpdrive_resonant_mono),
	    make_case("filter_lpdrive_resonant_stereo", s.filter_lpdrive_resonant_stereo),
	    make_case("filter_lp12_unresonant_mono", s.filter_lp12_unresonant_mono),
	    make_case("filter_lp12_unresonant_stereo", s.filter_lp12_unresonant_stereo),
	    make_case("filter_lp24_unresonant_mono", s.filter_lp24_unresonant_mono),
	    make_case("filter_lp24_unresonant_stereo", s.filter_lp24_unresonant_stereo),
	    make_case("filter_lpdrive_unresonant_mono", s.filter_lpdrive_unresonant_mono),
	    make_case("filter_lpdrive_unresonant_stereo", s.filter_lpdrive_unresonant_stereo),
	    make_case("filter_hp_morph_mono", s.filter_hp_morph_mono),
	    make_case("filter_hp_morph_stereo", s.filter_hp_morph_stereo),
	    make_case("filter_svf_band_mono", s.filter_svf_band_mono),
	    make_case("filter_svf_band_stereo", s.filter_svf_band_stereo),
	    make_case("filter_svf_notch_mono", s.filter_svf_notch_mono),
	    make_case("filter_svf_notch_stereo", s.filter_svf_notch_stereo),
	    make_case("filterset_hl_stereo", s.filterset_hl_stereo),
	    make_case("filterset_lh_stereo", s.filterset_lh_stereo),
	    make_case("filterset_par_stereo", s.filterset_par_stereo),
	    make_case("filter_lp24_fading_stereo", s.filter_lp24_fading_stereo),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return filters;
}

/// @brief The compressor list.
std::span<const Case> compressor_list(CaseSet& s) {
	static const std::array compressor{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("compressor_wet_render", s.compressor_wet_render),
	    make_case("compressor_wet_neutral", s.compressor_wet_neutral),
	    make_case("compressor_blend_render", s.compressor_blend_render),
	    make_case("compressor_blend_neutral", s.compressor_blend_neutral),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return compressor;
}

/// @brief The mod FX list.
std::span<const Case> mod_fx_list(CaseSet& s) {
	static const std::array mod_fx{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("mod_fx_chorus_stereo", s.mod_fx_chorus_stereo),
	    make_case("mod_fx_chorus_mono", s.mod_fx_chorus_mono),
	    make_case("mod_fx_chorus_stereo_stereo", s.mod_fx_chorus_stereo_stereo),
	    make_case("mod_fx_chorus_stereo_mono", s.mod_fx_chorus_stereo_mono),
	    make_case("mod_fx_dimension_stereo", s.mod_fx_dimension_stereo),
	    make_case("mod_fx_dimension_mono", s.mod_fx_dimension_mono),
	    make_case("mod_fx_flanger_stereo", s.mod_fx_flanger_stereo),
	    make_case("mod_fx_flanger_mono", s.mod_fx_flanger_mono),
	    make_case("mod_fx_warble_stereo", s.mod_fx_warble_stereo),
	    make_case("mod_fx_warble_mono", s.mod_fx_warble_mono),
	    make_case("mod_fx_phaser", s.mod_fx_phaser),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return mod_fx;
}

/// @brief The granular list.
std::span<const Case> granular_list(CaseSet& s) {
	static const std::array granular{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("granular_sparse_unison", s.granular_sparse_unison),
	    make_case("granular_sparse_random", s.granular_sparse_random),
	    make_case("granular_dense_unison", s.granular_dense_unison),
	    make_case("granular_dense_random", s.granular_dense_random),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return granular;
}

/// @brief The stutter list.
std::span<const Case> stutter_list(CaseSet& s) {
	static const std::array stutter{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("stutter_record_native", s.stutter_record_native),
	    make_case("stutter_record_resampled", s.stutter_record_resampled),
	    make_case("stutter_play_native", s.stutter_play_native),
	    make_case("stutter_play_resampled", s.stutter_play_resampled),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return stutter;
}

/// @brief The reverb list.
std::span<const Case> reverb_list(CaseSet& s) {
	static const std::array reverb{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("reverb_freeverb", s.reverb_freeverb),
	    make_case("reverb_mutable", s.reverb_mutable),
	    make_case("reverb_digital", s.reverb_digital),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return reverb;
}

/// @brief The DX7 list.
std::span<const Case> dx7_list(CaseSet& s) {
	static const std::array dx7{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("dx7_modern_alg1", s.dx7_modern_alg1),
	    make_case("dx7_modern_alg32", s.dx7_modern_alg32),
	    make_case("dx7_mki_alg1_fb", s.dx7_mki_alg1_fb),
	    make_case("dx7_mki_alg4_fb3", s.dx7_mki_alg4_fb3),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return dx7;
}

/// @brief The effect chain list.
std::span<const Case> fx_chains_list(CaseSet& s) {
	static const std::array fx_chains{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("fx_chain_sound", s.fx_chain_sound),
	    make_case("fx_chain_sound_reference", s.fx_chain_sound_reference),
	    make_case("fx_chain_clip", s.fx_chain_clip),
	    make_case("fx_chain_clip_reference", s.fx_chain_clip_reference),
	    make_case("fx_chain_master", s.fx_chain_master),
	    make_case("fx_chain_master_reference", s.fx_chain_master_reference),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return fx_chains;
}

/// @brief The FFT forward list.
std::span<const Case> fft_forward_list(CaseSet& s) {
	static const std::array fft_forward{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("fft_fwd_16", s.fft_fwd_16),
	    make_case("fft_fwd_32", s.fft_fwd_32),
	    make_case("fft_fwd_64", s.fft_fwd_64),
	    make_case("fft_fwd_128", s.fft_fwd_128),
	    make_case("fft_fwd_256", s.fft_fwd_256),
	    make_case("fft_fwd_512", s.fft_fwd_512),
	    make_case("fft_fwd_1024", s.fft_fwd_1024),
	    make_case("fft_fwd_2048", s.fft_fwd_2048),
	    make_case("fft_fwd_4096", s.fft_fwd_4096),
	    make_case("fft_fwd_8192", s.fft_fwd_8192),
	};
	return fft_forward;
}

/// @brief The FFT inverse list.
std::span<const Case> fft_inverse_list(CaseSet& s) {
	static const std::array fft_inverse{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("fft_inv_8", s.fft_inv_8),
	    make_case("fft_inv_16", s.fft_inv_16),
	    make_case("fft_inv_32", s.fft_inv_32),
	    make_case("fft_inv_64", s.fft_inv_64),
	    make_case("fft_inv_128", s.fft_inv_128),
	    make_case("fft_inv_256", s.fft_inv_256),
	    make_case("fft_inv_512", s.fft_inv_512),
	    make_case("fft_inv_1024", s.fft_inv_1024),
	    make_case("fft_inv_2048", s.fft_inv_2048),
	    make_case("fft_inv_4096", s.fft_inv_4096),
	    make_case("fft_inv_8192", s.fft_inv_8192),
	};
	return fft_inverse;
}

/// @brief The mod-matrix list.
std::span<const Case> mod_matrix_list(CaseSet& s) {
	static const std::array mod_matrix{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("matrix_q31_typical", s.matrix_q31_typical),
	    make_case("matrix_q31_all", s.matrix_q31_all),
	    make_case("matrix_q31_initial", s.matrix_q31_initial),
	    make_case("envelope_attack", s.envelope_attack),
	    make_case("envelope_decay", s.envelope_decay),
	    make_case("envelope_sustain", s.envelope_sustain),
	    make_case("envelope_release", s.envelope_release),
	    make_case("envelope_hold", s.envelope_hold),
	    make_case("envelope_slew", s.envelope_slew),
	    make_case("envelope_decay_x64", s.envelope_decay_x64),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return mod_matrix;
}

/// @brief The virtual-analog shapes list.
std::span<const Case> va_shapes_list(CaseSet& s) {
	static const std::array va_shapes{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("va_saw_crude", s.va_saw_crude),
	    make_case("va_saw_crude_sync", s.va_saw_crude_sync),
	    make_case("va_square_crude_sync", s.va_square_crude_sync),
	    make_case("va_triangle_crude_sync", s.va_triangle_crude_sync),
	    make_case("va_saw_sync", s.va_saw_sync),
	    make_case("va_analog_saw_sync", s.va_analog_saw_sync),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return va_shapes;
}

/// @brief The pitch shift list.
std::span<const Case> pitch_shift_list(CaseSet& s) {
	static const std::array pitch_shift{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("sample_read_sinc_mono", s.sample_read_sinc_mono),
	    make_case("sample_read_sinc_stereo", s.sample_read_sinc_stereo),
	    make_case("sample_read_linear_mono", s.sample_read_linear_mono),
	    make_case("sample_read_linear_stereo", s.sample_read_linear_stereo),
	    make_case("sample_read_sinc_stereo16", s.sample_read_sinc_stereo16),
	    make_case("sample_read_sinc_stereo24", s.sample_read_sinc_stereo24),
	    make_case("sample_read_sinc_mono16", s.sample_read_sinc_mono16),
	    make_case("sample_read_sinc_reverse16", s.sample_read_sinc_reverse16),
	    make_case("sample_read_sinc_up4", s.sample_read_sinc_up4),
	    make_case("sample_read_sinc_condense16", s.sample_read_sinc_condense16),
	    make_case("sample_read_native_mono16", s.sample_read_native_mono16),
	    make_case("sample_read_native_stereo16", s.sample_read_native_stereo16),
	    make_case("sample_read_native_stereo24", s.sample_read_native_stereo24),
	    make_case("sample_read_native_condense16", s.sample_read_native_condense16),
	    make_case("stretch_voice_pitched", s.stretch_voice_pitched),
	    make_case("stretch_voice_unpitched", s.stretch_voice_unpitched),
	    make_case("pitch_shift_up7", s.pitch_shift_up7),
	    make_case("pitch_shift_down12", s.pitch_shift_down12),
	    make_case("pitch_shift_stereo_up7", s.pitch_shift_stereo_up7),
	    make_case("pitch_shift_perc_up7", s.pitch_shift_perc_up7),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return pitch_shift;
}

/// @brief The float filters list.
std::span<const Case> float_filters_list(CaseSet& s) {
	static const std::array float_filters{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("fp_one_pole_mono", s.fp_one_pole_mono),
	    make_case("fp_one_pole_poly2", s.fp_one_pole_poly2),
	    make_case("fp_one_pole_poly4", s.fp_one_pole_poly4),
	    make_case("fp_one_pole_linked2", s.fp_one_pole_linked2),
	    make_case("fp_smoother_mono", s.fp_smoother_mono),
	    make_case("fp_smoother_poly4", s.fp_smoother_poly4),
	    make_case("fp_svf_mono", s.fp_svf_mono),
	    make_case("fp_svf_poly2", s.fp_svf_poly2),
	    make_case("fp_svf_poly4", s.fp_svf_poly4),
	    make_case("fp_svf_linked2", s.fp_svf_linked2),
	    make_case("fp_svf_bank4_sum", s.fp_svf_bank4_sum),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return float_filters;
}

/// @brief The float voice list.
std::span<const Case> float_voice_list(CaseSet& s) {
	static const std::array float_voice{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("fp_blep_saw_mono", s.fp_blep_saw_mono),
	    make_case("fp_blep_saw_poly2", s.fp_blep_saw_poly2),
	    make_case("fp_blep_saw_poly4", s.fp_blep_saw_poly4),
	    make_case("fp_table_saw_mono", s.fp_table_saw_mono),
	    make_case("fp_table_saw_poly2", s.fp_table_saw_poly2),
	    make_case("fp_table_saw_poly4", s.fp_table_saw_poly4),
	    make_case("fp_envelope_mono", s.fp_envelope_mono),
	    make_case("fp_envelope_poly4", s.fp_envelope_poly4),
	    make_case("fp_envelope_sustain_poly4", s.fp_envelope_sustain_poly4),
	    make_case("fp_envelope_fade_poly4", s.fp_envelope_fade_poly4),
	    make_case("fp_voice_blep_mono", s.fp_voice_blep_mono),
	    make_case("fp_voice_blep_poly2", s.fp_voice_blep_poly2),
	    make_case("fp_voice_blep_poly4", s.fp_voice_blep_poly4),
	    make_case("fp_voice_blep_sustain_mono", s.fp_voice_blep_sustain_mono),
	    make_case("fp_voice_blep_sustain_poly4", s.fp_voice_blep_sustain_poly4),
	    make_case("fp_voice_blep_linked2", s.fp_voice_blep_linked2),
	    make_case("fp_voice_table_poly4", s.fp_voice_table_poly4),
	    make_case("fp_ladder_clean_mono", s.fp_ladder_clean_mono),
	    make_case("fp_ladder_clean_poly4", s.fp_ladder_clean_poly4),
	    make_case("fp_ladder_drive_mono", s.fp_ladder_drive_mono),
	    make_case("fp_ladder_drive_poly4", s.fp_ladder_drive_poly4),
	    make_case("fp_voice_ladder_mono", s.fp_voice_ladder_mono),
	    make_case("fp_voice_ladder_poly4", s.fp_voice_ladder_poly4),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return float_voice;
}

/// @brief The float warp list.
std::span<const Case> float_warp_list(CaseSet& s) {
	static const std::array float_warp{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("fp_table_saw_poly4", s.fp_table_saw_poly4),
	    make_case("fp_warp_dry_x1_poly4", s.fp_warp_dry_x1_poly4),
	    make_case("fp_warp_dry_x2_poly4", s.fp_warp_dry_x2_poly4),
	    make_case("fp_warp_pm_poly4", s.fp_warp_pm_poly4),
	    make_case("fp_warp_pm_feedback_poly4", s.fp_warp_pm_feedback_poly4),
	    make_case("fp_warp_fm_linear_poly4", s.fp_warp_fm_linear_poly4),
	    make_case("fp_warp_sync_hard_poly4", s.fp_warp_sync_hard_poly4),
	    make_case("fp_warp_squeeze_poly4", s.fp_warp_squeeze_poly4),
	    make_case("fp_warp_harmonic_poly4", s.fp_warp_harmonic_poly4),
	    make_case("fp_warp_fold_poly4", s.fp_warp_fold_poly4),
	    make_case("fp_warp_two_slots_poly4", s.fp_warp_two_slots_poly4),
	    make_case("fp_warp_pm_mono", s.fp_warp_pm_mono),
	    make_case("fp_halfband_poly4", s.fp_halfband_poly4),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return float_warp;
}

/// @brief The float pool list.
std::span<const Case> float_pool_list(CaseSet& s) {
	static const std::array float_pool{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("fp_voice_blep_sustain_mono", s.fp_voice_blep_sustain_mono),
	    make_case("fp_voice_blep_sustain_poly4", s.fp_voice_blep_sustain_poly4),
	    make_case("fp_pool_blep_1", s.fp_pool_blep_1),
	    make_case("fp_pool_blep_2", s.fp_pool_blep_2),
	    make_case("fp_pool_blep_3", s.fp_pool_blep_3),
	    make_case("fp_pool_blep_4", s.fp_pool_blep_4),
	    make_case("fp_pool_blep_5", s.fp_pool_blep_5),
	    make_case("fp_pool_blep_8", s.fp_pool_blep_8),
	    make_case("fp_pool_blep_churn", s.fp_pool_blep_churn),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return float_pool;
}

/// @brief The float pool warp list.
std::span<const Case> float_pool_warp_list(CaseSet& s) {
	static const std::array float_pool_warp{
	    make_case("calibration_loop", s.calibration_loop),
	    make_case("fp_pool_warp_1", s.fp_pool_warp_1),
	    make_case("fp_pool_warp_2", s.fp_pool_warp_2),
	    make_case("fp_pool_warp_4", s.fp_pool_warp_4),
	    make_case("fp_pool_warp_dire_4", s.fp_pool_warp_dire_4),
	    make_case("delay_feedback_chain_analog", s.delay_feedback_chain_analog),
	    make_case("delay_feedback_chain_digital", s.delay_feedback_chain_digital),
	};
	return float_pool_warp;
}

/// @brief The cases of @p L.
template <CaseList L>
std::span<const Case> list_cases(CaseSet& s) {
	if constexpr (L == CaseList::FLOAT_POOL_WARP) {
		return float_pool_warp_list(s);
	}
	else if constexpr (L == CaseList::FLOAT_POOL) {
		return float_pool_list(s);
	}
	else if constexpr (L == CaseList::FLOAT_WARP) {
		return float_warp_list(s);
	}
	else if constexpr (L == CaseList::FLOAT_VOICE) {
		return float_voice_list(s);
	}
	else if constexpr (L == CaseList::FLOAT_FILTERS) {
		return float_filters_list(s);
	}
	else if constexpr (L == CaseList::PITCH_SHIFT) {
		return pitch_shift_list(s);
	}
	else if constexpr (L == CaseList::VA_SHAPES) {
		return va_shapes_list(s);
	}
	else if constexpr (L == CaseList::MOD_MATRIX) {
		return mod_matrix_list(s);
	}
	else if constexpr (L == CaseList::FFT_FORWARD) {
		return fft_forward_list(s);
	}
	else if constexpr (L == CaseList::FFT_INVERSE) {
		return fft_inverse_list(s);
	}
	else if constexpr (L == CaseList::FX_CHAINS) {
		return fx_chains_list(s);
	}
	else if constexpr (L == CaseList::STUTTER) {
		return stutter_list(s);
	}
	else if constexpr (L == CaseList::REVERB) {
		return reverb_list(s);
	}
	else if constexpr (L == CaseList::DX7) {
		return dx7_list(s);
	}
	else if constexpr (L == CaseList::GRANULAR) {
		return granular_list(s);
	}
	else if constexpr (L == CaseList::MOD_FX) {
		return mod_fx_list(s);
	}
	else if constexpr (L == CaseList::COMPRESSOR) {
		return compressor_list(s);
	}
	else if constexpr (L == CaseList::FILTERS) {
		return filters_list(s);
	}
	else if constexpr (L == CaseList::DELAY) {
		return delay_list(s);
	}
	else if constexpr (L == CaseList::LANES) {
		return lanes_list(s);
	}
	else if constexpr (L == CaseList::CHAIN) {
		return chain_list(s);
	}
	else {
		return kernel_list(s);
	}
}

} // namespace

std::span<const Case> cases(CaseList list) {
	CaseSet& s = case_set();
#if defined(DELUGE_DSP_BENCH)
	// A bench image runs only its own list: building only that list's cases keeps the others' code out of on-chip
	// SRAM, which the image fills.
	return list == kBenchCaseList ? list_cases<kBenchCaseList>(s) : std::span<const Case>{};
#else
	switch (list) {
	case CaseList::DELAY:
		return list_cases<CaseList::DELAY>(s);
	case CaseList::LANES:
		return list_cases<CaseList::LANES>(s);
	case CaseList::CHAIN:
		return list_cases<CaseList::CHAIN>(s);
	case CaseList::FILTERS:
		return list_cases<CaseList::FILTERS>(s);
	case CaseList::COMPRESSOR:
		return list_cases<CaseList::COMPRESSOR>(s);
	case CaseList::MOD_FX:
		return list_cases<CaseList::MOD_FX>(s);
	case CaseList::GRANULAR:
		return list_cases<CaseList::GRANULAR>(s);
	case CaseList::STUTTER:
		return list_cases<CaseList::STUTTER>(s);
	case CaseList::PITCH_SHIFT:
		return list_cases<CaseList::PITCH_SHIFT>(s);
	case CaseList::REVERB:
		return list_cases<CaseList::REVERB>(s);
	case CaseList::DX7:
		return list_cases<CaseList::DX7>(s);
	case CaseList::FX_CHAINS:
		return list_cases<CaseList::FX_CHAINS>(s);
	case CaseList::FFT_FORWARD:
		return list_cases<CaseList::FFT_FORWARD>(s);
	case CaseList::MOD_MATRIX:
		return list_cases<CaseList::MOD_MATRIX>(s);
	case CaseList::FFT_INVERSE:
		return list_cases<CaseList::FFT_INVERSE>(s);
	case CaseList::VA_SHAPES:
		return list_cases<CaseList::VA_SHAPES>(s);
	case CaseList::FLOAT_VOICE:
		return list_cases<CaseList::FLOAT_VOICE>(s);
	case CaseList::FLOAT_WARP:
		return list_cases<CaseList::FLOAT_WARP>(s);
	case CaseList::FLOAT_POOL:
		return list_cases<CaseList::FLOAT_POOL>(s);
	case CaseList::FLOAT_POOL_WARP:
		return list_cases<CaseList::FLOAT_POOL_WARP>(s);
	case CaseList::FLOAT_FILTERS:
		return list_cases<CaseList::FLOAT_FILTERS>(s);
	case CaseList::KERNELS:
		break;
	}
	return list_cases<CaseList::KERNELS>(s);
#endif
}

} // namespace deluge::bench
