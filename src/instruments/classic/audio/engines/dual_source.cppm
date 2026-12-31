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

#include "instruments/classic/audio/engines/slot_engine.h"
#include "instruments/classic/audio/voice/voice_inputs.h"

export module deluge.instruments.classic.audio.engines:dual_source;

import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.voicing;
import deluge.instruments.classic.types;
import deluge.synth.source;

export namespace deluge::instruments::classic::audio::engines {

/// @brief The dual-source family: two source slots per unison part, the A→B osc sync, and the noise source.
/// Subtractive and ring-mod derive from it and keep their own render loops.
class DualSourceEngine : public synth::SlotEngine {
public:
	/// The note-off: a sample with loop points plays on past its loop end (or ends now), a DX7 starts its release.
	void release(std::span<voicing::UnisonPart> parts, const synth::ReleaseInfo& info,
	             int32_t priority_rating) override;

protected:
	/// The noise source into @c block.osc_buffer across @p channels, or a cleared buffer when it is silent.
	/// @return whether noise was written.
	static bool render_noise(const backend::EngineBlock& block, int32_t channels);
	/// Source 0's phase in each unison part at block start: the osc-sync master's.
	[[nodiscard]] static std::array<dsp::UQ<32>, instruments::classic::types::kMaxNumVoicesUnison>
	capture_sync(const backend::EngineBlock& block);
	/// Each source's wavetable index slope for this block.
	[[nodiscard]] static std::array<int32_t, instruments::classic::types::kNumSources>
	wave_index_increments(const backend::EngineBlock& block);
	/// Stores the levels the next block starts from: @p amplitudes and this block's wavetable indexes.
	static void store_levels(const backend::EngineBlock& block,
	                         const std::array<dsp::Q<31>, instruments::classic::types::kNumSources>* amplitudes);

	/// Renders source @p s in each unison part, adding into @c block.osc_buffer. @p increments_out, unless empty,
	/// takes each part's increment (0 when too high to render) for the parts osc sync follows; with @p advance_only
	/// the source only advances its phase. @return whether a unison part became inactive (its sample ended).
	[[nodiscard]] static bool render_source(const backend::EngineBlock& block, int32_t s, bool stereo_buffer,
	                                        dsp::Q<31> source_amplitude, dsp::Q<31> amplitude_increment,
	                                        bool do_osc_sync, const dsp::UQ<32>* sync_pos,
	                                        const dsp::UQ<32>* sync_increments, std::span<dsp::UQ<32>> increments_out,
	                                        bool advance_only, int32_t wave_index_increment);
	/// Whether every unison part's sources have ended, with no noise to keep the voice sounding.
	[[nodiscard]] static bool all_parts_inactive(const backend::EngineBlock& block);

private:
	/// One unison part of one source through the @ref Source contract.
	static synth::SourceRenderResult render_part(const backend::EngineBlock& block, int32_t u, int32_t s,
	                                             bool stereo_buffer, dsp::Q<31> source_amplitude,
	                                             dsp::Q<31> amplitude_increment, dsp::UQ<32> phase_increment,
	                                             bool do_osc_sync, const dsp::UQ<32>* sync_pos,
	                                             const dsp::UQ<32>* sync_increments, int32_t wave_index_increment,
	                                             bool stereo_unison, dsp::Q<30> amplitude_l, dsp::Q<30> amplitude_r);
};

} // namespace deluge::instruments::classic::audio::engines
