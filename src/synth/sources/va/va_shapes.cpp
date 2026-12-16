/*
 * Copyright © 2017-2023 Synthstrom Audible Limited, 2025 Mark Adams, 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */
#include "synth/sources/va/va_shapes.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/mono.h"
#include "dsp/core/phasor.h"
#include "dsp/core/ramp.h"
#include "dsp/fixed/bandlimited/analog_saw.h"
#include "dsp/fixed/bandlimited/analog_square.h"
#include "dsp/fixed/bandlimited/band_limited_table.h"
#include "dsp/fixed/bandlimited/saw.h"
#include "dsp/fixed/bandlimited/square.h"
#include "dsp/fixed/bandlimited/triangle.h"
#include "dsp/fixed/osc/band_limited_table_oscillator.h"
#include "dsp/fixed/osc/crude_oscillators.h"
#include "dsp/fixed/osc/pulse_oscillator.h"
#include "dsp/fixed/sync/resetter.h"
#include "dsp/fixed/sync/sync_windower.h"
#include "dsp/fixed/sync/synced_oscillator.h"
#include "dsp/fixed/sync/synced_phasor.h"
#include "dsp/fixed/tables/sine_small.h"
#include "dsp/fixed/vca/amplitude.h"
#include "dsp/fixed/vca/crude_amplitude.h"
#include "synth/sources/source.h"
#include "synth/types/osc_type.h"
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace deluge::synth::va_shape {
namespace {
namespace fixed = deluge::dsp::fixed;
using deluge::dsp::Phasor;
using deluge::dsp::Ramp;
using deluge::dsp::UQ;

/// A phase or increment word, from the controls or the pulse rewrites' word arithmetic, as the phasors take it.
constexpr UQ<32> uq32(uint32_t raw) {
	return UQ<32>::from_raw(raw);
}

// Phase is UQ0.32 — the whole uint32 range is one cycle — so these name the cycle fractions the rewrites add to
// or subtract from a phase. Using them (rather than the bare magic numbers) keeps the arithmetic byte-identical.
constexpr uint32_t kHalfCycle = 2147483648u;         // 2^31
constexpr uint32_t kThreeQuarterCycle = 3221225472u; // 3 · 2^30
constexpr uint32_t kQuarterCycle = 1073741824u;      // 2^30

// The triangle drops to its crude (aliasing) render below this phase increment — i.e. below this pitch the
// band-limited table is overkill, so the cheap ramp is used instead. The increment word is about 711 Hz at 44.1 kHz.
constexpr UQ<32> kTriangleCrudeIncrement = UQ<32>::from_raw(69273666u);

// The crude↔band-limited gate works off the band-ladder index: render crude once the band index falls within
// this margin of the dire-CPU threshold (a lower band needs less anti-aliasing, so aliasing is acceptable).
constexpr int32_t kQualityMargin = 6;

// Analog-saw tables 8 and up are already quite saw-shaped, so when CPU is dire those bands may be replaced by the
// cheap digital saw without sounding too different.
constexpr int32_t kAnalogSawDowngradeBand = 8;

/// How a shape's un-amplified ("standalone") output relates to the raw value its VCA consumes: band-limited /
/// pulse waves emit final-scale directly; the crude saw/square emit double (standalone >> 1); the crude triangle
/// emits half (standalone << 1).
enum class Standalone { Direct, Halve, Double };

/// @brief The per-block resolution of pulse-width + hard-sync into the values the render path actually consumes.
///
/// Under pulse-width modulation the saw/sine/
/// triangle/analog-square rewrite their render phase to a higher rate and hard-sync to their own untouched-rate
/// phase, so a "pulse" is two ramps stitched at the width. @ref render is the (possibly rewritten) phasor the
/// oscillator advances; @ref sync is the effective sync master (the real one, or the pulse-induced self-sync);
/// @ref retrigger is the per-wave-tweaked retrigger phase.
struct Resolved {
	Phasor render;
	std::optional<Phasor> sync;
	UQ<32> retrigger;
};

/// Pulse-width-as-sync, "multiply" family (saw / sine / triangle, and the digital-saw fallback of analog saw):
/// the render phase/increment are scaled up so one rewritten cycle spans the pulse width, and the wave hard-syncs
/// to its own original-rate phase. @p resetter_tweak shifts that self-sync master's phase before it is used (saw
/// +half cycle, sine −3/4 cycle, triangle none); @p retrigger is added to the rewritten phase and carried to the
/// sync render.
Resolved multiply_pulse_sync(Phasor original, uint32_t pulse_width, uint32_t retrigger, uint32_t resetter_tweak) {
	const uint32_t resetter_phase = original.phase().raw() + resetter_tweak;
	const uint32_t resetter_increment = original.increment().raw();
	const PulseRewrite rewrite = multiply_pulse_rewrite(pulse_width, resetter_phase, resetter_increment);
	const uint32_t render_phase = rewrite.phase + retrigger;
	const uint32_t render_increment = rewrite.increment;

	return Resolved{.render = Phasor{uq32(render_phase), uq32(render_increment)},
	                .sync = Phasor{uq32(resetter_phase), uq32(resetter_increment)},
	                .retrigger = uq32(retrigger)};
}

} // namespace

PulseRewrite multiply_pulse_rewrite(uint32_t pulse_width, uint32_t resetter_phase, uint32_t resetter_increment) {
	using deluge::dsp::Q;
	const uint32_t pulse_width_abs = (static_cast<int32_t>(pulse_width) >= 0) ? pulse_width : -pulse_width;

	// Half the phase, read as signed Q31; the last little bit of the cycle counts as the next one's negative start,
	// half a cycle less, wrapping
	auto resetter_to_multiply = deluge::dsp::reinterpret_bits<Q<31>>(as_floor<UQ<31>>(uq32(resetter_phase)));
	if (resetter_phase >= (uint32_t)-(resetter_increment >> 1)) {
		resetter_to_multiply =
		    sub_wrap(resetter_to_multiply, Q<31>::min()); // half a cycle, 2^31, wraps to Q31's minimum
	}

	// Half the width plus a quarter cycle, read as Q31; the rounded products moved up by 3, their words the render
	// phase and increment
	const auto half_width = Q<31>::from_raw(static_cast<int32_t>((pulse_width_abs >> 1) + kQuarterCycle));
	const auto half_increment = Q<31>::from_raw(static_cast<int32_t>(resetter_increment >> 1));
	return {.phase = static_cast<uint32_t>(scale_shl_wrap<3>(mul_r(half_width, resetter_to_multiply)).raw()),
	        .increment = static_cast<uint32_t>(scale_shl_wrap<3>(mul_r(half_width, half_increment)).raw())};
}

namespace {

/// Pulse-width-as-sync, "divide" family (analog square only): the same idea, but the render rate is derived by
/// dividing the phase by the (half-)width rather than multiplying. No resetter tweak.
Resolved divide_pulse_sync(Phasor original, uint32_t pulse_width, uint32_t retrigger) {
	const uint32_t resetter_phase = original.phase().raw();
	const uint32_t resetter_increment = original.increment().raw();
	const uint32_t pulse_width_abs = (static_cast<int32_t>(pulse_width) >= 0) ? pulse_width : -pulse_width;

	auto resetter_to_divide = static_cast<int64_t>(static_cast<uint64_t>(resetter_phase) << 30);
	if (resetter_phase >= (uint32_t)-(resetter_increment >> 1)) {
		resetter_to_divide -= int64_t{1} << 62;
	}

	const uint32_t render_phase =
	    resetter_to_divide / static_cast<int32_t>((pulse_width_abs + kHalfCycle) >> 1) + retrigger;
	const uint32_t render_increment =
	    (static_cast<uint64_t>(resetter_increment) << 31) / (pulse_width_abs + kHalfCycle);

	return Resolved{.render = Phasor{uq32(render_phase), uq32(render_increment)},
	                .sync = Phasor{uq32(resetter_phase), uq32(resetter_increment)},
	                .retrigger = uq32(retrigger)};
}

/// Resolve a "multiply-family" wave's pulse/sync: a real sync wins (no pulse rewrite); otherwise a non-zero
/// pulse-width becomes self-sync via @ref multiplyPulseSync; otherwise the original phasor renders straight.
Resolved resolve_multiply(Phasor original, const BlockControls& controls, uint32_t retrigger, uint32_t resetter_tweak) {
	if (!controls.sync && controls.pulse_width != 0) {
		return multiply_pulse_sync(original, controls.pulse_width, retrigger, resetter_tweak);
	}
	return Resolved{.render = original, .sync = controls.sync, .retrigger = uq32(retrigger)};
}

/// out = (scratch · amplitude) + out — the DSP library Amplitude mixer with a ramped amplitude vector. The hard-sync
/// arms render the wave into `scratch`, then mix it into `output`'s prior contents (the normal voice path).
void mix_through_vca(Ramp amplitude, std::span<dsp::Q<31>> output, std::span<dsp::Q<31>> scratch) {
	dsp::Mono<fixed::Amplitude> vca{fixed::Amplitude::of(amplitude)};
	vca.render_block(scratch, output, output);
}

/// Render `osc`'s raw wave, then either scale-and-mix it through its VCA (when amplitude applies) or write the
/// standalone wave (rescaled per @p scale) straight out. `make_vca` builds the VCA only when it is needed.
template <typename Osc, typename MakeVca>
void render_through_vca(Osc& osc, MakeVca make_vca, Standalone scale, bool apply_amplitude,
                        std::span<dsp::Q<31>> output, std::span<dsp::Q<31>> scratch) {
	if (apply_amplitude) {
		osc.render_block(scratch);
		auto vca = make_vca();
		vca.render_block(scratch, output, output);
	}
	else {
		osc.render_block(output);
		if (scale == Standalone::Halve) {
			for (auto& sample : output) {
				sample = halve_floor(sample);
			}
		}
		else if (scale == Standalone::Double) {
			for (auto& sample : output) {
				sample = scale_shl_wrap<1>(sample);
			}
		}
	}
}

/// Render a band-limited wave — a BandLimitedTableOscillator picks the band of `bands` for `selection_increment`
/// — straight or hard-synced, then apply amplitude. The sync arm crossfades the seam (SyncedOscillator) and
/// reports its advanced phase back through `phasor`.
void render_band_limited(const fixed::BandlimitedTable& bands, UQ<32> selection_increment, Ramp amplitude,
                         const std::optional<Phasor>& sync, UQ<32> retrigger, bool apply_amplitude,
                         std::span<dsp::Q<31>> output, std::span<dsp::Q<31>> scratch, Phasor& phasor) {
	if (sync) {
		std::span<dsp::Q<31>> dst = apply_amplitude ? scratch : output;
		fixed::SyncedOscillator<fixed::BandLimitedTableOscillator> osc{
		    {.bands = &bands, .increment = phasor.increment(), .selection_increment = selection_increment},
		    phasor.phase(),
		    phasor.increment(),
		    fixed::Resetter{.phase = sync->phase(), .phase_increment = sync->increment()},
		    retrigger};
		osc.render_block(dst);
		phasor.seek(osc.phase());
		mix_through_vca(amplitude, output, scratch);
	}
	else {
		auto osc = dsp::Mono<fixed::BandLimitedTableOscillator>{
		    {.bands = &bands, .increment = phasor.increment(), .selection_increment = selection_increment}};
		osc.on<&fixed::BandLimitedTableOscillator::seek>(phasor.phase());
		render_through_vca(
		    osc, [&] { return dsp::Mono<fixed::Amplitude>{fixed::Amplitude::of(amplitude)}; }, Standalone::Direct,
		    apply_amplitude, output, scratch);
	}
}

/// The perfect pulse: ring-modulate two band-limited squares offset by the pulse width. It runs at half the phase
/// rate (the legacy pulse trick), so a synced phase is doubled back before being reported. @p pulse_width is the
/// width already offset by half a cycle; @p band_select is the (mildly band-limited) increment that picks the band.
void render_perfect_pulse(Ramp amplitude, uint32_t pulse_width, UQ<32> band_select, const std::optional<Phasor>& sync,
                          UQ<32> retrigger, bool apply_amplitude, std::span<dsp::Q<31>> output,
                          std::span<dsp::Q<31>> scratch, Phasor& phasor) {
	// The width's word, halved and negated, is the phase between the two squares
	const UQ<32> phase_offset = uq32(-(pulse_width >> 1));
	const UQ<32> phase = scale_shr_floor<1>(phasor.phase());
	const UQ<32> increment = scale_shr_floor<1>(phasor.increment());
	// The band ladder picks a band from the increment's word
	const fixed::PulseOscillator::Settings pulse_settings{
	    .table = fixed::square_bandlimited_table().select(band_select.raw()),
	    .increment = increment,
	    .phase_offset = phase_offset};
	if (sync) {
		std::span<dsp::Q<31>> dst = apply_amplitude ? scratch : output;
		fixed::SyncedOscillator<fixed::PulseOscillator> osc{
		    pulse_settings, phase, increment,
		    fixed::Resetter{.phase = sync->phase(), .phase_increment = sync->increment()}, retrigger};
		osc.render_block(dst);
		phasor.seek(scale_shl_wrap<1>(osc.phase()));
		mix_through_vca(amplitude, output, scratch);
	}
	else {
		auto pulse = dsp::Mono<fixed::PulseOscillator>{pulse_settings};
		pulse.on<&fixed::PulseOscillator::seek>(phase);
		pulse.render_block(apply_amplitude ? scratch : output);
		if (apply_amplitude) {
			mix_through_vca(amplitude, output, scratch);
		}
	}
}

/// The crude↔band-limited gate for saw/square: drop to the cheap aliasing render once the band index for
/// @p selection_increment is within @ref kQualityMargin of the dire-CPU threshold.
[[nodiscard]] bool use_crude(UQ<32> selection_increment, int32_t cpu_direness) {
	// The band ladder picks a band from the increment's word
	return fixed::get_table_number(selection_increment.raw()).first < cpu_direness + kQualityMargin;
}

} // namespace

void Sine::render_block(const BlockControls& controls, std::span<dsp::Q<31>> output, std::span<dsp::Q<31>> scratch) {
	// Sine has no aliasing — a single band (the small sine table) covers every pitch.
	static constexpr std::array<fixed::Band, 1> kSineBand{
	    {{.table = deluge::dsp::fixed::tables::kSineSmall.data(), .magnitude = 8, .max_phase_increment = 0xFFFFFFFFu}}};
	static constexpr fixed::BandlimitedTable kSineTable{kSineBand};
	// Retrigger shifts a quarter-cycle past half (3/4 cycle); its pulse-as-sync self-sync master shifts back 3/4.
	const uint32_t retrigger = controls.retrigger_phase + kThreeQuarterCycle;
	Resolved r = resolve_multiply(phasor_, controls, retrigger, 0u - kThreeQuarterCycle);
	render_band_limited(kSineTable, r.render.increment(), controls.amplitude, r.sync, r.retrigger,
	                    controls.apply_amplitude, output, scratch, r.render);
	phasor_.seek(r.render.phase());
}

void Triangle::render_block(const BlockControls& controls, std::span<dsp::Q<31>> output,
                            std::span<dsp::Q<31>> scratch) {
	// Triangle takes no retrigger or self-sync resetter tweak.
	Resolved r = resolve_multiply(phasor_, controls, controls.retrigger_phase, 0u);
	if (r.render.increment() < kTriangleCrudeIncrement || controls.cpu_direness >= 7) {
		// Crude triangle: half-scale fed to a doubled-amplitude VCA, so the standalone output is doubled back.
		auto make_vca = [&] { return fixed::CrudeAmplitude{scale_shl_wrap<1>(controls.amplitude)}; };
		if (r.sync) {
			fixed::CrudeTriangle osc{fixed::SyncedPhasor{r.render, *r.sync, r.retrigger}};
			render_through_vca(osc, make_vca, Standalone::Double, controls.apply_amplitude, output, scratch);
			phasor_.seek(osc.phase());
		}
		else {
			fixed::CrudeTriangle osc{r.render};
			render_through_vca(osc, make_vca, Standalone::Double, controls.apply_amplitude, output, scratch);
		}
		return;
	}
	render_band_limited(fixed::triangle_bandlimited_table(), r.render.increment(), controls.amplitude, r.sync,
	                    r.retrigger, controls.apply_amplitude, output, scratch, r.render);
	phasor_.seek(r.render.phase());
}

void Saw::render_block(const BlockControls& controls, std::span<dsp::Q<31>> output, std::span<dsp::Q<31>> scratch) {
	// Retrigger shifts half a cycle; its pulse-as-sync self-sync master shifts the same.
	const uint32_t retrigger = controls.retrigger_phase + kHalfCycle;
	Resolved r = resolve_multiply(phasor_, controls, retrigger, kHalfCycle);
	// The crude/band-limited choice (and band selection) is on the *original* pitch, not the rewritten pulse rate.
	if (use_crude(phasor_.increment(), controls.cpu_direness)) {
		// Crude saw: the phase ramp itself (full scale), so the standalone output is halved.
		auto make_vca = [&] { return fixed::CrudeAmplitude{controls.amplitude}; };
		if (r.sync) {
			fixed::CrudeSaw osc{fixed::SyncedPhasor{r.render, *r.sync, r.retrigger}};
			render_through_vca(osc, make_vca, Standalone::Halve, controls.apply_amplitude, output, scratch);
			phasor_.seek(osc.phase());
		}
		else {
			fixed::CrudeSaw osc{r.render};
			render_through_vca(osc, make_vca, Standalone::Halve, controls.apply_amplitude, output, scratch);
		}
		return;
	}
	render_band_limited(fixed::saw_bandlimited_table(), phasor_.increment(), scale_shl_wrap<1>(controls.amplitude),
	                    r.sync, r.retrigger, controls.apply_amplitude, output, scratch, r.render);
	phasor_.seek(r.render.phase());
}

void Square::render_block(const BlockControls& controls, std::span<dsp::Q<31>> output, std::span<dsp::Q<31>> scratch) {
	// The square's pulse is the *perfect* pulse (not pulse-as-sync), so its render phase is never rewritten — only
	// a real sync resets it. The width is offset half a cycle, and the band is mildly limited (×0.6) when pulsing.
	const bool pulse_wave = (controls.pulse_width != 0);
	const uint32_t square_pulse_width = controls.pulse_width + kHalfCycle;
	// Raw: the mild band limit scales the increment's word in floating point
	const UQ<32> band_select =
	    pulse_wave ? uq32(static_cast<uint32_t>(phasor_.increment().raw() * 0.6)) : phasor_.increment();

	if (use_crude(band_select, controls.cpu_direness)) {
		// Crude square: full-scale, so the standalone output is halved.
		auto make_vca = [&] { return fixed::CrudeAmplitude{controls.amplitude}; };
		if (controls.sync) {
			fixed::CrudeSquare osc{fixed::SyncedPhasor{phasor_, *controls.sync, uq32(controls.retrigger_phase)},
			                       square_pulse_width};
			render_through_vca(osc, make_vca, Standalone::Halve, controls.apply_amplitude, output, scratch);
			phasor_.seek(osc.phase());
		}
		else {
			fixed::CrudeSquare osc{phasor_, square_pulse_width};
			render_through_vca(osc, make_vca, Standalone::Halve, controls.apply_amplitude, output, scratch);
		}
		return;
	}
	if (pulse_wave) {
		render_perfect_pulse(scale_shl_wrap<1>(controls.amplitude), square_pulse_width, band_select, controls.sync,
		                     uq32(controls.retrigger_phase), controls.apply_amplitude, output, scratch, phasor_);
		return;
	}
	render_band_limited(fixed::square_bandlimited_table(), phasor_.increment(), scale_shl_wrap<1>(controls.amplitude),
	                    controls.sync, uq32(controls.retrigger_phase), controls.apply_amplitude, output, scratch,
	                    phasor_);
}

void AnalogSaw::render_block(const BlockControls& controls, std::span<dsp::Q<31>> output,
                             std::span<dsp::Q<31>> scratch) {
	// At a high band number on a dire CPU, downgrade to the crude digital saw. The downgrade keeps the digital
	// saw's self-sync resetter tweak (+half cycle) but — matching the legacy — *not* its retrigger tweak (the
	// analog saw never gets that). The decision is on the original pitch.
	// The band ladder picks a band from the increment's word
	const int32_t table_number = fixed::get_table_number(phasor_.increment().raw()).first;
	const bool downgrade =
	    (table_number >= kAnalogSawDowngradeBand && table_number < controls.cpu_direness + kQualityMargin);
	if (downgrade) {
		Resolved r = resolve_multiply(phasor_, controls, controls.retrigger_phase, kHalfCycle);
		auto make_vca = [&] { return fixed::CrudeAmplitude{controls.amplitude}; };
		if (r.sync) {
			fixed::CrudeSaw osc{fixed::SyncedPhasor{r.render, *r.sync, r.retrigger}};
			render_through_vca(osc, make_vca, Standalone::Halve, controls.apply_amplitude, output, scratch);
			phasor_.seek(osc.phase());
		}
		else {
			fixed::CrudeSaw osc{r.render};
			render_through_vca(osc, make_vca, Standalone::Halve, controls.apply_amplitude, output, scratch);
		}
		return;
	}
	// Genuine analog saw: band-limited, no resetter or retrigger tweak.
	Resolved r = resolve_multiply(phasor_, controls, controls.retrigger_phase, 0u);
	render_band_limited(fixed::analog_saw_bandlimited_table(), phasor_.increment(),
	                    scale_shl_wrap<1>(controls.amplitude), r.sync, r.retrigger, controls.apply_amplitude, output,
	                    scratch, r.render);
	phasor_.seek(r.render.phase());
}

void AnalogSquare::render_block(const BlockControls& controls, std::span<dsp::Q<31>> output,
                                std::span<dsp::Q<31>> scratch) {
	// Analog square's pulse-as-sync uses the "divide" rewrite; no retrigger or resetter tweak.
	Resolved r = (controls.sync || controls.pulse_width == 0)
	                 ? Resolved{.render = phasor_, .sync = controls.sync, .retrigger = uq32(controls.retrigger_phase)}
	                 : divide_pulse_sync(phasor_, controls.pulse_width, controls.retrigger_phase);
	render_band_limited(fixed::analog_square_bandlimited_table(), phasor_.increment(),
	                    scale_shl_wrap<1>(controls.amplitude), r.sync, r.retrigger, controls.apply_amplitude, output,
	                    scratch, r.render);
	phasor_.seek(r.render.phase());
}

bool is_virtual_analog(OscType type) {
	// The six VA waves are the first OscType entries, up to AnalogSaw2; Wavetable and above are not.
	return std::to_underlying(type) <= std::to_underlying(OscType::AnalogSaw2);
}

Wave wave_for(OscType type) {
	switch (type) {
	case OscType::Triangle:
		return Wave::Triangle;
	case OscType::Square:
		return Wave::Square;
	case OscType::Saw:
		return Wave::Saw;
	case OscType::AnalogSaw2:
		return Wave::AnalogSaw;
	case OscType::AnalogSquare:
		return Wave::AnalogSquare;
	default: // SINE
		return Wave::Sine;
	}
}

uint32_t initial_phase_for_zero(OscType type) {
	return type == OscType::Triangle ? 1073741824u : 0u;
}

} // namespace deluge::synth::va_shape
