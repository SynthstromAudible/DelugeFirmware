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

#pragma once

#include "dsp/float/envelope/envelope.h"
#include "synth/matrix_float/descriptors.h"
#include "synth/matrix_float/math.h"

#include <array>
#include <cstdint>
#include <string_view>

/// @file
/// @brief A layer's envelopes as the matrix sees them: each one's kind and settings, its params, and the Program they
/// make, which dsp::fp::EnvBank steps a block at a time and the amp stage a sample at a time.
namespace deluge::synth::matrix_float {

/// @brief An envelope's stages.
enum class EnvKind : uint8_t {
	Adsr, ///< Attack, decay to the sustain level, held while the gate is, release.
	Ad,   ///< Attack, decay to 0; a gate-off is ignored.
	Ahd,  ///< Attack, a hold at 1, decay to 0; a gate-off is ignored.
	Asr,  ///< Attack, held at 1 while the gate is, release.
};
/// @brief What a gate-on starts from.
enum class EnvRetrigger : uint8_t {
	FromLevel, ///< The level there is: a retrigger never jumps.
	FromZero,  ///< 0.
};
inline constexpr std::array<std::string_view, 4> kEnvKindNames{"adsr", "ad", "ahd", "asr"};
inline constexpr std::array<std::string_view, 2> kEnvRetriggerNames{"level", "zero"};

/// @brief One envelope's kind and settings: a layer holds four.
struct EnvSettings {
	EnvKind kind = EnvKind::Adsr;
	ModScope scope = ModScope::Part; ///< One per part (gated by its note), or one for the layer (by its held notes).
	f32 attack_curve = 4.f;          ///< Octaves, as dsp::fp::Curves.
	f32 decay_curve = 8.f;
	f32 release_curve = 8.f;
	EnvRetrigger retrigger = EnvRetrigger::FromLevel;
	bool legato = false; ///< A layer envelope: a note restarts it only when no note was held.
	bool operator==(const EnvSettings&) const = default;
};

/// @brief An envelope's params: its times in seconds and its sustain level.
struct EnvParams {
	f32 attack = 0.002f;
	f32 hold = 0.f;
	f32 decay = 0.3f;
	f32 sustain = 1.f;
	f32 release = 0.1f;
};

/// @brief The program @p settings and @p params make at @p sample_rate.
[[nodiscard]] inline dsp::fp::Program env_program(const EnvSettings& settings, const EnvParams& params,
                                                  f32 sample_rate) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const dsp::fp::Curves curves{
	    .attack = settings.attack_curve, .decay = settings.decay_curve, .release = settings.release_curve};
	const f32 a = params.attack * sample_rate;
	const f32 d = params.decay * sample_rate;
	const f32 r = params.release * sample_rate;
	dsp::fp::Program p;
	switch (settings.kind) {
	case EnvKind::Ad:
		p = dsp::fp::ad(a, d, curves);
		break;
	case EnvKind::Ahd:
		p = dsp::fp::ahd(a, params.hold * sample_rate, d, curves);
		break;
	case EnvKind::Asr:
		p = dsp::fp::asr(a, r, curves);
		break;
	case EnvKind::Adsr:
		p = dsp::fp::adsr(a, d, params.sustain, r, curves);
		break;
	}
	p.restart = settings.retrigger == EnvRetrigger::FromZero ? 0.f : dsp::fp::kOff;
	return p;
}

} // namespace deluge::synth::matrix_float
