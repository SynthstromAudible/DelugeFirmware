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
/// @brief The q31 Deluge instrument's numeric backend, @ref Fixed, and the source and engine contracts instantiated
/// over it under their plain names (@ref Source, @ref Engine, …).
export module deluge.instruments.classic.audio.backend:fixed;

import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.synth.engine;
import deluge.synth.source;
import :block_values;
import :source_blocks;

// global-module attachment: backend forward-declares these types; the cycle is removed in classic's rewrites
export extern "C++" {
	namespace deluge::instruments::classic::audio::controls {
	struct DualSourceControls;
	struct FmControls;
	struct Dx7Controls;
	struct SourceLevels;
	} // namespace deluge::instruments::classic::audio::controls
	namespace deluge::instruments::classic::audio::voicing {
	struct UnisonPart;
	struct SoundConfig;
	} // namespace deluge::instruments::classic::audio::voicing
	namespace deluge::synth {
	struct VoiceBlock;
	struct NoteSetup;
	struct ReleaseInfo;
	} // namespace deluge::synth
}

export namespace deluge::instruments::classic::audio::backend {

/// @brief The numeric backend of the q31 Deluge instrument: what @ref BasicSource and @ref BasicEngine are built over.
/// A float instrument defines its own backend with the same member names (float samples and controls, its own
/// per-type blocks, voice and controls) and instantiates the same contracts; the Deluge instrument instantiates them
/// over this one only.
struct Fixed {
	using Sample = dsp::Q<31>; ///< A sample
	using Level = dsp::Q<31>;  ///< A level or amplitude, or its per-sample increment
	using Pan = dsp::Q<30>;    ///< A pan gain: unity at 2^30
	using Phase = dsp::UQ<32>; ///< A phase or phase increment, one cycle at 2^32

	// A source's per-block inputs beyond the common ones
	using OscillatorControls = BlockControls;
	using Wavetable = WavetableBlock;
	using Dx7 = Dx7Block;
	using SampleInputs = SampleBlock;
	using Input = InputBlock;

	// The voice an engine plays and the controls it derives for each engine family
	using UnisonPart = voicing::UnisonPart;
	using Levels = controls::SourceLevels;
	using BlockValues = backend::BlockValues;
	using VoiceInputs = synth::VoiceBlock;
	using Setup = synth::NoteSetup;
	using SoundConfig = voicing::SoundConfig;
	using Release = synth::ReleaseInfo;
	using DualSourceControls = controls::DualSourceControls;
	using FmControls = controls::FmControls;
	using Dx7Controls = controls::Dx7Controls;

	// What a source draws its noise from, and the records it starts and releases a note with
	using Noise = dsp::fixed::Cong;
	using SourceNote = backend::SourceNote;
	using SourceRelease = backend::SourceRelease;
};

/// The source and engine contracts over the q31 backend
using SyncMaster = synth::BasicSyncMaster<Fixed>;
using SourceBlock = synth::BasicSourceBlock<Fixed>;
using Source = synth::BasicSource<Fixed>;
using EngineNote = synth::BasicEngineNote<Fixed>;
using EngineBlock = synth::BasicEngineBlock<Fixed>;
using SoundStage = synth::BasicSoundStage<Fixed>;
using Engine = synth::BasicEngine<Fixed>;

} // namespace deluge::instruments::classic::audio::backend
