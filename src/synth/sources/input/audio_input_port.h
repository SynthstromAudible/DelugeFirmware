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

import std.compat;
import deluge.dsp.fixed.pitch_shift;

namespace deluge::synth {

/// @brief The port through which the live-input source reads the host's audio input: the frame clock, the codec ring,
/// the plug state and the hop report, so the live-input DSP lives in the library without naming `AudioEngine`.
///
/// The firmware supplies the adapter (`AudioInputAdapter`); a host or test can supply a fake. See
/// `docs/dev/synth_source_ports.md`. The input ring is interleaved stereo, `kInputRingFrameWords` words a frame, from
/// @ref ring_begin to @ref ring_end; @ref ring gives a block's view of it. The histories the shifter reads are the
/// oscillator's own (@ref LiveInputs).
class AudioInputPort {
public:
	virtual ~AudioInputPort() = default;

	/// The monotonic audio frame clock (`AudioEngine::audioSampleTimer`) — the ingest idempotency/staleness key.
	[[nodiscard]] virtual uint32_t sample_time() const = 0;

	/// Is a stereo external input live? (`micPluggedIn || lineInPluggedIn`) — drives the STEREO→L fallback and the
	/// `InputR` channel offset, re-read per block so mid-note plug/unplug behaves as before.
	[[nodiscard]] virtual bool stereo_input_available() const = 0;

	/// The live-input ring read cursor: the first of the current block's interleaved-stereo frames. A read that
	/// passes @ref ring_end goes on from @ref ring_begin (the host owns the ring and its fill and advance).
	[[nodiscard]] virtual const int32_t* ring_read_pos() const = 0;
	/// The first sample of the input ring.
	[[nodiscard]] virtual const int32_t* ring_begin() const = 0;
	/// One past the last sample of the input ring.
	[[nodiscard]] virtual const int32_t* ring_end() const = 0;
	/// @brief The block's view of the input ring, as the live-input kernels read it.
	[[nodiscard]] dsp::fixed::pitch_shift::InputRing ring() const {
		return {.begin = ring_begin(), .end = ring_end(), .read_pos = ring_read_pos(), .now = sample_time()};
	}

	/// Report the time-stretch hops the pitch-shifter performed this block, for the host's per-routine CPU-load
	/// accounting (the pitch-shifter itself stays free of that global; see PitchShifter::render's return value).
	virtual void report_hops(int32_t hops_ended) = 0;
};

} // namespace deluge::synth
