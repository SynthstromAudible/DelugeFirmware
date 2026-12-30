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

export module deluge.dsp.fixed.amp_model:model;

import std.compat;

export namespace deluge::dsp::fixed::amp_model {

/// @brief One dilated convolution's reach: @ref taps inputs, @ref dilation frames apart.
struct LayerShape {
	uint32_t taps;
	uint32_t dilation;
	/// @return The frames before the current one that the layer reads.
	[[nodiscard]] constexpr uint32_t history() const { return (taps - 1) * dilation; }
};

/// @brief The A2 network's layers, first to last, the same in both sizes: a stack of seven widening dilations twice,
/// two layers of 15 taps, and the stack again.
inline constexpr std::array<LayerShape, 23> kLayerShapes = [] {
	constexpr std::array<uint32_t, 7> kStack{1, 3, 7, 17, 41, 101, 239};
	std::array<LayerShape, 23> shapes{};
	for (std::size_t i = 0; i < kStack.size(); ++i) {
		for (const std::size_t first : {0, 7, 16}) {
			shapes[first + i] = {.taps = 6, .dilation = kStack[i]};
		}
	}
	shapes[14] = {.taps = 15, .dilation = 1};
	shapes[15] = {.taps = 15, .dilation = 13};
	return shapes;
}();
inline constexpr std::size_t kLayers = kLayerShapes.size();

/// @brief The taps of the filter that turns the head sums into the output.
inline constexpr std::size_t kOutputTaps = 16;

/// @brief The channels of the two sizes.
inline constexpr std::size_t kLiteChannels = 3;
inline constexpr std::size_t kFullChannels = 8;

/// @brief The right shift of every layer's sums: a weight's fraction bits, for weights whose signals share a scale.
/// @details One shift for the whole network, so the kernels have it as an immediate.
template <std::size_t Channels>
inline constexpr int kSumShift = Channels == kLiteChannels ? 14 : 13;

/// @brief A capture in the kernels' fixed point.
/// @details Samples and weights are int16 and every signal has a power-of-two scale of its own. With round(x >> s)
/// rounding half up, sat to 16 bits and S = kSumShift, layer l computes, from its input x and the model input u:
///
///     z    = sat(round((bias + mix * u + sum(taps * x)) >> S))
///     z    = max(z, round(z * 328 >> 15))                          the leaky ReLU, slope 0.01
///     head = sat(head + round(z >> head_shift))
///     x'   = sat(round(((x << (S - align)) + residual_bias + sum(residual * z)) >> S))
///
/// The sums are int32 and wrap: whoever quantises a capture keeps them in range. The first x is
/// sat(round(u * input_gain >> input_shift)), and the output sat(round((output_bias + sum(output_taps * head)) >>
/// output_shift)). The last layer's x' is not computed.
template <std::size_t Channels>
struct Model {
	struct Layer {
		/// The convolution's weights, [tap][in][out], the oldest tap first: the shape's taps * Channels * Channels.
		std::span<const int16_t> taps;
		std::array<int32_t, Channels> bias{};
		std::array<int16_t, Channels> mix{};
		std::array<std::array<int16_t, Channels>, Channels> residual{}; ///< [in][out]
		std::array<int32_t, Channels> residual_bias{};
		int head_shift = 0; ///< 0 to 15
		int align = 0;      ///< The next layer's input scale over this one's, in bits: -1 to 2
	};

	std::array<int16_t, Channels> input_gain{};
	int input_shift = 15; ///< 1 to 30
	std::array<Layer, kLayers> layers{};
	std::array<std::array<int16_t, Channels>, kOutputTaps> output_taps{}; ///< The oldest tap first
	int32_t output_bias = 0;
	int output_shift = 15; ///< 0 to 31
};

} // namespace deluge::dsp::fixed::amp_model
