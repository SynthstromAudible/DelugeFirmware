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

#include "dsp/mic_velocity/delay_finder.h"
#include <cmath>

namespace deluge::dsp::mic_velocity {

void DelayFinder::reset() {
	sent_.fill(0);
	pos_ = 0;
	correlation_.fill(0);
	micPower_ = sentPower_ = 0;
	previousMic_ = 0;
}

void DelayFinder::process(float mic, float sent) {
	// Newest first: sent_[pos_ + k] is the sample from k samples ago, for k < kHistory
	pos_ = (pos_ + kHistory - 1) % kHistory;
	sent_[pos_] = sent;
	sent_[pos_ + kHistory] = sent;
	float const* const s = &sent_[pos_];

	float const micDifference = mic - previousMic_;
	previousMic_ = mic;
	for (int32_t l = 0; l < kMaxLag; l++) {
		correlation_[l] += micDifference * (s[l] - s[l + 1]);
	}
	float const sentDifference = s[0] - s[1];
	micPower_ += micDifference * micDifference;
	sentPower_ += sentDifference * sentDifference;
}

DelayFinder::Result DelayFinder::result() const {
	float peak = 0;
	int32_t lag = -1;
	for (int32_t l = 0; l < kMaxLag; l++) {
		float const c = std::abs(correlation_[l]);
		if (c > peak) {
			peak = c;
			lag = l;
		}
	}
	float sum = 0;
	int32_t count = 0;
	for (int32_t l = 0; l < kMaxLag; l++) {
		if (std::abs(l - lag) > kNeighbourhood) {
			sum += std::abs(correlation_[l]);
			count++;
		}
	}
	float const mean = count > 0 ? sum / count : peak;
	Result result{
	    .delay = -1,
	    .correlation = peak / std::sqrt(micPower_ * sentPower_ + 1e-30f),
	    .standOut = peak / (mean + 1e-30f),
	};
	if (lag >= 0 && result.correlation >= kMinCorrelation && result.standOut >= kMinStandOut) {
		result.delay = lag;
	}
	return result;
}

} // namespace deluge::dsp::mic_velocity
