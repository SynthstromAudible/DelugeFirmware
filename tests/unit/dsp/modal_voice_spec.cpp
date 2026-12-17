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

// The modal voice: each mode rings as the SVF band-pass's pole does and peaks at Q; a glide keeps a mode's energy;
// four groups are the sum of each alone; the longest decay stays bounded; a zeroed state is at rest.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/mono.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/physical/modal_bank.h"
#include "dsp/float/physical/modal_resonator.h"
#include "dsp/float/physical/modal_voice.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <random>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

namespace {

constexpr std::size_t kBlock = 128;

/// One mode at @p f (f/fs), @p q and a gain of 1; the rest silent.
[[nodiscard]] fp::ModalVoiceSettings one_mode(f32 f, f32 q) {
	fp::ModalVoiceSettings s{};
	s.frequency[0] = f;
	s.q[0] = q;
	s.gain[0] = 1.f;
	s.active = 1;
	return s;
}

/// @p in through a modal voice configured with @p s at its start, block by block.
[[nodiscard]] std::vector<f32> rung(const fp::ModalVoiceSettings& s, const std::vector<f32>& in) {
	fp::ModalVoiceState state{};
	std::array<Pack<f32, 4>, kBlock> acc{};
	std::vector<f32> out(in.size());
	for (std::size_t at = 0; at < in.size(); at += kBlock) {
		fp::ModalVoice voice{state};
		voice.configure(s, fp::TermChange::GLIDE); // a voice not yet started takes its poles at once
		voice.render(in.data() + at, out.data() + at, std::min(kBlock, in.size() - at), acc.data());
	}
	return out;
}

/// @p in through Mono<ModalBank<4>> with one mode at @p f and @p q.
[[nodiscard]] std::vector<f32> svf(f32 f, f32 q, const std::vector<f32>& in) {
	fp::ModalBank<4>::Settings s{};
	s.modes[0] = {.frequency = f, .q = q, .gain_left = 1.f, .gain_right = 0.f};
	s.active = 1;
	Mono<fp::ModalBank<4>> bank{s};
	std::vector<f32> left(in.size());
	std::vector<f32> right(in.size());
	for (std::size_t at = 0; at < in.size(); at += kBlock) {
		bank.render_block(fp::Signal{in.data() + at, kBlock}, fp::Buffer{left.data() + at, kBlock},
		                  fp::Buffer{right.data() + at, kBlock});
	}
	return left;
}

[[nodiscard]] double rms(const std::vector<f32>& x, std::size_t from, std::size_t to) {
	double e = 0.0;
	for (std::size_t i = from; i < to; ++i) {
		e += static_cast<double>(x[i]) * x[i];
	}
	return std::sqrt(e / static_cast<double>(to - from));
}

[[nodiscard]] double peak(const std::vector<f32>& x, std::size_t from, std::size_t to) {
	double p = 0.0;
	for (std::size_t i = from; i < to; ++i) {
		p = std::max(p, std::fabs(static_cast<double>(x[i])));
	}
	return p;
}

[[nodiscard]] std::vector<f32> impulse(std::size_t n) {
	std::vector<f32> x(n, 0.f);
	x[0] = 1.f;
	return x;
}

/// Upward zero crossings over [from, to) per sample: the ringing frequency, f/fs.
[[nodiscard]] double ringing(const std::vector<f32>& y, std::size_t from, std::size_t to) {
	std::size_t first = 0;
	std::size_t last = 0;
	std::size_t count = 0;
	for (std::size_t i = from + 1; i < to; ++i) {
		if (y[i - 1] < 0.f && y[i] >= 0.f) {
			first = count == 0 ? i : first;
			last = i;
			++count;
		}
	}
	return static_cast<double>(count - 1) / static_cast<double>(last - first);
}

} // namespace

// clang-format off
describe modal_voice_spec_body("ModalVoice", ${
	fp::FlushToZero ftz;

	it("rings an impulse as the analytic decaying sine of the SVF's pole, Q·2(1 − r)·r^n·sin(nθ)", _ {
		constexpr double kF = 0.01;
		constexpr double kQ = 50.0;
		const std::vector<f32> y = rung(one_mode(static_cast<f32>(kF), static_cast<f32>(kQ)), impulse(2048));
		const double g = std::tan(std::numbers::pi * kF);
		const double k = 1.0 / kQ;
		const double c0 = 1.0 + (g * (g + k));
		const double r = std::sqrt((1.0 + (g * (g - k))) / c0);
		const double theta = std::acos((1.0 - (g * g)) / (c0 * r));
		const double scale = kQ * 2.0 * (1.0 - r);
		double worst = 0.0;
		for (std::size_t n = 0; n < y.size(); ++n) {
			const double want = scale * std::pow(r, static_cast<double>(n)) * std::sin(theta * static_cast<double>(n));
			worst = std::max(worst, std::fabs(want - y[n]));
		}
		to_be_at_most(expect(worst), 2e-3 * scale);
	});

	it("rings and decays as the SVF band-pass mode does", _ {
		for (const f32 f : {0.002f, 0.01f, 0.05f, 0.2f}) {
			const std::vector<f32> c = rung(one_mode(f, 80.f), impulse(8192));
			const std::vector<f32> v = svf(f, 80.f, impulse(8192));
			to_be_at_most(expect(std::fabs(ringing(c, 64, 4096) / ringing(v, 64, 4096) - 1.0)), 0.005);
			const double decay_c = rms(c, 2048, 3072) / rms(c, 512, 1536);
			const double decay_v = rms(v, 2048, 3072) / rms(v, 512, 1536);
			to_be_at_most(expect(std::fabs((decay_c / decay_v) - 1.0)), 0.05);
		}
	});

	it("peaks at about Q at its centre", _ {
		constexpr f32 kF = 0.02f;
		constexpr f32 kQ = 40.f;
		std::vector<f32> sine(16384);
		for (std::size_t i = 0; i < sine.size(); ++i) {
			sine[i] = static_cast<f32>(std::sin(2.0 * std::numbers::pi * kF * static_cast<double>(i)));
		}
		const double c = rms(rung(one_mode(kF, kQ), sine), 8192, 16384) * std::numbers::sqrt2;
		to_be_at_most(expect(std::fabs((c / kQ) - 1.0)), 0.05);
	});

	it("keeps a ringing mode's energy through a glide, as its radius alone says", _ {
		constexpr f32 kQ = 400.f;
		fp::ModalVoiceState state{};
		std::array<Pack<f32, 4>, kBlock> acc{};
		std::vector<f32> out(kBlock);
		const std::vector<f32> zero(kBlock, 0.f);
		const auto block = [&](f32 f, fp::TermChange change, const std::vector<f32>& in) {
			fp::ModalVoice voice{state};
			voice.configure(one_mode(f, kQ), change);
			voice.render(in.data(), out.data(), kBlock, acc.data());
		};
		block(0.01f, fp::TermChange::JUMP, impulse(kBlock));
		for (int b = 0; b < 8; ++b) {
			block(0.01f, fp::TermChange::JUMP, zero);
		}
		const double before = peak(out, 0, kBlock);
		block(0.015f, fp::TermChange::GLIDE, zero); // a fifth up over one block, the Q kept
		block(0.015f, fp::TermChange::JUMP, zero);
		const double r0 = std::exp(-std::numbers::pi * 0.01 / kQ);
		const double r1 = std::exp(-std::numbers::pi * 0.015 / kQ);
		// The peak envelope a block on, compensated for the output scale's change with the radius
		const double expected = std::pow(std::sqrt(r0 * r1), static_cast<double>(kBlock))
		                        * std::pow(r0, static_cast<double>(kBlock)) * ((1.0 - r1) / (1.0 - r0));
		to_be_at_most(expect(std::fabs((peak(out, 0, kBlock) / before) / expected - 1.0)), 0.05);
	});

	it("sums its groups as each alone, to rounding", _ {
		fp::ModalVoiceSettings all{};
		std::array<fp::ModalVoiceSettings, 4> alone{};
		for (std::size_t i = 0; i < fp::kModalModes; ++i) {
			const f32 f = 0.003f * static_cast<f32>(i + 1);
			const f32 q = 60.f + (10.f * static_cast<f32>(i));
			const f32 g = 1.f / static_cast<f32>(i + 1);
			all.frequency[i] = f;
			all.q[i] = q;
			all.gain[i] = g;
			fp::ModalVoiceSettings& one = alone[i / 4];
			one.frequency[i % 4] = f;
			one.q[i % 4] = q;
			one.gain[i % 4] = g;
			one.active = 4;
		}
		all.active = fp::kModalModes;
		std::mt19937 rng{0xBEEF};
		std::uniform_real_distribution<f32> d{-0.1f, 0.1f};
		std::vector<f32> in(kBlock * 16);
		for (f32& x : in) {
			x = d(rng);
		}
		const std::vector<f32> together = rung(all, in);
		std::vector<double> parts(in.size(), 0.0);
		for (const fp::ModalVoiceSettings& one : alone) {
			const std::vector<f32> y = rung(one, in);
			for (std::size_t i = 0; i < in.size(); ++i) {
				parts[i] += y[i];
			}
		}
		double worst = 0.0;
		for (std::size_t i = 0; i < in.size(); ++i) {
			worst = std::max(worst, std::fabs(static_cast<double>(together[i]) - parts[i]));
		}
		to_be_at_most(expect(worst), 1e-5 * peak(together, 0, together.size()));
	});

	it("stays bounded at the longest decay on a low note", _ {
		constexpr f32 kF = 20.f / 44100.f;
		// The voicing's Q for a 30 s T60: π·f·T60·fs / ln 1000
		const f32 q = std::min(std::numbers::pi_v<f32> * kF * 30.f * 44100.f / 6.9077553f, 1e7f);
		std::vector<f32> in(44100 * 10, 0.f);
		in[0] = 1.f;
		const std::vector<f32> y = rung(one_mode(kF, q), in);
		std::size_t finite = 0;
		for (const f32 v : y) {
			finite += std::isfinite(v) ? 1 : 0;
		}
		expect(finite).to_equal(y.size());
		to_be_at_most(expect(peak(y, y.size() - 44100, y.size())), peak(y, 0, 44100));
	});

	it("brings a group in mid-note that never sounded, at its own pole", _ {
		// Four modes for three blocks, then all sixteen gliding: groups 1–3 were never rendered (their stored radius 0).
		// Their first block must match a fresh voice's, not glide from nothing.
		fp::ModalVoiceSettings four = one_mode(0.01f, 200.f);
		for (std::size_t i = 1; i < 4; ++i) {
			four.frequency[i] = 0.01f * static_cast<f32>(i + 1);
			four.q[i] = 200.f;
		}
		four.active = 4;
		fp::ModalVoiceSettings later{};
		for (std::size_t i = 4; i < fp::kModalModes; ++i) { // the first group silent: only the new groups are heard
			later.frequency[i] = 0.003f * static_cast<f32>(i + 1);
			later.q[i] = 300.f;
			later.gain[i] = 0.1f;
		}
		later.active = fp::kModalModes;
		fp::ModalVoiceState state{};
		std::array<Pack<f32, 4>, kBlock> acc{};
		std::vector<f32> out(kBlock);
		const std::vector<f32> zero(kBlock, 0.f);
		for (int b = 0; b < 3; ++b) {
			fp::ModalVoice voice{state};
			voice.configure(four, fp::TermChange::GLIDE);
			voice.render(zero.data(), out.data(), kBlock, acc.data());
		}
		fp::ModalVoice voice{state};
		voice.configure(later, fp::TermChange::GLIDE);
		const std::vector<f32> in = impulse(kBlock);
		voice.render(in.data(), out.data(), kBlock, acc.data());
		fp::ModalVoiceState fresh_state{};
		fp::ModalVoice fresh{fresh_state};
		fresh.configure(later, fp::TermChange::JUMP);
		std::vector<f32> want(kBlock);
		fresh.render(in.data(), want.data(), kBlock, acc.data());
		std::size_t differ = 0;
		for (std::size_t i = 0; i < kBlock; ++i) {
			differ += out[i] != want[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
	});

	it("brings a rested group back at its new pole, not turning from its old one", _ {
		fp::ModalVoiceSettings all{};
		for (std::size_t i = 0; i < fp::kModalModes; ++i) {
			all.frequency[i] = 0.004f * static_cast<f32>(i + 1);
			all.q[i] = 150.f;
		}
		all.active = fp::kModalModes;
		fp::ModalVoiceSettings twelve = all;
		twelve.active = 12;
		fp::ModalVoiceSettings back{}; // only the last group heard, at new frequencies
		for (std::size_t i = 12; i < fp::kModalModes; ++i) {
			back.frequency[i] = 0.007f * static_cast<f32>(i + 1);
			back.q[i] = 150.f;
			back.gain[i] = 0.1f;
		}
		back.active = fp::kModalModes;
		fp::ModalVoiceState state{};
		std::array<Pack<f32, 4>, kBlock> acc{};
		std::vector<f32> out(kBlock);
		const std::vector<f32> zero(kBlock, 0.f);
		for (const fp::ModalVoiceSettings* s : {&all, &twelve}) {
			fp::ModalVoice voice{state};
			voice.configure(*s, fp::TermChange::GLIDE);
			voice.render(zero.data(), out.data(), kBlock, acc.data());
		}
		fp::ModalVoice voice{state};
		voice.configure(back, fp::TermChange::GLIDE);
		const std::vector<f32> in = impulse(kBlock);
		voice.render(in.data(), out.data(), kBlock, acc.data());
		fp::ModalVoiceState fresh_state{};
		fp::ModalVoice fresh{fresh_state};
		fresh.configure(back, fp::TermChange::JUMP);
		std::vector<f32> want(kBlock);
		fresh.render(in.data(), want.data(), kBlock, acc.data());
		std::size_t differ = 0;
		for (std::size_t i = 0; i < kBlock; ++i) {
			differ += out[i] != want[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
	});

	it("keeps a modulated mode's decay: vibrato or a moving Q", _ {
		// A 20 s T60 at 0.01: over 2 s it falls 6 dB, whether the pitch wobbles (a vibrato's turn) or the Q does
		const f32 q = std::numbers::pi_v<f32> * 0.01f * 20.f * 44100.f / 6.9077553f;
		for (const bool vibrato : {true, false}) {
			fp::ModalVoiceState state{};
			std::array<Pack<f32, 4>, kBlock> acc{};
			std::vector<f32> y(44100 * 2);
			std::vector<f32> in(y.size(), 0.f);
			in[0] = 1.f;
			for (std::size_t at = 0, b = 0; at + kBlock <= y.size(); at += kBlock, ++b) {
				const f32 wobble = b % 2 == 0 ? 1.f : -1.f;
				const f32 f = vibrato ? 0.01f * (1.f + (1e-4f * wobble)) : 0.01f;
				const f32 mode_q = vibrato ? q : q * (1.f + (0.01f * wobble));
				fp::ModalVoice voice{state};
				voice.configure(one_mode(f, mode_q), fp::TermChange::GLIDE);
				voice.render(in.data() + at, y.data() + at, kBlock, acc.data());
			}
			const double fall = 20.0 * std::log10(peak(y, 1024, 1024 + 4410) / peak(y, 88200 - 4410 - 256, 88200 - 256));
			const double want = 60.0 * ((88200.0 - 4410.0 - 256.0 - 1024.0) / 44100.0) / 20.0;
			to_be_at_most(expect(std::fabs(fall - want)), 0.1 * want);
		}
	});

	it("tunes its low modes to the pole's exact angle", _ {
		for (const f32 hz : {10.f, 20.f, 30.f}) {
			const double f = hz / 48000.0;
			constexpr double kQ = 100.0;
			const double g = std::tan(std::numbers::pi * f);
			const double k = 1.0 / kQ;
			const double c0 = 1.0 + (g * (g + k));
			const double b = g * std::sqrt(4.0 - (k * k)) / c0; // r·sin θ, exactly
			fp::ModalVoiceState state{};
			fp::ModalVoice voice{state};
			voice.configure(one_mode(static_cast<f32>(f), static_cast<f32>(kQ)), fp::TermChange::JUMP);
			std::array<Pack<f32, 4>, kBlock> acc{};
			std::vector<f32> out(kBlock);
			const std::vector<f32> zero(kBlock, 0.f);
			voice.render(zero.data(), out.data(), kBlock, acc.data());
			// θ ≈ b/r for these: 1 cent is 0.058 % of the angle
			to_be_at_most(expect(std::fabs((static_cast<double>(state.b[0]) / b) - 1.0)), 2e-4);
		}
	});

	it("starts at rest from a zeroed state", _ {
		fp::ModalVoiceSettings s{};
		for (std::size_t i = 0; i < fp::kModalModes; ++i) {
			s.frequency[i] = 0.004f * static_cast<f32>(i + 1);
			s.q[i] = 200.f;
			s.gain[i] = 0.1f;
		}
		s.active = fp::kModalModes;
		const std::vector<f32> y = rung(s, std::vector<f32>(kBlock * 4, 0.f));
		expect(peak(y, 0, y.size())).to_equal(0.0);
	});
});
// clang-format on

DELUGE_SPEC(modal_voice_spec, modal_voice_spec_body)
