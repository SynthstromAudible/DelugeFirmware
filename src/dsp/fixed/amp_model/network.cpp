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

module deluge.dsp.fixed.amp_model;

import std.compat;
import deluge.base.contract;
import :model;
import :network;

namespace deluge::dsp::fixed::amp_model {

namespace {

/// @brief What a lite layer reads, in the order lite_kernel.s loads it into r0-r12.
struct LiteLayerCall {
	const int16_t* oldest;
	const int16_t* weights;
	std::intptr_t row;
	std::intptr_t next_tap;
	std::intptr_t rewind;
	const int16_t* in;
	int16_t* head;
	int16_t* next;
	const int16_t* newest;
	std::intptr_t next_row;
	std::intptr_t next_rewind;
	std::intptr_t newest_rewind;
	std::intptr_t passes;
};

/// @brief What a full layer reads, in the order full_kernel.s loads it into r0-r9.
struct FullLayerCall {
	const int16_t* oldest;
	const int16_t* weights;
	std::intptr_t unused;
	std::intptr_t next_tap;
	std::intptr_t rewind;
	const int16_t* in;
	int16_t* head;
	int16_t* next;
	const int16_t* newest;
	std::intptr_t passes;
};

} // namespace

#ifdef DELUGE_AMP_MODEL_NEON
extern "C" {
/// The layers of lite_kernel.s and full_kernel.s: 6 taps by align from -1 to 2, 15 taps the same, then the last layer.
extern void (*const kAmpModelLiteLayers[9])(const LiteLayerCall*);
extern void (*const kAmpModelFullLayers[9])(const FullLayerCall*);
void amp_model_lite_output(const int16_t* head, std::intptr_t row, const int16_t* weights, int16_t* out,
                           const int32_t* bias_shift);
void amp_model_full_output(const int16_t* head, const int16_t* weights, int16_t* out, const int32_t* bias_shift);
}
#endif

namespace {

constexpr int16_t kSlope = 328; // 0.01 in Q15
constexpr int16_t kLowest = std::numeric_limits<int16_t>::min();
constexpr int16_t kHighest = std::numeric_limits<int16_t>::max();

/// @brief Stores a 32-bit value as two words, low first.
constexpr void put_word_pair(int16_t* at, int32_t value) {
	at[0] = static_cast<int16_t>(value);
	at[1] = static_cast<int16_t>(value >> 16);
}
[[nodiscard]] bool aligned(const void* at, std::size_t to) {
	return reinterpret_cast<std::uintptr_t>(at) % to == 0;
}

template <std::size_t Channels>
[[nodiscard]] bool in_range(const Model<Channels>& model) {
	for (std::size_t l = 0; l < kLayers; ++l) {
		const auto& layer = model.layers[l];
		if (layer.taps.size() != kLayerShapes[l].taps * Channels * Channels || layer.head_shift < 0
		    || layer.head_shift > 15 || layer.align < -1 || layer.align > 2) {
			return false;
		}
	}
	return model.input_shift >= 1 && model.input_shift <= 30 && model.output_shift >= 0 && model.output_shift <= 31;
}

} // namespace

template <std::size_t Channels>
bool Network<Channels>::configure(const Model<Channels>& model, std::span<int16_t> weights, std::span<int16_t> history,
                                  std::size_t slack) {
	if (!valid_slack(slack) || weights.size() < weight_words() || history.size() < history_words(slack)
	    || !aligned(weights.data(), kMemoryAlignment) || !aligned(history.data(), kMemoryAlignment)
	    || !in_range(model)) {
		return false;
	}

	std::ranges::fill(weights.first(weight_words()), int16_t{0});
	int16_t* at = weights.data();
	for (std::size_t l = 0; l < kLayers; ++l) {
		const auto& layer = model.layers[l];
		const std::size_t taps = kLayerShapes[l].taps;
		weights_[l] = at;
		aligns_[l] = layer.align;
		int16_t* const end = at + tail(taps);
		for (std::size_t c = 0; c < Channels; ++c) {
			put_word_pair(at + (2 * c), layer.bias[c]);
			at[kMix + c] = layer.mix[c];
			put_word_pair(end + kResidualBias + (2 * c), layer.residual_bias[c]);
			std::ranges::copy(layer.residual[c], end + kResidual + (c * Channels));
		}
		for (std::size_t row = 0; row < taps * Channels; ++row) {
			std::ranges::copy(layer.taps.subspan(row * Channels, Channels), at + tap_row(row));
		}
		std::fill_n(end + kLeak, kScalarLanes, kSlope);
		std::fill_n(end + kHeadShift, kScalarLanes, static_cast<int16_t>(-layer.head_shift));
		at += layer_words(taps);
	}
	output_weights_ = at;
	for (std::size_t t = 0; t < kOutputTaps; ++t) {
		for (std::size_t c = 0; c < Channels; ++c) {
			at[kPlanar ? (c * kOutputTaps) + t : (t * Channels) + c] = model.output_taps[t][c];
		}
	}
	input_gain_ = model.input_gain;
	input_shift_ = model.input_shift;
	output_bias_shift_ = {model.output_bias, -model.output_shift};
	history_ = history.first(history_words(slack));
	slack_ = slack;

	// A line is moved back once every `period` blocks. The longest pick first, each the block with the least to move,
	// so that no block moves much more than another.
	std::array<std::size_t, kLines> order{};
	std::ranges::iota(order, std::size_t{0});
	std::ranges::stable_sort(order, std::ranges::greater{}, line_history);
	const std::size_t period = slack / kBlockFrames;
	std::array<std::size_t, kSlots> moved{};
	int16_t* next = history.data();
	for (const std::size_t l : order) {
		const std::size_t reach = line_history(l);
		const auto slot = static_cast<std::size_t>(
		    std::ranges::min_element(moved.begin(), moved.begin() + static_cast<std::ptrdiff_t>(period))
		    - moved.begin());
		moved[slot] += reach;
		const std::size_t row = row_words(reach, slack);
		const std::size_t lead = kPlanar ? (8 - (reach % 8)) % 8 : 0;
		lines_[l] = {.base = next + lead,
		             .row = row,
		             .lead = lead,
		             .reach = reach,
		             .start = reach + (slot * kBlockFrames),
		             .position = 0};
		next += kRows * row;
	}
	reset();
	return true;
}

template <std::size_t Channels>
void Network<Channels>::reset() {
	std::ranges::fill(history_, int16_t{0});
	for (Line& line : lines_) {
		line.position = line.start;
	}
}

template <std::size_t Channels>
void Network<Channels>::process(std::span<const int16_t, kBlockFrames> in, std::span<int16_t, kBlockFrames> out) {
	deluge::contract::audit(slack_ != 0 && aligned(in.data(), kInputAlignment));
	for (Line& line : lines_) {
		if (line.position + kBlockFrames > line.reach + slack_) {
			const std::size_t words = line.lead + (line.reach * kFrameWords);
			for (std::size_t r = 0; r < kRows; ++r) {
				int16_t* const to = line.base - line.lead + (r * line.row);
				std::memmove(to, to + ((line.position - line.reach) * kFrameWords), words * sizeof(int16_t));
			}
			line.position = line.reach;
		}
	}

	// The gain's product and its rounding fit 32 bits for every shift configure() takes.
	const Line& first = lines_[0];
	const int32_t half = int32_t{1} << (input_shift_ - 1);
	for (std::size_t c = 0; c < Channels; ++c) {
		int16_t* const x = &first.at(c, 0);
		const int32_t gain = input_gain_[c];
		for (std::size_t n = 0; n < kBlockFrames; ++n) {
			const int32_t scaled = ((in[n] * gain) + half) >> input_shift_;
			x[n * kFrameWords] = static_cast<int16_t>(std::clamp<int32_t>(scaled, kLowest, kHighest));
		}
	}
	render_layers(in.data());
	render_output(out.data());
	for (Line& line : lines_) {
		line.position += kBlockFrames;
	}
}

#ifdef DELUGE_AMP_MODEL_NEON

template <std::size_t Channels>
void Network<Channels>::render_layers(const int16_t* in) {
	constexpr auto kWord = static_cast<std::intptr_t>(sizeof(int16_t));
	const Line& heads = lines_[kLayers];
	// Lite's head sums, a pass's 16 frames of each channel together, so the layers walk them with one pointer
	constexpr std::size_t kPass = 16;
	alignas(kMemoryAlignment) std::array<int16_t, kPlanar ? kBlockFrames * Channels : 1> passes;
	int16_t* const head = kPlanar ? passes.data() : heads.block();
	std::fill_n(head, kBlockFrames * Channels, int16_t{0});

	for (std::size_t l = 0; l < kLayers; ++l) {
		const Line& line = lines_[l];
		const bool last = l + 1 == kLayers;
		const LayerShape shape = kLayerShapes[l];
		const auto reach = static_cast<std::intptr_t>(line.reach * kFrameWords) * kWord;
		const auto dilation = static_cast<std::intptr_t>(shape.dilation * kFrameWords) * kWord;
		int16_t* const next = last ? nullptr : lines_[l + 1].block();
		const std::size_t variant = last ? 8 : (shape.taps == 6 ? 0 : 4) + static_cast<std::size_t>(aligns_[l] + 1);
		if constexpr (kPlanar) {
			const auto row = static_cast<std::intptr_t>(line.row) * kWord;
			const auto next_row = last ? 0 : static_cast<std::intptr_t>(lines_[l + 1].row) * kWord;
			const LiteLayerCall call{.oldest = line.block() - line.reach,
			                         .weights = weights_[l],
			                         .row = row,
			                         .next_tap = dilation - (2 * row),
			                         .rewind = 32 - (2 * row) - reach,
			                         .in = in,
			                         .head = head,
			                         .next = next,
			                         .newest = line.block(),
			                         .next_row = next_row,
			                         .next_rewind = 16 - (2 * next_row),
			                         .newest_rewind = 16 - (2 * row),
			                         .passes = kBlockFrames / kPass};
			kAmpModelLiteLayers[variant](&call);
		}
		else {
			const FullLayerCall call{.oldest = line.block() - (line.reach * kFrameWords),
			                         .weights = weights_[l],
			                         .unused = 0,
			                         .next_tap = dilation - 32,
			                         .rewind = 32 - reach,
			                         .in = in,
			                         .head = head,
			                         .next = next,
			                         .newest = line.block(),
			                         .passes = kBlockFrames / 4};
			kAmpModelFullLayers[variant](&call);
		}
	}
	if constexpr (kPlanar) {
		for (std::size_t n = 0; n < kBlockFrames; n += kPass) {
			for (std::size_t c = 0; c < Channels; ++c) {
				std::copy_n(head + (n * Channels) + (c * kPass), kPass, &heads.at(c, static_cast<std::ptrdiff_t>(n)));
			}
		}
	}
}

template <std::size_t Channels>
void Network<Channels>::render_output(int16_t* out) const {
	const Line& heads = lines_[kLayers];
	if constexpr (kPlanar) {
		amp_model_lite_output(heads.block() - kOutputTaps, static_cast<std::intptr_t>(heads.row * sizeof(int16_t)),
		                      output_weights_, out, output_bias_shift_.data());
	}
	else {
		amp_model_full_output(heads.block() - (heads.reach * kFrameWords), output_weights_, out,
		                      output_bias_shift_.data());
	}
}

#else

namespace {

[[nodiscard]] constexpr int16_t saturate(int64_t x) {
	return static_cast<int16_t>(std::clamp<int64_t>(x, kLowest, kHighest));
}
/// @brief x >> shift, rounded half up, in 16 bits.
[[nodiscard]] constexpr int16_t narrow(int64_t x, int shift) {
	return saturate((x + ((int64_t{1} << shift) >> 1)) >> shift);
}
/// @brief A 32-bit value from two packed words, low first.
[[nodiscard]] constexpr int32_t word_pair(const int16_t* at) {
	return static_cast<int32_t>(static_cast<uint16_t>(at[0])
	                            | (static_cast<uint32_t>(static_cast<uint16_t>(at[1])) << 16));
}
/// @brief A sum that wraps, as VMLAL's lanes do.
struct WrappingSum {
	uint32_t bits;
	void add(int32_t x) { bits += static_cast<uint32_t>(x); }
	[[nodiscard]] int32_t value() const { return static_cast<int32_t>(bits); }
};

} // namespace

template <std::size_t Channels>
void Network<Channels>::render_layers(const int16_t* in) {
	constexpr int kShift = kSumShift<Channels>;
	const Line& heads = lines_[kLayers];
	for (std::size_t n = 0; n < kBlockFrames; ++n) {
		for (std::size_t c = 0; c < Channels; ++c) {
			heads.at(c, static_cast<std::ptrdiff_t>(n)) = 0;
		}
	}
	for (std::size_t l = 0; l < kLayers; ++l) {
		const Line& line = lines_[l];
		const LayerShape shape = kLayerShapes[l];
		const int16_t* const w = weights_[l];
		const int16_t* const end = w + tail(shape.taps);
		for (std::size_t f = 0; f < kBlockFrames; ++f) {
			const auto n = static_cast<std::ptrdiff_t>(f);
			std::array<int16_t, Channels> z{};
			for (std::size_t out = 0; out < Channels; ++out) {
				WrappingSum sum{static_cast<uint32_t>(word_pair(w + (2 * out)))};
				sum.add(w[kMix + out] * in[f]);
				for (std::size_t t = 0; t < shape.taps; ++t) {
					const auto frame = n - static_cast<std::ptrdiff_t>((shape.taps - 1 - t) * shape.dilation);
					for (std::size_t c = 0; c < Channels; ++c) {
						sum.add(w[tap_row((t * Channels) + c) + out] * line.at(c, frame));
					}
				}
				const int16_t linear = narrow(sum.value(), kShift);
				z[out] = std::max(linear, narrow(linear * end[kLeak], 15));
				int16_t& head = heads.at(out, n);
				head = saturate(head + narrow(z[out], -end[kHeadShift]));
			}
			if (l + 1 == kLayers) {
				continue;
			}
			for (std::size_t out = 0; out < Channels; ++out) {
				WrappingSum sum{static_cast<uint32_t>(word_pair(end + kResidualBias + (2 * out)))};
				sum.add(line.at(out, n) * (int32_t{1} << (kShift - aligns_[l])));
				for (std::size_t c = 0; c < Channels; ++c) {
					sum.add(end[kResidual + (c * Channels) + out] * z[c]);
				}
				lines_[l + 1].at(out, n) = narrow(sum.value(), kShift);
			}
		}
	}
}

template <std::size_t Channels>
void Network<Channels>::render_output(int16_t* out) const {
	const Line& heads = lines_[kLayers];
	for (std::size_t f = 0; f < kBlockFrames; ++f) {
		WrappingSum sum{static_cast<uint32_t>(output_bias_shift_[0])};
		for (std::size_t t = 0; t < kOutputTaps; ++t) {
			for (std::size_t c = 0; c < Channels; ++c) {
				const int16_t weight = output_weights_[kPlanar ? (c * kOutputTaps) + t : (t * Channels) + c];
				sum.add(
				    weight
				    * heads.at(c, static_cast<std::ptrdiff_t>(f + t) - static_cast<std::ptrdiff_t>(kOutputTaps - 1)));
			}
		}
		out[f] = narrow(sum.value(), -output_bias_shift_[1]);
	}
}

#endif

template class Network<kLiteChannels>;
template class Network<kFullChannels>;

} // namespace deluge::dsp::fixed::amp_model
