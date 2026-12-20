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

// ShiftTracker: y += (x - y) >> N, returning y (TRACK) or x - y (REMOVE). Each mode is pinned against the expression
// its user runs: REMOVE at N = 11 against the delay's DC blocker, TRACK at N = 7 against the low-pass ladder's noise
// follower. Both take the difference after the update. Full-scale and extreme inputs, whose differences overflow Q31,
// are pinned against the same expressions computed through uint32_t, wrapping as the hardware does. Then
// Mono<ShiftTracker> against a hand loop over the kernel.

#include "dsp/core/buffer_view.h"
#include "dsp/core/fixed_point_names.h"
#include "dsp/fixed/filter/shift_tracker.h"

#include "dsp/core/concepts.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/fixed/noise/noise.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <type_traits>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fixed;

namespace {

using Blocker = ShiftTracker<11>;
using Follower = ShiftTracker<7>;

static_assert(processor_kernel<Blocker>);
static_assert(moded_kernel<Blocker>);
static_assert(!std::is_polymorphic_v<Blocker>);
static_assert(processor<Mono<Blocker>>);
static_assert(Blocker::coefficients({.mode = Blocker::Mode::REMOVE}).mode == Blocker::Mode::REMOVE);
static_assert(Blocker::coefficients({}).mode == Blocker::Mode::TRACK);

/// The samples the long comparisons run.
constexpr std::size_t kLongRun = 10'000;
/// The seed of every noise input.
constexpr uint32_t kSeed = 0x0DC0'B10C;
/// The extremes of Q31.
constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
constexpr int32_t kMax = std::numeric_limits<int32_t>::max();

/// @p n samples of seeded noise at half scale, so that x - y, for y tracking x, stays inside Q31.
std::vector<int32_t> half_scale_noise(std::size_t n, uint32_t seed) {
	SeededNoise noise{seed};
	std::vector<int32_t> v(n);
	for (int32_t& x : v) {
		x = noise.render() >> 1;
	}
	return v;
}

/// 64 samples alternating between INT32_MIN and INT32_MAX, then @p n samples of full-scale seeded noise.
std::vector<int32_t> extreme_then_full_scale(std::size_t n, uint32_t seed) {
	std::vector<int32_t> v;
	for (std::size_t i = 0; i < 64; ++i) {
		v.push_back(i % 2 == 0 ? kMin : kMax);
	}
	SeededNoise noise{seed};
	for (std::size_t i = 0; i < n; ++i) {
		v.push_back(noise.render());
	}
	return v;
}

/// @p a - @p b through uint32_t: two's complement, wrapping modulo 2^32.
int32_t sub_mod(int32_t a, int32_t b) {
	return static_cast<int32_t>(static_cast<uint32_t>(a) - static_cast<uint32_t>(b));
}

/// @p a + @p b through uint32_t: two's complement, wrapping modulo 2^32.
int32_t add_mod(int32_t a, int32_t b) {
	return static_cast<int32_t>(static_cast<uint32_t>(a) + static_cast<uint32_t>(b));
}

/// Whether @p a - @p b leaves Q31.
bool difference_overflows(int32_t a, int32_t b) {
	const int64_t d = int64_t{a} - int64_t{b};
	return d < int64_t{kMin} || d > int64_t{kMax};
}

/// The block lengths the wrapper comparisons run, ending on a long odd one.
constexpr std::array<std::size_t, 6> kLengths{1, 2, 3, 7, 64, 129};

} // namespace

// clang-format off
describe shift_tracker_spec_body("ShiftTracker", ${
	it("takes the difference after the update", _ {
		constexpr int32_t x = int32_t{1} << 20;
		Blocker::State track{};
		expect(Blocker::step<Blocker::Mode::TRACK>({}, {}, track, Q<31>::from_raw(x)).raw()).to_equal(int32_t{512});
		expect(track.y.raw()).to_equal(int32_t{512});

		Blocker::State remove{};
		expect(Blocker::step<Blocker::Mode::REMOVE>({.mode = Blocker::Mode::REMOVE}, {}, remove, Q<31>::from_raw(x)).raw())
		    .to_equal(x - int32_t{512});
		expect(remove.y.raw()).to_equal(int32_t{512});
	});

	it("removes the slow part at N = 11 exactly as the delay's DC blocker does", _ {
		const std::vector<int32_t> in = half_scale_noise(kLongRun, kSeed);
		const Blocker::Coefficients c = Blocker::coefficients({.mode = Blocker::Mode::REMOVE});
		Blocker::State s{};
		int32_t hp = 0;
		for (const int32_t sample : in) {
			int32_t x = sample;
			hp += (x - hp) >> 11;
			x -= hp;
			expect(Blocker::step<Blocker::Mode::REMOVE>(c, {}, s, Q<31>::from_raw(sample)).raw()).to_equal(x);
		}
		expect(s.y.raw()).to_equal(hp);
		expect(hp).not_().to_equal(int32_t{0});
	});

	it("tracks at N = 7 exactly as the low-pass ladder's noise follower does", _ {
		SeededNoise noise{kSeed};
		const Follower::Coefficients c = Follower::coefficients({.mode = Follower::Mode::TRACK});
		Follower::State s{};
		int32_t noise_last = 0;
		for (std::size_t i = 0; i < kLongRun; ++i) {
			const int32_t drawn = noise.render() >> 2;
			const int32_t distance_to_go = drawn - noise_last;
			noise_last += distance_to_go >> 7;
			expect(Follower::step<Follower::Mode::TRACK>(c, {}, s, Q<31>::from_raw(drawn)).raw()).to_equal(noise_last);
		}
		expect(s.y.raw()).to_equal(noise_last);
		expect(noise_last).not_().to_equal(int32_t{0});
	});

	it("wraps as two's complement at full scale and at the extremes, in both modes", _ {
		const std::vector<int32_t> in = extreme_then_full_scale(kLongRun, kSeed);
		const Blocker::Coefficients remove_c = Blocker::coefficients({.mode = Blocker::Mode::REMOVE});
		const Follower::Coefficients track_c = Follower::coefficients({.mode = Follower::Mode::TRACK});
		Blocker::State remove{};
		Follower::State track{};
		int32_t hp = 0;
		int32_t noise_last = 0;
		std::size_t remove_wraps = 0;
		std::size_t track_wraps = 0;
		for (const int32_t x : in) {
			remove_wraps += difference_overflows(x, hp) ? 1 : 0;
			hp = add_mod(hp, sub_mod(x, hp) >> 11);
			const int32_t removed = sub_mod(x, hp);
			remove_wraps += difference_overflows(x, hp) ? 1 : 0;
			expect(Blocker::step<Blocker::Mode::REMOVE>(remove_c, {}, remove, Q<31>::from_raw(x)).raw()).to_equal(removed);

			track_wraps += difference_overflows(x, noise_last) ? 1 : 0;
			noise_last = add_mod(noise_last, sub_mod(x, noise_last) >> 7);
			expect(Follower::step<Follower::Mode::TRACK>(track_c, {}, track, Q<31>::from_raw(x)).raw()).to_equal(noise_last);
		}
		expect(remove.y.raw()).to_equal(hp);
		expect(track.y.raw()).to_equal(noise_last);
		expect(remove_wraps).to_be_greater_than(std::size_t{100});
		expect(track_wraps).to_be_greater_than(std::size_t{100});
	});

	it("runs in Mono as a hand loop over the kernel, its state carried from block to block", _ {
		for (const Blocker::Mode mode : {Blocker::Mode::TRACK, Blocker::Mode::REMOVE}) {
			Mono<Blocker> mono{{.mode = mode}};
			const Blocker::Coefficients c = Blocker::coefficients({.mode = mode});
			Blocker::State s{};
			uint32_t seed = kSeed;
			for (const std::size_t n : kLengths) {
				const std::vector<int32_t> in = half_scale_noise(n, seed++);
				std::vector<int32_t> got(n);
				mono.render_block(typed_view(std::span{in}), typed_view(std::span{got}));
				for (std::size_t i = 0; i < n; ++i) {
					const int32_t want = mode == Blocker::Mode::TRACK
					                     ? Blocker::step<Blocker::Mode::TRACK>(c, {}, s, Q<31>::from_raw(in[i])).raw()
					                     : Blocker::step<Blocker::Mode::REMOVE>(c, {}, s, Q<31>::from_raw(in[i])).raw();
					expect(got[i]).to_equal(want);
				}
				expect(mono.state().y.raw()).to_equal(s.y.raw());
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(shift_tracker_spec, shift_tracker_spec_body)
