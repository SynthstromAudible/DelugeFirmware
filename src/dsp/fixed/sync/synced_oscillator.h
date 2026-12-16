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

#include "dsp/core/concepts.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/types.h"
#include "dsp/fixed/osc/band_limited_table_oscillator.h"
#include "dsp/fixed/osc/pulse_oscillator.h"
#include "dsp/fixed/osc/table_oscillator.h"
#include "dsp/fixed/sync/sync_windower.h" // Resetter, SyncWindower
#include <optional>
#include <type_traits>

namespace deluge::dsp::fixed {

/// @brief Hard sync, as a component: a block generator that drives a generator kernel.
///
/// It emits the kernel's wave but forces it to restart at every @ref Resetter crossover, crossfading each restart seam
/// with a half-sine — so the audible oscillator is slaved to the master's frequency (the classic "sync" timbre).
/// @p K is a generator kernel with a seekable phase: a `seek(State&, UQ<32>)` event, as @ref TableOscillator,
/// @ref BandLimitedTableOscillator and @ref PulseOscillator have.
///
/// The node holds the kernel (through @ref deluge::dsp::Mono), the resetter, and the audible phase; it is itself a
/// plain @ref block_generator with no vptr. render_block() is written out rather than built from a step, because sync
/// windows are irregular and inherently block-level. It composes a shared @ref SyncWindower (which owns the window
/// split + seam crossfade) and, for each window it yields, restarts the kernel at the window's phase (the kernel
/// carries no position-indexed state, so the window offset is ignored).
///
/// This is the cleaned, exact replacement for the legacy `renderOscSync` plus its
/// 4-sample-overshoot `storageFunction` callback (the windowing/crossfade arithmetic, now in
/// @ref SyncWindower, is transcribed verbatim → bit-identical; the only change is each window is
/// filled to its precise length instead of overshooting into a padded scratch buffer).
template <generator_kernel K>
class SyncedOscillator {
	Mono<K> oscillator_;
	Resetter resetter_;
	UQ<32> phase_; ///< audible oscillator phase; reset to the seam fade position at each crossover
	UQ<32> phase_increment_;
	UQ<32> retrigger_phase_;

public:
	using value_type = Q<31>; ///< Wave samples.

	/// @param settings The kernel's settings: its table and pitch.
	/// @param phase The audible phase to start from.
	/// @param phase_increment The audible per-sample phase step.
	/// @param resetter The master whose crossovers restart the wave.
	/// @param retrigger_phase The phase the wave restarts at.
	SyncedOscillator(const K::Settings& settings, UQ<32> phase, UQ<32> phase_increment, Resetter resetter,
	                 UQ<32> retrigger_phase)
	    : oscillator_{settings}, resetter_{resetter}, phase_{phase}, phase_increment_{phase_increment},
	      retrigger_phase_{retrigger_phase} {}

	/// The audible phase after rendering — what the voice stores back to continue next block.
	[[nodiscard]] UQ<32> phase() const { return phase_; }

	/// @brief Fill @p output with the synced wave, one kernel block per sync window.
	void render_block(dsp::Buffer<Q<31>> output) {
		// Each sync window is just the kernel restarted at the window's phase; the shared windower owns the split +
		// seam crossfade.
		SyncWindower windower{output, resetter_, phase_, phase_increment_, retrigger_phase_};
		while (std::optional<SyncWindower::Window> window = windower.next()) {
			oscillator_.template on<&K::seek>(window->phasor.phase());
			oscillator_.render_block(window->output);
		}
		phase_ = windower.phase();
	}
};
static_assert(block_generator<SyncedOscillator<TableOscillator>>, "a synced table oscillator fills a block");
static_assert(!std::is_polymorphic_v<SyncedOscillator<TableOscillator>>,
              "a synced table oscillator fills a block without a vptr");
static_assert(block_generator<SyncedOscillator<BandLimitedTableOscillator>>,
              "a synced band-limited oscillator fills a block");
static_assert(!std::is_polymorphic_v<SyncedOscillator<BandLimitedTableOscillator>>,
              "a synced band-limited oscillator fills a block without a vptr");
static_assert(block_generator<SyncedOscillator<PulseOscillator>>, "a synced pulse oscillator fills a block");
static_assert(!std::is_polymorphic_v<SyncedOscillator<PulseOscillator>>,
              "a synced pulse oscillator fills a block without a vptr");

} // namespace deluge::dsp::fixed
