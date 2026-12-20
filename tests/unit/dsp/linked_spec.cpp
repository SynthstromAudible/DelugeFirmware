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

#include "dsp/core/concepts.h"
#include "dsp/core/fixed_point_names.h"
#include "dsp/core/frame.h"
#include "dsp/core/kernel.h"
#include "dsp/core/linked.h"
#include "dsp/core/mono.h"
#include "dsp/core/stereo.h"
#include "dsp/core/stereo_sample.h"
#include "dsp/core/types.h"
#include "dsp/fixed/filter/one_pole.h"
#include "dsp/fixed/filter/shift_tracker.h"
#include "dsp/fixed/noise/noise.h"
#include "dsp/fixed/shaping/antialiased_tanh.h"

#include "loop_state_kernels.h"

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "run_kernels.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

namespace {

using fixed::AntialiasedTanh;
using fixed::OnePole;
using fixed::SeededNoise;
using Tracker = fixed::ShiftTracker<11>;
/// A tracker at a shift of 1, whose large steps meet the wraps within a few frames.
using FastTracker = fixed::ShiftTracker<1>;

/// A processor kernel without modes or prepare: a Q31 gain (Q1.31, scaled ×2 to reach unity).
struct Gain {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {
		Q<31> gain; ///< Q1.31.
	};
	struct Coefficients {
		Q<31> gain; ///< Q1.31.
	};
	struct State {};
	static Coefficients coefficients(const Settings& s) { return {.gain = s.gain}; }
	[[gnu::always_inline]] static Q<31> step(const Coefficients& c, const EmptyBlock& /*b*/, State& /*s*/, Q<31> x) {
		return mul_as_wrap<Q<31>>(x, c.gain);
	}
};

/// The one noise stream every lane of a NoisyAdd draws from.
SeededNoise shared_noise{0x5eed};

/// A processor kernel adding one draw of the shared noise stream to each sample.
struct NoisyAdd {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {};
	struct Coefficients {};
	struct State {};
	static Coefficients coefficients(const Settings& /*s*/) { return {}; }
	[[gnu::always_inline]] static Q<31> step(const Coefficients& /*c*/, const EmptyBlock& /*b*/, State& /*s*/,
	                                         Q<31> x) {
		return add_wrap(x, Q<31>::from_raw(shared_noise.render()));
	}
};

/// How many prepares have run, across every lane and every block.
int prepare_sequence = 0;

/// A pass-through kernel whose prepare counts its calls per lane and records when, in the global sequence, it last ran.
struct CountingPrepare {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {};
	struct Coefficients {};
	struct State {
		int prepares; ///< How many times this lane's prepare has run.
		int last;     ///< The global sequence number of this lane's last prepare.
	};
	static Coefficients coefficients(const Settings& /*s*/) { return {}; }
	static EmptyBlock prepare(const Coefficients& /*c*/, State& s, std::size_t /*n*/) {
		++s.prepares;
		s.last = ++prepare_sequence;
		return {};
	}
	[[gnu::always_inline]] static Q<31> step(const Coefficients& /*c*/, const EmptyBlock& /*b*/, State& /*s*/,
	                                         Q<31> x) {
		return x;
	}
};

/// A processor kernel whose Block comes from its lane's State: prepare takes a sixteenth of the running sum, which
/// every step of the block adds to its output, and each step moves the sum by half the input. A lane stepped with
/// another lane's Block gives another lane's offset.
struct StateBiased {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {};
	struct Coefficients {};
	struct State {
		Q<31> acc; ///< The running sum of half the input.
	};
	struct Block {
		Q<31> bias; ///< A sixteenth of the sum at the start of the block.
	};
	static Coefficients coefficients(const Settings& /*s*/) { return {}; }
	static Block prepare(const Coefficients& /*c*/, State& s, std::size_t /*n*/) {
		return {.bias = scale_shr_floor<4>(s.acc)};
	}
	[[gnu::always_inline]] static Q<31> step(const Coefficients& /*c*/, const Block& b, State& s, Q<31> x) {
		s.acc = add_wrap(s.acc, scale_shr_floor<1>(x));
		return add_wrap(s.acc, b.bias);
	}
};

/// A generator kernel: counts up from 1 by its step, per lane.
struct Counter {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {
		Q<31> by; ///< The increment per sample.
	};
	struct Coefficients {
		Q<31> by; ///< The increment per sample.
	};
	struct State {
		Q<31> n; ///< The last value.
	};
	static Coefficients coefficients(const Settings& s) { return {.by = s.by}; }
	[[gnu::always_inline]] static Q<31> step(const Coefficients& c, const EmptyBlock& /*b*/, State& s) {
		s.n = add_wrap(s.n, c.by);
		return s.n;
	}
};

/// A mixer kernel: the running sum of a − b, per lane.
struct RunningDifference {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {};
	struct Coefficients {};
	struct State {
		Q<31> acc; ///< The sum so far.
	};
	static Coefficients coefficients(const Settings& /*s*/) { return {}; }
	[[gnu::always_inline]] static Q<31> step(const Coefficients& /*c*/, const EmptyBlock& /*b*/, State& s, Q<31> a,
	                                         Q<31> b) {
		s.acc = add_wrap(s.acc, sub_wrap(a, b));
		return s.acc;
	}
};

/// A block-staged kernel: a copy. Linked has no loop for it.
struct Staged {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {};
	struct Coefficients {};
	struct State {};
	static Coefficients coefficients(const Settings& /*s*/) { return {}; }
	static void process(const Coefficients& /*c*/, State& /*s*/, Signal<Q<31>> in, Buffer<Q<31>> out) {
		for (std::size_t i = 0; i < out.size(); ++i) {
			out[i] = in[i];
		}
	}
};

/// A control kernel: a level falling by one per sample. Linked has no loop for it.
struct BlockFall {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {};
	struct Coefficients {};
	struct State {
		Q<31> level; ///< Q1.31.
	};
	static Coefficients coefficients(const Settings& /*s*/) { return {}; }
	static Q<31> advance(const Coefficients& /*c*/, State& s, std::size_t n) {
		s.level = sub_wrap(s.level, Q<31>::from_raw(static_cast<int32_t>(n)));
		return s.level;
	}
};

/// Whether `Linked<K, N>` names a class: false when K fails the class's constraints.
template <typename K, std::size_t N>
concept wraps_in_lanes = requires { typename Linked<K, N>; };

static_assert(processor<Linked<OnePole, 4>>);
static_assert(processor<Linked<Gain, 1>>);
static_assert(generator<Linked<Counter, 3>>);
static_assert(mixer<Linked<RunningDifference, 2>>);
static_assert(processor<Linked<OnePole, 2, StereoSample>>);
static_assert(std::same_as<Linked<OnePole, 2, StereoSample>::value_type, StereoSample>);
static_assert(std::same_as<Linked<OnePole, 4>::value_type, Frame<Q<31>, 4>>);
static_assert(staged_kernel<Staged> && !wraps_in_lanes<Staged, 2>);
static_assert(control_kernel<BlockFall> && !wraps_in_lanes<BlockFall, 2>);
static_assert(wraps_in_lanes<Gain, 2>);
static_assert(!std::is_polymorphic_v<Linked<OnePole, 2>>);

/// The lane widths every case runs.
template <std::size_t... Ns>
struct Widths {
	/// Run @p body at every width, as `body.template operator()<N>()`.
	template <typename Body>
	static void each(Body&& body) {
		(body.template operator()<Ns>(), ...);
	}
};
using AllWidths = Widths<1, 2, 3, 4, 8>;

/// Run @p body at every lane of a width of @p N, lane 0 first, as `body.template operator()<Lane>()`.
template <std::size_t N, typename Body>
void each_lane(Body&& body) {
	[&]<std::size_t... Lane>(std::index_sequence<Lane...> /*lanes*/) {
		(body.template operator()<Lane>(), ...);
	}(std::make_index_sequence<N>{});
}

/// The block lengths every case runs.
constexpr std::size_t kMaxLength = 9;

/// Whether two states of a kernel are the same bit for bit. An empty State has no value, only a padding byte.
template <typename State>
bool same_state(const State& a, const State& b) {
	if constexpr (std::is_empty_v<State>) {
		return true;
	}
	else {
		static_assert(std::has_unique_object_representations_v<State>, "a State compared by bytes has no padding");
		using Bytes = std::array<unsigned char, sizeof(State)>;
		return std::bit_cast<Bytes>(a) == std::bit_cast<Bytes>(b);
	}
}

/// @brief A raw Q31 word as the sample type @p T.
template <typename T>
[[nodiscard]] constexpr T sample(int32_t x) {
	return T::from_raw(x);
}
/// @brief The raw word of a sample.
[[nodiscard]] constexpr int32_t word(Q<31> x) {
	return x.raw();
}

/// @p n frames of seeded noise, every lane its own stream, distinct per @p seed.
template <std::size_t N, typename T = Q<31>>
std::vector<Frame<T, N>> noise_frames(std::size_t n, uint32_t seed) {
	std::vector<Frame<T, N>> v(n);
	for (std::size_t lane = 0; lane < N; ++lane) {
		SeededNoise noise{seed + (static_cast<uint32_t>(lane) * 0x9e3779b9u)};
		for (std::size_t i = 0; i < n; ++i) {
			v[i][lane] = sample<T>(noise.render());
		}
	}
	return v;
}

/// Lane @p lane of @p frames, as a mono block.
template <std::size_t N, typename T>
std::vector<T> lane_of(const std::vector<Frame<T, N>>& frames, std::size_t lane) {
	std::vector<T> v(frames.size());
	for (std::size_t i = 0; i < frames.size(); ++i) {
		v[i] = frames[i][lane];
	}
	return v;
}

/// How many frames or samples differ between @p lanes and @p monos, plus how many lanes' states differ.
struct Mismatches {
	std::size_t samples = 0;  ///< Output samples that differ.
	std::size_t states = 0;   ///< Lanes whose final state differs.
	std::size_t compared = 0; ///< Output samples compared.
};

/// Run a processor kernel K as `Linked<K, N>` and as N `Mono<K>`s over two blocks of every length 1 to 9, configured
/// from @p first for block 0 and @p second for block 1, and count the differences.
template <typename K, std::size_t N>
Mismatches lanes_against_monos(const typename K::Settings& first, const typename K::Settings& second) {
	Mismatches m;
	for (std::size_t n = 1; n <= kMaxLength; ++n) {
		Linked<K, N> lanes{first};
		std::array<Mono<K>, N> monos;
		for (Mono<K>& mono : monos) {
			mono.configure(first);
		}
		for (uint32_t block = 0; block < 2; ++block) {
			if (block == 1) {
				lanes.configure(second);
				for (Mono<K>& mono : monos) {
					mono.configure(second);
				}
			}
			const std::vector<Frame<typename K::value_type, N>> in =
			    noise_frames<N, typename K::value_type>(n, (static_cast<uint32_t>(n) * 977u) + block);
			std::vector<Frame<typename K::value_type, N>> out(n);
			lanes.render_block(in, out);
			for (std::size_t lane = 0; lane < N; ++lane) {
				const std::vector<typename K::value_type> mono_in = lane_of(in, lane);
				std::vector<typename K::value_type> mono_out(n);
				monos[lane].render_block(mono_in, mono_out);
				for (std::size_t i = 0; i < n; ++i) {
					++m.compared;
					if (out[i][lane] != mono_out[i]) {
						++m.samples;
					}
				}
			}
		}
		for (std::size_t lane = 0; lane < N; ++lane) {
			if (!same_state(lanes.state(lane), monos[lane].state())) {
				++m.states;
			}
		}
	}
	return m;
}

/// The output samples compared over every length 1 to 9 and two blocks, at @p N lanes.
constexpr std::size_t compared_at(std::size_t lanes) {
	return lanes * 2 * (kMaxLength * (kMaxLength + 1) / 2);
}

/// The output samples compared at every width in AllWidths.
constexpr std::size_t kComparedAllWidths =
    compared_at(1) + compared_at(2) + compared_at(3) + compared_at(4) + compared_at(8);

/// Every width's mismatches for kernel K from @p first to @p second, summed.
template <typename K>
Mismatches at_every_width(const typename K::Settings& first, const typename K::Settings& second) {
	Mismatches sum;
	AllWidths::each([&]<std::size_t N>() {
		const Mismatches m = lanes_against_monos<K, N>(first, second);
		sum.samples += m.samples;
		sum.states += m.states;
		sum.compared += m.compared;
	});
	return sum;
}

/// Linked<K, N> against N Monos over four blocks of every length 1 to 9: the first and last whole frames, the middle
/// two lane @p Lane alone (`render_lane`), out of place and then in place, which only that lane's Mono renders. Counts
/// the differences, the states included.
template <typename K, std::size_t N, std::size_t Lane>
Mismatches lane_alone_against_monos(const typename K::Settings& settings) {
	Mismatches m;
	for (std::size_t n = 1; n <= kMaxLength; ++n) {
		Linked<K, N> lanes{settings};
		std::array<Mono<K>, N> monos;
		for (Mono<K>& mono : monos) {
			mono.configure(settings);
		}
		const auto compare = [&](const std::vector<typename K::value_type>& got,
		                         const std::vector<typename K::value_type>& want) {
			for (std::size_t i = 0; i < n; ++i) {
				++m.compared;
				m.samples += got[i] != want[i] ? 1 : 0;
			}
		};
		const auto whole = [&](uint32_t seed) {
			const std::vector<Frame<typename K::value_type, N>> in = noise_frames<N, typename K::value_type>(n, seed);
			std::vector<Frame<typename K::value_type, N>> out(n);
			lanes.render_block(in, out);
			for (std::size_t l = 0; l < N; ++l) {
				std::vector<typename K::value_type> mono_out(n);
				monos[l].render_block(lane_of(in, l), mono_out);
				compare(lane_of(out, l), mono_out);
			}
		};
		const auto seed = static_cast<uint32_t>(n) * 31u;
		whole(seed);
		const std::vector<typename K::value_type> in =
		    lane_of(noise_frames<N, typename K::value_type>(n, seed + 1), Lane);
		std::vector<typename K::value_type> out(n);
		std::vector<typename K::value_type> mono_out(n);
		lanes.template render_lane<Lane>(in, out);
		monos[Lane].render_block(in, mono_out);
		compare(out, mono_out);
		const std::vector<typename K::value_type> in_place_in =
		    lane_of(noise_frames<N, typename K::value_type>(n, seed + 3), Lane);
		std::vector<typename K::value_type> in_place = in_place_in;
		lanes.template render_lane<Lane>(in_place, in_place);
		monos[Lane].render_block(in_place_in, mono_out);
		compare(in_place, mono_out);
		whole(seed + 2);
		for (std::size_t l = 0; l < N; ++l) {
			m.states += same_state(lanes.state(l), monos[l].state()) ? 0 : 1;
		}
	}
	return m;
}

/// The output samples @ref lane_alone_against_monos compares at @p N lanes: two whole blocks and two of one lane's
/// blocks at every length 1 to 9.
constexpr std::size_t lane_alone_compared_at(std::size_t lanes) {
	return ((2 * lanes) + 2) * (kMaxLength * (kMaxLength + 1) / 2);
}

/// The output samples @ref lane_alone_against_monos compares over every lane of every width in AllWidths.
constexpr std::size_t kLaneAloneComparedAllWidths = (1 * lane_alone_compared_at(1)) + (2 * lane_alone_compared_at(2))
                                                    + (3 * lane_alone_compared_at(3)) + (4 * lane_alone_compared_at(4))
                                                    + (8 * lane_alone_compared_at(8));

/// Every lane of every width in AllWidths rendered alone, for kernel K at @p settings: the mismatches, summed.
template <typename K>
Mismatches every_lane_alone(const typename K::Settings& settings) {
	Mismatches sum;
	AllWidths::each([&]<std::size_t N>() {
		each_lane<N>([&]<std::size_t Lane>() {
			const Mismatches m = lane_alone_against_monos<K, N, Lane>(settings);
			sum.samples += m.samples;
			sum.states += m.states;
			sum.compared += m.compared;
		});
	});
	return sum;
}

/// Linked<K, N> in place against out of place over two blocks of every length 1 to 9; the count of differing samples.
template <typename K, std::size_t N>
std::size_t in_place_mismatches(const typename K::Settings& settings) {
	std::size_t mismatched = 0;
	for (std::size_t n = 1; n <= kMaxLength; ++n) {
		Linked<K, N> out_of_place{settings};
		Linked<K, N> in_place{settings};
		for (uint32_t block = 0; block < 2; ++block) {
			const std::vector<Frame<typename K::value_type, N>> in =
			    noise_frames<N, typename K::value_type>(n, 0x1234u + block);
			std::vector<Frame<typename K::value_type, N>> out(n);
			std::vector<Frame<typename K::value_type, N>> buffer = in;
			out_of_place.render_block(in, out);
			in_place.render_block(buffer, buffer);
			for (std::size_t i = 0; i < n; ++i) {
				for (std::size_t lane = 0; lane < N; ++lane) {
					mismatched += (buffer[i][lane] != out[i][lane]) ? 1 : 0;
				}
			}
		}
	}
	return mismatched;
}

/// K stepped lane by lane: K with its op-major opt-in withdrawn, so Linked steps each lane's State in turn.
template <typename K>
struct LaneByLane : K {
	static constexpr bool kLanePackable = false;
};

/// A generator kernel without modes, written over its value type: counts up from 1 by its step, per lane.
struct PackedCounter {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {
		Q<31> by; ///< The increment per sample.
	};
	struct Coefficients {
		Q<31> by; ///< The increment per sample.
	};
	template <class V>
	struct StateT {
		V n{}; ///< The last value.
	};
	using State = StateT<Q<31>>;
	static constexpr bool kLanePackable = true;
	static Coefficients coefficients(const Settings& s) { return {.by = s.by}; }
	template <class V>
	[[gnu::always_inline]] static V step(const Coefficients& c, const EmptyBlock& /*b*/, StateT<V>& s) {
		s.n = add_wrap(s.n, c.by);
		return s.n;
	}
};

/// PackedCounter declaring kStateInPlace: not lane-packable, so stepped lane by lane.
struct PackedCounterInPlace : PackedCounter {
	static constexpr bool kStateInPlace = true;
};

static_assert(lane_packable<PackedCounter> && !lane_packable<PackedCounterInPlace>);
static_assert(!lane_packable<loop_state_test::SplitLoop>);
static_assert(processor<Linked<loop_state_test::SplitLoop, 2>>);
static_assert(processor<Linked<loop_state_test::SplitLoopInPlace, 2>>);

/// The outputs and both lanes' final States of three @p n-frame blocks through Linked<K, 2>: set_level before each
/// block, XOR from the third. @p in_place renders each block over its own input.
struct SplitLanesRun {
	std::vector<int32_t> out; ///< Every frame's lanes' raw words, lane 0 first.
	loop_state_test::SplitCore::State lane0;
	loop_state_test::SplitCore::State lane1;
};

template <typename K>
SplitLanesRun run_split_lanes(std::size_t n, bool in_place) {
	Linked<K, 2> lanes{{.mode = loop_state_test::Mode::ADD}};
	SplitLanesRun run{};
	for (std::size_t block = 0; block < 3; ++block) {
		if (block == 2) {
			lanes.configure({.mode = loop_state_test::Mode::XOR});
		}
		lanes.template on<&K::set_level>(Q<31>::from_raw(static_cast<int32_t>((block * 1000) + 7)));
		const std::vector<Q<31>> l = loop_state_test::input(n, block);
		const std::vector<Q<31>> r = loop_state_test::input(n, block + 10);
		std::vector<Frame<Q<31>, 2>> buf(n);
		for (std::size_t i = 0; i < n; ++i) {
			buf[i].lane[0] = l[i];
			buf[i].lane[1] = r[i];
		}
		if (in_place) {
			lanes.render_block(buf, buf);
		}
		else {
			std::vector<Frame<Q<31>, 2>> dst(n);
			lanes.render_block(buf, dst);
			buf = dst;
		}
		for (const Frame<Q<31>, 2>& f : buf) {
			run.out.push_back(f.lane[0].raw());
			run.out.push_back(f.lane[1].raw());
		}
	}
	run.lane0 = lanes.state(0);
	run.lane1 = lanes.state(1);
	return run;
}

/// The outputs and both lanes' States after three @p n-sample blocks of lane 1 alone through Linked<K, 2>, XOR from
/// the third. @p in_place renders each block over its own input.
template <typename K>
SplitLanesRun run_split_lane1(std::size_t n, bool in_place) {
	Linked<K, 2> lanes{{.mode = loop_state_test::Mode::ADD}};
	SplitLanesRun run{};
	for (std::size_t block = 0; block < 3; ++block) {
		if (block == 2) {
			lanes.configure({.mode = loop_state_test::Mode::XOR});
		}
		std::vector<Q<31>> buf = loop_state_test::input(n, block);
		if (in_place) {
			lanes.template render_lane<1>(buf, buf);
		}
		else {
			std::vector<Q<31>> dst(n);
			lanes.template render_lane<1>(buf, dst);
			buf = dst;
		}
		for (const Q<31> x : buf) {
			run.out.push_back(x.raw());
		}
	}
	run.lane0 = lanes.state(0);
	run.lane1 = lanes.state(1);
	return run;
}

/// A mixer kernel without modes, written over its value type: the running sum of a − b, per lane.
struct PackedDifference {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {};
	struct Coefficients {};
	template <class V>
	struct StateT {
		V acc{}; ///< The sum so far.
	};
	using State = StateT<Q<31>>;
	static constexpr bool kLanePackable = true;
	static Coefficients coefficients(const Settings& /*s*/) { return {}; }
	template <class V>
	[[gnu::always_inline]] static V step(const Coefficients& /*c*/, const EmptyBlock& /*b*/, StateT<V>& s,
	                                     std::type_identity_t<V> a, std::type_identity_t<V> b) {
		s.acc = add_wrap(s.acc, sub_wrap(a, b));
		return s.acc;
	}
};

static_assert(generator_kernel<PackedCounter> && lane_packable<PackedCounter>);
static_assert(mixer_kernel<PackedDifference> && lane_packable<PackedDifference>);

/// A one-pole that declares a prepare: op-major is not offered to a kernel with one.
struct PreparedPole : OnePole {
	static EmptyBlock prepare(const Coefficients& /*c*/, State& /*s*/, std::size_t /*n*/) { return {}; }
};

/// A one-pole that declares a reset quirk: op-major is not offered to a kernel with one.
struct QuirkResetPole : OnePole {
	static void reset(State& s) { s.z = Q<31>::from_raw(1); }
};

static_assert(lane_packable<OnePole> && lane_packable<Tracker> && lane_packable<FastTracker>);
static_assert(!lane_packable<Gain> && !lane_packable<AntialiasedTanh> && !lane_packable<StateBiased>);
static_assert(!lane_packable<LaneByLane<OnePole>> && !lane_packable<LaneByLane<Tracker>>);
static_assert(processor_kernel<PreparedPole> && !lane_packable<PreparedPole>);
static_assert(processor_kernel<QuirkResetPole> && !lane_packable<QuirkResetPole>);

/// A kernel that declares the opt-in but whose state and step are not written over its value type.
struct UnwrittenOptIn : AntialiasedTanh {
	static constexpr bool kLanePackable = true;
};

/// A counter written over its value type whose state is over-aligned, so its size no longer shows every member is a V.
struct OverAlignedCounter : PackedCounter {
	template <class V>
	struct alignas(8) StateT {
		V n{};     ///< The last value.
		V spare{}; ///< Unused.
	};
	using State = StateT<Q<31>>;
	template <class V>
	[[gnu::always_inline]] static V step(const Coefficients& c, const EmptyBlock& /*b*/, StateT<V>& s) {
		s.n = add_wrap(s.n, c.by);
		return s.n;
	}
};

static_assert(!lane_packable<OverAlignedCounter>, "an over-aligned packed state is not op-major");

/// A pass-through written over its value type with no memory: an empty State is no whole q31 word.
struct EmptyPackedPass {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {};
	struct Coefficients {};
	template <class V>
	struct StateT {};
	using State = StateT<Q<31>>;
	static constexpr bool kLanePackable = true;
	static Coefficients coefficients(const Settings& /*s*/) { return {}; }
	template <class V>
	[[gnu::always_inline]] static V step(const Coefficients& /*c*/, const EmptyBlock& /*b*/, StateT<V>& /*s*/,
	                                     std::type_identity_t<V> x) {
		return x;
	}
};

static_assert(processor_kernel<EmptyPackedPass> && !lane_packable<EmptyPackedPass>,
              "an empty State is not op-major, so an op-major Linked never reads a State as zero words");
static_assert(!detail::lane_pack_opt_in_met<EmptyPackedPass>,
              "a kernel opting in with an empty State is rejected by Linked, not stepped lane by lane");

static_assert(detail::lane_pack_opt_in_met<OnePole> && detail::lane_pack_opt_in_met<Tracker>
                  && detail::lane_pack_opt_in_met<PackedCounter> && detail::lane_pack_opt_in_met<Gain>
                  && detail::lane_pack_opt_in_met<LaneByLane<OnePole>>,
              "a kernel that opts in and is written over V, or does not opt in, is accepted by Linked");
static_assert(detail::lane_pack_opt_in_met<PreparedPole> && detail::lane_pack_opt_in_met<QuirkResetPole>,
              "a kernel with a prepare or a reset quirk keeps the lane-by-lane fallback");
static_assert(!detail::lane_pack_opt_in_met<UnwrittenOptIn> && !detail::lane_pack_opt_in_met<OverAlignedCounter>,
              "a kernel that opts in without being written over V is rejected by Linked");
static_assert(processor<Linked<LaneByLane<OnePole>, 4>>);
static_assert(std::same_as<decltype(std::declval<const Linked<OnePole, 3>&>().state(0)), OnePole::State>,
              "an op-major Linked reads a lane's State out of the packed state, by value");
static_assert(std::same_as<decltype(std::declval<const Linked<LaneByLane<OnePole>, 3>&>().state(0)), OnePole::State>,
              "a lane-by-lane Linked gives a lane's State by value too, so state() is a snapshot in both forms");
static_assert(std::same_as<decltype(std::declval<const Stereo<OnePole>&>().left()), OnePole::State>
              && std::same_as<decltype(std::declval<const Stereo<OnePole>&>().right()), OnePole::State>);
static_assert(std::same_as<decltype(std::declval<const Stereo<LaneByLane<OnePole>>&>().left()), OnePole::State>
                  && std::same_as<decltype(std::declval<const Stereo<LaneByLane<OnePole>>&>().right()), OnePole::State>,
              "a Stereo's channel states are snapshots in both forms");

/// The extremes of a Q31 word.
constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
constexpr int32_t kMax = std::numeric_limits<int32_t>::max();

/// @p n frames for the wrap cases: in each lane INT32_MIN, INT32_MAX and full-scale noise in turn, the pattern shifted
/// by one frame per lane, so x − z, x − y and the outputs leave q31 within a few frames in every lane.
template <std::size_t N, typename T = Q<31>>
std::vector<Frame<T, N>> extreme_frames(std::size_t n, uint32_t seed) {
	std::vector<Frame<T, N>> v = noise_frames<N, T>(n, seed);
	for (std::size_t i = 0; i < n; ++i) {
		for (std::size_t lane = 0; lane < N; ++lane) {
			const std::size_t phase = (i + lane) % 3;
			if (phase == 0) {
				v[i][lane] = sample<T>(kMin);
			}
			else if (phase == 1) {
				v[i][lane] = sample<T>(kMax);
			}
		}
	}
	return v;
}

/// Run K op-major (`Linked<K, N>`) and lane by lane (`Linked<LaneByLane<K>, N>`) over two blocks of every length 1 to
/// 9, configured from @p first for block 0 and @p second for block 1, on the wrap frames, and count the differences.
template <typename K, std::size_t N>
Mismatches op_major_against_lane_by_lane(const typename K::Settings& first, const typename K::Settings& second) {
	Mismatches m;
	for (std::size_t n = 1; n <= kMaxLength; ++n) {
		Linked<K, N> op_major{first};
		Linked<LaneByLane<K>, N> lane_by_lane{first};
		for (uint32_t block = 0; block < 2; ++block) {
			if (block == 1) {
				op_major.configure(second);
				lane_by_lane.configure(second);
			}
			const std::vector<Frame<typename K::value_type, N>> in =
			    extreme_frames<N, typename K::value_type>(n, (static_cast<uint32_t>(n) * 131u) + block);
			std::vector<Frame<typename K::value_type, N>> packed_out(n);
			std::vector<Frame<typename K::value_type, N>> lane_out(n);
			op_major.render_block(in, packed_out);
			lane_by_lane.render_block(in, lane_out);
			for (std::size_t i = 0; i < n; ++i) {
				for (std::size_t lane = 0; lane < N; ++lane) {
					++m.compared;
					m.samples += packed_out[i][lane] != lane_out[i][lane] ? 1 : 0;
				}
			}
		}
		for (std::size_t lane = 0; lane < N; ++lane) {
			m.states += same_state(op_major.state(lane), lane_by_lane.state(lane)) ? 0 : 1;
		}
	}
	return m;
}

/// Every width's op-major mismatches for kernel K from @p first to @p second, summed.
template <typename K>
Mismatches op_major_at_every_width(const typename K::Settings& first, const typename K::Settings& second) {
	Mismatches sum;
	AllWidths::each([&]<std::size_t N>() {
		const Mismatches m = op_major_against_lane_by_lane<K, N>(first, second);
		sum.samples += m.samples;
		sum.states += m.states;
		sum.compared += m.compared;
	});
	return sum;
}

/// Whether @p a − @p b leaves Q31.
bool difference_overflows(int32_t a, int32_t b) {
	const int64_t d = int64_t{a} - int64_t{b};
	return d < int64_t{kMin} || d > int64_t{kMax};
}

/// A long run of the wrap frames at N = 4, op-major against lane by lane, one frame at a time. Counts the output
/// samples that differ and the steps whose x − @p memory (read from the lane-by-lane state before the step) leaves q31.
template <typename K, typename Memory>
std::pair<std::size_t, std::size_t> long_wrap_run(const typename K::Settings& settings, Memory memory) {
	constexpr std::size_t kFrames = 300;
	using T = K::value_type;
	const std::vector<Frame<T, 4>> in = extreme_frames<4, T>(kFrames, 0xE7E7u);
	Linked<K, 4> op_major{settings};
	Linked<LaneByLane<K>, 4> lane_by_lane{settings};
	std::size_t mismatched = 0;
	std::size_t wraps = 0;
	for (const Frame<T, 4>& frame : in) {
		for (std::size_t lane = 0; lane < 4; ++lane) {
			wraps += difference_overflows(word(frame[lane]), word(memory(lane_by_lane.state(lane)))) ? 1 : 0;
		}
		const Frame<T, 4> packed = op_major.render(frame);
		const Frame<T, 4> stepped = lane_by_lane.render(frame);
		for (std::size_t lane = 0; lane < 4; ++lane) {
			mismatched += packed[lane] != stepped[lane] ? 1 : 0;
		}
	}
	return {mismatched, wraps};
}

} // namespace

/// The counter the event probes draw from: the n-th lane an event runs on is stamped n.
std::int32_t event_counter = 0;

/// A generator kernel stepped lane by lane, with events that write the counter into a lane's State.
struct StampLane {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {
		Q<31> offset; ///< Added to a stamp by `stamp_c`.
	};
	struct Coefficients {
		Q<31> offset; ///< Added to a stamp by `stamp_c`.
	};
	struct State {
		Q<31> n{};    ///< The last stamp.
		Q<31> keep{}; ///< Written by `set_keep`, never by `stamp`.
	};
	static Coefficients coefficients(const Settings& s) { return {.offset = s.offset}; }
	[[gnu::always_inline]] static Q<31> step(const Coefficients& /*c*/, const EmptyBlock& /*b*/, State& s) {
		s.n = add_wrap(s.n, Q<31>::from_raw(1));
		return s.n;
	}
	static void stamp(State& s) { s.n = Q<31>::from_raw(event_counter++); }
	static void stamp_c(const Coefficients& c, State& s) { s.n = add_wrap(c.offset, Q<31>::from_raw(event_counter++)); }
	static void set_keep(State& s, Q<31> base) { s.keep = add_wrap(base, Q<31>::from_raw(event_counter++)); }
};

/// The same events on a kernel written over its value type, stepped op-major; the events are scalar.
struct StampPacked {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {
		Q<31> offset; ///< Added to a stamp by `stamp_c`.
	};
	struct Coefficients {
		Q<31> offset; ///< Added to a stamp by `stamp_c`.
	};
	template <class V>
	struct StateT {
		V n{};    ///< The last stamp.
		V keep{}; ///< Written by `set_keep`, never by `stamp`.
	};
	using State = StateT<Q<31>>;
	static constexpr bool kLanePackable = true;
	static Coefficients coefficients(const Settings& s) { return {.offset = s.offset}; }
	template <class V>
	[[gnu::always_inline]] static V step(const Coefficients& /*c*/, const EmptyBlock& /*b*/, StateT<V>& s) {
		s.n = add_wrap(s.n, Q<31>::from_raw(1));
		return s.n;
	}
	static void stamp(State& s) { s.n = Q<31>::from_raw(event_counter++); }
	static void stamp_c(const Coefficients& c, State& s) { s.n = add_wrap(c.offset, Q<31>::from_raw(event_counter++)); }
	static void set_keep(State& s, Q<31> base) { s.keep = add_wrap(base, Q<31>::from_raw(event_counter++)); }
};

/// StampPacked as a processor, for Stereo: the input passes through.
struct StampPackedPass : StampPacked {
	template <class V>
	[[gnu::always_inline]] static V step(const Coefficients& /*c*/, const EmptyBlock& /*b*/, StateT<V>& /*s*/,
	                                     std::type_identity_t<V> x) {
		return x;
	}
};

static_assert(processor_kernel<StampPackedPass> && lane_packable<StampPackedPass>);
static_assert(generator_kernel<StampLane> && !lane_packable<StampLane>);
static_assert(generator_kernel<StampPacked> && lane_packable<StampPacked>);

/// The lanes of an N-lane K whose state does not hold the value it should after the events: `stamp` must leave lane i
/// holding i, `set_keep` must leave `keep` at 100 + i, and `stamp_c` must see the configured offset.
template <typename K, std::size_t N>
std::size_t event_mismatches() {
	std::size_t wrong = 0;
	Linked<K, N> lanes{{.offset = Q<31>::from_raw(1000)}};

	event_counter = 0;
	lanes.template on<&K::set_keep>(Q<31>::from_raw(100));
	for (std::size_t i = 0; i < N; ++i) {
		wrong += (lanes.state(i).keep.raw() != static_cast<int32_t>(100 + i)) ? 1 : 0;
	}
	event_counter = 0;
	lanes.template on<&K::stamp>();
	for (std::size_t i = 0; i < N; ++i) {
		wrong += (lanes.state(i).n.raw() != static_cast<int32_t>(i)) ? 1 : 0;
		wrong += (lanes.state(i).keep.raw() != static_cast<int32_t>(100 + i)) ? 1 : 0;
	}
	event_counter = 0;
	lanes.template on<&K::stamp_c>();
	for (std::size_t i = 0; i < N; ++i) {
		wrong += (lanes.state(i).n.raw() != static_cast<int32_t>(1000 + i)) ? 1 : 0;
		wrong += (lanes.state(i).keep.raw() != static_cast<int32_t>(100 + i)) ? 1 : 0;
	}
	return wrong;
}

/// The mismatches of K over every width in AllWidths.
template <typename K>
std::size_t event_mismatches_at_every_width() {
	std::size_t wrong = 0;
	AllWidths::each([&]<std::size_t N>() { wrong += event_mismatches<K, N>(); });
	return wrong;
}

// clang-format off
describe linked_spec_body("Linked<K, N>", ${
	it("equals N Monos of a gain, bit for bit", _ {
		const Mismatches m = at_every_width<Gain>({.gain = Q<31>::from_raw(0x30000000)}, {.gain = Q<31>::from_raw(0x7fffffff)});
		expect(m.samples).to_equal(std::size_t{0});
		expect(m.states).to_equal(std::size_t{0});
		expect(m.compared).to_equal(kComparedAllWidths);
	});

	it("equals N Monos of a one-pole in each mode, state included", _ {
		for (const OnePole::Mode mode : {OnePole::Mode::LOW_PASS, OnePole::Mode::HIGH_PASS, OnePole::Mode::ALL_PASS}) {
			const Mismatches m = at_every_width<OnePole>({.moveability = Q<31>::from_raw(0x12345678), .mode = mode},
			                                             {.moveability = Q<31>::from_raw(0x7fffffff), .mode = mode});
			expect(m.samples).to_equal(std::size_t{0});
			expect(m.states).to_equal(std::size_t{0});
			expect(m.compared).to_equal(kComparedAllWidths);
		}
	});

	it("equals N Monos of a shift tracker in each mode, state included", _ {
		for (const Tracker::Mode mode : {Tracker::Mode::TRACK, Tracker::Mode::REMOVE}) {
			const Mismatches m = at_every_width<Tracker>({.mode = mode}, {.mode = mode});
			expect(m.samples).to_equal(std::size_t{0});
			expect(m.states).to_equal(std::size_t{0});
			expect(m.compared).to_equal(kComparedAllWidths);
		}
	});

	it("equals N Monos of the anti-aliased tanh, state included", _ {
		const Mismatches m = at_every_width<AntialiasedTanh>({.drive = 3}, {.drive = 20});
		expect(m.samples).to_equal(std::size_t{0});
		expect(m.states).to_equal(std::size_t{0});
		expect(m.compared).to_equal(kComparedAllWidths);
	});

	it("steps each lane with the Block its own State prepared", _ {
		const Mismatches m = at_every_width<StateBiased>({}, {});
		expect(m.samples).to_equal(std::size_t{0});
		expect(m.states).to_equal(std::size_t{0});
		expect(m.compared).to_equal(kComparedAllWidths);
	});

	it("switches mode between blocks, every lane's state carried", _ {
		const Mismatches lp_to_hp = at_every_width<OnePole>({.moveability = Q<31>::from_raw(0x23456789), .mode = OnePole::Mode::LOW_PASS},
		                                                    {.moveability = Q<31>::from_raw(0x23456789), .mode = OnePole::Mode::HIGH_PASS});
		const Mismatches hp_to_ap = at_every_width<OnePole>({.moveability = Q<31>::from_raw(0x0abcdef0), .mode = OnePole::Mode::HIGH_PASS},
		                                                    {.moveability = Q<31>::from_raw(0x0abcdef0), .mode = OnePole::Mode::ALL_PASS});
		const Mismatches track_to_remove = at_every_width<Tracker>({.mode = Tracker::Mode::TRACK},
		                                                           {.mode = Tracker::Mode::REMOVE});
		for (const Mismatches& m : {lp_to_hp, hp_to_ap, track_to_remove}) {
			expect(m.samples).to_equal(std::size_t{0});
			expect(m.states).to_equal(std::size_t{0});
			expect(m.compared).to_equal(kComparedAllWidths);
		}

		Linked<OnePole, 2> lanes{{.moveability = Q<31>::from_raw(0x23456789), .mode = OnePole::Mode::LOW_PASS}};
		lanes.configure({.moveability = Q<31>::from_raw(0x23456789), .mode = OnePole::Mode::ALL_PASS});
		expect(lanes.coefficients().mode).to_equal(OnePole::Mode::ALL_PASS);
	});

	it("prepares each lane once per block, in lane order", _ {
		AllWidths::each([&]<std::size_t N>() {
			Linked<CountingPrepare, N> lanes;
			for (int block = 1; block <= 3; ++block) {
				const int before = prepare_sequence;
				std::vector<Frame<Q<31>, N>> frames(static_cast<std::size_t>(block) * 4);
				lanes.render_block(frames, frames);
				expect(prepare_sequence - before).to_equal(static_cast<int>(N));
				for (std::size_t lane = 0; lane < N; ++lane) {
					expect(lanes.state(lane).prepares).to_equal(block);
					expect(lanes.state(lane).last).to_equal(before + static_cast<int>(lane) + 1);
				}
			}
			std::ignore = lanes.render(Frame<Q<31>, N>{});
			for (std::size_t lane = 0; lane < N; ++lane) {
				expect(lanes.state(lane).prepares).to_equal(4);
			}
		});
	});

	it("renders one lane alone as that lane's Mono renders it, in place or not, every other lane's state untouched", _ {
		const Mismatches lane_by_lane =
		    every_lane_alone<LaneByLane<OnePole>>({.moveability = Q<31>::from_raw(0x12345678), .mode = OnePole::Mode::LOW_PASS});
		const Mismatches op_major =
		    every_lane_alone<OnePole>({.moveability = Q<31>::from_raw(0x23456789), .mode = OnePole::Mode::ALL_PASS});
		const Mismatches prepared = every_lane_alone<StateBiased>({});
		const Mismatches tanh = every_lane_alone<AntialiasedTanh>({.drive = 3});
		for (const Mismatches& m : {lane_by_lane, op_major, prepared, tanh}) {
			expect(m.samples).to_equal(std::size_t{0});
			expect(m.states).to_equal(std::size_t{0});
			expect(m.compared).to_equal(kLaneAloneComparedAllWidths);
		}
	});

	it("draws noise for the one lane it renders alone, once per sample", _ {
		AllWidths::each([&]<std::size_t N>() {
			each_lane<N>([&]<std::size_t Lane>() {
				SeededNoise expected{shared_noise.state()};
				Linked<NoisyAdd, N> lanes;
				for (std::size_t n = 1; n <= kMaxLength; ++n) {
					std::vector<Q<31>> block(n);
					lanes.template render_lane<Lane>(block, block);
					for (const Q<31> sample : block) {
						expect(sample.raw()).to_equal(expected.render());
					}
				}
				expect(shared_noise.state()).to_equal(expected.state());
			});
		});
	});

	it("draws noise for lane 0, then 1, and on, in every frame", _ {
		AllWidths::each([&]<std::size_t N>() {
			SeededNoise expected{shared_noise.state()};
			Linked<NoisyAdd, N> lanes;
			for (std::size_t n = 1; n <= kMaxLength; ++n) {
				std::vector<Frame<Q<31>, N>> frames(n);
				lanes.render_block(frames, frames);
				for (const Frame<Q<31>, N>& frame : frames) {
					for (std::size_t lane = 0; lane < N; ++lane) {
						expect(frame[lane].raw()).to_equal(expected.render());
					}
				}
			}
			const Frame<Q<31>, N> one = lanes.render(Frame<Q<31>, N>{});
			for (std::size_t lane = 0; lane < N; ++lane) {
				expect(one[lane].raw()).to_equal(expected.render());
			}
		});
	});

	it("renders in place exactly as out of place", _ {
		AllWidths::each([&]<std::size_t N>() {
			expect(in_place_mismatches<Gain, N>({.gain = Q<31>::from_raw(0x40000000)})).to_equal(std::size_t{0});
			expect(in_place_mismatches<OnePole, N>({.moveability = Q<31>::from_raw(0x12345678), .mode = OnePole::Mode::ALL_PASS}))
			    .to_equal(std::size_t{0});
			expect(in_place_mismatches<Tracker, N>({.mode = Tracker::Mode::REMOVE})).to_equal(std::size_t{0});
			expect(in_place_mismatches<AntialiasedTanh, N>({.drive = 5})).to_equal(std::size_t{0});
		});
	});

	it("renders every frame of a block and nothing past it", _ {
		AllWidths::each([&]<std::size_t N>() {
			for (std::size_t n = 1; n <= kMaxLength; ++n) {
				const std::vector<Frame<Q<31>, N>> in = noise_frames<N>(n + 1, 0x777u);
				Frame<Q<31>, N> sentinel{};
				for (std::size_t lane = 0; lane < N; ++lane) {
					sentinel[lane] = Q<31>::from_raw(77 + static_cast<int32_t>(lane));
				}
				std::vector<Frame<Q<31>, N>> out(n + 1, sentinel);
				Linked<Gain, N> lanes{{.gain = Q<31>::from_raw(0x30000000)}};
				lanes.render_block(std::span{in}.first(n), std::span{out}.first(n));
				const Gain::Coefficients c = Gain::coefficients({.gain = Q<31>::from_raw(0x30000000)});
				Gain::State s{};
				for (std::size_t i = 0; i < n; ++i) {
					for (std::size_t lane = 0; lane < N; ++lane) {
						expect(out[i][lane].raw()).to_equal(Gain::step(c, {}, s, in[i][lane]).raw());
					}
				}
				for (std::size_t lane = 0; lane < N; ++lane) {
					expect(out[n][lane].raw()).to_equal(sentinel[lane].raw());
				}
			}
		});
	});

	it("generates N streams, each its own Mono", _ {
		AllWidths::each([&]<std::size_t N>() {
			Linked<Counter, N> lanes{{.by = Q<31>::from_raw(0x01010101)}};
			Mono<Counter> mono{{.by = Q<31>::from_raw(0x01010101)}};
			for (std::size_t n = 1; n <= kMaxLength; ++n) {
				std::vector<Frame<Q<31>, N>> out(n);
				lanes.render_block(out);
				std::vector<Q<31>> expected(n);
				mono.render_block(expected);
				for (std::size_t i = 0; i < n; ++i) {
					for (std::size_t lane = 0; lane < N; ++lane) {
						expect(out[i][lane].raw()).to_equal(expected[i].raw());
					}
				}
			}
			const Frame<Q<31>, N> one = lanes.render();
			const Q<31> expected_one = mono.render();
			for (std::size_t lane = 0; lane < N; ++lane) {
				expect(one[lane].raw()).to_equal(expected_one.raw());
				expect(lanes.state(lane).n.raw()).to_equal(mono.state().n.raw());
			}
			lanes.reset();
			for (std::size_t lane = 0; lane < N; ++lane) {
				expect(lanes.state(lane).n.raw()).to_equal(0);
			}
		});
	});

	it("mixes two frame blocks lane by lane, either of them in place", _ {
		AllWidths::each([&]<std::size_t N>() {
			for (std::size_t n = 1; n <= kMaxLength; ++n) {
				const std::vector<Frame<Q<31>, N>> a = noise_frames<N>(n, 0xa000u);
				const std::vector<Frame<Q<31>, N>> b = noise_frames<N>(n, 0xb000u);
				Linked<RunningDifference, N> lanes;
				Linked<RunningDifference, N> over_a;
				Linked<RunningDifference, N> over_b;
				std::array<Mono<RunningDifference>, N> monos;
				std::vector<Frame<Q<31>, N>> out(n);
				std::vector<Frame<Q<31>, N>> in_a = a;
				std::vector<Frame<Q<31>, N>> in_b = b;
				lanes.render_block(a, b, out);
				over_a.render_block(in_a, b, in_a);
				over_b.render_block(a, in_b, in_b);
				for (std::size_t lane = 0; lane < N; ++lane) {
					const std::vector<Q<31>> mono_a = lane_of(a, lane);
					const std::vector<Q<31>> mono_b = lane_of(b, lane);
					std::vector<Q<31>> mono_out(n);
					monos[lane].render_block(mono_a, mono_b, mono_out);
					for (std::size_t i = 0; i < n; ++i) {
						expect(out[i][lane].raw()).to_equal(mono_out[i].raw());
						expect(in_a[i][lane].raw()).to_equal(mono_out[i].raw());
						expect(in_b[i][lane].raw()).to_equal(mono_out[i].raw());
					}
					expect(lanes.state(lane).acc.raw()).to_equal(monos[lane].state().acc.raw());
				}
				const Frame<Q<31>, N> one = lanes.render(a[0], b[0]);
				for (std::size_t lane = 0; lane < N; ++lane) {
					expect(one[lane].raw()).to_equal(monos[lane].render(a[0][lane], b[0][lane]).raw());
				}
			}
		});
	});

	it("resets every lane", _ {
		Linked<OnePole, 3> lanes{{.moveability = Q<31>::from_raw(0x40000000), .mode = OnePole::Mode::LOW_PASS}};
		std::vector<Frame<Q<31>, 3>> frames = noise_frames<3, Q<31>>(5, 0x42u);
		lanes.render_block(frames, frames);
		for (std::size_t lane = 0; lane < 3; ++lane) {
			expect(lanes.state(lane).z.raw()).not_().to_equal(0);
		}
		lanes.reset();
		for (std::size_t lane = 0; lane < 3; ++lane) {
			expect(lanes.state(lane).z.raw()).to_equal(0);
		}
	});
	it("resets every lane through K's reset quirk when K declares one", _ {
		Linked<QuirkResetPole, 3> lanes{{.moveability = Q<31>::from_raw(0x40000000), .mode = OnePole::Mode::LOW_PASS}};
		std::vector<Frame<Q<31>, 3>> frames = noise_frames<3, Q<31>>(5, 0x43u);
		lanes.render_block(frames, frames);
		for (std::size_t lane = 0; lane < 3; ++lane) {
			expect(lanes.state(lane).z.raw()).not_().to_equal(1);
		}
		lanes.reset();
		for (std::size_t lane = 0; lane < 3; ++lane) {
			expect(lanes.state(lane).z.raw()).to_equal(1);
		}
	});
	it("equals N Monos of a one-pole and a shift tracker stepped lane by lane, state included", _ {
		const Mismatches pole = at_every_width<LaneByLane<OnePole>>(
		    {.moveability = Q<31>::from_raw(0x12345678), .mode = OnePole::Mode::LOW_PASS},
		    {.moveability = Q<31>::from_raw(0x7fffffff), .mode = OnePole::Mode::ALL_PASS});
		const Mismatches tracker =
		    at_every_width<LaneByLane<Tracker>>({.mode = Tracker::Mode::TRACK}, {.mode = Tracker::Mode::REMOVE});
		for (const Mismatches& m : {pole, tracker}) {
			expect(m.samples).to_equal(std::size_t{0});
			expect(m.states).to_equal(std::size_t{0});
			expect(m.compared).to_equal(kComparedAllWidths);
		}
	});

	it("steps a one-pole op-major exactly as lane by lane, in every mode and across mode switches, at the extremes", _ {
		using Mode = OnePole::Mode;
		for (const Mode first : {Mode::LOW_PASS, Mode::HIGH_PASS, Mode::ALL_PASS}) {
			for (const Mode second : {Mode::LOW_PASS, Mode::HIGH_PASS, Mode::ALL_PASS}) {
				const Mismatches m = op_major_at_every_width<OnePole>({.moveability = Q<31>::from_raw(0x7fffffff), .mode = first},
				                                                      {.moveability = Q<31>::from_raw(0x12345678), .mode = second});
				expect(m.samples).to_equal(std::size_t{0});
				expect(m.states).to_equal(std::size_t{0});
				expect(m.compared).to_equal(kComparedAllWidths);
			}
		}
	});

	it("steps a shift tracker op-major exactly as lane by lane, in both modes and across switches, at the extremes", _ {
		using Mode = Tracker::Mode;
		for (const Mode first : {Mode::TRACK, Mode::REMOVE}) {
			for (const Mode second : {Mode::TRACK, Mode::REMOVE}) {
				const Mismatches m = op_major_at_every_width<Tracker>({.mode = first}, {.mode = second});
				expect(m.samples).to_equal(std::size_t{0});
				expect(m.states).to_equal(std::size_t{0});
				expect(m.compared).to_equal(kComparedAllWidths);
			}
		}
		const Mismatches fast = op_major_at_every_width<FastTracker>({.mode = FastTracker::Mode::TRACK},
		                                                             {.mode = FastTracker::Mode::REMOVE});
		expect(fast.samples).to_equal(std::size_t{0});
		expect(fast.states).to_equal(std::size_t{0});
	});

	it("meets the wraps it is checked on, and steps them op-major exactly as lane by lane", _ {
		const auto [pole_mismatched, pole_wraps] = long_wrap_run<OnePole>(
		    {.moveability = Q<31>::from_raw(0x7fffffff), .mode = OnePole::Mode::ALL_PASS}, [](const OnePole::State& s) { return s.z; });
		expect(pole_mismatched).to_equal(std::size_t{0});
		expect(pole_wraps).to_be_greater_than(std::size_t{100});

		const auto [tracker_mismatched, tracker_wraps] = long_wrap_run<FastTracker>(
		    {.mode = FastTracker::Mode::REMOVE}, [](const FastTracker::State& s) { return s.y; });
		expect(tracker_mismatched).to_equal(std::size_t{0});
		expect(tracker_wraps).to_be_greater_than(std::size_t{100});
	});

	it("generates and mixes op-major exactly as lane by lane", _ {
		AllWidths::each([&]<std::size_t N>() {
			for (std::size_t n = 1; n <= kMaxLength; ++n) {
				Linked<PackedCounter, N> counter{{.by = Q<31>::from_raw(0x7f010203)}};
				Linked<LaneByLane<PackedCounter>, N> counter_by_lane{{.by = Q<31>::from_raw(0x7f010203)}};
				Linked<PackedDifference, N> difference;
				Linked<LaneByLane<PackedDifference>, N> difference_by_lane;
				for (uint32_t block = 0; block < 2; ++block) {
					std::vector<Frame<Q<31>, N>> generated(n);
					std::vector<Frame<Q<31>, N>> generated_by_lane(n);
					counter.render_block(generated);
					counter_by_lane.render_block(generated_by_lane);
					const std::vector<Frame<Q<31>, N>> a = extreme_frames<N>(n, 0xa0u + block);
					const std::vector<Frame<Q<31>, N>> b = noise_frames<N>(n, 0xb0u + block);
					std::vector<Frame<Q<31>, N>> mixed(n);
					std::vector<Frame<Q<31>, N>> mixed_by_lane(n);
					difference.render_block(a, b, mixed);
					difference_by_lane.render_block(a, b, mixed_by_lane);
					for (std::size_t i = 0; i < n; ++i) {
						for (std::size_t lane = 0; lane < N; ++lane) {
							expect(generated[i][lane].raw()).to_equal(generated_by_lane[i][lane].raw());
							expect(mixed[i][lane].raw()).to_equal(mixed_by_lane[i][lane].raw());
						}
					}
				}
				for (std::size_t lane = 0; lane < N; ++lane) {
					expect(counter.state(lane).n.raw()).to_equal(counter_by_lane.state(lane).n.raw());
					expect(difference.state(lane).acc.raw()).to_equal(difference_by_lane.state(lane).acc.raw());
				}
			}
			const Frame<Q<31>, N> one = Linked<PackedCounter, N>{{.by = Q<31>::from_raw(5)}}.render();
			for (std::size_t lane = 0; lane < N; ++lane) {
				expect(one[lane].raw()).to_equal(5);
			}
		});
	});

	it("reads each lane's state out of the packed state", _ {
		Linked<OnePole, 4> lanes{{.moveability = Q<31>::from_raw(0x40000000), .mode = OnePole::Mode::HIGH_PASS}};
		Linked<Tracker, 8> trackers{{.mode = Tracker::Mode::TRACK}};
		std::array<Mono<OnePole>, 4> poles;
		std::array<Mono<Tracker>, 8> monos;
		for (Mono<OnePole>& mono : poles) {
			mono.configure({.moveability = Q<31>::from_raw(0x40000000), .mode = OnePole::Mode::HIGH_PASS});
		}
		const std::vector<Frame<Q<31>, 4>> in4 = noise_frames<4, Q<31>>(7, 0x51u);
		const std::vector<Frame<Q<31>, 8>> in8 = noise_frames<8, Q<31>>(7, 0x52u);
		std::vector<Frame<Q<31>, 4>> out4(7);
		std::vector<Frame<Q<31>, 8>> out8(7);
		lanes.render_block(in4, out4);
		trackers.render_block(in8, out8);
		for (std::size_t lane = 0; lane < 4; ++lane) {
			const std::vector<Q<31>> mono_in = lane_of(in4, lane);
			std::vector<Q<31>> mono_out(7);
			poles[lane].render_block(mono_in, mono_out);
			expect(lanes.state(lane).z.raw()).to_equal(poles[lane].state().z.raw());
			for (std::size_t other = 0; other < lane; ++other) {
				expect(lanes.state(lane).z.raw()).not_().to_equal(lanes.state(other).z.raw());
			}
		}
		for (std::size_t lane = 0; lane < 8; ++lane) {
			const std::vector<Q<31>> mono_in = lane_of(in8, lane);
			std::vector<Q<31>> mono_out(7);
			monos[lane].render_block(mono_in, mono_out);
			expect(trackers.state(lane).y.raw()).to_equal(monos[lane].state().y.raw());
			for (std::size_t other = 0; other < lane; ++other) {
				expect(trackers.state(lane).y.raw()).not_().to_equal(trackers.state(other).y.raw());
			}
		}
	});

	it("steps a stereo one-pole op-major exactly as lane by lane, each channel named", _ {
		Stereo<OnePole> op_major{{.moveability = Q<31>::from_raw(0x23456789), .mode = OnePole::Mode::ALL_PASS}};
		Stereo<LaneByLane<OnePole>> lane_by_lane{{.moveability = Q<31>::from_raw(0x23456789), .mode = OnePole::Mode::ALL_PASS}};
		std::vector<StereoSample> frames(9);
		SeededNoise noise{0x5151u};
		for (StereoSample& frame : frames) {
			frame.l = Q<31>::from_raw(noise.render());
			frame.r = Q<31>::from_raw(noise.render());
		}
		std::vector<StereoSample> packed = frames;
		op_major.render_block(packed, packed);
		lane_by_lane.render_block(frames, frames);
		for (std::size_t i = 0; i < frames.size(); ++i) {
			expect(packed[i].l.raw()).to_equal(frames[i].l.raw());
			expect(packed[i].r.raw()).to_equal(frames[i].r.raw());
		}
		expect(op_major.left().z.raw()).to_equal(lane_by_lane.left().z.raw());
		expect(op_major.right().z.raw()).to_equal(lane_by_lane.right().z.raw());
		expect(op_major.left().z.raw()).not_().to_equal(op_major.right().z.raw());
	});

	it("renders a kernel declaring kLoopState or kStateInPlace as the same kernel stepping its whole State", _ {
		for (std::size_t n = 1; n <= 9; ++n) {
			for (const bool in_place : {false, true}) {
				const SplitLanesRun want = run_split_lanes<loop_state_test::SplitWhole>(n, in_place);
				for (const SplitLanesRun& got : {run_split_lanes<loop_state_test::SplitLoop>(n, in_place),
				                                 run_split_lanes<loop_state_test::SplitLoopInPlace>(n, in_place),
				                                 run_split_lanes<loop_state_test::SplitWholeInPlace>(n, in_place)}) {
					expect(got.out).to_equal(want.out);
					expect(loop_state_test::state_words(got.lane0)).to_equal(loop_state_test::state_words(want.lane0));
					expect(loop_state_test::state_words(got.lane1)).to_equal(loop_state_test::state_words(want.lane1));
					expect(got.lane1.prepares).to_equal(3U);
					expect(got.lane1.level.raw()).to_equal(2007);
				}
			}
		}
	});

	it("splits a block at the least run of its lanes, and one lane rendered alone at its own", _ {
		using run_test::Periodic;
		using Pair = Linked<Periodic, 2, Frame<f32, 2>>;
		Pair pair{{.period = 7.f}};
		Mono<Periodic> alone{{.period = 7.f}};
		pair.on<&Periodic::start>();
		alone.on<&Periodic::start>();
		std::vector<Frame<f32, 2>> frames(40);
		std::vector<f32> mono(40);
		pair.render_block(Buffer<Frame<f32, 2>>{frames});
		alone.render_block(Buffer<f32>{mono});
		for (std::size_t i = 0; i < frames.size(); ++i) {
			expect(frames[i].lane[0]).to_equal(mono[i]);
			expect(frames[i].lane[1]).to_equal(mono[i]);
		}
		expect(pair.state(0).prepared).to_equal(alone.state().prepared);
	});

	it("renders one lane of a processor with runs alone, the other lane's State untouched", _ {
		using run_test::AddPeriodic;
		Linked<AddPeriodic, 2, Frame<f32, 2>> pair{{.period = 5.f}};
		Mono<AddPeriodic> alone{{.period = 5.f}};
		pair.on<&AddPeriodic::start>();
		alone.on<&AddPeriodic::start>();
		std::vector<f32> in(23, 0.5f);
		std::vector<f32> lane(23);
		std::vector<f32> mono(23);
		pair.render_lane<1>(Signal<f32>{in}, Buffer<f32>{lane});
		alone.render_block(Signal<f32>{in}, Buffer<f32>{mono});
		expect(lane).to_equal(mono);
		expect(pair.state(0).steps).to_equal(0.f);
	});

	it("renders one lane of a kernel declaring kLoopState or kStateInPlace, leaving the other lane's State alone", _ {
		const loop_state_test::SplitCore::State fresh{};
		for (std::size_t n = 1; n <= 9; ++n) {
			for (const bool in_place : {false, true}) {
				const SplitLanesRun want = run_split_lane1<loop_state_test::SplitWhole>(n, in_place);
				for (const SplitLanesRun& got : {run_split_lane1<loop_state_test::SplitLoop>(n, in_place),
				                                 run_split_lane1<loop_state_test::SplitLoopInPlace>(n, in_place),
				                                 run_split_lane1<loop_state_test::SplitWholeInPlace>(n, in_place)}) {
					expect(got.out).to_equal(want.out);
					expect(loop_state_test::state_words(got.lane1)).to_equal(loop_state_test::state_words(want.lane1));
					expect(loop_state_test::state_words(got.lane0)).to_equal(loop_state_test::state_words(fresh));
				}
			}
		}
	});

	it("steps a lane-packable kernel declaring kStateInPlace lane by lane, to its op-major output", _ {
		for (std::size_t n = 1; n <= 9; ++n) {
			Linked<PackedCounter, 2> packed{{.by = Q<31>::from_raw(0x01234567)}};
			Linked<PackedCounterInPlace, 2> in_place{{.by = Q<31>::from_raw(0x01234567)}};
			for (int block = 0; block < 3; ++block) {
				std::vector<Frame<Q<31>, 2>> want(n);
				std::vector<Frame<Q<31>, 2>> got(n);
				packed.render_block(want);
				in_place.render_block(got);
				for (std::size_t i = 0; i < n; ++i) {
					expect(got[i].lane[0].raw()).to_equal(want[i].lane[0].raw());
					expect(got[i].lane[1].raw()).to_equal(want[i].lane[1].raw());
				}
			}
			expect(in_place.state(0).n.raw()).to_equal(packed.state(0).n.raw());
			expect(in_place.state(1).n.raw()).to_equal(packed.state(1).n.raw());
		}
	});
});
// clang-format on

// clang-format off
describe lanes_events("Linked::on", ${
	it("runs an event on every lane in lane order, lane by lane", _ {
		expect(event_mismatches_at_every_width<StampLane>()).to_equal(std::size_t{0});
	});

	it("runs an event on every lane in lane order, op-major", _ {
		expect(event_mismatches_at_every_width<StampPacked>()).to_equal(std::size_t{0});
	});

	it("keeps rendering from the changed states", _ {
		Linked<StampPacked, 4> lanes{{.offset = Q<31>::from_raw(0)}};
		event_counter = 10;
		lanes.on<&StampPacked::stamp>();
		const Frame<Q<31>, 4> frame = lanes.render();
		for (std::size_t i = 0; i < 4; ++i) {
			expect(frame[i].raw()).to_equal(static_cast<int32_t>(11 + i));
		}
	});

	it("gives a stereo component the same events, left first", _ {
		Stereo<StampPackedPass> stereo{{.offset = Q<31>::from_raw(0)}};
		event_counter = 7;
		stereo.on<&StampPackedPass::stamp>();
		expect(stereo.left().n.raw()).to_equal(7);
		expect(stereo.right().n.raw()).to_equal(8);
	});
});
// clang-format on

DELUGE_SPEC(linked_spec, linked_spec_body, lanes_events)
