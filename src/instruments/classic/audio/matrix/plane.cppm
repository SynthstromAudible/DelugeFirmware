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

/// @file
/// @brief A scope's param plane: the sources the matrix reads and the final values it writes, and the patching pass
/// that turns one into the other, as the plane's own members.
///
/// Formats: a source value is Q0.31 (aftertouch stored unipolar, every other source bipolar); a final value is one word
/// per param in the param's @ref Format, read typed through @ref ParamPlane::value.
export module deluge.instruments.classic.audio.matrix:plane;

import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;
import :program;
import :rules;

export namespace deluge::instruments::classic::audio::matrix {

/// @brief What one patching pass reads beside its plane: the program, and each param's preset and each routed
/// cable's depth, gathered by the instrument as copies, never views into the live stores.
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): the presets and depths are left uninitialised, as they say
struct Block {
	const Program* program{}; ///< the instrument's compiled cables; null when it has none
	/// Each param's preset by its runtime index, folded with automation and expression (the smoothed one for a param
	/// being smoothed): the stored knob word. Only the gathered entries are filled: the routed param destinations'
	/// for a block, every param's otherwise. Left uninitialised, as the depths are: a gather runs twice a block, and
	/// the pass reads back only what it filled.
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
	std::array<dsp::Q<31>, kNumPatched> preset_values;
	/// Each routed cable's depth, in routing order: [−1, 1].
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
	std::array<dsp::Q<30>, patch::kMaxCables> depths;

	/// @brief The patched param @p id's preset.
	[[nodiscard, gnu::always_inline]] constexpr dsp::Q<31> preset(plugin::ParamId id) const {
		return preset_values[detail::patched_index(id)];
	}
};

/// @brief One scope's plane: its sources, by PatchSource, and its params' final values, from the scope's first
/// runtime index. Plain and open: the instrument writes the sources, the pass the final values.
template <Scope S>
struct ParamPlane {
	std::array<dsp::Q<31>, kSources<S>> source_values{};
	/// Each param's final value as its word, in the param's format (the formats differ by param, and the pass writes
	/// four at a time).
	std::array<int32_t, kParams<S>> final_values{};

	/// @brief The block's pass: each param destination one of whose sources is in @p sources_changed (bit s is
	/// PatchSource s).
	void patch(const Block& block, uint32_t sources_changed);
	/// @brief A first pass: every param, from every source.
	void patch_all(const Block& block);
	/// @brief The patched param @p id, which has no cables, from its preset alone.
	void patch_uncabled(const Block& block, plugin::ParamId id);

	/// @brief The patched param @p Id's final value, in its format.
	template <plugin::ParamId Id>
	requires(scope_of(Id) == S)
	[[nodiscard, gnu::always_inline]] constexpr auto value() const {
		return read_word<rules_of(Id).format>(final_values[params::runtime_index(Id) - kFirst]);
	}

	/// @brief The final value of the (@p i + 1)th of the @p N params from @p First, consecutive in the runtime's order
	/// and of one format, in that format.
	template <plugin::ParamId First, int N>
	requires(scope_of(First) == S)
	[[nodiscard, gnu::always_inline]] constexpr auto value_at(int32_t i) const {
		static_assert(
		    [] {
			    for (int k = 0; k < N; ++k) {
				    const plugin::ParamId id =
				        params::param_id({.set = params::RuntimeSet::Patched,
						                  .index = static_cast<uint8_t>(params::runtime_index(First) + k)});
				    if (scope_of(id) != S || rules_of(id).format != rules_of(First).format) {
					    return false;
				    }
			    }
			    return true;
		    }(),
		    "the run's params are of this scope and of one format");
		return read_word<rules_of(First).format>(final_values[params::runtime_index(First) - kFirst + i]);
	}

	/// The runtime index of the scope's first param.
	static constexpr std::size_t kFirst = S == Scope::Voice ? 0 : kParams<Scope::Voice>;
};

extern template struct ParamPlane<Scope::Voice>;
extern template struct ParamPlane<Scope::Sound>;

} // namespace deluge::instruments::classic::audio::matrix
