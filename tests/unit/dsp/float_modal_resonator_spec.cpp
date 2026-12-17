// fp::ModalResonator: one 64-mode resonator as four lanes of ModalBank<16>, rendered modes outer and the block inner.
// At fixed settings and on a JUMP change it renders what Bank<ModalBank<16>, 4, mix::Sum> renders, bit for bit; on a
// GLIDE change each mode's SVF terms move linearly across the next block, landing at its last sample.

#include "dsp/core/bank.h"
#include "dsp/core/mono.h"
#include "dsp/float/filter/svf.h"
#include "dsp/float/physical/modal_bank.h"
#include "dsp/float/physical/modal_resonator.h"
#include "dsp/float/physical/voicing.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <vector>

#include <cppspec.hpp>

namespace {

namespace dsp = deluge::dsp;
namespace fp = deluge::dsp::fp;
namespace voicing = deluge::dsp::fp::voicing;
using Lanes = std::array<fp::ModalBank<16>::Settings, 4>;
using Bank4 = dsp::Bank<fp::ModalBank<16>, 4, dsp::mix::Sum>;

[[nodiscard]] fp::ModalBank<64>::Settings voiced(float hz) {
	voicing::build_tables();
	fp::ModalBank<64>::Settings s{};
	voicing::modal_voicing<64>({.sample_rate = 44100.f,
	                            .frequency_hz = hz,
	                            .structure = 0.4f,
	                            .brightness = 0.6f,
	                            .damping = 0.6f,
	                            .position = 0.3f,
	                            .spread = 0.7f,
	                            .resolution = 64},
	                           s);
	return s;
}
[[nodiscard]] Lanes lanes_of(float hz) {
	Lanes lanes{};
	voicing::deinterleave_modes<16>(voiced(hz), lanes);
	return lanes;
}
/// One mode alone: mode 0 of lane 0 at @p fc (f/fs) and Q 20, gains 1; every other mode out of use.
[[nodiscard]] Lanes lone(float fc) {
	Lanes lanes{};
	for (auto& lane : lanes) {
		lane.active = 0;
	}
	lanes[0].active = 1;
	lanes[0].modes[0] = {.frequency = fc, .q = 20.f, .gain_left = 1.f, .gain_right = 1.f};
	return lanes;
}

[[nodiscard]] std::vector<float> noise(std::size_t n) {
	std::vector<float> v(n);
	uint32_t x = 12345;
	for (float& s : v) {
		x = (x * 1664525U) + 1013904223U;
		s = (static_cast<float>(x >> 8U) / 16777216.f) - 0.5f;
	}
	return v;
}

[[nodiscard]] bool same(std::span<const float> a, std::span<const float> b) {
	return std::ranges::equal(
	    a, b, [](float x, float y) { return std::bit_cast<uint32_t>(x) == std::bit_cast<uint32_t>(y); });
}

/// Renders @p blocks (their lengths) of noise through a resonator and a Bank, @p configure called before each block
/// with (resonator, bank, block index).
template <class Configure>
void both(std::span<const std::size_t> blocks, const Configure& configure, std::vector<float>& want_left,
          std::vector<float>& want_right, std::vector<float>& got_left, std::vector<float>& got_right) {
	std::size_t total = 0;
	for (const std::size_t n : blocks) {
		total += n;
	}
	const std::vector<float> in = noise(total);
	want_left.assign(total, 0.f);
	want_right.assign(total, 0.f);
	got_left.assign(total, 0.f);
	got_right.assign(total, 0.f);
	fp::ModalResonator resonator;
	Bank4 bank;
	std::size_t at = 0;
	for (std::size_t b = 0; b < blocks.size(); ++b) {
		configure(resonator, bank, b);
		const std::size_t n = blocks[b];
		const std::span<const float> x = std::span<const float>{in}.subspan(at, n);
		bank.render_block(x, std::span<float>{want_left}.subspan(at, n), std::span<float>{want_right}.subspan(at, n));
		resonator.render_block(x, std::span<float>{got_left}.subspan(at, n),
		                       std::span<float>{got_right}.subspan(at, n));
		at += n;
	}
}

void configure_bank(Bank4& bank, const Lanes& lanes) {
	for (std::size_t l = 0; l < 4; ++l) {
		bank.configure(l, lanes[l]);
	}
}

/// A lone mode gliding from @p from to @p to over a block of @p glide samples after a steady block of 64: the
/// resonator's output against an SVF stepped with its terms moving linearly, as the worst difference over the
/// glide block relative to its peak.
[[nodiscard]] float lone_glide_error(float from, float to, std::size_t glide) {
	const std::vector<float> in = noise(64 + glide);
	fp::ModalResonator resonator;
	std::vector<float> left(in.size()), right(in.size());
	resonator.configure(lone(from), fp::TermChange::JUMP);
	resonator.render_block(std::span<const float>{in}.first(64), std::span<float>{left}.first(64),
	                       std::span<float>{right}.first(64));
	resonator.configure(lone(to), fp::TermChange::GLIDE);
	resonator.render_block(std::span<const float>{in}.subspan(64), std::span<float>{left}.subspan(64),
	                       std::span<float>{right}.subspan(64));
	// The SVF's own g and k move linearly; each sample's terms are the SVF's for them
	const double g0 = std::tan(std::numbers::pi * from);
	const double g1 = std::tan(std::numbers::pi * to);
	const double k = 1.0 / 20.0;
	float ic1 = 0.f;
	float ic2 = 0.f;
	float worst = 0.f;
	float peak = 0.f;
	for (std::size_t t = 0; t < in.size(); ++t) {
		const double f = t < 64 ? 0.0 : static_cast<double>(t - 63) / static_cast<double>(glide);
		const double g = g0 + ((g1 - g0) * f);
		const auto a1 = static_cast<float>(1.0 / (1.0 + (g * (g + k))));
		const auto a2 = static_cast<float>(g * (1.0 / (1.0 + (g * (g + k)))));
		const auto a3 = static_cast<float>(g * g * (1.0 / (1.0 + (g * (g + k)))));
		float v2 = 0.f;
		const float bp = fp::svf_tick(a1, a2, a3, ic1, ic2, in[t], v2);
		if (t >= 64) {
			worst = std::max(worst, std::abs(left[t] - bp));
			peak = std::max(peak, std::abs(bp));
		}
	}
	return worst / peak;
}

} // namespace

// clang-format off
describe float_modal_resonator("a 64-mode resonator as four lanes, rendered modes outer", ${
	it("renders what Bank<ModalBank<16>, 4, mix::Sum> renders, bit for bit, a JUMP change between blocks included", _ {
		const std::array<std::size_t, 6> blocks{64, 64, 64, 64, 64, 64};
		std::vector<float> wl, wr, gl, gr;
		both(blocks, [](fp::ModalResonator& r, Bank4& b, std::size_t k) {
			if (k == 0 || k == 3) {
				const Lanes lanes = lanes_of(k == 0 ? 110.f : 150.f);
				r.configure(lanes, fp::TermChange::JUMP);
				configure_bank(b, lanes);
			}
		}, wl, wr, gl, gr);
		expect(same(gl, wl)).to_be_true();
		expect(same(gr, wr)).to_be_true();
	});

	it("renders blocks of 1 and of 37 samples as the Bank does", _ {
		const std::array<std::size_t, 5> blocks{1, 37, 64, 1, 37};
		std::vector<float> wl, wr, gl, gr;
		both(blocks, [](fp::ModalResonator& r, Bank4& b, std::size_t k) {
			if (k == 0) {
				const Lanes lanes = lanes_of(110.f);
				r.configure(lanes, fp::TermChange::JUMP);
				configure_bank(b, lanes);
			}
		}, wl, wr, gl, gr);
		expect(same(gl, wl)).to_be_true();
		expect(same(gr, wr)).to_be_true();
	});

	it("glides a lone mode's terms linearly across the next block, landing at its last sample", _ {
		expect(lone_glide_error(0.01f, 0.015f, 64)).to_be_less_than(1e-5f);
	});

	it("keeps a ringing mode's energy through a large pitch glide (a +7 semitone glide at 0.2 fs, input silent)", _ {
		// A lone mode at Q 1000 rings, then glides up a fifth with nothing coming in. An SVF whose frequency rises keeps
		// less of its output level (about 3 dB here, whether it jumps or re-voices in runs); the glide keeps within a
		// decibel of a jump, where terms blended between two pitches would damp it by tens of decibels
		const auto ringing = [](float fc) {
			Lanes lanes = lone(fc);
			lanes[0].modes[0].q = 1000.f;
			return lanes;
		};
		const std::vector<float> excite = noise(64);
		const std::vector<float> silence(128, 0.f);
		const auto after = [&](fp::TermChange change, std::vector<float>& quiet, std::vector<float>& moved) {
			fp::ModalResonator resonator;
			std::vector<float> l(64), r(64), qr(128), mr(128);
			resonator.configure(ringing(0.2f), fp::TermChange::JUMP);
			resonator.render_block(excite, l, r);
			resonator.render_block(silence, quiet, qr);
			resonator.configure(ringing(0.2f * std::exp2(7.f / 12.f)), change);
			resonator.render_block(silence, moved, mr);
		};
		std::vector<float> quiet_l(128), glide_l(128), jump_quiet(128), jump_l(128);
		after(fp::TermChange::GLIDE, quiet_l, glide_l);
		after(fp::TermChange::JUMP, jump_quiet, jump_l);
		const auto tail = [](const std::vector<float>& x) {
			double e = 0.0;
			for (std::size_t i = x.size() - 16; i < x.size(); ++i) {
				e += static_cast<double>(x[i]) * static_cast<double>(x[i]);
			}
			return e;
		};
		const double glide_db = 10.0 * std::log10(tail(glide_l) / tail(quiet_l));
		const double jump_db = 10.0 * std::log10(tail(jump_l) / tail(jump_quiet));
		expect(glide_db).to_be_greater_than(jump_db - 1.0);
	});

	it("lands a glide on its targets when the block is shorter than the last", _ {
		expect(lone_glide_error(0.01f, 0.015f, 24)).to_be_less_than(1e-5f);
	});

	it("lands a glide on its targets when the block is longer than the last", _ {
		expect(lone_glide_error(0.01f, 0.015f, 100)).to_be_less_than(1e-5f);
	});

	it("glides as it jumps when only the active count shrinks: the leaving mode goes, the kept one holds", _ {
		Lanes two = lone(0.01f);
		two[0].active = 2;
		two[0].modes[1] = {.frequency = 0.02f, .q = 20.f, .gain_left = 1.f, .gain_right = 1.f};
		const Lanes one = lone(0.01f);
		const std::vector<float> in = noise(128);
		std::vector<float> a(128), b(128), c(128), d(128);
		fp::ModalResonator glided;
		fp::ModalResonator jumped;
		glided.configure(two, fp::TermChange::JUMP);
		jumped.configure(two, fp::TermChange::JUMP);
		glided.render_block(std::span<const float>{in}.first(64), std::span<float>{a}.first(64), std::span<float>{b}.first(64));
		jumped.render_block(std::span<const float>{in}.first(64), std::span<float>{c}.first(64), std::span<float>{d}.first(64));
		glided.configure(one, fp::TermChange::GLIDE);
		jumped.configure(one, fp::TermChange::JUMP);
		glided.render_block(std::span<const float>{in}.subspan(64), std::span<float>{a}.subspan(64), std::span<float>{b}.subspan(64));
		jumped.render_block(std::span<const float>{in}.subspan(64), std::span<float>{c}.subspan(64), std::span<float>{d}.subspan(64));
		expect(same(a, c)).to_be_true();
	});

	it("keeps silence through a GLIDE configure at rest", _ {
		fp::ModalResonator resonator;
		resonator.configure(lanes_of(110.f), fp::TermChange::JUMP);
		const std::vector<float> zero(64, 0.f);
		std::vector<float> l(64, 1.f), r(64, 1.f);
		resonator.render_block(zero, l, r);
		resonator.configure(lanes_of(165.f), fp::TermChange::GLIDE);
		resonator.render_block(zero, l, r);
		expect(std::ranges::all_of(l, [](float s) { return s == 0.f; })).to_be_true();
		expect(std::ranges::all_of(r, [](float s) { return s == 0.f; })).to_be_true();
	});

	it("keeps a pending glide through a block of no samples", _ {
		const std::vector<float> in = noise(128);
		const auto glide = [&](bool empty_block) {
			fp::ModalResonator resonator;
			std::vector<float> l(128), r(128);
			resonator.configure(lanes_of(110.f), fp::TermChange::JUMP);
			resonator.render_block(std::span<const float>{in}.first(64), std::span<float>{l}.first(64), std::span<float>{r}.first(64));
			resonator.configure(lanes_of(150.f), fp::TermChange::GLIDE);
			if (empty_block) {
				resonator.render_block({}, {}, {});
			}
			resonator.render_block(std::span<const float>{in}.subspan(64), std::span<float>{l}.subspan(64), std::span<float>{r}.subspan(64));
			return l;
		};
		expect(same(glide(true), glide(false))).to_be_true();
	});

	it("takes its terms at once after reset, and for a mode coming into use", _ {
		const std::vector<float> in = noise(128);
		std::vector<float> l1(64), r1(64), l2(64), r2(64);
		fp::ModalResonator glided;
		glided.configure(lanes_of(110.f), fp::TermChange::JUMP);
		glided.render_block(std::span<const float>{in}.first(64), l1, r1);
		glided.reset();
		glided.configure(lanes_of(150.f), fp::TermChange::GLIDE);
		glided.render_block(std::span<const float>{in}.subspan(64), l1, r1);
		fp::ModalResonator jumped;
		jumped.configure(lanes_of(150.f), fp::TermChange::JUMP);
		jumped.render_block(std::span<const float>{in}.subspan(64), l2, r2);
		expect(same(l1, l2)).to_be_true();
		Lanes one = lone(0.01f);
		Lanes two = one;
		two[0].active = 2;
		two[0].modes[1] = {.frequency = 0.02f, .q = 20.f, .gain_left = 1.f, .gain_right = 1.f};
		std::vector<float> a(128), b(128), c(128), d(128);
		fp::ModalResonator grows_glide;
		fp::ModalResonator grows_jump;
		grows_glide.configure(one, fp::TermChange::JUMP);
		grows_jump.configure(one, fp::TermChange::JUMP);
		grows_glide.render_block(std::span<const float>{in}.first(64), std::span<float>{a}.first(64), std::span<float>{b}.first(64));
		grows_jump.render_block(std::span<const float>{in}.first(64), std::span<float>{c}.first(64), std::span<float>{d}.first(64));
		grows_glide.configure(two, fp::TermChange::GLIDE);
		grows_jump.configure(two, fp::TermChange::JUMP);
		grows_glide.render_block(std::span<const float>{in}.subspan(64), std::span<float>{a}.subspan(64), std::span<float>{b}.subspan(64));
		grows_jump.render_block(std::span<const float>{in}.subspan(64), std::span<float>{c}.subspan(64), std::span<float>{d}.subspan(64));
		expect(same(a, c)).to_be_true(); // mode 0 unchanged, mode 1 new: no ramp from terms it never had
	});

	it("keeps silence in silence out exactly at rest", _ {
		fp::ModalResonator resonator;
		resonator.configure(lanes_of(110.f), fp::TermChange::JUMP);
		const std::vector<float> zero(64, 0.f);
		std::vector<float> l(64, 1.f), r(64, 1.f);
		resonator.render_block(zero, l, r);
		expect(std::ranges::all_of(l, [](float s) { return s == 0.f; })).to_be_true();
		expect(std::ranges::all_of(r, [](float s) { return s == 0.f; })).to_be_true();
	});

	it("stays within a rounding tolerance of Mono<ModalBank<64>> at fixed settings", _ {
		const std::vector<float> in = noise(64 * 8);
		dsp::Mono<fp::ModalBank<64>> mono{voiced(110.f)};
		fp::ModalResonator resonator;
		resonator.configure(lanes_of(110.f), fp::TermChange::JUMP);
		std::vector<float> l1(in.size()), r1(in.size()), l2(in.size()), r2(in.size());
		for (std::size_t b = 0; b < 8; ++b) {
			const std::span<const float> x = std::span<const float>{in}.subspan(b * 64, 64);
			mono.render_block(x, std::span<float>{l1}.subspan(b * 64, 64), std::span<float>{r1}.subspan(b * 64, 64));
			resonator.render_block(x, std::span<float>{l2}.subspan(b * 64, 64), std::span<float>{r2}.subspan(b * 64, 64));
		}
		float worst = 0.f;
		float peak = 0.f;
		for (std::size_t i = 0; i < in.size(); ++i) {
			worst = std::max({worst, std::abs(l1[i] - l2[i]), std::abs(r1[i] - r2[i])});
			peak = std::max({peak, std::abs(l1[i]), std::abs(r1[i])});
		}
		// The lanes' sums are added at the end, not mode by mode: rounding only
		expect(worst / peak).to_be_less_than(1e-5f);
	});
});
// clang-format on

CPPSPEC_SPEC(float_modal_resonator)
