/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 * Licensed under the GNU General Public License v3 or later; see LICENSE.
 */

// The fixed matrix as it computes: each patched param's final curve over a grid of combinations, the routing and
// program compile and the evaluator's final values over random cases, folded into recorded digests. A change to any
// word of any of them changes one.

#include "matrix_cases.h"
#include "patch_cases.h"
#include "raw_matrix.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <utility>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.fixed.curves;
import deluge.instruments.classic.patch;
import deluge.instruments.classic.audio.matrix;

using namespace deluge::synth;
using namespace deluge::instruments::classic::patch;
using namespace deluge::instruments::classic::audio::matrix;
using namespace deluge::synth::test;
using deluge::dsp::Q;

namespace {

/// FNV-1a over 32-bit words, a byte at a time.
struct Fnv {
	uint64_t h = 1469598103934665603ull;
	void add(uint32_t word) {
		for (int b = 0; b < 4; b++) {
			h = (h ^ ((word >> (8 * b)) & 0xFFu)) * 1099511628211ull;
		}
	}
};

/// Combinations: the corners of Q2.29's reach and a fixed pseudo-random spread.
std::array<int32_t, 72> combinations() {
	std::array<int32_t, 72> out{
	    INT32_MIN,     INT32_MIN + 1, -(1 << 30), -(1 << 29) - 1, -(1 << 29),    -1,        0,       1,
	    (1 << 29) - 1, 1 << 29,       1 << 30,    INT32_MAX - 1,  INT32_MAX - 7, INT32_MAX, 3 << 29, -(3 << 29)};
	uint32_t x = 0x9E3779B9u;
	for (std::size_t i = 16; i < out.size(); ++i) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		out[i] = static_cast<int32_t>(x);
	}
	return out;
}

/// Param @p p's final words over the grid.
uint64_t curve_digest(int32_t p) {
	Fnv f;
	for (const int32_t c : combinations()) {
		f.add(static_cast<uint32_t>(final_word_at(static_cast<uint8_t>(p), Q<29>::from_raw(c))));
	}
	return f.h;
}

/// The program @p b compiles to, in storage the caller keeps.
const Program* program_of(const RoutingBuild& b, std::vector<std::byte>& storage) {
	storage.assign(program_size(b) + alignof(Program), std::byte{});
	std::byte* at = storage.data();
	while (reinterpret_cast<std::uintptr_t>(at) % alignof(Program) != 0) {
		++at;
	}
	return compile_program(b, {at, program_size(b)});
}

/// The routing and program compile over seeds [1, n]: every field of each build and of each program scope.
uint64_t compile_digest(uint32_t n) {
	Fnv f;
	std::vector<std::byte> storage;
	for (uint32_t seed = 1; seed <= n; ++seed) {
		const PatchCase c = random_case(seed);
		auto compiled = std::make_unique<CompiledCase>();
		compile_case(c, *compiled);
		const RoutingBuild& b = compiled->build;
		f.add(b.num_cables);
		f.add(b.num_usable);
		for (uint32_t i = 0; i < b.num_cables; ++i) {
			f.add(b.order[i]);
			f.add(std::to_underlying(b.cables[i].source));
			f.add(std::to_underlying(b.cables[i].polarity));
			f.add(b.cables[i].range.has_value() ? uint32_t{b.cables[i].range.index()} : 0xFFFFFFFFu);
		}
		for (std::size_t g = 0; g < 2; ++g) {
			f.add(b.num_destinations[g]);
			f.add(b.sources_patched[g]);
			for (uint32_t d = 0; d < b.num_destinations[g]; ++d) {
				const RoutedDestination& r = b.destinations[g][d];
				f.add(r.target.word);
				f.add(r.sources);
				f.add(r.first_cable);
				f.add(r.end_cable);
			}
		}
		const Program* program = program_of(b, storage);
		for (const ScopeView& v : program->scopes) {
			f.add(v.num_reads);
			f.add(v.num_cables);
			f.add(v.num_depth_destinations);
			f.add(v.num_destinations);
			f.add(v.sources_patched);
			f.add(static_cast<uint32_t>(v.cabled));
			f.add(static_cast<uint32_t>(v.cabled >> 32));
			for (uint32_t r = 0; r < v.num_reads; ++r) {
				f.add(v.read_source[r]);
				f.add(std::to_underlying(v.read_conversion[r]));
			}
			for (uint32_t k = 0; k < v.num_cables; ++k) {
				f.add(v.cable_read[k]);
				f.add(v.cable_depth[k]);
				f.add(v.cable_range[k].has_value() ? uint32_t{v.cable_range[k].index()} : 0xFFu);
				f.add(std::to_underlying(v.cable_mode[k]));
			}
			for (uint32_t d = 0; d < v.num_destinations; ++d) {
				const Destination& x = v.destinations[d];
				f.add(x.first_cable);
				f.add(x.num_cables);
				f.add(std::to_underlying(x.chain));
				const bool depth = x.chain == ChainKind::Depth;
				f.add(
				    std::to_underlying(depth ? deluge::dsp::fixed::ParamCurve::LINEAR : rules_at(x.param_index).curve));
				f.add(depth ? x.depth_index : x.param_index);
				f.add(x.sum == CableSum::Doubled ? 1u : 0u);
				f.add(x.sources);
			}
		}
	}
	return f.h;
}

/// The evaluator's final values over seeds [1, n]: both scopes, the initial pass and three blocks'.
uint64_t evaluator_digest(uint32_t n) {
	Fnv f;
	for (uint32_t seed = 1; seed <= n; ++seed) {
		const PatchCase c = random_case(seed);
		auto compiled = std::make_unique<CompiledCase>();
		compile_case(c, *compiled);
		const ReferenceResult r = evaluator_results(c, *compiled);
		for (const auto& block : r.voice) {
			for (const int32_t w : block) {
				f.add(static_cast<uint32_t>(w));
			}
		}
		for (const auto& block : r.sound) {
			for (const int32_t w : block) {
				f.add(static_cast<uint32_t>(w));
			}
		}
	}
	return f.h;
}

void print_digest(const char* name, uint64_t d) {
	std::printf("%s = 0x%016llxull\n", name, static_cast<unsigned long long>(d));
}

/// Recorded from the code as it computes; indexed by patched param index.
constexpr std::array<uint64_t, 58> kCurveDigests{
    0xb307cedea7230d5cull, 0xb307cedea7230d5cull, 0xb307cedea7230d5cull, 0xb307cedea7230d5cull, 0xbf685f7ffdfca2a4ull,
    0xbf685f7ffdfca2a4ull, 0x9ce5083921e5fa6bull, 0x36c3c70e36aeb423ull, 0x36c3c70e36aeb423ull, 0x36c3c70e36aeb423ull,
    0x36c3c70e36aeb423ull, 0x2e62770da7d45e9eull, 0x2e62770da7d45e9eull, 0x640377f538ba483aull, 0x640377f538ba483aull,
    0x640377f538ba483aull, 0x640377f538ba483aull, 0x2e62770da7d45e9eull, 0x2e62770da7d45e9eull, 0xfe708109074bcfcfull,
    0xfe708109074bcfcfull, 0xfe708109074bcfcfull, 0xfe708109074bcfcfull, 0xfe708109074bcfcfull, 0x374eec6d512eec75ull,
    0xe872db1eea536625ull, 0xe872db1eea536625ull, 0xe872db1eea536625ull, 0xe872db1eea536625ull, 0xe872db1eea536625ull,
    0x6414d88dc7baad5aull, 0x6b169cf86cfa4699ull, 0x6b169cf86cfa4699ull, 0xf4ba651b43121608ull, 0xf4ba651b43121608ull,
    0xf4ba651b43121608ull, 0xf4ba651b43121608ull, 0x116e0cdb037b1f8cull, 0x116e0cdb037b1f8cull, 0x116e0cdb037b1f8cull,
    0x116e0cdb037b1f8cull, 0x0c3772c3b08ea3d3ull, 0x0c3772c3b08ea3d3ull, 0x0c3772c3b08ea3d3ull, 0x0c3772c3b08ea3d3ull,
    0xb307cedea7230d5cull, 0xfe708109074bcfcfull, 0xe872db1eea536625ull, 0xb307cedea7230d5cull, 0xb307cedea7230d5cull,
    0xb307cedea7230d5cull, 0x1876e11aa5cf76b9ull, 0x640377f538ba483aull, 0xe872db1eea536625ull, 0x6b169cf86cfa4699ull,
    0x6b169cf86cfa4699ull, 0x6b169cf86cfa4699ull, 0xe872db1eea536625ull,
};
constexpr uint64_t kCompileDigest = 0x1538f18bd24f1211ull;
constexpr uint64_t kEvaluatorDigest = 0xffc4d37b95d65aa6ull;

} // namespace

// clang-format off
describe matrix_characterisation_spec_body("the fixed matrix as it computes", ${
	it("gives each param's final curve its recorded words", _{
		int32_t differing = 0;
		for (int32_t p = 0; p < 58; ++p) {
			const uint64_t d = curve_digest(p);
			if (d != kCurveDigests[p]) {
				std::printf("curve digest [%d] = 0x%016llxull\n", p, static_cast<unsigned long long>(d));
				++differing;
			}
		}
		expect(differing).to_equal(0);
	});

	it("compiles 500 random cases' routings and programs as recorded", _{
		const uint64_t d = compile_digest(500);
		if (d != kCompileDigest) {
			print_digest("compile digest", d);
		}
		expect(d).to_equal(kCompileDigest);
	});

	it("evaluates 500 random cases as recorded", _{
		const uint64_t d = evaluator_digest(500);
		if (d != kEvaluatorDigest) {
			print_digest("evaluator digest", d);
		}
		expect(d).to_equal(kEvaluatorDigest);
	});

	it("shapes a cable's depth as the legacy patcher's modified depth did, for every source and param", _{
		int32_t differing = 0;
		for (int32_t p = 0; p < 58; ++p) {
			for (int32_t s = 0; s < kNumPatchSources; ++s) {
				for (const int32_t d : {-(1 << 30), -(1 << 30) + 1, -65536, -1, 0, 1, 65535, (1 << 29) + 3, 1 << 30}) {
					const auto source = static_cast<PatchSource>(s);
					const Q<30> depth = Q<30>::from_raw(d);
					differing += raw_matrix::modified_depth(d, source, p)
					                     != shape_depth(depth_mode_at(source, static_cast<uint8_t>(p)), depth).raw()
					                 ? 1 : 0;
				}
			}
		}
		expect(differing).to_equal(0);
	});

	it("reads a param cable's source as the legacy patcher's polarity read did", _{
		int32_t differing = 0;
		for (int32_t s = 0; s < kNumPatchSources; ++s) {
			for (const CablePolarity polarity : {CablePolarity::Bipolar, CablePolarity::Unipolar}) {
				for (const int32_t v : combinations()) {
					const auto source = static_cast<PatchSource>(s);
					const Q<31> value = Q<31>::from_raw(v);
					differing += raw_matrix::to_polarity(source, polarity, v)
					                     != convert(conversion_of(source, polarity, CableRole::Param), value).raw()
					                 ? 1 : 0;
				}
			}
		}
		expect(differing).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(matrix_characterisation_spec, matrix_characterisation_spec_body)
