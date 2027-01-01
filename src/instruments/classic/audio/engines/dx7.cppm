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

#include "instruments/classic/audio/voice/voice_inputs.h"

/// @file
/// @brief The DX7 engine: one DX7 voice per unison part, and the events that start, pitch and retire them.
export module deluge.instruments.classic.audio.engines:dx7;

import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.ports;
import deluge.instruments.classic.audio.sources;
import deluge.instruments.classic.audio.voicing;
import deluge.instruments.classic.types;
import deluge.synth.engine;

export namespace deluge::instruments::classic::audio::engines {

/// @brief The DX7 engine: one DX7 voice per unison part, rendered into the voice's buffer at the DX7's level, the
/// voice's chain around it. It plays no oscillator slot; at its note-on it marks the voice's slots inactive.
class Dx7Engine final : public backend::Engine {
public:
	Dx7Engine() = default;
	Dx7Engine(const Dx7Engine&) = delete;
	Dx7Engine& operator=(const Dx7Engine&) = delete;
	Dx7Engine(Dx7Engine&&) = delete;
	Dx7Engine& operator=(Dx7Engine&&) = delete;
	/// @brief Returns each part's pooled DX7 voice.
	~Dx7Engine() override;

	/// @brief Plays part @p u's DX7 through @p port, which must outlive this engine.
	void bind(int32_t u, ports::DxVoicePort* port);
	/// @brief The port part @p u plays through; null when unbound.
	[[nodiscard]] constexpr ports::DxVoicePort* port(int32_t u) const { return parts_[u].dx7.port(); }
	/// @brief Works out each part's increment, retires the parts that cannot sound and those above the count, and
	/// starts each sounding part's DX7.
	/// @return False when a part's DX7 cannot start (its pool is empty).
	bool note_on(const backend::EngineNote& note) override;
	/// @brief Each part's increment from the DX7's pitch, the master transpose and tune and the unison detune. A part
	/// below the count too high to render is retired, and so is every part above the count.
	void calculate_phase_increments(const backend::EngineNote& note) override;
	/// @brief Each part from @p from up that still sounds lets go of its DX7 (the pooled voice goes back) and goes
	/// quiet.
	void retire_parts(int32_t from);
	/// @brief Each sounding part's DX7 at the DX7's level, ramped across the block, panned across the unison spread.
	/// @return Whether it rendered stereo pairs, and whether every part ended.
	synth::EngineRenderResult render(const backend::EngineBlock& block) override;
	/// @brief Keys up each part's DX7, which releases on its own envelopes.
	void release(std::span<voicing::UnisonPart> parts, const synth::ReleaseInfo& info,
	             int32_t priority_rating) override;

private:
	/// @brief One unison part's DX7.
	struct Part {
		sources::DX7Source dx7{nullptr}; ///< The part's pooled DX7 voice, through its port
		dsp::UQ<32> phase_increment{};   ///< The part's pitch
		bool active{};                   ///< The part sounds
	};

	/// @brief Part @p u lets go of its DX7 if it sounds, and goes quiet.
	void retire_part(int32_t u);

	std::array<Part, instruments::classic::types::kMaxNumVoicesUnison> parts_{};
};

} // namespace deluge::instruments::classic::audio::engines
