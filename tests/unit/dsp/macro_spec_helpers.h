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

#pragma once

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly.h"
#include "dsp/core/sample.h"
#include "dsp/core/types.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <cppspec.hpp>

/// @file
/// @brief What the Macro slice's kernel specs share: an output digest, rendering through Mono in blocks, and the
/// lane = Mono check for generators with settings that change every block (so the ramps are exercised).
namespace deluge::dsp::test::macro {

/// @brief FNV-1a over the bits of @p out.
[[nodiscard]] inline uint32_t digest(std::span<const f32> out) {
	uint32_t h = 2166136261U;
	for (const f32 x : out) {
		h = (h ^ std::bit_cast<uint32_t>(x)) * 16777619U;
	}
	return h;
}

/// @brief @p n samples of the generator @p mono, in blocks of @p block.
template <class K>
[[nodiscard]] std::vector<f32> render(Mono<K>& mono, std::size_t n, std::size_t block = 128) {
	std::vector<f32> out(n);
	for (std::size_t i = 0; i < n; i += block) {
		mono.render_block(fp::Buffer{out}.subspan(i, std::min(block, n - i)));
	}
	return out;
}

/// @brief Whether every sample of @p x is finite and within ±@p bound.
[[nodiscard]] inline bool bounded(std::span<const f32> x, f32 bound) {
	for (const f32 v : x) {
		if (!std::isfinite(v) || std::fabs(v) > bound) {
			return false;
		}
	}
	return true;
}

/// @brief The largest |x[i + 1] − x[i]|.
[[nodiscard]] inline f32 largest_step(std::span<const f32> x) {
	f32 worst = 0.f;
	for (std::size_t i = 1; i < x.size(); ++i) {
		worst = std::max(worst, std::fabs(x[i] - x[i - 1]));
	}
	return worst;
}

/// @brief N lanes of the generator K against N Monos, @p blocks blocks of @p block samples, each lane reconfigured
/// from @p settings_for(lane, block index) before every block: outputs and states equal bit for bit. An empty block
/// is rendered between the second and third.
template <class K, std::size_t N, class SettingsFor>
void expect_generator_lanes_equal_mono(auto& self, SettingsFor settings_for, std::size_t block,
                                       std::size_t blocks = 4) {
	fp::FlushToZero ftz;
	Poly<K, N> poly;
	std::array<Mono<K>, N> mono{};
	std::array<std::vector<f32>, N> out{};
	std::array<std::vector<f32>, N> ref{};
	for (std::size_t l = 0; l < N; ++l) {
		out[l].resize(block * blocks);
		ref[l].resize(block * blocks);
	}
	for (std::size_t b = 0; b < blocks; ++b) {
		std::array<fp::Buffer, N> os{};
		for (std::size_t l = 0; l < N; ++l) {
			poly.configure(l, settings_for(l, b));
			mono[l].configure(settings_for(l, b));
			os[l] = fp::Buffer{out[l]}.subspan(b * block, block);
			mono[l].render_block(fp::Buffer{ref[l]}.subspan(b * block, block));
		}
		poly.render_block(os);
		if (b == 1) {
			std::array<fp::Buffer, N> empty{};
			for (std::size_t l = 0; l < N; ++l) {
				mono[l].render_block(fp::Buffer{});
			}
			poly.render_block(empty);
		}
	}
	for (std::size_t l = 0; l < N; ++l) {
		bool same = true;
		for (std::size_t i = 0; i < out[l].size(); ++i) {
			same = same && std::bit_cast<uint32_t>(out[l][i]) == std::bit_cast<uint32_t>(ref[l][i]);
		}
		expect(same).to_be_true();
		const auto ps = poly.state(l);
		const auto ms = mono[l].state();
		expect(std::bit_cast<std::array<uint8_t, sizeof(ps)>>(ps))
		    .to_equal(std::bit_cast<std::array<uint8_t, sizeof(ms)>>(ms));
	}
}

/// @brief N lanes of the processor K against N Monos, as @ref expect_generator_lanes_equal_mono, lane l fed
/// @p input_for(l, sample index).
template <class K, std::size_t N, class SettingsFor, class InputFor>
void expect_processor_lanes_equal_mono(auto& self, SettingsFor settings_for, InputFor input_for, std::size_t block,
                                       std::size_t blocks = 4) {
	fp::FlushToZero ftz;
	Poly<K, N> poly;
	std::array<Mono<K>, N> mono{};
	std::array<std::vector<f32>, N> in{};
	std::array<std::vector<f32>, N> out{};
	std::array<std::vector<f32>, N> ref{};
	for (std::size_t l = 0; l < N; ++l) {
		in[l].resize(block * blocks);
		for (std::size_t i = 0; i < in[l].size(); ++i) {
			in[l][i] = input_for(l, i);
		}
		out[l].resize(block * blocks);
		ref[l].resize(block * blocks);
	}
	for (std::size_t b = 0; b < blocks; ++b) {
		std::array<fp::Signal, N> is{};
		std::array<fp::Buffer, N> os{};
		for (std::size_t l = 0; l < N; ++l) {
			poly.configure(l, settings_for(l, b));
			mono[l].configure(settings_for(l, b));
			is[l] = fp::Signal{in[l]}.subspan(b * block, block);
			os[l] = fp::Buffer{out[l]}.subspan(b * block, block);
			mono[l].render_block(is[l], fp::Buffer{ref[l]}.subspan(b * block, block));
		}
		poly.render_block(is, os);
		if (b == 1) {
			std::array<fp::Signal, N> no_in{};
			std::array<fp::Buffer, N> no_out{};
			for (std::size_t l = 0; l < N; ++l) {
				mono[l].render_block(fp::Signal{}, fp::Buffer{});
			}
			poly.render_block(no_in, no_out);
		}
	}
	for (std::size_t l = 0; l < N; ++l) {
		bool same = true;
		for (std::size_t i = 0; i < out[l].size(); ++i) {
			same = same && std::bit_cast<uint32_t>(out[l][i]) == std::bit_cast<uint32_t>(ref[l][i]);
		}
		expect(same).to_be_true();
		const auto ps = poly.state(l);
		const auto ms = mono[l].state();
		expect(std::bit_cast<std::array<uint8_t, sizeof(ps)>>(ps))
		    .to_equal(std::bit_cast<std::array<uint8_t, sizeof(ms)>>(ms));
	}
}

/// @brief @p n samples of the processor @p mono fed @p in, in blocks of @p block.
template <class K>
[[nodiscard]] std::vector<f32> process(Mono<K>& mono, const std::vector<f32>& in, std::size_t block = 128) {
	std::vector<f32> out(in.size());
	for (std::size_t i = 0; i < in.size(); i += block) {
		const std::size_t n = std::min(block, in.size() - i);
		mono.render_block(fp::Signal{in}.subspan(i, n), fp::Buffer{out}.subspan(i, n));
	}
	return out;
}

/// @brief Left and right outputs.
struct StereoOut {
	std::vector<f32> left;
	std::vector<f32> right;
};

/// @brief @p n samples of the stereo-output generator @p mono, in blocks of @p block.
template <class K>
[[nodiscard]] StereoOut render_stereo(Mono<K>& mono, std::size_t n, std::size_t block = 128) {
	StereoOut out{std::vector<f32>(n), std::vector<f32>(n)};
	for (std::size_t i = 0; i < n; i += block) {
		const std::size_t m = std::min(block, n - i);
		mono.render_block(fp::Buffer{out.left}.subspan(i, m), fp::Buffer{out.right}.subspan(i, m));
	}
	return out;
}

/// @brief As @ref expect_generator_lanes_equal_mono, for a generator with a stereo output.
template <class K, std::size_t N, class SettingsFor>
void expect_stereo_generator_lanes_equal_mono(auto& self, SettingsFor settings_for, std::size_t block,
                                              std::size_t blocks = 4) {
	fp::FlushToZero ftz;
	Poly<K, N> poly;
	std::array<Mono<K>, N> mono{};
	std::array<StereoOut, N> out{};
	std::array<StereoOut, N> ref{};
	for (std::size_t l = 0; l < N; ++l) {
		out[l] = {std::vector<f32>(block * blocks), std::vector<f32>(block * blocks)};
		ref[l] = {std::vector<f32>(block * blocks), std::vector<f32>(block * blocks)};
	}
	for (std::size_t b = 0; b < blocks; ++b) {
		std::array<fp::Buffer, N> ls{};
		std::array<fp::Buffer, N> rs{};
		for (std::size_t l = 0; l < N; ++l) {
			poly.configure(l, settings_for(l, b));
			mono[l].configure(settings_for(l, b));
			ls[l] = fp::Buffer{out[l].left}.subspan(b * block, block);
			rs[l] = fp::Buffer{out[l].right}.subspan(b * block, block);
			mono[l].render_block(fp::Buffer{ref[l].left}.subspan(b * block, block),
			                     fp::Buffer{ref[l].right}.subspan(b * block, block));
		}
		poly.render_block(ls, rs);
	}
	for (std::size_t l = 0; l < N; ++l) {
		bool same = true;
		for (std::size_t i = 0; i < out[l].left.size(); ++i) {
			same = same && std::bit_cast<uint32_t>(out[l].left[i]) == std::bit_cast<uint32_t>(ref[l].left[i])
			       && std::bit_cast<uint32_t>(out[l].right[i]) == std::bit_cast<uint32_t>(ref[l].right[i]);
		}
		expect(same).to_be_true();
		const auto ps = poly.state(l);
		const auto ms = mono[l].state();
		expect(std::bit_cast<std::array<uint8_t, sizeof(ps)>>(ps))
		    .to_equal(std::bit_cast<std::array<uint8_t, sizeof(ms)>>(ms));
	}
}

/// @brief N lanes of the mixer K against N Monos, as @ref expect_processor_lanes_equal_mono, lane l fed
/// @p a_for(l, i) and @p b_for(l, i).
template <class K, std::size_t N, class SettingsFor, class AFor, class BFor>
void expect_mixer_lanes_equal_mono(auto& self, SettingsFor settings_for, AFor a_for, BFor b_for, std::size_t block,
                                   std::size_t blocks = 4) {
	fp::FlushToZero ftz;
	Poly<K, N> poly;
	std::array<Mono<K>, N> mono{};
	std::array<std::vector<f32>, N> a{};
	std::array<std::vector<f32>, N> b{};
	std::array<std::vector<f32>, N> out{};
	std::array<std::vector<f32>, N> ref{};
	for (std::size_t l = 0; l < N; ++l) {
		a[l].resize(block * blocks);
		b[l].resize(block * blocks);
		for (std::size_t i = 0; i < a[l].size(); ++i) {
			a[l][i] = a_for(l, i);
			b[l][i] = b_for(l, i);
		}
		out[l].resize(block * blocks);
		ref[l].resize(block * blocks);
	}
	for (std::size_t k = 0; k < blocks; ++k) {
		std::array<fp::Signal, N> as{};
		std::array<fp::Signal, N> bs{};
		std::array<fp::Buffer, N> os{};
		for (std::size_t l = 0; l < N; ++l) {
			poly.configure(l, settings_for(l, k));
			mono[l].configure(settings_for(l, k));
			as[l] = fp::Signal{a[l]}.subspan(k * block, block);
			bs[l] = fp::Signal{b[l]}.subspan(k * block, block);
			os[l] = fp::Buffer{out[l]}.subspan(k * block, block);
			mono[l].render_block(as[l], bs[l], fp::Buffer{ref[l]}.subspan(k * block, block));
		}
		poly.render_block(as, bs, os);
	}
	for (std::size_t l = 0; l < N; ++l) {
		bool same = true;
		for (std::size_t i = 0; i < out[l].size(); ++i) {
			same = same && std::bit_cast<uint32_t>(out[l][i]) == std::bit_cast<uint32_t>(ref[l][i]);
		}
		expect(same).to_be_true();
		const auto ps = poly.state(l);
		const auto ms = mono[l].state();
		expect(std::bit_cast<std::array<uint8_t, sizeof(ps)>>(ps))
		    .to_equal(std::bit_cast<std::array<uint8_t, sizeof(ms)>>(ms));
	}
}

/// @brief As @ref expect_processor_lanes_equal_mono, for a processor with a stereo output.
template <class K, std::size_t N, class SettingsFor, class InputFor>
void expect_stereo_processor_lanes_equal_mono(auto& self, SettingsFor settings_for, InputFor input_for,
                                              std::size_t block, std::size_t blocks = 4) {
	fp::FlushToZero ftz;
	Poly<K, N> poly;
	std::array<Mono<K>, N> mono{};
	std::array<std::vector<f32>, N> in{};
	std::array<StereoOut, N> out{};
	std::array<StereoOut, N> ref{};
	for (std::size_t l = 0; l < N; ++l) {
		in[l].resize(block * blocks);
		for (std::size_t i = 0; i < in[l].size(); ++i) {
			in[l][i] = input_for(l, i);
		}
		out[l] = {std::vector<f32>(block * blocks), std::vector<f32>(block * blocks)};
		ref[l] = {std::vector<f32>(block * blocks), std::vector<f32>(block * blocks)};
	}
	for (std::size_t b = 0; b < blocks; ++b) {
		std::array<fp::Signal, N> is{};
		std::array<fp::Buffer, N> ls{};
		std::array<fp::Buffer, N> rs{};
		for (std::size_t l = 0; l < N; ++l) {
			poly.configure(l, settings_for(l, b));
			mono[l].configure(settings_for(l, b));
			is[l] = fp::Signal{in[l]}.subspan(b * block, block);
			ls[l] = fp::Buffer{out[l].left}.subspan(b * block, block);
			rs[l] = fp::Buffer{out[l].right}.subspan(b * block, block);
			mono[l].render_block(is[l], fp::Buffer{ref[l].left}.subspan(b * block, block),
			                     fp::Buffer{ref[l].right}.subspan(b * block, block));
		}
		poly.render_block(is, ls, rs);
	}
	for (std::size_t l = 0; l < N; ++l) {
		bool same = true;
		for (std::size_t i = 0; i < out[l].left.size(); ++i) {
			same = same && std::bit_cast<uint32_t>(out[l].left[i]) == std::bit_cast<uint32_t>(ref[l].left[i])
			       && std::bit_cast<uint32_t>(out[l].right[i]) == std::bit_cast<uint32_t>(ref[l].right[i]);
		}
		expect(same).to_be_true();
		const auto ps = poly.state(l);
		const auto ms = mono[l].state();
		expect(std::bit_cast<std::array<uint8_t, sizeof(ps)>>(ps))
		    .to_equal(std::bit_cast<std::array<uint8_t, sizeof(ms)>>(ms));
	}
}

/// @brief @p in through the stereo-output processor @p mono, in blocks of @p block.
template <class K>
[[nodiscard]] StereoOut process_stereo(Mono<K>& mono, const std::vector<f32>& in, std::size_t block = 128) {
	StereoOut out{std::vector<f32>(in.size()), std::vector<f32>(in.size())};
	for (std::size_t i = 0; i < in.size(); i += block) {
		const std::size_t n = std::min(block, in.size() - i);
		mono.render_block(fp::Signal{in}.subspan(i, n), fp::Buffer{out.left}.subspan(i, n),
		                  fp::Buffer{out.right}.subspan(i, n));
	}
	return out;
}

} // namespace deluge::dsp::test::macro
