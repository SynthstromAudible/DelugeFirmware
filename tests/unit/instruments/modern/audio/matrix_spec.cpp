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

// The modern matrix's compiler and evaluator: the one rule in each param's space, depth cables, scopes, clamps,
// uncabled params untouched, and every refusal.

#include "plugin/types/mod_space.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.vector;
import deluge.instruments.modern.audio.matrix;

namespace {

using deluge::dsp::f32;
namespace matrix = deluge::instruments::modern::audio::matrix;
using matrix::Cable;
using matrix::CompileError;
using matrix::ModScope;
using matrix::ModSpace;
using matrix::Polarity;
using matrix::Source;

// A layer: transpose (plain), cutoff (octaves), level (a root), and a layer-wide rate (octaves)
constexpr uint16_t kTranspose = 3;
constexpr uint16_t kCutoff = 12;
constexpr uint16_t kLevel = 0x100;
constexpr uint16_t kRate = 0x116;
const std::array<matrix::Destination, 4> kDests{{
    {.id = kTranspose, .space = {.kind = ModSpace::Linear, .min = -48.f, .max = 48.f}, .scope = ModScope::Part},
    {.id = kCutoff, .space = {.kind = ModSpace::Log, .min = 20.f, .max = 20000.f}, .scope = ModScope::Part},
    {.id = kLevel, .space = {.kind = ModSpace::Level, .min = 0.f, .max = 1.f}, .scope = ModScope::Part},
    {.id = kRate, .space = {.kind = ModSpace::Log, .min = 0.01f, .max = 50.f}, .scope = ModScope::Layer},
}};
const std::array<f32, 4> kBases{0.f, 1000.f, 0.25f, 2.f};
const matrix::ModulatorScopes kLfoScopes{.lfos = {ModScope::Layer, ModScope::Part, ModScope::Layer, ModScope::Part},
                                         .envs = {ModScope::Part, ModScope::Layer, ModScope::Part, ModScope::Part}};

struct Run {
	CompileError error = CompileError::None;
	std::array<f32, 4> values{};
};

/// Compiles @p cables and evaluates @p scope with @p sources and @p depths.
Run run(const std::vector<Cable>& cables, const matrix::Sources& sources, const std::array<f32, 16>& depths,
        ModScope scope = ModScope::Part) {
	Run r;
	matrix::Program program;
	r.error = matrix::compile(cables, kDests, kLfoScopes, program);
	r.values = kBases;
	matrix::evaluate(program, scope, sources, depths, kBases, r.values);
	return r;
}

matrix::Sources sources_with(Source s, f32 v) {
	matrix::Sources out{};
	out[static_cast<std::size_t>(s)] = v;
	return out;
}
std::array<f32, 16> depth_at(std::size_t slot, f32 d) {
	std::array<f32, 16> out{};
	out[slot] = d;
	return out;
}

} // namespace

namespace {
/// One cable onto a SCALE destination: its source, its depth, the source's value, its curve, its polarity.
struct ScaleCable {
	Source source;
	f32 depth;
	f32 value;
	f32 curve = 0.f;
	Polarity polarity = Polarity::AsIs;
};
/// A SCALE destination (0 to 1) at @p base with @p cables, each on its own slot.
f32 eval_scale(f32 base, std::vector<ScaleCable> cables) {
	const std::array<matrix::Destination, 1> dests{
	    {{.id = 0x11A, .space = {.kind = ModSpace::Scale, .min = 0.f, .max = 1.f}, .scope = ModScope::Part}}};
	std::vector<Cable> cs;
	matrix::Sources sources{};
	std::array<f32, 16> depths{};
	for (std::size_t k = 0; k < cables.size(); ++k) {
		const ScaleCable& c = cables[k];
		cs.push_back({.source = c.source,
		              .target = 0x11A,
		              .slot = static_cast<uint8_t>(k),
		              .polarity = c.polarity,
		              .curve = c.curve});
		sources[static_cast<std::size_t>(c.source)] = c.value;
		depths[k] = c.depth;
	}
	matrix::Program program;
	if (matrix::compile(cs, dests, kLfoScopes, program) != CompileError::None) {
		return -1.f; // no factor gives it: a refusal fails the spec
	}
	const std::array<f32, 1> bases{base};
	std::array<f32, 1> values{base};
	matrix::evaluate(program, ModScope::Part, sources, depths, bases, values);
	return values[0];
}
} // namespace

// clang-format off
describe matrix_spec_body("modern matrix", ${
	it("writes no destination it has no cable for: the caller's bases stand, exactly", _ {
		const Run r = run({}, sources_with(Source::Velocity, 1.f), depth_at(0, 1.f));
		expect(r.error).to_equal(CompileError::None);
		for (std::size_t d = 0; d < 3; ++d) {
			expect(r.values[d]).to_equal(kBases[d]);
		}
	});
	it("adds depth × span × source in each destination's space", _ {
		const matrix::Sources s = sources_with(Source::Note, 0.5f);
		// Plain: 96 semitones of span, a quarter of it times a half
		Run r = run({{.source = Source::Note, .target = kTranspose, .slot = 0}}, s, depth_at(0, 0.25f));
		expect(r.values[0]).to_equal(12.f);
		// Octaves: cutoff's span is log2(1000) octaves; a cable reaching one octave doubles it
		const f32 octave = 1.f / (matrix::log2(20000.f) - matrix::log2(20.f));
		r = run({{.source = Source::Note, .target = kCutoff, .slot = 0}}, sources_with(Source::Note, 1.f), depth_at(0, octave));
		expect(r.values[1]).to_be_within(2000.f * 1e-5f).of(2000.f);
		// A level's root: 0.25 is 0.5 in the space; +0.25 makes 0.75, squared
		r = run({{.source = Source::Note, .target = kLevel, .slot = 0}}, s, depth_at(0, 0.5f));
		expect(r.values[2]).to_equal(0.75f * 0.75f);
	});
	it("sums two cables on one destination", _ {
		matrix::Sources s{};
		s[static_cast<std::size_t>(Source::Note)] = 0.5f;
		s[static_cast<std::size_t>(Source::Random)] = -0.25f;
		std::array<f32, 16> depths{};
		depths[0] = 0.25f;
		depths[1] = 0.5f;
		const Run r = run({{.source = Source::Note, .target = kTranspose, .slot = 0},
		                   {.source = Source::Random, .target = kTranspose, .slot = 1}},
		                  s, depths);
		expect(r.values[0]).to_equal(12.f - 12.f);
	});
	it("clamps to the destination's range", _ {
		const Run r = run({{.source = Source::Note, .target = kTranspose, .slot = 0}}, sources_with(Source::Note, 1.f),
		                  depth_at(0, 1.f));
		expect(r.values[0]).to_equal(48.f);
	});
	it("lets a depth cable scale another cable, clamping the depth it makes", _ {
		matrix::Sources s{};
		s[static_cast<std::size_t>(Source::Note)] = 1.f;
		s[static_cast<std::size_t>(Source::Macro1)] = 0.5f;
		std::array<f32, 16> depths{};
		depths[1] = 0.5f; // the depth cable's own depth
		const std::vector<Cable> cables{{.source = Source::Note, .target = kTranspose, .slot = 0},
		                                {.source = Source::Macro1, .to_depth = true, .target = 0, .slot = 1}};
		Run r = run(cables, s, depths); // slot 0 starts at 0: the macro gives it 0.25
		expect(r.values[0]).to_equal(0.25f * 96.f);
		depths[0] = 0.9f;
		r = run(cables, s, depths); // 0.9 + 0.25 clamps to 1
		expect(r.values[0]).to_equal(48.f);
	});
	it("evaluates the layer's destinations in the layer pass only", _ {
		const std::vector<Cable> cables{{.source = Source::Macro1, .target = kRate, .slot = 0},
		                                {.source = Source::Note, .target = kTranspose, .slot = 1}};
		matrix::Sources s{};
		s[static_cast<std::size_t>(Source::Macro1)] = 1.f;
		s[static_cast<std::size_t>(Source::Note)] = 1.f;
		std::array<f32, 16> depths{};
		depths[0] = 1.f / (matrix::log2(50.f) - matrix::log2(0.01f)); // an octave
		depths[1] = 0.125f;
		const Run layer = run(cables, s, depths, ModScope::Layer);
		expect(layer.values[3]).to_be_within(4.f * 1e-5f).of(4.f);
		expect(layer.values[0]).to_equal(kBases[0]); // a part destination, untouched by the layer pass
		const Run part = run(cables, s, depths, ModScope::Part);
		expect(part.values[0]).to_equal(12.f);
		expect(part.values[3]).to_equal(kBases[3]);
	});
	it("pools a plain per-note ENV 1 cable on the pool's gain at depth 1, not a shaped one, and reports its depth", _ {
		const std::array<matrix::Destination, 2> dests{{
		    {.id = 0x11A, .space = {.kind = ModSpace::Scale, .min = 0.f, .max = 1.f}, .scope = ModScope::Part, .pool_gain = true},
		    {.id = kCutoff, .space = {.kind = ModSpace::Log, .min = 20.f, .max = 20000.f}, .scope = ModScope::Part},
		}};
		const auto pooled = [&](Cable env1) {
			matrix::Program p;
			const std::vector<Cable> cables{{.source = Source::Velocity, .target = 0x11A, .slot = 0}, env1};
			std::ignore = matrix::compile(cables, dests, kLfoScopes, p);
			return static_cast<int>(p.pooled);
		};
		const Cable plain{.source = Source::Env1, .target = 0x11A, .slot = 5};
		expect(pooled(plain)).to_equal(1); // after the velocity cable in the part pass
		Cable inverted = plain;
		inverted.invert = true;
		expect(pooled(inverted)).to_equal(-1);
		Cable curved = plain;
		curved.curve = 0.2f;
		expect(pooled(curved)).to_equal(-1);
		Cable bipolar = plain;
		bipolar.polarity = Polarity::Bipolar;
		expect(pooled(bipolar)).to_equal(-1);
		// Left out of the product, its depth reported
		matrix::Program p;
		const std::vector<Cable> cables{plain};
		std::ignore = matrix::compile(cables, dests, kLfoScopes, p);
		matrix::Sources s{};
		s[static_cast<std::size_t>(Source::Env1)] = 0.25f;
		std::array<f32, 16> depths{};
		depths[5] = 0.75f;
		const std::array<f32, 2> bases{0.5f, 1000.f};
		std::array<f32, 2> values = bases;
		f32 depth = -1.f;
		matrix::evaluate(p, ModScope::Part, s, depths, bases, values, &depth);
		expect(values[0]).to_equal(0.5f * ((0.75f * 0.25f) + (1.f - 0.75f))); // below 1, the evaluator's
		expect(depth).to_equal(0.75f);
		depths[5] = 1.f;
		values = bases;
		matrix::evaluate(p, ModScope::Part, s, depths, bases, values, &depth);
		expect(values[0]).to_equal(0.5f); // at 1, the pool's: left out
		expect(depth).to_equal(1.f);
		expect(p.pooled_alone).to_equal(true);
		expect(static_cast<int>(p.gain_envs)).to_equal(0);
		// An ENV 2 cable on the gain is the evaluator's, and names its envelope
		matrix::Program q;
		const std::vector<Cable> two{{.source = Source::Env2, .target = 0x11A, .slot = 1}};
		std::ignore = matrix::compile(two, dests, kLfoScopes, q);
		expect(static_cast<int>(q.gain_envs)).to_equal(2);
	});

	it("evaluates four parts as four scalar evaluations, bit for bit", _ {
		using P4 = deluge::dsp::Pack<f32, 4>;
		const std::array<matrix::Destination, 5> dests{{
		    {.id = kTranspose, .space = {.kind = ModSpace::Linear, .min = -48.f, .max = 48.f}, .scope = ModScope::Part},
		    {.id = kCutoff, .space = {.kind = ModSpace::Log, .min = 20.f, .max = 20000.f}, .scope = ModScope::Part},
		    {.id = kLevel, .space = {.kind = ModSpace::Level, .min = 0.f, .max = 1.f}, .scope = ModScope::Part},
		    {.id = 0x11A, .space = {.kind = ModSpace::Scale, .min = 0.f, .max = 1.f}, .scope = ModScope::Part, .pool_gain = true},
		    {.id = kRate, .space = {.kind = ModSpace::Log, .min = 0.01f, .max = 50.f}, .scope = ModScope::Layer},
		}};
		const std::vector<Cable> cables{
		    {.source = Source::Note, .target = kTranspose, .slot = 0},
		    {.source = Source::Velocity, .target = kCutoff, .slot = 1, .polarity = Polarity::Bipolar, .curve = 0.3f},
		    {.source = Source::MpeZ, .target = kLevel, .slot = 2, .invert = true},
		    {.source = Source::Velocity, .target = 0x11A, .slot = 3, .curve = 0.5f},
		    {.source = Source::Env1, .target = 0x11A, .slot = 15},
		    {.source = Source::Random, .to_depth = true, .target = 15, .slot = 4},
		    {.source = Source::Lfo2, .target = kCutoff, .slot = 5, .polarity = Polarity::Unipolar, .curve = -0.4f},
		};
		matrix::Program p;
		expect(static_cast<int>(matrix::compile(cables, dests, kLfoScopes, p))).to_equal(0);
		const std::array<f32, 5> bases{0.f, 1000.f, 0.25f, 1.f, 2.f};
		std::size_t differ = 0;
		for (int round = 0; round < 50; ++round) {
			std::array<f32, 16> depths{};
			for (std::size_t k = 0; k < 16; ++k) {
				depths[k] = (static_cast<f32>((round * 7 + static_cast<int>(k) * 3) % 21) / 10.f) - 1.f;
			}
			depths[15] = round % 2 == 0 ? 1.f : 0.5f; // the pool's cable at depth 1 and below
			depths[4] = round % 3 == 0 ? 0.f : 0.2f;  // a part source onto its slot: lanes differ
			matrix::SourcesT<P4> lanes{};
			std::array<matrix::Sources, 4> each{};
			for (std::size_t k = 0; k < 4; ++k) {
				for (std::size_t s = 0; s < matrix::kSourceCount; ++s) {
					const f32 v = std::sin(static_cast<f32>((round * 13) + (static_cast<int>(k) * 5) + static_cast<int>(s)));
					each[k][s] = matrix::native_bipolar(static_cast<Source>(s)) ? v : (v * 0.5f) + 0.5f;
					lanes[s].set(k, each[k][s]);
				}
			}
			std::array<P4, 5> values{};
			for (std::size_t d = 0; d < 5; ++d) {
				values[d] = P4{bases[d]};
			}
			P4 pooled{};
			matrix::evaluate_lanes<P4>(p, ModScope::Part, lanes, depths, bases, values, &pooled);
			for (std::size_t k = 0; k < 4; ++k) {
				std::array<f32, 5> one = bases;
				f32 pooled_one = 0.f;
				matrix::evaluate(p, ModScope::Part, each[k], depths, bases, one, &pooled_one);
				for (std::size_t d = 0; d < 5; ++d) {
					differ += std::bit_cast<uint32_t>(values[d].get(k)) != std::bit_cast<uint32_t>(one[d]) ? 1 : 0;
				}
				differ += std::bit_cast<uint32_t>(pooled.get(k)) != std::bit_cast<uint32_t>(pooled_one) ? 1 : 0;
			}
		}
		expect(differ).to_equal(std::size_t{0});
	});

	it("refuses what it cannot compile", _ {
		const auto error = [](std::vector<Cable> cables) {
			matrix::Program p;
			return static_cast<int>(matrix::compile(cables, kDests, kLfoScopes, p));
		};
		expect(error({{.source = Source::Note, .target = 99, .slot = 0}})).to_equal(static_cast<int>(CompileError::UnknownTarget));
		expect(error({{.source = Source::Note, .target = kCutoff, .slot = 16}})).to_equal(static_cast<int>(CompileError::SlotRange));
		expect(error({{.source = Source::Note, .target = kCutoff, .slot = 2}, {.source = Source::Note, .target = kLevel, .slot = 2}}))
		    .to_equal(static_cast<int>(CompileError::SlotTwice));
		expect(error({{.source = Source::Note, .target = kCutoff, .slot = 0},
		              {.source = Source::Macro1, .to_depth = true, .target = 0, .slot = 1},
		              {.source = Source::Macro2, .to_depth = true, .target = 1, .slot = 2}}))
		    .to_equal(static_cast<int>(CompileError::DepthOnDepth));
		expect(error({{.source = Source::Macro1, .to_depth = true, .target = 5, .slot = 1}})).to_equal(static_cast<int>(CompileError::UnknownTarget));
		expect(error({{.source = Source::Velocity, .target = kRate, .slot = 0}})).to_equal(static_cast<int>(CompileError::PartSourceOnLayer));
		expect(error({{.source = Source::Lfo2, .target = kRate, .slot = 0}})).to_equal(static_cast<int>(CompileError::PartSourceOnLayer));
		expect(error({{.source = Source::Lfo1, .target = kRate, .slot = 0}})).to_equal(static_cast<int>(CompileError::None));
		// A per-note envelope is the note's: refused on a layer destination; a layer-wide one is not
		expect(error({{.source = Source::Env1, .target = kRate, .slot = 0}})).to_equal(static_cast<int>(CompileError::PartSourceOnLayer));
		expect(error({{.source = Source::Env2, .target = kRate, .slot = 0}})).to_equal(static_cast<int>(CompileError::None));
		expect(error({{.source = Source::Note, .target = kCutoff, .slot = 0},
		              {.source = Source::Velocity, .to_depth = true, .target = 0, .slot = 1}}))
		    .to_equal(static_cast<int>(CompileError::None)); // a part source on a part cable's depth
	});
	it("multiplies its base by 1 + depth·(s − 1) for each unipolar cable", _ {
		expect(eval_scale(0.8f, {{Source::Velocity, 1.f, 0.5f}, {Source::Macro1, 0.5f, 0.25f}}))
		    .to_equal((0.8f * 0.5f) * ((0.5f * 0.25f) + (1.f - 0.5f)));
	});
	it("multiplies by 1 + depth·s for a bipolar reading: tremolo", _ {
		expect(eval_scale(0.5f, {{Source::Lfo1, 0.5f, -1.f}})).to_equal(0.25f);
		expect(eval_scale(0.5f, {{Source::Velocity, 0.5f, 0.f, 0.f, Polarity::Bipolar}})).to_equal(0.25f);
	});
	it("boosts with a negative depth, clamped to the range", _ {
		expect(eval_scale(0.8f, {{Source::Velocity, -1.f, 0.f}})).to_equal(1.f);
	});
	it("never cancels: velocity 0.5 squared by its curve and a 0.5 factor give an eighth", _ {
		expect(eval_scale(1.f, {{Source::Velocity, 1.f, 0.5f, 0.5f}, {Source::Macro1, 1.f, 0.5f}})).to_equal(0.125f);
	});
	it("squares exactly at a curve of a half", _ {
		expect(matrix::curve_exponent(0.5f)).to_equal(2.f);
		expect(matrix::shape(0.3f, false, Polarity::AsIs, false, 2.f)).to_equal(0.3f * 0.3f);
	});
});
// clang-format on
DELUGE_SPEC(matrix_spec, matrix_spec_body)
