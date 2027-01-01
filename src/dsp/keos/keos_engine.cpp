/* The Keos engine's implementation — ported and simplified from the Keos synth's engine.c (the user's own
 * code). See keos_engine.h for what is kept and what is cut. Float32, no libm, no Deluge dependencies. */
#include "keos_engine.h"
#include "fastmath.h"
#include <stdint.h>
#include <string.h>
#include <type_traits>

namespace {

constexpr float SEMHI = 136.0f;  // the cutoff table's top, in MIDI-note semitones (~21 kHz): tan stays valid
constexpr int NHARM = 16;        // wavetable harmonics
constexpr float EXC_K = 0.7071f; // the exciter's high-pass damping: Butterworth Q 0.707, a smooth air band

enum { ST_OFF, ST_ATT, ST_DEC, ST_SUS, ST_REL, ST_HOLD };

// ------------------------------------------------------------------ the shared tables ---
uint32_t g_fs = 44100;
float g_a4 = 440.0f;
float g_freq[128]; // MIDI note -> Hz
float g_gtab[257]; // semitones 0..SEMHI -> g = tan(pi f/fs), linear between
// The wavetable ladder, int16-quantized at +-30000 but stored as float (64 KB): the read is the engine's hottest
// op (2-3 per sample), and holding it as float skips four int->float conversions per read. Same values as int16.
// Tables 0..31 are the original bank (byte-identical, so every existing patch's shape keeps its timbre); 32..63
// are the modern bank — 16 recipes interleaved with 16 crossfade bridges (buildWtModern).
float g_wt[64][256];

void buildFreq() {
	for (int n = 0; n < 128; n++)
		g_freq[n] = g_a4 * fm_exp2f(((float)n - 69.0f) * (1.0f / 12.0f));
}

void buildGtab() {
	for (int i = 0; i <= 256; i++) {
		float semis = (float)i * (SEMHI / 256.0f);
		float f = g_a4 * fm_exp2f((semis - 69.0f) * (1.0f / 12.0f));
		g_gtab[i] = fm_tanf(FM_PI * f / (float)g_fs);
	}
}

/* harmonic n (1..NHARM) of wavetable shape s: additive, integer ratios only, so every table is periodic
 * and the wrap never clicks. The ladder interleaves: an even table is one of the sixteen original recipes
 * (harmOld, s 0..15 builds table 2s), an odd one a bridge between its neighbours (harmNew, s 0..15 builds
 * table 2s+1). */
float harmOld(int s, int n) {
	float x = (float)n;
	switch (s) {
	case 0:
		return n == 1 ? 1.0f : 0.0f; /* sine */
	case 1:
		return (n & 1) ? ((((n - 1) >> 1) & 1) ? -0.8106f : 0.8106f) / (x * x) : 0.0f; /* triangle */
	case 2:
		return (n & 1) ? 0.6366f / x : -0.6366f / x; /* saw */
	case 3:
		return (n & 1) ? ((n & 2) ? -1.2732f : 1.2732f) / x : 0.0f; /* square */
	case 4:
		return 1.2732f * fm_sinf(FM_PI * x * 0.25f) / x; /* pulse 25% */
	case 5:
		return 1.2732f * fm_sinf(FM_PI * x * 0.125f) / x; /* pulse 12.5% */
	case 6: {                                             /* saw + triangle */
		float a = (n & 1) ? 0.6366f / x : -0.6366f / x;
		float t = (n & 1) ? ((((n - 1) >> 1) & 1) ? -0.8106f : 0.8106f) / (x * x) : 0.0f;
		return 0.6f * a + 0.6f * t;
	}
	case 7: { /* square + pulse 25 */
		float sq = (n & 1) ? ((n & 2) ? -1.2732f : 1.2732f) / x : 0.0f;
		return sq + 0.7f * 1.2732f * fm_sinf(FM_PI * x * 0.25f) / x;
	}
	case 8: { /* sine + saw (clarinet-ish) */
		float w = (n & 1) ? 0.6366f / x : -0.6366f / x;
		return (n == 1 ? 1.0f : 0.0f) + 0.4f * w;
	}
	case 9:
		return (n & 1) ? 1.0f / x : 0.0f; /* organ stack */
	case 10:
		return n <= 8 ? 1.0f : 0.6f; /* buzzy, flat-ish */
	case 11: {                       /* prime-harmonic metal */
		static const int pr[6] = {2, 3, 5, 7, 11, 13};
		static const float pa[6] = {0.8f, 0.7f, 0.6f, 0.5f, 0.4f, 0.3f};
		for (int j = 0; j < 6; j++)
			if (pr[j] == n)
				return pa[j];
		return 0.0f;
	}
	case 12:
		return fm_powf(x, -1.3f); /* mellow, fat */
	case 13:
		return (0.6366f / x) * (n <= 2 ? 1.6f : 1.0f); /* saw with a bass boost */
	case 14: {                                         /* hollow: square + triangle */
		float sq = (n & 1) ? ((n & 2) ? -1.2732f : 1.2732f) / x : 0.0f;
		float t = (n & 1) ? ((((n - 1) >> 1) & 1) ? -0.8106f : 0.8106f) / (x * x) : 0.0f;
		return sq + 0.6f * t;
	}
	case 15: { /* hybrid: saw + pulse + sine */
		float w = (n & 1) ? 0.6366f / x : -0.6366f / x;
		float p = 1.2732f * fm_sinf(FM_PI * x * 0.25f) / x;
		return 0.5f * w + 0.7f * p + (n == 1 ? 0.3f : 0.0f);
	}
	default:
		return 0.0f;
	}
}

/* the sixteen bridges: s 0..15 builds the odd table 2s+1, each one standing between two consecutive old
 * tables in timbral space. Additive, integer ratios only, like harmOld; the ones that overshoot +-1 clamp
 * in buildWt like the old recipes' Gibbs ringing always did. */
float harmNew(int s, int n) {
	float x = (float)n;
	float saw = (n & 1) ? 0.6366f / x : -0.6366f / x;
	float sq = (n & 1) ? ((n & 2) ? -1.2732f : 1.2732f) / x : 0.0f;
	float tri = (n & 1) ? ((((n - 1) >> 1) & 1) ? -0.8106f : 0.8106f) / (x * x) : 0.0f;
	float p25 = 1.2732f * fm_sinf(FM_PI * x * 0.25f) / x;
	float p12 = 1.2732f * fm_sinf(FM_PI * x * 0.125f) / x;
	switch (s) {
	case 0:
		return (n == 1 ? 1.0f : 0.0f) + 0.4f * tri; /* warm: sine <-> triangle */
	case 1:
		return 0.8f * saw + 0.4f * tri; /* soft saw: triangle <-> saw */
	case 2:
		return saw + 0.8f * sq; /* motor: saw <-> square */
	case 3:
		return p25 + 0.6f * tri; /* hollow pulse: square <-> pulse 25 */
	case 4:
		return 1.2732f * fm_sinf(FM_PI * x * (1.0f / 3.0f)) / x; /* pulse 33% */
	case 5:
		return (n == 1 ? 1.0f : 0.0f) + 0.5f * sq; /* reed: sine + square */
	case 6:
		return saw + 0.6f * ((n & 1) ? 1.0f / x : 0.0f); /* saw + organ */
	case 7:
		return ((n & 1) && n <= 13) ? 0.9f / fm_powf(x, 0.7f) : 0.0f; /* chime: sparse odd, slow decay */
	case 8:
		return (n & 1) ? 1.0f / x + 0.5f * tri : 0.0f; /* organ + triangle */
	case 9:
		return n <= 6 ? 1.0f : 6.0f / fm_powf(x, 1.5f); /* buzzy soft: flat low, steep decay */
	case 10:
		return !(n & 1) ? 0.8f / fm_powf(x, 0.8f) : 0.0f; /* even stack: even harmonics only */
	case 11:
		return (n & 1) ? (1.2732f / x) / (1.0f + x * x / 36.0f) : 0.0f; /* trapezoid */
	case 12:
		return n <= 6 ? saw : 0.0f; /* half saw: the saw's low six */
	case 13:
		return 0.5f * saw + 0.5f * sq + 0.4f * tri; /* fat stack */
	case 14:
		return 0.5f * saw + 0.7f * p12 + (n == 1 ? 0.3f : 0.0f); /* hybrid 2: saw + pulse 12.5 + sine */
	case 15:                                                     /* glass: hybrid <-> sine (the wrap) */
		return (n == 1 ? 0.25f : 0.0f) + ((n >= 7 && n <= 13 && (n & 1)) ? 0.5f : 0.0f);
	default:
		return 0.0f;
	}
}

float harm(int s, int n) {
	return (s & 1) ? harmNew(s >> 1, n) : harmOld(s >> 1, n);
}

void buildWt() {
	for (int s = 0; s < 32; s++) {
		for (int i = 0; i < 256; i++) {
			float th = (float)i * (FM_TWO_PI / 256.0f);
			float v = 0.0f;
			for (int n = 1; n <= NHARM; n++)
				v += harm(s, n) * fm_sinf((float)n * th);
			if (v > 1.0f)
				v = 1.0f;
			if (v < -1.0f)
				v = -1.0f;
			g_wt[s][i] = (float)(int16_t)(v * 30000.0f); // int16-quantized as before, held as float for the read
		}
	}
}

/* ---- the modern bank (tables 32..63) ----
 *
 * Sixteen main recipes interleaved with sixteen midpoint timbres, in the same even/odd ladder slots as the old
 * bank: table 32+2r is main recipe r, 33+2m is midpoint m. The old bank's bridges are additive blends; the modern
 * midpoints are their own timbres too — a crossfade bridge would click at the phase wrap (its two ends are
 * different waveforms) and would just duplicate what the ladder's own table-to-table lerp already does.
 *
 * Twelve mains are additive (harmModern); four are warp recipes synthesised in the time domain (their character
 * lives in the waveform — an additive approximation of phase distortion sounds like nothing). The warp functions
 * must satisfy f(0) == f(1); residual aliasing folds to lower *integer* harmonics — still periodic, and part of
 * the vintage PD character. */

/* a Lorentzian formant blob: a peak of height 1 at harmonic c, width ~sqrt(w) — cheap, no exp needed */
inline float blob(float x, float c, float w) {
	float d = x - c;
	return 1.0f / (1.0f + (d * d) / w);
}

/* a deterministic pseudo-random in 0..1 for the metal spectra (build-time only, so speed is irrelevant) */
inline float prank(int n) {
	return (float)(((((unsigned)n * 1103515245u) + 12345u) >> 16) & 0xFF) * (1.0f / 255.0f);
}

inline float frac1(float x) {
	return x - fm_floorf(x);
}

/* the twelve additive modern mains (r4..r7 are the time-domain warps, built in buildWtModern) */
float harmModern(int r, int n) {
	float x = (float)n;
	switch (r) {
	case 0: /* vowel AH: formants around h6 and h11 */
		return 0.9f * blob(x, 6.0f, 6.0f) + 0.6f * blob(x, 11.0f, 8.0f) + 0.12f / x;
	case 1: /* vowel OH: around h4 and h8 */
		return 0.9f * blob(x, 4.0f, 5.0f) + 0.6f * blob(x, 8.0f, 7.0f) + 0.12f / x;
	case 2: /* vowel EE: around h3 and h13 */
		return 0.9f * blob(x, 3.0f, 4.0f) + 0.7f * blob(x, 13.0f, 8.0f) + 0.1f / x;
	case 3: { /* FM sidebands: a dense Bessel-like cluster with ripple */
		float env = fm_exp2f(-0.45f * x);
		return env * (1.0f + 0.4f * fm_sinf(x * 1.9f)) + 0.3f * blob(x, 8.0f, 10.0f);
	}
	case 8: /* bell: sparse primes, ~n^-0.5 */
		switch (n) {
		case 1:
			return 1.0f;
		case 2:
			return 0.71f;
		case 3:
			return 0.58f;
		case 5:
			return 0.45f;
		case 7:
			return 0.38f;
		case 11:
			return 0.3f;
		case 13:
			return 0.28f;
		default:
			return 0.0f;
		}
	case 9: /* glockenspiel: the fundamental plus bright odd sparkle */
		return n == 1 ? 0.5f : ((n & 1) && n >= 5 && n <= 15) ? 0.8f * fm_powf(x, -1.2f) : 0.0f;
	case 10: /* metal: dense pseudo-random, mild tilt */
		return (0.3f + 0.7f * prank(n)) * fm_powf(x, -0.3f);
	case 11: { /* gong: dense, with a few peaks */
		float a = fm_powf(x, -0.8f);
		bool pk = n == 1 || n == 3 || n == 6 || n == 10 || n == 15;
		return a * (pk ? 1.8f : 1.0f);
	}
	case 12:
		return 1.2732f * fm_sinf(FM_PI * x * 0.1f) / x; /* pulse 10% */
	case 13:
		return 1.2732f * fm_sinf(FM_PI * x * 0.4f) / x; /* pulse 40% */
	case 14: { /* octave stack: a saw body with drawbar boosts at the octaves */
		float a = (n & 1) ? 0.45f * 0.6366f / x : -0.45f * 0.6366f / x;
		bool oc = n == 1 || n == 2 || n == 4 || n == 8;
		return a + (oc ? 0.5f : 0.0f);
	}
	case 15: /* bass stack: h1..h4 full, then a steep decay */
		return x <= 4.0f ? 0.85f : 0.85f * fm_powf(4.0f / x, 1.3f);
	default:
		return 0.0f;
	}
}

/* the four warp recipes, in the time domain. ph is 0..1; each satisfies f(0) == f(1). */
float warpPDsaw(float ph) { /* phase-distorted saw, beta 0.5 — the classic PD warp */
	float x = ph + 0.5f * fm_sinf(FM_TWO_PI * ph);
	return 2.0f * frac1(x) - 1.0f;
}
float warpPDSquare(float ph) { /* phase-distorted square */
	float x = ph + 0.4f * fm_sinf(FM_TWO_PI * ph);
	return frac1(x) < 0.5f ? 1.0f : -1.0f;
}
float warpSync(float ph) { /* hard-sync-ish: two pulses per cycle, one fat one thin */
	int half = ((int)(2.0f * ph)) & 1;
	float w = half ? 0.15f : 0.35f;
	return frac1(2.0f * ph) < w ? 1.0f : -1.0f;
}
float warpTrap(float ph) { /* warp trapezoid: fast rise, slow fall */
	if (ph < 0.10f)
		return -1.0f + 20.0f * ph;
	if (ph < 0.50f)
		return 1.0f;
	if (ph < 0.75f)
		return 1.0f - 8.0f * (ph - 0.5f);
	return -1.0f;
}

/* the sixteen midpoints: their own additive timbres, standing between the mains in timbral space like harmNew */
float harmMid(int m, int n) {
	float x = (float)n;
	switch (m) {
	case 0: /* AH <-> OH: the formants in between */
		return 0.9f * blob(x, 5.0f, 5.5f) + 0.6f * blob(x, 9.5f, 7.5f) + 0.12f / x;
	case 1: /* OH <-> EE */
		return 0.9f * blob(x, 3.5f, 4.5f) + 0.7f * blob(x, 10.5f, 8.0f);
	case 2: /* EE <-> FM: a formant plus the sideband cluster */
		return 0.8f * blob(x, 3.0f, 4.0f) + fm_exp2f(-0.4f * x) * (1.0f + 0.35f * fm_sinf(x * 2.3f)) + 0.1f / x;
	case 3: { /* FM <-> PD saw: a saw with a spectral bump */
		float saw = (n & 1) ? 0.6366f / x : -0.6366f / x;
		return saw * (1.0f + 0.5f * blob(x, 6.0f, 9.0f));
	}
	case 4: /* warp swell: a moving spectral peak */
		return blob(x, 4.0f, 12.0f) + 0.5f * blob(x, 9.0f, 16.0f) + 0.2f / x;
	case 5: /* fat pulse: pulse 25 over pulse 12.5 */
		return (0.6f * 1.2732f * fm_sinf(FM_PI * x * 0.25f) + 0.4f * 1.2732f * fm_sinf(FM_PI * x * 0.125f)) / x
		       + 0.15f / x;
	case 6: /* trapezoid, softened: the odd body plus a touch of even */
		return (n & 1) ? (1.2732f / x) / (1.0f + x * x / 64.0f) + 0.15f / x : 0.2f / x;
	case 7: /* bell <-> glock: sparse, with a ghost */
		return n == 1 ? 0.9f : n == 2 ? 0.3f : (n & 1) && n >= 3 && n <= 13 ? 0.5f * fm_powf(x, -0.7f) : 0.0f;
	case 8: /* glock <-> metal: odd sparkle, pseudo-random */
		return (n & 1) && n >= 3 ? (0.4f + 0.6f * prank(n)) * fm_powf(x, -0.5f) : 0.15f / x;
	case 9: /* metal <-> gong: dense, a peak at twelve */
		return fm_powf(x, -0.5f) * (n == 12 ? 1.7f : 1.0f) * (0.5f + 0.5f * prank(n + 7));
	case 10: /* gong -> pulse 10: the low harmonics strong, the rest gone */
		return x <= 6.0f ? 0.9f * fm_powf(x, -0.4f) : 0.0f;
	case 11:
		return 1.2732f * fm_sinf(FM_PI * x * 0.15f) / x; /* pulse 15% */
	case 12:
		return 1.2732f * fm_sinf(FM_PI * x * 0.3f) / x; /* pulse 30% */
	case 13:
		return 1.2732f * fm_sinf(FM_PI * x * 0.45f) / x; /* pulse 45% */
	case 14:                                             /* octave <-> bass: fat lows plus an octave shimmer */
		return (x <= 4.0f ? 0.8f : 0.8f * fm_powf(4.0f / x, 1.2f)) + ((n == 6 || n == 12) ? 0.35f : 0.0f);
	case 15: /* bass -> AH (the wrap): a vocal-ish low end */
		return 0.5f * blob(x, 2.0f, 3.0f) + 0.5f * blob(x, 5.0f, 4.0f) + 0.35f / x;
	default:
		return 0.0f;
	}
}

void buildWtModern() {
	/* the mains: even tables 32+2r — the four warps in the time domain, the rest additive */
	for (int r = 0; r < 16; r++) {
		float* t = g_wt[32 + 2 * r];
		for (int i = 0; i < 256; i++) {
			float ph = (float)i * (1.0f / 256.0f);
			float th = ph * FM_TWO_PI;
			float v;
			if (r == 4)
				v = warpPDsaw(ph);
			else if (r == 5)
				v = warpPDSquare(ph);
			else if (r == 6)
				v = warpSync(ph);
			else if (r == 7)
				v = warpTrap(ph);
			else {
				v = 0.0f;
				for (int n = 1; n <= NHARM; n++)
					v += harmModern(r, n) * fm_sinf((float)n * th);
			}
			if (v > 1.0f)
				v = 1.0f;
			if (v < -1.0f)
				v = -1.0f;
			t[i] = (float)(int16_t)(v * 30000.0f);
		}
	}
	/* the midpoints: odd tables 33+2m, additive like the old bank's bridges */
	for (int m = 0; m < 16; m++) {
		float* t = g_wt[33 + 2 * m];
		for (int i = 0; i < 256; i++) {
			float th = (float)i * (FM_TWO_PI / 256.0f);
			float v = 0.0f;
			for (int n = 1; n <= NHARM; n++)
				v += harmMid(m, n) * fm_sinf((float)n * th);
			if (v > 1.0f)
				v = 1.0f;
			if (v < -1.0f)
				v = -1.0f;
			t[i] = (float)(int16_t)(v * 30000.0f);
		}
	}
}

/* The shape split, hoisted per block: the shape (sh) is fixed within a block — only the phase moves per sample —
 * so wtSetup computes the two tables and the lerp weight once, and wtReadW does just the per-sample read. The
 * ladder is int16-quantized but held as float, so the read carries no int->float conversions. */
struct WtSetup {
	const float* w0;
	const float* w1;
	float fr;
	const float* side; // the nearest ladder rung — the side pair's single-table read (see wtReadWSide)
};

inline WtSetup wtSetup(float sh) {
	int b = (int)sh >> 3; // sh is the ladder's float position 0..511; a table is 8 steps
	float fr = (sh - (float)(b << 3)) * (1.0f / 8.0f);
	return {g_wt[b], g_wt[(b + 1) & 63], fr, fr < 0.5f ? g_wt[b] : g_wt[(b + 1) & 63]};
}

/* one wavetable read with a hoisted shape split: ph is 0..1, the result is +-1 (the tables are +-30000) */
inline float wtReadW(const WtSetup& s, float ph) {
	float pos = ph * 256.0f;
	if (pos < 0.0f)
		pos += 256.0f; // a phase that dipped below 0 wraps a full cycle — the tables are periodic
	int i0 = (int)pos;
	float fp = pos - (float)i0;
	int i1 = (i0 + 1) & 255;
	float a0 = s.w0[i0] + (s.w0[i1] - s.w0[i0]) * fp;
	float a1 = s.w1[i0] + (s.w1[i1] - s.w1[i0]) * fp;
	return (a0 + (a1 - a0) * s.fr) * (1.0f / 30000.0f);
}

/* Render-internal read: every phase the sample loop feeds this is provably 0..1 (noteOn starts them at
 * o1_phase/256 or 0, every increment is > 0, and each wrap keeps [0,1) on both the -= 1.0f and the floor path),
 * so pos = ph*256 is 0..256 and never negative — the negative-phase wrap wtReadW carries is dead here. Identical
 * arithmetic, one compare+branch fewer per read (the render does 1-5 reads per sample). */
inline float wtReadWRender(const WtSetup& s, float ph) {
	float pos = ph * 256.0f;
	int i0 = (int)pos;
	float fp = pos - (float)i0;
	int i1 = (i0 + 1) & 255;
	float a0 = s.w0[i0] + (s.w0[i1] - s.w0[i0]) * fp;
	float a1 = s.w1[i0] + (s.w1[i1] - s.w1[i0]) * fp;
	return (a0 + (a1 - a0) * s.fr) * (1.0f / 30000.0f);
}

/* The side pair's read: the nearest ladder rung — single-table and nearest-entry, so the shape-morph lerp (one
 * more load, an int->float convert and three flops on the dependent path) is dropped; only the scale multiply
 * remains. The side pair is a quiet overlay whose level is the WIDTH knob's, while on the Cortex-A9 the morph
 * lerp chain is a ~30-cycle dependent VFP chain — two of them per sample cost about half the whole default
 * patch. Reading the nearest rung (the block's fr picks w0 or w1, hoisted in wtSetup) keeps the ensemble width
 * at roughly a third of that price, at the cost of a slight side-timbre shift at high WIDTH; the core oscillator
 * keeps the full linear read, so the sound's centre stays exactly as it was.
 * ph is 0..1, so ph*256 is 0..256 and the index is 0..255 — no wrap, no mask. */
inline float wtReadWSide(const WtSetup& s, float ph) {
	return s.side[(int)(ph * 256.0f)] * (1.0f / 30000.0f);
}

/* one wavetable read from scratch (the public wtRead and any one-off caller): sh is the ladder position 0..511 */
float wtSample(float sh, float ph) {
	return wtReadW(wtSetup(sh), ph);
}

/* one sample of the TPT state-variable filter, in the verified trapezoidal form: g prewarps the cutoff
 * (tan(pi fc/fs)), k damps (1/Q), den = 1 + g(g + k);
 *     s1 = ((1 - g*g - g*k) S1 + g(u + u_prev) - 2g S2) / den
 *     s2 = S2 + g (s1 + S1)          HP = u - k s1 - s2,  BP = s1,  LP = s2
 * mode picks the output: 0 LP, 1 BP, 2 HP. The caller hoists ca = (1 - g g - g k)/den and c2 = g/den (the one
 * divide): with the filter env off they are constant for the whole block, so this is the per-sample form with no
 * multiply chain and no divide. g and k are still passed for the s2 integrator and the HP output. */
inline float svfStep(float* S1, float* S2, float* UP, float u, float ca, float c2, float g, float k, int mode) {
	float s1 = ca * *S1 + c2 * (u + *UP) - 2.0f * c2 * *S2;
	float s2 = *S2 + g * (s1 + *S1);
	*UP = u;
	*S1 = s1;
	*S2 = s2;
	if (mode == 1)
		return s1;
	if (mode == 2)
		return u - k * s1 - s2;
	return s2;
}

/* one sample of an ADSR; returns 1 when the stage ran to its end (for the amp env: the voice is free) */
int envStep(float* val, int* stage, float ra, float rd, float rr, float sus) {
	switch (*stage) {
	case ST_ATT:
		*val += ra;
		if (*val >= 1.0f) {
			*val = 1.0f;
			*stage = ST_DEC;
		}
		break;
	case ST_DEC:
		*val -= rd;
		if (*val <= sus) {
			*val = sus;
			*stage = ST_SUS;
		}
		break;
	case ST_REL:
		*val -= rr;
		if (*val <= 0.0f) {
			*val = 0.0f;
			*stage = ST_OFF;
			return 1;
		}
		break;
	default:
		break; // SUS and HOLD hold their level
	}
	return 0;
}

/* the wavefolder: piecewise-linear reflections, amount 0..1 (0 passes straight through). The signal is
 * amplified by g = 1+3f, folded by reflecting off +-1, then crossfaded back to dry by f. */
inline float fold1(float x, float f) {
	float g = 1.0f + 3.0f * f;
	float r = x * g;
	if (r > 1.0f) {
		r = 2.0f - r;
		if (r < -1.0f)
			r = -2.0f - r;
	}
	else if (r < -1.0f) {
		r = -2.0f - r;
		if (r > 1.0f)
			r = 2.0f - r;
	}
	return x + f * (r - x);
}

/* 0.5 ms .. 8 s for A/D, 1 ms .. 16 s for R, log in the knob */
float adsrTime(uint8_t p, int rel) {
	return fm_exp2f((float)p * (14.0f / 127.0f) - (rel ? 10.0f : 11.0f));
}

inline int clampNote(int n) {
	return n < 0 ? 0 : n > 127 ? 127 : n;
}
inline int clampI(int v, int lo, int hi) {
	return v < lo ? lo : v > hi ? hi : v;
}

} // namespace

namespace keos {

void init(uint32_t sampleRate) {
	g_fs = sampleRate ? sampleRate : 44100u;
	g_a4 = 440.0f;
	buildFreq();
	buildGtab();
	buildWt();
	buildWtModern();
}

float wtRead(uint16_t shape, float phase) {
	if (phase >= 1.0f)
		phase -= 1.0f;
	else if (phase < 0.0f)
		phase += 1.0f;
	return wtSample((float)shape, phase);
}

void noteOn(KeosVoice* v, const KeosParams& p, int note, int vel) {
	v->active = 1;
	v->note = clampNote(note);
	v->vel = vel < 1 ? 1 : vel > 127 ? 127 : vel;
	v->stage = ST_ATT;
	v->fstage = ST_ATT;
	v->val = 0.0f;
	v->fval = 0.0f;
	// the phases start where the patch says; the sub starts empty
	float ph1 = (float)p.o1_phase * (1.0f / 256.0f);
	if (ph1 >= 1.0f)
		ph1 -= 1.0f;
	v->ph1 = ph1;
	v->phs = 0.0f;
	v->lfsr = (uint32_t)v->note * 2654435761u + 0x1234ABCDu; // nonzero: the xorshift never sticks at zero
	if (v->lfsr == 0)
		v->lfsr = 1u;
	// the filters and the exciter start empty: a re-struck note must not click through stale state
	v->s1 = v->s2 = v->up = 0.0f;
	v->t1 = v->t2 = v->tup = 0.0f;
	v->ex1 = v->ex2 = v->exup = 0.0f;
	// the stereo width's side pair starts in step with o1 too (deterministic per note)
	v->phWL = v->phWR = ph1;
	// the supersaw's six side saws: free-running phases randomized per note from the xorshift (classic supersaw
	// behaviour — no two notes alike, no flam). Seeded from the same lfsr the noise uses, so a note's supersaw
	// is deterministic for that note but different between notes.
	for (int k = 0; k < 6; k++) {
		v->lfsr ^= v->lfsr << 13;
		v->lfsr ^= v->lfsr >> 17;
		v->lfsr ^= v->lfsr << 5;
		v->phSS[k] = (float)(v->lfsr & 0xFFFFu) * (1.0f / 65536.0f);
	}
}

void noteOff(KeosVoice* v) {
	if (v->stage != ST_OFF && v->stage != ST_REL)
		v->stage = ST_REL;
	if (v->fstage != ST_REL && v->fstage != ST_OFF)
		v->fstage = ST_REL;
}

/* The sample loop, templated on the output width so the Deluge's mono path and the (test-facing) stereo path share
 * one body. kStereo writes outA/outR with the two pan gains; mono writes outA with the averaged gain (gl+gr)/2 —
 * exactly what the Deluge's (L+R)/2 collapse produces, with the osc centre-panned.
 *
 * OutT is the output sample type. float (render / renderMono): accumulates (+=), so the caller zeroes the buffer
 * first (a voice that ends mid-block leaves the tail silent); @p overwrite is ignored. int32 Q31 (renderQ31 /
 * renderMonoQ31): each sample is converted with q31FromFloat and stored (=) or accumulated (+=) over the Deluge's
 * noise per @p overwrite; the output is bit-identical to q31FromFloat() of the matching float render. Templating on
 * the buffer type keeps the __restrict hint on the float instantiation exactly as it was. */
template <bool kStereo, typename OutT>
// __restrict: the output buffers never alias the voice's state (every caller keeps them apart), so GCC can hold
// the ~15 float state fields in registers instead of reloading them after every output store — the sample loop's
// biggest single win.
static void renderImpl(KeosVoice* __restrict v, const KeosParams& p, int numSamples, OutT* __restrict outA,
                       OutT* __restrict outB, [[maybe_unused]] bool overwrite) {
	// In Q31 overwrite mode the engine owns the whole output buffer (the sound layer's paired-sources path does
	// not clear it — that is the point of overwrite). A voice that renders nothing at all, or stops mid-block,
	// must still leave silence in the samples it did not write, exactly what the old float-scratch path produced
	// (its memset + full-length convert loop). On the Deluge these exits never run — noteOff is never called and
	// the amp envelope is a neutral gate at val=1 — so this is dead code there; it keeps the API's contract
	// explicit, and the zeroing runs once at note end, never in the steady-state loop.
	auto silenceUnwritten = [&](int fromSample) {
		if constexpr (std::is_same_v<OutT, int32_t>) {
			if (overwrite) {
				int first = fromSample * (kStereo ? 2 : 1);
				int last = numSamples * (kStereo ? 2 : 1);
				for (int j = first; j < last; j++)
					outA[j] = 0;
			}
		}
	};

	if (!v->active || v->stage == ST_OFF) {
		silenceUnwritten(0);
		return;
	}
	// A voice decayed to silence and held or sustained renders nothing: skip it (its state is frozen, and
	// noteOn resets it). ST_REL is never skipped — a releasing voice must render to reach ST_OFF.
	if (v->val <= 0.0f && (v->stage == ST_SUS || v->stage == ST_HOLD)) {
		silenceUnwritten(0);
		return;
	}

	const float fsf = (float)g_fs;
	const int ftype = p.filt_type;
	const int fmode = ftype == 2 ? 1 : ftype == 3 ? 2 : 0; // BP, HP, else LP

	// ---- per-block setup: everything the sample loop reads, computed once ----
	const float f0 = g_freq[clampNote(v->note)];
	const float inc1 = f0 * fm_exp2f((float)p.o1_octave) / fsf;
	// the phase wrap: with the increment under 1 the phase stays under 2 (it's never negative), so a single
	// -= 1.0f is exact; at or above 1 — octave +2 on top notes — the wrap takes the exact floor path instead
	const bool wrap1 = inc1 < 1.0f;
	const float sh1 = fm_clampf((float)p.o1_shape, 0.0f, 511.0f);
	const WtSetup ws1 = wtSetup(sh1); // the shape is fixed for the block: hoist the table pair + lerp weight

	// the character
	const float fc1 = (float)p.o1_fold * (1.0f / 127.0f);
	const float fd1 = p.o1_drive ? 1.0f + (float)p.o1_drive * (3.0f / 127.0f) : 0.0f;

	// the sub and the noise
	const int so = clampI((int)p.sub_oct, -2, 0);
	const bool subOn = p.sub_lvl != 0;
	const float subInc = subOn ? f0 * fm_exp2f((float)so) / fsf : 0.0f;
	const bool wrapS = subInc < 1.0f;
	const float subGain = (float)p.sub_lvl * (0.5f / 127.0f);
	const float subShp = 16.0f * (float)p.sub_shape;
	const WtSetup wss = wtSetup(subShp);
	const bool noiseOn = p.noise_lvl != 0;
	const float nz = (float)p.noise_lvl * (0.5f / 127.0f);

	// the levels and the output gain
	const float lvl1 = (float)p.o1_level * (0.5f / 127.0f);
	const float baseAmp = ((float)v->vel * (1.0f / 127.0f)) * ((float)p.volume * (0.25f / 127.0f));
	// In steady state (SUS/HOLD) the amp envelope is frozen for the whole block — nothing steps it, and noteOff
	// only happens between blocks — so the per-sample step is skipped and the amp is the block's constant
	const bool envRuns = v->stage == ST_ATT || v->stage == ST_DEC || v->stage == ST_REL;
	const float ampStatic = v->val * baseAmp;

	// the filter's per-block constants
	const float q = 0.5f + (float)p.filt_reso * (15.5f / 127.0f);
	const float k = 1.0f / q;
	const float famt = ((float)p.filt_env - 64.0f) * (72.0f / 63.0f);
	const float cut0 = 12.0f + (float)p.filt_cutoff * ((SEMHI - 12.0f) / 127.0f);
	// the key follow: the played note opens the cutoff — at max, +36 semitones at the keyboard's top
	// (~3.4 semitones per octave of tracking), the bottom staying at the patch's cutoff
	const float ksems = (float)p.filt_key * (36.0f / 127.0f) * ((float)clampNote(v->note) * (1.0f / 127.0f));

	// The filter env is the only thing that moves the cutoff between samples. With it off (famt == 0 — always in
	// the Deluge's patch), the cutoff, and so the filter's g and its 1/den, are constant for the whole block:
	// hoist the table lookup and its divide out of the sample loop.
	const bool fenvCutoffOn = famt != 0.0f;
	float ggBase = 0.0f, ginvBase = 0.0f, caBase = 0.0f, c2Base = 0.0f;
	if (!fenvCutoffOn) {
		float semis = fm_clampf(cut0 + ksems, 2.0f, SEMHI);
		float t = semis * (256.0f / SEMHI);
		int gi = (int)t;
		if (gi > 255)
			gi = 255;
		ggBase = g_gtab[gi] + (g_gtab[gi + 1] - g_gtab[gi]) * (t - (float)gi);
		ginvBase = 1.0f / (1.0f + ggBase * (ggBase + k));
		caBase = (1.0f - ggBase * ggBase - ggBase * k) * ginvBase; // hoist the per-sample coefficient chain
		c2Base = ggBase * ginvBase;
	}

	// the envelope rates: constant within a block, the values step per sample
	const float sus = (float)p.aenv_s * (1.0f / 127.0f);
	const float ra = 1.0f / (adsrTime(p.aenv_a, 0) * fsf);
	const float rd = (1.0f - sus) / (adsrTime(p.aenv_d, 0) * fsf);
	const float rr = 1.0f / (adsrTime(p.aenv_r, 1) * fsf);
	const float fsus = (float)p.fenv_s * (1.0f / 127.0f);
	// the filter env's rates only matter while it moves the cutoff (fenvCutoffOn — never in the Deluge's patch,
	// where the filter env was removed): skip the three exp2f's otherwise
	float fra = 0.0f, frd = 0.0f, frr = 0.0f;
	if (fenvCutoffOn) {
		fra = 1.0f / (adsrTime(p.fenv_a, 0) * fsf);
		frd = (1.0f - fsus) / (adsrTime(p.fenv_d, 0) * fsf);
		frr = 1.0f / (adsrTime(p.fenv_r, 1) * fsf);
	}

	// the exciter's per-block constants: a high-pass taps the signal's top end (the crossover at TONE's
	// height, 84..120 semitones), the tap is saturated by DRIVE and mixed back at AMT. Both bytes zero, the
	// stage is off entirely.
	const bool exOn = p.exc_amt > 0;
	float exG = 0.0f, exInv = 0.0f, exMix = 0.0f, exDrv = 0.0f, exCa = 0.0f, exC2 = 0.0f;
	if (exOn) {
		float semis = 84.0f + (float)p.exc_tone * (36.0f / 127.0f);
		float t = semis * (256.0f / SEMHI);
		int gi = (int)t;
		if (gi > 255)
			gi = 255;
		exG = g_gtab[gi] + (g_gtab[gi + 1] - g_gtab[gi]) * (t - (float)gi);
		exInv = 1.0f / (1.0f + exG * (exG + EXC_K));
		exCa = (1.0f - exG * exG - exG * EXC_K) * exInv; // the exciter's crossover is fixed for the block
		exC2 = exG * exInv;
		exMix = (float)p.exc_amt * (0.4f / 127.0f);
		exDrv = 1.0f + (float)p.exc_amt * (7.0f / 127.0f);
	}

	// the stereo width: two clean copies of o1, +-8 cents, riding ON TOP of the filtered core (post-filter,
	// post-exciter — the "airy" side). They read o1's shape (ws1) with no character, and their increments
	// derive from inc1, so they follow the octave with the voice.
	// WIDTH 0 skips the module entirely (and the mono output never runs it): zero cost, bit-identical.
	const bool widthOn = p.width > 0;
	const float sideIncL = widthOn ? inc1 * fm_exp2f(8.0f / 1200.0f) : 0.0f;
	const float sideIncR = widthOn ? inc1 * fm_exp2f(-8.0f / 1200.0f) : 0.0f;
	// the side pair's phase wrap: L carries the larger increment, so its flag covers both (wrapU's 1% margin
	// rule — below it a single -= 1.0f is exact; above it, the floor path)
	const bool wrapW = sideIncL < 0.99f;
	const float sideGain = (float)p.width * (1.0f / 127.0f) * lvl1; // the side up to 1x o1's level per channel
	// the side gain with the frozen amp: in SUS/HOLD the amp is block-constant, so the per-sample sideGain*amp
	// multiply hoists out of the loop (bit-identical); ATT/DEC/REL keep the per-sample multiply in the loop
	const float sgStatic = sideGain * ampStatic;

	// the supersaw: six detuned copies of o1's shape (a classic supersaw's spacing) riding over the core before the
	// character stage and the sub, so they blend with both oscillators through the same chain. The center IS o1
	// (the Shape/Octave/Fold/Drive knobs apply to it); the six sides read the same shape (ws1) with the cheap
	// nearest-rung read. SUPERSAW 0 skips the module entirely: zero cost, bit-identical.
	// The detune is the classic supersaw spacing in cents — about +-7 cents on the outer pair at SPREAD 0, widening to
	// about +-21 at 127. SPREAD scales the detune ONLY: the six sides ride at a fixed level, so SPREAD can never
	// mute them (the mix below is mono — o1 is pre-stereo-split — so a "pan" here would just be phase inversion).
	// The sides' level is NOT scaled by lvl1: each rides at up to 0.5x the core, so the six together (3x) always
	// outweigh the core (1x) and the ensemble can never phase-cancel into silence — it stays fat at every SPREAD.
	// (Scaling by lvl1 here made it square against the uin = o1*lvl1 below, leaving the supersaw a few percent —
	// inaudible — and near the core's level, where the sides could cancel it.) The whole stack is still gated by
	// the osc level via uin = o1*lvl1, so an off/quiet osc takes the supersaw with it.
	const bool ssOn = p.supersaw > 0;
	float incSS[6];
	float ssGain = 0.0f;
	if (ssOn) {
		// the detune scale: 1x at SPREAD 0 (the tight classic spacing), up to 3x at 127 — a wide, glassy supersaw
		const float detScale = 1.0f + (float)p.spread * (2.0f / 127.0f);
		// the classic supersaw spacing as frequency ratios: the three pairs at +-7 / +-4 / +-1.5 cents
		// (2^(cents/1200) - 1), inner to outer
		static constexpr float kSSOffset[6] = {-0.004060f, -0.002313f, -0.000868f, 0.000868f, 0.002313f, 0.004060f};
		for (int k = 0; k < 6; k++) {
			incSS[k] = inc1 * (1.0f + kSSOffset[k] * detScale);
		}
		ssGain = (float)p.supersaw * (0.5f / 127.0f);
	}

	// the pan (the filter is mono)
	float panBase = ((float)p.o1_pan - 64.0f) * (1.0f / 63.0f);
	float ang = (panBase + 1.0f) * (FM_PI * 0.25f);
	const float gl = fm_cosf(ang);
	const float gr = fm_sinf(ang);
	[[maybe_unused]] const float gsum =
	    (gl + gr) * 0.5f; // the mono output gain: what the Deluge's (L+R)/2 collapse yields

	// ---- the sample loop ----
	for (int i = 0; i < numSamples; i++) {
		// the amp envelope only moves in ATT/DEC/REL; in SUS/HOLD it's frozen for the block (envRuns above)
		float amp;
		if (envRuns) {
			if (envStep(&v->val, &v->stage, ra, rd, rr, sus)) {
				v->active = 0;       // the voice is free for the next note
				silenceUnwritten(i); // sample i was not rendered: silence the rest of the buffer (Q31 overwrite)
				break;
			}
			amp = v->val * baseAmp;
		}
		else {
			amp = ampStatic;
		}
		// the filter env only matters if it moves the cutoff; with it off (the Deluge's neutral patch) fval is
		// dead, so don't step it
		if (fenvCutoffOn)
			envStep(&v->fval, &v->fstage, fra, frd, frr, fsus);

		// with the filter env off the cutoff can't move within the block: use the hoisted coefficients, no
		// per-sample table lookup, divide, or coefficient chain
		float gg = ggBase, ca = caBase, c2 = c2Base;
		if (fenvCutoffOn) {
			// this sample's cutoff in semitones: patch + key follow + the filter env. fval is 0..1, so the env's
			// swing is famt * (fval - 0.5) semitones.
			float semis = fm_clampf(cut0 + ksems + famt * (v->fval - 0.5f), 2.0f, SEMHI);
			float t = semis * (256.0f / SEMHI);
			int gi = (int)t;
			if (gi > 255)
				gi = 255;
			gg = g_gtab[gi] + (g_gtab[gi + 1] - g_gtab[gi]) * (t - (float)gi);
			float ginv = 1.0f / (1.0f + gg * (gg + k));
			ca = (1.0f - gg * gg - gg * k) * ginv;
			c2 = gg * ginv;
		}
		// the phase
		float ph = v->ph1 + inc1;
		if (ph >= 1.0f)
			ph -= wrap1 ? 1.0f : (float)(int)ph;
		v->ph1 = ph;

		float o1 = wtReadWRender(ws1, ph);

		// the supersaw: six detuned copies of o1's shape, mixed in before the character stage and the sub, so
		// they blend with both oscillators through the same fold/drive/filter/amp chain. The sides read the same
		// shape (ws1) with the cheap nearest-rung read, all at a fixed level (SPREAD moves the detune only).
		if (ssOn) {
			float ssMix = 0.0f;
			for (int k = 0; k < 6; k++) {
				float phs2 = v->phSS[k] + incSS[k];
				if (phs2 >= 1.0f)
					phs2 -=
					    1.0f; // the increments stay under 1 (the offsets are < 0.013), so a single subtract is exact
				v->phSS[k] = phs2;
				ssMix += wtReadWSide(ws1, phs2);
			}
			o1 += ssMix * ssGain;
		}

		// the character, gated
		if (fc1 > 0.0f)
			o1 = fold1(o1, fc1);
		if (fd1 > 0.0f)
			o1 = fm_tanhf(o1 * fd1) * 1.3f;

		float uin = o1 * lvl1;
		if (subOn) {
			float phs = v->phs + subInc;
			if (phs >= 1.0f)
				phs -= wrapS ? 1.0f : (float)(int)phs;
			v->phs = phs;
			uin += wtReadWRender(wss, phs) * subGain;
		}
		if (noiseOn) {
			uint32_t r = v->lfsr;
			r ^= r << 13;
			r ^= r >> 17;
			r ^= r << 5;
			v->lfsr = r;
			// noise: squared amp, a fast-dying thump (computed here, not per sample: noise is usually off)
			uin += ((float)(r & 0xFFFFu) * (1.0f / 32768.0f) - 1.0f) * ((v->val * v->val) * nz);
		}

		float out;
		if (ftype == 1) { // LP24: two stages in series
			float a = svfStep(&v->s1, &v->s2, &v->up, uin, ca, c2, gg, k, 0);
			out = svfStep(&v->t1, &v->t2, &v->tup, a, ca, c2, gg, k, 0);
		}
		else {
			out = svfStep(&v->s1, &v->s2, &v->up, uin, ca, c2, gg, k, fmode);
		}
		out *= amp;

		if (exOn) { // the exciter: tap the top end, saturate, mix back — the "air"
			float hp = svfStep(&v->ex1, &v->ex2, &v->exup, out, exCa, exC2, exG, EXC_K, 2);
			out += fm_tanhf(hp * exDrv) * exMix;
		}

		// the channel values: computed once, identically for both output formats, so the Q31 output is exactly
		// q31FromFloat() of the float output (unit-tested)
		float lVal, rVal;
		if constexpr (kStereo) {
			if (widthOn) {
				// the side pair: each channel gets its own +-8-cent copy of o1's waveform, mixed over the
				// filtered core (which stays identical in both channels). sg carries the amp envelope — and
				// with it the velocity — so the side swells and dies with the note. The reads are nearest-entry
				// (wtReadWSide): the side is a quiet overlay, and its lerp chains cost about half the default
				// patch on the Cortex-A9 — the core keeps the full linear read.
				float pwL = v->phWL + sideIncL;
				if (pwL >= 1.0f)
					pwL -= wrapW ? 1.0f : (float)(int)pwL;
				v->phWL = pwL;
				float pwR = v->phWR + sideIncR;
				if (pwR >= 1.0f)
					pwR -= wrapW ? 1.0f : (float)(int)pwR;
				v->phWR = pwR;
				float sg = envRuns ? sideGain * amp : sgStatic;
				lVal = (out + wtReadWSide(ws1, pwL) * sg) * gl;
				rVal = (out + wtReadWSide(ws1, pwR) * sg) * gr;
			}
			else {
				lVal = out * gl;
				rVal = out * gr;
			}
		}
		else {
			lVal = out * gsum;
		}

		if constexpr (std::is_same_v<OutT, int32_t>) {
			// Q31 direct: convert and store (or accumulate over the Deluge's noise). Stereo interleaves L,R into
			// outA (outB is unused); mono is a single channel.
			if constexpr (kStereo) {
				int32_t ql = q31FromFloat(lVal);
				int32_t qr = q31FromFloat(rVal);
				if (overwrite) {
					outA[2 * i] = ql;
					outA[2 * i + 1] = qr;
				}
				else {
					outA[2 * i] += ql;
					outA[2 * i + 1] += qr;
				}
			}
			else {
				int32_t q = q31FromFloat(lVal);
				if (overwrite) {
					outA[i] = q;
				}
				else {
					outA[i] += q;
				}
			}
		}
		else {
			if constexpr (kStereo) {
				outA[i] += lVal;
				outB[i] += rVal;
			}
			else {
				outA[i] += lVal;
			}
		}
	}
}

void render(KeosVoice* v, const KeosParams& p, int numSamples, float* outL, float* outR) {
	renderImpl<true, float>(v, p, numSamples, outL, outR, false);
}

void renderMono(KeosVoice* v, const KeosParams& p, int numSamples, float* out) {
	renderImpl<false, float>(v, p, numSamples, out, nullptr, false);
}

void renderQ31(KeosVoice* v, const KeosParams& p, int numSamples, int32_t* out, bool overwrite) {
	renderImpl<true, int32_t>(v, p, numSamples, out, nullptr, overwrite);
}

void renderMonoQ31(KeosVoice* v, const KeosParams& p, int numSamples, int32_t* out, bool overwrite) {
	renderImpl<false, int32_t>(v, p, numSamples, out, nullptr, overwrite);
}

} // namespace keos