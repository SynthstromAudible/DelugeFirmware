/*
 * Copyright © 2014-2023 Synthstrom Audible Limited, 2026 Synthstrom Audible Limited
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

export module deluge.instruments.classic.audio.engines:ring_mod;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.wavetable;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.sources;
import deluge.instruments.classic.types;
import deluge.synth.engine;
import :dual_source;

// global-module attachment: engine_table forward-declares this type; the cycle is removed in classic's rewrites
// NOLINTBEGIN(misc-use-internal-linkage): the block exports them; the check misses an export of a linkage block
export extern "C++" {
	namespace deluge::instruments::classic::audio::engines {

	/// @brief The ring-mod engine: each unison part renders both sources' raw waves, source 1 optionally hard-synced to
	/// source 0, multiplies them and pans the product into the voice's buffer, beside the noise source.
	class RingModEngine : public DualSourceEngine {
	public:
		/// One source of one unison part, ready to render raw.
		struct RingSource {
			sources::SourceSlot* part{};   ///< holds the oscillator (VA, wavetable or supersaw) the note built
			dsp::UQ<32> phase_increment{}; ///< already pitch-adjusted
			int32_t pulse_width{};         ///< the source's pulse width, pre-shifted (no-op unless square)
			deluge::dsp::fixed::WaveTableData
			    wave_table;                 ///< the loaded table's bands (wavetable component only), else empty
			int32_t wave_index_last{};      ///< the wavetable morph index at block start
			int32_t wave_index_increment{}; ///< its per-sample slope
			instruments::classic::types::OscType osc_type{}; ///< selects the per-wave amplitude compensation
			uint32_t retrigger_phase{}; ///< the source's retrigger phase, kFreeRunningPhase when it runs free
		};

		/// Starts the note; a source that cannot sound fails it, as ring-mod needs both.
		bool note_on(const backend::EngineNote& note) override;
		/// Renders @p block's noise (or clears its buffer), then adds the ring-mod, and stores the wavetable indexes
		/// the next block starts from. The unison parts render in ascending frequency, so one too high to render ends
		/// the rest.
		synth::EngineRenderResult render(const backend::EngineBlock& block) override;

		/// @brief The level the two sources' product is scaled by: 2^27, times the filters' Q28 gain (2^28 unity) when
		/// there are filters, then doubled for a saw source and quadrupled for a wavetable or supersaw one, as those
		/// waves render smaller.
		[[nodiscard]] static dsp::Q<31> level(bool has_filters, dsp::Q<28> filter_gain,
		                                      instruments::classic::types::OscType source0,
		                                      instruments::classic::types::OscType source1);

	private:
		/// Renders each unison part; stops at the first too high to render.
		static void
		render_parts(const backend::EngineBlock& block,
		             const std::array<dsp::UQ<32>, instruments::classic::types::kMaxNumVoicesUnison>& sync_pos,
		             const std::array<int32_t, instruments::classic::types::kNumSources>& wave_index_increments);
		/// Render one unison part of the ring-mod, *adding* into @p osc_buffer. Source 0 is the hard-sync master (its
		/// phase @p osc_sync_pos, its increment @p src0's); sync is applied to source 1 only when @p do_osc_sync.
		/// @p scratch0, @p scratch1 and @p sync_scratch are the voice's (each ≥ @p num_samples).
		static void render_unison_part(const RingSource& src0, const RingSource& src1, bool do_osc_sync,
		                               dsp::UQ<32> osc_sync_pos, bool has_filters, int32_t cpu_direness,
		                               dsp::Q<28> filter_gain, dsp::Q<30> unison_amplitude_l,
		                               dsp::Q<30> unison_amplitude_r, bool stereo_unison, dsp::Q<31>* osc_buffer,
		                               int32_t num_samples, dsp::Q<31>* scratch0, dsp::Q<31>* scratch1,
		                               std::span<dsp::Q<31>> sync_scratch);
	};

	} // namespace deluge::instruments::classic::audio::engines
}
// NOLINTEND(misc-use-internal-linkage)
