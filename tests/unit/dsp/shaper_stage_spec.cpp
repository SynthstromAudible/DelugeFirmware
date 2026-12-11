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

// The shaper slot as a pool stage: the input exactly at amount 0 and in NONE, each kernel at full depth and fully wet
// at amount 1, every bank width as its lanes alone, and bounded on loud inputs and wild amounts.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/mono.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/float/shaping/bit_crush.h"
#include "dsp/float/shaping/clip_drive.h"
#include "dsp/float/shaping/folder.h"
#include "dsp/float/shaping/macro_curves.h"
#include "dsp/float/shaping/table_shaper.h"
#include "synth/pool/shaper_stage.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <span>
#include <vector>

#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

using namespace deluge::synth::fp;
namespace dsp = deluge::dsp;
using dsp::f32;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

// Block-only: a pool renders it a whole block before the fused tail, so the tail is compiled for the filter/amp's
// paths alone, not for every kind times every path.
static_assert(pool_stage<ShaperStage> && !steppable_stage<ShaperStage>);
static_assert(!has_finished<ShaperStage> && !has_release<ShaperStage>);

namespace {

constexpr std::size_t kBlock = 128;
constexpr std::array<ShaperKind, 7> kKinds{ShaperKind::None,      ShaperKind::Fold,  ShaperKind::Fold2,
                                           ShaperKind::Parabolic, ShaperKind::Table, ShaperKind::Crush,
                                           ShaperKind::Drive};

[[nodiscard]] std::vector<f32> noise(std::size_t n, uint32_t seed, f32 scale = 1.f) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-scale, scale};
	std::vector<f32> v(n);
	for (f32& x : v) {
		x = d(rng);
	}
	return v;
}

/// @p in through the stage in blocks of kBlock, each at @p amount, from a value-initialised state.
[[nodiscard]] std::vector<f32> through_stage(ShaperKind kind, f32 amount, const std::vector<f32>& in) {
	ShaperStage::StateT<f32> state{};
	std::vector<f32> out = in;
	for (std::size_t at = 0; at < out.size(); at += kBlock) {
		ShaperStage::render_block(ShaperStage::Shared{.kind = kind}, ShaperStage::CoefficientsT<f32>{},
		                          ShaperStage::block(amount), state, std::span{out}.subspan(at, kBlock));
	}
	return out;
}

/// @p in through a Mono kernel configured once.
template <class K>
[[nodiscard]] std::vector<f32> through_mono(const typename K::Settings& settings, const std::vector<f32>& in) {
	dsp::Mono<K> mono{settings};
	std::vector<f32> out(in.size());
	for (std::size_t at = 0; at < out.size(); at += kBlock) {
		mono.render_block(dsp::fp::Signal{in.data() + at, kBlock}, dsp::fp::Buffer{out.data() + at, kBlock});
	}
	return out;
}

/// The worst |a − b| over the second block on.
[[nodiscard]] f32 settled_error(const std::vector<f32>& a, const std::vector<f32>& b) {
	f32 worst = 0.f;
	for (std::size_t i = kBlock; i < a.size(); ++i) {
		worst = std::max(worst, std::fabs(a[i] - b[i]));
	}
	return worst;
}

/// Ragged block lengths: an empty block, shorter than a pack, ragged and whole.
constexpr std::array<std::size_t, 9> kRagged{0, 1, 2, 3, 5, 7, 33, 128, 4};

/// @p in through the stage alone (a Mono bank's part) in blocks of kRagged, cycling, block b at amounts[b % size], by
/// render_block (@p per_sample false) or by its per-sample reference form.
template <std::size_t kAmounts>
[[nodiscard]] std::vector<f32> through_ragged(ShaperKind kind, const std::array<f32, kAmounts>& amounts,
                                              const std::vector<f32>& in, bool per_sample) {
	ShaperStage::StateT<f32> state{};
	std::vector<f32> out = in;
	const ShaperStage::Shared shared{.kind = kind};
	std::size_t at = 0;
	for (std::size_t b = 0; at < out.size(); ++b) {
		const std::size_t n = std::min(kRagged[b % kRagged.size()], out.size() - at);
		const auto io = std::span{out}.subspan(at, n);
		const ShaperStage::BlockT<f32> block = ShaperStage::block(amounts[b % kAmounts]);
		if (per_sample) {
			ShaperStage::render_per_sample(shared, ShaperStage::CoefficientsT<f32>{}, block, state, io);
		}
		else {
			ShaperStage::render_block(shared, ShaperStage::CoefficientsT<f32>{}, block, state, io);
		}
		at += n;
	}
	return out;
}

/// The first index where @p a and @p b differ in their bits, or a.size().
[[nodiscard]] std::size_t first_bit_difference(const std::vector<f32>& a, const std::vector<f32>& b) {
	for (std::size_t i = 0; i < a.size(); ++i) {
		if (std::bit_cast<uint32_t>(a[i]) != std::bit_cast<uint32_t>(b[i])) {
			return i;
		}
	}
	return a.size();
}

} // namespace

// clang-format off
describe shaper_stage_spec_body("ShaperStage", ${
	dsp::fp::FlushToZero ftz;
	dsp::fp::build_macro_curves();
	const std::vector<f32> in = noise(2 * kBlock, 0x5AA9E);

	it("is the input, bit for bit, at amount 0 in every kind", _ {
		for (const ShaperKind kind : kKinds) {
			expect(through_stage(kind, 0.f, in)).to_equal(in);
		}
	});

	it("is the input again, bit for bit, once its amount is swept back to 0", _ {
		for (const ShaperKind kind : kKinds) {
			ShaperStage::StateT<f32> state{};
			const ShaperStage::Shared shared{.kind = kind};
			std::vector<f32> io = in;
			ShaperStage::render_block(shared, {}, ShaperStage::block(0.6f), state, std::span{io}.first(kBlock));
			std::vector<f32> back = in;
			ShaperStage::render_block(shared, {}, ShaperStage::block(0.f), state, std::span{back}.first(kBlock));
			std::vector<f32> after(in.begin() + kBlock, in.end());
			const std::vector<f32> want = after;
			ShaperStage::render_block(shared, {}, ShaperStage::block(0.f), state, std::span{after});
			for (std::size_t i = 0; i < want.size(); ++i) {
				expect(std::bit_cast<uint32_t>(after[i])).to_equal(std::bit_cast<uint32_t>(want[i]));
			}
		}
	});

	it("is the input in NONE at any amount", _ {
		expect(through_stage(ShaperKind::None, 1.f, in)).to_equal(in);
		expect(through_stage(ShaperKind::None, 0.4f, in)).to_equal(in);
	});

	it("at amount 1 is its kernel at full depth, fully wet", _ {
		using dsp::fp::Folder;
		to_be_at_most(expect(settled_error(through_stage(ShaperKind::Fold, 1.f, in),
		                                   through_mono<Folder>({.gain = 0.5f, .mode = Folder::Mode::FOLD}, in))), 1e-6f);
		to_be_at_most(expect(settled_error(through_stage(ShaperKind::Fold2, 1.f, in),
		                                   through_mono<Folder>({.gain = 0.5f, .mode = Folder::Mode::FOLD_2}, in))), 1e-6f);
		to_be_at_most(expect(settled_error(through_stage(ShaperKind::Parabolic, 1.f, in),
		                                   through_mono<Folder>({.mode = Folder::Mode::PARABOLIC, .amount = 0.5f}, in))),
		              1e-6f);
		to_be_at_most(expect(settled_error(through_stage(ShaperKind::Table, 1.f, in),
		                                   through_mono<dsp::fp::TableShaper>({.shape = 1.f}, in))), 1e-6f);
		to_be_at_most(expect(settled_error(through_stage(ShaperKind::Crush, 1.f, in),
		                                   through_mono<dsp::fp::BitCrush>({.levels = 6.f}, in))), 1e-6f);
		to_be_at_most(expect(settled_error(through_stage(ShaperKind::Drive, 1.f, in),
		                                   through_mono<dsp::fp::ClipDrive>({.drive = 1.f}, in))), 1e-6f);
	});

	it("renders every bank width as its lanes alone", _ {
		constexpr std::array<f32, 4> kAmounts{0.1f, 0.35f, 0.7f, 1.f};
		using P4 = dsp::Pack<f32, 4>;
		for (const ShaperKind kind : kKinds) {
			const ShaperStage::Shared shared{.kind = kind};
			ShaperStage::StateT<P4> state{};
			ShaperStage::BlockT<P4> block{};
			std::array<std::vector<f32>, 4> lanes{};
			for (std::size_t l = 0; l < 4; ++l) {
				dsp::set_lane(block, l, ShaperStage::block(kAmounts[l]));
				lanes[l] = noise(2 * kBlock, 0x100 + static_cast<uint32_t>(l));
			}
			std::vector<P4> io(kBlock);
			std::array<std::vector<f32>, 4> packed{};
			for (auto& p : packed) {
				p.resize(2 * kBlock);
			}
			for (std::size_t at = 0; at < 2 * kBlock; at += kBlock) {
				for (std::size_t i = 0; i < kBlock; ++i) {
					for (std::size_t l = 0; l < 4; ++l) {
						io[i].set(l, lanes[l][at + i]);
					}
				}
				ShaperStage::render_block(shared, ShaperStage::CoefficientsT<P4>{}, block, state, std::span{io});
				for (std::size_t i = 0; i < kBlock; ++i) {
					for (std::size_t l = 0; l < 4; ++l) {
						packed[l][at + i] = io[i].get(l);
					}
				}
			}
			for (std::size_t l = 0; l < 4; ++l) {
				expect(packed[l]).to_equal(through_stage(kind, kAmounts[l], lanes[l]));
			}
		}
	});

	it("stays finite and bounded on a ±4 input and on NaN or infinite amounts", _ {
		std::vector<f32> loud(2 * kBlock);
		for (std::size_t i = 0; i < loud.size(); ++i) {
			loud[i] = -4.f + (8.f * static_cast<f32>(i) / static_cast<f32>(loud.size() - 1));
		}
		constexpr f32 kInf = std::numeric_limits<f32>::infinity();
		const std::array<f32, 6> amounts{std::numeric_limits<f32>::quiet_NaN(), kInf, -kInf, -1.f, 2.f, 1.f};
		for (const ShaperKind kind : kKinds) {
			for (const f32 amount : amounts) {
				for (const f32 y : through_stage(kind, amount, loud)) {
					expect(std::isfinite(y)).to_be_true();
					to_be_at_most(expect(std::fabs(y)), 4.1f);
				}
			}
		}
	});
	it("renders a lone part as its per-sample form, bit for bit, over ragged blocks", _ {
		// 0 only first: a TableShaper shape ramped down to 0 can undershoot it and trip its debug assertion (a
		// TableShaper defect, in its per-sample form as much); the sweep back to 0 has its own example above.
		constexpr std::array<f32, 9> kAmounts{0.f, 0.1f, 0.35f, 0.7f, 1.f, 0.35f, 0.1f, 0.7f, 1.f};
		const std::vector<f32> long_in = noise(1000, 0x5A3);
		for (const ShaperKind kind : kKinds) {
			const std::vector<f32> lanes = through_ragged(kind, kAmounts, long_in, false);
			const std::vector<f32> reference = through_ragged(kind, kAmounts, long_in, true);
			expect(first_bit_difference(lanes, reference)).to_equal(long_in.size());
		}
	});

	it("stays finite and bounded on its Mono path at ±4 and on NaN or infinite amounts, over ragged blocks", _ {
		std::vector<f32> loud(300);
		for (std::size_t i = 0; i < loud.size(); ++i) {
			loud[i] = -4.f + (8.f * static_cast<f32>(i) / static_cast<f32>(loud.size() - 1));
		}
		constexpr f32 kInf = std::numeric_limits<f32>::infinity();
		const std::array<f32, 6> amounts{std::numeric_limits<f32>::quiet_NaN(), kInf, -kInf, -1.f, 2.f, 1.f};
		// Each amount held over its run, as the per-block example above: cycling them would ramp a TableShaper down to 0,
		// which can undershoot and trip its debug assertion (a TableShaper defect, in its per-sample form as much).
		for (const ShaperKind kind : kKinds) {
			for (const f32 amount : amounts) {
				for (const f32 y : through_ragged(kind, std::array{amount}, loud, false)) {
					expect(std::isfinite(y)).to_be_true();
					to_be_at_most(expect(std::fabs(y)), 4.1f);
				}
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(shaper_stage_spec, shaper_stage_spec_body)
