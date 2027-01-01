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

// The params' formats and the plane's reads of their words.

#include "plugin/types/param.h"

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "support/spec_main.h"
#include <cppspec.hpp>

import deluge.dsp.core;
import deluge.instruments.classic.audio.matrix;
import deluge.instruments.classic.params;

namespace matrix = deluge::instruments::classic::audio::matrix;
namespace ids = deluge::instruments::classic::params;
using deluge::dsp::Q;
using deluge::dsp::UQ;
using matrix::Scope;

namespace {
template <deluge::plugin::ParamId Id>
using format_of = decltype(matrix::read_word<matrix::rules_of(Id).format>(0));
} // namespace

static_assert(std::is_same_v<format_of<ids::kVolume>, Q<31>>);
static_assert(std::is_same_v<format_of<ids::kPan>, Q<31>>);
static_assert(std::is_same_v<format_of<ids::kLpfResonance>, Q<29>>);
static_assert(std::is_same_v<format_of<ids::kPitch>, Q<24>>);
static_assert(std::is_same_v<format_of<ids::kLfo2Rate>, UQ<32>>);
static_assert(std::is_same_v<format_of<ids::kVolumePostFX>, Q<27>>);
static_assert(std::is_same_v<format_of<ids::kEnv1Attack>, int32_t>);

namespace {
/// A plane with every param's word set to a distinct value.
template <Scope S>
matrix::ParamPlane<S> numbered_plane() {
	matrix::ParamPlane<S> plane{};
	for (std::size_t p = 0; p < plane.final_values.size(); ++p) {
		plane.final_values[p] = static_cast<int32_t>(0x01010101u * (p + 1)) - (1 << 30);
	}
	return plane;
}
/// The word @p id holds in its scope's plane.
template <Scope S>
int32_t word_of(const matrix::ParamPlane<S>& plane, deluge::plugin::ParamId id) {
	return plane.final_values[ids::runtime_slot(id)->index - matrix::ParamPlane<S>::kFirst];
}
} // namespace

// clang-format off
describe param_format_spec_body("each param's format", ${
	it("reads each param's own word, in its format", _ {
		const auto plane = numbered_plane<Scope::Voice>();
		expect(plane.value<ids::kPan>().raw()).to_equal(word_of(plane, ids::kPan));
		expect(plane.value<ids::kPitch>().raw()).to_equal(word_of(plane, ids::kPitch));
		expect(plane.value<ids::kEnv1Attack>()).to_equal(word_of(plane, ids::kEnv1Attack));
		expect(static_cast<int32_t>(plane.value<ids::kLfo2Rate>().raw())).to_equal(word_of(plane, ids::kLfo2Rate));
	});
	it("reads a run of params by its offset", _ {
		const auto plane = numbered_plane<Scope::Voice>();
		expect(plane.value_at<ids::kOscAVolume, 2>(1).raw()).to_equal(word_of(plane, ids::kOscBVolume));
		expect(plane.value_at<ids::kEnv1Release, 4>(3)).to_equal(word_of(plane, ids::kEnv4Release));
	});
	it("reads a sound param from the sound's plane", _ {
		const auto plane = numbered_plane<Scope::Sound>();
		expect(plane.value<ids::kDelayRate>().raw()).to_equal(word_of(plane, ids::kDelayRate));
	});
	it("gives each neutral in its param's format", _ {
		expect(matrix::neutral<ids::kPitch>().raw()).to_equal(matrix::rules_of(ids::kPitch).neutral.raw());
		expect(matrix::neutral<ids::kEnv1Attack>()).to_equal(matrix::rules_of(ids::kEnv1Attack).neutral.raw());
	});
});
// clang-format on

DELUGE_SPEC(param_format_spec, param_format_spec_body)
