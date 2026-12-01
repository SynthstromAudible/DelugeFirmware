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

#include "dsp/fixed/osc/analog/core.h"
#include "dsp/fixed/osc/analog/state.h"
#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>

/// @file
/// @brief Effects: the fixed vocabulary between warps and what they warp, and what a warp is.
///
/// A warp never sees the unit it warps, and a unit never sees a warp: a warp writes effects for its target, and the
/// driver turns its target's effects into the lanes that unit is rendered from. A warp that combines existing effects
/// needs no change anywhere but its row (rows.h). A new kind of effect is a field here and its handling in the driver,
/// once, for every unit.
namespace deluge::dsp::fixed::analog {

/// A hard sync: the unit's phase restarts from 0 between two samples
struct Reset {
	int32_t sample; ///< The first sample after the restart
	float fraction; ///< How long before that sample it restarted, in samples: in [0, 1)
};

/// The most resets a block can have: a warper below Nyquist wraps at most every other sample
inline constexpr size_t kMaxResets = (kMaxBlock / 2) + 1;

/// What the warpers left for one unit, for one block. An empty span means no warp gave it that effect
struct Effects {
	/// FM / PM: added to the phase each sample is read at, UQ32 (2^32 is a cycle; wraps). Every warp's offsets summed
	std::span<const uint32_t> phase_offset;
	/// Sync: where its phase restarts, in time order. Every warp's merged
	std::span<const Reset> resets;
	/// Ring / AM: each sample of the unit's output multiplied by these, after its band limiting. Every warp's
	/// multiplied together
	std::span<const float> output_multiply;
};

/// Collects what the warpers leave for one target over a block, into storage the caller owns
class EffectsBuilder {
public:
	/// @param phase_offset_storage Room for the block's phase offsets, its size rounded up to 4
	/// @param reset_storage Room for kMaxResets resets
	/// @param multiply_storage Room for the block's output multipliers, its size rounded up to 4
	/// @param n The block's length
	EffectsBuilder(std::span<uint32_t> phase_offset_storage, std::span<Reset> reset_storage,
	               std::span<float> multiply_storage, size_t n)
	    : phase_offset_{phase_offset_storage}, resets_{reset_storage}, multiply_{multiply_storage}, n_{n} {}

	/// The target's phase offsets, for a warp to add into. All zero the first time a warp asks for them in a block, so
	/// the first warp to give a target FM starts them and any other adds on top
	[[nodiscard]] std::span<uint32_t> phase_offset() {
		if (!has_phase_offset_) {
			std::fill_n(phase_offset_.begin(), padded(), 0u);
			has_phase_offset_ = true;
		}
		return phase_offset_.first(padded());
	}

	/// The target's phase offsets, for a warp that writes all of them (n rounded up to 4) in one go: @p add says
	/// whether to add to what's there (another warp got there first) or store (it's the first, and nothing's there
	/// yet). Saves the first warp phase_offset()'s zero fill and a load
	[[nodiscard]] std::span<uint32_t> phase_offset_to_write(bool& add) {
		add = has_phase_offset_;
		has_phase_offset_ = true;
		return phase_offset_.first(padded());
	}

	/// Restarts the target's phase. Kept in time order, so a second warp's resets merge with the first's
	void add_reset(Reset reset) {
		if (num_resets_ == resets_.size()) {
			return;
		}
		size_t at = num_resets_++;
		while (at > 0 && resets_[at - 1].sample > reset.sample) {
			resets_[at] = resets_[at - 1];
			at--;
		}
		resets_[at] = reset;
	}

	/// The target's output multipliers, for a warp that writes all of them (n rounded up to 4) in one go: @p multiply
	/// says whether to multiply what's there (another warp got there first) or store (it's the first)
	[[nodiscard]] std::span<float> output_multiply_to_write(bool& multiply) {
		multiply = has_multiply_;
		has_multiply_ = true;
		return multiply_.first(padded());
	}

	/// The effects the warps gave the target
	[[nodiscard]] Effects effects() const {
		return {.phase_offset = has_phase_offset_ ? std::span<const uint32_t>{phase_offset_.first(n_)}
		                                          : std::span<const uint32_t>{},
		        .resets = std::span<const Reset>{resets_.first(num_resets_)},
		        .output_multiply =
		            has_multiply_ ? std::span<const float>{multiply_.first(n_)} : std::span<const float>{}};
	}

	[[nodiscard]] size_t size() const { return n_; }

private:
	[[nodiscard]] size_t padded() const { return (n_ + 3) & ~size_t{3}; }

	std::span<uint32_t> phase_offset_;
	std::span<Reset> resets_;
	std::span<float> multiply_;
	size_t n_;
	size_t num_resets_ = 0;
	bool has_phase_offset_ = false;
	bool has_multiply_ = false;
};

/// The pitch a warper's is worked out from: its target's
struct TargetPitch {
	uint32_t increment; ///< The target's phase increment, UQ32
};

/// What a warp gets to render inside its target's own pass rather than ahead of it (part.cpp's fused warpers): its
/// own block, and where its target's starting from
struct Fusing {
	const BlockParams& params; ///< The warper's
	uint32_t increment;        ///< The warper's
	UnitState& state;          ///< The warper's
	const UnitState& target;   ///< Its target's, before the block
	uint32_t target_increment;
	float per_n; ///< 1 / the block's length
	int32_t n;   ///< The block's length
	/// Null, or where to write where the target read each sample (room for n rounded up to 4): set when the target's
	/// to be band limited, for a warp that band limits it fused (kFusesBandLimited)
	uint32_t* record;
};

/// @p increment times @p ratio (a warper's timbre: its pitch as a ratio of its target's). Kept below Nyquist an octave
/// at a time, so it stays in tune with what it follows
[[gnu::always_inline]] inline uint32_t ratio_increment(uint32_t increment, float ratio) {
	float ratioed = static_cast<float>(increment) * std::max(ratio, 0.f);
	while (ratioed >= 0x1p31f) {
		ratioed *= 0.5f;
	}
	return static_cast<uint32_t>(ratioed);
}

/// Where a unit's samples were read, for a warp that needs its own phase (sync)
struct UnitTrack {
	const uint32_t* phases; ///< Each sample's read phase, or null if they're a plain ramp
	uint32_t before;        ///< The read phase of the sample before the block
	uint32_t start;         ///< For a ramp: sample k was read at start + (k + 1) · increment
	uint32_t increment;
};

/// A unit's rendered block: its samples (float, ±1) and where it read them
struct UnitOutput {
	std::span<const float> samples;
	UnitTrack track;
};

/// A warp type (FM, sync, ring, and later sub, ...):
///  - `Core`: its base shape, an OscillatorCore, rendered by the driver like any oscillator so that a warp can itself
///    be warped (warper 2 on warper 1)
///  - `increment(target, params)`: its pitch, from its target's (TargetPitch)
///  - `feedback(params)`: how much its base shape's output feeds back into its own phase (cycles per unit of output,
///    ramped across the block), 0 for none
///  - `publish(rendered, params, target)`: turns its rendered block (UnitOutput) into effects for its target
///  - optionally `target_increment(target, params)`: the pitch its target plays at, for a warp that sets it (sync: the
///    warper takes its target's pitch, and its target plays at a ratio of that)
template <class W>
concept Warp =
    requires(TargetPitch pitch, const BlockParams& params, const UnitOutput& rendered, EffectsBuilder& target) {
	    requires OscillatorCore<typename W::Core>;
	    { W::increment(pitch, params) } -> std::same_as<uint32_t>;
	    { W::feedback(params) } -> std::same_as<BlockParams::Ramp>;
	    W::publish(rendered, params, target);
    };

} // namespace deluge::dsp::fixed::analog
