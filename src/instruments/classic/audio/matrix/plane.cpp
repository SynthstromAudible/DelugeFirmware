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

module;

#include "plugin/types/param.h"

module deluge.instruments.classic.audio.matrix;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.vector;
import deluge.dsp.fixed.curves;
import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;

namespace deluge::instruments::classic::audio::matrix {

namespace {

/// The runtime index of @p scope's first param.
[[nodiscard]] constexpr uint8_t first_index_of(Scope scope) {
	return scope == Scope::Voice ? 0 : static_cast<uint8_t>(kParams<Scope::Voice>);
}

/// Each patched param's neutral and reach, by runtime index, for loading four at a time.
constexpr std::array<dsp::Q<31>, kNumPatched> kNeutrals = [] {
	std::array<dsp::Q<31>, kNumPatched> out{};
	for (size_t p = 0; p < out.size(); ++p) {
		out[p] = rules_at(static_cast<uint8_t>(p)).neutral;
	}
	return out;
}();
constexpr std::array<dsp::Q<30>, kNumPatched> kReaches = [] {
	std::array<dsp::Q<30>, kNumPatched> out{};
	for (size_t p = 0; p < out.size(); ++p) {
		out[p] = rules_at(static_cast<uint8_t>(p)).reach;
	}
	return out;
}();

/// A run of params consecutive in the runtime's order sharing a curve and a chain: what the uncabled bulk computes
/// four at a time.
struct CurveRun {
	uint8_t first;
	uint8_t end;
	dsp::fixed::ParamCurve curve;
	ChainKind chain;
};

/// One scope's runs, in runtime order.
struct ScopeRuns {
	std::array<CurveRun, kNumPatched> runs;
	size_t count;
};

/// Each scope's runs, from the rules.
constexpr std::array<ScopeRuns, 2> kRuns = [] {
	std::array<ScopeRuns, 2> out{};
	for (const Scope scope : {Scope::Voice, Scope::Sound}) {
		ScopeRuns& r = out[std::to_underlying(scope)];
		const uint8_t end = scope == Scope::Voice ? first_index_of(Scope::Sound) : static_cast<uint8_t>(kNumPatched);
		for (uint8_t p = first_index_of(scope); p < end; ++p) {
			const ParamRules& rules = rules_at(p);
			if (r.count != 0 && r.runs[r.count - 1].curve == rules.curve && r.runs[r.count - 1].chain == rules.chain) {
				r.runs[r.count - 1].end = p + 1;
			}
			else {
				r.runs[r.count++] = {
				    .first = p, .end = static_cast<uint8_t>(p + 1), .curve = rules.curve, .chain = rules.chain};
			}
		}
	}
	return out;
}();

/// What one pass works on: its scope's tables, its sources and its final values, and the block's settings.
struct Pass {
	Scope scope;
	std::span<const dsp::Q<31>> sources;
	std::span<int32_t> finals; ///< the plane's own final values, from the scope's first runtime index
	const Block* block;
};

/// One pass's working values: each source read's source as its cables read it, and each depth destination's result.
struct Working {
	std::array<dsp::Q<31>, patch::kMaxCables> reads;
	std::array<dsp::Q<29>, patch::kMaxCables> depth_results;
};

/// A depth destination's result: its cables multiplied, with no range step and no preset.
dsp::Q<29> depth_destination_result(const ScopeView& scope, const Block& block, const Working& w,
                                    const Destination& d) {
	dsp::Q<29> total = kOne;
	for (int32_t c = d.first_cable; c < d.first_cable + d.num_cables; ++c) {
		total = multiply_step(total, depth_term(w.reads[scope.cable_read[c]], block.depths[scope.cable_depth[c]]));
	}
	return depth_result(sub_wrap(total, kOne));
}

/// The pass's working values: its source reads converted, then every depth destination's result, computed on every
/// pass, so a cable it scales always reads the current depth, and no pass reads another's.
Working working_values(const ScopeView& scope, const Pass& pass) {
	Working w; // NOLINT(cppcoreguidelines-pro-type-member-init): each entry read is written first
	for (int32_t s = 0; s < scope.num_reads; ++s) {
		w.reads[s] = convert(scope.read_conversion[s], pass.sources[scope.read_source[s]]);
	}
	for (int32_t k = 0; k < scope.num_depth_destinations; ++k) {
		const Destination& d = scope.destinations[k];
		w.depth_results[d.depth_index] = depth_destination_result(scope, *pass.block, w, d);
	}
	return w;
}

/// Cable @p c's term: its read's value scaled by its depth (shaped on an add chain), then by its depth result.
[[gnu::always_inline]] inline dsp::Q<29> term_of(const ScopeView& scope, const Block& block, const Working& w,
                                                 int32_t c, bool add_chain) {
	dsp::Q<30> depth = block.depths[scope.cable_depth[c]];
	if (add_chain) {
		depth = shape_depth(scope.cable_mode[c], depth);
	}
	const RangeIndex r = scope.cable_range[c];
	return cable_term(w.reads[scope.cable_read[c]], depth, r.has_value() ? w.depth_results[r.index()] : kOne);
}

/// A param destination's final word: a multiply chain takes the preset, then each cable's term; an add chain sums the
/// terms, doubles them where its sum doubles, then adds the preset.
int32_t patched_value(const ScopeView& scope, const Block& block, const Working& w, const Destination& d) {
	const uint8_t p = d.param_index;
	const ParamRules& rules = rules_at(p);
	const dsp::Q<29> preset = preset_term(block.preset_values[p], rules.reach);
	const int32_t end = d.first_cable + d.num_cables;
	dsp::Q<29> combination{};
	if (d.chain == ChainKind::Multiply) {
		dsp::Q<29> total = multiply_step(kOne, preset);
		for (int32_t c = d.first_cable; c < end; ++c) {
			total = multiply_step(total, term_of(scope, block, w, c, false));
		}
		combination = sub_wrap(total, kOne);
	}
	else {
		dsp::Q<29> total{};
		for (int32_t c = d.first_cable; c < end; ++c) {
			total = add_step(total, term_of(scope, block, w, c, true));
		}
		if (d.sum == CableSum::Doubled) {
			total = double_sum(total);
		}
		combination = add_step(total, preset);
	}
	return final_word_at(p, combination);
}

/// The param at runtime index @p p's final word with no cables, from its preset alone.
int32_t uncabled_value(const Block& block, uint8_t p) {
	const ParamRules& rules = rules_at(p);
	return final_word_at(p, uncabled_combination(rules.chain, preset_term(block.preset_values[p], rules.reach)));
}

/// Every param in [@p from, @p to) as if uncabled, four at a time while four remain, through @p curve; the rest one by
/// one.
template <class Curve>
void uncabled_run(const Pass& pass, uint8_t from, uint8_t to, Curve curve) {
	const uint8_t first = first_index_of(pass.scope);
	uint8_t p = from;
	for (; p + 4 <= to; p += 4) {
		const dsp::QVec<29> terms =
		    preset_terms(dsp::QVec<31>::load(&pass.block->preset_values[p]), dsp::QVec<30>::load(&kReaches[p]));
		// Raw: the four words, each its param's value in its format, are the Q31 lanes' words
		curve(dsp::QVec<31>::load(&kNeutrals[p]), terms).raw().StoreTo(&pass.finals[p - first]);
	}
	for (; p < to; ++p) {
		pass.finals[p - first] = uncabled_value(*pass.block, p);
	}
}

/// The uncabled params' final words: the square-, linear- and bipolar-curve runs four at a time (the cabled among
/// them are overwritten after), the exponential and release-table ones one by one, skipping the cabled.
void uncabled_params(const Pass& pass, uint64_t cabled) {
	const uint8_t first = first_index_of(pass.scope);
	const ScopeRuns& runs = kRuns[std::to_underlying(pass.scope)];
	for (size_t k = 0; k < runs.count; ++k) {
		const CurveRun& run = runs.runs[k];
		const bool multiply = run.chain == ChainKind::Multiply;
		const auto combination = [multiply](dsp::QVec<29> terms) {
			return multiply ? uncabled_multiply(terms) : terms;
		};
		switch (run.curve) {
		case dsp::fixed::ParamCurve::SQUARE:
			uncabled_run(pass, run.first, run.end, [&](dsp::QVec<31> neutral, dsp::QVec<29> terms) {
				return dsp::fixed::curve_square(neutral, combination(terms));
			});
			break;
		case dsp::fixed::ParamCurve::LINEAR:
			uncabled_run(pass, run.first, run.end, [&](dsp::QVec<31> neutral, dsp::QVec<29> terms) {
				return dsp::fixed::curve_linear(neutral, combination(terms));
			});
			break;
		case dsp::fixed::ParamCurve::BIPOLAR:
			uncabled_run(pass, run.first, run.end, [&](dsp::QVec<31> neutral, dsp::QVec<29> terms) {
				return dsp::fixed::curve_bipolar(neutral, combination(terms));
			});
			break;
		default:
			for (uint8_t p = run.first; p < run.end; ++p) {
				if (((cabled >> (p - first)) & 1u) == 0u) {
					pass.finals[p - first] = uncabled_value(*pass.block, p);
				}
			}
			break;
		}
	}
}

/// Which param destinations a pass recomputes: all of them, or those reading a changed source.
enum class Recompute : uint8_t { All, Changed };

/// The param destinations' final words: every one's, or with @ref Recompute::Changed those reading a source in @p
/// sources_changed.
void patch_destinations(const ScopeView& scope, const Pass& pass, Recompute recompute, uint32_t sources_changed) {
	const Working w = working_values(scope, pass);
	const uint8_t first = first_index_of(pass.scope);
	for (int32_t k = scope.num_depth_destinations; k < scope.num_destinations; ++k) {
		const Destination& d = scope.destinations[k];
		if (recompute == Recompute::All || (d.sources & sources_changed) != 0u) {
			pass.finals[d.param_index - first] = patched_value(scope, *pass.block, w, d);
		}
	}
}

} // namespace

template <Scope S>
void ParamPlane<S>::patch(const Block& block, uint32_t sources_changed) {
	if (block.program == nullptr) {
		return;
	}
	const ScopeView& scope = block.program->scope(S);
	sources_changed &= scope.sources_patched;
	if (sources_changed == 0u) {
		return;
	}
	patch_destinations(scope, {.scope = S, .sources = source_values, .finals = final_values, .block = &block},
	                   Recompute::Changed, sources_changed);
}

template <Scope S>
void ParamPlane<S>::patch_all(const Block& block) {
	const Pass pass{.scope = S, .sources = source_values, .finals = final_values, .block = &block};
	const ScopeView* scope = block.program != nullptr ? &block.program->scope(S) : nullptr;
	uncabled_params(pass, scope != nullptr ? scope->cabled : 0);
	if (scope == nullptr || scope->num_destinations == 0) {
		return;
	}
	patch_destinations(*scope, pass, Recompute::All, 0);
}

template <Scope S>
void ParamPlane<S>::patch_uncabled(const Block& block, plugin::ParamId id) {
	const uint8_t p = detail::patched_index(id);
	final_values[p - kFirst] = uncabled_value(block, p);
}

template struct ParamPlane<Scope::Voice>;
template struct ParamPlane<Scope::Sound>;

} // namespace deluge::instruments::classic::audio::matrix
