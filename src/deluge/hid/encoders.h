/*
 * Copyright © 2020-2023 Synthstrom Audible Limited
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

#include "OSLikeStuff/scheduler_api.h"
#include "hid/encoder_acceleration.h"
#include "hid/encoder_quadrature.h"
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace deluge::hid::encoders {

/// Black function encoders (SCROLL_X/Y, TEMPO, SELECT) are detented.
/// Four quadrature edges = one detent click. The decoder confirms each edge one edge late,
/// so the first click needs three confirmed edges, continuing needs four, and a
/// reversal needs two (the pending edge is retraced before reverse edges confirm).
/// Partial reverse travel cancels on returning to the detent, without undoing the
/// reported click or discarding forward progress.
///
/// These thresholds only line up with the physical clicks if the decoder starts at the
/// detent's resting pin state; see initializeDecoderAtBoot().
class DetentedEncoder {
public:
	/// Black encoders rest in a detent with both contacts open (A and B pulled high), as 1.x assumed.
	static constexpr bool kRestA = true;
	static constexpr bool kRestB = true;

	DetentedEncoder() = default;
	DetentedEncoder(const DetentedEncoder&) = delete;
	DetentedEncoder& operator=(const DetentedEncoder&) = delete;

	void apply_edges(int8_t edges) {
		edge_accumulator += edges;
		int32_t ticks = 0;
		while (edge_accumulator >= positiveThreshold()) {
			edge_accumulator -= positiveThreshold();
			last_direction_ = 1;
			++ticks;
		}
		while (edge_accumulator <= -negativeThreshold()) {
			edge_accumulator += negativeThreshold();
			last_direction_ = -1;
			--ticks;
		}
		pos.fetch_add(ticks, std::memory_order_relaxed);
	}

	/// True if any detent steps are waiting to be consumed.
	bool pending() const { return pos.load(std::memory_order_relaxed) != 0; }

	/// Returns the accumulated signed detent count and resets pos to 0.
	int32_t take() { return pos.exchange(0, std::memory_order_relaxed); }

	/// Puts a value back (used by the SD card-routine retry path).
	/// fetch_add rather than store so a detent that arrived from the IRQ since take() isn't clobbered.
	void restore(int32_t val) { pos.fetch_add(val, std::memory_order_relaxed); }

private:
	int32_t positiveThreshold() const { return last_direction_ == 0 ? 3 : (last_direction_ == 1 ? 4 : 2); }
	int32_t negativeThreshold() const { return last_direction_ == 0 ? 3 : (last_direction_ == -1 ? 4 : 2); }

	int8_t last_direction_ = 0;   ///< Direction of the last reported detent, not the last electrical edge.
	int32_t edge_accumulator = 0; ///< Accumulates quadrature edges until we have a full detent click.
	std::atomic_int32_t pos = 0;  ///< Written by the IRQ (apply_edges), drained by the encoder task.
};

/// Sets a decoder's starting state at boot from the pins as read then.
/// Detented encoders ignore that read and start from their resting state: DetentedEncoder counts clicks from the
/// starting state, so a read that catches contact bounce or an unsettled input would leave every click out of step
/// until the next reboot, making the first click after each reversal do nothing. Continuous encoders have no resting
/// state, so they start from the pins as read.
inline void initializeDecoderAtBoot(QuadratureDecoder& decoder, bool detented, bool pinA, bool pinB) {
	if (detented) {
		decoder.initialize(DetentedEncoder::kRestA, DetentedEncoder::kRestB);
	}
	else {
		decoder.initialize(pinA, pinB);
	}
}

/// Gold mod encoders (MOD_0, MOD_1) are continuous, and accumulate raw edges for velocity.
/// Four quadrature edges per cycle, matching 1.x.
class ContinuousEncoder {
public:
	ContinuousEncoder() = default;
	ContinuousEncoder(const ContinuousEncoder&) = delete;
	ContinuousEncoder& operator=(const ContinuousEncoder&) = delete;

	void apply_edges(int8_t edges) { pos.fetch_add(edges, std::memory_order_relaxed); }

	/// True if any ticks are waiting to be consumed.
	bool pending() const { return pos.load(std::memory_order_relaxed) != 0; }

	/// Drain accumulated movement, applying any center resistance before acceleration.
	int8_t take() {
		int8_t offset = pos.exchange(0, std::memory_order_relaxed);
		if (hold_at_center_ && offset != 0) {
			// Spend one physical edge leaving center, before applying acceleration.
			offset += offset > 0 ? -1 : 1;
			clearCenterHold();
		}
		return offset;
	}

	/// Stop an accelerated turn at a parameter's center on the way across.
	static constexpr int32_t stopAtCenter(int32_t previous, int32_t target, int32_t center) {
		if ((previous < center && target > center) || (previous > center && target < center)) {
			return center;
		}
		return target;
	}

	void holdAtCenter() {
		hold_at_center_ = true;
		acceleration_.reset();
	}

	void clearCenterHold() { hold_at_center_ = false; }

	/// Apply gold-knob acceleration to the drained movement.
	int32_t scaledOffset(int8_t offset);

private:
	std::atomic_int8_t pos = 0; ///< Written by the IRQ (apply_edges), drained by the encoder task.
	EncoderAcceleration acceleration_;
	bool hold_at_center_ = false;
};

// ── Named encoder globals ─────────────────────────────────────────────────

extern DetentedEncoder scrollY;
extern DetentedEncoder scrollX;
extern DetentedEncoder tempo;
extern DetentedEncoder select;
extern ContinuousEncoder mod0; ///< lower gold encoder
extern ContinuousEncoder mod1; ///< upper gold encoder

// ── Array-index access for iteration ─────────────────────────────────────

constexpr size_t kNumFunctionEncoders = 4;
constexpr size_t kNumModEncoders = 2;

DetentedEncoder& functionEncoderAt(size_t i); ///< 0=scrollY 1=scrollX 2=tempo 3=select
ContinuousEncoder& modEncoderAt(size_t i);    ///< 0=mod0 1=mod1

// ── Lifecycle ─────────────────────────────────────────────────────────────

void init();
void poll_encoder_pins();

/// Scheduler task ID. A-edge IRQs make it immediately runnable while its regular cadence polls B-only transitions.
/// Set by registerTasks().
extern TaskID EncoderTaskID;

} // namespace deluge::hid::encoders
