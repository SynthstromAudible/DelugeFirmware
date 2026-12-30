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

// The amp model against its arithmetic written out plainly (Model's own comment), bit for bit: on the host that checks
// the portable loops, and on the A9 (qemu) the assembly. The captures are random weights, so every layer scale, both
// tap counts and saturation are reached without shipping anybody's amp.

#include <cppspec.hpp>

import std.compat;
import deluge.dsp.fixed.amp_model;

#include "support/spec_main.h"

using namespace deluge::dsp::fixed::amp_model;

namespace {

constexpr std::size_t kBlocks = 24; // past the longest history (1,195 frames) and two rounds of eight blocks
constexpr std::size_t kFrames = kBlocks * kBlockFrames;

/// A random capture and the storage its taps view.
template <std::size_t C>
struct Capture {
	Model<C> model;
	std::array<std::vector<int16_t>, kLayers> taps;

	Capture(uint32_t seed, int weight, int bias, int head_shift = 0) {
		std::mt19937 rng{seed};
		const auto draw = [&](int range) {
			return static_cast<int>(rng() % static_cast<uint32_t>((2 * range) + 1)) - range;
		};
		const auto fill = [&](auto& values, int range) {
			for (auto& v : values) {
				v = static_cast<std::remove_reference_t<decltype(v)>>(draw(range));
			}
		};
		fill(model.input_gain, 20000);
		for (std::size_t l = 0; l < kLayers; ++l) {
			auto& layer = model.layers[l];
			taps[l].resize(kLayerShapes[l].taps * C * C);
			fill(taps[l], weight);
			layer.taps = taps[l];
			fill(layer.bias, bias);
			fill(layer.mix, weight);
			for (auto& row : layer.residual) {
				fill(row, weight);
			}
			fill(layer.residual_bias, bias);
			layer.head_shift = head_shift + static_cast<int>(l % 6);
			// Every scale at both tap counts: the 15-tap layers, 14 and 15, get 1 and 2 from an even seed, -1 and 0
			// from an odd
			layer.align = static_cast<int>((l + (seed % 2 == 0 ? 0 : 2)) % 4) - 1;
		}
		for (auto& row : model.output_taps) {
			fill(row, 6000);
		}
		model.output_bias = draw(bias);
	}
};

int16_t sat(int64_t x) {
	return static_cast<int16_t>(std::clamp<int64_t>(x, -32768, 32767));
}
int64_t round_shift(int64_t x, int s) {
	return s == 0 ? x : (x + (int64_t{1} << (s - 1))) >> s;
}
int32_t wrap(int64_t x) {
	return static_cast<int32_t>(static_cast<uint32_t>(static_cast<uint64_t>(x)));
}

std::vector<int16_t> test_input() {
	std::mt19937 rng{7};
	std::vector<int16_t> in(kFrames);
	for (std::size_t n = 0; n < kFrames; ++n) {
		in[n] = n % 700 < 40 ? (n % 2 == 0 ? 32767 : -32768)
		                     : static_cast<int16_t>(static_cast<int>(rng() % 24001) - 12000);
	}
	return in;
}

/// The network a layer at a time over the whole signal, nothing (zeros) before it in any layer.
template <std::size_t C>
std::vector<int16_t> reference(const Model<C>& m, const std::vector<int16_t>& in) {
	using Frame = std::array<int16_t, C>;
	constexpr int S = C == 3 ? 14 : 13;
	std::vector<Frame> x(kFrames), head(kFrames);
	for (std::size_t n = 0; n < kFrames; ++n) {
		for (std::size_t c = 0; c < C; ++c) {
			x[n][c] = sat(round_shift(int64_t{in[n]} * m.input_gain[c], m.input_shift));
		}
	}
	for (std::size_t l = 0; l < kLayers; ++l) {
		const auto& layer = m.layers[l];
		const auto [taps, dilation] = kLayerShapes[l];
		std::vector<Frame> next(kFrames);
		for (std::size_t n = 0; n < kFrames; ++n) {
			Frame z{};
			for (std::size_t o = 0; o < C; ++o) {
				int64_t sum = layer.bias[o] + (int64_t{layer.mix[o]} * in[n]);
				for (std::size_t t = 0; t < taps; ++t) {
					const std::size_t back = (taps - 1 - t) * dilation;
					for (std::size_t i = 0; i < C && back <= n; ++i) {
						sum += int64_t{layer.taps[(((t * C) + i) * C) + o]} * x[n - back][i];
					}
				}
				z[o] = sat(round_shift(wrap(sum), S));
				z[o] = std::max(z[o], sat(round_shift(int64_t{z[o]} * 328, 15)));
				head[n][o] = sat(head[n][o] + round_shift(z[o], layer.head_shift));
			}
			for (std::size_t o = 0; o < C; ++o) {
				int64_t sum = (int64_t{x[n][o]} << (S - layer.align)) + layer.residual_bias[o];
				for (std::size_t i = 0; i < C; ++i) {
					sum += int64_t{layer.residual[i][o]} * z[i];
				}
				next[n][o] = sat(round_shift(wrap(sum), S));
			}
		}
		x = std::move(next);
	}
	std::vector<int16_t> out(kFrames);
	for (std::size_t n = 0; n < kFrames; ++n) {
		int64_t sum = m.output_bias;
		for (std::size_t t = 0; t < kOutputTaps; ++t) {
			const std::size_t back = kOutputTaps - 1 - t;
			for (std::size_t c = 0; c < C && back <= n; ++c) {
				sum += int64_t{m.output_taps[t][c]} * head[n - back][c];
			}
		}
		out[n] = sat(round_shift(wrap(sum), m.output_shift));
	}
	return out;
}

/// Heap memory at the alignment a network asks for.
struct Memory {
	explicit Memory(std::size_t words) : storage(words + 16) {
		void* at = storage.data();
		std::size_t space = storage.size() * sizeof(int16_t);
		span = {static_cast<int16_t*>(std::align(kMemoryAlignment, words * sizeof(int16_t), at, space)), words};
	}
	std::vector<int16_t> storage;
	std::span<int16_t> span;
};

template <std::size_t C>
std::vector<int16_t> render(Network<C>& network, const std::vector<int16_t>& in) {
	std::vector<int16_t> out(kFrames);
	alignas(kInputAlignment) std::array<int16_t, kBlockFrames> block{};
	for (std::size_t n = 0; n < kFrames; n += kBlockFrames) {
		std::copy_n(in.begin() + static_cast<std::ptrdiff_t>(n), kBlockFrames, block.begin());
		network.process(block, std::span{out}.subspan(n).template first<kBlockFrames>());
	}
	return out;
}

/// How many samples differ from the reference, over every slack and again after a reset.
template <std::size_t C>
std::size_t mismatches(const Capture<C>& capture) {
	const std::vector<int16_t> in = test_input();
	const std::vector<int16_t> want = reference(capture.model, in);
	// A capture whose output sits at a rail would match whatever the network did
	const std::set<int16_t> values(want.begin(), want.end());
	std::size_t wrong = values.size() < 500 ? kFrames : 0;
	for (const std::size_t slack : {128, 256, 512, 1024}) {
		Memory weights{Network<C>::weight_words()};
		Memory history{Network<C>::history_words(slack)};
		Network<C> network;
		if (!network.configure(capture.model, weights.span, history.span, slack)) {
			return kFrames;
		}
		for (int run = 0; run < (slack == 256 ? 2 : 1); ++run) {
			network.reset();
			const std::vector<int16_t> got = render(network, in);
			for (std::size_t n = 0; n < kFrames; ++n) {
				wrong += got[n] != want[n] ? 1 : 0;
			}
		}
	}
	return wrong;
}

template <std::size_t C>
bool accepts(const Model<C>& model, std::size_t short_by, std::size_t offset, std::size_t slack) {
	Memory weights{Network<C>::weight_words()};
	Memory history{Network<C>::history_words(1024) + 8};
	Network<C> network;
	return network.configure(model, weights.span.first(weights.span.size() - short_by), history.span.subspan(offset),
	                         slack);
}

} // namespace

// clang-format off
describe amp_model("the amp model", ${
	it("renders the 3-channel network bit for bit", _ {
		expect(mismatches(Capture<3>{1, 3000, 2000000})).to_equal(std::size_t{0});
		expect(mismatches(Capture<3>{2, 3000, 2000000})).to_equal(std::size_t{0});
	});

	it("renders the 8-channel network bit for bit", _ {
		expect(mismatches(Capture<8>{3, 1200, 1000000})).to_equal(std::size_t{0});
		expect(mismatches(Capture<8>{4, 1200, 1000000})).to_equal(std::size_t{0});
	});

	it("saturates and wraps as written with weights at full scale", _ {
		expect(mismatches(Capture<3>{5, 32767, 100000000, 6})).to_equal(std::size_t{0});
		expect(mismatches(Capture<8>{6, 32767, 100000000, 6})).to_equal(std::size_t{0});
	});

	it("refuses memory it cannot run in and shifts its kernels do not have", _ {
		Capture<3> capture{1, 3000, 2000000};
		expect(accepts(capture.model, 0, 0, 1024)).to_equal(true);
		expect(accepts(capture.model, 1, 0, 1024)).to_equal(false);
		expect(accepts(capture.model, 0, 1, 1024)).to_equal(false);
		expect(accepts(capture.model, 0, 0, 384)).to_equal(false);
		expect(accepts(capture.model, 0, 0, 2048)).to_equal(false);
		capture.model.layers[4].align = 3;
		expect(accepts(capture.model, 0, 0, 1024)).to_equal(false);
	});
});
// clang-format on

DELUGE_SPEC(amp_model_spec, amp_model)
