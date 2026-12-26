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
/// @brief The L1 **Source** contract (the per-source render tier of Phasor → Osc → Source → Engine → Voice →
/// Instrument): one @ref BasicSource renders one voice's worth of a single sound source (an oscillator, the wavetable,
/// FM, a sample, …) into a block, given the already-modulated control values for that block. This is the seam that
/// renders every `OscType` through composable, host-constructible objects — the MI macro-oscillator "engine" idea at
/// the right altitude ("Engine" itself is reserved for the *coordinator* tier above). Per-source state (phase,
/// feedback, sample position) lives *in the concrete source* (e.g. a @ref deluge::dsp::Phasor member); the app hands
/// down only the modulated numbers, never references upward. The contract names no numeric backend: it is a template
/// over one (@p B), which supplies every sample, control, note and block type.
export module deluge.synth.source;

import std.compat;

export namespace deluge::synth {

/// @brief The uniform outcome of rendering one @ref Source for one unison part, folding the per-engine return
/// conventions (sample's status / DX7's active-bool / the void oscillator paths) into one: keep sounding
/// (Active), unassign this source now (Unassign), or skip this unison part without unassigning (Skip — the
/// sample late-start "wait" + the osc-sync freq-too-high cases). The single uniform seam the per-source dispatch
/// folds onto.
enum class SourceRenderResult { Active, Unassign, Skip };

/// @brief The master oscillator a slave hard-syncs to for one block.
template <class B>
struct BasicSyncMaster {
	B::Phase phase{};     ///< The master's phase at block start
	B::Phase increment{}; ///< The master's phase increment; 0 when it is too high to render
};

/// @brief Everything a @ref BasicSource renders one unison part of one block from: already-computed values only, no
/// engine state and nothing of the app. Each source reads the common part and its own per-type block.
template <class B>
struct BasicSourceBlock {
	B::Sample* osc_buffer{};                ///< Destination the source adds into (interleaved when @ref stereo_buffer)
	int32_t num_samples{};                  ///< Samples to render
	bool stereo_buffer{};                   ///< @ref osc_buffer is interleaved stereo: render mono, then pan
	bool stereo_unison{};                   ///< This unison part is panned
	B::Pan amplitude_l{};                   ///< The unison part's left pan gain
	B::Pan amplitude_r{};                   ///< The unison part's right pan gain
	B::Level source_amplitude{};            ///< The VCA amplitude at block start
	B::Level amplitude_increment{};         ///< The VCA amplitude's per-sample increment
	B::Phase phase_increment{};             ///< The source's pitch
	std::optional<BasicSyncMaster<B>> sync; ///< Present: hard-sync to this master this block (oscillators only)
	B::OscillatorControls controls{};       ///< The oscillator controls (amplitude, pulse width, sync, cpu direness)
	/// The work buffer when @ref stereo_buffer: an oscillator renders its mono block into its first @ref num_samples
	/// samples, a stereo-unison sample its stereo block into all of it (2 × SSI_TX_BUFFER_NUM_SAMPLES samples).
	std::span<typename B::Sample> stereo_scratch;
	B::Sample* sync_scratch{}; ///< The oscillator hard-sync work buffer
	B::Noise* noise{};         ///< The synth's noise stream (a live input's pitch shift draws from it)
	B::Wavetable wavetable{};
	B::Dx7 dx7{};
	B::SampleInputs sample{};
	B::Input input{};
};

/// @brief The L1 **Source** contract: one generator in one slot of one unison part, over the numeric backend @p B.
/// Stateful: phase, feedback and playback position live in the concrete source and persist across calls.
template <class B>
class BasicSource {
public:
	BasicSource() = default;
	BasicSource(const BasicSource&) = default;
	BasicSource& operator=(const BasicSource&) = default;
	BasicSource(BasicSource&&) = default;
	BasicSource& operator=(BasicSource&&) = default;
	virtual ~BasicSource() = default;

	/// Starts the source for a note. @return false when the note cannot play.
	virtual bool note_on(const B::SourceNote& /*note*/) { return true; }
	/// Renders one block of @p block into @c block.osc_buffer. @return the source's outcome.
	virtual SourceRenderResult render(const BasicSourceBlock<B>& block) = 0;
	/// The note-off. @return false when the source ends now (a sample with no loop end left to play out).
	virtual bool release(const B::SourceRelease& /*release*/) { return true; }
	/// Lets go of whatever the source holds for its note (a reader, a pooled voice, a pitch shifter).
	virtual void unassign(bool /*deleting_song*/) {}
	/// An oscillator source's phase, which osc sync reads from the master; none for other sources.
	[[nodiscard]] virtual std::optional<typename B::Phase> current_phase() const { return std::nullopt; }
	/// Advances an oscillator source's phase by @p delta (a skipped osc-sync master still runs).
	virtual void advance_phase(B::Phase /*delta*/) {}
	/// Whether the source processes the other slot's audio rather than generating its own (a modal resonator
	/// excited by the other slot). Declared for the exciter→resonator engines to come; no source is one yet, and no
	/// engine hands one audio.
	[[nodiscard]] virtual bool takes_input() const { return false; }
};

} // namespace deluge::synth
