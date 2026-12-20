#include "bench/cases.h"
#include "bench/counters.h"
#include "bench/reference_impulse_response.h"
#include "bench/runner.h"
#include "dsp/core/buffer_view.h"
#include "dsp/core/chain.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/kernel.h"
#include "dsp/core/phasor.h"
#include "dsp/core/sample.h"
#include "dsp/fixed/delay/delay_processor.h"
#include "dsp/fixed/delay/delay_tape.h"
#include "dsp/fixed/delay/feedback_shaper.h"
#include "dsp/fixed/dynamics/duck_envelope.h"
#include "dsp/fixed/dynamics/rms_feedback_compressor.h"
#include "dsp/fixed/filter/fade_in.h"
#include "dsp/fixed/filter/filter_modes.h"
#include "dsp/fixed/filter/filter_set.h"
#include "dsp/fixed/filter/one_pole.h"
#include "dsp/fixed/filter/shift_tracker.h"
#include "dsp/fixed/mix/dry_wet.h"
#include "dsp/fixed/noise/congruential_step.h"
#include "dsp/fixed/shaping/antialiased_tanh.h"
#include "dsp/fixed/shaping/tanh.h"
#include "unit/dsp/raw_words.h"
#include "util/synth_noise.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "unit/dsp/raw_frame.h"
#include "unit/dsp/raw_shaping.h"

#include "support/matchers/address_of.h"
#include "support/printers/fixed_point_printer.h"

#include <cppspec.hpp>

using namespace deluge::bench;
using deluge::test::matchers::address_of;
namespace dsp = deluge::dsp;

namespace deluge::dsp::fixed {
/// A duck stage, printed by name, so a failing comparison shows it.
std::ostream& operator<<(std::ostream& out, DuckEnvelope::Stage stage) {
	switch (stage) {
	case DuckEnvelope::Stage::OFF:
		return out << "OFF";
	case DuckEnvelope::Stage::ATTACK:
		return out << "ATTACK";
	case DuckEnvelope::Stage::RELEASE:
		return out << "RELEASE";
	}
	return out;
}

/// The shift tracker case's mode, printed by name, so a failing comparison shows it.
std::ostream& operator<<(std::ostream& out, ShiftTracker<11>::Mode mode) {
	switch (mode) {
	case ShiftTracker<11>::Mode::TRACK:
		return out << "TRACK";
	case ShiftTracker<11>::Mode::REMOVE:
		return out << "REMOVE";
	}
	return out;
}

/// A one-pole case's mode, printed by name, so a failing comparison shows it.
std::ostream& operator<<(std::ostream& out, OnePole::Mode mode) {
	switch (mode) {
	case OnePole::Mode::LOW_PASS:
		return out << "LOW_PASS";
	case OnePole::Mode::HIGH_PASS:
		return out << "HIGH_PASS";
	case OnePole::Mode::ALL_PASS:
		return out << "ALL_PASS";
	}
	return out;
}

/// The delay feedback cases' shaper mode, printed by name, so a failing comparison shows it.
std::ostream& operator<<(std::ostream& out, FeedbackShaper::Mode mode) {
	switch (mode) {
	case FeedbackShaper::Mode::ANALOG:
		return out << "ANALOG";
	case FeedbackShaper::Mode::DIGITAL:
		return out << "DIGITAL";
	}
	return out;
}

/// A dry/wet blend case's mode, printed by name, so a failing comparison shows it.
std::ostream& operator<<(std::ostream& out, DryWetBlend::Mode mode) {
	switch (mode) {
	case DryWetBlend::Mode::BLEND:
		return out << "BLEND";
	case DryWetBlend::Mode::FULL_WET:
		return out << "FULL_WET";
	}
	return out;
}
} // namespace deluge::dsp::fixed

namespace {

/// @brief The shared blocks' words, as the raw references read them.
std::span<const int32_t, kMaxBlock> raw_input_a() {
	return deluge::dsp::raw_view(input_a());
}
std::span<const int32_t, kMaxBlock> raw_input_b() {
	return deluge::dsp::raw_view(input_b());
}
std::span<const int32_t, kMaxBlock> raw_output() {
	return deluge::dsp::raw_view(output());
}
std::span<const int32_t, kMaxBlock * kMaxLanes> raw_lanes_input() {
	return deluge::dsp::raw_view(lanes_input());
}
std::span<const int32_t, kMaxBlock * kMaxLanes> raw_lanes_output() {
	return deluge::dsp::raw_view(lanes_output());
}

/// The anti-aliased tanh at drive 3 stepped by hand from silence, one sample at a time.
struct HandTanh {
	dsp::fixed::AntialiasedTanh::State state{}; ///< The curve's last position.
	/// @brief One sample through the curve.
	int32_t render(int32_t x) {
		using dsp::fixed::AntialiasedTanh;
		return AntialiasedTanh::step(AntialiasedTanh::coefficients({.drive = 3}), dsp::EmptyBlock{}, state,
		                             dsp::Q<31>::from_raw(x))
		    .raw();
	}
	/// @brief The position the next sample is interpolated against.
	[[nodiscard]] uint32_t previous() const { return state.position; }
};

/// Every line the runner emitted, in order.
std::vector<std::string> lines;

void capture(std::string_view line) {
	lines.emplace_back(line);
}

/// A counter bank whose first reading after each start() is 2^32 - 1 in every counter, so every timed delta that is
/// not zero wraps through zero.
///
/// Each read() costs `read_cost`, as a real counter read costs cycles; each fake block charges its own cost with
/// charge(). The runner's calibration therefore measures exactly one read_cost, which it must subtract.
///
/// The second read since reset() also charges `cold_cost`, once: the first measurement's code runs from cold caches
/// on the device, so its first timed region costs more than every later one.
class FakeCounters final : public Counters {
public:
	static constexpr Sample kReadCost{.cycles = 7, .events = {1, 2, 3, 4, 5}};

	Sample read_cost = kReadCost;
	Sample cold_cost{};
	std::size_t starts = 0;

	void reset() {
		read_cost = kReadCost;
		cold_cost = {};
		starts = 0;
		reads_ = 0;
		now_ = {};
		started_ = false;
	}

	void start() override {
		++starts;
		started_ = true;
	}

	[[nodiscard]] Sample read() override {
		if (started_) {
			started_ = false;
			now_.cycles = UINT32_MAX - read_cost.cycles;
			for (std::size_t i = 0; i < kEventCount; ++i) {
				now_.events[i] = UINT32_MAX - read_cost.events[i];
			}
		}
		if (++reads_ == 2) {
			charge(cold_cost);
		}
		charge(read_cost);
		return now_;
	}

	void charge(const Sample& cost) {
		now_.cycles += cost.cycles;
		for (std::size_t i = 0; i < kEventCount; ++i) {
			now_.events[i] += cost.events[i];
		}
	}

private:
	Sample now_{};
	bool started_ = false;
	std::size_t reads_ = 0;
};

FakeCounters counters;

/// A fake component whose block costs a fixed amount, whatever its size.
struct FlatCost {
	std::size_t setups = 0;
	std::size_t blocks = 0;
	std::vector<std::size_t> setup_sizes;

	void setup(std::size_t n) {
		++setups;
		setup_sizes.push_back(n);
	}
	void block(std::size_t /*n*/) {
		++blocks;
		counters.charge({.cycles = 10, .events = {1, 0, 2, 0, 3}});
	}
};

/// A fake component that records whether every block was rendered at the size it was last set up for. The synced
/// pulse and the duck take n in `block` as well as in `setup`, so the runner must pass both the same n.
struct SizeRecorder {
	std::size_t setup_n = 0;
	std::size_t blocks = 0;
	std::size_t mismatched_blocks = 0;
	std::vector<std::size_t> blocks_per_setup; ///< The blocks rendered after each setup.

	void setup(std::size_t n) {
		setup_n = n;
		blocks_per_setup.push_back(0);
	}
	void block(std::size_t n) {
		++blocks;
		++blocks_per_setup.back();
		mismatched_blocks += n == setup_n ? 0 : 1;
	}
};

/// A fake component whose block costs in proportion to its size, as a per-sample loop does.
struct PerSampleCost {
	std::size_t setups = 0;
	std::size_t blocks = 0;

	void setup(std::size_t /*n*/) { ++setups; }
	void block(std::size_t n) {
		++blocks;
		const auto w = static_cast<uint32_t>(n);
		counters.charge({.cycles = 3 * w, .events = {w, 2 * w, 0, 1, w}});
	}
};

/// A fake component that makes the counters cheaper to read than when the calibration measured them, so its own
/// delta falls below the calibration.
struct CheaperThanCalibration {
	void setup(std::size_t /*n*/) { counters.read_cost = {.cycles = 2, .events = {0, 0, 0, 0, 0}}; }
	void block(std::size_t /*n*/) {}
};

constexpr std::array<std::size_t, 3> kSizes{32, 64, 128};

/// A component whose lane count is declared as an int rather than a std::size_t.
struct IntLanesComponent {
	static constexpr int kLanes = 2;
	void setup(std::size_t /*n*/) {}
	void block(std::size_t /*n*/) {}
};

static_assert(!Benchable<IntLanesComponent>, "a kLanes of another type than std::size_t is rejected, not read as 1");
static_assert(Benchable<CheaperThanCalibration>);

/// The lines the app prints over RTT before the run's own: a plain marker and the debug authentication line.
constexpr std::size_t kAppPreambleLines = 2;
/// The lines a bench run may print, preamble included: the filters list's 113 come back whole over the J-Link probe
/// (the rig's capture of 2026-10-27).
constexpr std::size_t kMaxCaptureLines = 120;

std::string expected_line(std::string_view name, std::size_t n, std::size_t k, const Sample& delta) {
	std::array<char, kLineCapacity> buffer{};
	return std::string{format_line(buffer, name, n, k, delta)};
}

// The timed blocks alone carry the synced pulse's master through at least one whole cycle at the smallest block, and
// the audible pulse runs faster than the master, so every timed run crosses over.
static_assert(uint64_t{SyncedPulseCase::kMasterIncrement} * kSizes.front() * RunConfig{}.timed_blocks
              > (uint64_t{1} << 32));
static_assert(SyncedPulseCase::kAudibleIncrement > SyncedPulseCase::kMasterIncrement);

/// The kernels list's names, in order.
const std::vector<std::string_view> kKernelCaseNames{
    "calibration_loop", "amplitude",     "crude_amplitude",    "pulse",         "band_limited_table",
    "crude_saw",        "crude_square",  "crude_triangle",     "synced_pulse",  "wavetable",
    "mono_gain",        "mono_vec_gain", "stereo_gain",        "duck_envelope", "shift_tracker",
    "one_pole_lp",      "one_pole_ap",   "antialiased_tanh",   "tanh3",         "dry_wet_blend",
    "release_rate",     "supersaw",      "sample_interpolate",
};

/// The lanes list's names, in order.
const std::vector<std::string_view> kLaneCaseNames{
    "calibration_loop",        "one_pole_lp",      "one_pole_x2",      "one_pole_x4",
    "shift_tracker",           "shift_tracker_x4", "shift_tracker_x8", "antialiased_tanh",
    "stereo_antialiased_tanh", "mono_gain",        "stereo_gain",
};

/// Each lanes list case's lane count, in order.
const std::vector<std::size_t> kLaneCaseLanes{1, 1, 2, 4, 1, 4, 8, 1, 2, 1, 2};

/// The chain list's names, in order.
const std::vector<std::string_view> kChainCaseNames{
    "calibration_loop",
    "delay_feedback_legacy_analog",
    "delay_feedback_passes_analog",
    "delay_feedback_chain_analog",
    "delay_feedback_passes_digital",
    "delay_feedback_chain_digital",
    "delay_feedback_chain_digital_out_of_place",
    "tanh3",
    "one_pole_lp",
    "shift_tracker",
    "chain3_passes",
    "chain3_fused",
};

/// Each chain list case's lane count, in order: the delay's feedback cases are stereo.
const std::vector<std::size_t> kChainCaseLanes{1, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1};

/// The delay list's names, in order.
const std::vector<std::string_view> kDelayCaseNames{
    "calibration_loop",
    "delay_whole_native_straight_digital",
    "delay_whole_native_straight_analog",
    "delay_whole_native_cross_digital",
    "delay_whole_native_cross_analog",
    "delay_whole_res_lo_straight_digital",
    "delay_whole_res_lo_straight_analog",
    "delay_whole_res_lo_cross_digital",
    "delay_whole_res_lo_cross_analog",
    "delay_whole_res_hi_straight_digital",
    "delay_whole_res_hi_straight_analog",
    "delay_whole_res_hi_cross_digital",
    "delay_whole_res_hi_cross_analog",
    "delay_whole_growing",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The filters list's names, in order.
const std::vector<std::string_view> kFilterCaseNames{
    "calibration_loop",
    "filter_lp12_mono",
    "filter_lp12_stereo",
    "filter_lp24_mono",
    "filter_lp24_stereo",
    "filter_lpdrive_mono",
    "filter_lpdrive_stereo",
    "filter_lpdrive_os_mono",
    "filter_lpdrive_os_stereo",
    "filter_hp_mono",
    "filter_hp_stereo",
    "filter_lp12_resonant_mono",
    "filter_lp12_resonant_stereo",
    "filter_lp24_resonant_mono",
    "filter_lp24_resonant_stereo",
    "filter_lpdrive_resonant_mono",
    "filter_lpdrive_resonant_stereo",
    "filter_lp12_unresonant_mono",
    "filter_lp12_unresonant_stereo",
    "filter_lp24_unresonant_mono",
    "filter_lp24_unresonant_stereo",
    "filter_lpdrive_unresonant_mono",
    "filter_lpdrive_unresonant_stereo",
    "filter_hp_morph_mono",
    "filter_hp_morph_stereo",
    "filter_svf_band_mono",
    "filter_svf_band_stereo",
    "filter_svf_notch_mono",
    "filter_svf_notch_stereo",
    "filterset_hl_stereo",
    "filterset_lh_stereo",
    "filterset_par_stereo",
    "filter_lp24_fading_stereo",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The compressor list's names, in order.
const std::vector<std::string_view> kCompressorCaseNames{
    "calibration_loop",
    "compressor_wet_render",
    "compressor_wet_neutral",
    "compressor_blend_render",
    "compressor_blend_neutral",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// Each compressor list case's configuration, in order after the calibration loop.
const std::vector<CompressorCaseConfig> kCompressorCaseConfigs{
    kCompressorWetRender,
    kCompressorWetNeutral,
    kCompressorBlendRender,
    kCompressorBlendNeutral,
};

/// The mod_fx list's names, in order.
const std::vector<std::string_view> kModFxCaseNames{
    "calibration_loop",
    "mod_fx_chorus_stereo",
    "mod_fx_chorus_mono",
    "mod_fx_chorus_stereo_stereo",
    "mod_fx_chorus_stereo_mono",
    "mod_fx_dimension_stereo",
    "mod_fx_dimension_mono",
    "mod_fx_flanger_stereo",
    "mod_fx_flanger_mono",
    "mod_fx_warble_stereo",
    "mod_fx_warble_mono",
    "mod_fx_phaser",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The stutter list's names, in order.
const std::vector<std::string_view> kStutterCaseNames{
    "calibration_loop",       "stutter_record_native",       "stutter_record_resampled",     "stutter_play_native",
    "stutter_play_resampled", "delay_feedback_chain_analog", "delay_feedback_chain_digital",
};

/// The reverb list's names, in order.
const std::vector<std::string_view> kReverbCaseNames{
    "calibration_loop",
    "reverb_freeverb",
    "reverb_mutable",
    "reverb_digital",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The DX7 list's names, in order.
const std::vector<std::string_view> kDx7CaseNames{
    "calibration_loop",
    "dx7_modern_alg1",
    "dx7_modern_alg32",
    "dx7_mki_alg1_fb",
    "dx7_mki_alg4_fb3",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The FM engine list's names, in order.
const std::vector<std::string_view> kFmCaseNames{
    "calibration_loop",
    "fm_carriers",
    "fm_carriers_ramp",
    "fm_mod1",
    "fm_mod2_ramp",
    "fm_mod_chain",
    "fm_carrier_fb",
    "fm_all_fb",
    "fm_unison4_stereo",
    "fm_unison4_all_fb_stereo",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The FFT forward list's names, in order.
const std::vector<std::string_view> kFftForwardCaseNames{
    "calibration_loop", "fft_fwd_16",   "fft_fwd_32",   "fft_fwd_64",   "fft_fwd_128",  "fft_fwd_256",
    "fft_fwd_512",      "fft_fwd_1024", "fft_fwd_2048", "fft_fwd_4096", "fft_fwd_8192",
};

/// The FFT inverse list's names, in order.
const std::vector<std::string_view> kFftInverseCaseNames{
    "calibration_loop", "fft_inv_8",   "fft_inv_16",   "fft_inv_32",   "fft_inv_64",   "fft_inv_128",
    "fft_inv_256",      "fft_inv_512", "fft_inv_1024", "fft_inv_2048", "fft_inv_4096", "fft_inv_8192",
};

/// The mod-matrix list's names, in order.
const std::vector<std::string_view> kModMatrixCaseNames{
    "calibration_loop",
    "matrix_q31_typical",
    "matrix_q31_all",
    "matrix_q31_initial",
    "envelope_attack",
    "envelope_decay",
    "envelope_sustain",
    "envelope_release",
    "envelope_hold",
    "envelope_slew",
    "envelope_decay_x64",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
    "publish_patched_set",
    "lane_write_own",
    "lane_write_held",
    "lane_shift_recorded",
    "slot_read",
    "slot_write_own",
    "slot_write_held",
    "param_store_write_held",
    "capture_output",
    "undo_output_identity",
    "undo_output_parts",
    "topology_publish",
    "model_retire",
};

/// The virtual-analog shapes list's names, in order.
const std::vector<std::string_view> kVaShapeCaseNames{
    "calibration_loop",
    "va_saw_crude",
    "va_saw_crude_sync",
    "va_square_crude_sync",
    "va_triangle_crude_sync",
    "va_saw_sync",
    "va_analog_saw_sync",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The pitch shift list's names, in order.
const std::vector<std::string_view> kPitchShiftCaseNames{
    "calibration_loop",
    "sample_read_sinc_mono",
    "sample_read_sinc_stereo",
    "sample_read_linear_mono",
    "sample_read_linear_stereo",
    "sample_read_sinc_stereo16",
    "sample_read_sinc_stereo24",
    "sample_read_sinc_mono16",
    "sample_read_sinc_reverse16",
    "sample_read_sinc_up4",
    "sample_read_sinc_condense16",
    "sample_read_native_mono16",
    "sample_read_native_stereo16",
    "sample_read_native_stereo24",
    "sample_read_native_condense16",
    "sample_read_native_condense24",
    "stretch_voice_pitched",
    "stretch_voice_unpitched",
    "pitch_shift_up7",
    "pitch_shift_down12",
    "pitch_shift_stereo_up7",
    "pitch_shift_perc_up7",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The float filters list's names, in order.
const std::vector<std::string_view> kFloatFilterCaseNames{
    "calibration_loop",
    "fp_one_pole_mono",
    "fp_one_pole_poly2",
    "fp_one_pole_poly4",
    "fp_one_pole_linked2",
    "fp_smoother_mono",
    "fp_smoother_poly4",
    "fp_svf_mono",
    "fp_svf_poly2",
    "fp_svf_poly4",
    "fp_svf_linked2",
    "fp_svf_bank4_sum",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The physical list's names, in order.
const std::vector<std::string_view> kPhysicalCaseNames{
    "calibration_loop",
    "fp_modal_16_mono",
    "fp_modal_32_mono",
    "fp_modal_64_mono",
    "fp_modal_64_poly4",
    "fp_modal_64_bank4",
    "fp_modal_64_configure",
    "fp_modal_resonator_64",
    "fp_modal_resonator_64_glide",
    "fp_string_plain_mono_contiguous",
    "fp_string_plain_mono_interleaved",
    "fp_string_plain_poly4_contiguous",
    "fp_string_plain_poly4_interleaved",
    "fp_string_dispersion_mono_contiguous",
    "fp_string_dispersion_mono_interleaved",
    "fp_string_dispersion_poly4_contiguous",
    "fp_string_dispersion_poly4_interleaved",
    "fp_string_low_poly4",
    "fp_reciprocal_hw_poly4",
    "fp_reciprocal_portable_poly4",
    "fp_fir_lines_sram_1",
    "fp_fir_lines_sram_4",
    "fp_fir_lines_sram_16",
    "fp_fir_lines_sdram_1",
    "fp_fir_lines_sdram_4",
    "fp_fir_lines_sdram_16",
    "fp_sympathetic",
    "fp_sympathetic_glide",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The resonator list's names, in order: String, then Modal, then Bowed, then Body.
const std::vector<std::string_view> kResonatorCaseNames{
    "calibration_loop",
    "fp_pool_resonator_1",
    "fp_pool_resonator_2",
    "fp_pool_resonator_4",
    "fp_pool_resonator_glide_1",
    "fp_pool_resonator_glide_2",
    "fp_pool_resonator_glide_4",
    "fp_pool_resonator_modal_1",
    "fp_pool_resonator_modal_2",
    "fp_pool_resonator_modal_4",
    "fp_pool_resonator_modal_glide_1",
    "fp_pool_resonator_modal_glide_2",
    "fp_pool_resonator_modal_glide_4",
    "fp_pool_resonator_bowed_1",
    "fp_pool_resonator_bowed_2",
    "fp_pool_resonator_bowed_4",
    "fp_pool_resonator_bowed_glide_1",
    "fp_pool_resonator_bowed_glide_2",
    "fp_pool_resonator_bowed_glide_4",
    "fp_pool_resonator_body_1",
    "fp_pool_resonator_body_2",
    "fp_pool_resonator_body_4",
    "fp_pool_resonator_body_glide_1",
    "fp_pool_resonator_body_glide_2",
    "fp_pool_resonator_body_glide_4",
};

const std::vector<std::string_view> kSerializationCaseNames{
    "calibration_loop", "midi_mappings_tree", "midi_mappings_stream", "midi_device_tree", "midi_device_stream",
};

/// The pool stages list's names, in order: the warp voice on today's chain, then on the tone chain per tone.
const std::vector<std::string_view> kFloatPoolStagesCaseNames{
    "calibration_loop",
    "fp_pool_warp_1",
    "fp_pool_warp_2",
    "fp_pool_warp_4",
    "fp_tone_plain_1",
    "fp_tone_plain_2",
    "fp_tone_plain_4",
    "fp_tone_follow_1",
    "fp_tone_follow_2",
    "fp_tone_follow_4",
    "fp_tone_strike_1",
    "fp_tone_strike_2",
    "fp_tone_strike_4",
    "fp_tone_fold_1",
    "fp_tone_fold_2",
    "fp_tone_fold_4",
    "fp_tone_fold2_1",
    "fp_tone_fold2_2",
    "fp_tone_fold2_4",
    "fp_tone_parabolic_1",
    "fp_tone_parabolic_2",
    "fp_tone_parabolic_4",
    "fp_tone_table_1",
    "fp_tone_table_2",
    "fp_tone_table_4",
    "fp_tone_crush_1",
    "fp_tone_crush_2",
    "fp_tone_crush_4",
    "fp_tone_drive_1",
    "fp_tone_drive_2",
    "fp_tone_drive_4",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The Macro primitives list's names, in order.
const std::vector<std::string_view> kMacroCaseNames{
    "calibration_loop",
    "fp_event_saw_mono",
    "fp_event_saw_poly4",
    "fp_event_slope_mono",
    "fp_event_slope_poly4",
    "fp_event_shape_mono",
    "fp_event_shape_poly4",
    "fp_event_shape_sync_mono",
    "fp_event_shape_sync_poly4",
    "fp_event_phase_sync_mono",
    "fp_event_phase_sync_poly4",
    "fp_event_saw_notch_mono",
    "fp_event_saw_notch_poly4",
    "fp_fm_pair_mono",
    "fp_fm_pair_poly4",
    "fp_quadrature_sine_poly4",
    "fp_harmonic24_mono",
    "fp_harmonic24_poly4",
    "fp_harmonic24_stride4",
    "fp_grainlet_poly4",
    "fp_z_poly4",
    "fp_table_shaper_folder_poly4",
    "fp_terrain_poly4",
    "fp_lpg_vactrol_mono",
    "fp_lpg_vactrol_poly4",
    "fp_lpg_vactrol_alone_mono",
    "fp_lpg_vactrol_alone_poly4",
    "fp_lpg_gate_alone_mono",
    "fp_lpg_gate_alone_poly4",
    "fp_svf_low_high_poly4",
    "fp_rsqrt_hw_poly4",
    "fp_rsqrt_portable_poly4",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The layered-drum list's names, in order.
const std::vector<std::string_view> kLayeredDrumCaseNames{
    "calibration_loop",
    "fp_feedback_comb_mono",
    "fp_feedback_comb_poly4",
    "fp_saturating_loop_mono",
    "fp_saturating_loop_poly4",
    "fp_bore_mono",
    "fp_bore_poly4",
    "fp_tzfm_sine_mono",
    "fp_tzfm_sine_poly4",
    "fp_tzfm_saw_mono",
    "fp_tzfm_saw_poly4",
    "fp_random_slope_poly4",
    "fp_chamberlin_svf_mono",
    "fp_chamberlin_svf_poly4",
    "fp_layered_drum_part_stage_poly4",
    "fp_envelope_offset_poly4",
};

/// The analog-drum list's names, in order.
const std::vector<std::string_view> kAnalogDrumCaseNames{
    "calibration_loop",
    "fixed_strike",
    "fixed_chamberlin_svf_band1",
    "fixed_chamberlin_svf_high2_punch",
    "fixed_square_cluster6",
    "fixed_leaky_integrator",
    "fixed_expo_decay",
    "analog_bass_drum",
    "analog_snare_drum",
    "analog_hat",
    "analog_fm_drum",
    "analog_fm_drum_overdrive",
    "analog_fm_drum_noise",
};

/// The float voice list's names, in order.
const std::vector<std::string_view> kFloatVoiceCaseNames{
    "calibration_loop",
    "fp_blep_saw_mono",
    "fp_blep_saw_poly2",
    "fp_blep_saw_poly4",
    "fp_table_saw_mono",
    "fp_table_saw_poly2",
    "fp_table_saw_poly4",
    "fp_envelope_mono",
    "fp_envelope_poly4",
    "fp_envelope_sustain_poly4",
    "fp_envelope_fade_poly4",
    "fp_voice_blep_mono",
    "fp_voice_blep_poly2",
    "fp_voice_blep_poly4",
    "fp_voice_blep_sustain_mono",
    "fp_voice_blep_sustain_poly4",
    "fp_voice_blep_linked2",
    "fp_voice_table_poly4",
    "fp_ladder_clean_mono",
    "fp_ladder_clean_poly4",
    "fp_ladder_drive_mono",
    "fp_ladder_drive_poly4",
    "fp_voice_ladder_mono",
    "fp_voice_ladder_poly4",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The float warp list's names, in order.
const std::vector<std::string_view> kFloatWarpCaseNames{
    "calibration_loop",
    "fp_table_saw_poly4",
    "fp_warp_dry_x1_poly4",
    "fp_warp_dry_x2_poly4",
    "fp_warp_pm_poly4",
    "fp_warp_pm_feedback_poly4",
    "fp_warp_fm_linear_poly4",
    "fp_warp_sync_hard_poly4",
    "fp_warp_squeeze_poly4",
    "fp_warp_harmonic_poly4",
    "fp_warp_fold_poly4",
    "fp_warp_two_slots_poly4",
    "fp_warp_pm_mono",
    "fp_warp_super_x1_poly4",
    "fp_warp_super_x1_mono",
    "fp_warp_super_pulse_x1_poly4",
    "fp_warp_super_count3_x1_poly4",
    "fp_warp_super_pm_poly4",
    "fp_warp_super_pm_mono",
    "fp_warp_super_fold_poly4",
    "fp_warp_wt_flat_x1_poly4",
    "fp_warp_wt_flat_x1_f256_poly4",
    "fp_warp_wt_flat_x1_mono",
    "fp_warp_wt2d_a45_f256_poly4",
    "fp_warp_wt2d_a90_f256_poly4",
    "fp_warp_wt2d_a45_f64_poly4",
    "fp_warp_wt2d_a45_mono",
    "fp_warp_wt_scan_poly4",
    "fp_warp_wt2d_scan_poly4",
    "fp_warp_wt_pm_poly4",
    "fp_halfband_allpass_poly4",
    "fp_halfband_allpass_mono",
    "fp_halfband_fir_poly4",
    "fp_halfband_fir_mono",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The float wavetable list's names, in order.
const std::vector<std::string_view> kFloatWavetableCaseNames{
    "calibration_loop",
    "fp_table_saw_poly4",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The float pool list's names, in order.
const std::vector<std::string_view> kFloatPoolCaseNames{
    "calibration_loop",
    "fp_voice_blep_sustain_mono",
    "fp_voice_blep_sustain_poly4",
    "fp_pool_blep_1",
    "fp_pool_blep_2",
    "fp_pool_blep_3",
    "fp_pool_blep_4",
    "fp_pool_blep_5",
    "fp_pool_blep_8",
    "fp_pool_blep_churn",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The float pool warp list's names, in order.
const std::vector<std::string_view> kFloatPoolWarpCaseNames{
    "calibration_loop",
    "fp_pool_warp_1",
    "fp_pool_warp_2",
    "fp_pool_warp_4",
    "fp_pool_warp_dire_4",
    "fp_pool_warp_super_1",
    "fp_pool_warp_super_2",
    "fp_pool_warp_super_4",
    "fp_pool_warp_super_pm_1",
    "fp_pool_warp_super_pm_2",
    "fp_pool_warp_super_pm_4",
    "fp_pool_warp_wt_1",
    "fp_pool_warp_wt_2",
    "fp_pool_warp_wt_4",
    "fp_pool_warp_wt2d_1",
    "fp_pool_warp_wt2d_2",
    "fp_pool_warp_wt2d_4",
    "fp_pool_warp_wt_super_1",
    "fp_pool_warp_wt_super_2",
    "fp_pool_warp_wt_super_4",
    "fp_pool_warp_wt_super_warped_1",
    "fp_pool_warp_wt_super_warped_2",
    "fp_pool_warp_wt_super_warped_4",
    "fp_pool_warp_entry_1",
    "fp_pool_warp_entry_2",
    "fp_pool_warp_no_fold_1",
    "fp_pool_warp_no_fold_4",
    "fp_pool_warp_crossfade_1",
    "fp_pool_warp_crossfade_4",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The effect chain list's names, in order.
const std::vector<std::string_view> kFloatInstrumentCaseNames{
    "calibration_loop",
    "fp_instrument_warp_1",
    "fp_instrument_warp_4",
    "fp_instrument_direct_4",
    "fp_instrument_direct_4_matrix",
    "fp_instrument_direct_4_envelopes",
    "fp_instrument_direct_4_svf_slot",
    "fp_instrument_direct_4_svf_fused",
    "fp_instrument_direct_4_string_slot",
    "fp_instrument_direct_4_modal_slot",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

const std::vector<std::string_view> kWfmCaseNames{
    "calibration_loop",      "wfm_additive_split_1",        "wfm_additive_split_4",
    "wfm_stack_split_1",     "wfm_stack_split_4",           "wfm_fb2_split_1",
    "wfm_fb2_split_4",       "wfm_fb_all_split_1",          "wfm_fb_all_split_4",
    "wfm_posfb_split_1",     "wfm_posfb_split_4",           "wfm_posmod_split_1",
    "wfm_posmod_split_4",    "fp_pool_wfm_base_1",          "fp_pool_wfm_base_2",
    "fp_pool_wfm_base_4",    "fp_pool_wfm_held2_1",         "fp_pool_wfm_held2_2",
    "fp_pool_wfm_held2_4",   "fp_pool_wfm_fm2_1",           "fp_pool_wfm_fm2_2",
    "fp_pool_wfm_fm2_4",     "fp_pool_wfm_fm3_1",           "fp_pool_wfm_fm3_2",
    "fp_pool_wfm_fm3_4",     "fp_pool_wfm_moving3_1",       "fp_pool_wfm_moving3_2",
    "fp_pool_wfm_moving3_4", "delay_feedback_chain_analog", "delay_feedback_chain_digital",
};

const std::vector<std::string_view> kFxChainCaseNames{
    "calibration_loop",
    "fx_chain_sound",
    "fx_chain_sound_reference",
    "fx_chain_clip",
    "fx_chain_clip_reference",
    "fx_chain_master",
    "fx_chain_master_reference",
    "delay_feedback_chain_analog",
    "delay_feedback_chain_digital",
};

/// The granular list's names, in order.
const std::vector<std::string_view> kGranularCaseNames{
    "calibration_loop",      "granular_sparse_unison",      "granular_sparse_random",       "granular_dense_unison",
    "granular_dense_random", "delay_feedback_chain_analog", "delay_feedback_chain_digital",
};

/// Each filters list case's configuration and the noise draws it makes per channel-sample, in order after the
/// calibration loop: the low-pass ladder draws once per channel-sample, twice when the drive ladder oversamples, and
/// the high-pass ladder and the SVF never.
const std::vector<std::pair<FilterCaseConfig, uint32_t>> kFilterCaseConfigs{
    {kFilterLow12, 1},
    {kFilterLow24, 1},
    {kFilterLowDrive, 1},
    {kFilterLowDriveOs, 2},
    {kFilterHigh, 0},
    {kFilterLow12Resonant, 1},
    {kFilterLow24Resonant, 1},
    {kFilterLowDriveResonant, 1},
    {kFilterLow12Unresonant, 1},
    {kFilterLow24Unresonant, 1},
    {kFilterLowDriveUnresonant, 1},
    {kFilterHighMorph, 0},
    {kFilterSvfBand, 0},
    {kFilterSvfNotch, 0},
};

/// Each filter set case's route, in order after the single filters.
const std::vector<dsp::fixed::FilterRoute> kFilterSetRoutes{
    dsp::fixed::FilterRoute::HIGH_TO_LOW,
    dsp::fixed::FilterRoute::LOW_TO_HIGH,
    dsp::fixed::FilterRoute::PARALLEL,
};

/// Each delay list case's configuration, in order after the calibration loop.
const std::vector<DelayWholeConfig> kDelayCaseConfigs{
    delay_whole_mode(DelayTapeForm::NATIVE, false, false),
    delay_whole_mode(DelayTapeForm::NATIVE, false, true),
    delay_whole_mode(DelayTapeForm::NATIVE, true, false),
    delay_whole_mode(DelayTapeForm::NATIVE, true, true),
    delay_whole_mode(DelayTapeForm::RES_LO, false, false),
    delay_whole_mode(DelayTapeForm::RES_LO, false, true),
    delay_whole_mode(DelayTapeForm::RES_LO, true, false),
    delay_whole_mode(DelayTapeForm::RES_LO, true, true),
    delay_whole_mode(DelayTapeForm::RES_HI, false, false),
    delay_whole_mode(DelayTapeForm::RES_HI, false, true),
    delay_whole_mode(DelayTapeForm::RES_HI, true, false),
    delay_whole_mode(DelayTapeForm::RES_HI, true, true),
    kDelayWholeGrowing,
};

/// A fake component of four lanes whose block costs a fixed amount per frame.
struct FourLanes {
	static constexpr std::size_t kLanes = 4;
	void setup(std::size_t /*n*/) {}
	void block(std::size_t n) { counters.charge({.cycles = 10 * static_cast<uint32_t>(n), .events = {}}); }
};

/// Lane @p lane of frame @p i of a lanes block of @p lanes lanes.
int32_t lane_sample(std::span<const int32_t> block, std::size_t lanes, std::size_t i, std::size_t lane) {
	return block[(i * lanes) + lane];
}

/// Renders `blocks` blocks of `n` through a case's own setup and block, as the runner does.
template <typename C>
void render(C& c, std::size_t n, std::size_t blocks) {
	c.setup(n);
	for (std::size_t i = 0; i < blocks; ++i) {
		c.block(n);
	}
}

/// A case's component. CppSpec defines `context` as a macro, so the member is named with the macro set aside.
void* component_of(const Case& c) {
#pragma push_macro("context")
#undef context
	return c.context;
#pragma pop_macro("context")
}

/// The delay's high-pass: a one-pole low-pass, a 1/2048 step per sample, taken out of the input, wrapping as the
/// hardware's add and sub do. Steps @p memory and returns the high-passed sample.
int32_t delay_high_pass(int32_t x, int32_t& memory) {
	const auto step = static_cast<int32_t>(static_cast<uint32_t>(x) - static_cast<uint32_t>(memory)) >> 11;
	memory = static_cast<int32_t>(static_cast<uint32_t>(memory) + static_cast<uint32_t>(step));
	return static_cast<int32_t>(static_cast<uint32_t>(x) - static_cast<uint32_t>(memory));
}

/// The delay's feedback as separate stages: the stereo impulse response (analog only), the
/// feedback amount and its saturation, then the high-pass, each a loop of its own over the block, every add wrapping
/// as the hardware's does. @p blocks blocks of @p n frames from silence, from the lanes input's first @p n frames,
/// filled as the delay cases fill it, at the delay cases' feedback and drive: in place, each block after the first
/// renders the one before's output.
struct DelayFeedbackReference {
	std::vector<int32_t> last_block; ///< The last block's output, left and right interleaved.
	int32_t memory_l = 0;            ///< The left high-pass memory after every block.
	int32_t memory_r = 0;            ///< The right high-pass memory after every block.
};

DelayFeedbackReference delay_feedback_reference(std::size_t n, bool analog, std::size_t blocks, Placement placement) {
	fill_delay_input();
	reference::WrappingReferenceImpulseResponse response;
	DelayFeedbackReference out;
	std::vector<dsp::test::RawFrame> work(n);
	for (std::size_t block = 0; block < blocks; ++block) {
		if (block == 0 || placement == Placement::OUT_OF_PLACE) {
			for (std::size_t i = 0; i < n; ++i) {
				work[i] = {.l = lane_sample(raw_lanes_input(), 2, i, 0), .r = lane_sample(raw_lanes_input(), 2, i, 1)};
			}
		}
		if (analog) {
			for (dsp::test::RawFrame& sample : work) {
				sample = dsp::test::raw_frame(response.process(dsp::test::typed_frame(sample)));
			}
			for (dsp::test::RawFrame& sample : work) {
				sample.l = raw_shaping::tanh(multiply_32x32_rshift32(sample.l, kDelayFeedback), kDelayDrive) << 2;
				sample.r = raw_shaping::tanh(multiply_32x32_rshift32(sample.r, kDelayFeedback), kDelayDrive) << 2;
			}
		}
		else {
			for (dsp::test::RawFrame& sample : work) {
				sample.l = signed_saturate<32 - 3>(multiply_32x32_rshift32(sample.l, kDelayFeedback)) << 2;
				sample.r = signed_saturate<32 - 3>(multiply_32x32_rshift32(sample.r, kDelayFeedback)) << 2;
			}
		}
		for (dsp::test::RawFrame& sample : work) {
			sample.l = delay_high_pass(sample.l, out.memory_l);
			sample.r = delay_high_pass(sample.r, out.memory_r);
		}
	}
	for (const dsp::test::RawFrame& sample : work) {
		out.last_block.push_back(sample.l);
		out.last_block.push_back(sample.r);
	}
	return out;
}

/// The lanes output's first @p n stereo frames, left and right interleaved.
std::vector<int32_t> stereo_output(std::size_t n) {
	return {raw_lanes_output().begin(), raw_lanes_output().begin() + static_cast<std::ptrdiff_t>(2 * n)};
}

/// @p frames as interleaved Q31 words, so a comparison prints them.
std::vector<int32_t> interleaved(std::span<const StereoSample> frames) {
	std::vector<int32_t> out;
	out.reserve(2 * frames.size());
	for (const StereoSample frame : frames) {
		out.push_back(frame.l.raw());
		out.push_back(frame.r.raw());
	}
	return out;
}

/// A filter case's run, rendered by direct calls to a filter set of its own.
struct FilterReference {
	std::vector<int32_t> last_block; ///< The block after the run, mono or interleaved.
	int32_t gain{};                  ///< The last configure's gain.
	uint32_t noise{};                ///< The synth-wide noise state after the run.
};

/// @p config's run of @p blocks blocks of @p n frames (one sample each, two in @p stereo), from the filter cases'
/// documented start: a reset set, the noise at kFilterNoiseSeed, the block the lanes input's first samples as
/// fill_filter_input() fills them, each block configured and filtered in place (a fading one configured with the
/// low-pass off first).
FilterReference filter_reference(const FilterCaseConfig& config, std::size_t n, bool stereo, std::size_t blocks) {
	const std::size_t samples = stereo ? 2 * n : n;
	fill_filter_input();
	FilterReference out;
	out.last_block.assign(raw_lanes_input().begin(), raw_lanes_input().begin() + static_cast<std::ptrdiff_t>(samples));
	std::vector<int32_t> fade(samples);
	std::vector<int32_t> parallel(samples);
	deluge::synth_noise.seed(kFilterNoiseSeed);
	dsp::fixed::FilterSet set;
	for (std::size_t b = 0; b < blocks; ++b) {
		if (config.fading) {
			std::ignore =
			    set.configure(kFilterGain, config.low_config, {}, config.high_config, config.high, config.route);
		}
		out.gain =
		    set.configure(kFilterGain, config.low_config, config.low, config.high_config, config.high, config.route);
		if (stereo) {
			set.render_stereo(
			    dsp::typed_view(std::span{out.last_block}),
			    {.fade = dsp::typed_view(std::span{fade}), .parallel = dsp::typed_view(std::span{parallel})},
			    deluge::synth_noise);
		}
		else {
			set.render_mono(
			    dsp::typed_view(std::span{out.last_block}),
			    {.fade = dsp::typed_view(std::span{fade}), .parallel = dsp::typed_view(std::span{parallel})},
			    deluge::synth_noise);
		}
	}
	out.noise = deluge::synth_noise.state();
	return out;
}

/// A compressor case's run, rendered by direct calls to a compressor of its own.
struct CompressorReference {
	std::vector<int32_t> last_block;              ///< The block after the run, interleaved.
	dsp::fixed::RmsFeedbackCompressor compressor; ///< The compressor after the run.
};

/// @p config's run of @p blocks blocks of @p n frames, from the compressor cases' documented start: a compressor at
/// the cases' knobs, the block the lanes input's first frames as fill_compressor_input() fills them, each block
/// compressed in place through `render` or `render_volume_neutral`.
CompressorReference compressor_reference(const CompressorCaseConfig& config, std::size_t n, std::size_t blocks) {
	fill_compressor_input();
	std::vector<StereoSample> work(n);
	for (std::size_t i = 0; i < n; ++i) {
		work[i] = {.l = dsp::Q<31>::from_raw(lane_sample(raw_lanes_input(), 2, i, 0)),
		           .r = dsp::Q<31>::from_raw(lane_sample(raw_lanes_input(), 2, i, 1))};
	}
	CompressorReference out;
	out.compressor.configure(compressor_knobs(config));
	for (std::size_t b = 0; b < blocks; ++b) {
		if (config.neutral) {
			out.compressor.render_volume_neutral(work, kCompressorFinalVolume);
		}
		else {
			out.compressor.render(work, kCompressorVolume, kCompressorVolume,
			                      dsp::scale_shr_floor<3>(kCompressorFinalVolume));
		}
	}
	out.last_block = interleaved(work);
	return out;
}

/// The noise state @p draws draws after @p seed.
uint32_t noise_after(uint32_t seed, std::size_t draws) {
	for (std::size_t i = 0; i < draws; ++i) {
		seed = dsp::fixed::CongruentialStep::next(seed);
	}
	return seed;
}

/// A delay whole case's run, rendered by a direct call to `DelayProcessor::process` per block over tapes of its own.
struct DelayWholeReference {
	std::vector<int32_t> last_block;              ///< The last block, interleaved.
	std::vector<StereoSample> primary;            ///< The primary tape's storage after the run.
	std::vector<StereoSample> secondary;          ///< The secondary's, empty unless the case grows one.
	dsp::fixed::DelayTape::Head primary_head{};   ///< The primary's read head after the run.
	dsp::fixed::DelayTape::Head secondary_head{}; ///< The secondary's read head after the run, when it grows one.
	dsp::fixed::DelayBlockResult result{};        ///< The last block's result.
	std::vector<std::int64_t> feedback; ///< The processor's feedback memories after the run (delay_feedback_words).
};

/// @return @p processor's feedback memories from its kernel's State, left then right: each channel's impulse response
/// history and its oldest index, then its high-pass memory.
std::vector<std::int64_t> delay_feedback_words(const dsp::fixed::DelayProcessor& processor) {
	std::vector<std::int64_t> out;
	for (const auto& state : {processor.state().left, processor.state().right}) {
		const auto& response = dsp::get<0>(state).response;
		for (const dsp::Q<31> word : response.history) {
			out.push_back(word.raw());
		}
		out.push_back(response.oldest);
		out.push_back(dsp::get<1>(state).y.raw());
	}
	return out;
}

/// @p config's run of @p blocks blocks of @p n frames, from the delay cases' documented start: the primary tape the
/// neutral rate's, filled by fill_delay_tape, native at kDelayNeutralRate; growing, a zeroed secondary for
/// kDelayResHiRate, native there, the primary's native rate made precise relative to it; the block a quarter of the
/// lanes input's first n frames, rendered in place.
DelayWholeReference delay_whole_reference(const DelayWholeConfig& config, std::size_t n, std::size_t blocks) {
	using dsp::fixed::DelayTape;
	constexpr auto kLag = static_cast<std::size_t>(DelayTape::kWriteLag);
	fill_delay_input();
	std::vector<StereoSample> work(n);
	for (std::size_t i = 0; i < n; ++i) {
		work[i] = {.l = dsp::Q<31>::from_raw(lane_sample(raw_lanes_input(), 2, i, 0) >> 1),
		           .r = dsp::Q<31>::from_raw(lane_sample(raw_lanes_input(), 2, i, 1) >> 1)};
	}
	DelayWholeReference out;
	out.primary.resize(DelayTape::kNeutralSize + kLag);
	fill_delay_tape(out.primary);
	DelayTape primary{out.primary, DelayTape::kNeutralSize, static_cast<uint32_t>(kDelayNeutralRate)};
	DelayTape secondary;
	if (config.growing) {
		const auto size = static_cast<std::size_t>(DelayTape::ideal_size_for_rate(kDelayResHiRate).first);
		out.secondary.assign(size + kLag, StereoSample{});
		secondary = DelayTape{out.secondary, size, static_cast<uint32_t>(kDelayResHiRate)};
		primary.make_native_rate_precise_relative_to(secondary);
	}

	dsp::fixed::DelayProcessor processor;
	for (std::size_t b = 0; b < blocks; ++b) {
		out.result =
		    processor.process(work, &primary, config.growing ? &secondary : nullptr, delay_whole_block(config));
	}
	out.last_block = interleaved(work);
	out.primary_head = primary.head();
	out.secondary_head = secondary.head();
	out.feedback = delay_feedback_words(processor);
	return out;
}

/// The chain3 cases' stages on full-scale input over two blocks of input_a's first @p n samples from silence: tanh at
/// drive 3, the one-pole low-pass at the granular moveability, then the delay's high-pass. Returns the second block,
/// and leaves each memory in @p low and @p high.
std::vector<int32_t> chain3_reference(std::size_t n, uint32_t& low, int32_t& high) {
	std::vector<int32_t> second(n);
	low = 0;
	high = 0;
	for (std::size_t block = 0; block < 2; ++block) {
		for (std::size_t i = 0; i < n; ++i) {
			const auto x = static_cast<uint32_t>(raw_shaping::tanh<3>(raw_input_a()[i]));
			const auto difference = static_cast<int32_t>(x - low);
			const auto step = static_cast<uint32_t>(multiply_32x32_rshift32_rounded(difference, 1 << 29) << 1);
			const uint32_t low_passed = step + low;
			low = low_passed + step;
			second[i] = delay_high_pass(static_cast<int32_t>(low_passed), high);
		}
	}
	return second;
}

/// The cases these specs time directly: their own, as the lists' own their statics.
struct SpecCases {
	AmplitudeCase amplitude;
	AntialiasedTanhCase antialiased_tanh;
	BandLimitedTableCase band_limited_table;
	Chain3FusedCase chain3_fused;
	Chain3PassesCase chain3_passes;
	CrudeAmplitudeCase crude_amplitude;
	CrudeSawCase crude_saw;
	CrudeSquareCase crude_square;
	CrudeTriangleCase crude_triangle;
	DelayFeedbackChainAnalogCase delay_feedback_chain_analog;
	DelayFeedbackChainDigitalCase delay_feedback_chain_digital;
	DelayFeedbackChainDigitalOutOfPlaceCase delay_feedback_chain_digital_out_of_place;
	DelayFeedbackLegacyAnalogCase delay_feedback_legacy_analog;
	DelayFeedbackPassesAnalogCase delay_feedback_passes_analog;
	DelayFeedbackPassesDigitalCase delay_feedback_passes_digital;
	DryWetBlendCase dry_wet_blend;
	DuckEnvelopeCase duck_envelope;
	MonoGainCase mono_gain;
	MonoVecGainCase mono_vec_gain;
	OnePoleAllPassCase one_pole_ap;
	OnePoleLowPassCase one_pole_lp;
	OnePoleX2Case one_pole_x2;
	OnePoleX4Case one_pole_x4;
	PulseCase pulse;
	ShiftTrackerCase shift_tracker;
	ShiftTrackerX4Case shift_tracker_x4;
	ShiftTrackerX8Case shift_tracker_x8;
	StereoAntialiasedTanhCase stereo_antialiased_tanh;
	StereoGainCase stereo_gain;
	SyncedPulseCase synced_pulse;
	Tanh3Case tanh3;
	WavetableCase wavetable;
};

/// The one SpecCases the specs share.
SpecCases& spec_cases() {
	static SpecCases cases;
	return cases;
}

} // namespace

// clang-format off
describe bench_runner("The DSP benchmark runner", ${
	before_each([] {
		lines.clear();
		counters.reset();
	});

	it("subtracts each counter modulo 2^32", _ {
		const Sample later{.cycles = 5, .events = {1, 0, 0xFFFF'FFFF, 4, 3}};
		const Sample earlier{.cycles = 0xFFFF'FFFE, .events = {0xFFFF'FFFF, 0, 0xFFFF'FFFE, 1, 3}};
		const Sample delta = later - earlier;
		expect(delta.cycles).to_equal(7u);
		expect(delta.events[0]).to_equal(2u);
		expect(delta.events[1]).to_equal(0u);
		expect(delta.events[2]).to_equal(1u);
		expect(delta.events[3]).to_equal(3u);
		expect(delta.events[4]).to_equal(0u);
	});

	it("formats a result line exactly", _ {
		std::array<char, kLineCapacity> buffer{};
		const Sample delta{.cycles = 1234, .events = {1, 2, 3, 4, 5}};
		expect(std::string{format_line(buffer, "osc.sine", 32, 64, delta)})
		    .to_equal(std::string{"BENCH case=osc.sine n=32 k=64 cycles=1234 cps=0.60 l1d_refill=1 inst=2 dc_stall=3 "
		                          "issue_empty=4 neon=5"});
	});

	it("prints the largest counts in full", _ {
		std::array<char, kLineCapacity> buffer{};
		const Sample delta{.cycles = 0xFFFF'FFFF,
		                   .events = {0xFFFF'FFFF, 0xFFFF'FFFF, 0xFFFF'FFFF, 0xFFFF'FFFF, 0xFFFF'FFFF}};
		expect(std::string{format_line(buffer, "max", 1, 1, delta)})
		    .to_equal(std::string{"BENCH case=max n=1 k=1 cycles=4294967295 cps=4294967295.00 l1d_refill=4294967295 "
		                          "inst=4294967295 dc_stall=4294967295 issue_empty=4294967295 neon=4294967295"});
	});

	it("formats an info line with eight hex digits, zero-padded", _ {
		std::array<char, kLineCapacity> buffer{};
		expect(std::string{format_info_line(buffer, "dbgauthstatus", 0xAA)})
		    .to_equal(std::string{"BENCH-INFO dbgauthstatus=0x000000aa"});
		expect(std::string{format_info_line(buffer, "dbgauthstatus", 0)})
		    .to_equal(std::string{"BENCH-INFO dbgauthstatus=0x00000000"});
		expect(std::string{format_info_line(buffer, "x", 0xDEAD'BEEF)}).to_equal(std::string{"BENCH-INFO x=0xdeadbeef"});
	});

	it("returns an empty view for an info line that does not fit", _ {
		std::array<char, 16> buffer{};
		expect(format_info_line(buffer, "dbgauthstatus", 0xAA)).to_equal(std::string_view{});
	});

	it("rounds cycles per sample half up, to exactly two decimals", _ {
		std::array<char, kLineCapacity> buffer{};
		const auto cps = [&](uint32_t cycles, std::size_t n, std::size_t k) {
			const std::string line{format_line(buffer, "c", n, k, Sample{.cycles = cycles, .events = {}})};
			const auto from = line.find("cps=") + 4;
			return line.substr(from, line.find(' ', from) - from);
		};
		// 1234 / 2048 = 0.6025...: rounds down.
		expect(cps(1234, 32, 64)).to_equal(std::string{"0.60"});
		// 256 / 2048 = 0.125 exactly: a tie rounds up.
		expect(cps(256, 32, 64)).to_equal(std::string{"0.13"});
		// 2047 / 2048 = 0.9995...: the carry reaches the units.
		expect(cps(2047, 32, 64)).to_equal(std::string{"1.00"});
		expect(cps(0, 32, 64)).to_equal(std::string{"0.00"});
		expect(cps(4096 * 100 + 41, 64, 64)).to_equal(std::string{"100.01"});
		// A measurement of no samples has no rate.
		expect(cps(1234, 0, 64)).to_equal(std::string{"0.00"});
	});

	it("names a case's lanes and gives its cycles per channel-sample", _ {
		std::array<char, kLineCapacity> buffer{};
		const Sample delta{.cycles = 1234, .events = {1, 2, 3, 4, 5}};
		expect(std::string{format_line(buffer, "x4", 32, 64, delta, 4)})
		    .to_equal(std::string{"BENCH case=x4 n=32 lanes=4 k=64 cycles=1234 cps=0.15 l1d_refill=1 inst=2 dc_stall=3 "
		                          "issue_empty=4 neon=5"});
		// One lane is a mono case's line, with no lanes field.
		expect(std::string{format_line(buffer, "x1", 32, 64, delta, 1)})
		    .to_equal(std::string{format_line(buffer, "x1", 32, 64, delta)});
		// cps divides by K · n · lanes: 4096 / (64 · 32 · 2) = 1 exactly, and 4096 / (64 · 32 · 8) = 0.25.
		const auto cps = [&](uint32_t cycles, std::size_t lanes) {
			const std::string line{format_line(buffer, "c", 32, 64, Sample{.cycles = cycles, .events = {}}, lanes)};
			const auto from = line.find("cps=") + 4;
			return line.substr(from, line.find(' ', from) - from);
		};
		expect(cps(4096, 2)).to_equal(std::string{"1.00"});
		expect(cps(4096, 8)).to_equal(std::string{"0.25"});
		// 8274 / 16384 = 0.50500...: rounds half up, over the lanes' samples.
		expect(cps(8274, 8)).to_equal(std::string{"0.51"});
	});

	it("passes a case's lane count to its line", _ {
		FourLanes four;
		const std::array cases{make_case("four", four)};
		expect(cases[0].lanes).to_equal(std::size_t{4});
		const std::array<std::size_t, 1> sizes{32};
		const RunConfig config{.block_sizes = sizes};
		std::ignore = run(cases, config, counters, capture);
		// 10 cycles per frame over 64 blocks of 32 frames, of 4 lanes: 2.50 per channel-sample.
		expect(lines[1]).to_start_with(std::string{"BENCH case=four n=32 lanes=4 k=64 cycles=20480 cps=2.50 "});
		expect(lines[0]).to_start_with(std::string{"BENCH case=calibration n=32 k=64 "});
	});

	it("gives an empty line when the buffer cannot hold it", _ {
		std::array<char, 16> buffer{};
		const Sample delta{.cycles = 1234, .events = {1, 2, 3, 4, 5}};
		expect(format_line(buffer, "osc.sine", 32, 64, delta)).to_equal(std::string_view{});
	});

	it("sets each case up once per block size and renders warm-up plus timed blocks there", _ {
		FlatCost flat;
		PerSampleCost per_sample;
		const std::array cases{make_case("flat", flat), make_case("per_sample", per_sample)};
		const RunConfig config{.block_sizes = kSizes};
		std::ignore = run(cases, config, counters, capture);

		expect(flat.setups).to_equal(kSizes.size());
		expect(per_sample.setups).to_equal(kSizes.size());
		// 512 samples of warm-up: 16 blocks at 32, 8 at 64 and 4 at 128, each before 64 timed.
		expect(flat.blocks).to_equal(std::size_t{(16 + 64) + (8 + 64) + (4 + 64)});
		expect(per_sample.blocks).to_equal(std::size_t{(16 + 64) + (8 + 64) + (4 + 64)});
		expect(flat.setup_sizes).to_equal(std::vector<std::size_t>{32, 64, 128});
	});

	it("renders every block at the size its case was set up for", _ {
		SizeRecorder recorder;
		const std::array cases{make_case("recorder", recorder)};
		const RunConfig config{.block_sizes = kSizes};
		std::ignore = run(cases, config, counters, capture);

		expect(recorder.blocks).to_equal(std::size_t{(16 + 64) + (8 + 64) + (4 + 64)});
		expect(recorder.mismatched_blocks).to_equal(std::size_t{0});
	});

	it("warms every block size up by at least kWarmupSamples samples, and by at least four blocks", _ {
		SizeRecorder recorder;
		const std::array cases{make_case("recorder", recorder)};
		const std::array<std::size_t, 5> sizes{32, 64, 128, 256, 100};
		const RunConfig config{.block_sizes = sizes};
		std::ignore = run(cases, config, counters, capture);

		expect(kWarmupSamples).to_equal(std::size_t{512});
		std::vector<std::size_t> warmups;
		for (const std::size_t blocks : recorder.blocks_per_setup) {
			warmups.push_back(blocks - config.timed_blocks);
		}
		// 512 / 100 rounds up to 6 blocks; at 256, 2 blocks would cover 512 samples, but every size warms up by 4.
		expect(warmups).to_equal(std::vector<std::size_t>{16, 8, 4, 4, 6});
		for (std::size_t i = 0; i < sizes.size(); ++i) {
			expect(config.warmup_blocks(sizes[i])).to_equal(warmups[i]);
			expect(config.blocks_per_run(sizes[i])).to_equal(warmups[i] + config.timed_blocks);
		}
	});

	it("prints the calibration and each case at each size, then BENCH-DONE with the count", _ {
		FlatCost flat;
		PerSampleCost per_sample;
		const std::array cases{make_case("flat", flat), make_case("per_sample", per_sample)};
		const RunConfig config{.block_sizes = kSizes};
		const std::size_t count = run(cases, config, counters, capture);

		expect(count).to_equal(std::size_t{9});
		expect(lines.size()).to_equal(std::size_t{10});
		expect(lines.back()).to_equal(std::string{"BENCH-DONE cases=9"});
		for (std::size_t size = 0; size < kSizes.size(); ++size) {
			expect(lines[size * 3]).to_start_with("BENCH case=calibration n=" + std::to_string(kSizes[size]) + " ");
			expect(lines[size * 3 + 1]).to_start_with("BENCH case=flat n=" + std::to_string(kSizes[size]) + " ");
			expect(lines[size * 3 + 2]).to_start_with("BENCH case=per_sample n=" + std::to_string(kSizes[size]) + " ");
		}
	});

	it("reports the calibration raw and each case less the calibration", _ {
		FlatCost flat;
		PerSampleCost per_sample;
		const std::array cases{make_case("flat", flat), make_case("per_sample", per_sample)};
		const RunConfig config{.block_sizes = kSizes};
		std::ignore = run(cases, config, counters, capture);

		for (std::size_t size = 0; size < kSizes.size(); ++size) {
			const std::size_t n = kSizes[size];
			const auto w = static_cast<uint32_t>(n);
			// The calibration's timed loop holds one counter read and no work.
			expect(lines[size * 3]).to_equal(expected_line("calibration", n, 64, FakeCounters::kReadCost));
			expect(lines[size * 3 + 1])
			    .to_equal(expected_line("flat", n, 64, {.cycles = 64 * 10, .events = {64, 0, 128, 0, 192}}));
			expect(lines[size * 3 + 2])
			    .to_equal(expected_line("per_sample", n, 64,
			                            {.cycles = 64 * 3 * w, .events = {64 * w, 128 * w, 0, 64, 64 * w}}));
		}
		expect(lines[1]).to_equal(std::string{"BENCH case=flat n=32 k=64 cycles=640 cps=0.31 l1d_refill=64 inst=0 "
		                                      "dc_stall=128 issue_empty=0 neon=192"});
	});

	it("calibrates the first block size warm, as every later one", _ {
		counters.cold_cost = {.cycles = 5000, .events = {50, 400, 60, 700, 80}};
		FlatCost flat;
		const std::array cases{make_case("flat", flat)};
		const RunConfig config{.block_sizes = kSizes};
		std::ignore = run(cases, config, counters, capture);

		expect(lines[0]).to_equal(expected_line("calibration", 32, 64, FakeCounters::kReadCost));
		expect(lines[2]).to_equal(expected_line("calibration", 64, 64, FakeCounters::kReadCost));
		expect(lines[1]).to_equal(expected_line("flat", 32, 64, {.cycles = 64 * 10, .events = {64, 0, 128, 0, 192}}));
	});

	it("times the calibration through the same trampoline as every case", _ {
		const Case& c = calibration();
		expect(c.name).to_equal(std::string_view{"calibration"});
		expect(component_of(c)).not_().to_be_null();
		// make_case's trampolines are one function per component type, so a case over any other EmptyComponent has
		// the calibration's very functions.
		EmptyComponent other;
		const Case same_type = make_case("other", other);
		expect(address_of(c.block)).to_equal(address_of(same_type.block));
		expect(address_of(c.setup)).to_equal(address_of(same_type.setup));
		FlatCost flat;
		expect(address_of(c.block)).not_().to_equal(address_of(make_case("flat", flat).block));
	});

	it("restarts the counters for every measurement", _ {
		FlatCost flat;
		const std::array cases{make_case("flat", flat)};
		const RunConfig config{.block_sizes = kSizes};
		std::ignore = run(cases, config, counters, capture);
		// One more than two per size: the discarded calibration that warms the measurement's code.
		expect(counters.starts).to_equal(kSizes.size() * 2 + 1);
	});

	it("reports zero, not a wrapped count, for a counter that measured under the calibration", _ {
		CheaperThanCalibration cheap;
		const std::array cases{make_case("cheap", cheap)};
		const std::array<std::size_t, 1> sizes{32};
		const RunConfig config{.block_sizes = sizes};
		std::ignore = run(cases, config, counters, capture);
		expect(lines[1]).to_equal(expected_line("cheap", 32, 64, Sample{.cycles = 0, .events = {}}));
	});

	it("counts a line too long to format, so the capture reads as incomplete", _ {
		FlatCost flat;
		const std::string long_name(kLineCapacity, 'x');
		const std::array cases{make_case(long_name, flat)};
		const std::array<std::size_t, 1> sizes{32};
		const RunConfig config{.block_sizes = sizes};
		const std::size_t count = run(cases, config, counters, capture);
		expect(count).to_equal(std::size_t{2});
		expect(lines[1]).to_equal(std::string{"BENCH-ERROR line-overflow"});
		expect(lines.back()).to_equal(std::string{"BENCH-DONE cases=2"});
	});

	context("the case list", _ {
		it("the sample_lanes list holds the breakover grid", _ {
			std::vector<std::string> expected{"calibration_loop"};
			for (const std::string_view temperature : {"warm", "cold"}) {
				for (const std::string_view kind : {"fold", "fold2", "parabolic", "table", "crush", "drive"}) {
					for (const int parts : {1, 2, 3, 4, 5, 8}) {
						for (const std::string_view layout : {"voice", "sample"}) {
							expected.push_back("sl_" + std::string{temperature} + "_" + std::string{kind} + "_"
							                   + std::to_string(parts) + "_" + std::string{layout});
						}
					}
				}
			}
			expected.emplace_back("sl_cold_sweep");
			for (const std::string_view policy : {"clip", "parabolic", "fold"}) {
				for (const std::string_view where : {"mono", "lanes", "poly"}) {
					expected.push_back("sl_kernel_" + std::string{policy} + "_" + std::string{where});
				}
			}
			std::vector<std::string> names;
			for (const Case& c : cases(CaseList::SAMPLE_LANES)) {
				names.emplace_back(c.name);
			}
			expect(names).to_contain(std::string{"sl_warm_fold_1_voice"});
			expect(names).to_contain(std::string{"sl_cold_drive_8_sample"});
			expect(names).to_contain(std::string{"sl_cold_sweep"});
			expect(names.size()).to_equal(std::size_t{155});
			expect(names).to_equal(expected);
		});

		it("runs every sample_lanes case, 5 and 8 parts and the sweep included, at a device block size", _ {
			lines.clear();
			counters.reset();
			const std::array<std::size_t, 1> sizes{128};
			const RunConfig config{.block_sizes = sizes};
			const std::size_t count = run(cases(CaseList::SAMPLE_LANES), config, counters, capture);
			expect(count).to_equal(cases(CaseList::SAMPLE_LANES).size() + 1);
			expect(lines.back()).to_equal("BENCH-DONE cases=" + std::to_string(count));
		});

		it("the look_ahead list holds each SvfAmp voice's Mono bank exact and ahead, warm and cold, and the splits", _ {
			std::vector<std::string> expected{"calibration_loop"};
			for (const std::string_view temperature : {"warm", "cold"}) {
				if (temperature == "cold") {
					expected.emplace_back("la_cold_sweep");
				}
				for (const std::string_view voice : {"blep", "warp", "wfm", "res"}) {
					for (const std::string_view form : {"exact", "ahead"}) {
						expected.push_back("la_" + std::string{temperature} + "_" + std::string{voice} + "_"
						                   + std::string{form});
					}
				}
			}
			for (const std::string_view voice : {"blep", "warp"}) {
				for (const int parts : {2, 3, 4}) {
					expected.push_back("la_split_" + std::string{voice} + "_" + std::to_string(parts));
				}
			}
			std::vector<std::string> names;
			for (const Case& c : cases(CaseList::LOOK_AHEAD)) {
				names.emplace_back(c.name);
			}
			expect(names.size()).to_equal(std::size_t{24});
			expect(names).to_equal(expected);
		});

		it("runs every look_ahead case at a device block size", _ {
			lines.clear();
			counters.reset();
			const std::array<std::size_t, 1> sizes{128};
			const RunConfig config{.block_sizes = sizes};
			const std::size_t count = run(cases(CaseList::LOOK_AHEAD), config, counters, capture);
			expect(count).to_equal(cases(CaseList::LOOK_AHEAD).size() + 1);
			expect(lines.back()).to_equal("BENCH-DONE cases=" + std::to_string(count));
		});

		it("names every case in snake_case, with no space or '='", _ {
			for (const auto& [list, expected] : {std::pair{CaseList::KERNELS, kKernelCaseNames},
			                                     std::pair{CaseList::LANES, kLaneCaseNames},
			                                     std::pair{CaseList::CHAIN, kChainCaseNames},
			                                     std::pair{CaseList::DELAY, kDelayCaseNames},
			                                     std::pair{CaseList::FILTERS, kFilterCaseNames},
			                                     std::pair{CaseList::COMPRESSOR, kCompressorCaseNames},
			                                     std::pair{CaseList::MOD_FX, kModFxCaseNames},
			                                     std::pair{CaseList::GRANULAR, kGranularCaseNames},
		                                     std::pair{CaseList::STUTTER, kStutterCaseNames},
		                                     std::pair{CaseList::REVERB, kReverbCaseNames},
		                                     std::pair{CaseList::DX7, kDx7CaseNames},
		                                     std::pair{CaseList::FM, kFmCaseNames},
		                                     std::pair{CaseList::FX_CHAINS, kFxChainCaseNames},
		                                     std::pair{CaseList::FFT_FORWARD, kFftForwardCaseNames},
		                                     std::pair{CaseList::FFT_INVERSE, kFftInverseCaseNames},
		                                     std::pair{CaseList::MOD_MATRIX, kModMatrixCaseNames},
		                                     std::pair{CaseList::VA_SHAPES, kVaShapeCaseNames},
		                                     std::pair{CaseList::PITCH_SHIFT, kPitchShiftCaseNames},
		                                     std::pair{CaseList::FLOAT_FILTERS, kFloatFilterCaseNames},
		                                     std::pair{CaseList::FLOAT_VOICE, kFloatVoiceCaseNames},
		                                     std::pair{CaseList::FLOAT_WARP, kFloatWarpCaseNames},
		                                     std::pair{CaseList::FLOAT_WAVETABLE, kFloatWavetableCaseNames},
		                                     std::pair{CaseList::FLOAT_POOL, kFloatPoolCaseNames},
		                                     std::pair{CaseList::FLOAT_POOL_WARP, kFloatPoolWarpCaseNames},
		                                     std::pair{CaseList::FLOAT_INSTRUMENT, kFloatInstrumentCaseNames},
		                                     std::pair{CaseList::PHYSICAL, kPhysicalCaseNames},
		                                     std::pair{CaseList::MACRO, kMacroCaseNames},
		                                     std::pair{CaseList::FLOAT_POOL_STAGES, kFloatPoolStagesCaseNames},
		                                     std::pair{CaseList::LAYERED_DRUM, kLayeredDrumCaseNames},
		                                     std::pair{CaseList::ANALOG_DRUM, kAnalogDrumCaseNames},
		                                     std::pair{CaseList::WFM, kWfmCaseNames},
		                                     std::pair{CaseList::RESONATOR, kResonatorCaseNames},
		                                     std::pair{CaseList::SERIALIZATION, kSerializationCaseNames}}) {
				std::vector<std::string_view> names;
				for (const Case& c : cases(list)) {
					names.push_back(c.name);
					expect(c.name.find_first_of(" =")).to_equal(std::string_view::npos);
					expect(c.name.size()).to_be_greater_than(std::size_t{0});
				}
				expect(names).to_equal(expected);
			}
		});

		it("renders every wfm case finite and sounding, at its lanes", _ {
			for (const Case& c : cases(CaseList::WFM)) {
				if (!c.name.starts_with("wfm_")) {
					continue;
				}
				// The component by position: cppspec's `context` macro would rewrite the member's name
				const auto& [name, component, setup, block, lanes] = c;
				setup(component, 128);
				for (int b = 0; b < 4; ++b) {
					block(component, 128);
				}
				const dsp::f32 peak = wfm_case_peak(c);
				expect(std::isfinite(peak)).to_equal(true);
				expect(peak).to_be_greater_than(0.f);
				expect(c.lanes).to_equal(c.name.ends_with("_1") ? std::size_t{1}
				                         : c.name.ends_with("_2") ? std::size_t{2}
				                                                  : std::size_t{4});
			}
		});

		it("gives each lanes case its lane count, and the stereo gain two", _ {
			std::vector<std::size_t> lanes;
			for (const Case& c : cases(CaseList::LANES)) {
				lanes.push_back(c.lanes);
			}
			expect(lanes).to_equal(kLaneCaseLanes);
			lanes.clear();
			for (const Case& c : cases(CaseList::CHAIN)) {
				lanes.push_back(c.lanes);
			}
			expect(lanes).to_equal(kChainCaseLanes);
			for (const Case& c : cases(CaseList::DELAY)) {
				expect(c.lanes).to_equal(c.name == "calibration_loop" ? std::size_t{1} : std::size_t{2});
			}
			for (const Case& c : cases(CaseList::FILTERS)) {
				const bool mono = c.name == "calibration_loop" || c.name.ends_with("_mono");
				expect(c.lanes).to_equal(mono ? std::size_t{1} : std::size_t{2});
			}
			for (const Case& c : cases(CaseList::COMPRESSOR)) {
				expect(c.lanes).to_equal(c.name == "calibration_loop" ? std::size_t{1} : std::size_t{2});
			}
			for (const Case& c : cases(CaseList::MOD_FX)) {
				expect(c.lanes).to_equal(c.name == "calibration_loop" ? std::size_t{1} : std::size_t{2});
			}
			for (const Case& c : cases(CaseList::GRANULAR)) {
				expect(c.lanes).to_equal(c.name == "calibration_loop" ? std::size_t{1} : std::size_t{2});
			}
			for (const Case& c : cases(CaseList::STUTTER)) {
				expect(c.lanes).to_equal(c.name == "calibration_loop" ? std::size_t{1} : std::size_t{2});
			}
			for (const Case& c : cases(CaseList::REVERB)) {
				expect(c.lanes).to_equal(c.name == "calibration_loop" ? std::size_t{1} : std::size_t{2});
			}
			for (const Case& c : cases(CaseList::MOD_MATRIX)) {
				expect(c.lanes).to_equal(std::size_t{1} + (c.name.starts_with("delay_feedback_chain") ? 1 : 0));
			}
			for (const Case& c : cases(CaseList::DX7)) {
				expect(c.lanes).to_equal(std::size_t{1} + (c.name.starts_with("delay_feedback_chain") ? 1 : 0));
			}
			for (const Case& c : cases(CaseList::FM)) {
				expect(c.lanes).to_equal(std::size_t{1} + (c.name.starts_with("delay_feedback_chain") ? 1 : 0));
			}
			for (const Case& c : cases(CaseList::VA_SHAPES)) {
				expect(c.lanes).to_equal(std::size_t{1} + (c.name.starts_with("delay_feedback_chain") ? 1 : 0));
			}
			for (const Case& c : cases(CaseList::FX_CHAINS)) {
				expect(c.lanes).to_equal(c.name == "calibration_loop" ? std::size_t{1} : std::size_t{2});
			}
			for (const Case& c : cases(CaseList::KERNELS)) {
				expect(c.lanes).to_equal(c.name == "stereo_gain" ? std::size_t{2} : std::size_t{1});
			}
			for (const CaseList list : {CaseList::FFT_FORWARD, CaseList::FFT_INVERSE}) {
				for (const Case& c : cases(list)) {
					expect(c.lanes).to_equal(std::size_t{1});
				}
			}
		});

		it("runs every case at every device block size, the calibration's line included, in fewer than 120 lines", _ {
			for (const auto& [list, names] : {std::pair{CaseList::KERNELS, kKernelCaseNames},
			                                  std::pair{CaseList::LANES, kLaneCaseNames},
			                                  std::pair{CaseList::CHAIN, kChainCaseNames},
			                                  std::pair{CaseList::DELAY, kDelayCaseNames},
			                                  std::pair{CaseList::FILTERS, kFilterCaseNames},
			                                  std::pair{CaseList::COMPRESSOR, kCompressorCaseNames},
			                                  std::pair{CaseList::MOD_FX, kModFxCaseNames},
			                                  std::pair{CaseList::GRANULAR, kGranularCaseNames},
		                                     std::pair{CaseList::STUTTER, kStutterCaseNames},
		                                     std::pair{CaseList::REVERB, kReverbCaseNames},
		                                     std::pair{CaseList::DX7, kDx7CaseNames},
		                                     std::pair{CaseList::FM, kFmCaseNames},
		                                     std::pair{CaseList::FX_CHAINS, kFxChainCaseNames},
		                                     std::pair{CaseList::FFT_FORWARD, kFftForwardCaseNames},
		                                     std::pair{CaseList::FFT_INVERSE, kFftInverseCaseNames},
		                                     std::pair{CaseList::MOD_MATRIX, kModMatrixCaseNames},
		                                     std::pair{CaseList::VA_SHAPES, kVaShapeCaseNames},
		                                     std::pair{CaseList::PITCH_SHIFT, kPitchShiftCaseNames},
		                                     std::pair{CaseList::FLOAT_FILTERS, kFloatFilterCaseNames},
		                                     std::pair{CaseList::FLOAT_VOICE, kFloatVoiceCaseNames},
		                                     std::pair{CaseList::FLOAT_WARP, kFloatWarpCaseNames},
		                                     std::pair{CaseList::FLOAT_WAVETABLE, kFloatWavetableCaseNames},
		                                     std::pair{CaseList::FLOAT_POOL, kFloatPoolCaseNames},
		                                     std::pair{CaseList::FLOAT_POOL_WARP, kFloatPoolWarpCaseNames},
		                                     std::pair{CaseList::FLOAT_INSTRUMENT, kFloatInstrumentCaseNames},
		                                     std::pair{CaseList::PHYSICAL, kPhysicalCaseNames},
		                                     std::pair{CaseList::MACRO, kMacroCaseNames},
		                                     std::pair{CaseList::FLOAT_POOL_STAGES, kFloatPoolStagesCaseNames},
		                                     std::pair{CaseList::LAYERED_DRUM, kLayeredDrumCaseNames},
		                                     std::pair{CaseList::ANALOG_DRUM, kAnalogDrumCaseNames},
		                                     std::pair{CaseList::WFM, kWfmCaseNames},
		                                     std::pair{CaseList::RESONATOR, kResonatorCaseNames},
		                                     std::pair{CaseList::SERIALIZATION, kSerializationCaseNames}}) {
				lines.clear();
				counters.reset();
				const RunConfig config{.block_sizes = kBlockSizes};
				const std::size_t count = run(cases(list), config, counters, capture);

				const std::size_t per_size = cases(list).size() + 1;
				expect(count).to_equal(kBlockSizes.size() * per_size);
				expect(lines.size()).to_equal(kBlockSizes.size() * per_size + 1);
				expect(kAppPreambleLines + lines.size()).to_be_less_than(kMaxCaptureLines);
				expect(lines.back()).to_equal("BENCH-DONE cases=" + std::to_string(kBlockSizes.size() * per_size));
				for (std::size_t size = 0; size < kBlockSizes.size(); ++size) {
					const std::string n = std::to_string(kBlockSizes[size]);
					expect(lines[size * per_size]).to_start_with("BENCH case=calibration n=" + n + " ");
					for (std::size_t i = 0; i < names.size(); ++i) {
						const std::size_t lanes = cases(list)[i].lanes;
						const std::string lanes_field = lanes > 1 ? " lanes=" + std::to_string(lanes) : "";
						expect(lines[size * per_size + 1 + i])
						    .to_start_with("BENCH case=" + std::string{names[i]} + " n=" + n + lanes_field + " k=");
					}
				}
			}
		});

		it("fills the inputs from the same seed at every setup", _ {
			AmplitudeCase amplitude;
			amplitude.setup(32);
			const std::vector<int32_t> first_a{raw_input_a().begin(), raw_input_a().end()};
			const std::vector<int32_t> first_b{raw_input_b().begin(), raw_input_b().end()};
			amplitude.setup(128);
			expect(std::vector<int32_t>{raw_input_a().begin(), raw_input_a().end()}).to_equal(first_a);
			expect(std::vector<int32_t>{raw_input_b().begin(), raw_input_b().end()}).to_equal(first_b);
			expect(first_a).not_().to_equal(first_b);
			expect(std::ranges::count(first_a, 0)).to_be_less_than(std::ptrdiff_t{2});
		});

		it("runs the calibration loop's known iteration count", _ {
			CalibrationLoop calibration_loop;
			for (const std::size_t n : kSizes) {
				render(calibration_loop, n, 1);
				expect(calibration_loop.last_iterations())
				    .to_equal(static_cast<uint32_t>(CalibrationLoop::kIterationsPerSample * n));
				// Each iteration multiplies the product by the factor twice, each multiply consuming the last one's result.
				uint32_t product = 1;
				for (std::size_t i = 0; i < CalibrationLoop::kIterationsPerSample * n * 2; ++i) {
					product *= CalibrationLoop::kProductFactor;
				}
				expect(calibration_loop.last_product()).to_equal(product);
			}
		});

		it("mixes the raw wave into the mix at the VCA's ramp", _ {
			SpecCases& set = spec_cases();
			// Amplitude: vqdmulh of the raw sample by the first lane's halved amplitude, (value + increment) >> 1, plus
			// the mix, wrapping.
			render(set.amplitude, kMaxBlock, 1);
			const int64_t half_amplitude = (int64_t{AmplitudeCase::kRamp.value().raw()} + AmplitudeCase::kRamp.increment().raw()) >> 1;
			const int64_t scaled = (2 * half_amplitude * int64_t{raw_input_a()[0]}) >> 32;
			expect(raw_output()[0]).to_equal(static_cast<int32_t>(scaled + int64_t{raw_input_b()[0]}));

			// CrudeAmplitude: the amplitude steps first, then a rounded 32x32 high multiply-accumulate.
			render(set.crude_amplitude, kMaxBlock, 1);
			const int64_t amplitude = int64_t{CrudeAmplitudeCase::kRamp.value().raw()} + CrudeAmplitudeCase::kRamp.increment().raw();
			const int64_t product = ((amplitude * int64_t{raw_input_a()[0]}) + (int64_t{1} << 31)) >> 32;
			expect(raw_output()[0]).to_equal(static_cast<int32_t>(product + int64_t{raw_input_b()[0]}));
		});

		it("runs each oscillator free at its configured increment", _ {
			SpecCases& set = spec_cases();
			for (const std::size_t n : kSizes) {
				const auto advanced = [n](deluge::dsp::UQ<32> increment, std::size_t blocks) {
					return deluge::dsp::advanced(deluge::dsp::UQ<32>{}, increment, n * blocks).raw();
				};
				render(set.pulse, n, 3);
				expect(set.pulse.phase().raw()).to_equal(advanced(PulseCase::kIncrement, 3));
				render(set.band_limited_table, n, 3);
				expect(set.band_limited_table.phase().raw()).to_equal(advanced(BandLimitedTableCase::kIncrement, 3));
				render(set.crude_saw, n, 3);
				expect(set.crude_saw.phase().raw()).to_equal(advanced(CrudeSawCase::kIncrement, 3));
				render(set.crude_square, n, 3);
				expect(set.crude_square.phase().raw()).to_equal(advanced(CrudeSquareCase::kIncrement, 3));
				render(set.crude_triangle, n, 3);
				expect(set.crude_triangle.phase().raw()).to_equal(advanced(CrudeTriangleCase::kIncrement, 3));
				render(set.wavetable, n, 3);
				expect(set.wavetable.phase().raw()).to_equal(advanced(WavetableCase::kIncrement, 3));
			}
		});

		it("advances the synced pulse's master by each block and crosses over within every timed run", _ {
			SpecCases& set = spec_cases();
			for (const std::size_t n : kSizes) {
				render(set.synced_pulse, n, 3);
				expect(set.synced_pulse.master_phase().raw())
				    .to_equal(static_cast<uint32_t>(SyncedPulseCase::kMasterIncrement * n * 3));
			}
		});

		it("restarts the synced pulse at a sync reset within a run", _ {
			// Free-running, the pulse's half-rate phase advances by n times its increment each block, and is stored
			// back doubled. A reset at a crossover moves it off that track.
			SpecCases& set = spec_cases();
			for (const std::size_t n : kSizes) {
				const std::size_t blocks = RunConfig{}.blocks_per_run(n);
				uint32_t free_running = 0;
				for (std::size_t i = 0; i < blocks; ++i) {
					free_running = ((free_running >> 1)
					                + (static_cast<uint32_t>(n) * (SyncedPulseCase::kAudibleIncrement >> 1)))
					               << 1;
				}
				render(set.synced_pulse, n, blocks);
				expect(set.synced_pulse.audible_phase().raw()).not_().to_equal(free_running);
			}
		});

		it("configures each gain as documented", _ {
			SpecCases& set = spec_cases();
			set.mono_gain.setup(32);
			expect(set.mono_gain.component().coefficients().gain.raw()).to_equal(MonoGainCase::kGain.raw());
			set.mono_vec_gain.setup(32);
			expect(set.mono_vec_gain.component().coefficients().gain.raw()).to_equal(MonoVecGainCase::kGain.raw());
			set.stereo_gain.setup(32);
			expect(set.stereo_gain.component().coefficients().gain.raw()).to_equal(StereoGainCase::kGain.raw());
		});

		it("keeps the stereo frames at full scale through a whole in-place run at every block size", _ {
			SpecCases& set = spec_cases();
			for (const std::size_t n : kSizes) {
				const std::size_t blocks = RunConfig{}.blocks_per_run(n);
				set.stereo_gain.setup(n);
				const std::vector<StereoSample> before{stereo().begin(), stereo().end()};
				render(set.stereo_gain, n, blocks);
				for (std::size_t i = 0; i < n; ++i) {
					const int64_t drift_l = int64_t{before[i].l.raw()} - int64_t{stereo()[i].l.raw()};
					const int64_t drift_r = int64_t{before[i].r.raw()} - int64_t{stereo()[i].r.raw()};
					expect(drift_l).to_be_between(int64_t{0}, static_cast<int64_t>(2 * blocks + 1));
					expect(drift_r).to_be_between(int64_t{0}, static_cast<int64_t>(2 * blocks + 1));
				}
			}
		});

		it("removes input_a's slow part from silence, as the delay's blocker does, at every block size", _ {
			using Tracker = ShiftTrackerCase::Tracker;
			SpecCases& set = spec_cases();
			for (const std::size_t n : kSizes) {
				set.shift_tracker.setup(n);
				expect(set.shift_tracker.component().coefficients().mode).to_equal(Tracker::Mode::REMOVE);
				expect(set.shift_tracker.component().state().y.raw()).to_equal(int32_t{0});

				render(set.shift_tracker, n, 2);
				int32_t hp = 0;
				for (std::size_t block = 0; block < 2; ++block) {
					for (std::size_t i = 0; i < n; ++i) {
						// The delay's blocker on full-scale input, wrapping as the hardware's add and sub do.
						const auto x = static_cast<uint32_t>(raw_input_a()[i]);
						const auto step = static_cast<int32_t>(x - static_cast<uint32_t>(hp)) >> 11;
						hp = static_cast<int32_t>(static_cast<uint32_t>(hp) + static_cast<uint32_t>(step));
						if (block == 1) {
							expect(raw_output()[i]).to_equal(static_cast<int32_t>(x - static_cast<uint32_t>(hp)));
						}
					}
				}
				expect(set.shift_tracker.component().state().y.raw()).to_equal(hp);
			}
		});

		it("low- and all-passes input_a from silence, as the one-pole class does, at every block size", _ {
			using Mode = dsp::fixed::OnePole::Mode;
			SpecCases& set = spec_cases();
			for (const std::size_t n : kSizes) {
				set.one_pole_lp.setup(n);
				set.one_pole_ap.setup(n);
				for (const auto* mono : {&set.one_pole_lp.component(), &set.one_pole_ap.component()}) {
					expect(mono->coefficients().m.raw()).to_equal(int32_t{1 << 29});
					expect(mono->state().z.raw()).to_equal(int32_t{0});
				}
				expect(set.one_pole_lp.component().coefficients().mode).to_equal(Mode::LOW_PASS);
				expect(set.one_pole_ap.component().coefficients().mode).to_equal(Mode::ALL_PASS);

				// The class's lowPass and allPass on full-scale input, wrapping as the hardware's add and sub do.
				const auto check = [&](auto& one_pole_case, bool all_pass) {
					render(one_pole_case, n, 2);
					uint32_t memory = 0;
					for (std::size_t block = 0; block < 2; ++block) {
						for (std::size_t i = 0; i < n; ++i) {
							const auto x = static_cast<uint32_t>(raw_input_a()[i]);
							const auto difference = static_cast<int32_t>(x - memory);
							const auto step =
							    static_cast<uint32_t>(multiply_32x32_rshift32_rounded(difference, 1 << 29) << 1);
							const uint32_t low = step + memory;
							memory = low + step;
							if (block == 1) {
								expect(raw_output()[i]).to_equal(static_cast<int32_t>(all_pass ? (low * 2) - x : low));
							}
						}
					}
					expect(one_pole_case.component().state().z.raw()).to_equal(static_cast<int32_t>(memory));
				};
				check(set.one_pole_lp, false);
				check(set.one_pole_ap, true);
			}
		});

		it("saturates input_a from the centre, as the anti-aliased tanh stepped by hand does, at every block size", _ {
			SpecCases& set = spec_cases();
			for (const std::size_t n : kSizes) {
				set.antialiased_tanh.setup(n);
				expect(set.antialiased_tanh.component().coefficients().drive).to_equal(3u);
				expect(set.antialiased_tanh.component().state().position).to_equal(dsp::fixed::kTanhCentre);

				render(set.antialiased_tanh, n, 2);
				HandTanh curve;
				for (std::size_t block = 0; block < 2; ++block) {
					for (std::size_t i = 0; i < n; ++i) {
						const int32_t expected = curve.render(raw_input_a()[i]);
						if (block == 1) {
							expect(raw_output()[i]).to_equal(expected);
						}
					}
				}
				expect(set.antialiased_tanh.component().state().position).to_equal(curve.previous());
			}
		});

		it("saturates input_a as tanh<3> does, at every block size", _ {
			SpecCases& set = spec_cases();
			for (const std::size_t n : kSizes) {
				set.tanh3.setup(n);
				render(set.tanh3, n, 2);
				for (std::size_t i = 0; i < n; ++i) {
					expect(raw_output()[i]).to_equal(raw_shaping::tanh<3>(raw_input_a()[i]));
				}
			}
		});

		it("blends input_a (dry) with input_b (wet) at a half, as the filters' fade does, at every block size", _ {
			SpecCases& set = spec_cases();
			for (const std::size_t n : kSizes) {
				set.dry_wet_blend.setup(n);
				expect(set.dry_wet_blend.component().coefficients().level.raw()).to_equal(int32_t{1 << 30});
				expect(set.dry_wet_blend.component().coefficients().mode).to_equal(dsp::fixed::DryWetBlend::Mode::BLEND);
				render(set.dry_wet_blend, n, 2);
				for (std::size_t i = 0; i < n; ++i) {
					// The fade's arithmetic, at a wet level of a half.
					const int32_t wet = multiply_32x32_rshift32(raw_input_b()[i], 1 << 30);
					const int32_t expected =
					    multiply_accumulate_32x32_rshift32_rounded(wet, raw_input_a()[i], kOneQ31 - (1 << 30)) << 1;
					expect(raw_output()[i]).to_equal(expected);
				}
			}
		});

		it("low-passes each lane of the lanes input from silence, op-major, as the mono pole does, at every block size", _ {
			SpecCases& set = spec_cases();
			const auto check = [&]<std::size_t N>(LanesOnePoleCase<N>& c) {
				for (const std::size_t n : kSizes) {
					c.setup(n);
					expect(c.component().coefficients().m.raw()).to_equal(int32_t{1 << 29});
					expect(c.component().coefficients().mode).to_equal(dsp::fixed::OnePole::Mode::LOW_PASS);
					render(c, n, 2);
					for (std::size_t lane = 0; lane < N; ++lane) {
						expect(c.component().state(lane).z.raw()).not_().to_equal(int32_t{0});
						// The class's lowPass on lane `lane`'s stream, wrapping as the hardware's add and sub do.
						uint32_t memory = 0;
						for (std::size_t block = 0; block < 2; ++block) {
							for (std::size_t i = 0; i < n; ++i) {
								const auto x = static_cast<uint32_t>(lane_sample(raw_lanes_input(), N, i, lane));
								const auto difference = static_cast<int32_t>(x - memory);
								const auto step =
								    static_cast<uint32_t>(multiply_32x32_rshift32_rounded(difference, 1 << 29) << 1);
								const uint32_t low = step + memory;
								memory = low + step;
								if (block == 1) {
									expect(lane_sample(raw_lanes_output(), N, i, lane)).to_equal(static_cast<int32_t>(low));
								}
							}
						}
						expect(c.component().state(lane).z.raw()).to_equal(static_cast<int32_t>(memory));
					}
				}
			};
			check(set.one_pole_x2);
			check(set.one_pole_x4);
		});

		it("removes each lane's slow part from silence, op-major, as the delay's blocker does, at every block size", _ {
			SpecCases& set = spec_cases();
			const auto check = [&]<std::size_t N>(LanesShiftTrackerCase<N>& c) {
				for (const std::size_t n : kSizes) {
					c.setup(n);
					expect(c.component().coefficients().mode).to_equal(ShiftTrackerCase::Tracker::Mode::REMOVE);
					render(c, n, 2);
					for (std::size_t lane = 0; lane < N; ++lane) {
						int32_t hp = 0;
						for (std::size_t block = 0; block < 2; ++block) {
							for (std::size_t i = 0; i < n; ++i) {
								const auto x = static_cast<uint32_t>(lane_sample(raw_lanes_input(), N, i, lane));
								const auto step = static_cast<int32_t>(x - static_cast<uint32_t>(hp)) >> 11;
								hp = static_cast<int32_t>(static_cast<uint32_t>(hp) + static_cast<uint32_t>(step));
								if (block == 1) {
									expect(lane_sample(raw_lanes_output(), N, i, lane))
									    .to_equal(static_cast<int32_t>(x - static_cast<uint32_t>(hp)));
								}
							}
						}
						expect(c.component().state(lane).y.raw()).to_equal(hp);
					}
				}
			};
			check(set.shift_tracker_x4);
			check(set.shift_tracker_x8);
		});

		it("saturates both lanes from the centre, as the anti-aliased tanh stepped by hand does, at every size", _ {
			SpecCases& set = spec_cases();
			for (const std::size_t n : kSizes) {
				set.stereo_antialiased_tanh.setup(n);
				const auto& stereo = set.stereo_antialiased_tanh.component();
				expect(stereo.coefficients().drive).to_equal(3u);
				expect(stereo.left().position).to_equal(dsp::fixed::kTanhCentre);
				expect(stereo.right().position).to_equal(dsp::fixed::kTanhCentre);
				render(set.stereo_antialiased_tanh, n, 2);
				for (std::size_t lane = 0; lane < 2; ++lane) {
					HandTanh curve;
					for (std::size_t block = 0; block < 2; ++block) {
						for (std::size_t i = 0; i < n; ++i) {
							const int32_t expected = curve.render(lane_sample(raw_lanes_input(), 2, i, lane));
							if (block == 1) {
								expect(lane_sample(raw_lanes_output(), 2, i, lane)).to_equal(expected);
							}
						}
					}
					expect((lane == 0 ? stereo.left() : stereo.right()).position).to_equal(curve.previous());
				}
			}
		});

		it("places the duck mid-release, and keeps it there, curved, for a whole run at every block size", _ {
			using Stage = dsp::fixed::DuckEnvelope::Stage;
			SpecCases& set = spec_cases();
			expect(kSamplesPerRun).to_equal(std::size_t{8'704});
			for (const std::size_t n : kSizes) {
				set.duck_envelope.setup(n);
				expect(set.duck_envelope.component().state().stage).to_equal(Stage::RELEASE);
				expect(set.duck_envelope.component().state().pos).to_equal(uint32_t{2'097'096});

				render(set.duck_envelope, n, RunConfig{}.blocks_per_run(n));
				const auto& duck = set.duck_envelope.component();
				expect(duck.state().stage).to_equal(Stage::RELEASE);
				expect(duck.state().pos).to_be_less_than(dsp::fixed::DuckEnvelope::kStageLength);
				expect(static_cast<int32_t>(duck.state().pos >> 7))
				    .to_be_less_than(duck.coefficients().curve_extent16);
			}
		});

		it("shapes and high-passes the delay's feedback in place, as the delay renders it, in passes and as one chain, at every size", _ {
			SpecCases& set = spec_cases();
			for (const std::size_t n : kSizes) {
				for (const bool analog : {true, false}) {
					const DelayFeedbackReference expected = delay_feedback_reference(n, analog, 2, Placement::IN_PLACE);
					expect(std::ranges::count(expected.last_block, 0)).to_be_less_than(std::ptrdiff_t{2});
					// In place, the second block's input is the first's output, not the lanes input again.
					expect(expected.last_block)
					    .not_()
					    .to_equal(delay_feedback_reference(n, analog, 2, Placement::OUT_OF_PLACE).last_block);

					if (analog) {
						render(set.delay_feedback_passes_analog, n, 2);
						expect(stereo_output(n)).to_equal(expected.last_block);
						const auto& high_pass = set.delay_feedback_passes_analog.high_pass();
						expect(high_pass.left().y.raw()).to_equal(expected.memory_l);
						expect(high_pass.right().y.raw()).to_equal(expected.memory_r);

						render(set.delay_feedback_chain_analog, n, 2);
						expect(stereo_output(n)).to_equal(expected.last_block);
						const auto& chain = set.delay_feedback_chain_analog.component();
						expect(dsp::get<1>(chain.left()).y.raw()).to_equal(expected.memory_l);
						expect(dsp::get<1>(chain.right()).y.raw()).to_equal(expected.memory_r);
						expect(dsp::get<0>(chain.coefficients().mode)).to_equal(dsp::fixed::FeedbackShaper::Mode::ANALOG);
					}
					else {
						render(set.delay_feedback_passes_digital, n, 2);
						expect(stereo_output(n)).to_equal(expected.last_block);
						const auto& high_pass = set.delay_feedback_passes_digital.high_pass();
						expect(high_pass.left().y.raw()).to_equal(expected.memory_l);
						expect(high_pass.right().y.raw()).to_equal(expected.memory_r);

						render(set.delay_feedback_chain_digital, n, 2);
						expect(stereo_output(n)).to_equal(expected.last_block);
						const auto& chain = set.delay_feedback_chain_digital.component();
						expect(dsp::get<1>(chain.left()).y.raw()).to_equal(expected.memory_l);
						expect(dsp::get<1>(chain.right()).y.raw()).to_equal(expected.memory_r);
						expect(dsp::get<0>(chain.coefficients().mode)).to_equal(dsp::fixed::FeedbackShaper::Mode::DIGITAL);
						// A digital block holds the response still: its history stays silent, its index at the start.
						const auto& response = dsp::get<0>(chain.left()).response;
						expect(std::ranges::count(response.history, dsp::Q<31>{}))
						    .to_equal(static_cast<std::ptrdiff_t>(std::size(response.history)));
						expect(response.oldest).to_equal(uint32_t{0});
					}
				}
			}
		});

		it("runs the digital chain out of place too, each block from the lanes input, at every size", _ {
			SpecCases& set = spec_cases();
			for (const std::size_t n : kSizes) {
				const DelayFeedbackReference expected = delay_feedback_reference(n, false, 2, Placement::OUT_OF_PLACE);
				render(set.delay_feedback_chain_digital_out_of_place, n, 2);
				expect(stereo_output(n)).to_equal(expected.last_block);
				const auto& chain = set.delay_feedback_chain_digital_out_of_place.component();
				expect(dsp::get<1>(chain.left()).y.raw()).to_equal(expected.memory_l);
				expect(dsp::get<1>(chain.right()).y.raw()).to_equal(expected.memory_r);
				expect(dsp::get<0>(chain.coefficients().mode)).to_equal(dsp::fixed::FeedbackShaper::Mode::DIGITAL);
			}
		});

		it("runs the delay's analog feedback as it shipped, in place, bit for bit the chain's output, at every block size", _ {
			SpecCases& set = spec_cases();
			for (const std::size_t n : kSizes) {
				const std::size_t blocks = RunConfig{}.blocks_per_run(n);
				const DelayFeedbackReference expected = delay_feedback_reference(n, true, blocks, Placement::IN_PLACE);
				render(set.delay_feedback_chain_analog, n, blocks);
				expect(stereo_output(n)).to_equal(expected.last_block);
				const auto& chain = set.delay_feedback_chain_analog.component();

				render(set.delay_feedback_legacy_analog, n, blocks);
				expect(stereo_output(n)).to_equal(expected.last_block);
				const auto& legacy = set.delay_feedback_legacy_analog;
				expect(legacy.high_pass_l()).to_equal(dsp::get<1>(chain.left()).y.raw());
				expect(legacy.high_pass_r()).to_equal(dsp::get<1>(chain.right()).y.raw());
				expect(legacy.high_pass_l()).to_equal(expected.memory_l);
				expect(legacy.high_pass_r()).to_equal(expected.memory_r);
				expect(legacy.drive()).to_equal(kDelayDrive);
				expect(legacy.feedback()).to_equal(kDelayFeedback);
			}
		});

		it("renders each delay whole case as a direct call to the delay's block per block, tapes and all, at every size", _ {
			using dsp::fixed::DelayTape;
			const std::span<const Case> delay = cases(CaseList::DELAY);
			// The calibration loop, the whole cases, then the two feedback chain controls.
			expect(delay.size()).to_equal(kDelayCaseConfigs.size() + 3);
			for (std::size_t i = 0; i < kDelayCaseConfigs.size(); ++i) {
				const DelayWholeConfig& config = kDelayCaseConfigs[i];
				const Case& c = delay[i + 1];
				for (const std::size_t n : kSizes) {
					const std::size_t blocks = RunConfig{}.blocks_per_run(n);
					const DelayWholeReference expected = delay_whole_reference(config, n, blocks);
					c.setup(component_of(c), n);
					for (std::size_t b = 0; b < blocks; ++b) {
						c.block(component_of(c), n);
					}
					const DelayRig& rig = delay_rig();

					expect(stereo_output(n)).to_equal(expected.last_block);
					expect(std::ranges::count(expected.last_block, 0)).to_be_less_than(std::ptrdiff_t{2});
					expect(interleaved({rig.primary.begin(), rig.primary.end()})).to_equal(interleaved(expected.primary));
					expect(rig.primary.head().pos - rig.primary.begin())
					    .to_equal(expected.primary_head.pos - expected.primary.data());
					expect(rig.primary.head().long_pos).to_equal(expected.primary_head.long_pos);
					expect(rig.primary.head().last_short_pos).to_equal(expected.primary_head.last_short_pos);
					expect(delay_feedback_words(rig.processor)).to_equal(expected.feedback);
					expect(std::ranges::count(expected.feedback, 0))
					    .to_be_less_than(static_cast<std::ptrdiff_t>(expected.feedback.size()));
					expect(rig.primary.is_native()).to_equal(config.tape == DelayTapeForm::NATIVE);
					expect(rig.result.wrapped).to_equal(expected.result.wrapped);
					expect(rig.result.secondary_written).to_equal(expected.result.secondary_written);
					expect(rig.primary_storage.size()).to_equal(kDelayStorageSize);
					if (config.growing) {
						const DelayTape* growing = rig.growing;
						expect(growing).to_equal(&rig.secondary);
						expect(interleaved({rig.secondary.begin(), rig.secondary.end()}))
						    .to_equal(interleaved(expected.secondary));
						expect(rig.secondary.head().pos - rig.secondary.begin())
						    .to_equal(expected.secondary_head.pos - expected.secondary.data());
						expect(rig.secondary.head().long_pos).to_equal(expected.secondary_head.long_pos);
						expect(rig.secondary.head().last_short_pos).to_equal(expected.secondary_head.last_short_pos);
						expect(rig.secondary.is_native()).to_be_true();
						// The secondary is written at its native rate, one step per block sample, and never wraps.
						expect(rig.result.secondary_written).to_equal(static_cast<int32_t>(n));
						expect(blocks * n).to_be_less_than(rig.secondary.size());
					}
					else {
						expect(rig.growing).to_be_null();
						expect(rig.secondary.is_active()).to_be_false();
						expect(rig.result.secondary_written).to_equal(int32_t{0});
					}
					// No run reaches the end of the primary, so the read head never wraps.
					expect(rig.result.wrapped).to_be_false();
				}
			}
		});

		it("renders each filter case as a direct call to a filter set per block, its noise draws counted, at every size", _ {
			const std::span<const Case> filters = cases(CaseList::FILTERS);
			// The calibration loop, each filter mono then stereo, the filter sets, the fading 24 dB ladder, then the two
			// feedback chain controls.
			expect(filters.size()).to_equal((2 * kFilterCaseConfigs.size()) + kFilterSetRoutes.size() + 4);
			std::vector<std::tuple<FilterCaseConfig, bool, uint32_t>> runs;
			for (const auto& [config, draws] : kFilterCaseConfigs) {
				runs.emplace_back(config, false, draws);
				runs.emplace_back(config, true, draws);
			}
			for (const dsp::fixed::FilterRoute route : kFilterSetRoutes) {
				runs.emplace_back(filter_set_case(route), true, 1);
			}
			runs.emplace_back(kFilterLow24Fading, true, 1);
			for (std::size_t i = 0; i < runs.size(); ++i) {
				const auto& [config, stereo, draws] = runs[i];
				const Case& c = filters[i + 1];
				expect(c.lanes).to_equal(stereo ? std::size_t{2} : std::size_t{1});
				for (const std::size_t n : kSizes) {
					const std::size_t blocks = RunConfig{}.blocks_per_run(n);
					const FilterReference expected = filter_reference(config, n, stereo, blocks);
					c.setup(component_of(c), n);
					for (std::size_t b = 0; b < blocks; ++b) {
						c.block(component_of(c), n);
					}
					const std::size_t samples = stereo ? 2 * n : n;
					expect(std::vector<int32_t>{raw_lanes_output().begin(),
					                        raw_lanes_output().begin() + static_cast<std::ptrdiff_t>(samples)})
					    .to_equal(expected.last_block);
					expect(std::ranges::count(expected.last_block, 0)).to_be_less_than(std::ptrdiff_t{2});
					expect(filter_rig().gain).to_equal(expected.gain);
					expect(deluge::synth_noise.state()).to_equal(expected.noise);
					expect(deluge::synth_noise.state()).to_equal(noise_after(kFilterNoiseSeed, blocks * samples * draws));
					expect(filter_rig().set.is_low_pass_on()).to_equal(config.low.kind != dsp::fixed::LowPassSlot::Kind::OFF);
					expect(filter_rig().set.is_high_pass_on())
					    .to_equal(config.high.kind != dsp::fixed::HighPassSlot::Kind::OFF);
					// Only the fading case's fade is under way after its block; every other case runs none.
					expect(dsp::fixed::FadeIn::active(filter_rig().set.view().low_fade)).to_equal(config.fading);
				}
			}
		});

		it("renders each compressor case as a direct call to a compressor per block, compressing, at every size", _ {
			const std::span<const Case> list = cases(CaseList::COMPRESSOR);
			// The calibration loop, the four compressor cases, then the two feedback chain controls.
			expect(list.size()).to_equal(kCompressorCaseConfigs.size() + 3);
			for (std::size_t i = 0; i < kCompressorCaseConfigs.size(); ++i) {
				const CompressorCaseConfig& config = kCompressorCaseConfigs[i];
				const Case& c = list[i + 1];
				expect(c.lanes).to_equal(std::size_t{2});
				for (const std::size_t n : kSizes) {
					const std::size_t blocks = RunConfig{}.blocks_per_run(n);
					const CompressorReference expected = compressor_reference(config, n, blocks);
					c.setup(component_of(c), n);
					for (std::size_t b = 0; b < blocks; ++b) {
						c.block(component_of(c), n);
					}
					expect(stereo_output(n)).to_equal(expected.last_block);
					expect(std::ranges::count(expected.last_block, 0)).to_be_less_than(std::ptrdiff_t{2});
					const dsp::fixed::RmsFeedbackCompressor& compressor = compressor_rig().compressor;
					expect(compressor.gain_reduction()).to_equal(expected.compressor.gain_reduction());
					expect(compressor.view().log_rms).to_equal(expected.compressor.view().log_rms);
					expect(compressor.view().mean).to_equal(expected.compressor.view().mean);
					expect(compressor.view().current_volume_l).to_equal(expected.compressor.view().current_volume_l);
					expect(compressor.view().current_volume_r).to_equal(expected.compressor.view().current_volume_r);
					expect(compressor.view().wet).to_equal(config.blend);
					// The timed state: compressing, and the level's sum never wrapped (a wrapped sum's mean is negative).
					expect(compressor.gain_reduction()).to_be_greater_than(uint8_t{0});
					expect(compressor.view().mean).to_be_greater_than(0.0f);
				}
			}
		});

		it("runs tanh<3>, the low-pass and the high-pass as three passes and as one chain, alike, at every block size", _ {
			SpecCases& set = spec_cases();
			for (const std::size_t n : kSizes) {
				uint32_t low = 0;
				int32_t high = 0;
				const std::vector<int32_t> expected = chain3_reference(n, low, high);
				expect(std::ranges::count(expected, 0)).to_be_less_than(std::ptrdiff_t{2});

				render(set.chain3_passes, n, 2);
				expect(std::vector<int32_t>{raw_output().begin(), raw_output().begin() + static_cast<std::ptrdiff_t>(n)})
				    .to_equal(expected);
				expect(set.chain3_passes.low_pass().state().z.raw()).to_equal(static_cast<int32_t>(low));
				expect(set.chain3_passes.high_pass().state().y.raw()).to_equal(high);

				render(set.chain3_fused, n, 2);
				expect(std::vector<int32_t>{raw_output().begin(), raw_output().begin() + static_cast<std::ptrdiff_t>(n)})
				    .to_equal(expected);
				const auto& fused = set.chain3_fused.component();
				expect(dsp::get<1>(fused.state()).z.raw()).to_equal(static_cast<int32_t>(low));
				expect(dsp::get<2>(fused.state()).y.raw()).to_equal(high);
				expect(dsp::get<1>(fused.coefficients()).m.raw()).to_equal(OnePoleLowPassCase::kMoveability.raw());
			}
		});
	});
});

CPPSPEC_SPEC(bench_runner)
