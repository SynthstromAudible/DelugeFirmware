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
module deluge.instruments.classic.audio.sources;

import std.compat;
import deluge.base.numeric.divide;
import deluge.dsp.core;
import deluge.dsp.drivers;
import deluge.dsp.fixed.bandlimited;
import deluge.dsp.fixed.osc;
import deluge.dsp.fixed.tables;
import deluge.dsp.fixed.vca;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.types;

namespace deluge::instruments::classic::audio::sources::va {
namespace {
namespace fixed = deluge::dsp::fixed;
using dsp::Phasor;
using dsp::Q;
using dsp::Ramp;
using dsp::UQ;

// Cycle fractions, UQ0.32
constexpr UQ<32> kQuarterCycle = dsp::uq<32>(0.25);
constexpr UQ<32> kHalfCycle = dsp::uq<32>(0.5);
constexpr UQ<32> kThreeQuarterCycle = dsp::uq<32>(0.75);

// Below this increment, about 711 Hz at 44.1 kHz, the triangle's band-limited table is overkill and the crude ramp
// renders it
constexpr UQ<32> kTriangleCrudeIncrement = dsp::uq<32>(69273666.0 / 0x1p32);
// The triangle renders crude at this CPU direness and above, whatever its pitch
constexpr int32_t kTriangleCrudeDireness = 7;

// Saw and square render crude once their band index is within this margin of the dire-CPU threshold: a lower band
// needs less anti-aliasing, so its aliasing is acceptable
constexpr int32_t kQualityMargin = 6;

// The analog saw's bands from 8 up are already saw-like, so on a dire CPU the digital saw may stand in for them
constexpr int32_t kAnalogSawDowngradeBand = 8;

// The square's band ladder is read at this fraction of its pitch when it pulses: a mild band limit
constexpr double kPulseBandScale = 0.6;

/// How a wave's standalone (un-amplified) output relates to what its VCA takes: the band-limited and pulse waves
/// emit their final scale; the crude saw and square emit double (halved standalone); the crude triangle half
/// (doubled standalone).
enum class Standalone : uint8_t { Direct, Halve, Double };

/// The block's pulse width: the controls carry it as a two's complement Q0.31 word.
Q<31> pulse_width_of(const backend::BlockControls& controls) {
	return Q<31>::from_raw(std::bit_cast<int32_t>(controls.pulse_width));
}

/// The block's (re)trigger phase: the controls carry it as a UQ0.32 word.
UQ<32> retrigger_of(const backend::BlockControls& controls) {
	return UQ<32>::from_raw(controls.retrigger_phase);
}

/// The magnitude of @p width, saturating: -1.0 reads as 1 - 2^-31, the magnitude of the next width up.
Q<31> pulse_magnitude(Q<31> width) {
	return width < Q<31>{} ? neg_sat(width) : width;
}

/// Whether @p phase lies within half an increment of the wrap. Hard sync resets at the master's wrap, so that last
/// sliver of a cycle counts as the start of the next. Empty when half the increment is 0.
bool in_wrap_window(UQ<32> phase, UQ<32> increment) {
	return add_wrap(phase, scale_shr_floor<1>(increment)) < phase; // phase + increment / 2 carries past one cycle
}

/// Half of @p x, read as a signed Q0.31: a phase's upper half of the cycle reads negative.
Q<31> half_as_signed(UQ<32> x) {
	return dsp::reinterpret_bits<Q<31>>(as_floor<dsp::UQ<31>>(x));
}

/// The multiply rewrite's product, moved up by 3, as a UQ0.32 phase or increment: its word is the result's.
UQ<32> rewritten(Q<30> product) {
	return dsp::reinterpret_bits<UQ<32>>(scale_shl_wrap<3>(product));
}

/// A block's pulse and sync, resolved into what the render runs.
struct Resolved {
	Phasor render;              ///< The phasor the oscillator runs: rewritten under pulse-as-sync, else the wave's own
	std::optional<Phasor> sync; ///< The sync master: the block's real one, or the wave's own phase under pulse-as-sync
	UQ<32> retrigger;           ///< The phase a sync resets to
};

/// The multiply family's resolution (sine, triangle, saw, the analog saw's crude stand-in): a real sync wins; else a
/// pulse width rewrites the render phasor and syncs it to the wave's own phase, shifted by @p resetter_tweak; else
/// the wave renders as it is.
Resolved resolve_multiply(Phasor original, const backend::BlockControls& controls, UQ<32> retrigger,
                          UQ<32> resetter_tweak) {
	if (controls.sync || controls.pulse_width == 0) {
		return {.render = original, .sync = controls.sync, .retrigger = retrigger};
	}
	const Phasor master{add_wrap(original.phase(), resetter_tweak), original.increment()};
	const Phasor rewrite = multiply_pulse_rewrite(pulse_width_of(controls), master);
	return {.render = Phasor{add_wrap(rewrite.phase(), retrigger), rewrite.increment()},
	        .sync = master,
	        .retrigger = retrigger};
}

/// The analog square's resolution: as @ref resolve_multiply, but the render phase and increment are the master's
/// divided by the width, and no tweak.
Resolved resolve_divide(Phasor original, const backend::BlockControls& controls, UQ<32> retrigger) {
	if (controls.sync || controls.pulse_width == 0) {
		return {.render = original, .sync = controls.sync, .retrigger = retrigger};
	}
	// The width's magnitude plus half a cycle: in [2^31, 2^32), so neither divisor is 0
	const uint64_t width = static_cast<uint64_t>(pulse_magnitude(pulse_width_of(controls)).raw()) + (uint64_t{1} << 31);
	// The phase, UQ0.32, scaled by 2^30 (a 64-bit numerator); the wrap window's sliver one cycle (2^62) back
	int64_t phase = static_cast<int64_t>(uint64_t{original.phase().raw()} << 30);
	if (in_wrap_window(original.phase(), original.increment())) {
		phase -= int64_t{1} << 62;
	}
	// The quotients are UQ0.32 words, wrapping
	const auto render_phase =
	    UQ<32>::from_raw(static_cast<uint32_t>(base::numeric::trunc_div(phase, static_cast<int64_t>(width >> 1))));
	const auto render_increment = UQ<32>::from_raw(static_cast<uint32_t>(base::numeric::trunc_div(
	    static_cast<int64_t>(uint64_t{original.increment().raw()} << 31), static_cast<int64_t>(width))));
	return {.render = Phasor{add_wrap(render_phase, retrigger), render_increment},
	        .sync = original,
	        .retrigger = retrigger};
}

/// out += scratch · amplitude: the ramped VCA mixing a render into the block.
void mix_through_vca(Ramp amplitude, std::span<Q<31>> output, std::span<Q<31>> scratch) {
	dsp::Mono<fixed::Amplitude> vca{fixed::Amplitude::of(amplitude)};
	vca.render_block(scratch, output, output);
}

/// Renders @p osc either through the VCA @p make_vca builds, mixed into @p output, or standalone, rescaled per
/// @p scale.
template <typename Osc, typename MakeVca>
void render_through_vca(Osc& osc, MakeVca make_vca, Standalone scale, bool apply_amplitude, std::span<Q<31>> output,
                        std::span<Q<31>> scratch) {
	if (apply_amplitude) {
		osc.render_block(scratch);
		auto vca = make_vca();
		vca.render_block(scratch, output, output);
		return;
	}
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

/// A crude wave over @p resolved: synced to its master when it has one, else free-running.
/// @return Where the synced phase ended; none when the wave ran free.
template <template <typename> class Crude, typename MakeVca, typename... Args>
std::optional<UQ<32>> render_crude(const Resolved& resolved, MakeVca make_vca, Standalone scale, bool apply_amplitude,
                                   std::span<Q<31>> output, std::span<Q<31>> scratch, Args... args) {
	if (resolved.sync) {
		Crude<fixed::SyncedPhasor> osc{fixed::SyncedPhasor{resolved.render, *resolved.sync, resolved.retrigger},
		                               args...};
		render_through_vca(osc, make_vca, scale, apply_amplitude, output, scratch);
		return osc.phase();
	}
	Crude<Phasor> osc{resolved.render, args...};
	render_through_vca(osc, make_vca, scale, apply_amplitude, output, scratch);
	return std::nullopt;
}

/// A band-limited wave (@p bands, the band picked for @p selection_increment) over @p resolved, synced or free, then
/// its VCA. The synced arm crossfades the seam.
/// @return Where the synced phase ended; none when the wave ran free.
std::optional<UQ<32>> render_band_limited(const fixed::BandlimitedTable& bands, UQ<32> selection_increment,
                                          Ramp amplitude, const Resolved& resolved, bool apply_amplitude,
                                          std::span<Q<31>> output, std::span<Q<31>> scratch) {
	const Phasor& phasor = resolved.render;
	const fixed::BandLimitedTableOscillator::Settings settings{
	    .bands = &bands, .increment = phasor.increment(), .selection_increment = selection_increment};
	if (resolved.sync) {
		fixed::SyncedOscillator<fixed::BandLimitedTableOscillator> osc{
		    settings, phasor.phase(), phasor.increment(),
		    fixed::Resetter{.phase = resolved.sync->phase(), .phase_increment = resolved.sync->increment()},
		    resolved.retrigger};
		osc.render_block(apply_amplitude ? scratch : output);
		if (apply_amplitude) {
			mix_through_vca(amplitude, output, scratch);
		}
		return osc.phase();
	}
	auto osc = dsp::Mono<fixed::BandLimitedTableOscillator>{settings};
	osc.on<&fixed::BandLimitedTableOscillator::seek>(phasor.phase());
	render_through_vca(
	    osc, [&] { return dsp::Mono<fixed::Amplitude>{fixed::Amplitude::of(amplitude)}; }, Standalone::Direct,
	    apply_amplitude, output, scratch);
	return std::nullopt;
}

/// The perfect pulse: two band-limited squares @p width apart, ring-modulated, at half the phase rate (so a synced
/// phase is doubled back), the band picked for @p band_select.
/// @param width The square's duty as a phase, UQ0.32: the width offset by half a cycle.
/// @return Where the synced phase ended; none when the wave ran free.
std::optional<UQ<32>> render_perfect_pulse(Ramp amplitude, UQ<32> width, UQ<32> band_select, const Phasor& phasor,
                                           const std::optional<Phasor>& sync, UQ<32> retrigger, bool apply_amplitude,
                                           std::span<Q<31>> output, std::span<Q<31>> scratch) {
	const UQ<32> increment = scale_shr_floor<1>(phasor.increment());
	const fixed::PulseOscillator::Settings settings{// The band ladder reads the increment's word
	                                                .table =
	                                                    fixed::square_bandlimited_table().select(band_select.raw()),
	                                                .increment = increment,
	                                                .phase_offset = neg_wrap(scale_shr_floor<1>(width))};
	if (sync) {
		fixed::SyncedOscillator<fixed::PulseOscillator> osc{
		    settings, scale_shr_floor<1>(phasor.phase()), increment,
		    fixed::Resetter{.phase = sync->phase(), .phase_increment = sync->increment()}, retrigger};
		osc.render_block(apply_amplitude ? scratch : output);
		if (apply_amplitude) {
			mix_through_vca(amplitude, output, scratch);
		}
		return scale_shl_wrap<1>(osc.phase());
	}
	auto pulse = dsp::Mono<fixed::PulseOscillator>{settings};
	pulse.on<&fixed::PulseOscillator::seek>(scale_shr_floor<1>(phasor.phase()));
	pulse.render_block(apply_amplitude ? scratch : output);
	if (apply_amplitude) {
		mix_through_vca(amplitude, output, scratch);
	}
	return std::nullopt;
}

/// The band index the ladder picks for @p increment.
int32_t band_for(UQ<32> increment) {
	return fixed::get_table_number(increment.raw()).first; // the ladder reads the increment's word
}

/// Whether a saw or square at @p selection_increment renders crude on a CPU this dire.
bool use_crude(UQ<32> selection_increment, int32_t cpu_direness) {
	return band_for(selection_increment) < cpu_direness + kQualityMargin;
}

/// The next block's start: where a real sync left the phase, else @p start advanced by the block.
UQ<32> next_phase(const backend::BlockControls& controls, std::optional<UQ<32>> synced_end, UQ<32> start,
                  UQ<32> increment, std::size_t samples) {
	if (controls.sync.has_value() && synced_end.has_value()) {
		return *synced_end;
	}
	return dsp::advanced(start, increment, static_cast<uint32_t>(samples));
}

} // namespace

Phasor multiply_pulse_rewrite(Q<31> pulse_width, Phasor master) {
	// Half the phase as a signed Q0.31; the wrap window's sliver half a cycle (Q0.31's -1.0) back, wrapping
	Q<31> half_phase = half_as_signed(master.phase());
	if (in_wrap_window(master.phase(), master.increment())) {
		half_phase = sub_wrap(half_phase, Q<31>::min());
	}
	const Q<31> half_increment = half_as_signed(master.increment());
	// Half the width plus a quarter cycle, below 1.0 since the magnitude saturates
	const Q<31> scale = add_wrap(halve_floor(pulse_magnitude(pulse_width)), dsp::q<31>(0.5));
	return Phasor{rewritten(mul_r(scale, half_phase)), rewritten(mul_r(scale, half_increment))};
}

std::optional<Wave> wave_for(types::OscType type) {
	switch (type) {
	case types::OscType::Sine:
		return Wave::Sine;
	case types::OscType::Triangle:
		return Wave::Triangle;
	case types::OscType::Square:
		return Wave::Square;
	case types::OscType::AnalogSquare:
		return Wave::AnalogSquare;
	case types::OscType::Saw:
		return Wave::Saw;
	case types::OscType::AnalogSaw2:
		return Wave::AnalogSaw;
	default:
		return std::nullopt;
	}
}

UQ<32> zero_crossing_phase(types::OscType type) {
	return type == types::OscType::Triangle ? kQuarterCycle : UQ<32>{};
}

template <>
void Shape<Wave::Sine>::render_block(const backend::BlockControls& controls, std::span<Q<31>> output,
                                     std::span<Q<31>> scratch) {
	static constexpr std::array<fixed::Band, 1> kSineBand{
	    {{.table = fixed::tables::kSineSmall.data(), .magnitude = 8, .max_phase_increment = 0xFFFFFFFFu}}};
	static constexpr fixed::BandlimitedTable kSineTable{kSineBand};
	const UQ<32> start = phase();
	// The retrigger is three quarters of a cycle on; the self-sync master three quarters back
	const Resolved r = resolve_multiply(phasor_, controls, add_wrap(retrigger_of(controls), kThreeQuarterCycle),
	                                    sub_wrap(UQ<32>{}, kThreeQuarterCycle));
	const auto end = render_band_limited(kSineTable, r.render.increment(), controls.amplitude, r,
	                                     controls.apply_amplitude, output, scratch);
	seek(next_phase(controls, end, start, increment(), output.size()));
}

template <>
void Shape<Wave::Triangle>::render_block(const backend::BlockControls& controls, std::span<Q<31>> output,
                                         std::span<Q<31>> scratch) {
	const UQ<32> start = phase();
	const Resolved r = resolve_multiply(phasor_, controls, retrigger_of(controls), UQ<32>{});
	std::optional<UQ<32>> end;
	// The crude choice and the band follow the rendered (possibly rewritten) rate
	if (r.render.increment() < kTriangleCrudeIncrement || controls.cpu_direness >= kTriangleCrudeDireness) {
		// Half scale into a doubled VCA, so the standalone wave is doubled back
		const auto make_vca = [&] { return fixed::CrudeAmplitude{scale_shl_wrap<1>(controls.amplitude)}; };
		end = render_crude<fixed::CrudeTriangle>(r, make_vca, Standalone::Double, controls.apply_amplitude, output,
		                                         scratch);
	}
	else {
		end = render_band_limited(fixed::triangle_bandlimited_table(), r.render.increment(), controls.amplitude, r,
		                          controls.apply_amplitude, output, scratch);
	}
	seek(next_phase(controls, end, start, increment(), output.size()));
}

template <>
void Shape<Wave::Saw>::render_block(const backend::BlockControls& controls, std::span<Q<31>> output,
                                    std::span<Q<31>> scratch) {
	const UQ<32> start = phase();
	// The retrigger is half a cycle on; the self-sync master the same
	const Resolved r = resolve_multiply(phasor_, controls, add_wrap(retrigger_of(controls), kHalfCycle), kHalfCycle);
	std::optional<UQ<32>> end;
	// The crude choice and the band follow the note's pitch, not the rewritten rate
	if (use_crude(increment(), controls.cpu_direness)) {
		// The phase ramp at full scale, so the standalone wave is halved
		const auto make_vca = [&] { return fixed::CrudeAmplitude{controls.amplitude}; };
		end = render_crude<fixed::CrudeSaw>(r, make_vca, Standalone::Halve, controls.apply_amplitude, output, scratch);
	}
	else {
		end = render_band_limited(fixed::saw_bandlimited_table(), increment(), scale_shl_wrap<1>(controls.amplitude), r,
		                          controls.apply_amplitude, output, scratch);
	}
	seek(next_phase(controls, end, start, increment(), output.size()));
}

template <>
void Shape<Wave::Square>::render_block(const backend::BlockControls& controls, std::span<Q<31>> output,
                                       std::span<Q<31>> scratch) {
	const UQ<32> start = phase();
	// The square's pulse is the perfect pulse, never pulse-as-sync: only a real sync touches its phase. Its duty is
	// the width offset by half a cycle, as a phase.
	const bool pulsing = controls.pulse_width != 0;
	const UQ<32> width = add_wrap(dsp::reinterpret_bits<UQ<32>>(pulse_width_of(controls)), kHalfCycle);
	const UQ<32> band_select =
	    pulsing ? UQ<32>::from_raw(static_cast<uint32_t>(increment().raw() * kPulseBandScale)) // the word, scaled
		        : increment();
	const Resolved r{.render = phasor_, .sync = controls.sync, .retrigger = retrigger_of(controls)};
	std::optional<UQ<32>> end;
	if (use_crude(band_select, controls.cpu_direness)) {
		// Full scale, so the standalone wave is halved
		const auto make_vca = [&] { return fixed::CrudeAmplitude{controls.amplitude}; };
		end = render_crude<fixed::CrudeSquare>(r, make_vca, Standalone::Halve, controls.apply_amplitude, output,
		                                       scratch, width.raw()); // the crude square takes its duty's word
	}
	else if (pulsing) {
		end = render_perfect_pulse(scale_shl_wrap<1>(controls.amplitude), width, band_select, phasor_, controls.sync,
		                           r.retrigger, controls.apply_amplitude, output, scratch);
	}
	else {
		end = render_band_limited(fixed::square_bandlimited_table(), increment(), scale_shl_wrap<1>(controls.amplitude),
		                          r, controls.apply_amplitude, output, scratch);
	}
	seek(next_phase(controls, end, start, increment(), output.size()));
}

template <>
void Shape<Wave::AnalogSaw>::render_block(const backend::BlockControls& controls, std::span<Q<31>> output,
                                          std::span<Q<31>> scratch) {
	const UQ<32> start = phase();
	const int32_t band = band_for(increment());
	std::optional<UQ<32>> end;
	if (band >= kAnalogSawDowngradeBand && band < controls.cpu_direness + kQualityMargin) {
		// The digital saw stands in: its self-sync tweak, not its retrigger tweak
		const Resolved r = resolve_multiply(phasor_, controls, retrigger_of(controls), kHalfCycle);
		const auto make_vca = [&] { return fixed::CrudeAmplitude{controls.amplitude}; };
		end = render_crude<fixed::CrudeSaw>(r, make_vca, Standalone::Halve, controls.apply_amplitude, output, scratch);
	}
	else {
		const Resolved r = resolve_multiply(phasor_, controls, retrigger_of(controls), UQ<32>{});
		end = render_band_limited(fixed::analog_saw_bandlimited_table(), increment(),
		                          scale_shl_wrap<1>(controls.amplitude), r, controls.apply_amplitude, output, scratch);
	}
	seek(next_phase(controls, end, start, increment(), output.size()));
}

template <>
void Shape<Wave::AnalogSquare>::render_block(const backend::BlockControls& controls, std::span<Q<31>> output,
                                             std::span<Q<31>> scratch) {
	const UQ<32> start = phase();
	const Resolved r = resolve_divide(phasor_, controls, retrigger_of(controls));
	const auto end =
	    render_band_limited(fixed::analog_square_bandlimited_table(), increment(),
		                    scale_shl_wrap<1>(controls.amplitude), r, controls.apply_amplitude, output, scratch);
	seek(next_phase(controls, end, start, increment(), output.size()));
}

} // namespace deluge::instruments::classic::audio::sources::va
