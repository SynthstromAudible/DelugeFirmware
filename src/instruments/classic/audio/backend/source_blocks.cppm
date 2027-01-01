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

/// @file
/// @brief The q31 instrument's per-source block inputs, note and release records, and the mixing helpers its sources
/// add into a voice's buffer with: what its backend (backend.h) names for the source contract's per-type blocks.
export module deluge.instruments.classic.audio.backend:source_blocks;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.vca;
import deluge.dsp.fixed.wavetable;
import deluge.instruments.classic.types;

export namespace deluge::instruments::classic::audio::backend {

/// @brief Adds @p value into the buffer sample at @p sample, wrapping.
[[gnu::always_inline]] inline void add_into(dsp::Q<31>* sample, dsp::Q<31> value) {
	*sample = add_wrap(*sample, value);
}

/// @brief Adds @p frame_in into the interleaved stereo frame at @p frame, each channel wrapping.
[[gnu::always_inline]] inline void add_frame(dsp::Q<31>* frame, dsp::StereoSample frame_in) {
	add_into(&frame[0], frame_in.l);
	add_into(&frame[1], frame_in.r);
}

/// @brief Adds @p sample, panned by the amplitudes (2^30 unity), into the interleaved stereo frame at @p frame,
/// wrapping.
[[gnu::always_inline]] inline void add_panned(dsp::Q<31>* frame, dsp::Q<31> sample, dsp::Q<30> amplitude_l,
                                              dsp::Q<30> amplitude_r) {
	add_frame(frame, dsp::panned_mono(sample, amplitude_l, amplitude_r));
}

/// @brief Adds the two channels, each by its amplitude, into the interleaved stereo frame at @p frame, wrapping.
[[gnu::always_inline]] inline void add_panned(dsp::Q<31>* frame, dsp::Q<31> left, dsp::Q<31> right,
                                              dsp::Q<30> amplitude_l, dsp::Q<30> amplitude_r) {
	add_frame(frame, dsp::panned_stereo(left, right, amplitude_l, amplitude_r));
}

/// @brief A voice's portamento position when it is not gliding.
constexpr uint32_t kNoPorta = 0xFFFFFFFF;

/// @brief The already-modulated per-block control values handed to a @ref Source.
///
/// Plain values only — no engine state, and nothing reaching into model/processing/storage (so an engine can
/// be built and unit-tested with zero firmware scaffolding). Pitch/phase is engine state, set when the engine
/// is created/seeded, not passed here.
struct BlockControls {
	deluge::dsp::Ramp amplitude{
	    deluge::dsp::Q<31>{},
	    deluge::dsp::Q<31>{}}; ///< the VCA amplitude ramp (start value + per-sample increment, q31)
	/// When true, VCA-scale the wave and mix it into @c output's prior contents (the normal voice path). When
	/// false, write the raw "standalone" wave straight out (e.g. the ring-mod carrier, which is multiplied later).
	bool apply_amplitude{};
	/// Raw pulse-width modulation: a two's complement Q0.31 word. Zero ⇒ no pulse. Each shape derives its own pulse
	/// behaviour from this: the square turns it into a perfect (ring-modulated) pulse, while the saw/sine/
	/// triangle/analog-square turn it into pulse-width-*as-sync* (the render phase is rewritten and the wave is
	/// hard-synced to its own untouched-rate phase). That derivation lives in the shapes, not here.
	uint32_t pulse_width{};
	/// Raw (re)trigger / sync-reset phase offset. The per-wave tweaks (SINE +3·2^30, SAW +2^31) are applied
	/// inside the shapes, not here.
	uint32_t retrigger_phase{};
	/// present ⇒ **real** hard-sync this block to this master oscillator (its phase + increment, UQ0.32). The
	/// self-sync a pulse-width wave induces is derived in the shape and never appears here.
	std::optional<deluge::dsp::Phasor> sync;
	int32_t cpu_direness{}; ///< snapshot of AudioEngine::cpuDireness — drives the crude↔band-limited
	                        ///< choice (and the analog-saw downgrade) without the engine reaching into processing/
};

/// @brief A source's start at a note-on: what any source may read; each reads its own.
struct SourceNote {
	uint32_t samples_late{};   ///< How far into the note playback starts (a sample's late start)
	int32_t note_code{};       ///< The note after arpeggiation (DX7)
	uint8_t velocity{};        ///< DX7
	int32_t priority_rating{}; ///< The voice's cull rating (a sample ranks its cluster loads by it)
	void* dx_patch{};          ///< A DX7 source's patch, the opaque handle its port takes
	instruments::classic::types::OscType
	    osc_type{}; ///< The source's type as set (a live input latches its channel from it)
};

/// @brief A source's release at the note-off.
struct SourceRelease {
	int32_t priority_rating{}; ///< The voice's cull rating (a sample's loop-end release ranks its loads by it)
};

/// @brief A wavetable source's block inputs: its band data and morph index.
struct WavetableBlock {
	deluge::dsp::fixed::WaveTableData data; ///< The loaded table's bands (storage-independent view); empty for none
	int32_t index_last{};                   ///< The morph index at block start
	int32_t index_increment{};              ///< The morph index's per-sample slope
};

/// @brief A DX7 source's block inputs.
struct Dx7Block {
	int32_t amp_mod_param{}; ///< The amplitude-modulation control (the source's raw pulse-width param)
	bool patch_changed{};    ///< Re-derive the patch state this block
	int32_t note_code{};     ///< The note after arpeggiation
};

/// @brief A sample source's block inputs.
struct SampleBlock {
	uint32_t porta_envelope_pos{kNoPorta};      ///< The voice's portamento position; kNoPorta when not gliding
	int32_t priority_rating{};                  ///< The voice's cull rating (the cache and the reader rank by it)
	dsp::UQ<32> phase_increment_stored_value{}; ///< The phase increment before modulation (the late-start maths)
	bool pitch_mod_disallows_cache{};           ///< A source that can change during the note modulates its pitch
};

/// @brief A live-input source's block inputs.
struct InputBlock {
	int32_t interpolation_buffer_size{}; ///< The pitch shift's interpolation size for this block's increment
};

} // namespace deluge::instruments::classic::audio::backend
