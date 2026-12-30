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
#include "processing/live/audio_input_adapter.h"
#include "processing/engines/audio_engine.h"
import deluge.dsp.fixed.timestretch;
import std.compat;

uint32_t AudioInputAdapter::sample_time() const {
	return AudioEngine::audioSampleTimer;
}

bool AudioInputAdapter::stereo_input_available() const {
	return AudioEngine::micPluggedIn || AudioEngine::lineInPluggedIn;
}

const int32_t* AudioInputAdapter::ring_read_pos() const {
	return reinterpret_cast<const int32_t*>(AudioEngine::inputRingPos);
}

const int32_t* AudioInputAdapter::ring_begin() const {
	return AudioEngine::inputRingStart();
}

const int32_t* AudioInputAdapter::ring_end() const {
	return AudioEngine::inputRingEnd();
}

namespace {

std::atomic<uint32_t> g_shifterRefusals{0};

} // namespace

void AudioInputAdapter::report_shifter_refusal() {
	g_shifterRefusals.fetch_add(1, std::memory_order_relaxed);
}

uint32_t AudioInputAdapter::shifterRefusals() {
	return g_shifterRefusals.load(std::memory_order_relaxed);
}

void AudioInputAdapter::report_hops(int32_t hopsEnded) {
	// The pitch shifter's hops count against the routine's budget, as the stretchers' do
	AudioEngine::hopBudget().hops = static_cast<uint8_t>(AudioEngine::hopBudget().hops + hopsEnded);
}
