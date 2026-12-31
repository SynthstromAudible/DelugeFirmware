/*
 * Copyright © 2026 Synthstrom Audible Limited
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
import deluge.dsp.core;
import deluge.dsp.drivers;
import deluge.dsp.fixed.osc;
import deluge.dsp.fixed.vca;
import deluge.dsp.fixed.wavetable;
import deluge.instruments.classic.audio.backend;

namespace deluge::instruments::classic::audio::sources {

void WavetableSource::render_block(const backend::BlockControls& controls, std::span<dsp::Q<31>> output,
                                   std::span<dsp::Q<31>> scratch) {
	// Pulse-width-as-sync: the wavetable takes none of the virtual-analog waves' retrigger or resetter tweaks, only the
	// plain multiply rewrite, and a real osc sync wins over a pulse.
	const bool real_sync = controls.sync.has_value();
	const bool do_pulse_wave = controls.pulse_width != 0 && !real_sync;
	const bool do_osc_sync = real_sync || do_pulse_wave;
	const auto retrigger = dsp::UQ<32>::from_raw(controls.retrigger_phase); // the controls' retrigger phase is a word
	dsp::Phasor render = phasor_;
	dsp::Phasor resetter = real_sync ? *controls.sync : dsp::Phasor{dsp::UQ<32>{}, dsp::UQ<32>{}};
	if (do_pulse_wave) {
		resetter = phasor_;
		// The controls' width is a two's complement Q0.31 word, read as the virtual-analog shapes read it
		const dsp::Phasor rewrite =
		    va::multiply_pulse_rewrite(dsp::Q<31>::from_raw(std::bit_cast<int32_t>(controls.pulse_width)), resetter);
		render = dsp::Phasor{add_wrap(rewrite.phase(), retrigger), rewrite.increment()};
	}

	const int32_t wave_index = wave_index_last_ + 1073741824;
	dsp::Q<31>* dst = controls.apply_amplitude ? scratch.data() : output.data();

	// Render through the DSP library view-based oscillator — the same non-sync/sync dispatch WaveTable::render does,
	// now driven directly over our band-data view (no storage reach).
	dsp::UQ<32> rendered_phase{};
	if (!do_osc_sync) {
		deluge::dsp::fixed::WavetableOscillator osc{table_, render.phase(), render.increment(), wave_index,
		                                            wave_index_increment_};
		osc.render_block(std::span<dsp::Q<31>>{dst, output.size()});
		rendered_phase = osc.phase();
	}
	else {
		deluge::dsp::fixed::WavetableSyncOscillator osc{
		    table_,
		    render.phase(),
		    render.increment(),
		    deluge::dsp::fixed::Resetter{.phase = resetter.phase(), .phase_increment = resetter.increment()},
		    retrigger,
		    wave_index,
		    wave_index_increment_};
		osc.render_block(std::span<dsp::Q<31>>{dst, output.size()});
		rendered_phase = osc.phase();
	}

	if (controls.apply_amplitude) {
		// The wavetable's amplitude is pre-shifted <<3 (as the legacy renderOsc did); out = scratch*amp + out.
		deluge::dsp::Mono<deluge::dsp::fixed::Amplitude> vca{
		    deluge::dsp::fixed::Amplitude::of(scale_shl_wrap<3>(controls.amplitude))};
		vca.render_block(scratch, output, output);
	}

	// Phase persistence — the legacy maybeStorePhase rule, now internal: a pulse keeps the original-domain advance
	// (the rewritten render phase is discarded), otherwise the rendered (possibly hard-synced) phase persists.
	if (do_pulse_wave) {
		seek(dsp::advanced(phasor_.phase(), phasor_.increment(), static_cast<uint32_t>(output.size())));
	}
	else {
		seek(rendered_phase);
	}
}

} // namespace deluge::instruments::classic::audio::sources
