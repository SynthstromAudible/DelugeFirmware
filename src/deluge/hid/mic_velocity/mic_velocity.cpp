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

#include "hid/mic_velocity/mic_velocity.h"
#include "definitions_cxx.hpp"
#include "dsp/mic_velocity/delay_finder.h"
#include "dsp/mic_velocity/echo_canceller.h"
#include "dsp/mic_velocity/thump_detector.h"
#include "hid/mic_velocity/mic_input.h"
#include "processing/engines/audio_engine.h"
#include "processing/stem_export/stem_export.h"
#include <algorithm>
#include <cmath>

namespace deluge::mic_velocity {

bool enabled = false;
int32_t lineOutDelay = -1;
dsp::mic_velocity::VelocityCurve curve{};

namespace {

using dsp::mic_velocity::Decimator;
using dsp::mic_velocity::EchoCanceller;
using dsp::mic_velocity::Thump;
using dsp::mic_velocity::ThumpDetector;
using input::Frame;

constexpr Frame ms(int32_t milliseconds) {
	return static_cast<Frame>(kSampleRate * milliseconds / 1000);
}

/// A press takes the loudest thump that started from this long before it arrived (pads pressed together share one).
/// Measured on a Deluge the thump starts a few ms before the press reaches the firmware, and a press is stamped when
/// the pad task next reads it, up to 5 ms later.
constexpr Frame kLookBack = ms(15);
/// The longest a press waits for its thump to settle
constexpr Frame kMaxWait = ms(4);
/// How long a press with no thump yet waits for one to start (5-10% start just after the press is handled)
constexpr Frame kNoThumpWait = ms(2);
/// The echo canceller doesn't learn for this long after a pad or button edge: the press may be thumping
constexpr Frame kFreezeAfterActivity = ms(60);
/// A press that's waiting is asked about again this often
constexpr Frame kRetryEvery = kSampleRate / 2000; // 0.5 ms

Decimator micDecimator;
Decimator sentDecimator;
EchoCanceller canceller;
ThumpDetector detector;

/// The internal speaker reaches the mic this long after the codec is given its sound (decimated samples: 2.5 ms,
/// measured on a Deluge). The echo canceller's filter is placed for it, so speakers further off have what was sent held
/// back by the difference (input::setSentDelay), and look the same to it.
constexpr int32_t kInternalSpeakerDelay = 14;
Frame sentHeldBack = 0;

// Speaker calibration: a burst of noise through the outputs, and the delay it comes back at
using dsp::mic_velocity::DelayFinder;
PLACE_SDRAM_BSS DelayFinder speakerFinder; // Only used while calibrating, so out of internal RAM
SpeakerCalibration speakerCalibrationState = SpeakerCalibration::IDLE;
int32_t speakerCalibrationSamples = 0;
bool probeOn = false;
uint32_t probeNoise = 1;
/// The noise plays for 1.5 s; listening goes on long enough after for it to come back from speakers 64 ms off
constexpr int32_t kProbeSamples = static_cast<int32_t>(dsp::mic_velocity::kRate * 1.5f);
constexpr int32_t kListenSamples = kProbeSamples + DelayFinder::kMaxLag + 32;
/// -30 dBFS: well over the room, not loud
constexpr int32_t kProbeAmplitude = static_cast<int32_t>(0.03 * 2147483647.0);

/// The delay to the speakers playing now (decimated samples), or -1 if there's nothing to cancel: headphones only,
/// speakers on the line outputs that haven't been calibrated, or the speaker calibration itself
int32_t speakerDelayNow() {
	if (speakerCalibrationState == SpeakerCalibration::LISTENING) {
		return -1;
	}
	if (AudioEngine::speakerOn) {
		return kInternalSpeakerDelay;
	}
	if (AudioEngine::lineOutPluggedIn && lineOutDelay >= 0) {
		return lineOutDelay;
	}
	return -1;
}

void listenForSpeakers(float mic, float sent) {
	speakerFinder.process(mic, sent);
	if (++speakerCalibrationSamples == kProbeSamples) {
		probeOn = false;
	}
	if (speakerCalibrationSamples >= kListenSamples) {
		DelayFinder::Result const result = speakerFinder.result();
		if (result.delay >= 0) {
			lineOutDelay = result.delay;
			settingsChanged();
			speakerCalibrationState = SpeakerCalibration::FOUND;
		}
		else {
			speakerCalibrationState = SpeakerCalibration::NOT_FOUND;
		}
	}
}
bool running = false;
bool calibratingNow = false;
float lastLevelDb = -200.f;
Frame freezeUntil = 0;

Frame retryAt = 0;

bool before(Frame a, Frame b) {
	return static_cast<int32_t>(a - b) < 0;
}

PLACE_SDRAM_BSS dsp::mic_velocity::Calibration currentCalibration{}; // Read once a press, so out of internal RAM
bool haveCalibration = false;

/// The velocity a thump of this level (full scale 1) plays at, on this pad
uint8_t velocityFromLevel(int32_t x, int32_t y, float level) {
	float const levelDb = 20.f * std::log10(std::max(level, 1e-9f));
	return dsp::mic_velocity::velocityFor(currentCalibration, curve, x, y, levelDb);
}

/// Frames from the mic reader: decimate, take the speakers out (the internal one, or calibrated speakers on the line
/// outputs) and look for thumps
void consume(Frame first, std::span<int32_t const> mic, std::span<int16_t const> sent) {
	int32_t const speakerDelay = speakerDelayNow();
	bool const cancel = speakerDelay >= 0;
	Frame const heldBack =
	    static_cast<Frame>(std::max<int32_t>(0, speakerDelay - kInternalSpeakerDelay) * dsp::mic_velocity::kDecimation);
	if (heldBack != sentHeldBack) { // Different speakers: start learning them afresh (from the next frames)
		sentHeldBack = heldBack;
		input::setSentDelay(heldBack);
		canceller.reset();
	}
	bool const listening = speakerCalibrationState == SpeakerCalibration::LISTENING;
	for (size_t i = 0; i < mic.size(); i++) {
		Frame const frame = first + i;
		auto m = micDecimator.push(mic[i]);
		auto s = sentDecimator.push(static_cast<int32_t>(sent[i]) << 16);
		if (!m || !s) {
			continue;
		}
		if (listening) {
			listenForSpeakers(*m, *s);
		}
		float x = *m;
		if (cancel) {
			bool const adapt = !detector.inThump() && !before(frame, freezeUntil);
			x = canceller.process(*m, *s, adapt);
		}
		detector.process(x, frame);
	}
}

} // namespace

bool active() {
	return running;
}

void startSpeakerCalibration() {
	speakerFinder.reset();
	speakerCalibrationSamples = 0;
	speakerCalibrationState = SpeakerCalibration::LISTENING;
	update(); // Starts the mic reader if it isn't already
	probeOn = running;
	if (!running) {
		speakerCalibrationState = SpeakerCalibration::NOT_FOUND;
	}
}

void stopSpeakerCalibration() {
	probeOn = false;
	speakerCalibrationState = SpeakerCalibration::IDLE;
	update();
}

SpeakerCalibration speakerCalibration() {
	return speakerCalibrationState;
}

int32_t lineOutDelayMs() {
	return lineOutDelay < 0 ? -1 : static_cast<int32_t>(std::lround(lineOutDelay * 1000.f / dsp::mic_velocity::kRate));
}

bool probing() {
	return probeOn;
}

int32_t probeSample() {
	probeNoise = probeNoise * 1664525u + 1013904223u;
	return static_cast<int32_t>((static_cast<int64_t>(static_cast<int32_t>(probeNoise)) * kProbeAmplitude) >> 31);
}

bool calibrated() {
	return haveCalibration;
}

bool micAvailable() {
	return !AudioEngine::micPluggedIn && !AudioEngine::lineInPluggedIn;
}

void setCalibrating(bool calibrating) {
	calibratingNow = calibrating;
	update();
}

float lastPressLevelDb() {
	return lastLevelDb;
}

dsp::mic_velocity::Calibration const& calibration() {
	return currentCalibration;
}

void setCalibration(dsp::mic_velocity::Calibration const& newCalibration) {
	currentCalibration = newCalibration;
	haveCalibration = true;
	settingsChanged();
	update();
}

void update() {
	bool const shouldRun =
	    ((enabled && calibrated()) || calibratingNow || speakerCalibrationState != SpeakerCalibration::IDLE)
	    && micAvailable() && !stemExport.processStarted;
	if (shouldRun == running) {
		return;
	}
	running = shouldRun;
	if (running) {
		micDecimator.reset();
		sentDecimator.reset();
		canceller.reset();
		detector.reset();
		input::setConsumer(consume);
		freezeUntil = input::now();
	}
	else {
		input::setConsumer(nullptr);
	}
}

void noteActivity() {
	if (running) {
		freezeUntil = input::now() + kFreezeAfterActivity;
	}
}

uint32_t now() {
	return input::now();
}

PressVelocity velocityForPress(int32_t x, int32_t y, uint32_t arrived) {
	if (!running) {
		return {.wait = false, .velocity = USE_DEFAULT_VELOCITY};
	}
	input::service(); // Right up to now
	Frame const now = input::now();
	Frame const waited = now - arrived;

	Thump const* loudest = nullptr;
	for (int32_t i = 0; Thump const* t = detector.recent(i); i++) {
		if (!before(t->onset, arrived - kLookBack) && !before(now, t->onset)
		    && (loudest == nullptr || t->level > loudest->level)) {
			loudest = t;
		}
	}

	float level;
	if (loudest != nullptr) {
		if (!loudest->settled && before(waited, kMaxWait)) {
			retryAt = now + kRetryEvery;
			return {.wait = true, .velocity = 0};
		}
		level = loudest->level;
	}
	else {
		if (before(waited, kNoThumpWait)) {
			retryAt = now + kRetryEvery;
			return {.wait = true, .velocity = 0};
		}
		// No thump over the noise: the press was no louder than the noise
		level = detector.noiseFloor();
	}
	lastLevelDb = 20.f * std::log10(std::max(level, 1e-9f));
	if (!haveCalibration) { // Calibrating: only the level matters
		return {.wait = false, .velocity = USE_DEFAULT_VELOCITY};
	}
	return {.wait = false, .velocity = velocityFromLevel(x, y, level)};
}

bool retryDue() {
	return !before(input::now(), retryAt);
}

} // namespace deluge::mic_velocity
