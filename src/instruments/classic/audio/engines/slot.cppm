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

/// @file
/// @brief The engines that play the voice's source slots: their note-on, their increments, and the parts they retire.
export module deluge.instruments.classic.audio.engines:slot;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.pitch;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.controls;
import deluge.instruments.classic.audio.voicing;
import deluge.instruments.classic.types;

export namespace deluge::instruments::classic::audio::engines {

/// @brief Each unison part's increment below the count, in UQ<F>: none where the part cannot sound. Entries from the
/// count on are none and mean nothing.
template <int F>
using UnisonIncrements = std::array<std::optional<dsp::UQ<F>>, instruments::classic::types::kMaxNumVoicesUnison>;

/// @brief A sample's or live input's increment for @p transposed_note_code (every transpose added), before its cents
/// and the unison detune: its UQ8.24 read rate (2^24 plays the file at its own pitch), @p neutral at note 60 and
/// 2^(n/12) times it n semitones away.
/// @return None at or above the top semitone's limit (which leaves the cents and the unison detune room under 2^31).
[[nodiscard]] std::optional<dsp::UQ<24>> own_rate_increment(dsp::UQ<24> neutral, int32_t transposed_note_code);

/// @brief @p base through @p own (the source's or the DX7's cents), the master tune, then each part's detune: with one
/// part, part 0 holds the tuned increment; with more, each part its detuned one.
/// @tparam F The increment's format: UQ0.32 cycles for a wave or the DX7, UQ8.24 of its own rate for a sample or input.
template <int F>
[[nodiscard]] constexpr UnisonIncrements<F> unison_increments(dsp::UQ<F> base, const dsp::fixed::FineTune& own,
                                                              const voicing::Voicing& voicing) {
	const dsp::UQ<F> tuned = voicing.tune.apply(own.apply(base));
	UnisonIncrements<F> parts{};
	if (voicing.unison.count == 1) {
		parts[0] = tuned;
		return parts;
	}
	for (int32_t u = 0; u < voicing.unison.count; u++) {
		parts[u] = controls::detuned_increment(tuned, voicing.unison.detunes[u]);
	}
	return parts;
}

/// @brief Whether a note may leave a source silent.
enum class Silence : bool {
	Allowed, ///< A source that cannot sound stays inactive
	Refused, ///< A source that cannot sound refuses the note (ring-mod needs both)
};

/// @brief Marks each source active in the parts below the count where it can sound, source by source.
/// @return False when @p silence is Refused and a source cannot sound; the sources before it stay marked.
bool mark_active(const backend::EngineNote& note, Silence silence);

/// @brief Starts each active slot for the note.
/// @return False when one cannot start.
[[nodiscard]] bool start_sources(const backend::EngineNote& note);

/// @brief Each slot of @p parts from @p from up lets go of its note and goes inactive.
/// @param deleting_song True when the song is going, so nothing is handed back.
void retire_slot_parts(std::span<voicing::UnisonPart> parts, int32_t from, bool deleting_song);

/// @brief The base of the engines that play the voice's source slots: the default note-on and phase increments.
class SlotEngine : public backend::Engine {
public:
	/// @brief Marks the sources that can sound, works out their increments, and starts their slots.
	/// @return False when a slot cannot start.
	bool note_on(const backend::EngineNote& note) override;
	/// @brief Each source's increment in each part (a wave's, or a sample's or input's own rate) with its cents, the
	/// master tune and the unison detune; a part too high to render goes inactive.
	void calculate_phase_increments(const backend::EngineNote& note) override;
	/// @brief This engine's parts from @p from up let go of their notes.
	static constexpr void retire_parts(std::span<voicing::UnisonPart> parts, int32_t from) {
		retire_slot_parts(parts, from, false);
	}
};

} // namespace deluge::instruments::classic::audio::engines
