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

/// @file
/// @brief The q31 Deluge instrument's numeric backend, @ref Fixed, and the source and engine contracts instantiated
/// over it under their plain names (@ref Source, @ref Engine, …).

#include "synth/engines/engine.h"
#include "synth/sources/source.h"
import deluge.dsp.core;
import deluge.dsp.fixed.noise;

namespace deluge::synth {

struct BlockControls;
struct WavetableBlock;
struct Dx7Block;
struct SampleBlock;
struct InputBlock;
struct DualSourceControls;
struct FmControls;
struct Dx7Controls;
struct UnisonPart;
struct SourceLevels;
struct BlockValues;
struct VoiceBlock;
struct NoteSetup;
struct SoundConfig;
struct ReleaseInfo;
struct SourceNote;
struct SourceRelease;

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
	using OscillatorControls = synth::BlockControls;
	using Wavetable = synth::WavetableBlock;
	using Dx7 = synth::Dx7Block;
	using SampleInputs = synth::SampleBlock;
	using Input = synth::InputBlock;

	// The voice an engine plays and the controls it derives for each engine family
	using UnisonPart = synth::UnisonPart;
	using Levels = synth::SourceLevels;
	using BlockValues = synth::BlockValues;
	using VoiceInputs = synth::VoiceBlock;
	using Setup = synth::NoteSetup;
	using SoundConfig = synth::SoundConfig;
	using Release = synth::ReleaseInfo;
	using DualSourceControls = synth::DualSourceControls;
	using FmControls = synth::FmControls;
	using Dx7Controls = synth::Dx7Controls;

	// What a source draws its noise from, and the records it starts and releases a note with
	using Noise = dsp::fixed::Cong;
	using SourceNote = synth::SourceNote;
	using SourceRelease = synth::SourceRelease;
};

/// The source and engine contracts over the q31 backend
using SyncMaster = BasicSyncMaster<Fixed>;
using SourceBlock = BasicSourceBlock<Fixed>;
using Source = BasicSource<Fixed>;
using EngineNote = BasicEngineNote<Fixed>;
using EngineBlock = BasicEngineBlock<Fixed>;
using SoundStage = BasicSoundStage<Fixed>;
using Engine = BasicEngine<Fixed>;

} // namespace deluge::synth
