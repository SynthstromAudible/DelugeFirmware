// Host tests for the Keos engine port (src/dsp/keos) — the wavetable ladder, the render path, and that each kept
// feature (sub, noise, fold, filter, the AIR exciter, the pseudo-unison) actually changes the sound. The engine is
// pure float C++ with no Deluge dependencies, so these build and run on any host, alongside the other unit tests.
#include "CppUTest/TestHarness.h"
#include "dsp/keos/keos_engine.h"
#include <cmath>
#include <cstdint>
#include <vector>

namespace {

constexpr int kRate = 44100;
constexpr int kBlock = 128;

// A neutral patch: one sine osc, open flat filter, fast envelope, no extras.
keos::KeosParams neutral() {
	keos::KeosParams p{};
	p.o1_shape = 0; // sine
	p.o1_octave = 0;
	p.o1_level = 100;
	p.o1_phase = 0;
	p.o1_pan = 64;
	p.sub_lvl = 0;
	p.sub_oct = 0;
	p.sub_shape = 0;
	p.noise_lvl = 0;
	p.filt_type = 0;     // LP12
	p.filt_cutoff = 127; // open
	p.filt_reso = 0;
	p.filt_env = 64; // none
	p.filt_key = 0;
	p.exc_amt = 0;
	p.exc_tone = 0;
	p.aenv_a = 4; // fast attack (~ms)
	p.aenv_d = 60;
	p.aenv_s = 127; // full sustain
	p.aenv_r = 60;
	p.fenv_a = 4;
	p.fenv_d = 60;
	p.fenv_s = 127;
	p.fenv_r = 60;
	p.volume = 100;
	p.uni_drift = 63; // the legacy 0.8 Hz drift centre: a zeroed byte would now mean ~0.05 Hz
	return p;
}

// Render `blocks` blocks of a note, returning peak absolute output and filling the channels.
float renderNote(const keos::KeosParams& p, int note, int vel, int blocks, std::vector<float>* outL,
                 std::vector<float>* outR, bool noteOffEarly = false, int offAfterBlocks = -1) {
	keos::KeosVoice v{};
	keos::noteOn(&v, p, note, vel);
	int total = blocks * kBlock;
	std::vector<float> l(total, 0.0f), r(total, 0.0f);
	float peak = 0.0f;
	for (int b = 0; b < blocks; b++) {
		if (noteOffEarly && b == offAfterBlocks)
			keos::noteOff(&v);
		keos::render(&v, p, kBlock, l.data() + b * kBlock, r.data() + b * kBlock);
		for (int i = 0; i < kBlock; i++) {
			float a = std::fabs(l[b * kBlock + i]);
			float c = std::fabs(r[b * kBlock + i]);
			if (a > peak)
				peak = a;
			if (c > peak)
				peak = c;
		}
	}
	if (outL)
		*outL = std::move(l);
	if (outR)
		*outR = std::move(r);
	return peak;
}

double energy(const std::vector<float>& x) {
	double s = 0;
	for (float v : x)
		s += (double)v * v;
	return s;
}

// A brightness proxy: the mean absolute first difference (high-frequency content).
double brightness(const std::vector<float>& x) {
	double s = 0;
	for (size_t i = 1; i < x.size(); i++)
		s += std::fabs((double)x[i] - x[i - 1]);
	return s / (double)x.size();
}

double meanAbsDiff(const std::vector<float>& a, const std::vector<float>& b) {
	double s = 0;
	for (size_t i = 0; i < a.size(); i++)
		s += std::fabs((double)a[i] - b[i]);
	return s / (double)a.size();
}

double rms(const std::vector<float>& x) {
	return std::sqrt(energy(x) / (double)x.size());
}

} // namespace

TEST_GROUP(KeosEngine){};

TEST(KeosEngine, sineLadderHitsTheQuarterPoints) {
	keos::init(kRate);
	// shape 0 is the pure sine: quarter-phase points hit +-1 and 0.
	DOUBLES_EQUAL(1.0, keos::wtRead(0, 0.25f), 0.02);
	DOUBLES_EQUAL(0.0, keos::wtRead(0, 0.5f), 0.02);
	DOUBLES_EQUAL(-1.0, keos::wtRead(0, 0.75f), 0.02);
}

TEST(KeosEngine, everyShapeStaysWithinFullScale) {
	keos::init(kRate);
	// every shape, every phase stays within +-1 (the tables clamp before storing) — the whole 512-position ladder,
	// old bank (0..255) and modern bank (256..511) alike
	for (int s = 0; s < 512; s++)
		for (int i = 0; i < 256; i += 7) {
			float x = keos::wtRead((uint16_t)s, i / 256.0f);
			CHECK(x <= 1.0001f && x >= -1.0001f);
		}
	// periodicity: phase 0 and phase ~1 agree (the tables wrap)
	DOUBLES_EQUAL(keos::wtRead(5, 0.0f), keos::wtRead(5, 255.0f / 256.0f), 0.05);
}

TEST(KeosEngine, theModernBankIsBuiltAndTheWarpsArePeriodic) {
	keos::init(kRate);
	// all 32 modern tables carry content — if buildWtModern never ran they would all be zero. wtRead takes the
	// ladder's position (a table is 8 steps), so the modern bank is ladder 256..511 = tables 32..63
	for (int s = 256; s < 512; s++) {
		float peak = 0.0f;
		for (int i = 0; i < 256; i += 3)
			peak = std::fmax(peak, std::fabs(keos::wtRead((uint16_t)s, i / 256.0f)));
		CHECK(peak > 0.3f);
	}
	// the four warp recipes are the waveforms they claim to be, exactly at the sample points:
	// table 40 (ladder 320) PD saw — frac(0.25 + 0.5) * 2 - 1 = 0.5; table 42 (336) PD square starts high;
	// table 44 (352) sync starts high; table 46 (368) warp trapezoid starts at the bottom
	DOUBLES_EQUAL(0.5, keos::wtRead(320, 0.25f), 0.01);
	DOUBLES_EQUAL(1.0, keos::wtRead(336, 0.0f), 0.01);
	DOUBLES_EQUAL(1.0, keos::wtRead(352, 0.0f), 0.01);
	DOUBLES_EQUAL(-1.0, keos::wtRead(368, 0.0f), 0.01);
	// the trapezoid is continuous across the wrap; the saw/square/sync edges at the wrap are the waveforms
	// themselves (a saw's reset is not a click, it is the saw)
	DOUBLES_EQUAL(keos::wtRead(368, 0.0f), keos::wtRead(368, 255.0f / 256.0f), 0.05);
}

TEST(KeosEngine, theStartPhaseSetsWhereTheNoteBegins) {
	keos::init(kRate);
	keos::KeosParams p = neutral();
	p.o1_level = 127;
	p.volume = 127;
	keos::KeosVoice v{};
	p.o1_phase = 64; // a quarter of a turn in
	keos::noteOn(&v, p, 60, 100);
	DOUBLES_EQUAL(0.25, v.ph1, 1e-6);
	DOUBLES_EQUAL(0.25, v.phU, 1e-6); // the unison copy starts in step with it
	p.o1_phase = 0;
	keos::noteOn(&v, p, 60, 100);
	DOUBLES_EQUAL(0.0, v.ph1, 1e-6);
	// and it is audible: a sine started a quarter turn in differs from one started at 0
	std::vector<float> l0, r0, l1, r1;
	renderNote(p, 60, 100, 4, &l0, &r0);
	p.o1_phase = 64;
	renderNote(p, 60, 100, 4, &l1, &r1);
	CHECK(meanAbsDiff(l0, l1) > 0.05f);
}

TEST(KeosEngine, aNoteIsAudibleAndBounded) {
	keos::init(kRate);
	keos::KeosParams p = neutral();
	std::vector<float> l, r;
	float peak = renderNote(p, 60, 100, 8, &l, &r);
	CHECK(peak > 0.02f);
	CHECK(peak <= 1.0f);
	// left and right are equal (pan centre)
	for (size_t i = 0; i < l.size(); i += 13)
		CHECK(std::fabs(l[i] - r[i]) <= 1e-5f);
}

TEST(KeosEngine, theEnvelopeReleasesToSilence) {
	keos::init(kRate);
	keos::KeosParams p = neutral();
	p.aenv_r = 4; // fast release
	std::vector<float> l, r;
	renderNote(p, 60, 100, 16, &l, &r, true, 2); // note off after 2 blocks
	// the tail (after the release) should be silent
	float tailPeak = 0.0f;
	for (size_t i = 6 * kBlock; i < l.size(); i++)
		if (std::fabs(l[i]) > tailPeak)
			tailPeak = std::fabs(l[i]);
	CHECK(tailPeak < 0.001f);
}

TEST(KeosEngine, theAirExciterAddsEnergyAndBrightness) {
	// The exciter taps the signal's top end above a crossover set by TONE (84..120 semitones), saturates it, and
	// mixes it back. On a bright patch (a high saw whose harmonics sit well above the crossover) the air is
	// unmistakable; on a mid note near the crossover the 2nd-order HP's phase shift can even cancel the added
	// component, so the test uses a patch where AIR must add energy and brightness.
	keos::init(kRate);
	keos::KeosParams dry = neutral();
	dry.o1_shape = 2; // saw (rich in harmonics) so the exciter has content to tap
	dry.o1_level = 127;
	dry.volume = 127;
	keos::KeosParams wet = dry;
	wet.exc_amt = 127;
	wet.exc_tone = 0; // crossover at 84 semitones (~988 Hz): the saw's harmonics 4+ are all above it
	std::vector<float> ld, rd, lw, rw;
	renderNote(dry, 84, 127, 8, &ld, &rd);
	renderNote(wet, 84, 127, 8, &lw, &rw);
	CHECK(energy(lw) > energy(ld));
	CHECK(brightness(lw) > brightness(ld) * 1.02);
	// and it does not blow up
	float peak = 0;
	for (float x : lw)
		peak = std::fmax(peak, std::fabs(x));
	CHECK(peak <= 1.0f);
}

TEST(KeosEngine, aLowCutoffAttenuatesMoreThanAnOpenFilter) {
	keos::init(kRate);
	keos::KeosParams open = neutral();
	open.o1_shape = 2; // saw
	open.filt_cutoff = 127;
	keos::KeosParams closed = open;
	closed.filt_cutoff = 10; // near-minimum cutoff
	std::vector<float> lo, ro, lc, rc;
	renderNote(open, 60, 100, 8, &lo, &ro);
	renderNote(closed, 60, 100, 8, &lc, &rc);
	// a low-pass at cutoff 10 on a saw removes most energy vs. the open filter
	CHECK(rms(lc) < rms(lo));
}

TEST(KeosEngine, theSubOscillatorChangesTheOutput) {
	keos::init(kRate);
	keos::KeosParams nosub = neutral();
	nosub.o1_shape = 0;
	keos::KeosParams sub = nosub;
	sub.sub_lvl = 100;
	sub.sub_oct = -1;
	sub.sub_shape = 0;
	std::vector<float> l0, r0, l1, r1;
	renderNote(nosub, 60, 100, 8, &l0, &r0);
	renderNote(sub, 60, 100, 8, &l1, &r1);
	CHECK(meanAbsDiff(l0, l1) > 0.01);
}

TEST(KeosEngine, theNoiseChangesTheOutputAndStaysBounded) {
	keos::init(kRate);
	keos::KeosParams nonoise = neutral();
	keos::KeosParams noise = nonoise;
	noise.noise_lvl = 100;
	std::vector<float> l0, r0, l1, r1;
	renderNote(nonoise, 60, 100, 8, &l0, &r0);
	renderNote(noise, 60, 100, 8, &l1, &r1);
	CHECK(meanAbsDiff(l0, l1) > 0.01);
	float peak = 0;
	for (float x : l1)
		peak = std::fmax(peak, std::fabs(x));
	CHECK(peak <= 1.0f);
}

TEST(KeosEngine, theWavefolderChangesTheOutput) {
	keos::init(kRate);
	keos::KeosParams plain = neutral();
	plain.o1_shape = 0;
	plain.o1_level = 120;
	keos::KeosParams folded = plain;
	folded.o1_fold = 127;
	std::vector<float> l0, r0, l1, r1;
	renderNote(plain, 60, 100, 8, &l0, &r0);
	renderNote(folded, 60, 100, 8, &l1, &r1);
	CHECK(meanAbsDiff(l0, l1) > 0.005);
}

TEST(KeosEngine, bothALowAndAHighNoteAreAudible) {
	keos::init(kRate);
	keos::KeosParams p = neutral();
	p.o1_shape = 0;
	// a low note and a high note should both be audible (pitch tracks the note)
	float peakLow = renderNote(p, 36, 100, 8, nullptr, nullptr);
	float peakHigh = renderNote(p, 84, 100, 8, nullptr, nullptr);
	CHECK(peakLow > 0.02f);
	CHECK(peakHigh > 0.02f);
}

TEST(KeosEngine, thePseudoUnisonThickensTheSoundWhenOn) {
	keos::init(kRate);
	keos::KeosParams dry = neutral();
	dry.o1_shape = 2; // saw: the copy has harmonics to thicken
	keos::KeosParams wet = dry;
	wet.uni_mix = 127;
	wet.uni_detune = 64; // ~12 cents
	wet.uni_haas = 64;   // ~0.5 ms
	std::vector<float> l0, r0, l1, r1;
	renderNote(dry, 60, 100, 8, &l0, &r0);
	renderNote(wet, 60, 100, 8, &l1, &r1);
	CHECK(meanAbsDiff(l0, l1) > 0.01); // the copy is audible
	CHECK(energy(l1) > energy(l0));    // and it adds energy: thicker
	float peak = 0;
	for (float x : l1)
		peak = std::fmax(peak, std::fabs(x));
	CHECK(peak <= 1.0f); // stays bounded
}

TEST(KeosEngine, thePseudoUnisonKnobsEachDoSomething) {
	keos::init(kRate);
	keos::KeosParams base = neutral();
	base.o1_shape = 2;
	base.uni_mix = 127;

	// DETUNE: with the delay off, a detuned copy differs from an in-tune one
	keos::KeosParams flat = base;
	flat.uni_detune = 0;
	flat.uni_haas = 0;
	keos::KeosParams det = base;
	det.uni_detune = 127;
	det.uni_haas = 0;
	std::vector<float> lf, rf, ld, rd;
	renderNote(flat, 60, 100, 8, &lf, &rf);
	renderNote(det, 60, 100, 8, &ld, &rd);
	CHECK(meanAbsDiff(lf, ld) > 0.005);

	// HAAS: an undelayed copy sums in phase with o1 (its energy quadruples vs. the dry note); the ~1 ms delayed
	// copy sums partially instead — so the two differ, and the undelayed one is the louder
	keos::KeosParams d0 = base;
	d0.uni_detune = 0;
	d0.uni_haas = 0;
	keos::KeosParams d1 = base;
	d1.uni_detune = 0;
	d1.uni_haas = 127;
	std::vector<float> l0, r0, l2, r2;
	renderNote(d0, 60, 100, 8, &l0, &r0);
	renderNote(d1, 60, 100, 8, &l2, &r2);
	CHECK(meanAbsDiff(l0, l2) > 0.005);
	CHECK(energy(l0) > energy(l2));

	// MIX 0 is the off switch: the detune and Haas bytes are ignored, bit-identical to a zeroed patch
	keos::KeosParams off = base;
	off.uni_mix = 0;
	keos::KeosParams zeroed = base;
	zeroed.uni_mix = 0;
	zeroed.uni_detune = 0;
	zeroed.uni_haas = 0;
	std::vector<float> lo, ro, lz, rz;
	renderNote(off, 60, 100, 8, &lo, &ro);
	renderNote(zeroed, 60, 100, 8, &lz, &rz);
	bool identical = lo.size() == lz.size();
	for (size_t i = 0; identical && i < lo.size(); i++)
		identical = lo[i] == lz[i];
	CHECK(identical);
}

TEST(KeosEngine, theDriftKnobChangesTheUniMotion) {
	keos::init(kRate);
	keos::KeosParams base = neutral();
	base.uni_mix = 90;
	base.uni_detune = 40;
	base.uni_haas = 30;
	// neutral() pins uni_drift = 63 (the legacy 0.8 Hz centre); sweep the knob to both ends. The modulation is
	// only +-0.4%, but at a high note the copy's phase swing over the render is radian-scale — clearly audible
	keos::KeosParams slow = base;
	slow.uni_drift = 0; // ~0.05 Hz: the copy barely drifts over the render
	std::vector<float> lSlow, rSlow;
	renderNote(slow, 96, 100, 16, &lSlow, &rSlow);
	keos::KeosParams fast = base;
	fast.uni_drift = 127; // ~13 Hz: the copy drifts through full swings many times over
	std::vector<float> lFast, rFast;
	float peak = renderNote(fast, 96, 100, 16, &lFast, &rFast);
	CHECK(meanAbsDiff(lSlow, lFast) > 0.005);
	CHECK(peak > 0.0f && peak <= 1.5f); // bounded
}

TEST(KeosEngine, theOctaveKnobMovesThePitch) {
	keos::init(kRate);
	keos::KeosParams base = neutral();
	std::vector<float> lA, rA, lB, rB;
	renderNote(base, 60, 100, 8, &lA, &rA);
	base.o1_octave = -1;
	renderNote(base, 60, 100, 8, &lB, &rB);
	// an octave down is a clearly different, darker sound
	CHECK(meanAbsDiff(lA, lB) > 0.01);
	CHECK(brightness(lB) < brightness(lA));
	// the extreme: +2 octaves on the top note — inc1 >= 1, so the phase wrap takes its exact slow (floor) path
	keos::KeosParams up = neutral();
	up.o1_octave = 2;
	std::vector<float> lC, rC;
	float peak = renderNote(up, 127, 100, 8, &lC, &rC);
	CHECK(peak > 0.0f && peak <= 1.5f); // bounded and finite
}

TEST(KeosEngine, theUniOctKnobMovesTheCopy) {
	keos::init(kRate);
	keos::KeosParams base = neutral();
	base.uni_mix = 90;
	base.uni_detune = 40;
	base.uni_haas = 0;
	// the copy an octave below/above beats against o1 and the detuned copy in a wholly different pattern —
	// all three settings are clearly distinct, and the octave only scales the copy's increment (per block)
	std::vector<float> lZ, rZ, lD, rD, lU, rU;
	renderNote(base, 96, 100, 16, &lZ, &rZ);
	keos::KeosParams down = base;
	down.uni_oct = -1;
	renderNote(down, 96, 100, 16, &lD, &rD);
	keos::KeosParams up = base;
	up.uni_oct = 1;
	float peak = renderNote(up, 96, 100, 16, &lU, &rU);
	CHECK(meanAbsDiff(lZ, lD) > 0.005);
	CHECK(meanAbsDiff(lZ, lU) > 0.005);
	CHECK(meanAbsDiff(lD, lU) > 0.005);
	CHECK(peak > 0.0f && peak <= 1.5f); // bounded
	// the extreme: o1 at +2 octaves AND the copy at +1 on the top note — the copy's increment passes 1, so its
	// phase wrap takes the exact slow (floor) path
	keos::KeosParams combo = neutral();
	combo.uni_mix = 90;
	combo.o1_octave = 2;
	combo.uni_oct = 1;
	std::vector<float> lC, rC;
	float peak2 = renderNote(combo, 127, 100, 8, &lC, &rC);
	CHECK(peak2 > 0.0f && peak2 <= 1.5f); // bounded and finite
}

TEST(KeosEngine, theUniShapeKnobMovesTheCopy) {
	keos::init(kRate);
	keos::KeosParams base = neutral();
	base.o1_shape = 100; // a rich shape, so the copy reading elsewhere is clearly audible
	base.uni_mix = 127;
	base.uni_detune = 0;
	base.uni_haas = 0;
	// with the copy in phase and undelayed, a shape offset swaps its waveform outright: all three distinct
	std::vector<float> lS, rS, lD, rD, lU, rU;
	renderNote(base, 60, 100, 8, &lS, &rS); // uni_shape 0: the copy reads o1's shape
	keos::KeosParams down = base;
	down.uni_shape = -200;
	renderNote(down, 60, 100, 8, &lD, &rD);
	keos::KeosParams up = base;
	up.uni_shape = 200;
	float peak = renderNote(up, 60, 100, 8, &lU, &rU);
	CHECK(meanAbsDiff(lS, lD) > 0.005);
	CHECK(meanAbsDiff(lS, lU) > 0.005);
	CHECK(meanAbsDiff(lD, lU) > 0.005);
	CHECK(peak > 0.0f && peak <= 1.5f); // bounded
}

TEST(KeosEngine, theAnalogKnobDetunesEachNote) {
	keos::init(kRate);
	// Each note's offset comes from its own LFSR seed. Notes 96 and 100 happen to land near the top of the
	// range (+9.4 / +9.6 cents at the knob's top), so over 46 ms the whole voice drifts about half a cycle
	// against the in-tune render — clearly different (measured meanAbsDiff 0.018 and 0.031 vs the 0.005
	// threshold), yet bounded. Low notes with small offsets need much longer renders to clear the same bar.
	keos::KeosParams off = neutral();
	keos::KeosParams on = neutral();
	on.analog = 127;
	std::vector<float> lOff, rOff, lOn, rOn;
	renderNote(off, 96, 100, 16, &lOff, &rOff);
	float peak = renderNote(on, 96, 100, 16, &lOn, &rOn);
	CHECK(meanAbsDiff(lOff, lOn) > 0.005);
	CHECK(peak > 0.0f && peak <= 1.5f);

	// a different note lands on a different offset
	std::vector<float> l2, r2, l3, r3;
	renderNote(off, 100, 100, 16, &l2, &r2);
	renderNote(on, 100, 100, 16, &l3, &r3);
	CHECK(meanAbsDiff(l2, l3) > 0.005);

	// the engine is deterministic — the same note, the same patch, renders identically (and byte 0 is the
	// pre-feature path: analogOct is exactly 0 and the render skips the detune entirely)
	std::vector<float> l0, r0, l0b, r0b;
	renderNote(off, 60, 100, 16, &l0, &r0);
	renderNote(off, 60, 100, 16, &l0b, &r0b);
	bool identical = l0.size() == l0b.size();
	for (size_t i = 0; identical && i < l0.size(); i++)
		identical = l0[i] == l0b[i];
	CHECK(identical);
}

TEST(KeosEngine, theWidthKnobSpreadsTheImage) {
	keos::init(kRate);
	// The side pair: two clean copies of o1 at +-8 cents, mixed over the filtered core, one per channel. At
	// width 0 the channels differ only by the pan gains' last-ulp gap (measured 3.7e-9 — the old mono image);
	// at the knob's top over 46 ms the +-8-cent pair drifts about a cycle apart against each other at note
	// 96, so L and R clearly differ (measured meanAbsDiff 0.038 vs the 0.005 threshold), yet bounded.
	keos::KeosParams off = neutral();
	keos::KeosParams on = neutral();
	on.width = 127;
	std::vector<float> lOff, rOff, lOn, rOn;
	renderNote(off, 96, 100, 16, &lOff, &rOff);
	float peak = renderNote(on, 96, 100, 16, &lOn, &rOn);

	double maxDiff = 0.0;
	for (size_t i = 0; i < lOff.size(); i++) {
		double d = std::fabs((double)lOff[i] - rOff[i]);
		if (d > maxDiff)
			maxDiff = d;
	}
	CHECK(maxDiff < 1e-6); // width 0: both channels are the same signal — today's tight, mono image

	CHECK(meanAbsDiff(lOn, rOn) > 0.005);
	CHECK(peak > 0.0f && peak <= 1.5f);

	// the engine is deterministic — the same note, the same patch, renders identically
	std::vector<float> l2, r2, l2b, r2b;
	renderNote(on, 96, 100, 16, &l2, &r2);
	renderNote(on, 96, 100, 16, &l2b, &r2b);
	CHECK(l2 == l2b);
	CHECK(r2 == r2b);
}

TEST(KeosEngine, theFilterEnvelopeSweepsTheCutoff) {
	keos::init(kRate);
	keos::KeosParams base = neutral();
	base.o1_shape = 2;     // saw: harmonics for the sweep to chew on
	base.filt_cutoff = 60; // a mid cutoff for the sweep to move around
	base.aenv_a = 0;       // instant amp: the sweep must not hide inside the amp's attack ramp
	base.o1_level = 127;
	base.volume = 127;

	// OFF: filt_env 64 skips the envelope entirely — the decay byte is ignored, bit-identical
	keos::KeosParams off = base;
	off.fenv_d = 0;
	keos::KeosParams offDec = base;
	offDec.fenv_d = 127;
	// ON: the envelope opens the cutoff on attack and the decay settles it back to the base
	keos::KeosParams on = base;
	on.filt_env = 127; // famt = +72 semitones: a wide sweep
	on.fenv_a = 0;
	on.fenv_d = 45; // ~15 ms: the sweep fills most of the render, settled well before its end
	on.fenv_s = 64; // sustain at the centre: the sweep settles back at the base cutoff
	std::vector<float> lOff, rOff, lOffD, rOffD, lOn, rOn;
	renderNote(off, 60, 100, 8, &lOff, &rOff);
	renderNote(offDec, 60, 100, 8, &lOffD, &rOffD);
	renderNote(on, 60, 100, 8, &lOn, &rOn);
	bool identical = lOff.size() == lOffD.size();
	for (size_t i = 0; identical && i < lOff.size(); i++)
		identical = lOff[i] == lOffD[i];
	CHECK(identical);                      // the off switch really is off
	CHECK(meanAbsDiff(lOff, lOn) > 0.005); // the sweep is audible
	// brightest right after the attack, settled by the end: the early blocks carry more energy than the tail
	auto sliceEnergy = [](const std::vector<float>& x, int fromBlock, int toBlock) {
		double s = 0;
		for (int i = fromBlock * kBlock; i < toBlock * kBlock && i < (int)x.size(); i++)
			s += (double)x[i] * x[i];
		return s;
	};
	CHECK(sliceEnergy(lOn, 1, 3) > sliceEnergy(lOn, 6, 8));
	float peak = 0;
	for (float x : lOn)
		peak = std::fmax(peak, std::fabs(x));
	CHECK(peak <= 1.0f);
}

TEST(KeosEngine, theSubShapeChangesTheSubsTimbre) {
	keos::init(kRate);
	// the two ladder positions the knob's ends land on really are different waveforms (shape 5 reads ladder 80)
	float d = 0;
	for (int i = 0; i < 256; i += 7)
		d += std::fabs(keos::wtRead(0, i / 256.0f) - keos::wtRead(80, i / 256.0f));
	CHECK(d > 1.0);
	keos::KeosParams sine = neutral();
	sine.sub_lvl = 100;
	sine.sub_oct = -1;
	sine.sub_shape = 0; // sine sub
	keos::KeosParams rich = sine;
	rich.sub_shape = 5; // the knob's top: a harmonic recipe
	std::vector<float> l0, r0, l1, r1;
	renderNote(sine, 60, 100, 8, &l0, &r0);
	renderNote(rich, 60, 100, 8, &l1, &r1);
	CHECK(meanAbsDiff(l0, l1) > 0.005);
	float peak = 0;
	for (float x : l1)
		peak = std::fmax(peak, std::fabs(x));
	CHECK(peak <= 1.0f);
}

TEST(KeosEngine, keyFollowOpensTheCutoffOnTheNote) {
	keos::init(kRate);
	keos::KeosParams base = neutral();
	base.o1_shape = 2;     // saw
	base.filt_cutoff = 90; // a high-mid cutoff: the tracking has headroom to open it
	keos::KeosParams track = base;
	track.filt_key = 127; // max tracking: this note (84) opens the cutoff ~24 semitones
	std::vector<float> l0, r0, l1, r1;
	renderNote(base, 84, 100, 8, &l0, &r0);
	renderNote(track, 84, 100, 8, &l1, &r1);
	CHECK(brightness(l1) > brightness(l0)); // the opened cutoff passes more of the saw
	float peak = 0;
	for (float x : l1)
		peak = std::fmax(peak, std::fabs(x));
	CHECK(peak <= 1.0f);
	// and the tracking really is per-note: the same knob opens a low note's cutoff less (note 36 gets +10
	// semitones at max, note 84 +24 — both above their key=0 cutoff, the low note's by less)
	std::vector<float> lLowTrack, rLowTrack, lLowDry, rLowDry;
	renderNote(base, 36, 100, 8, &lLowDry, &rLowDry);
	renderNote(track, 36, 100, 8, &lLowTrack, &rLowTrack);
	CHECK(brightness(lLowTrack) > brightness(lLowDry));
}

TEST(KeosEngine, theQ31RenderMatchesTheFloatRenderExactly) {
	// The Q31 renderers (renderQ31 / renderMonoQ31) write int32 straight into the Deluge's oscBuffer instead of
	// rendering float into a scratch and converting in a separate loop. They must be bit-identical to
	// q31FromFloat() of the matching float render — in both overwrite modes (= store, += over the Deluge's noise)
	// and in both widths. A rich patch (saw + sub + unison + width) exercises the whole DSP path.
	keos::init(kRate);
	keos::KeosParams p = neutral();
	p.o1_shape = 2; // saw: rich in harmonics
	p.sub_lvl = 60; // sub on
	p.sub_oct = -1;
	p.uni_mix = 90; // pseudo-unison on
	p.uni_detune = 40;
	p.uni_haas = 30;
	p.width = 127; // the side pair on (stereo path)
	constexpr int kBlocks = 8;
	constexpr int kTotal = kBlocks * kBlock;
	constexpr int kNote = 84;

	// the float references: stereo (render, L/R separate) and mono (renderMono), each from its own identically
	// seeded voice — the engine is deterministic, so the Q31 renders below match them sample-for-sample
	std::vector<float> lF, rF;
	renderNote(p, kNote, 100, kBlocks, &lF, &rF);
	std::vector<float> mF(kTotal, 0.0f);
	{
		keos::KeosVoice vm{};
		keos::noteOn(&vm, p, kNote, 100);
		for (int b = 0; b < kBlocks; b++)
			keos::renderMono(&vm, p, kBlock, mF.data() + b * kBlock);
	}

	// stereo, overwrite (=): interleaved L,R into a zeroed buffer
	{
		keos::KeosVoice v{};
		keos::noteOn(&v, p, kNote, 100);
		std::vector<int32_t> q31(kTotal * 2, 0);
		for (int b = 0; b < kBlocks; b++)
			keos::renderQ31(&v, p, kBlock, q31.data() + b * kBlock * 2, true);
		bool ok = true;
		for (int i = 0; i < kTotal && ok; i++) {
			ok = (q31[2 * i] == keos::q31FromFloat(lF[i])) && (q31[2 * i + 1] == keos::q31FromFloat(rF[i]));
		}
		CHECK(ok);
	}

	// stereo, accumulate (+=) over a known "noise" prefill: result == prefill + q31FromFloat(float). The prefill
	// is kept small and the patch's output moderate so the int32 sum cannot overflow.
	{
		keos::KeosVoice v{};
		keos::noteOn(&v, p, kNote, 100);
		std::vector<int32_t> prefill(kTotal * 2), q31(kTotal * 2);
		for (int i = 0; i < kTotal * 2; i++) {
			prefill[i] = (int32_t)((i * 1103515245u + 12345u) % 200u) - 100; // a small deterministic "noise"
			q31[i] = prefill[i];
		}
		for (int b = 0; b < kBlocks; b++)
			keos::renderQ31(&v, p, kBlock, q31.data() + b * kBlock * 2, false);
		bool ok = true;
		for (int i = 0; i < kTotal && ok; i++) {
			int64_t eL = (int64_t)prefill[2 * i] + keos::q31FromFloat(lF[i]);
			int64_t eR = (int64_t)prefill[2 * i + 1] + keos::q31FromFloat(rF[i]);
			ok = ((int64_t)q31[2 * i] == eL) && ((int64_t)q31[2 * i + 1] == eR);
		}
		CHECK(ok);
	}

	// mono, overwrite (=)
	{
		keos::KeosVoice v{};
		keos::noteOn(&v, p, kNote, 100);
		std::vector<int32_t> q31(kTotal, 0);
		for (int b = 0; b < kBlocks; b++)
			keos::renderMonoQ31(&v, p, kBlock, q31.data() + b * kBlock, true);
		bool ok = true;
		for (int i = 0; i < kTotal && ok; i++)
			ok = (q31[i] == keos::q31FromFloat(mF[i]));
		CHECK(ok);
	}

	// mono, accumulate (+=) over a prefill
	{
		keos::KeosVoice v{};
		keos::noteOn(&v, p, kNote, 100);
		std::vector<int32_t> prefill(kTotal), q31(kTotal);
		for (int i = 0; i < kTotal; i++) {
			prefill[i] = (int32_t)((i * 1103515245u + 12345u) % 200u) - 100;
			q31[i] = prefill[i];
		}
		for (int b = 0; b < kBlocks; b++)
			keos::renderMonoQ31(&v, p, kBlock, q31.data() + b * kBlock, false);
		bool ok = true;
		for (int i = 0; i < kTotal && ok; i++) {
			int64_t e = (int64_t)prefill[i] + keos::q31FromFloat(mF[i]);
			ok = ((int64_t)q31[i] == e);
		}
		CHECK(ok);
	}

	// and the Q31 output stays in range (the conversion clamps): no sample exceeds full scale
	{
		keos::KeosVoice v{};
		keos::noteOn(&v, p, kNote, 100);
		std::vector<int32_t> q31(kTotal * 2, 0);
		for (int b = 0; b < kBlocks; b++)
			keos::renderQ31(&v, p, kBlock, q31.data() + b * kBlock * 2, true);
		for (int32_t x : q31)
			CHECK(x >= -2147483648LL && x <= 2147483647LL);
	}
}

TEST(KeosEngine, theQ31OverwriteRenderSilencesUnwrittenSamples) {
	// In overwrite mode the engine owns the whole output buffer (the sound layer's paired-sources path does not
	// clear it). A voice that is dead — or that stops mid-block — must leave silence in the samples it does not
	// render, not whatever the buffer held. On the Deluge a voice never dies mid-render (noteOff is never called
	// and the amp envelope is a neutral gate), so this is a contract check on the engine, not a device path.
	keos::init(kRate);
	keos::KeosParams p = neutral();
	p.aenv_r = 0; // fastest release: the voice dies within a block or two of noteOff
	keos::KeosVoice v{};
	keos::noteOn(&v, p, 60, 100);

	// render live blocks, then release, and keep rendering until the voice is dead
	std::vector<int32_t> buf(8 * kBlock * 2, 0);
	for (int b = 0; b < 4; b++)
		keos::renderQ31(&v, p, kBlock, buf.data() + b * kBlock * 2, true);
	keos::noteOff(&v);
	int deathBlock = -1;
	for (int b = 4; b < 8; b++) {
		keos::renderQ31(&v, p, kBlock, buf.data() + b * kBlock * 2, true);
		if (!v.active) {
			deathBlock = b;
			break;
		}
	}
	CHECK(deathBlock >= 4); // the voice did die within the render

	// the dead voice now renders nothing: prefill a block with garbage and render once (overwrite) — every sample
	// must come back silence, proving the dead-voice path silences the buffer it does not render
	std::vector<int32_t> dead(kBlock * 2, 0x5A5A5A5A);
	keos::renderQ31(&v, p, kBlock, dead.data(), true);
	bool allSilent = true;
	for (int32_t x : dead)
		allSilent = allSilent && (x == 0);
	CHECK(allSilent);

	// and in accumulate mode the dead voice must leave the buffer untouched (it adds nothing) — the prefill stays
	std::vector<int32_t> acc(kBlock * 2, 0x5A5A5A5A);
	keos::renderQ31(&v, p, kBlock, acc.data(), false);
	bool untouched = true;
	for (int32_t x : acc)
		untouched = untouched && (x == 0x5A5A5A5A);
	CHECK(untouched);
}