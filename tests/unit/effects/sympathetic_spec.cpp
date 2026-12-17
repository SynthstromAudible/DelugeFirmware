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

// deluge.fx.sympathetic: its params and tunings; strings tuned to the input's harmonics ring on longer; each string's
// fundamental falls in the decay; a moving root or a tuning step glides with no click; any input stays bounded, a
// played note under 1; the ends of the root stay finite; dirty memory is silent; it sleeps; its lines are the host's.

#include "effects/kinds/sympathetic.h"

#include "../plugin/effect_fixtures.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "plugin/effect.h"
#include "plugin/events.h"
#include "plugin/instrument.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_least'
#include <cppspec.hpp>

namespace {

namespace plugin = deluge::plugin;
namespace kinds = deluge::effects::kinds;

/// The fixture host, every allocation filled with 1e3: memory a kind must not hear before it writes it.
struct DirtyHost : spec_fx::Host {
	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align, plugin::Placement where) {
		void* p = spec_fx::Host::allocate(bytes, align, where);
		if (p != nullptr) {
			auto* f = static_cast<float*>(p);
			std::fill_n(f, bytes / sizeof(float), 1e3f);
		}
		return p;
	}
};

using Fx = kinds::SympatheticFx<spec_fx::Host>;
static_assert(plugin::effect<Fx, spec_fx::Host>);

constexpr float kRate = 48000.f;
constexpr uint32_t kBlock = 64;
constexpr plugin::Activate kActivate{.sample_rate = kRate, .max_block = kBlock};

using Params = std::vector<std::pair<plugin::ParamId, float>>;

template <class F, class H = spec_fx::Host>
struct Running {
	H host;
	F fx;
	Running() {
		std::ignore = fx.activate(kActivate, host);
		fx.start_processing();
	}
	Running(const Running&) = delete;
	Running& operator=(const Running&) = delete;
	Running(Running&&) = delete;
	Running& operator=(Running&&) = delete;
	~Running() { fx.deactivate(); }
};

/// What a run plays: its input (mono, both channels), the params for each block, its output.
struct Played {
	std::vector<float> left;
	std::vector<float> right;
	std::vector<plugin::Status> status;
};

/// @p in through @p fx, blocks of kBlock, @p params_at(b) the params for block b.
template <class F, class P>
Played play(F& fx, const std::vector<float>& in, const P& params_at, uint32_t frames = kBlock) {
	Played out;
	for (std::size_t at = 0, b = 0; at + frames <= in.size(); at += frames, ++b) {
		std::vector<float> l(in.begin() + static_cast<std::ptrdiff_t>(at),
		                     in.begin() + static_cast<std::ptrdiff_t>(at + frames));
		std::vector<float> r = l;
		std::vector<plugin::Event> events;
		for (const auto& [id, value] : params_at(b)) {
			events.push_back({.offset = 0, .body = plugin::ParamValue{.id = id, .value = value}});
		}
		plugin::EffectBlock block{.frames = frames, .events = events, .transport = {}, .left = l, .right = r};
		out.status.push_back(fx.process(block));
		out.left.insert(out.left.end(), l.begin(), l.end());
		out.right.insert(out.right.end(), r.begin(), r.end());
	}
	return out;
}

/// The same params every block.
[[nodiscard]] auto always(const Params& p) {
	return [p](std::size_t) { return p; };
}

[[nodiscard]] double rms(const std::vector<float>& x, std::size_t from, std::size_t to) {
	double e = 0.0;
	for (std::size_t i = from; i < to; ++i) {
		e += static_cast<double>(x[i]) * x[i];
	}
	return std::sqrt(e / static_cast<double>(to - from));
}

/// The samples of both channels that are finite numbers, against their count.
[[nodiscard]] std::size_t finite(const Played& p) {
	return static_cast<std::size_t>(std::ranges::count_if(p.left, [](float v) { return std::isfinite(v); })
	                                + std::ranges::count_if(p.right, [](float v) { return std::isfinite(v); }));
}

[[nodiscard]] double peak(const std::vector<float>& x) {
	double p = 0.0;
	for (const float v : x) {
		p = std::max(p, std::fabs(static_cast<double>(v)));
	}
	return p;
}

/// The magnitude of @p y's component at @p f cycles a sample over [from, from + n), Hann-windowed.
[[nodiscard]] double bin(const std::vector<float>& y, std::size_t from, std::size_t n, double f) {
	double re = 0.0;
	double im = 0.0;
	for (std::size_t k = 0; k < n; ++k) {
		const double w =
		    0.5 - (0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(n)));
		const double a = 2.0 * std::numbers::pi * f * static_cast<double>(k);
		re += w * y[from + k] * std::cos(a);
		im -= w * y[from + k] * std::sin(a);
	}
	return std::hypot(re, im);
}

/// The largest block RMS of @p y's first difference from block @p first on: a click's step stands out in it.
[[nodiscard]] double edge(const std::vector<float>& y, std::size_t first) {
	double worst = 0.0;
	for (std::size_t b = first; b < y.size() / kBlock; ++b) {
		double e = 0.0;
		for (std::size_t i = std::max<std::size_t>(b * kBlock, 1); i < (b + 1) * kBlock; ++i) {
			const double d = static_cast<double>(y[i]) - y[i - 1];
			e += d * d;
		}
		worst = std::max(worst, std::sqrt(e / static_cast<double>(kBlock)));
	}
	return worst;
}

/// @p seconds of a @p hz sawtooth at @p amplitude, then silence to @p total seconds.
[[nodiscard]] std::vector<float> saw(float hz, float amplitude, float seconds, float total) {
	std::vector<float> x(static_cast<std::size_t>(total * kRate), 0.f);
	for (std::size_t i = 0; i < static_cast<std::size_t>(seconds * kRate); ++i) {
		const float phase = std::fmod(static_cast<float>(i) * hz / kRate, 1.f);
		x[i] = amplitude * ((2.f * phase) - 1.f);
	}
	return x;
}

/// A 200-sample burst at @p amplitude, then silence to @p total seconds.
[[nodiscard]] std::vector<float> burst(float amplitude, float total) {
	std::vector<float> x(static_cast<std::size_t>(total * kRate), 0.f);
	uint32_t s = 12345;
	for (std::size_t i = 0; i < 200; ++i) {
		s = (s * 1664525U) + 1013904223U;
		x[i] = amplitude * ((static_cast<float>(s >> 8U) / 8388608.f) - 1.f);
	}
	return x;
}

} // namespace

// clang-format off
describe sympathetic("deluge.fx.sympathetic", ${
	it("publishes its params, the tuning's steps by name", _ {
		const auto params = Fx::params();
		expect(params.size()).to_equal(std::size_t{6});
		const std::array<std::string, 6> names{"pitch", "tuning", "coupling", "decay", "brightness", "level"};
		const std::array<float, 6> defaults{50.f, 1.f, 0.4f, 8.f, 0.5f, 0.5f};
		for (std::size_t k = 0; k < 6; ++k) {
			expect(params[k].id.value).to_equal(static_cast<uint32_t>(k));
			expect(std::string{params[k].name}).to_equal(names[k]);
			expect(params[k].default_value).to_equal(defaults[k]);
			expect(static_cast<int>(params[k].scope)).to_equal(static_cast<int>(plugin::ModScope::Layer));
		}
		expect(params[3].min).to_equal(0.5f);
		expect(params[3].max).to_equal(30.f);
		expect(static_cast<int>(params[3].space)).to_equal(static_cast<int>(plugin::ModSpace::Log));
		expect(params[1].max).to_equal(4.f);
		expect(params[1].flags.has(plugin::ParamFlag::Stepped)).to_equal(true);
		expect(params[1].flags.has(plugin::ParamFlag::Enum)).to_equal(true);
		expect(std::string{params[1].choices[1]}).to_equal(std::string{"Fifths"});
		expect(std::string{params[1].choices[4]}).to_equal(std::string{"Scale"});
	});

	it("voice returns the strings' frequencies", _ {
		const Fx fx;
		const Fx::Voicing voicing = fx.voice(0, 110.0f, 48000.f, 0.125f);
		expect(voicing.frequencies)
		    .to_equal(std::array<float, Fx::kStrings>{0x1.90f336p-5f, 0x1.90f336p-4f, 0x1.90f33cp-3f, 0x1.90f33cp-2f,
		                                              0x1.921c14p-5f, 0x1.921c14p-4f, 0x1.921c18p-3f, 0x1.921c18p-2f});
		expect(voicing.gains).to_equal(std::array<float, Fx::kStrings>{
		    0x1.fff2e4p-1f, 0x1.fff2e4p-1f, 0x1.fff2e4p-1f, 0x1.fff2e4p-1f, 0x1.fff2e4p-1f, 0x1.fff2e4p-1f,
		    0x1.fff2e4p-1f, 0x1.fff2e4p-1f});
	});
	it("holds each tuning's intervals", _ {
		const std::array<std::array<float, 8>, 5> want{{{-12.f, 0.f, 12.f, 24.f, -11.95f, 0.05f, 12.05f, 24.05f},
		                                                 {-12.f, -5.f, 0.f, 7.f, 12.f, 19.f, 24.f, 31.f},
		                                                 {0.f, 4.f, 7.f, 12.f, 16.f, 19.f, 24.f, 28.f},
		                                                 {0.f, 3.f, 7.f, 12.f, 15.f, 19.f, 24.f, 27.f},
		                                                 {0.f, 2.f, 4.f, 5.f, 7.f, 9.f, 11.f, 12.f}}};
		for (uint32_t t = 0; t < 5; ++t) {
			for (std::size_t s = 0; s < 8; ++s) {
				expect(Fx::interval(t, s)).to_equal(want[t][s]);
			}
		}
	});

	it("rings strings tuned to its input's harmonics longer", _ {
		const std::vector<float> in = saw(110.f, 0.3f, 0.2f, 2.f);
		const auto tail = [&](float root) {
			Running<Fx> r;
			const Played p = play(r.fx, in, always({{Fx::kPitch, root}}));
			return rms(p.left, static_cast<std::size_t>(kRate), p.left.size()) + rms(p.right, static_cast<std::size_t>(kRate), p.right.size());
		};
		to_be_at_least(expect(tail(45.f)), 2.0 * tail(46.f)); // 110 Hz's root against a semitone off
	});

	it("decays each string's fundamental in its decay", _ {
		Running<Fx> r;
		// Full coupling and level, measured 0.25 s to 0.75 s: well above the floor the kind sleeps under
		const Played p = play(r.fx, burst(0.5f, 1.5f),
		                      always({{Fx::kPitch, 57.f}, {Fx::kTuning, 1.f}, {Fx::kDecay, 1.f}, {Fx::kCoupling, 1.f},
		                              {Fx::kLevel, 1.f}}));
		const std::vector<float>& y = p.left; // Fifths: the root (220 Hz, string 2) on the left, alone at its pitch there
		const double f = 220.0 / kRate;
		const double fall = 20.0 * std::log10(bin(y, 12000, 8192, f) / bin(y, 36000, 8192, f));
		to_be_at_most(expect(std::fabs(fall - 30.0) / 30.0), 0.1);
	});

	it("decays its top strings in the decay too, the damping's loss at their pitch made up", _ {
		Running<Fx> r;
		// Scale on A4: the 880 Hz string (12) on the right shares no harmonic with the others there (2, 5, 9). At the
		// default brightness its damping alone would take ~13 dB a second more than a 2 s decay's 30
		const Played p = play(r.fx, burst(0.5f, 1.5f),
		                      always({{Fx::kPitch, 69.f}, {Fx::kTuning, 4.f}, {Fx::kDecay, 2.f}, {Fx::kCoupling, 1.f},
		                              {Fx::kLevel, 1.f}}));
		const double f = 880.0 / kRate;
		const double fall = 20.0 * std::log10(bin(p.right, 12000, 8192, f) / bin(p.right, 36000, 8192, f));
		to_be_at_most(expect(std::fabs(fall - 15.0) / 15.0), 0.1);
	});

	it("tunes each string to its interval within a cent", _ {
		Running<Fx> r;
		const Played p = play(r.fx, burst(0.5f, 1.5f),
		                      always({{Fx::kPitch, 69.f}, {Fx::kTuning, 4.f}, {Fx::kDecay, 30.f}, {Fx::kCoupling, 1.f},
		                              {Fx::kLevel, 1.f}}));
		double best = 0.0;
		double at = 0.0;
		for (double hz = 870.0; hz <= 890.0; hz += 0.05) {
			const double m = bin(p.right, 4800, 65536, hz / kRate);
			if (m > best) {
				best = m;
				at = hz;
			}
		}
		to_be_at_most(expect(std::fabs(1200.0 * std::log2(at / 880.0))), 1.0);
	});

	it("renders blocks of any size alike: 61 frames (the scalar tails) against 64", _ {
		const std::vector<float> in = saw(110.f, 0.3f, 0.3f, 1.f);
		const Params params{{Fx::kPitch, 45.f}, {Fx::kCoupling, 1.f}, {Fx::kLevel, 1.f}};
		Running<Fx> a;
		Running<Fx> b;
		const Played whole = play(a.fx, in, always(params));
		const Played odd = play(b.fx, in, [&](std::size_t blk) { return blk == 0 ? params : Params{}; }, 61);
		const std::size_t n = std::min(whole.left.size(), odd.left.size());
		double worst = 0.0;
		for (std::size_t i = 0; i < n; ++i) {
			worst = std::max({worst, std::fabs(static_cast<double>(whole.left[i]) - odd.left[i]),
			                  std::fabs(static_cast<double>(whole.right[i]) - odd.right[i])});
		}
		to_be_at_most(expect(worst), 1e-4);
	});

	it("passes the dry signal untouched from its first block at level 0", _ {
		Running<Fx> r;
		const std::vector<float> in = burst(0.5f, 0.1f);
		const Played p = play(r.fx, in, always({{Fx::kLevel, 0.f}, {Fx::kCoupling, 1.f}}));
		double worst = 0.0;
		for (std::size_t i = 0; i < p.left.size(); ++i) {
			worst = std::max(worst, std::fabs(static_cast<double>(p.left[i]) - in[i]));
		}
		expect(worst).to_equal(0.0);
	});

	it("round-trips its state: nothing, as a map", _ {
		const auto value = Fx::encode(Fx::State{}, {});
		expect(value.is_map()).to_be_true();
		Fx::State back{};
		expect(Fx::decode(value, back, {}).has_value()).to_be_true();
		expect(Fx::decode(deluge::serialization::Value::make_integer(1), back, {}).has_value()).to_be_false();
	});

	it("glides a root moved every block without a click", _ {
		const std::vector<float> in = saw(110.f, 0.2f, 3.f, 3.f);
		const auto run = [&](bool moving) {
			Running<Fx> r;
			return play(r.fx, in, [&](std::size_t b) {
				const float t = moving ? std::clamp((static_cast<float>(b) - 750.f) / 50.f, 0.f, 1.f) : 0.f;
				return Params{{Fx::kPitch, 45.f + (7.f * t)}};
			});
		};
		const Played moving = run(true);
		const Played still = run(false);
		to_be_at_most(expect(edge(moving.left, 750)), edge(still.left, 750) * 1.41);
	});

	it("glides a tuning step without a click", _ {
		const std::vector<float> in = saw(110.f, 0.2f, 3.f, 3.f);
		const auto run = [&](bool step) {
			Running<Fx> r;
			return play(r.fx, in, [&](std::size_t b) {
				return Params{{Fx::kPitch, 45.f}, {Fx::kTuning, step && b >= 1000 ? 2.f : 1.f}};
			});
		};
		const Played stepped = run(true);
		const Played still = run(false);
		to_be_at_most(expect(edge(stepped.left, 990)), edge(still.left, 990) * 1.41);
	});

	it("stays bounded under a held full-scale note at every maximum", _ {
		std::vector<float> in(static_cast<std::size_t>(3.f * kRate));
		for (std::size_t i = 0; i < in.size(); ++i) {
			in[i] = std::sin(2.f * std::numbers::pi_v<float> * 110.f * static_cast<float>(i) / kRate);
		}
		Running<Fx> r;
		const Played p = play(r.fx, in, always({{Fx::kPitch, 45.f}, {Fx::kCoupling, 1.f}, {Fx::kDecay, 30.f}, {Fx::kLevel, 1.f}}));
		expect(finite(p)).to_equal(2 * p.left.size());
		to_be_at_most(expect(std::max(peak(p.left), peak(p.right))), 2.0);
	});

	it("keeps a played note under 1 at the defaults", _ {
		Running<Fx> r;
		const Played p = play(r.fx, burst(0.5f, 2.f), always({}));
		to_be_at_most(expect(std::max(peak(p.left), peak(p.right))), 0.999);
	});

	it("clamps its strings at the ends of the root", _ {
		for (const float root : {0.f, 127.f}) {
			Running<Fx> r;
			const Played p = play(r.fx, burst(0.5f, 0.5f), always({{Fx::kPitch, root}}));
			expect(finite(p)).to_equal(2 * p.left.size());
		}
	});

	it("is silent on dirty memory with no input", _ {
		Running<kinds::SympatheticFx<DirtyHost>, DirtyHost> r;
		const Played p = play(r.fx, std::vector<float>(kBlock * 16, 0.f), always({}));
		expect(peak(p.left) + peak(p.right)).to_equal(0.0);
	});

	it("sleeps once its tail has decayed", _ {
		Running<Fx> r;
		const Played p = play(r.fx, burst(0.5f, 3.f), always({{Fx::kDecay, 1.f}}));
		const auto slept = std::find(p.status.begin(), p.status.end(), plugin::Status::Sleep);
		expect(static_cast<std::size_t>(slept - p.status.begin())).to_be_less_than(p.status.size()); // it slept
		to_be_at_most(expect(static_cast<double>(slept - p.status.begin()) * kBlock / kRate), 1.5);
	});

	it("takes its lines from the host, Large, and frees them", _ {
		spec_fx::Host host;
		{
			Fx fx;
			expect(fx.activate(kActivate, host)).to_equal(true);
			bool large = false;
			for (const auto& [p, entry] : host.live) {
				large = large || (entry.second == plugin::Placement::Large && entry.first >= 8 * 2052 * sizeof(float));
			}
			expect(large).to_equal(true);
			fx.deactivate();
		}
		expect(host.live.size()).to_equal(std::size_t{0});
	});
});
// clang-format on

CPPSPEC_SPEC(sympathetic)
