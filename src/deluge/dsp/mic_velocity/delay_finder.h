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

#include <array>
#include <cstdint>

/// Finds how long the speakers take to reach the internal mic, for mic velocity's speaker calibration.
///
/// While the Deluge plays a burst of noise (or anything else) through its outputs, this correlates what was sent with
/// what the mic heard at every delay up to 64 ms (enough for monitors a few metres off, plus their own processing).
/// Both are first-differenced first, so strong, slowly changing low frequencies don't smear the peak. The delay is the
/// one that stands out. Run only while calibrating, so it can afford to correlate every lag on every sample.
namespace deluge::dsp::mic_velocity {

class DelayFinder {
public:
	/// The longest delay looked for, in decimated samples (5.5 kHz): 64 ms
	static constexpr int32_t kMaxLag = 352;
	/// A delay is found when its correlation (normalised) is at least this (unrelated sound reaches ~0.05), and this
	/// many times the average away from it (beyond kNeighbourhood either side: the path spreads the peak itself)
	static constexpr float kMinCorrelation = 0.1f;
	static constexpr float kMinStandOut = 4.f;
	static constexpr int32_t kNeighbourhood = 16;

	void reset();

	/// One decimated sample: what the mic heard, and what was sent to the codec for the same moment
	void process(float mic, float sent);

	struct Result {
		int32_t delay;     ///< Decimated samples from sent to heard, or -1 if none stood out
		float correlation; ///< At the delay, normalised
		float standOut;    ///< How many times the average away from it
	};
	[[nodiscard]] Result result() const;

private:
	static constexpr int32_t kHistory = kMaxLag + 1;
	// Sent samples, newest first, twice over so the newest kHistory are always contiguous
	std::array<float, kHistory * 2> sent_{};
	int32_t pos_ = 0;
	std::array<float, kMaxLag> correlation_{};
	float micPower_ = 0;
	float sentPower_ = 0;
	float previousMic_ = 0;
};

} // namespace deluge::dsp::mic_velocity
