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

#include "dsp/core/fixed_point.h"
#include "dsp/core/mono.h"
#include "dsp/core/stereo_sample.h"
#include "dsp/fixed/granular/granular_kernel.h"
#include "dsp/fixed/noise/cong.h"
#include "effects/mod_fx.h" // RingAllocator
#include "effects/words.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::effects {

/// @brief A type change's allocations: the ones made before the section, and the ring taken back inside it.
struct GranularBlockChange {
	void* acquired_state = nullptr; ///< The kernel's State, allocated when the owner has none.
	void* acquired_ring = nullptr;  ///< A ring (not zeroed), allocated for GRAIN when none was held.
	void* released_ring = nullptr;  ///< A ring taken back by commit, or an acquired one it did not use.
};

/// @brief What entering GRAIN does to the effect's State: the owner kinds differ.
enum class EnterGrain : uint8_t {
	Clear, ///< Stop the grains and begin the first pass again: a sound, whose change to GRAIN clears the effect.
	Keep,  ///< Only take the ring up afresh: a clip or master chain, which keeps the grains and memories.
};

/// @brief What the owner hands render each block.
struct GranularInputs {
	dsp::Q<31> rate;        ///< The rate knob.
	dsp::Q<31> mix;         ///< The mix knob.
	dsp::Q<31> density;     ///< The density knob.
	dsp::Q<31> randomness;  ///< The pitch-randomness knob.
	dsp::Q<31> send_amount; ///< The reverb send amount.
	bool sound;             ///< Whether any sound came in this block.
};

/// @brief An owner's granular effect: the DSP library Granular kernel's State, which lives as long as the owner once it
/// has entered GRAIN, and the 65,536-frame ring (about 512 KB), which is held while the owner's type is GRAIN.
///
/// Both come from the allocator. The State (about 350 bytes) is allocated on the first entry into GRAIN and kept until
/// the owner is destroyed, so the grains, the wet low-pass memories, the first-pass flag and the shutdown countdown
/// survive a stay on another type. The ring is not zeroed when acquired: the kernel reads a slot only once it has
/// been written, so the grains read silence from the rest of it. It is freed on leaving GRAIN. An owner that has never
/// used GRAIN holds nothing.
///
/// A type change runs in three steps around the owner's audio-excluded section: @ref prepare allocates, @ref commit
/// swaps inside it, @ref finish frees. Leaving GRAIN restarts the effect and frees the ring; entering takes up a new
/// ring and, for an owner built with EnterGrain::Clear, clears the effect. A chain's new State renders nothing until
/// its first sounding block, because the chain makes its effect then; a sound's renders from the type change. A
/// chain's soft off, which leaves the type unchanged, calls @ref start_skipping_rendering and keeps the ring.
class Granular {
public:
	using Kernel = dsp::fixed::Granular<>;

	/// @brief Builds an effect holding nothing yet.
	/// @param allocator The allocator the State and ring come from and go back to.
	/// @param enter What entering GRAIN does to the State: CLEAR for a sound, KEEP for a chain.
	Granular(RingAllocator allocator, EnterGrain enter);
	/// @brief Frees the State and the ring.
	~Granular();
	Granular(const Granular&) = delete;
	Granular& operator=(const Granular&) = delete;

	/// @brief Interaction tier, before the section: allocates the State when the owner has none, and a ring (not
	/// zeroed; the kernel reads it as silence) when @p type is GRAIN and none is held. A failed allocation leaves the
	/// effect passing through.
	/// @param type The mod FX type the owner is changing to.
	/// @return The allocations made, for commit and finish.
	[[nodiscard]] GranularBlockChange prepare(ModFxType type) const;
	/// @brief Inside the owner's AudioExcludedSection: takes up the acquired State and ring, or restarts the effect and
	/// hands the ring back when @p type is not GRAIN. An acquired ring is not taken while one is held: it moves to
	/// released_ring.
	/// @param type The mod FX type the owner is changing to.
	/// @param change What prepare returned; receives the ring to free.
	void commit(ModFxType type, GranularBlockChange& change);
	/// @brief After the section: frees what commit took back, and what it did not take.
	/// @param change What commit filled in.
	void finish(GranularBlockChange& change);

	/// @brief Render: the granular effect over @p block in place while sound comes in or the shutdown countdown runs.
	/// Scales @p post_fx_volume (Q27) by 1/√2 then, adds the reverb feed into @p reverb_send (one value per frame),
	/// and restarts the effect when the countdown ends. Passes through when no ring is held.
	/// @details The owner's chain calls this every rendered block while the type in effect is GRAIN, with all four
	/// knobs (ChainCore::render_fx).
	/// @param block The stereo block, processed in place.
	/// @param in The knobs and sound flag for this block.
	/// @param post_fx_volume The owner's post-FX volume, Q27: 2^27 unity; scaled in place.
	/// @param reverb_send The reverb feed, one sample per frame; the effect adds into it.
	/// @param noise The synth's noise stream, which a starting grain draws from.
	/// @pre @p reverb_send holds at least one value per frame of @p block.
	void render(std::span<dsp::StereoSample> block, const GranularInputs& in, dsp::Q<27>& post_fx_volume,
	            std::span<dsp::Q<31>> reverb_send, dsp::fixed::Cong& noise);
	/// @brief Stops the grains and begins the first pass again; no effect without a State.
	void clear();
	/// @brief The owner has gone idle or soft off: the ring is taken up afresh and grains wait until it is half full
	/// again, those sounding going on. The ring is kept. No effect without a State.
	void start_skipping_rendering();
	/// @brief The frames left before the effect restarts: the laps left times the ring's length.
	/// @return The frame count; 0 without a State, negative while it is idle.
	[[nodiscard]] int32_t samples_to_shutdown() const;
	/// @brief The ring laps left before the effect restarts.
	/// @return The laps, or std::nullopt without a State or while it is idle (no shutdown pending).
	[[nodiscard]] std::optional<uint32_t> wraps_to_shutdown() const;
	/// @brief Whether a ring is held.
	/// @return True while the type is GRAIN and the ring is allocated.
	[[nodiscard]] bool holds_ring() const { return ring_ != nullptr; }
	/// @brief The kernel's state, for specs.
	/// @return The state, or null before the first entry into GRAIN.
	[[nodiscard]] const Kernel::State* state() const;

private:
	using Mono = dsp::Mono<Kernel>;

	/// @brief Ends @p state's life as a Mono and hands it back to @p allocator.
	/// @param allocator The allocator the State came from.
	/// @param state The State block.
	static void destroy_state(RingAllocator allocator, void* state);

	/// @brief Event: the effect waits for its first sound, rendering nothing, as a chain's processor, which does not
	/// exist before it, does.
	/// @param state The kernel state to idle.
	static void idle(Kernel::State& state);

	RingAllocator allocator_;
	EnterGrain enter_;
	Mono* mono_ = nullptr;              ///< The State block; kept once allocated.
	dsp::StereoSample* ring_ = nullptr; ///< The ring block, while the type is GRAIN.
};

} // namespace deluge::effects
