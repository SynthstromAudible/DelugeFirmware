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
#include "dsp/fixed/mod_fx/mod_fx_kernel.h"
#include "dsp/fixed/noise/cong.h"
#include "effects/param_fragment.h"
#include "effects/params.h"
#include "effects/words.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::effects {

/// @brief How an owner gives its mod FX memory: the app's heap, or a test's.
struct RingAllocator {
	void* (*allocate)(std::size_t bytes); ///< Null when out of memory.
	void (*release)(void* block);
};

/// @brief A type change's ring: the one allocated before the section, and the one taken back inside it.
struct RingChange {
	dsp::StereoSample* acquired = nullptr; ///< Allocated and zeroed for a ring type when none was held.
	dsp::StereoSample* released = nullptr; ///< Taken back by commit; freed by finish.
};

/// @brief What the owner hands render each block.
struct ModFxInputs {
	ModFxType active;    ///< The type in effect this block: NONE in a chain's soft off.
	dsp::UQ<32> rate;    ///< The rate param's final value, per frame.
	dsp::Q<31> depth;    ///< The depth param's final value.
	dsp::Q<31> offset;   ///< The offset knob.
	dsp::Q<31> feedback; ///< The feedback knob.
	bool stereo;         ///< Whether the render is in stereo.
	bool sound;          ///< Whether any sound came in this block.
};

/// @brief Whether @p type runs over a ring: chorus, stereo chorus, dimension, flanger or warble.
/// @param type The mod FX type.
/// @return True for a ring type.
[[nodiscard]] constexpr bool is_ring_type(ModFxType type) {
	switch (type) {
	case ModFxType::Chorus:
	case ModFxType::ChorusStereo:
	case ModFxType::Dimension:
	case ModFxType::Flanger:
	case ModFxType::Warble:
		return true;
	default:
		return false;
	}
}

/// @brief The kernel mode for @p type (not NONE or GRAIN) in stereo or mono.
/// @param type The mod FX type.
/// @param stereo Whether the render is in stereo.
/// @return The kernel mode.
[[nodiscard]] constexpr dsp::fixed::ModFx<>::Mode mod_fx_mode(ModFxType type, bool stereo) {
	using Mode = dsp::fixed::ModFx<>::Mode;
	switch (type) {
	case ModFxType::Dimension:
		return Mode::DIMENSION;
	case ModFxType::Flanger:
		return stereo ? Mode::FLANGER : Mode::FLANGER_MONO;
	case ModFxType::Warble:
		return stereo ? Mode::WARBLE : Mode::WARBLE_MONO;
	case ModFxType::Phaser:
		return Mode::PHASER;
	default: // CHORUS, CHORUS_STEREO
		return stereo ? Mode::CHORUS : Mode::CHORUS_MONO;
	}
}

/// @brief How long @p type rings on once its input stops, in frames: a comb type's tail (a chorus's or a dimension's
/// ring, a feedback type's longer), 0 for NONE and GRAIN (the granular processor reports its own).
[[nodiscard]] constexpr int32_t mod_fx_tail_frames(ModFxType type) {
	if (type == ModFxType::None || type == ModFxType::Grain) {
		return 0;
	}
	return dsp::fixed::ModFx<>::tail_frames(mod_fx_mode(type, true));
}

/// @brief An owner's mod FX: the DSP library mod FX kernel, the 4 KB ring it reads through an allocator, the soft off
/// and the pass-through of a ring type that holds no ring.
///
/// A ring type's change runs in three steps around the owner's audio-excluded section: @ref prepare allocates, @ref
/// commit swaps the kernel's ring inside the section, @ref finish frees. A change to a type that needs a ring while one
/// is held changes nothing.
class ModFx {
public:
	/// @brief The mod FX's params' stored words (Q31 knob positions).
	struct Words {
		int32_t rate;
		int32_t depth;
		int32_t offset;
		int32_t feedback;
		bool operator==(const Words&) const = default;
	};

	/// @brief The block's param values.
	struct Params {
		dsp::UQ<32> rate;    ///< per frame
		dsp::Q<31> depth;    ///< the final value
		dsp::Q<31> offset;   ///< as stored
		dsp::Q<31> feedback; ///< as stored
	};

	/// @brief The mod FX's params, in @ref Words order. Neutrals: the rate UQ0.32 per frame, the depth Q31.
	static constexpr std::array<EffectParam, 4> kParams = params::kModFxParams;

	/// @brief The block's param values from the params' words.
	/// @param words The stored words.
	/// @return The param values.
	[[nodiscard]] static Params params_from(const Words& words) {
		// The final values are words: the rate's UQ0.32 per frame, the rest Q31.
		return {
		    .rate = dsp::UQ<32>::from_raw(static_cast<uint32_t>(final_value(kParams[0], words.rate))),
		    .depth = dsp::Q<31>::from_raw(final_value(kParams[1], words.depth)),
		    .offset = dsp::Q<31>::from_raw(final_value(kParams[2], words.offset)),
		    .feedback = dsp::Q<31>::from_raw(final_value(kParams[3], words.feedback)),
		};
	}

	using Kernel = dsp::fixed::ModFx<>;

	/// @brief Takes the allocator the ring comes from and goes back to.
	/// @param allocator The allocator for the ring.
	explicit ModFx(RingAllocator allocator);
	/// @brief Frees the ring.
	~ModFx();
	ModFx(const ModFx&) = delete;
	ModFx& operator=(const ModFx&) = delete;

	/// @brief Interaction tier, before the section: allocates and zeroes the ring @p type needs when none is held.
	/// A failed allocation leaves no ring, and the type's effect then passes through.
	/// @param type The mod FX type the owner is changing to.
	/// @return The allocation made, for commit and finish.
	[[nodiscard]] RingChange prepare(ModFxType type) const;
	/// @brief Inside the owner's AudioExcludedSection: hands the kernel the acquired ring, or takes the held one back
	/// when @p type needs none. An acquired ring is not taken while one is held: it moves to released.
	/// @param type The mod FX type the owner is changing to.
	/// @param change What prepare returned; receives the ring to free.
	void commit(ModFxType type, RingChange& change);
	/// @brief After the section: frees what commit took back, and an acquired ring commit did not take.
	/// @param change What commit filled in.
	void finish(RingChange& change);

	/// @brief Render: the mod FX over @p block in place, multiplying @p post_fx_volume (Q27) by the type's gain
	///        when a sound comes in and the type is an effect (not NONE or grain).
	/// @param block The stereo block, processed in place.
	/// @param in The type and knobs for this block.
	/// @param post_fx_volume The owner's post-FX volume, Q27: 2^27 unity; scaled in place.
	/// @param noise The synth's noise stream, which the warblers draw their targets from.
	void render(std::span<dsp::StereoSample> block, const ModFxInputs& in, dsp::Q<27>& post_fx_volume,
	            dsp::fixed::Cong& noise);
	/// @brief Advances the LFO by @p frames at @p rate (UQ0.32 per frame) while the owner skips rendering.
	/// @param frames How many frames to advance.
	/// @param rate The LFO rate, UQ0.32 per frame.
	void tick(int32_t frames, dsp::UQ<32> rate);
	/// @brief Clears the ring when one is held and the owner is not in a soft off, otherwise the phaser's memories.
	void clear_memory();
	/// @brief Whether a ring is held.
	/// @return True if a ring is held.
	[[nodiscard]] bool holds_ring() const { return mono_.state().ring != nullptr; }
	/// @brief The kernel's state, for specs.
	/// @return The state.
	[[nodiscard]] const Kernel::State& state() const { return mono_.state(); }

private:
	RingAllocator allocator_;
	dsp::Mono<Kernel> mono_;
	std::optional<Kernel::Settings> settings_; ///< The last configured settings.
	/// Whether the owner has rendered a type with no ring since the ring was last zeroed or handed over: set by such
	/// a render, which includes a chain's soft off (the type unchanged, the ring kept), cleared by zeroing the ring or
	/// by committing a freshly zeroed one. While set, the ring is treated as freed: a
	/// ring type's render zeroes the ring first, and clear_memory clears the phaser's memories.
	bool soft_off_ = false;
	/// The frames rendered since sound last came in, held once past the longest tail: a tail rings on until its
	/// length has passed (main #5385).
	int32_t frames_without_input_ = 0;
};

} // namespace deluge::effects
