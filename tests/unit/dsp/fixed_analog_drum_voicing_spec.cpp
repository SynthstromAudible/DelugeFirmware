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

// fixed::analog_drum voicing: every setting it derives from MI's knobs, turned back into MI's own words, equals what
// MI's setters compute; the FM drum's morph maps; and the same knobs at 44.1 kHz give the same seconds and Hz.

#include "dsp/core/fixed_point_names.h"
#include "dsp/core/types.h"
#include "dsp/fixed/envelope/strike.h"
#include "dsp/fixed/voicing/analog_drum_voicing.h"

#include "analog_drum_exact_models.h"
#include "analog_drum_spec_helpers.h"
#include "reference_mi_drums.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fixed;
using namespace deluge::dsp::test::analog_drum;
namespace ref = deluge::dsp::test::mi_drums_ref;
namespace voice = deluge::dsp::fixed::analog_drum;

namespace {

constexpr f32 kRate = 48000.F;

/// @brief Knob values 0, 4096, …, 61440 and 65535.
std::vector<uint16_t> sweep() {
	std::vector<uint16_t> v;
	for (uint32_t k = 0; k < 65536; k += 4096) {
		v.push_back(static_cast<uint16_t>(k));
	}
	v.push_back(65535);
	return v;
}

/// @brief Four knobs that move apart as @p k sweeps.
std::array<uint16_t, 4> knobs(uint16_t k) {
	return {k, static_cast<uint16_t>(65535 - k), static_cast<uint16_t>(k / 2 + 16384),
	        static_cast<uint16_t>(k ^ 0x5A5A)};
}

bool near(double a, double b, double rel = 1e-5) {
	return std::fabs(a - b) <= rel * std::max(std::fabs(b), 1e-9);
}

/// @brief MI's decay d as the Strike's time constant at 48 kHz.
double tau_of(uint32_t d) {
	return -1.0 / (48000.0 * std::log(d / 4096.0));
}

double tone_hz(int32_t coefficient) {
	return coefficient / 32768.0 * 48000.0 / (2.0 * std::numbers::pi);
}

double env_time(uint16_t decay) {
	return 4294967296.0 / (static_cast<double>(ref::FmDrum::ComputeEnvelopeIncrement(decay)) * 48000.0);
}

} // namespace

// clang-format off
describe fixed_analog_drum_voicing_spec_body("fixed::analog_drum voicing", ${
	it("knob curves reproduce MI's bass drum setters", _ {
		for (const bool half : {false, true}) {
			for (const uint16_t k : sweep()) {
				const std::array<uint16_t, 4> p = knobs(k);
				ref::BassDrum d;
				d.Init();
				d.Configure(p.data(), half ? ref::CONTROL_MODE_HALF : ref::CONTROL_MODE_FULL);
				const voice::BassDrumSettings s = voice::bass_drum(p, half, kRate);
				expect(near(s.resonator.cutoff_hz, note_hz(d.frequency()))).to_be_true();
				expect(near(s.resonator_attack.cutoff_hz, note_hz(d.frequency() + (17 << 7)))).to_be_true();
				expect(near(s.resonator.resonance, resonance_of(d.resonator().resonance()))).to_be_true();
				expect(near(s.resonator.punch, d.resonator().punch() / 256.0)).to_be_true();
				expect(s.resonator_attack.punch).to_equal(s.resonator.punch);
				expect(near(s.tone.cutoff_hz, tone_hz(d.lp_coefficient()))).to_be_true();
				expect(s.resonator.truncate_bits).to_equal(uint8_t{12});
			}
		}
		const voice::BassDrumSettings s = voice::bass_drum({32768, 32768, 32768, 32768}, false, kRate);
		expect(near(s.pulse_up.decay_tau_s, tau_of(3340))).to_be_true();
		expect(near(s.pulse_down.decay_tau_s, tau_of(3072))).to_be_true();
		expect(near(s.pulse_down.delay_s * 48000.0, 48.0)).to_be_true();
		expect(near(s.pedestal_gate.delay_s * 48000.0, 49.0)).to_be_true();
		expect(near(s.attack_gate.delay_s * 48000.0, 192.0)).to_be_true();
		expect(s.pedestal_gate.pedestal).to_equal(from_mi(16384));
		expect(s.up_level).to_equal(from_mi(275251));
		expect(s.down_level).to_equal(from_mi(-13763));
	});

	it("the bass drum's pedestal covers the down pulse's wait and its firing sample at any rate", _ {
		for (const f32 fs : {8000.F, 22050.F, 44100.F, 48000.F, 96000.F, 192000.F}) {
			const voice::BassDrumSettings s = voice::bass_drum({32768, 32768, 32768, 32768}, false, fs);
			const uint32_t down = fixed::Strike::coefficients(s.pulse_down).delay;
			const uint32_t gate = fixed::Strike::coefficients(s.pedestal_gate).delay;
			expect(gate).to_equal(down + 1U);
		}
	});

	it("knob curves reproduce MI's snare setters", _ {
		ref::StmlibRandom unused;
		for (const bool half : {false, true}) {
			for (const uint16_t k : sweep()) {
				const std::array<uint16_t, 4> p = knobs(k);
				ref::SnareDrum d{unused};
				d.Init();
				d.Configure(p.data(), half ? ref::CONTROL_MODE_HALF : ref::CONTROL_MODE_FULL);
				const voice::SnareDrumSettings s = voice::snare_drum(p, half, kRate);
				expect(near(s.body1.cutoff_hz, note_hz(d.body_1().frequency()))).to_be_true();
				expect(near(s.body2.cutoff_hz, note_hz(d.body_2().frequency()))).to_be_true();
				expect(near(s.noise.cutoff_hz, note_hz(d.noise().frequency()))).to_be_true();
				expect(near(s.body1.resonance, resonance_of(d.body_1().resonance()))).to_be_true();
				expect(near(s.body2.resonance, resonance_of(d.body_2().resonance()))).to_be_true();
				expect(near(s.noise.resonance, resonance_of(d.noise().resonance()))).to_be_true();
				expect(s.gain1).to_equal(from_mi(d.gain_1()));
				expect(s.gain2).to_equal(from_mi(d.gain_2()));
				expect(s.noise_level).to_equal(from_mi(d.snappy()));
				expect(near(s.noise_env.decay_tau_s, tau_of(d.excitation_noise().decay()))).to_be_true();
			}
		}
	});

	it("the hat is MI's hat", _ {
		const voice::HatSettings s = voice::hat(kRate);
		for (std::size_t i = 0; i < 6; ++i) {
			const auto inc = static_cast<uint32_t>(std::floor(static_cast<double>(s.metal.hz[i]) / 48000.0 * 4294967296.0));
			expect(inc).to_equal(ref::HighHat::kIncrements[i]);
		}
		expect(near(s.noise.cutoff_hz, note_hz(105 << 7))).to_be_true();
		expect(near(s.coloration.cutoff_hz, note_hz(110 << 7))).to_be_true();
		expect(near(s.noise.resonance, resonance_of(24000))).to_be_true();
		expect(near(s.vca.decay_tau_s, tau_of(4093))).to_be_true();
		expect(s.vca_level).to_equal(from_mi(61440));
		expect(s.metal.level).to_equal(from_mi(4096));
	});

	it("knob curves reproduce MI's FM drum setters", _ {
		ref::StmlibRandom unused;
		for (const bool sd : {false, true}) {
			for (const bool half : {false, true}) {
				for (const uint16_t k : sweep()) {
					const std::array<uint16_t, 4> p = knobs(k);
					ref::FmDrum d{unused};
					d.Init();
					d.set_sd_range(sd);
					d.Configure(p.data(), half ? ref::CONTROL_MODE_HALF : ref::CONTROL_MODE_FULL);
					const voice::FmDrumSettings s = voice::fm_drum(p, half, sd, kRate);
					expect(near(s.base_note, d.frequency() / 128.0)).to_be_true();
					expect(near(s.fm_amount, d.fm_amount() / 128.0)).to_be_true();
					expect(near(s.aux_strength, d.aux_envelope_strength() / 64.0)).to_be_true();
					expect(near(s.am.time_s, env_time(d.am_decay()), 1e-4)).to_be_true();
					expect(near(s.fm.time_s, env_time(d.fm_decay()), 1e-4)).to_be_true();
					expect(near(s.aux.time_s, 4294967296.0 / (4473924.0 * 48000.0), 1e-6)).to_be_true();
					expect(s.noise).to_equal(Q<31>::from_raw(static_cast<int32_t>(d.noise()) << 15));
					expect(s.overdrive).to_equal(Q<31>::from_raw(static_cast<int32_t>(d.overdrive()) << 15));
					expect(s.start_phase).to_equal(static_cast<uint32_t>(0x3fff * d.fm_amount() >> 16));
				}
			}
		}
	});

	it("the morph maps match the MI original", _ {
		ref::StmlibRandom unused;
		for (const bool sd : {false, true}) {
			ref::FmDrum d{unused};
			d.set_sd_range(sd);
			for (uint32_t x = 0; x <= 65535; x += 8191) {
				for (uint32_t y = 0; y <= 65535; y += 8191) {
					const auto want = d.morph_parameters(static_cast<uint16_t>(x), static_cast<uint16_t>(y));
					expect(voice::morph(static_cast<uint16_t>(x), static_cast<uint16_t>(y), sd)).to_equal(want);
				}
			}
		}
	});

	it("times scale with the sample rate", _ {
		const std::array<uint16_t, 4> p{20000, 50000, 40000, 10000};
		const voice::BassDrumSettings a = voice::bass_drum(p, false, 48000.F);
		const voice::BassDrumSettings b = voice::bass_drum(p, false, 44100.F);
		expect(b.resonator.sample_rate).to_equal(44100.F);
		expect(b.resonator.cutoff_hz).to_equal(a.resonator.cutoff_hz);
		expect(b.pulse_down.delay_s).to_equal(a.pulse_down.delay_s);
		expect(b.pulse_down.decay_tau_s).to_equal(a.pulse_down.decay_tau_s);
		expect(b.tone.cutoff_hz).to_equal(a.tone.cutoff_hz);
		const voice::FmDrumSettings f = voice::fm_drum(p, false, false, 48000.F);
		const voice::FmDrumSettings g = voice::fm_drum(p, false, false, 44100.F);
		expect(g.am.time_s).to_equal(f.am.time_s);
		expect(g.am.sample_rate).to_equal(44100.F);
		const voice::HatSettings h = voice::hat(44100.F);
		expect(h.metal.hz).to_equal(voice::hat(48000.F).metal.hz);
		expect(h.vca.sample_rate).to_equal(44100.F);
	});
});
// clang-format on

DELUGE_SPEC(fixed_analog_drum_voicing_spec, fixed_analog_drum_voicing_spec_body)
