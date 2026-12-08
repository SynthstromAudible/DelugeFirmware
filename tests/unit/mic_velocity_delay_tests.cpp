// Mic velocity's speaker delay finder (src/deluge/dsp/mic_velocity/delay_finder.h), and the echo canceller working at
// the delay it finds: on synthetic speakers, and on a song recorded through a Deluge's speaker and mic with the sound
// of distant monitors added (data/mic_velocity/song.wav).

#include "CppUTest/TestHarness.h"
#include "dsp/mic_velocity/delay_finder.h"
#include "dsp/mic_velocity/echo_canceller.h"
#include "dsp/mic_velocity/thump_detector.h"
#include "mic_velocity_test_data.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

using namespace deluge::dsp::mic_velocity;
using namespace mic_velocity_test;

namespace {

struct Noise {
	uint32_t state;
	float next() {
		state = state * 1664525u + 1013904223u;
		return static_cast<float>(static_cast<int32_t>(state)) / 2147483648.f;
	}
};

/// A speaker `delay` decimated samples away: delayed, low-passed and a little smeared
struct Speaker {
	std::vector<float> history;
	float lowPassed = 0;
	explicit Speaker(int32_t delay) : history(delay + 8, 0.f) {}
	float process(float sent) {
		history.insert(history.begin(), sent);
		history.pop_back();
		size_t const d = history.size() - 8;
		lowPassed += 0.5f * (history[d] - lowPassed);
		return 0.3f * lowPassed - 0.1f * history[d + 3];
	}
};

/// Holds a signal back by a number of samples (what the mic reader's sent delay does)
struct Delay {
	std::vector<float> buffer;
	size_t pos = 0;
	explicit Delay(int32_t samples) : buffer(std::max(samples, 1), 0.f) {}
	float process(float x) {
		float const out = buffer[pos];
		buffer[pos] = x;
		pos = (pos + 1) % buffer.size();
		return out;
	}
};

float dB(double power) {
	return static_cast<float>(10 * std::log10(std::max(power, 1e-24)));
}

constexpr uint32_t ms(float m) {
	return static_cast<uint32_t>(m * kInputRate / 1000);
}

/// The probe the speaker calibration plays: 1.5 s of white noise
constexpr int32_t kProbeSamples = static_cast<int32_t>(kRate * 1.5f);

} // namespace

TEST_GROUP(MicVelocityDelay){};

TEST(MicVelocityDelay, findsTheSpeakersFromANoiseBurst) {
	for (int32_t delay : {14, 120, 300}) { // 2.5, 22 and 54 ms
		DelayFinder finder;
		Speaker speaker(delay);
		Noise probe{1}, room{2};
		for (int32_t i = 0; i < kProbeSamples; i++) {
			float const sent = 0.03f * probe.next();
			finder.process(speaker.process(sent) + 3e-4f * room.next(), sent);
		}
		DelayFinder::Result const r = finder.result();
		CHECK_TEXT(std::abs(r.delay - delay) <= 1, ("found " + std::to_string(r.delay)).c_str());
		CHECK(r.correlation > 0.3f);
	}
}

TEST(MicVelocityDelay, noSpeakersFindsNothing) {
	DelayFinder finder;
	Noise probe{1}, room{2};
	for (int32_t i = 0; i < kProbeSamples; i++) {
		finder.process(3e-4f * room.next(), 0.03f * probe.next());
	}
	LONGS_EQUAL(-1, finder.result().delay);
}

TEST(MicVelocityDelay, quietSpeakersUnderRoomNoiseAreStillFound) {
	DelayFinder finder;
	Speaker speaker(200);
	Noise probe{3}, room{4};
	for (int32_t i = 0; i < kProbeSamples; i++) {
		float const sent = 0.03f * probe.next();
		finder.process(0.1f * speaker.process(sent) + 1e-3f * room.next(), sent); // Speaker ~10 dB under the room
	}
	CHECK(std::abs(finder.result().delay - 200) <= 1);
}

// The recorded song with the louder sound of monitors 25 ms away added (with monitors on the line outputs the internal
// speaker is off, so the recording's own echo of it is a weaker second path). The finder picks the monitors, and the
// canceller, handed what was sent held back to put them where it expects the internal speaker, takes them out.
TEST(MicVelocityDelay, recordedSongThroughDistantMonitorsIsFoundAndCancelled) {
	Clip const clip = readClip("song.wav", 2);
	std::vector<Press> const presses = readPresses("song.csv");
	Decimator micDecimator, sentDecimator;
	std::vector<float> mic, sent;
	for (uint32_t f = 0; f + ms(100) < presses[0].frame; f++) { // The song alone, before the first press
		auto m = micDecimator.push(clip.mic[f]);
		auto s = sentDecimator.push(clip.sent[f]);
		if (m && s) {
			mic.push_back(*m);
			sent.push_back(*s);
		}
	}
	int32_t const monitorDelay = 138; // 25 ms
	constexpr int32_t kInternalSpeakerDelay = 14;

	DelayFinder finder;
	{
		Speaker monitors(monitorDelay);
		for (size_t i = 0; i < mic.size(); i++) {
			finder.process(mic[i] + 0.3f * monitors.process(sent[i]), sent[i]);
		}
	}
	int32_t const found = finder.result().delay;
	CHECK_TEXT(std::abs(found - monitorDelay) <= 2, ("found " + std::to_string(found)).c_str());

	Speaker monitors(monitorDelay);
	Delay heldBack(found - kInternalSpeakerDelay);
	EchoCanceller aec;
	Biquad highPass = Biquad::highPass1(60.f, kRate), lowPass = Biquad::lowPass2(300.f, kRate);
	Biquad highPassRaw = highPass, lowPassRaw = lowPass;
	double rawPower = 0, cancelledPower = 0;
	int32_t const loops = 4;
	for (int32_t loop = 0; loop < loops; loop++) {
		for (size_t i = 0; i < mic.size(); i++) {
			float const heard = mic[i] + 0.3f * monitors.process(sent[i]);
			float const residual = aec.process(heard, heldBack.process(sent[i]), true);
			float const r = lowPassRaw.process(highPassRaw.process(heard));
			float const c = lowPass.process(highPass.process(residual));
			if (loop == loops - 1) {
				rawPower += r * r;
				cancelledPower += c * c;
			}
		}
	}
	// In the band thumps are measured in
	CHECK(dB(rawPower) - dB(cancelledPower) > 10.f);
}
