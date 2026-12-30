/* The Keos synth engine, ported lighter into the Deluge (the user's own Keos code).
 *
 * A float32 spectral-hybrid voice: one wavetable oscillator with a 256-step shape morph, a sub oscillator and an
 * LFSR noise, oscillator character (wavefold / tanh drive), a multi-mode TPT state-variable filter
 * (LP12 / LP24 / BP / HP) with its own envelope and key follow, and the "air" exciter — a saturated high-pass tap
 * mixed back over the top end. Float32, no libm (fastmath.h), no Deluge dependencies, so it builds and renders on
 * the host.
 *
 * Cut from the original (the Deluge already provides these): the struck resonators, the formant bank, the
 * internal LFOs and modulation envelopes (the Deluge's mod matrix drives these params), the FX chain (the
 * Deluge's global FX), unison, drift, disforms, fine tunes, and glide/mono (the Deluge voice layer).
 *
 * One KeosVoice is one note's state; the Deluge's voice allocator owns polyphony, so the engine has no slot
 * management. keos_init builds the shared wavetable ladder and filter tables once at boot; the per-voice
 * state is reset by keos_note_on. */
#pragma once
#include <stdint.h>

namespace keos {

/// One voice's parameters for a render block — the kept patch fields, in the engine's native 0..127 / 0..255
/// ranges. The Deluge glue maps resolved param values into these; the host tests fill them directly.
struct KeosParams {
	// Oscillator 1: a wavetable morph position, an octave, a level, a phase start and a pan
	uint16_t o1_shape; // 0..511: the ladder's position (64 tables, 8 morph steps each)
	int8_t o1_octave;  // -2 .. +2
	uint8_t o1_level;  // 0..127
	uint8_t o1_phase;  // 0..255: the note starts 0..360 degrees in
	uint8_t o1_pan;    // 0..127, 64 the centre
	// Oscillator 1's character, before the sum: folded, driven
	uint8_t o1_fold;  // 0..127 (0 off)
	uint8_t o1_drive; // 0..127 (0 off)
	// The sub oscillator and the noise
	uint8_t sub_lvl;   // 0..127 (0 off)
	int8_t sub_oct;    // -2 .. 0: octaves below the note
	uint8_t sub_shape; // 0..5: a pure ladder position (16x)
	uint8_t noise_lvl; // 0..127
	// The filter: a multi-mode 2-pole resonant low-pass, 24 dB as two in series
	uint8_t filt_type;   // 0 LP12, 1 LP24, 2 BP, 3 HP
	uint8_t filt_cutoff; // 0..127
	uint8_t filt_reso;   // 0..127: the resonance's peak (0 the flattest)
	uint8_t filt_env;    // 0..127, 64 none: below closes, above opens
	uint8_t filt_key;    // 0..127: how much the played note moves the cutoff
	// The exciter: the high-frequency "air"
	uint8_t exc_amt;  // 0..127: how much air is added (0 off)
	uint8_t exc_tone; // 0..127: the crossover's height it is added at
	// The amp and filter envelopes: four knobs each (log times, the sustain a level)
	uint8_t aenv_a, aenv_d, aenv_s, aenv_r;
	uint8_t fenv_a, fenv_d, fenv_s, fenv_r;
	// The patch volume
	uint8_t volume; // 0..127
	// The pseudo-unison: one detuned, drifting, Haas-delayed copy of osc 1, mixed in before the filter.
	// An extremely light "fat/analog" thickener — no extra voice, no extra Deluge voice slot, one extra wavetable
	// read. MIX 0 skips the whole module (zero cost), so patches that don't use it are untouched. The copy can
	// also sit an octave away and read a different ladder position (UNI OCT / UNI SHAPE): a detuned,
	// shape-shifted, octave-spread copy is what reads as a supersaw.
	uint8_t uni_mix;    // 0..127: the copy's level, up to 1.5x o1's (0 off)
	uint8_t uni_detune; // 0..127: the copy's static detune, 0..50 cents
	uint8_t uni_haas;   // 0..127: the copy's Haas delay, 0..1 ms (0 undelayed)
	uint8_t uni_drift;  // 0..127: the drift LFO's rate, ~0.05..13 Hz (log); 63 the legacy 0.8 Hz centre
	int8_t uni_oct;     // -1..+1: the copy plays an octave below/above o1 (0 the same octave)
	int16_t uni_shape;  // -256..+256: the copy's ladder offset from o1's shape (0 the same shape)
	// The per-note analog character: every note gets a fixed random detune, shared by all its oscillators
	uint8_t analog; // 0..127: the detune's range, +-0..10 cents (0 perfect pitch)
	// The stereo width: two clean copies of osc 1 at +-8 cents ride ON TOP of the filtered core (post-filter,
	// post-exciter — the "airy" side), one per channel, so the image opens up without touching the core's
	// character. The side reads are nearest-entry (no interpolation lerp — the core keeps the full linear read):
	// the side pair is a quiet overlay, and on the Cortex-A9 its lerp chains cost about half the default patch.
	// 0 skips the module entirely (mono, zero cost); the Deluge's voice only renders stereo when this is up,
	// so a width-0 patch is bit-identical to the old mono render.
	uint8_t width; // 0..127: the side pair's level, up to 1x o1's level per channel (0 = mono)
};

/// One note's persistent state. The render writes the phases, the feedback register and the filters' state
/// back per sample; keos_note_on resets it for a new note.
struct KeosVoice {
	int active;
	int note, vel;
	int stage, fstage;    // amp env / filter env stage
	float val, fval;      // amp / filter envelope values
	float ph1;            // the oscillator's phase, in turns
	float phs;            // the sub oscillator's phase
	uint32_t lfsr;        // the noise's xorshift state
	float analogOct;      // the note's fixed random detune, in octaves (set at noteOn; 0 perfect pitch)
	float s1, s2, up;     // filter stage A
	float t1, t2, tup;    // filter stage B (LP24)
	float ex1, ex2, exup; // the exciter's high-pass state
	// The pseudo-unison's state: the copy's phase, its drift LFO's phase (turns), and the Haas ring. The ring is
	// 48 floats (~1.09 ms at 44.1 kHz, more than the 0..1 ms the HAAS param spans); ~200 B per voice.
	float phU;
	float uniLfo;
	float uniDly[48];
	uint8_t uniDlyIdx;
	// The stereo width's side pair: two clean copies of o1's phase, in turns. Only advanced while a stereo
	// render runs with width > 0; noteOn resets them in step with o1.
	float phWL, phWR;
};

/// Build the shared tables (the MIDI->Hz table, the filter's tan table, the wavetable ladder) for a sample
/// rate. Call once at boot, before any voice renders.
void init(uint32_t sampleRate);

/// Start a note: retrigger both envelopes and reset the voice's phases, filters and the exciter's state.
void noteOn(KeosVoice* v, const KeosParams& p, int note, int vel);

/// Release: the amp and filter envelopes go into release (the voice keeps rendering until they reach zero).
void noteOff(KeosVoice* v);

/// Render @p numSamples of stereo output into @p outL / @p outR (each @p numSamples floats, full scale
/// about +-1), advancing the voice's state. A voice whose envelope has run to zero and is held or sustained
/// renders silence and is marked inactive.
void render(KeosVoice* v, const KeosParams& p, int numSamples, float* outL, float* outR);

/// The same render collapsed to mono into @p out (@p numSamples floats): the two pan gains averaged, (gl+gr)/2,
/// which is exactly what a (L+R)/2 downmix of @c render yields. The Deluge's voice uses this whenever it renders
/// mono — width 0, or a mono output (speaker-only) — where the stereo split and the width's side pair would be
/// wasted work; it skips the side pair entirely, so a width-0 voice is bit-identical here and in @c render.
/// Accumulates (+=) like @c render.
void renderMono(KeosVoice* v, const KeosParams& p, int numSamples, float* out);

/// One cycle of a wavetable shape, phase 0..1: the UI's wave strip. Returns about +-1.
float wtRead(uint16_t shape, float phase);

/// float to Q31, clamped — the Deluge's oscBuffer format. The engine's output is about +-1 (its volume param caps
/// it near 0.25, the exciter adds on top), and oscBuffer is Q31 full scale. Shared by the Q31 renderers below and by
/// the unit tests that check they match the float render sample-for-sample.
inline int32_t q31FromFloat(float x) {
	// Scale first, then clamp the scaled value: two compares instead of three. A x just under 1 can round up to
	// 2^31 in float, and x = -1 lands exactly on -2^31 (INT_MIN): both ends are guarded
	float scaled = x * 2147483648.0f;
	if (scaled >= 2147483648.0f) {
		return 0x7FFFFFFF;
	}
	if (scaled <= -2147483648.0f) {
		return (int32_t)0x80000000;
	}
	return (int32_t)scaled;
}

/// Q31 direct renders: the same DSP as render() / renderMono(), but each sample is converted to Q31 and written
/// straight into the Deluge's int32 oscBuffer, skipping the float scratch buffer and the separate convert loop.
/// renderQ31's @p out is interleaved L,R (2 * numSamples int32); renderMonoQ31's is a single channel (numSamples).
/// @p overwrite true stores (=), false accumulates (+=) over the Deluge's noise already in the buffer. The output is
/// bit-identical to q31FromFloat() of the matching float render.
void renderQ31(KeosVoice* v, const KeosParams& p, int numSamples, int32_t* out, bool overwrite);
void renderMonoQ31(KeosVoice* v, const KeosParams& p, int numSamples, int32_t* out, bool overwrite);

} // namespace keos