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

// The physical-modelling voicing layer (float/physical/voicing.h): MI's tables regenerated from their formulas against
// MI's own, and MI's resonator curves over fp::ModalBank's settings: the 0.49 ceiling and active count, Q against
// brightness, the stereo spread, the lane deinterleave, and frequencies in Hz at either sample rate.

#include "dsp/core/sample.h"
#include "dsp/float/physical/modal_bank.h"
#include "dsp/float/physical/string.h"
#include "dsp/float/physical/voicing.h"

#include "mi_modal_resonator_tables.h"

#include <array>
#include <cmath>
#include <cstddef>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace voicing = deluge::dsp::fp::voicing;

namespace {

[[nodiscard]] fp::voicing::ModalKnobs knobs(f32 rate = 48000.f) {
	return {.sample_rate = rate,
	        .frequency_hz = 110.f,
	        .structure = 0.25f,
	        .brightness = 0.5f,
	        .damping = 0.5f,
	        .position = 0.3f,
	        .spread = 1.f,
	        .resolution = 64};
}

} // namespace

// clang-format off
describe float_voicing_spec_body("physical voicing", ${
	voicing::build_tables();
	context("MI's tables", _ {
		it("regenerates MI's stiffness table within 1e-4", _ {
			for (std::size_t i = 0; i < 257; ++i) {
				const f32 got = voicing::stiffness_curve(static_cast<f32>(i) / 256.f);
				to_be_at_most(expect(std::fabs(got - mi_modal_resonator_tables::kStiffness[i])), 1e-4f);
			}
		});
		it("regenerates MI's four-decades table within 1e-5 relative", _ {
			for (std::size_t i = 0; i < 257; ++i) {
				const f32 got = voicing::four_decades(static_cast<f32>(i) / 256.f);
				const f32 want = mi_modal_resonator_tables::kFourDecades[i];
				to_be_at_most(expect(std::fabs(got - want)), 1e-5f * want);
			}
		});
		it("regenerates MI's SVF shift table within 1e-6", _ {
			for (std::size_t i = 0; i < 256; ++i) {
				const f32 got = voicing::svf_shift(static_cast<f32>(i));
				to_be_at_most(expect(std::fabs(got - mi_modal_resonator_tables::kSvfShift[i])), 1e-6f);
			}
		});
		it("interpolates between entries as MI's Interpolate does", _ {
			const f32 mid = voicing::stiffness_curve(100.5f / 256.f);
			const f32 want = mi_modal_resonator_tables::kStiffness[100]
			                 + ((mi_modal_resonator_tables::kStiffness[101] - mi_modal_resonator_tables::kStiffness[100]) * 0.5f);
			to_be_at_most(expect(std::fabs(mid - want)), 1e-4f);
			expect(voicing::stiffness_curve(1.f)).to_equal(2.f);
		});
	});
	context("modal_voicing", _ {
		it("keeps every mode at or below 0.49 and counts the ones below as active, evenly", _ {
			auto k = knobs();
			k.frequency_hz = 2000.f;
			k.structure = 0.9f; // stiff: the partials stretch up fast
			fp::ModalBank<64>::Settings s{};
			voicing::modal_voicing<64>(k, s);
			std::size_t below = 0;
			for (std::size_t i = 0; i < 64; ++i) {
				to_be_at_most(expect(s.modes[i].frequency), 0.49f);
				below = s.modes[i].frequency < 0.49f ? i + 1 : below;
			}
			expect(s.active).to_be_less_than(64);
			expect(s.active % 2).to_equal(0UZ);
			// The even count at or just past the modes below 0.49
			to_be_at_least(expect(s.active), below);
			to_be_at_most(expect(s.active), below + 1);
			for (std::size_t i = s.active; i < 64; ++i) {
				expect(s.modes[i].gain_left).to_equal(0.f);
				expect(s.modes[i].gain_right).to_equal(0.f);
			}
		});
		it("stops at the resolution", _ {
			auto k = knobs();
			k.resolution = 24;
			fp::ModalBank<64>::Settings s{};
			voicing::modal_voicing<64>(k, s);
			to_be_at_most(expect(s.active), 24UZ);
		});
		it("lowers the upper modes' Q as brightness falls", _ {
			auto k = knobs();
			f32 last = 0.f;
			for (const f32 b : {0.f, 0.25f, 0.5f, 0.75f, 1.f}) {
				k.brightness = b;
				fp::ModalBank<64>::Settings s{};
				voicing::modal_voicing<64>(k, s);
				expect(s.modes[20].q).to_be_greater_than(last);
				last = s.modes[20].q;
			}
		});
		it("centres every mode at spread 0 and splits even modes left, odd right at spread 1", _ {
			auto k = knobs();
			k.spread = 0.f;
			fp::ModalBank<64>::Settings centred{};
			voicing::modal_voicing<64>(k, centred);
			for (std::size_t i = 0; i < centred.active; ++i) {
				expect(centred.modes[i].gain_left).to_equal(centred.modes[i].gain_right);
			}
			k.spread = 1.f;
			fp::ModalBank<64>::Settings split{};
			voicing::modal_voicing<64>(k, split);
			for (std::size_t i = 0; i < split.active; ++i) {
				expect(i % 2 == 0 ? split.modes[i].gain_right : split.modes[i].gain_left).to_equal(0.f);
			}
		});
		it("keeps each mode's power across the spread", _ {
			auto k = knobs();
			fp::ModalBank<64>::Settings ref{};
			voicing::modal_voicing<64>(k, ref);
			for (const f32 spread : {0.f, 0.3f, 0.7f, 1.f}) {
				k.spread = spread;
				fp::ModalBank<64>::Settings s{};
				voicing::modal_voicing<64>(k, s);
				for (std::size_t i = 0; i < s.active; ++i) {
					const f32 power = (s.modes[i].gain_left * s.modes[i].gain_left)
					                  + (s.modes[i].gain_right * s.modes[i].gain_right);
					const f32 want = (ref.modes[i].gain_left * ref.modes[i].gain_left)
					                 + (ref.modes[i].gain_right * ref.modes[i].gain_right);
					to_be_at_most(expect(std::fabs(power - want)), 1e-6f);
				}
			}
		});
		it("gives the same frequencies in Hz at 48 kHz and at 44.1 kHz", _ {
			fp::ModalBank<64>::Settings a{};
			fp::ModalBank<64>::Settings b{};
			voicing::modal_voicing<64>(knobs(48000.f), a);
			voicing::modal_voicing<64>(knobs(44100.f), b);
			for (std::size_t i = 0; i < 16; ++i) {
				const f32 ha = a.modes[i].frequency * 48000.f;
				const f32 hb = b.modes[i].frequency * 44100.f;
				to_be_at_most(expect(std::fabs(ha - hb)), 1e-3f * ha);
			}
		});
		it("puts mode i in lane i mod 4, slot i / 4, with each lane's active count", _ {
			auto k = knobs();
			fp::ModalBank<64>::Settings all{};
			voicing::modal_voicing<64>(k, all);
			all.active = 30;
			std::array<fp::ModalBank<16>::Settings, 4> lanes{};
			voicing::deinterleave_modes<16>(all, lanes);
			for (std::size_t i = 0; i < 64; ++i) {
				expect(lanes[i % 4].modes[i / 4].frequency).to_equal(all.modes[i].frequency);
				expect(lanes[i % 4].modes[i / 4].gain_left).to_equal(all.modes[i].gain_left);
			}
			expect(lanes[0].active).to_equal(8UZ); // modes 0, 4, … 28
			expect(lanes[1].active).to_equal(8UZ); // 1 … 29
			expect(lanes[2].active).to_equal(7UZ); // 2 … 26
			expect(lanes[3].active).to_equal(7UZ); // 3 … 27
		});
	});
	context("string_voicing", _ {
		const auto voiced = [](voicing::StringKnobs k) {
			fp::String<>::Settings s{};
			voicing::string_voicing(k, s);
			return s;
		};
		const voicing::StringKnobs base{.sample_rate = 48000.f, .frequency_hz = 110.f, .structure = 0.25f,
		                                .brightness = 0.5f, .damping = 0.5f, .position = 0.3f};
		it("maps structure to dispersion as MI's part.cc does", _ {
			auto k = base;
			k.structure = 0.25f;
			expect(voiced(k).dispersion).to_equal(0.f);
			expect(voiced(k).mode).to_equal(fp::String<>::Mode::PLAIN);
			k.structure = 0.f;
			expect(std::fabs(voiced(k).dispersion + 1.f)).to_be_less_than(1e-3f);
			k.structure = 1.f;
			expect(std::fabs(voiced(k).dispersion - 1.f)).to_be_less_than(1e-3f);
			expect(voiced(k).mode).to_equal(fp::String<>::Mode::DISPERSION);
		});
		it("keeps DISPERSION at zero dispersion when every voice must share one mode", _ {
			auto k = base;
			k.structure = 0.25f;
			k.every_voice_disperses = true;
			expect(voiced(k).mode).to_equal(fp::String<>::Mode::DISPERSION);
			expect(voiced(k).dispersion).to_equal(0.f);
		});
		it("rings on at damping 1", _ {
			auto k = base;
			k.damping = 1.f;
			expect(voiced(k).damping).to_equal(1.f);
			k.damping = 0.5f;
			expect(voiced(k).damping).to_be_less_than(1.f);
		});
		it("decays in seconds alike at 48 kHz and at 44.1 kHz", _ {
			auto k = base;
			for (const f32 damping : {0.1f, 0.5f, 0.9f}) {
				k.damping = damping;
				k.sample_rate = 48000.f;
				const f32 a = voiced(k).damping;
				k.sample_rate = 44100.f;
				const f32 b = voiced(k).damping;
				// The loss per period of a fundamental in Hz: the same per second at either rate.
				expect(std::fabs(a - b)).to_be_less_than(1e-5f);
			}
		});
		it("clamps the position as MI does", _ {
			auto k = base;
			k.position = 0.f;
			expect(std::fabs(voiced(k).position - 0.01f)).to_be_less_than(1e-6f);
			k.position = 1.f;
			expect(std::fabs(voiced(k).position - 0.01f)).to_be_less_than(1e-6f);
			k.position = 0.5f;
			expect(voiced(k).position).to_equal(0.5f);
		});
		it("compensates the loop's low-pass by its shift, and sets the pitch", _ {
			const auto s = voiced(base);
			expect(std::fabs(s.frequency - (110.f / 48000.f))).to_be_less_than(1e-9f);
			expect(s.delay_compensation).to_be_greater_than(0.5f);
			expect(s.delay_compensation).to_be_less_than(1.f);
			expect(s.loop_cutoff).to_be_greater_than(s.frequency);
			to_be_at_most(expect(s.loop_cutoff), 0.4999f);
		});
	});
});
// clang-format on

DELUGE_SPEC(float_voicing_spec, float_voicing_spec_body)
