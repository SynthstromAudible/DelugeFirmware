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

export module deluge.instruments.classic.audio.sources:dx7;

import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.ports;
import deluge.synth.source;

export namespace deluge::instruments::classic::audio::sources {

/// @brief The DX7 (MSFA FM) source for one voice-source — a @ref backend::Source over an
/// injected
/// @ref DxVoicePort.
///
/// App-free: it holds only the port (the firmware's pooled `dx7::Voice` adapter lives behind it) and contributes the
/// bespoke per-unison amplitude/stereo sum in @ref render; the FM compute + the pooled-voice lifecycle are
/// the port's job. The preset patch flows through @ref note_on as an opaque handle (never dereferenced here). See
/// `docs/dev/synth_source_ports.md`.
class DX7Source : public backend::Source {
	ports::DxVoicePort* dx_; ///< the injected FM-voice port (a firmware adapter); not owned

public:
	constexpr explicit DX7Source(ports::DxVoicePort* dx) : dx_{dx} {}
	/// Plays through @p dx, which must outlive this source.
	constexpr void bind_port(ports::DxVoicePort* dx) { dx_ = dx; }
	/// @brief The port it plays through; null when unbound.
	[[nodiscard]] constexpr ports::DxVoicePort* port() const { return dx_; }

	/// Solicits and starts the FM voice for this note with the note's patch (an opaque preset handle). @return false
	/// if the pool is empty.
	constexpr bool note_on(const backend::SourceNote& note) override {
		return dx_->note_on(note.dx_patch, note.note_code, note.velocity);
	}

	/// Returns the pooled FM voice (no-op if none held).
	constexpr void unassign(bool /*deleting_song*/) override {
		if (dx_ != nullptr) {
			dx_->unassign();
		}
	}

	/// Note-off: begins the release of all operators.
	constexpr bool release(const backend::SourceRelease& /*release*/) override {
		dx_->keyup();
		return true;
	}

	/// Renders this DX7 source's contribution into @c block.osc_buffer (the per-unison amplitude/stereo sum over the
	/// port's FM block), reporting Unassign once the FM voice has ended.
	synth::SourceRenderResult render(const backend::SourceBlock& block) override;
};

} // namespace deluge::instruments::classic::audio::sources
