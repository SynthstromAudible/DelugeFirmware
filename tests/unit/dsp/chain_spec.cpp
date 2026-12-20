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

#include "dsp/core/buffer_view.h"
#include "dsp/core/chain.h"
#include "dsp/core/concepts.h"
#include "dsp/core/fixed_point_names.h"
#include "dsp/core/fixed_point_neon.h"
#include "dsp/core/frame.h"
#include "dsp/core/kernel.h"
#include "dsp/core/linked.h"
#include "dsp/core/mode.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/stereo.h"
#include "dsp/core/stereo_sample.h"
#include "dsp/core/types.h"
#include "dsp/fixed/dynamics/duck_envelope.h"
#include "dsp/fixed/filter/one_pole.h"
#include "dsp/fixed/filter/shift_tracker.h"
#include "dsp/fixed/noise/noise.h"
#include "dsp/fixed/shaping/tanh_kernel.h"

#include "loop_state_kernels.h"

#include <algorithm>
#include <argon.hpp>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "dsp/core/poly.h"
#include "dsp/float/filter/smoother.h"
#include "run_kernels.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

namespace {

/// The test blocks are raw words; @p v viewed as the typed samples a component takes.
std::span<Q<31>> typed(std::vector<int32_t>& v) {
	return typed_view(std::span{v});
}
/// @copydoc typed(std::vector<int32_t>&)
std::span<const Q<31>> typed(const std::vector<int32_t>& v) {
	return typed_view(std::span{v});
}

using Tanh3 = fixed::Tanh<3>;
using fixed::DuckEnvelope;
using fixed::OnePole;
using fixed::SeededNoise;
using Tracker = fixed::ShiftTracker<11>;
/// The shift tracker as a high-pass, its mode fixed at compile time.
using Remove = WithMode<Tracker, Tracker::Mode::REMOVE>;

/// A processor adding a fixed offset to each sample, counting its steps.
struct AddK {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {
		Q<31> offset; ///< Q31.
	};
	struct Coefficients {
		Q<31> offset; ///< Q31.
	};
	struct State {
		int32_t steps; ///< How many samples this part has stepped.
	};
	static Coefficients coefficients(const Settings& s) { return {.offset = s.offset}; }
	[[gnu::always_inline]] static Q<31> step(const Coefficients& c, const EmptyBlock& /*b*/, State& s, Q<31> x) {
		++s.steps;
		return add_wrap(x, c.offset);
	}
};

/// Every prepare the logging kernels have run, in order, by their log ids.
std::vector<int> prepare_log;

/// A processor scaling each sample by a gain its prepare takes from the State: the base plus a sixteenth of the running
/// sum of its outputs' eighths. A part stepped with the wrong Block, or prepared on the wrong State, gives another
/// gain.
struct ScaleK {
	using value_type = Q<31>;
	using step_type = Q<31>;
	static constexpr int kLogId = 4; ///< What its prepare logs.
	struct Settings {
		Q<31> base; ///< The gain on a silent history, Q1.31 scaled ×2.
	};
	struct Coefficients {
		Q<31> base; ///< As set.
	};
	struct State {
		Q<31> acc;        ///< The running sum of each output's eighth.
		int32_t prepares; ///< How many blocks this part has prepared.
	};
	struct Block {
		Q<31> gain; ///< This block's gain, Q1.31 scaled ×2.
	};
	static Coefficients coefficients(const Settings& s) { return {.base = s.base}; }
	static Block prepare(const Coefficients& c, State& s, std::size_t /*n*/) {
		prepare_log.push_back(kLogId);
		++s.prepares;
		return {.gain = add_wrap(c.base, scale_shr_floor<4>(s.acc))};
	}
	[[gnu::always_inline]] static Q<31> step(const Coefficients& /*c*/, const Block& b, State& s, Q<31> x) {
		const Q<31> y = mul_as_wrap<Q<31>>(x, b.gain);
		s.acc = add_wrap(s.acc, scale_shr_floor<3>(y));
		return y;
	}
};

/// A pass-through whose prepare logs @p Id.
template <int Id>
struct PrepLog {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {};
	struct Coefficients {};
	struct State {};
	static Coefficients coefficients(const Settings& /*s*/) { return {}; }
	static EmptyBlock prepare(const Coefficients& /*c*/, State& /*s*/, std::size_t /*n*/) {
		prepare_log.push_back(Id);
		return {};
	}
	[[gnu::always_inline]] static Q<31> step(const Coefficients& /*c*/, const EmptyBlock& /*b*/, State& /*s*/,
	                                         Q<31> x) {
		return x;
	}
};

/// A generator counting up by its step, wrapping.
struct RampGen {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {
		Q<31> by; ///< The increment per sample.
	};
	struct Coefficients {
		Q<31> by; ///< The increment per sample.
	};
	struct State {
		Q<31> v; ///< The last value.
	};
	static Coefficients coefficients(const Settings& s) { return {.by = s.by}; }
	[[gnu::always_inline]] static Q<31> step(const Coefficients& c, const EmptyBlock& /*b*/, State& s) {
		s.v = add_wrap(s.v, c.by);
		return s.v;
	}
};

/// A mixer with memory: a leaky sum of a minus half of b.
struct SumMix {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {};
	struct Coefficients {};
	struct State {
		Q<31> acc; ///< The leaky sum.
	};
	static Coefficients coefficients(const Settings& /*s*/) { return {}; }
	[[gnu::always_inline]] static Q<31> step(const Coefficients& /*c*/, const EmptyBlock& /*b*/, State& s, Q<31> a,
	                                         Q<31> b) {
		s.acc = add_wrap(scale_shr_floor<1>(s.acc), sub_wrap(a, scale_shr_floor<1>(b)));
		return s.acc;
	}
};

/// A processor whose reset quirk starts its memory at 7, not 0.
struct QuirkK {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {};
	struct Coefficients {};
	struct State {
		Q<31> z; ///< The running sum of each input's quarter.
	};
	static Coefficients coefficients(const Settings& /*s*/) { return {}; }
	static void reset(State& s) { s.z = Q<31>::from_raw(7); }
	[[gnu::always_inline]] static Q<31> step(const Coefficients& /*c*/, const EmptyBlock& /*b*/, State& s, Q<31> x) {
		s.z = add_wrap(s.z, scale_shr_floor<2>(x));
		return s.z;
	}
};

/// A staged kernel: a block-wise copy.
struct StagedK {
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

/// A vector processor: a pass-through over QVec<31>.
struct VecK {
	using value_type = Q<31>;
	using step_type = QVec<31>;
	struct Settings {};
	struct Coefficients {};
	struct State {};
	static Coefficients coefficients(const Settings& /*s*/) { return {}; }
	[[gnu::always_inline]] static QVec<31> step(const Coefficients& /*c*/, const EmptyBlock& /*b*/, State& /*s*/,
	                                            QVec<31> x) {
		return x;
	}
};

/// A vector processor whose partial last vector advances its count by the active lanes.
struct VecCountedK : VecK {
	static constexpr bool kPartialStepAdvancesByCount = true;
	using VecK::step;
	[[gnu::always_inline]] static QVec<31> step(const Coefficients& /*c*/, const EmptyBlock& /*b*/, State& /*s*/,
	                                            QVec<31> x, ActiveLanes /*n*/) {
		return x;
	}
};

/// The two modes the picking kernels share, so a part handed another part's mode still compiles.
enum class Pick : uint8_t { FIRST, SECOND };

/// A moded processor adding @p First at Pick::FIRST and @p Second at Pick::SECOND, counting its steps.
/// @tparam List Its modes, in the order it lists them: the first is its default.
template <int32_t First, int32_t Second, typename List>
struct Picker {
	using value_type = Q<31>;
	using step_type = Q<31>;
	using Modes = List;
	struct Settings {
		Pick mode = detail::first_mode_v<List>; ///< What a step adds.
	};
	struct Coefficients {
		Pick mode = detail::first_mode_v<List>; ///< What a step adds.
	};
	struct State {
		int32_t steps; ///< How many samples this part has stepped.
	};
	static constexpr Coefficients coefficients(const Settings& s) { return {.mode = s.mode}; }
	template <Pick M>
	[[gnu::always_inline]] static Q<31> step(const Coefficients& /*c*/, const EmptyBlock& /*b*/, State& s, Q<31> x) {
		++s.steps;
		return add_wrap(x, Q<31>::from_raw(M == Pick::FIRST ? First : Second));
	}
};

/// Adds 1 or 2, FIRST listed first.
using PickA = Picker<1, 2, ModeList<Pick::FIRST, Pick::SECOND>>;
/// Adds 10 or 20, SECOND listed first, so its default is not its zero enumerator.
using PickB = Picker<10, 20, ModeList<Pick::SECOND, Pick::FIRST>>;

static_assert(processor_kernel<AddK> && processor_kernel<ScaleK> && generator_kernel<RampGen> && mixer_kernel<SumMix>
              && processor_kernel<QuirkK> && staged_kernel<StagedK> && processor_kernel<VecK>
              && processor_kernel<VecCountedK> && control_kernel<DuckEnvelope>);

using Three = Chain<AddK, ScaleK, Remove>;
using Inner = Chain<AddK, ScaleK>;
using Nested = Chain<Inner, Tanh3>;
using Flat = Chain<AddK, ScaleK, Tanh3>;
using Generated = Chain<RampGen, Tanh3>;
using Mixed = Chain<SumMix, AddK>;
using Quirky = Chain<AddK, QuirkK, ScaleK>;

// WithMode: the kernel at one mode, with no modes of its own.
static_assert(processor_kernel<Remove> && !moded_kernel<Remove> && !detail::has_modes<Remove>);
static_assert(!lane_packable<Remove>, "a pinned kernel steps lane by lane");
static_assert(std::same_as<Remove::Settings, Tracker::Settings> && std::same_as<Remove::State, Tracker::State>
              && std::same_as<Remove::Coefficients, Tracker::Coefficients>
              && std::same_as<kernel_block_t<Remove>, kernel_block_t<Tracker>>);
static_assert(!detail::declares_prepare<Remove> && !detail::declares_reset<Remove>);

// A chain is a kernel of its first part's form.
static_assert(processor_kernel<Three> && generator_kernel<Generated> && mixer_kernel<Mixed>);
static_assert(processor_kernel<Nested> && processor_kernel<Flat>);
static_assert(processor<Mono<Three>> && processor<Stereo<Three>> && generator<Mono<Generated>> && mixer<Mono<Mixed>>);
static_assert(std::same_as<Three::value_type, Q<31>> && std::same_as<Three::step_type, Q<31>>);
static_assert(std::same_as<Three::part_t<0>, AddK> && std::same_as<Three::part_t<1>, ScaleK>
              && std::same_as<Three::part_t<2>, Remove>);

// prepare and reset are declared exactly when a part declares one.
static_assert(detail::declares_prepare<Three> && detail::prepares_exactly<Three>);
static_assert(!detail::declares_prepare<Generated> && !detail::declares_prepare<Mixed>);
static_assert(std::same_as<kernel_block_t<Generated>, EmptyBlock>);
static_assert(!detail::declares_reset<Three> && !detail::declares_reset<Nested>);
static_assert(detail::declares_reset<Quirky> && detail::resets_exactly<Quirky>);
static_assert(detail::declares_reset<Chain<Quirky, Tanh3>>, "a nested chain's reset quirk is the outer chain's");

// Every aggregate of a three-part chain is a plain value.
static_assert(detail::plain_value<Three::Settings> && detail::plain_value<Three::Coefficients>
              && detail::plain_value<Three::State> && detail::plain_value<Three::Block>);
static_assert(detail::plain_value<Nested::Settings> && detail::plain_value<Nested::Coefficients>
              && detail::plain_value<Nested::State> && detail::plain_value<Nested::Block>);

// What a chain rejects.
static_assert(chainable<AddK, ScaleK> && chainable<VecK, VecK>);
static_assert(!chainable<AddK>, "a chain has at least two parts");
static_assert(!chainable<AddK, DuckEnvelope> && !chainable<DuckEnvelope, AddK>, "a control kernel is no part");
static_assert(!chainable<AddK, StagedK> && !chainable<StagedK, AddK>, "a staged kernel is no part");
static_assert(!chainable<AddK, SumMix> && !chainable<AddK, RampGen>, "every part after the first is a processor");
static_assert(!chainable<AddK, VecK> && !chainable<VecK, AddK>, "every part steps one step type");
static_assert(!chainable<VecK, VecCountedK>, "a part advancing its partial vector by count is no part");
static_assert(!chainable<AddK, int>, "every part is a kernel");

using Picked = Chain<PickA, PickB>;
/// A moded part, an unmoded one, then a moded one: the mode's members skip the unmoded part.
using PickedAround = Chain<PickA, AddK, PickB>;
using Filtered = Chain<OnePole, Remove>;
using FilteredBoth = Chain<OnePole, Tracker>;

// A chain's mode is its moded parts' modes; a chain of unmoded parts stays unmoded.
static_assert(moded_kernel<Picked> && processor_kernel<Picked> && moded_kernel<PickedAround>);
static_assert(moded_kernel<Filtered> && moded_kernel<FilteredBoth> && moded_kernel<Chain<Filtered, fixed::Tanh<3>>>);
static_assert(!detail::has_modes<Three> && !detail::has_modes<Nested> && !detail::has_modes<Chain<Remove, Remove>>);
static_assert(std::same_as<std::remove_cv_t<decltype(Picked::Coefficients{}.mode)>, Picked::Mode>);
static_assert(detail::plain_value<Picked::Coefficients> && detail::plain_value<Filtered::Coefficients>
              && detail::plain_value<Filtered::State>);
static_assert(std::is_aggregate_v<Picked::Mode>, "a chain's mode is a structural aggregate");

/// How many modes a ModeList lists.
template <auto... Ms>
constexpr std::size_t mode_count(ModeList<Ms...> /*list*/) {
	return sizeof...(Ms);
}

static_assert(mode_count(FilteredBoth::Modes{}) == 6, "three filter modes by two tracker modes");
static_assert(mode_count(Filtered::Modes{}) == 3, "a pinned part adds nothing to the product");
static_assert(mode_count(PickedAround::Modes{}) == 4);

/// Each listed mode of a two-moded-part chain as the pair of its parts' modes' underlying values, in list order.
template <auto... Ms>
std::vector<std::pair<int, int>> mode_pairs(ModeList<Ms...> /*list*/) {
	return {std::pair{static_cast<int>(std::to_underlying(get<0>(Ms))),
	                  static_cast<int>(std::to_underlying(get<1>(Ms)))}...};
}

/// The length of every block of the mode-product cases, whose input is silence, so a block's output is what its parts
/// added.
constexpr std::size_t kPickLength = 3;

/// Coefficients shaped as a feedback shaper's: their last byte leaves three bytes of tail padding.
struct ShaperLike {
	Q<31> feedback{};
	uint32_t drive{};
	uint8_t mode{};
};
/// Coefficients that are a mode alone: one byte, which would fit in a shaper's tail padding.
struct ModeOnly {
	uint8_t mode{};
};

// A part holding bytes is a whole object of its own; only empty parts take no space.
static_assert(sizeof(Parts<ShaperLike, ModeOnly>) >= sizeof(ShaperLike) + sizeof(ModeOnly),
              "no part sits in another's tail padding");
static_assert(sizeof(Parts<Q<31>, EmptyBlock>) == sizeof(Q<31>) && sizeof(Parts<EmptyBlock, Q<31>>) == sizeof(Q<31>)
                  && sizeof(Parts<EmptyBlock, Q<31>, Tanh3::State, AddK::Settings>) == 2 * sizeof(Q<31>)
                  && sizeof(Parts<Q<31>, EmptyBlock, Tanh3::State>) == sizeof(Q<31>),
              "an empty part takes no space beside parts holding bytes");

/// The block lengths every case runs.
constexpr std::size_t kMaxLength = 9;

/// @p n samples of seeded noise.
std::vector<int32_t> noise(std::size_t n, uint32_t seed) {
	SeededNoise stream{seed};
	std::vector<int32_t> v(n);
	for (int32_t& x : v) {
		x = stream.render();
	}
	return v;
}

/// @p v's bytes, for comparing States bit for bit; an empty State has none.
template <typename T>
std::vector<unsigned char> bytes_of(const T& v) {
	if constexpr (std::is_empty_v<T>) {
		return {};
	}
	else {
		static_assert(std::has_unique_object_representations_v<T>, "a State compared by bytes has no padding");
		const auto bytes = std::bit_cast<std::array<unsigned char, sizeof(T)>>(v);
		return {bytes.begin(), bytes.end()};
	}
}

/// The three-part chain's settings: an offset, a gain and the tracker (whose mode WithMode ignores).
Three::Settings three_settings() {
	return Three::Settings{AddK::Settings{.offset = Q<31>::from_raw(0x01234567)},
	                       ScaleK::Settings{.base = Q<31>::from_raw(0x50000000)},
	                       Remove::Settings{.mode = Tracker::Mode::TRACK}};
}

/// The three parts of Three, each its own Mono, run as three passes over a block.
struct Sequential {
	Mono<AddK> add;
	Mono<ScaleK> scale;
	Mono<Remove> remove;

	explicit Sequential(const Three::Settings& s) : add{get<0>(s)}, scale{get<1>(s)}, remove{get<2>(s)} {}

	void render_block(const std::vector<int32_t>& in, std::vector<int32_t>& out) {
		add.render_block(typed(in), typed(out));
		scale.render_block(typed(out), typed(out));
		remove.render_block(typed_view(std::span{out}), typed_view(std::span{out}));
	}
};

/// The fused chain's part States' bytes, part 0 first.
std::vector<std::vector<unsigned char>> part_states(const Mono<Three>& fused) {
	const Three::State& s = fused.state();
	return {bytes_of(get<0>(s)), bytes_of(get<1>(s)), bytes_of(get<2>(s))};
}

/// The sequential parts' States' bytes, part 0 first.
std::vector<std::vector<unsigned char>> part_states(const Sequential& parts) {
	return {bytes_of(parts.add.state()), bytes_of(parts.scale.state()), bytes_of(parts.remove.state())};
}

/// @p frames as interleaved samples, left first.
std::vector<int32_t> interleaved(const std::vector<StereoSample>& frames) {
	std::vector<int32_t> v;
	for (const StereoSample& f : frames) {
		v.push_back(f.l.raw());
		v.push_back(f.r.raw());
	}
	return v;
}

/// Every combination of the picking parts' modes, block by block, and back again.
constexpr std::array<std::pair<Pick, Pick>, 6> kPickCombos{{{Pick::FIRST, Pick::FIRST},
                                                            {Pick::FIRST, Pick::SECOND},
                                                            {Pick::SECOND, Pick::FIRST},
                                                            {Pick::SECOND, Pick::SECOND},
                                                            {Pick::FIRST, Pick::SECOND},
                                                            {Pick::FIRST, Pick::FIRST}}};

/// The filter modes the moded-chain cases cycle through, block by block.
constexpr std::array<OnePole::Mode, 4> kFilterModes{OnePole::Mode::LOW_PASS, OnePole::Mode::ALL_PASS,
                                                    OnePole::Mode::HIGH_PASS, OnePole::Mode::LOW_PASS};

/// The filtering chain's settings at @p mode: a one-pole at a fixed moveability, then the pinned tracker.
Filtered::Settings filtered_settings(OnePole::Mode mode) {
	return Filtered::Settings{OnePole::Settings{.moveability = Q<31>::from_raw(0x0c000000), .mode = mode},
	                          Remove::Settings{.mode = Tracker::Mode::TRACK}};
}

/// What one `Linked<Filtered, N>` run gave, and what its N `Mono<Filtered>`s gave.
struct LanesRun {
	std::vector<std::vector<int32_t>> got;               ///< Each block's lanes, out of place then in place.
	std::vector<std::vector<int32_t>> want;              ///< The Monos' blocks, once for each.
	std::vector<std::vector<unsigned char>> got_states;  ///< Each lane's part States at the end, both runs.
	std::vector<std::vector<unsigned char>> want_states; ///< The Monos' part States, once for each.
};

/// Run `Linked<Filtered, N>`, in place and out of place, against N `Mono<Filtered>`s over every length 1 to 9,
/// cycling the filter's modes block by block.
template <std::size_t N>
LanesRun run_lanes_and_monos() {
	LanesRun run;
	for (std::size_t n = 1; n <= kMaxLength; ++n) {
		Linked<Filtered, N> out_of_place;
		Linked<Filtered, N> in_place;
		std::array<Mono<Filtered>, N> monos{};
		for (std::size_t block = 0; block < kFilterModes.size(); ++block) {
			const Filtered::Settings settings = filtered_settings(kFilterModes[block]);
			out_of_place.configure(settings);
			in_place.configure(settings);
			std::vector<Frame<Q<31>, N>> frames(n);
			std::vector<std::vector<int32_t>> want(N);
			for (std::size_t lane = 0; lane < N; ++lane) {
				const std::vector<int32_t> in = noise(n, 0xa11 + static_cast<uint32_t>((lane * 131) + (block * 7) + n));
				for (std::size_t i = 0; i < n; ++i) {
					frames[i][lane] = Q<31>::from_raw(in[i]);
				}
				monos[lane].configure(settings);
				want[lane].resize(n);
				monos[lane].render_block(typed_view(std::span{in}), typed_view(std::span{want[lane]}));
			}
			std::vector<Frame<Q<31>, N>> got(n);
			out_of_place.render_block(frames, got);
			in_place.render_block(frames, frames);
			for (const std::vector<Frame<Q<31>, N>>* result : {&got, &frames}) {
				for (std::size_t lane = 0; lane < N; ++lane) {
					std::vector<int32_t> samples;
					for (const Frame<Q<31>, N>& f : *result) {
						samples.push_back(f[lane].raw());
					}
					run.got.push_back(samples);
					run.want.push_back(want[lane]);
				}
			}
		}
		for (std::size_t lane = 0; lane < N; ++lane) {
			for (const Filtered::State& s : {out_of_place.state(lane), in_place.state(lane)}) {
				run.got_states.push_back(bytes_of(get<0>(s)));
				run.got_states.push_back(bytes_of(get<1>(s)));
				run.want_states.push_back(bytes_of(get<0>(monos[lane].state())));
				run.want_states.push_back(bytes_of(get<1>(monos[lane].state())));
			}
		}
	}
	return run;
}

using SplitPair = Chain<loop_state_test::SplitLoop, loop_state_test::SplitWhole>;
using WholePair = Chain<loop_state_test::SplitWhole, loop_state_test::SplitWhole>;
using WithModeSplit = WithMode<loop_state_test::SplitLoop, loop_state_test::Mode::XOR>;

static_assert(processor_kernel<SplitPair> && !detail::declares_loop_state<SplitPair>);
static_assert(processor_kernel<WithModeSplit> && std::same_as<loop_state_t<WithModeSplit>, loop_state_test::Loop>);
using WithModeSplitInPlace = WithMode<loop_state_test::SplitLoopInPlace, loop_state_test::Mode::XOR>;
static_assert(detail::state_in_place_v<WithModeSplitInPlace> && !detail::state_in_place_v<WithModeSplit>);

/// Three @p n-sample blocks through Mono<K>, configured with @p first then, from the third block, @p third. Returns
/// the outputs, with the final State's bytes appended as words.
template <typename K>
std::vector<int32_t> run_split_chain(std::size_t n, const typename K::Settings& first,
                                     const typename K::Settings& third) {
	Mono<K> mono{first};
	std::vector<int32_t> out;
	for (std::size_t block = 0; block < 3; ++block) {
		if (block == 2) {
			mono.configure(third);
		}
		std::vector<Q<31>> buf = loop_state_test::input(n, block);
		mono.render_block(buf, buf);
		for (const Q<31> x : buf) {
			out.push_back(x.raw());
		}
	}
	const auto& s = mono.state();
	std::vector<int32_t> words(sizeof s / sizeof(int32_t));
	std::memcpy(words.data(), &s, sizeof s);
	out.insert(out.end(), words.begin(), words.end());
	return out;
}
} // namespace

// clang-format off
describe chain("Chain", ${
	it("equals its parts run as separate passes, bit for bit, at every length", _ {
		for (std::size_t n = 1; n <= kMaxLength; ++n) {
			Mono<Three> fused{three_settings()};
			Sequential parts{three_settings()};
			for (uint32_t block = 0; block < 2; ++block) {
				const std::vector<int32_t> in = noise(n, 0x5eed + (block * 31) + static_cast<uint32_t>(n));
				std::vector<int32_t> got(n);
				std::vector<int32_t> want(n);
				fused.render_block(typed(in), typed(got));
				parts.render_block(in, want);
				expect(got).to_equal(want);
			}
			expect(part_states(fused)).to_equal(part_states(parts));
		}
	});

	it("equals its parts over a long seeded run of uneven blocks", _ {
		Mono<Three> fused{three_settings()};
		Sequential parts{three_settings()};
		const std::vector<int32_t> in = noise(4096, 0xc0ffee);
		std::size_t at = 0;
		std::vector<int32_t> first_got;
		std::vector<int32_t> first_want;
		for (std::size_t block = 0; at < in.size(); ++block) {
			const std::size_t n = std::min<std::size_t>((block % 61) + 1, in.size() - at);
			const std::vector<int32_t> slice(in.begin() + static_cast<std::ptrdiff_t>(at),
			                             in.begin() + static_cast<std::ptrdiff_t>(at + n));
			std::vector<int32_t> got(n);
			std::vector<int32_t> want(n);
			fused.render_block(typed(slice), typed(got));
			parts.render_block(slice, want);
			if (got != want && first_got.empty()) {
				first_got = got;
				first_want = want;
			}
			at += n;
		}
		expect(first_got).to_equal(first_want);
		expect(part_states(fused)).to_equal(part_states(parts));
		expect(get<0>(fused.state()).steps).to_equal(4096);
	});

	it("starts from a generator", _ {
		for (std::size_t n = 1; n <= kMaxLength; ++n) {
			const RampGen::Settings ramp{.by = Q<31>::from_raw(0x01300000)};
			Mono<Generated> fused{Generated::Settings{ramp, Tanh3::Settings{}}};
			Mono<RampGen> gen{ramp};
			Mono<Tanh3> shape;
			for (int block = 0; block < 2; ++block) {
				std::vector<int32_t> got(n);
				std::vector<int32_t> want(n);
				fused.render_block(typed(got));
				gen.render_block(typed(want));
				shape.render_block(typed(want), typed(want));
				expect(got).to_equal(want);
			}
			expect(get<0>(fused.state()).v.raw()).to_equal(gen.state().v.raw());
		}
	});

	it("starts from a mixer", _ {
		for (std::size_t n = 1; n <= kMaxLength; ++n) {
			const AddK::Settings add_settings{.offset = Q<31>::from_raw(-0x00700000)};
			Mono<Mixed> fused{Mixed::Settings{SumMix::Settings{}, add_settings}};
			Mono<SumMix> mix;
			Mono<AddK> add{add_settings};
			for (uint32_t block = 0; block < 2; ++block) {
				const std::vector<int32_t> a = noise(n, 11 + block);
				const std::vector<int32_t> b = noise(n, 23 + block);
				std::vector<int32_t> got(n);
				std::vector<int32_t> want(n);
				fused.render_block(typed(a), typed(b), typed(got));
				mix.render_block(typed(a), typed(b), typed(want));
				add.render_block(typed(want), typed(want));
				expect(got).to_equal(want);
			}
			expect(get<0>(fused.state()).acc.raw()).to_equal(mix.state().acc.raw());
			expect(get<1>(fused.state()).steps).to_equal(add.state().steps);
		}
	});

	it("prepares each declaring part once per block, in part order", _ {
		Mono<Chain<PrepLog<1>, AddK, PrepLog<3>, ScaleK>> chain;
		prepare_log.clear();
		std::vector<int32_t> buffer = noise(5, 99);
		chain.render_block(typed(buffer), typed(buffer));
		expect(prepare_log).to_equal(std::vector<int>{1, 3, ScaleK::kLogId});
		chain.render_block(typed(buffer), typed(buffer));
		expect(prepare_log).to_equal(std::vector<int>{1, 3, ScaleK::kLogId, 1, 3, ScaleK::kLogId});
		expect(get<3>(chain.state()).prepares).to_equal(2);
		expect(get<1>(chain.state()).steps).to_equal(10);
	});

	it("resets through a part's reset quirk, every other part to State{}", _ {
		Mono<Quirky> chain{Quirky::Settings{AddK::Settings{.offset = Q<31>::from_raw(3)}, QuirkK::Settings{},
		                                     ScaleK::Settings{.base = Q<31>::from_raw(0x40000000)}}};
		std::vector<int32_t> buffer = noise(6, 7);
		chain.render_block(typed(buffer), typed(buffer));
		expect(get<0>(chain.state()).steps).to_equal(6);
		expect(get<2>(chain.state()).prepares).to_equal(1);

		chain.reset();
		expect(get<0>(chain.state()).steps).to_equal(0);
		expect(get<1>(chain.state()).z.raw()).to_equal(7);
		expect(get<2>(chain.state()).acc.raw()).to_equal(0);
		expect(get<2>(chain.state()).prepares).to_equal(0);
	});

	it("resets one part through Mono::on, every other part bit for bit untouched", _ {
		Mono<Three> chain{three_settings()};
		std::vector<int32_t> buffer = noise(9, 41);
		chain.render_block(typed(buffer), typed(buffer));
		chain.render_block(typed(buffer), typed(buffer));
		const Three::State before = chain.state();
		expect(get<1>(before).prepares).to_equal(2);

		chain.on<&Three::reset_part<1>>();
		expect(bytes_of(get<0>(chain.state()))).to_equal(bytes_of(get<0>(before)));
		expect(bytes_of(get<1>(chain.state()))).to_equal(bytes_of(ScaleK::State{}));
		expect(bytes_of(get<2>(chain.state()))).to_equal(bytes_of(get<2>(before)));
	});

	it("resets one part through its reset quirk, through Mono::on", _ {
		Mono<Quirky> chain;
		std::vector<int32_t> buffer = noise(4, 5);
		chain.render_block(typed(buffer), typed(buffer));
		const Quirky::State before = chain.state();

		chain.on<&Quirky::reset_part<1>>();
		expect(get<1>(chain.state()).z.raw()).to_equal(7);
		expect(bytes_of(get<0>(chain.state()))).to_equal(bytes_of(get<0>(before)));
		expect(bytes_of(get<2>(chain.state()))).to_equal(bytes_of(get<2>(before)));
	});

	it("resets one part in every lane through Stereo::on, every other part untouched", _ {
		Stereo<Three> chain{three_settings()};
		std::vector<StereoSample> frames(7);
		const std::vector<int32_t> l = noise(frames.size(), 1);
		const std::vector<int32_t> r = noise(frames.size(), 2);
		for (std::size_t i = 0; i < frames.size(); ++i) {
			frames[i] = {.l = Q<31>::from_raw(l[i]), .r = Q<31>::from_raw(r[i])};
		}
		chain.render_block(frames, frames);
		const Three::State left = chain.left();
		const Three::State right = chain.right();

		chain.on<&Three::reset_part<2>>();
		for (const auto& [now, before] : {std::pair{chain.left(), left}, std::pair{chain.right(), right}}) {
			expect(bytes_of(get<0>(now))).to_equal(bytes_of(get<0>(before)));
			expect(bytes_of(get<1>(now))).to_equal(bytes_of(get<1>(before)));
			expect(get<2>(now).y.raw()).to_equal(0);
		}
		expect(get<2>(left).y.raw()).not_().to_equal(0);
	});

	it("steps a pinned kernel at its pinned mode, whatever its settings say", _ {
		for (std::size_t n = 1; n <= kMaxLength; ++n) {
			Mono<Remove> pinned{Remove::Settings{.mode = Tracker::Mode::TRACK}};
			Mono<Tracker> removing{Tracker::Settings{.mode = Tracker::Mode::REMOVE}};
			Mono<Tracker> tracking{Tracker::Settings{.mode = Tracker::Mode::TRACK}};
			expect(std::to_underlying(pinned.coefficients().mode)).to_equal(std::to_underlying(Tracker::Mode::REMOVE));
			for (uint32_t block = 0; block < 2; ++block) {
				const std::vector<int32_t> in = noise(n, 0x4321 + block);
				std::vector<int32_t> got(n);
				std::vector<int32_t> removed(n);
				std::vector<int32_t> tracked(n);
				pinned.render_block(typed_view(std::span{in}), typed_view(std::span{got}));
				removing.render_block(typed_view(std::span{in}), typed_view(std::span{removed}));
				tracking.render_block(typed_view(std::span{in}), typed_view(std::span{tracked}));
				expect(got).to_equal(removed);
				expect(got).not_().to_equal(tracked);
			}
		}
	});

	it("nests: a chain as a part equals the flat chain", _ {
		const Inner::Settings inner{AddK::Settings{.offset = Q<31>::from_raw(0x00abcdef)}, ScaleK::Settings{.base = Q<31>::from_raw(0x60000000)}};
		for (std::size_t n = 1; n <= kMaxLength; ++n) {
			Mono<Nested> nested{Nested::Settings{inner, Tanh3::Settings{}}};
			Mono<Flat> flat{Flat::Settings{get<0>(inner), get<1>(inner), Tanh3::Settings{}}};
			for (uint32_t block = 0; block < 2; ++block) {
				const std::vector<int32_t> in = noise(n, 0x1234 + block);
				std::vector<int32_t> got(n);
				std::vector<int32_t> want(n);
				nested.render_block(typed(in), typed(got));
				flat.render_block(typed(in), typed(want));
				expect(got).to_equal(want);
			}
			expect(bytes_of(get<1>(get<0>(nested.state())))).to_equal(bytes_of(get<1>(flat.state())));
		}
	});

	it("renders in place exactly as out of place, at every length", _ {
		for (std::size_t n = 1; n <= kMaxLength; ++n) {
			Mono<Three> out_of_place{three_settings()};
			Mono<Three> in_place{three_settings()};
			Stereo<Three> stereo_out_of_place{three_settings()};
			Stereo<Three> stereo_in_place{three_settings()};
			for (uint32_t block = 0; block < 2; ++block) {
				const std::vector<int32_t> in = noise(n, 0x777 + block);
				std::vector<int32_t> got(n);
				out_of_place.render_block(typed(in), typed(got));
				std::vector<int32_t> buffer = in;
				in_place.render_block(typed(buffer), typed(buffer));
				expect(buffer).to_equal(got);

				const std::vector<int32_t> r = noise(n, 0x999 + block);
				std::vector<StereoSample> frames(n);
				for (std::size_t i = 0; i < n; ++i) {
					frames[i] = {.l = Q<31>::from_raw(in[i]), .r = Q<31>::from_raw(r[i])};
				}
				std::vector<StereoSample> stereo_got(n);
				stereo_out_of_place.render_block(frames, stereo_got);
				stereo_in_place.render_block(frames, frames);
				expect(interleaved(frames)).to_equal(interleaved(stereo_got));
			}
		}
	});
	it("dispatches every combination of its parts' modes to that combination's steps, block by block", _ {
		Mono<Picked> picked;
		Mono<PickedAround> around{PickedAround::Settings{PickA::Settings{}, AddK::Settings{.offset = Q<31>::from_raw(100)}, PickB::Settings{}}};
		std::vector<std::vector<int32_t>> got;
		std::vector<std::vector<int32_t>> got_around;
		std::vector<std::pair<int, int>> modes;
		std::vector<std::pair<int, int>> want_modes;
		std::vector<std::vector<int32_t>> want;
		std::vector<std::vector<int32_t>> want_around;
		for (const auto& [a, b] : kPickCombos) {
			picked.configure(Picked::Settings{PickA::Settings{.mode = a}, PickB::Settings{.mode = b}});
			around.configure(PickedAround::Settings{PickA::Settings{.mode = a}, AddK::Settings{.offset = Q<31>::from_raw(100)},
			                                        PickB::Settings{.mode = b}});
			modes.emplace_back(std::to_underlying(get<0>(picked.coefficients().mode)),
			                   std::to_underlying(get<1>(picked.coefficients().mode)));
			want_modes.emplace_back(std::to_underlying(a), std::to_underlying(b));
			const std::vector<int32_t> silence(kPickLength);
			std::vector<int32_t> out(kPickLength);
			picked.render_block(typed(silence), typed(out));
			got.push_back(out);
			around.render_block(typed(silence), typed(out));
			got_around.push_back(out);
			const int32_t added = (a == Pick::FIRST ? 1 : 2) + (b == Pick::FIRST ? 10 : 20);
			want.emplace_back(kPickLength, added);
			want_around.emplace_back(kPickLength, added + 100);
		}
		expect(modes).to_equal(want_modes);
		expect(got).to_equal(want);
		expect(got_around).to_equal(want_around);
		expect(get<0>(picked.state()).steps).to_equal(static_cast<int32_t>(kPickCombos.size() * kPickLength));
		expect(get<1>(picked.state()).steps).to_equal(static_cast<int32_t>(kPickCombos.size() * kPickLength));
	});

	it("defaults to each moded part's first listed mode", _ {
		const Picked::Coefficients c{};
		expect(get<0>(c.mode)).to_equal(Pick::FIRST);
		expect(get<1>(c.mode)).to_equal(Pick::SECOND);
		expect(get<0>(Picked::Mode{})).to_equal(Pick::FIRST);
		expect(get<1>(Picked::Mode{})).to_equal(Pick::SECOND);

		Mono<Picked> picked;
		std::vector<int32_t> out(kPickLength);
		picked.render_block(typed(std::vector<int32_t>(kPickLength)), typed(out));
		expect(out).to_equal(std::vector<int32_t>(kPickLength, 21));

		const FilteredBoth::Coefficients both{};
		expect(get<0>(both.mode)).to_equal(OnePole::Mode::LOW_PASS);
		expect(get<1>(both.mode)).to_equal(Tracker::Mode::TRACK);
	});

	it("lists the product of its parts' modes row-major, part 0 slowest", _ {
		const auto pick = [](Pick p) { return static_cast<int>(std::to_underlying(p)); };
		const int first = pick(Pick::FIRST);
		const int second = pick(Pick::SECOND);
		expect(mode_pairs(Picked::Modes{})).to_equal(std::vector<std::pair<int, int>>{
		    {first, second}, {first, first}, {second, second}, {second, first}});

		const auto filter = [](OnePole::Mode m) { return static_cast<int>(std::to_underlying(m)); };
		const auto track = [](Tracker::Mode m) { return static_cast<int>(std::to_underlying(m)); };
		std::vector<std::pair<int, int>> want;
		for (OnePole::Mode f : {OnePole::Mode::LOW_PASS, OnePole::Mode::HIGH_PASS, OnePole::Mode::ALL_PASS}) {
			for (Tracker::Mode t : {Tracker::Mode::TRACK, Tracker::Mode::REMOVE}) {
				want.emplace_back(filter(f), track(t));
			}
		}
		expect(mode_pairs(FilteredBoth::Modes{})).to_equal(want);
	});

	it("assembles its mode from each moded part's coefficients, a pinned part contributing none", _ {
		for (OnePole::Mode f : {OnePole::Mode::LOW_PASS, OnePole::Mode::HIGH_PASS, OnePole::Mode::ALL_PASS}) {
			const Filtered::Coefficients c = Filtered::coefficients(filtered_settings(f));
			expect(get<0>(c.mode)).to_equal(f);
			expect(get<0>(c).mode).to_equal(f);
			expect(get<1>(c).mode).to_equal(Tracker::Mode::REMOVE);
			for (Tracker::Mode t : {Tracker::Mode::TRACK, Tracker::Mode::REMOVE}) {
				const FilteredBoth::Coefficients both = FilteredBoth::coefficients(
				    FilteredBoth::Settings{OnePole::Settings{.mode = f}, Tracker::Settings{.mode = t}});
				expect(get<0>(both.mode)).to_equal(f);
				expect(get<1>(both.mode)).to_equal(t);
			}
		}
	});

	it("equals its moded parts run in sequence as the filter's mode changes between blocks, bit for bit", _ {
		for (std::size_t n = 1; n <= kMaxLength; ++n) {
			Mono<Filtered> fused;
			Mono<OnePole> filter;
			Mono<Remove> remove;
			std::vector<std::vector<int32_t>> got;
			std::vector<std::vector<int32_t>> want;
			for (std::size_t block = 0; block < kFilterModes.size(); ++block) {
				const Filtered::Settings settings = filtered_settings(kFilterModes[block]);
				fused.configure(settings);
				filter.configure(get<0>(settings));
				remove.configure(get<1>(settings));
				const std::vector<int32_t> in = noise(n, 0xf11 + static_cast<uint32_t>((block * 13) + n));
				std::vector<int32_t> fused_out(n);
				std::vector<int32_t> parts_out(n);
				fused.render_block(typed_view(std::span{in}), typed_view(std::span{fused_out}));
				filter.render_block(typed_view(std::span{in}), typed_view(std::span{parts_out}));
				remove.render_block(typed_view(std::span{parts_out}), typed_view(std::span{parts_out}));
				got.push_back(fused_out);
				want.push_back(parts_out);
			}
			expect(got).to_equal(want);
			expect(bytes_of(get<0>(fused.state()))).to_equal(bytes_of(filter.state()));
			expect(bytes_of(get<1>(fused.state()))).to_equal(bytes_of(remove.state()));
		}
	});

	it("nests a moded chain: the outer chain's mode holds the inner chain's", _ {
		using Shaped = Chain<Filtered, fixed::Tanh<3>>;
		for (std::size_t n = 1; n <= kMaxLength; ++n) {
			Mono<Shaped> nested;
			Mono<Filtered> filtered;
			Mono<Tanh3> shape;
			std::vector<std::vector<int32_t>> got;
			std::vector<std::vector<int32_t>> want;
			for (std::size_t block = 0; block < kFilterModes.size(); ++block) {
				nested.configure(Shaped::Settings{filtered_settings(kFilterModes[block]), Tanh3::Settings{}});
				filtered.configure(filtered_settings(kFilterModes[block]));
				expect(get<0>(get<0>(nested.coefficients().mode))).to_equal(kFilterModes[block]);
				const std::vector<int32_t> in = noise(n, 0xb0b + static_cast<uint32_t>((block * 3) + n));
				std::vector<int32_t> nested_out(n);
				std::vector<int32_t> parts_out(n);
				nested.render_block(typed_view(std::span{in}), typed_view(std::span{nested_out}));
				filtered.render_block(typed_view(std::span{in}), typed_view(std::span{parts_out}));
				shape.render_block(typed(parts_out), typed(parts_out));
				got.push_back(nested_out);
				want.push_back(parts_out);
			}
			expect(got).to_equal(want);
		}
	});

	it("nests a moded chain as one of two moded parts: equals the flat chain in every combination of modes", _ {
		using NestedPick = Chain<Chain<PickA, AddK>, PickB>;
		using PickInner = Chain<PickA, AddK>;
		for (std::size_t n = 1; n <= kMaxLength; ++n) {
			Mono<NestedPick> nested;
			Mono<PickedAround> flat;
			std::vector<std::vector<int32_t>> got;
			std::vector<std::vector<int32_t>> want;
			for (std::size_t block = 0; block < kPickCombos.size(); ++block) {
				const auto& [a, b] = kPickCombos[block];
				nested.configure(NestedPick::Settings{
				    PickInner::Settings{PickA::Settings{.mode = a}, AddK::Settings{.offset = Q<31>::from_raw(100)}},
				    PickB::Settings{.mode = b}});
				flat.configure(PickedAround::Settings{PickA::Settings{.mode = a}, AddK::Settings{.offset = Q<31>::from_raw(100)},
				                                      PickB::Settings{.mode = b}});
				expect(get<0>(get<0>(nested.coefficients().mode))).to_equal(a);
				expect(get<1>(nested.coefficients().mode)).to_equal(b);
				const std::vector<int32_t> in = noise(n, 0x5e7 + static_cast<uint32_t>((block * 11) + n));
				std::vector<int32_t> nested_out(n);
				std::vector<int32_t> flat_out(n);
				nested.render_block(typed(in), typed(nested_out));
				flat.render_block(typed(in), typed(flat_out));
				got.push_back(nested_out);
				want.push_back(flat_out);
			}
			expect(got).to_equal(want);
			expect(get<0>(get<0>(nested.state())).steps).to_equal(get<0>(flat.state()).steps);
			expect(get<1>(nested.state()).steps).to_equal(get<2>(flat.state()).steps);
		}
	});

	it("runs under Stereo as two Monos, in place and out of place, its mode changing between blocks", _ {
		for (std::size_t n = 1; n <= kMaxLength; ++n) {
			Stereo<Filtered> out_of_place;
			Stereo<Filtered> in_place;
			Mono<Filtered> left;
			Mono<Filtered> right;
			for (std::size_t block = 0; block < kFilterModes.size(); ++block) {
				const Filtered::Settings settings = filtered_settings(kFilterModes[block]);
				out_of_place.configure(settings);
				in_place.configure(settings);
				left.configure(settings);
				right.configure(settings);
				const std::vector<int32_t> l = noise(n, 0x3e1 + static_cast<uint32_t>((block * 5) + n));
				const std::vector<int32_t> r = noise(n, 0x3e2 + static_cast<uint32_t>((block * 5) + n));
				std::vector<StereoSample> frames(n);
				for (std::size_t i = 0; i < n; ++i) {
					frames[i] = {.l = Q<31>::from_raw(l[i]), .r = Q<31>::from_raw(r[i])};
				}
				std::vector<int32_t> want_l(n);
				std::vector<int32_t> want_r(n);
				left.render_block(typed_view(std::span{l}), typed_view(std::span{want_l}));
				right.render_block(typed_view(std::span{r}), typed_view(std::span{want_r}));
				std::vector<StereoSample> want(n);
				for (std::size_t i = 0; i < n; ++i) {
					want[i] = {.l = Q<31>::from_raw(want_l[i]), .r = Q<31>::from_raw(want_r[i])};
				}
				std::vector<StereoSample> got(n);
				out_of_place.render_block(frames, got);
				in_place.render_block(frames, frames);
				expect(interleaved(got)).to_equal(interleaved(want));
				expect(interleaved(frames)).to_equal(interleaved(want));
			}
			for (const Stereo<Filtered>* chain : {&out_of_place, &in_place}) {
				expect(bytes_of(get<0>(chain->left()))).to_equal(bytes_of(get<0>(left.state())));
				expect(bytes_of(get<1>(chain->left()))).to_equal(bytes_of(get<1>(left.state())));
				expect(bytes_of(get<0>(chain->right()))).to_equal(bytes_of(get<0>(right.state())));
				expect(bytes_of(get<1>(chain->right()))).to_equal(bytes_of(get<1>(right.state())));
			}
		}
	});

	it("runs under Linked as N Monos, in place and out of place, for N = 2, 3 and 4", _ {
		for (const LanesRun& run : {run_lanes_and_monos<2>(), run_lanes_and_monos<3>(), run_lanes_and_monos<4>()}) {
			expect(run.got).to_equal(run.want);
			expect(run.got_states).to_equal(run.want_states);
		}
	});

	it("resets one part of a moded chain in both channels through Stereo::on", _ {
		Stereo<Filtered> chain{filtered_settings(OnePole::Mode::HIGH_PASS)};
		std::vector<StereoSample> frames(8);
		const std::vector<int32_t> l = noise(frames.size(), 3);
		const std::vector<int32_t> r = noise(frames.size(), 4);
		for (std::size_t i = 0; i < frames.size(); ++i) {
			frames[i] = {.l = Q<31>::from_raw(l[i]), .r = Q<31>::from_raw(r[i])};
		}
		chain.render_block(frames, frames);
		const Filtered::State left = chain.left();
		const Filtered::State right = chain.right();
		expect(get<1>(left).y.raw()).not_().to_equal(0);
		expect(get<1>(right).y.raw()).not_().to_equal(0);

		chain.on<&Filtered::reset_part<1>>();
		for (const auto& [now, before] : {std::pair{chain.left(), left}, std::pair{chain.right(), right}}) {
			expect(bytes_of(get<0>(now))).to_equal(bytes_of(get<0>(before)));
			expect(bytes_of(get<1>(now))).to_equal(bytes_of(Tracker::State{}));
		}
	});

	it("steps a part declaring kLoopState on its loop member, as the part stepping its whole State", _ {
		SplitPair::Settings first{};
		SplitPair::Settings third{};
		get<0>(third).mode = loop_state_test::Mode::XOR;
		get<1>(first).mode = loop_state_test::Mode::XOR;
		for (std::size_t n = 1; n <= 9; ++n) {
			expect(run_split_chain<SplitPair>(n, first, third)).to_equal(run_split_chain<WholePair>(n, first, third));
		}
	});

	it("pins a kernel declaring kLoopState, which steps its loop member at the pinned mode", _ {
		const loop_state_test::SplitCore::Settings add{.mode = loop_state_test::Mode::ADD};
		const loop_state_test::SplitCore::Settings xor_mode{.mode = loop_state_test::Mode::XOR};
		for (std::size_t n = 1; n <= 9; ++n) {
			expect(run_split_chain<WithModeSplit>(n, add, add))
			    .to_equal(run_split_chain<loop_state_test::SplitWhole>(n, xor_mode, xor_mode));
			expect(run_split_chain<WithModeSplitInPlace>(n, add, add))
			    .to_equal(run_split_chain<loop_state_test::SplitWhole>(n, xor_mode, xor_mode));
		}
	});

	it("splits its block where a part asks, a part with a prepare still prepared once for the whole block", _ {
		using run_test::AddPeriodic;
		using Both = Chain<fp::Smoother, AddPeriodic>;
		static_assert(runs_kernel<Both> && poly_kernel<Both>);
		static_assert(!runs_kernel<Chain<fp::Smoother, fp::Smoother>>);
		const fp::Smoother::Settings ramp{.target = 0.75f, .mode = fp::Smoother::Mode::LINEAR};
		Mono<Both> mono;
		Poly<Both, 4> poly;
		Mono<fp::Smoother> smoother;
		Mono<AddPeriodic> alone{{.period = 5.f}};
		alone.on<&AddPeriodic::start>();
		mono.configure(Both::Settings{ramp, AddPeriodic::Settings{.period = 5.f}});
		smoother.configure(ramp);
		mono.on<part_event<1, &AddPeriodic::start>>();
		for (std::size_t l = 0; l < 4; ++l) {
			poly.configure(l, Both::Settings{ramp, AddPeriodic::Settings{.period = 5.f}});
			poly.on<part_event<1, &AddPeriodic::start>>(l);
		}
		for (const std::size_t n : {std::size_t{33}, std::size_t{4}, std::size_t{0}, std::size_t{64}}) {
			std::vector<f32> zero(n);
			std::vector<f32> out(n);
			std::vector<f32> smooth(n);
			std::array<std::vector<f32>, 4> lanes{};
			std::array<fp::Signal, 4> in{};
			std::array<fp::Buffer, 4> os{};
			for (std::size_t l = 0; l < 4; ++l) {
				lanes[l].resize(n);
				in[l] = fp::Signal{zero};
				os[l] = fp::Buffer{lanes[l]};
			}
			mono.render_block(fp::Signal{zero}, fp::Buffer{out});
			smoother.render_block(fp::Signal{zero}, fp::Buffer{smooth});
			poly.render_block(in, os);
			// The runs' part alone, over what the smoother made of the whole block
			std::vector<f32> want(n);
			alone.render_block(fp::Signal{smooth}, fp::Buffer{want});
			expect(out).to_equal(want);
			for (std::size_t l = 0; l < 4; ++l) {
				expect(lanes[l]).to_equal(want);
			}
		}
	});

	it("steps a part without runs, or one nested in a chain, as it would alone", _ {
		using run_test::AddPeriodic;
		using run_test::Periodic;
		using Flat = Chain<Periodic, AddPeriodic>;
		using Nested = Chain<Flat, AddPeriodic>;
		Mono<Flat> flat;
		Mono<Nested> nested;
		flat.configure(Flat::Settings{Periodic::Settings{.period = 7.f}, AddPeriodic::Settings{.period = 5.f}});
		nested.configure(Nested::Settings{Flat::Settings{Periodic::Settings{.period = 7.f}, AddPeriodic::Settings{.period = 5.f}}, AddPeriodic::Settings{}});
		flat.on<part_event<0, &Periodic::start>>();
		flat.on<part_event<1, &AddPeriodic::start>>();
		nested.on<part_event<0, part_event<0, &Periodic::start>>>();
		nested.on<part_event<0, part_event<1, &AddPeriodic::start>>>();
		std::vector<f32> a(60);
		std::vector<f32> b(60);
		flat.render_block(fp::Buffer{a});
		nested.render_block(fp::Buffer{b});
		// Both parts are prepared at every multiple of 5 or 7, the unstarted third part too
		std::size_t runs = 0;
		for (std::size_t i = 0; i < a.size(); ++i) {
			runs += (i % 5 == 0 || i % 7 == 0) ? 1 : 0;
			const auto run = static_cast<f32>(runs);
			const auto steps = static_cast<f32>(i + 1);
			expect(a[i]).to_equal(2.f * ((1000.f * run) + steps));
			expect(b[i]).to_equal(3.f * ((1000.f * run) + steps));
		}
	});
});
// clang-format on

DELUGE_SPEC(chain_spec, chain)
