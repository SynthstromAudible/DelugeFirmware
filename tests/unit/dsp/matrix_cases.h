/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 * Licensed under the GNU General Public License v3 or later; see LICENSE.
 */

// The matrix evaluator run over a patch case, in the shape the reference and the rules model give.

#pragma once

#include "patch_cases.h"
#include "raw_matrix.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
import deluge.dsp.core;
import deluge.instruments.classic.patch;
import deluge.instruments.classic.audio.matrix;

namespace deluge::synth::test {

using namespace deluge::instruments::classic::patch;

using namespace deluge::instruments::classic::audio::matrix;

/// The evaluator's results for @p c, in the reference's shape.
inline ReferenceResult evaluator_results(const PatchCase& c, const CompiledCase& compiled) {
	std::vector<std::byte> storage(program_size(compiled.build) + alignof(Program));
	std::byte* at = storage.data();
	while (reinterpret_cast<std::uintptr_t>(at) % alignof(Program) != 0) {
		++at;
	}
	Block block{};
	block.program = compile_program(compiled.build, {at, program_size(compiled.build)});
	block.preset_values = raw_matrix::typed_words<dsp::Q<31>>(c.presets);
	block.depths = raw_matrix::typed_words<dsp::Q<30>>(c.depths);

	ReferenceResult out;
	ParamPlane<Scope::Voice> voice{};
	ParamPlane<Scope::Sound> sound{};
	const auto take_sources = [&](const std::array<int32_t, kNumPatchSources>& sources) {
		voice.source_values = raw_matrix::typed_words<dsp::Q<31>>(sources);
		for (std::size_t s = 0; s < sound.source_values.size(); ++s) {
			sound.source_values[s] = dsp::Q<31>::from_raw(sources[s]);
		}
	};
	take_sources(c.sources[0]);
	sound.patch_all(block);
	out.sound[0] = sound.final_values;
	voice.patch_all(block);
	out.voice[0] = reference_voice(voice.final_values);
	for (size_t b = 0; b < c.sources_changed.size(); ++b) {
		take_sources(c.sources[b + 1]);
		sound.patch(block, c.sources_changed[b]);
		out.sound[b + 1] = sound.final_values;
		voice.patch(block, c.sources_changed[b]);
		out.voice[b + 1] = reference_voice(voice.final_values);
	}
	return out;
}

} // namespace deluge::synth::test
