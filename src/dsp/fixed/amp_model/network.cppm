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

export module deluge.dsp.fixed.amp_model:network;

import std.compat;
import :model;

export namespace deluge::dsp::fixed::amp_model {

/// @brief The frames a network renders at a time: always a whole block.
inline constexpr std::size_t kBlockFrames = 128;

/// @brief The alignment of the memory a network is given, and of its input: a cache line, and a quadword.
inline constexpr std::size_t kMemoryAlignment = 32;
inline constexpr std::size_t kInputAlignment = 16;

/// @brief One amp model running: mono in, mono out, in the caller's memory.
/// @details The history (each layer's past inputs) and the weights are separate blocks because they are read
/// differently: on the A9 the history's place decides most of the cost (docs/dev/a9_dsp_performance.md, "Amp model").
/// Off the A9, and wherever its kernels are not assembled, portable loops give the same samples bit for bit.
/// @tparam Channels kLiteChannels or kFullChannels.
template <std::size_t Channels>
class Network {
	static_assert(Channels == kLiteChannels || Channels == kFullChannels);

public:
	/// @return Whether a history may have @p slack: a power of two from one block to eight.
	[[nodiscard]] static constexpr bool valid_slack(std::size_t slack) {
		return std::has_single_bit(slack) && slack >= kBlockFrames && slack <= kSlots * kBlockFrames;
	}
	/// @brief The int16 words of history memory @ref configure needs.
	/// @param slack The frames each history runs on before it is moved back to its start. More takes more memory and
	/// moves less often.
	[[nodiscard]] static constexpr std::size_t history_words(std::size_t slack) {
		std::size_t words = 0;
		for (std::size_t line = 0; line < kLines; ++line) {
			words += kRows * row_words(line_history(line), slack);
		}
		return words;
	}
	/// @return The int16 words of weight memory configure() needs.
	[[nodiscard]] static constexpr std::size_t weight_words() {
		std::size_t words = kOutputTaps * Channels;
		for (const LayerShape& shape : kLayerShapes) {
			words += layer_words(shape.taps);
		}
		return words;
	}

	/// @brief Packs @p model into @p weights and starts from silence. The model is not read again.
	/// @param weights At least weight_words(), aligned to kMemoryAlignment, kept while the network runs.
	/// @param history At least history_words(slack), aligned and kept the same.
	/// @return false, nothing changed, if the memory is too small or misaligned, the slack is not valid_slack(), or
	/// the model holds a shift or a weight count out of range.
	[[nodiscard]] bool configure(const Model<Channels>& model, std::span<int16_t> weights, std::span<int16_t> history,
	                             std::size_t slack);
	/// @brief Back to silence, the model kept.
	void reset();
	/// @brief Renders one block. The network must be configured.
	/// @param in The input, Q15, aligned to kInputAlignment; it may not overlap @p out.
	/// @param out The output, Q15.
	void process(std::span<const int16_t, kBlockFrames> in, std::span<int16_t, kBlockFrames> out);

private:
	static constexpr std::size_t kSlots = 8;
	static constexpr std::size_t kLines = kLayers + 1; ///< Each layer's input, then the head sums.
	/// Lite keeps a row per channel; full keeps a frame's channels together, which is one quadword.
	static constexpr bool kPlanar = Channels == kLiteChannels;
	static constexpr std::size_t kRows = kPlanar ? Channels : 1;
	static constexpr std::size_t kFrameWords = kPlanar ? 1 : Channels;

	/// @brief A signal's recent frames: a block is written at `position`, `reach` older frames before it.
	struct Line {
		int16_t* base = nullptr; ///< Row 0, frame 0
		std::size_t row = 0;     ///< Words from a row to the next
		std::size_t lead = 0;    ///< Words before frame 0, which put every block's start on a quadword
		std::size_t reach = 0;
		std::size_t start = 0;
		std::size_t position = 0;

		[[nodiscard]] int16_t* block() const { return base + (position * kFrameWords); }
		[[nodiscard]] int16_t& at(std::size_t channel, std::ptrdiff_t frame) const {
			const std::size_t offset = kPlanar ? channel * row : channel;
			return block()[(frame * static_cast<std::ptrdiff_t>(kFrameWords)) + static_cast<std::ptrdiff_t>(offset)];
		}
	};

	[[nodiscard]] static constexpr std::size_t line_history(std::size_t line) {
		return line < kLayers ? kLayerShapes[line].history() : kOutputTaps - 1;
	}
	[[nodiscard]] static constexpr std::size_t row_words(std::size_t reach, std::size_t slack) {
		// Up to 7 words of lead, then the frames, to a cache line
		return (((reach + slack + kBlockFrames) * kFrameWords) + (kPlanar ? 7 : 0) + 15) & ~std::size_t{15};
	}

	/// @name Packed weights
	/// The kernels' order, as word offsets into a layer. Lite packs five input rows to 16 words, and full pads nothing.
	/// @{
	static constexpr std::size_t kMix = 2 * (kPlanar ? 4 : Channels);
	static constexpr std::size_t kTaps = kMix + (kPlanar ? 4 : Channels);
	[[nodiscard]] static constexpr std::size_t tap_row(std::size_t row) {
		return kTaps + (kPlanar ? (16 * (row / 5)) + (3 * (row % 5)) : row * Channels);
	}
	[[nodiscard]] static constexpr std::size_t tail(std::size_t taps) {
		return (tap_row(taps * Channels) + 3) & ~std::size_t{3};
	}
	/// What follows the taps: lite has residual, leak, residual bias, head shift; full has leak, head shift, residual
	/// bias, residual, the two scalars in every lane.
	static constexpr std::size_t kSquare = Channels * Channels;
	static constexpr std::size_t kLeak = kPlanar ? kSquare : 0;
	static constexpr std::size_t kHeadShift = kPlanar ? kSquare + 1 + (2 * Channels) : Channels;
	static constexpr std::size_t kResidualBias = kPlanar ? kSquare + 1 : 2 * Channels;
	static constexpr std::size_t kResidual = kPlanar ? 0 : 4 * Channels;
	static constexpr std::size_t kScalarLanes = kPlanar ? 1 : Channels;
	static constexpr std::size_t kTailWords = kPlanar ? kHeadShift + 1 : kResidual + kSquare;
	/// @}
	[[nodiscard]] static constexpr std::size_t layer_words(std::size_t taps) {
		return (tail(taps) + kTailWords + 15) & ~std::size_t{15};
	}

	void render_layers(const int16_t* in);
	void render_output(int16_t* out) const;

	std::array<Line, kLines> lines_{};
	std::array<int16_t*, kLayers> weights_{};
	std::array<int, kLayers> aligns_{};
	int16_t* output_weights_ = nullptr; ///< Lite's a row per channel, full's a row per tap
	std::span<int16_t> history_;
	std::array<int16_t, Channels> input_gain_{};
	int input_shift_ = 0;
	std::array<int32_t, 2> output_bias_shift_{}; ///< The bias, and the shift negated (a left shift, as VRSHL takes it)
	std::size_t slack_ = 0;
};

using LiteNetwork = Network<kLiteChannels>;
using FullNetwork = Network<kFullChannels>;

} // namespace deluge::dsp::fixed::amp_model
