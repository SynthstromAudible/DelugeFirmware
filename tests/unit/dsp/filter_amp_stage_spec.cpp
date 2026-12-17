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

// The filter/amp stage: SvfAmp is SvfStage then AmpStage bit for bit; LpgFollow is the envelope into a vactrol into
// a low-pass gate; LpgStrike a struck vactrol into the gate; each finishes when it should and stays finite on wild
// blocks; MI's vactrol rates.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/mono.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/envelope/envelope.h"
#include "dsp/float/envelope/vactrol.h"
#include "dsp/float/filter/low_pass_gate.h"
#include "dsp/float/filter/svf.h"
#include "synth/pool/blep_voice.h"
#include "synth/pool/filter_amp_stage.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <span>
#include <vector>

#include "synth/pool/stage.h"

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::synth::fp;
namespace dsp = deluge::dsp;
using dsp::f32;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

static_assert(steppable_stage<FilterAmpStage> && has_release<FilterAmpStage> && has_finished<FilterAmpStage>);

namespace {

constexpr std::size_t kBlock = 128;
constexpr f32 kRate = 44100.f;
using FA = FilterAmpStage;
using Vactrol = dsp::fp::Vactrol;
using Lpg = dsp::fp::LowPassGate;

[[nodiscard]] std::vector<f32> noise(std::size_t n, uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	std::vector<f32> v(n);
	for (f32& x : v) {
		x = d(rng);
	}
	return v;
}

[[nodiscard]] AmpStage::SettingsT settings() {
	return {.program = dsp::fp::Envelope::coefficients({.program = dsp::fp::adsr(400.f, 3000.f, 0.5f, 2000.f, {})})};
}

/// The stage's block: the SVF at @p cutoff (f/fs) and Q 2, unit gain, level 0.7, colour 0.4, MI's rates at decay 0.5
/// and the strike's attack for note 60.
[[nodiscard]] FA::BlockT<f32> block(dsp::fp::Svf::Mode /*unused*/ = {}, f32 cutoff = 0.05f) {
	const VactrolRates rates = vactrol_rates(0.5f, 0.4f, kRate);
	return {.gain = 1.f,
	        .svf = dsp::fp::Svf::coefficients({.cutoff = cutoff, .q = 2.f}),
	        .level = 0.7f,
	        .colour = 0.4f,
	        .short_decay = rates.short_decay,
	        .decay_tail = rates.decay_tail,
	        .attack = 2.f * 261.6256f / kRate};
}

/// @p in through the stage on @p path, released at block @p off; with @p finished filled block by block.
[[nodiscard]] std::vector<f32> through_stage(FA::Shared shared, const std::vector<f32>& in, std::size_t off,
                                             std::vector<bool>* finished = nullptr,
                                             const FA::BlockT<f32>& b = block()) {
	const NoteOn on{.note = 60.f};
	const auto c = FA::coefficients(shared, settings(), on);
	auto state = FA::start(shared, settings(), on);
	std::vector<f32> out = in;
	for (std::size_t at = 0, k = 0; at < out.size(); at += kBlock, ++k) {
		if (k == off) {
			FA::release(shared, c, state, 0);
		}
		FA::render_block(shared, c, b, state, std::span{out}.subspan(at, kBlock));
		if (finished != nullptr) {
			finished->push_back(FA::finished(state));
		}
	}
	return out;
}

/// RMS of a − b over the RMS of b.
[[nodiscard]] double relative_rms(const std::vector<f32>& a, const std::vector<f32>& b) {
	double e = 0.0;
	double r = 0.0;
	for (std::size_t i = 0; i < a.size(); ++i) {
		e += (static_cast<double>(a[i]) - b[i]) * (static_cast<double>(a[i]) - b[i]);
		r += static_cast<double>(b[i]) * b[i];
	}
	return std::sqrt(e / r);
}

} // namespace

// clang-format off
describe filter_amp_stage_spec_body("FilterAmpStage", ${
	dsp::fp::FlushToZero ftz;
	const std::vector<f32> in = noise(40 * kBlock, 0xF11A);

	it("is SvfStage then AmpStage, bit for bit, on SVF_AMP", _ {
		for (const auto mode : {dsp::fp::Svf::Mode::LOW_PASS, dsp::fp::Svf::Mode::BAND_PASS,
		                        dsp::fp::Svf::Mode::HIGH_PASS, dsp::fp::Svf::Mode::NOTCH}) {
			std::vector<bool> fa_finished;
			const std::vector<f32> fa = through_stage({.path = FilterAmpPath::SvfAmp, .svf = mode}, in, 20, &fa_finished);
			const NoteOn on{.note = 60.f};
			const SvfStage::Shared svf_shared{.mode = mode};
			const AmpStage::Shared amp_shared{};
			auto svf_state = SvfStage::start(svf_shared, on);
			const auto amp_c = AmpStage::coefficients(amp_shared, settings(), on);
			auto amp_state = AmpStage::start(amp_shared, settings(), on);
			const FA::BlockT<f32> b = block();
			std::vector<f32> ref = in;
			std::vector<bool> ref_finished;
			for (std::size_t at = 0, k = 0; at < ref.size(); at += kBlock, ++k) {
				if (k == 20) {
					AmpStage::release(amp_shared, amp_c, amp_state, 0);
				}
				const auto io = std::span{ref}.subspan(at, kBlock);
				SvfStage::render_block(svf_shared, {}, b.svf, svf_state, io);
				AmpStage::render_block(amp_shared, amp_c, AmpStage::BlockT<f32>{.gain = b.gain}, amp_state, io);
				ref_finished.push_back(AmpStage::finished(amp_state));
			}
			expect(fa).to_equal(ref);
			expect(fa_finished).to_equal(ref_finished);
		}
	});

	it("is SVF_AMP over Poly4 as each lane alone", _ {
		using P4 = dsp::Pack<f32, 4>;
		const FA::Shared shared{.path = FilterAmpPath::SvfAmp};
		const NoteOn on{.note = 60.f};
		FA::CoefficientsT<P4> c{};
		FA::StateT<P4> state{};
		FA::BlockT<P4> b{};
		std::array<std::vector<f32>, 4> lanes{};
		for (std::size_t l = 0; l < 4; ++l) {
			dsp::set_lane(c, l, FA::coefficients(shared, settings(), on));
			dsp::set_lane(state, l, FA::start(shared, settings(), on));
			dsp::set_lane(b, l, block({}, 0.02f * static_cast<f32>(l + 1)));
			lanes[l] = noise(4 * kBlock, 0x200 + static_cast<uint32_t>(l));
		}
		std::vector<P4> io(kBlock);
		std::array<std::vector<f32>, 4> packed{};
		for (auto& p : packed) {
			p.resize(4 * kBlock);
		}
		for (std::size_t at = 0; at < 4 * kBlock; at += kBlock) {
			for (std::size_t i = 0; i < kBlock; ++i) {
				for (std::size_t l = 0; l < 4; ++l) {
					io[i].set(l, lanes[l][at + i]);
				}
			}
			FA::render_block(shared, c, b, state, std::span{io});
			for (std::size_t i = 0; i < kBlock; ++i) {
				for (std::size_t l = 0; l < 4; ++l) {
					packed[l][at + i] = io[i].get(l);
				}
			}
		}
		for (std::size_t l = 0; l < 4; ++l) {
			expect(packed[l]).to_equal(through_stage(shared, lanes[l], 1000, nullptr, block({}, 0.02f * static_cast<f32>(l + 1))));
		}
	});

	it("follows the per-sample envelope, vactrol and gate on LPG_FOLLOW, at its 8-sample control rate", _ {
		const std::vector<f32> fa = through_stage({.path = FilterAmpPath::LpgFollow}, in, 20);
		const NoteOn on{.note = 60.f};
		const AmpStage::Shared amp_shared{};
		const auto amp_c = AmpStage::coefficients(amp_shared, settings(), on);
		auto amp_state = AmpStage::start(amp_shared, settings(), on);
		const FA::BlockT<f32> b = block();
		dsp::Mono<Vactrol> vactrol{{.attack = b.attack, .short_decay = b.short_decay, .decay_tail = b.decay_tail,
		                            .mode = Vactrol::Mode::LEVEL}};
		dsp::Mono<Lpg> lpg{{.colour = b.colour}};
		std::vector<f32> ref(in.size());
		for (std::size_t at = 0, k = 0; at < ref.size(); at += kBlock, ++k) {
			if (k == 20) {
				AmpStage::release(amp_shared, amp_c, amp_state, 0);
			}
			std::vector<f32> target(kBlock, 1.f);
			AmpStage::render_block(amp_shared, amp_c, AmpStage::BlockT<f32>{.gain = 1.f}, amp_state, std::span{target});
			for (f32& t : target) {
				t = t * b.level;
			}
			std::vector<f32> s(kBlock);
			vactrol.render_block(dsp::fp::Signal{target}, dsp::fp::Buffer{s});
			lpg.render_block(dsp::fp::Signal{in.data() + at, kBlock}, dsp::fp::Signal{s},
			                 dsp::fp::Buffer{ref.data() + at, kBlock});
		}
		to_be_at_most(expect(relative_rms(fa, ref)), 0.05);
	});

	it("strikes at note-on on LPG_STRIKE as the per-sample vactrol and gate do, at its control rate; release changes nothing", _ {
		const FA::Shared shared{.path = FilterAmpPath::LpgStrike};
		const std::vector<f32> fa = through_stage(shared, in, 3);
		expect(fa).to_equal(through_stage(shared, in, 1000));
		const FA::BlockT<f32> b = block();
		dsp::Mono<Vactrol> vactrol{{.attack = b.attack, .short_decay = b.short_decay, .decay_tail = b.decay_tail,
		                            .mode = Vactrol::Mode::PING}};
		vactrol.on<&Vactrol::trigger>(0U);
		dsp::Mono<Lpg> lpg{{.colour = b.colour}};
		const std::vector<f32> zero(kBlock, 0.f);
		std::vector<f32> ref(in.size());
		for (std::size_t at = 0; at < ref.size(); at += kBlock) {
			std::vector<f32> s(kBlock);
			vactrol.render_block(dsp::fp::Signal{zero}, dsp::fp::Buffer{s});
			lpg.render_block(dsp::fp::Signal{in.data() + at, kBlock}, dsp::fp::Signal{s},
			                 dsp::fp::Buffer{ref.data() + at, kBlock});
			for (std::size_t i = at; i < at + kBlock; ++i) {
				ref[i] = ref[i] * b.level;
			}
		}
		to_be_at_most(expect(relative_rms(fa, ref)), 0.05);
	});

	it("steps FOLLOW's envelope in the envelope's own runs, as AmpStage's, bit for bit, whatever its control points", _ {
		const FA::Shared shared{.path = FilterAmpPath::LpgFollow};
		const NoteOn on{.note = 60.f};
		const auto c = FA::coefficients(shared, settings(), on);
		auto state = FA::start(shared, settings(), on);
		const AmpStage::Shared amp_shared{};
		const auto amp_c = AmpStage::coefficients(amp_shared, settings(), on);
		auto amp_state = AmpStage::start(amp_shared, settings(), on);
		for (std::size_t k = 0; k < 40; ++k) {
			if (k == 20) {
				FA::release(shared, c, state, 0);
				AmpStage::release(amp_shared, amp_c, amp_state, 0);
			}
			std::vector<f32> io(kBlock, 0.25f);
			FA::render_block(shared, c, block(), state, std::span{io});
			std::vector<f32> e(kBlock, 1.f);
			AmpStage::render_block(amp_shared, amp_c, AmpStage::BlockT<f32>{.gain = 1.f}, amp_state, std::span{e});
			expect(std::bit_cast<uint32_t>(state.gate.e_last)).to_equal(std::bit_cast<uint32_t>(e.back()));
		}
	});

	it("reads the envelope at its control points: a followed part's first 8 samples are silent", _ {
		{
			const std::vector<f32> ones(kBlock, 1.f);
			const std::vector<f32> out = through_stage({.path = FilterAmpPath::LpgFollow}, ones, 1000);
			for (std::size_t i = 0; i < FA::kControlRate; ++i) {
				expect(out[i]).to_equal(0.f);
			}
			f32 later = 0.f;
			for (std::size_t i = FA::kControlRate; i < kBlock; ++i) {
				later = std::max(later, std::fabs(out[i]));
			}
			expect(later).to_be_greater_than(0.f);
		}
	});

	// A lane's run is cut at every lane's control point, and the envelope's arithmetic depends on where its runs are cut
	// (a Poly lane is a scalar copy stepped at the lanes' split): STRIKE, which steps no envelope, is each lane alone bit
	// for bit; FOLLOW within 2^-16 of each lane's peak, the pool specs' bound for an enveloped part.
	it("renders lanes at different control phases each as it would alone: STRIKE bit for bit, FOLLOW within 2^-16 of its peak", _ {
		using P4 = dsp::Pack<f32, 4>;
		for (const auto path : {FilterAmpPath::LpgStrike, FilterAmpPath::LpgFollow}) {
			const FA::Shared shared{.path = path};
			const NoteOn on{.note = 60.f};
			const auto c = FA::coefficients(shared, settings(), on);
			// Lane l first renders 3·l samples alone, so the four sit at different points in their chunks.
			std::array<FA::StateT<f32>, 4> alone{};
			std::array<std::vector<f32>, 4> lanes{};
			FA::CoefficientsT<P4> pc{};
			FA::StateT<P4> ps{};
			FA::BlockT<P4> pb{};
			for (std::size_t l = 0; l < 4; ++l) {
				alone[l] = FA::start(shared, settings(), on);
				lanes[l] = noise(3 * kBlock, 0x300 + static_cast<uint32_t>(l));
				std::vector<f32> lead(3 * l, 0.5f);
				FA::render_block(shared, c, block(), alone[l], std::span{lead});
				dsp::set_lane(pc, l, c);
				dsp::set_lane(ps, l, alone[l]);
				dsp::set_lane(pb, l, block());
			}
			std::vector<P4> io(kBlock);
			for (std::size_t at = 0; at < 3 * kBlock; at += kBlock) {
				for (std::size_t i = 0; i < kBlock; ++i) {
					for (std::size_t l = 0; l < 4; ++l) {
						io[i].set(l, lanes[l][at + i]);
					}
				}
				FA::render_block(shared, pc, pb, ps, std::span{io});
				for (std::size_t l = 0; l < 4; ++l) {
					std::vector<f32> solo(lanes[l].begin() + static_cast<std::ptrdiff_t>(at),
					                      lanes[l].begin() + static_cast<std::ptrdiff_t>(at + kBlock));
					FA::render_block(shared, c, block(), alone[l], std::span{solo});
					f32 peak = 0.f;
					f32 worst = 0.f;
					for (std::size_t i = 0; i < kBlock; ++i) {
						peak = std::max(peak, std::fabs(solo[i]));
						worst = std::max(worst, std::fabs(io[i].get(l) - solo[i]));
						if (path == FilterAmpPath::LpgStrike) {
							expect(std::bit_cast<uint32_t>(io[i].get(l))).to_equal(std::bit_cast<uint32_t>(solo[i]));
						}
					}
					to_be_at_most(expect(worst), peak * (1.f / 65536.f));
				}
			}
		}
	});

	it("finishes on STRIKE once the gate has closed, and not on its first block", _ {
		const FA::Shared shared{.path = FilterAmpPath::LpgStrike};
		const NoteOn on{.note = 60.f};
		expect(FA::finished(FA::start(shared, settings(), on))).to_equal(false);
		FA::BlockT<f32> b = block();
		const VactrolRates rates = vactrol_rates(0.2f, 0.4f, kRate);
		b.short_decay = rates.short_decay;
		b.decay_tail = rates.decay_tail;
		const std::vector<f32> ones(((2 * static_cast<std::size_t>(kRate) / kBlock) + 1) * kBlock, 1.f);
		std::vector<bool> finished;
		const std::vector<f32> out = through_stage(shared, ones, 0, &finished, b);
		expect(finished.front()).to_equal(false);
		std::size_t first = finished.size();
		for (std::size_t k = 0; k < finished.size(); ++k) {
			if (finished[k]) {
				first = k;
				break;
			}
		}
		to_be_at_most(expect(first), finished.size() - 1);
		for (std::size_t i = first * kBlock; i < (first + 1) * kBlock; ++i) {
			to_be_at_most(expect(std::fabs(out[i])), 1e-4f);
		}
	});

	it("finishes on FOLLOW only once both the envelope and the vactrol have", _ {
		FA::StateT<f32> state{};
		expect(FA::finished(state)).to_equal(true);
		state.gate.level = 0.5f;
		expect(FA::finished(state)).to_equal(false);
	});

	it("releases its envelope on every path, so a part gated before a switch to STRIKE still ends", _ {
		const NoteOn on{.note = 60.f};
		auto state = FA::start({.path = FilterAmpPath::LpgFollow}, settings(), on);
		const FA::Shared strike{.path = FilterAmpPath::LpgStrike};
		const auto c = FA::coefficients(strike, settings(), on);
		FA::release(strike, c, state, 0);
		std::vector<f32> io(kBlock, 0.f);
		bool ended = false;
		for (std::size_t b = 0; b < 4000 && !ended; ++b) {
			FA::render_block(strike, c, block(), state, std::span{io});
			ended = FA::finished(state);
		}
		expect(ended).to_equal(true);
	});

	it("ends a part once its vactrol is under -80 dB", _ {
		FA::StateT<f32> state{};
		state.gate.level = 5e-5f;
		expect(FA::finished(state)).to_equal(true);
		state.gate.level = 2e-4f;
		expect(FA::finished(state)).to_equal(false);
	});

	it("stays finite on NaN and infinite blocks", _ {
		constexpr f32 kNaN = std::numeric_limits<f32>::quiet_NaN();
		constexpr f32 kInf = std::numeric_limits<f32>::infinity();
		for (const f32 wild : {kNaN, kInf, -kInf}) {
			for (const auto path : {FilterAmpPath::SvfAmp, FilterAmpPath::LpgFollow, FilterAmpPath::LpgStrike}) {
				FA::BlockT<f32> b = block();
				b.level = wild;
				b.colour = wild;
				b.short_decay = wild;
				b.decay_tail = wild;
				b.attack = wild;
				b.svf = dsp::fp::Svf::coefficients({.cutoff = wild, .q = wild});
				for (const f32 y : through_stage({.path = path}, noise(4 * kBlock, 7), 2, nullptr, b)) {
					expect(std::isfinite(y)).to_equal(true);
				}
			}
		}
	});

	it("computes MI's rates", _ {
		const VactrolRates r = vactrol_rates(0.f, 0.f, 48000.f);
		to_be_at_most(expect(std::fabs(r.short_decay - (200.f / 48000.f))), 1e-9f);
		to_be_at_most(expect(std::fabs(r.decay_tail - ((20.f / 48000.f) - (200.f / 48000.f)))), 1e-9f);
		constexpr f32 kNaN = std::numeric_limits<f32>::quiet_NaN();
		const VactrolRates n = vactrol_rates(kNaN, kNaN, 48000.f);
		expect(n.short_decay).to_equal(r.short_decay);
		expect(n.decay_tail).to_equal(r.decay_tail);
	});
});
// clang-format on

DELUGE_SPEC(filter_amp_stage_spec, filter_amp_stage_spec_body)
