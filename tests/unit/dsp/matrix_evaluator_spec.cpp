/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 * Licensed under the GNU General Public License v3 or later; see LICENSE.
 */

// The matrix evaluator's uncabled params against the frozen reference patcher: a param with no cables takes its preset
// alone, as it always did. And a depth cable whose param cable is unusable sounds nowhere: removing it changes no final
// value. The cabled patching is matrix_rules_spec's, against the rules model.

#include "definitions_cxx.hpp"
#include "matrix_cases.h"
#include "modulation/params/param.h"
#include "param_regions.h"
#include "patch_cases.h"

#include "raw_matrix.h"
#include "reference_patcher.h"

#include <array>
#include <cstdint>
#include <memory>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.instruments.classic.patch;
import deluge.instruments.classic.audio.matrix;

using namespace deluge::synth;
using namespace deluge::instruments::classic::patch;
using namespace deluge::instruments::classic::audio::matrix;
using namespace deluge::synth::test;

namespace {

/// Is @p r a depth cable whose param cable, in @p c, is missing or unusable?
bool orphaned(const PatchCase& c, std::size_t r) {
	const CableTarget target = c.records[r].target;
	if (target.is_param()) {
		return false;
	}
	for (std::size_t m = 0; m < c.records.size(); ++m) {
		if (c.records[m].target == target.modulated() && c.records[m].source == target.top_source()) {
			return !c.usable[m];
		}
	}
	return true;
}

/// @p c without its usable orphaned depth cables: each other cable keeps its usability and its depth, which a case
/// keys by routed position, so the depths follow the cables through both routings.
PatchCase without_orphans(const PatchCase& c, const RoutingBuild& routed, int32_t& removed) {
	std::array<int32_t, kMaxCables> depth_of_record{};
	for (std::size_t p = 0; p < routed.num_cables; ++p) {
		depth_of_record[routed.order[p]] = c.depths[p];
	}
	PatchCase out = c;
	out.records.clear();
	out.usable.reset();
	std::array<uint8_t, kMaxCables> record_of{};
	for (std::size_t r = 0; r < c.records.size(); ++r) {
		if (c.usable[r] && orphaned(c, r)) {
			++removed;
			continue;
		}
		record_of[out.records.size()] = static_cast<uint8_t>(r);
		out.usable[out.records.size()] = c.usable[r];
		out.records.push_back(c.records[r]);
	}
	const RoutingBuild rerouted = compile_routing(out.records, out.usable);
	out.depths = {};
	for (std::size_t p = 0; p < rerouted.num_cables; ++p) {
		out.depths[p] = depth_of_record[record_of[rerouted.order[p]]];
	}
	return out;
}

/// How many words of @p a and @p b differ.
template <std::size_t N, std::size_t M>
int32_t words_differing(const std::array<std::array<int32_t, M>, N>& a,
                        const std::array<std::array<int32_t, M>, N>& b) {
	int32_t differing = 0;
	for (std::size_t i = 0; i < N; ++i) {
		for (std::size_t j = 0; j < M; ++j) {
			differing += a[i][j] != b[i][j] ? 1 : 0;
		}
	}
	return differing;
}

} // namespace

// clang-format off
describe matrix_evaluator_spec_body("the matrix evaluator", ${
	it("gives each uncabled param its preset's value alone", _{
		auto compiled = std::make_unique<CompiledCase>();
		const PatchCase c = random_case(7);
		compile_case(c, *compiled);
		std::array<int32_t, kNumPatchSources> sources = c.sources[0];
		std::array<int32_t, params::FIRST_GLOBAL> reference_finals{};
		std::array<int32_t, kMaxCables> ranges{};
		ReferencePatcher reference{kVoiceConfig, sources, reference_finals, ranges};
		Block block{};
		block.preset_values = deluge::synth::test::raw_matrix::typed_words<deluge::dsp::Q<31>>(c.presets);
		ParamPlane<Scope::Voice> plane{};
		int32_t differing = 0;
		for (int32_t p = 0; p < regions::kVoiceRegionsEnd; ++p) {
			plane.patch_uncabled(block, patched_id(p));
			reference.recalculate_final_value_for_param_with_no_cables(p, compiled->block);
			differing += plane.final_values[p] != reference_finals[p] ? 1 : 0;
		}
		expect(differing).to_equal(0);
	});

	it("gives each of the DX7's uncabled params the value its oscillator A counterpart has from the same preset", _{
		const PatchCase c = random_case(11);
		ParamPlane<Scope::Voice> plane{};
		int32_t differing = 0;
		for (const int32_t dx7 : {params::LOCAL_DX7_LEVEL, params::LOCAL_DX7_AMP_MOD, params::LOCAL_DX7_PITCH_ADJUST}) {
			const int32_t osc = regions::region_param(dx7);
			for (const int32_t preset : c.presets) {
				std::array<int32_t, kNumPatched> presets{};
				presets[dx7] = preset;
				presets[osc] = preset;
				Block block{};
				block.preset_values = deluge::synth::test::raw_matrix::typed_words<deluge::dsp::Q<31>>(presets);
				plane.patch_uncabled(block, patched_id(dx7));
				plane.patch_uncabled(block, patched_id(osc));
				differing += plane.final_values[dx7] != plane.final_values[osc] ? 1 : 0;
			}
		}
		expect(differing).to_equal(0);
	});

	it("lets a depth cable whose param cable is unusable change no final value", _{
		auto compiled = std::make_unique<CompiledCase>();
		auto without = std::make_unique<CompiledCase>();
		int32_t removed = 0;
		int32_t differing = 0;
		for (uint32_t seed = 1; seed <= 500; ++seed) {
			const PatchCase c = random_case(seed);
			compile_case(c, *compiled);
			const PatchCase d = without_orphans(c, compiled->build, removed);
			compile_case(d, *without);
			const ReferenceResult with_them = evaluator_results(c, *compiled);
			const ReferenceResult without_them = evaluator_results(d, *without);
			differing += words_differing(with_them.voice, without_them.voice);
			differing += words_differing(with_them.sound, without_them.sound);
		}
		expect(removed).to_be_greater_than(100);
		expect(differing).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(matrix_evaluator_spec, matrix_evaluator_spec_body)
