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

#include "dsp/fixed/osc/pitched.h"
#include <array>
#include <cstddef>
#include <cstdint>

/// @file
/// @brief What the physical engine keeps between blocks, apart from its kernels so a voice can hold it without them.
/// It takes in only the engine-neutral pitched-exciter core (pitched.h), and with it Argon.
namespace deluge::dsp::fixed::physical {

/// A string's delay line is a kStringLength-sample ring. The taps read up to 3 samples before and 7 after it; the
/// four-sample copies need kStringFront and kStringBack guard samples around the ring (string.h).
inline constexpr size_t kStringFront = 8; ///< Room before the ring, for copies of its end
inline constexpr size_t kStringBack = 12; ///< Room after it, for copies of its start
/// What's asked of the allocator for a line: with its 4-byte header and 4-byte footer, exactly two of its 4096-byte
/// blocks, which padSize() leaves as they are (a whole number of them, nothing over to round up to a power of two)
inline constexpr size_t kStringLineRequest = 8184;
inline constexpr size_t kStringLineAlign = 16; ///< A line's storage starts this aligned within its allocation
/// The allocation starts 4 bytes into a block (its header): up to 12 bytes to bring the storage to kStringLineAlign
inline constexpr size_t kStringLineSlack = 12;
/// The ring: the most samples, a multiple of 8, whose storage fits the request after the slack. 2016, so no longer a
/// power of two: indices wrap by compare (ring_wrap())
inline constexpr size_t kStringLength =
    (((kStringLineRequest - kStringLineSlack) / sizeof(float)) - kStringFront - kStringBack) / 8 * 8;
/// The line's storage, in floats: a string's line pointer is kStringFront into it
inline constexpr size_t kStringStorage = kStringFront + kStringLength + kStringBack;
static_assert(kStringLength % 8 == 0);
static_assert((kStringStorage * sizeof(float)) + kStringLineSlack <= kStringLineRequest);
static_assert(((kStringStorage + 8) * sizeof(float)) + kStringLineSlack > kStringLineRequest); // as long as it fits
static_assert(kStringLineRequest + 8 == 2 * 4096); // padSize(kStringLineRequest) == kStringLineRequest
static_assert(kStringLineSlack + 4 >= kStringLineAlign);

/// @p i, below 2·kStringLength, wrapped onto the ring
[[gnu::always_inline]] inline constexpr uint32_t ring_wrap(uint32_t i) {
	return i >= kStringLength ? i - static_cast<uint32_t>(kStringLength) : i;
}

/// The ring index @p back (at most kStringLength) before @p at (on the ring)
[[gnu::always_inline]] inline constexpr uint32_t ring_back(uint32_t at, uint32_t back) {
	return ring_wrap(at + static_cast<uint32_t>(kStringLength) - back);
}

/// The longest loop a string plays, in samples: kStringLength − 8 = 2008, or 22 Hz.
///
/// Why it stops here: past it, the taps would read samples already written over.
///
/// Why it's safe up to it: the allpass (string.h's stiff_loop()) takes at least 4 of the loop's samples, so the taps'
/// whole period is at most 4 less than this, and lane 0's farthest tap, period + 2 back, at most 2 less. The eight-wide
/// loop runs up to 7 samples past a block's end, so it can have written over the slots down to kStringLength − 7 back,
/// all of them farther than that.
inline constexpr size_t kMaxStringPeriod = kStringLength - 8;
/// The shortest: 8.8 kHz. Four samples are worked out at once, each with its nearest tap period − 1 back. From this
/// period up, even the last of the four reads only samples written before the four began
inline constexpr size_t kMinStringPeriod = 5;
/// From this period up, eight at once (string.h): 3.4 kHz and below, the allpass taking 4 samples more
inline constexpr size_t kMinWideStringPeriod = 9;
/// Where the comb keeps its history in the string's line, and the bounds that keep it apart from the string.
///
/// The comb keeps the samples it needs from earlier blocks kCombOffset ahead of where the string writes
/// (comb_excitation()). These bounds are separate from the string's ring guards.
/// - kCombMaxDelay keeps the comb's history reads and its priming clear at least 8 ahead of where the string writes.
///   That is past the up to 7 samples (write to write + 6) that the string's eight-wide loop wrote beyond its last
///   block's end. A strike position's delay is capped at it too.
/// - kCombMaxPeriod keeps the comb's history away from ring samples the taps read or clear_unwritten() zeroes. The
///   history reaches at most kCombOffset + kMaxBlock − 1 = 767 ahead of where the string writes. While a comb runs,
///   the taps' whole period is at most kCombMaxPeriod, or kCombMaxPeriod + 4 (kMaxGlideWholes) on a glide's runs. The
///   taps reach that period + 2 back, and clear_unwritten() a period + 3. So the sum to keep apart is 767 + 1244 + 3 =
///   kCombOffset + kCombMaxPeriod + 134, which must stay below kStringLength. 1240 is the largest multiple of 8 that
///   allows (35.6 Hz). The 134 is (kMaxBlock − 1) + kMaxGlideWholes + 3, written as a number because neither constant
///   is in sight here. part.cpp asserts the same sum from the constants themselves, beside kMaxGlideWholes.
/// - kCombClearPeriod: after the comb stops, render_string_source() (part.cpp) holds the period to at most
///   kCombClearPeriod − 1 + CombState::since, and plan_glide() takes the same bound. That keeps the comb's
///   old history out of the taps until the string has written past it.
inline constexpr uint32_t kCombOffset = 640;
inline constexpr uint32_t kCombMaxDelay = kCombOffset - 8;
inline constexpr uint32_t kCombMaxPeriod = 1240;
inline constexpr uint32_t kCombClearPeriod = kStringLength - kCombOffset - 4;
static_assert(kCombOffset + kCombMaxPeriod + 134 < kStringLength);
static_assert(kCombOffset + kCombMaxPeriod + 8 + 134 >= kStringLength); // as long as that allows, to 8
static_assert(kCombMaxPeriod < kCombClearPeriod);                       // so the comb's own periods are never held
static_assert(kCombMaxPeriod / 2 <= kCombMaxDelay);                     // a strike in the middle fits, or nearly
static_assert(kCombMaxDelay % 4 == 0);                                  // cleared four at a time

/// Modes in a modal resonator: two vectors of four
inline constexpr size_t kNumModes = 8;

/// The oscillator type pad
enum class Exciter : uint8_t {
	PLUCK,         ///< A burst of noise, a fraction of the note's period to a few periods long
	STRIKE,        ///< One smooth pulse: a mallet
	NOISE,         ///< Noise for as long as it's let through: thinned below timbre 0, held for longer above it
	PITCHED_NOISE, ///< A random waveform repeated at the note's pitch, the same on every play, from buzzy to rich
	PULSED,        ///< A pulse train at the note's pitch, from a plain buzz to velvet noise as its signs turn random
};

/// Whether @p e goes on for as long as the note does (a bow), rather than being over in a moment
constexpr bool sustained(Exciter e) {
	return e == Exciter::NOISE || e == Exciter::PITCHED_NOISE || e == Exciter::PULSED;
}

/// The warper type pad
enum class Resonator : uint8_t {
	OFF,    ///< The exciter heard as it is
	STRING, ///< A delay-line loop (string.h)
	BAR,    ///< Eight modes (modal.h): a free bar's to a marimba's
	BELL,   ///< Eight modes: a minor-third church bell's to a major-third one's
	DRUM,   ///< Eight modes: an ideal membrane's to a timpani's
};

/// An exciter's settings for a block, worked out from its params (exciter_coeffs())
struct ExciterCoeffs {
	Exciter type;
	uint32_t length; ///< A strike's or pluck's length in samples
	float step;      ///< 1 / length: how far through it each sample goes
	/// Noise: a sample is let through when its random number's magnitude, Q31, is this or more. In bursts the test
	/// is made once per hold, on the hold's first sample, and passes the length of the hold. 0 lets all through
	uint32_t threshold;
	float pole;  ///< The colour lowpass's pole (0 lets everything through)
	float level; ///< The type's own level, so they come out about as loud as each other
	/// How many of the note's harmonics it reaches (its colour lowpass's corner, or a strike's main lobe). Two things
	/// read it. A string's comb takes it as how much of the comb's dip near 0 Hz it meets (part.cpp's comb_makeup()).
	/// The modes take it for their input weights, as how much of each mode's power their make-up counts (modal.h's
	/// modal_input_coeffs(), through part.cpp's update_modal_coeffs())
	float bandwidth = 0.f;
	uint32_t increment = 0; ///< A pitched exciter's phase step per sample, UQ32: the note's
	/// How many steps a periodic exciter cuts its period into, crossfaded between two counts (pitched.h's steps_for())
	pitched::Steps steps{};
	float flip = 0.f; ///< The chance a pulse has its sign flipped
	/// Noise: how far its hold clock steps each sample, UQ32. A hold begins each time it wraps: a new value is taken
	/// and kept until the next, or in bursts the hold is let through or not. 0 takes a new value every sample,
	/// holding nothing
	uint32_t hold = 0;
	/// Noise: the most a hold's clock step may differ from hold, either way. Each hold draws its own step, so the
	/// holds vary in length. Under 2^31, under hold, and no more than what's left between hold and 2^32. 0 holds each
	/// for the same time
	uint32_t hold_jitter = 0;
	/// Noise: whether threshold thins it a hold at a time, not a sample at a time. A hold that's let through is a
	/// burst of noise, every sample ±1, and one that isn't is silent
	bool bursts = false;
	/// A periodic exciter: its make-up for the resonator it's rendered for (part.cpp's sustain_makeup())
	float sustain = 1.f;
	/// What it's scaled by - its sustain make-up, and a pulse train's level for its rate
	float after = 1.f;
};

/// The settings of a resonator that an exciter feeding it is made up for (part.cpp's sustain_makeup(), by_area())
struct ExciterTarget {
	uint32_t increment;
	float ratio;
	float damping;
	float shape;
	Resonator resonator;
};

/// A sustained exciter's last settings (part.cpp's exciter_settings()), so they're only worked out again when something
/// they come from moves. Only what its type uses of ExciterCoeffs, and one key in place of everything they come from,
/// as a voice's two sources have to fit in a 1 KB block (physical_memory.cpp)
struct KeptSettings {
	uint32_t key;       ///< What they were worked out from, mixed (part.cpp's mix()), the type with it
	uint32_t cross_key; ///< And what cross was
	float cross;        ///< What its block's scaled by into the other resonator it feeds (part.cpp's cross_scale())
	float pole;
	float level;
	float bandwidth;
	union {
		uint32_t threshold; ///< NOISE
		float blend;        ///< PITCHED_NOISE: its steps'
		float flip;         ///< PULSED
	};
	union {
		uint32_t hold; ///< NOISE
		float sustain; ///< The periodic ones
	};
	union {
		uint32_t hold_jitter; ///< NOISE
		float after;          ///< The periodic ones
	};
	uint8_t coarse; ///< PITCHED_NOISE: its steps'. The fine ones follow from it
	bool bursts;    ///< NOISE
	bool valid;
	bool cross_valid;
};

/// What an exciter keeps between blocks
struct ExciterState {
	static constexpr uint32_t kOver = 0xFFFFFFFFu;

	/// Eight noise generators, one per lane of two vectors (exciter.h's next())
	alignas(16) std::array<uint32_t, 8> noise;
	/// Samples since the strike or pluck began, or kOver once it's over (until it's retriggered)
	uint32_t position;
	/// The colour lowpass's last output
	float lowpass;
	/// Noise's hold clock (exciter.h's held_noise()), UQ32 cycles: a hold begins each time it wraps
	uint32_t hold_phase;
	/// The random number the hold in progress took as it began (exciter.h's held_noise()): its sample, whether it's
	/// let through and its clock's step all come from it
	int32_t held;
	/// A pitched exciter's phase, a pulse's carry and the sign flips' generator
	pitched::PitchedState pitched;
	/// Which of pitched::kWaveforms a periodic exciter repeats
	uint8_t waveform;
	KeptSettings kept;
};

/// What a modal resonator's modes keep between blocks
struct ModalState {
	alignas(16) std::array<float, kNumModes> modes;    ///< Each mode's last output
	alignas(16) std::array<float, kNumModes> previous; ///< And the one before
};

/// What a string's comb (string.h's comb_excitation()) keeps between blocks
struct CombState {
	/// Samples the comb still has to run for after its excitation's over: its copy of the excitation comes in that
	/// long after it
	uint16_t left;
	/// Samples the string's written since the end of the comb's last block, up to kStringLength: its period's held
	/// below kCombClearPeriod + this, off what the comb kept (kCombOffset)
	uint16_t since;
	/// What the comb scales what it lets through by, for its run (part.cpp's comb_makeup())
	float scale;
	/// The comb has kept every sample of its excitation since it last cleared what came before. Unset whenever a block
	/// goes by without the comb, so the next one starts from silence
	bool primed;
	bool crossed; ///< scale is for the other source's exciter, not the string's own
};

/// What a string keeps between blocks, apart from its samples, which are in its delay line
struct StringState {
	uint32_t write; ///< Where the string writes next, below kStringLength
	/// The average of what's gone in lately (string.h's average_step()), a lane each for every fourth sample. It's
	/// taken off what goes in next, or a pluck's or strike's area would stay in the loop as DC
	std::array<float, 4> average;
	/// How far back from write the string's line is known clean, up to kStringLength.
	///
	/// Every sample this near is the string's own or zeroed. Further back, the line can still hold an old note's
	/// samples, because a line is handed on without being cleared.
	/// - clear_unwritten() (string.h) zeroes those samples as the taps come to reach them, and moves this out as far.
	/// - Each block moves this on by its own number of samples.
	/// - Whoever attaches a line sets this to 0, whatever the line holds.
	/// - A note on (retrigger()) leaves it alone, because the line rings on.
	uint32_t clean;
	/// A string's energy, which pulls it tight (part.cpp's string_stretch()): the sum of the squares of the samples in
	/// its line's last window. Kept up to date as blocks come and go while its energy is followed, and now and then
	/// summed afresh (resum). Not kept once the string has settled.
	float window_squares;
	/// How many samples back from write the window runs: the taps' whole period as of the last block. 0 means not
	/// summed, because it's new or its energy wasn't followed last block, so the next block it's followed sums it
	/// afresh.
	uint32_t window;
	/// Blocks left to move the window on before it is summed afresh, so rounding never builds up. Set to
	/// kResumBlocks when summed, so a fresh sum comes at least every kResumBlocks + 1 blocks (part.cpp's
	/// resum_energy()).
	uint16_t resum;
	/// The last four q of its allpass (string.h's render_string_wide()), the oldest first
	std::array<float, 4> allpass;
	/// The string's strike-position comb's state
	CombState comb;
};

/// What's been coming into a resonator, followed by its exciters' level (part.cpp's follow_input()), so what's struck
/// or plucked can be told from what's bowed, whichever exciter it's from
struct InputTrack {
	/// Freshness as a note starts, being over 1 gives a short grace before fading out bend/stiffness
	static constexpr float kFreshest = 1.25f;

	float level; ///< The exciters' level (Excitation::level), smoothed over 25 ms or so
	float most;  ///< The loudest that's been since it last started afresh, fading over a second or so
	/// How fresh what's coming in is, from kFreshest as a note starts or its level leaps, to 0 once it's gone on evenly
	/// for a quarter of a second. Up to 1, it's how much of its stiffness a string has, and of its stretch a resonator
	float fresh;
};

/// What a resonator keeps between blocks: a modal resonator's modes, a string's state, and what both have
struct ResonatorState {
	ModalState modal;   ///< Used only by a modal resonator
	StringState string; ///< Used only by a string
	/// The resonator's recent peak (full scale 1): each block's loudest sample, or the last less (15/16)^(n/32) over
	/// n samples if that's louder. Held across blocks because a block can fall between a bright string's passes, and a
	/// low mode's peaks. A string's is held across its period too: a block takes at most kHoldDropPerPeriod of it per
	/// period's worth of samples (part.cpp's measure())
	float level;
	/// The resonator's loudest level while it was being excited, since it was last struck: it's quiet relative to this
	float struck;
	/// How far sharp a modal resonator's head is stretched (modal.h's kPitchDrop), from its energy as its last block
	/// ended (part.cpp's stretch_at()), or a string pulled tight (string.h's kStringPitchDrop) by how loud it is
	/// (part.cpp's string_stretch()). A string's is 0 once it has settled under kStretchFloor with nothing coming in,
	/// and stays 0 until it's struck again (part.cpp's render_string_source()).
	/// It's 0 too once what comes in is stale (InputTrack::fresh).
	float stretch;
	InputTrack input; ///< What's been coming in
	/// The output level its last block ended at (part.h's SourceSetup::level), which the next block steps on from.
	/// Below 0 before its first block, which starts at its own
	float output_level;
	/// The resonator's level fell far enough below how loud it was struck, with nothing coming in: it's skipped until
	/// it's excited again
	bool quiet;
	/// Samples since its stretch, and a string's stiffness, were last moved on (part.cpp's settle()). kSettleNow moves
	/// them on in the next block
	uint16_t since_settled;
	static constexpr uint16_t kSettleNow = 0x8000;
};

/// A string's settings for a block (string.h's string_coeffs()). Not over-aligned: it's returned by value, and ARM GCC
/// can put a call's result temporary at only the stack's 8-byte alignment (the glide_coeffs() results in part.cpp's
/// plan_glide() were, and the 16-byte-aligned store of the taps into one took a data abort)
struct StringCoeffs {
	std::array<float, 4> taps; ///< The FIR at delays period − 1 .. period + 2, loop gain included
	uint32_t period;           ///< The taps' whole samples
	float period_samples;      ///< The taps' samples, fraction and all
	/// The loop's samples at the fundamental: period_samples, plus the allpass's delay there
	float loop_samples;
	float over_loop; ///< 1 / loop_samples
	/// The allpass's coefficient (string.h's stiff_loop()): 1 for none, the loop the taps alone
	float allpass;
};
static_assert(alignof(StringCoeffs) <= 8);

/// How a resonator's modes are bent from their base ratios, and how fast each decays. power, stiffness, stretch,
/// loading and warp are the amounts modal.h's mode transforms take, bend_power() to bend_warp(). slope, radiation and
/// decay set the modes' decay factors, in modal_decays(). Plain floats, so the voice state stays independent of the DSP
/// vector headers; each default is the amount that changes nothing.
struct ModeBends {
	float power = 1.f;     ///< r^p
	float stiffness = 0.f; ///< r·√((1 + B·r²)/(1 + B))
	float stretch = 1.f;   ///< r ≥ 1: 1 + c·(r − 1); r < 1: r^c
	float loading = 0.f;   ///< r > 1: max(1, r·(1 − k))
	float warp = 0.f;      ///< octave warp, 2^(o + t + a·t·(1 − t))
	float slope = 0.f;     ///< decay slope: a mode decays 1 + slope·(ratio − 1) times as fast as the fundamental at and
	                       ///< above it, ratio^slope times below it
	float radiation = 0.f; ///< extra decay factor added to the modes that radiate (the membrane's m = 0 modes: the thud
	                       ///< and (0,2))
	float decay = 1.f;     ///< how many times as fast every mode decays, so the whole family rings shorter (or longer)
	                       ///< at the same colour
	bool operator==(const ModeBends&) const = default;
};

/// How a string's taps' period moved over its last block (string.h's string_move()). All 0 for a still one
struct StringMove {
	float rate;    ///< Samples a sample, held to a quarter either way
	float owed;    ///< Samples it grew by past that and has still to count
	int32_t leapt; ///< Samples left in which another leap counts in full, after one that passed the quarter
};

/// One source's last resonator coefficients. Plain structs keep the voice state independent of the DSP vector headers.
struct CoefficientCache {
	enum class Kind : uint8_t { NONE, STRING, MODAL };

	/// A string's coefficients and the inputs they were worked out from (part.cpp's update_string_coeffs()). The four
	/// key fields are those inputs: the period after legal_string_period(), the damping held to 1e-12 .. 1, the tone
	/// and the stiffness. coeffs is what string.h's string_coeffs() made of them, worked out again whenever one of them
	/// changes
	struct String {
		float period_input;
		float damping;
		float tone;
		float stiffness;
		StringMove move; ///< Not a key: how its taps' period last moved
		StringCoeffs coeffs;
	};

	struct Modal {
		uint32_t increment;
		float damping;
		float structure; ///< Held to 0 to 1: the key for ratios and factors, and with the rest for the recurrence
		float position;
		float bandwidth;
		uint8_t family;
		bool recurrence_valid;
		bool weights_valid;
		/// The modes' ratios, modal.h's modal_ratios() under family_bends() at structure, kept while family and
		/// structure stay as they are: the pitch, which redoes the rest, moves far more often
		alignas(16) float ratios[kNumModes];
		/// Their decay factors, from modal_decays(), kept with them for the same reason
		alignas(16) float factors[kNumModes];
		alignas(16) float a1[kNumModes];
		alignas(16) float minus_a2[kNumModes];
		alignas(16) float b[kNumModes];
	};

	union Payload {
		String string;
		Modal modal;
		constexpr Payload() : string{} {}
	};

	Kind kind = Kind::NONE;
	Payload payload{};
};

/// A source: an exciter and the resonator it drives
struct SourceState {
	ExciterState exciter;
	ResonatorState resonator;
	CoefficientCache coefficients;

	/// A source about to sound for the first time. @p seed keeps sources' noise and sign flips apart, and @p waveform
	/// is which of pitched::kWaveforms a periodic exciter repeats
	static constexpr SourceState starting(uint32_t seed, uint8_t waveform = 0) {
		SourceState state{};
		for (uint32_t lane = 0; lane < 8; lane++) {
			state.exciter.noise[lane] = ((seed + lane) * 0x9E3779B9u) | 1u; // odd, for the full period
		}
		// Hashed, not stepped by φ as the noise lanes are: parts' seeds run on 16 apart and their two sources 8 apart,
		// so any seed·φ would be another source's noise lane, stepped by the same multiply into the same sequence
		state.exciter.pitched.random = pitched::lowbias32(seed + 0x6A09E667u) | 1u; // offset: lowbias32(0) is 0
		state.exciter.pitched.reset();
		state.exciter.waveform = waveform;
		state.resonator.quiet = true;
		state.resonator.input.fresh = InputTrack::kFreshest;
		state.resonator.output_level = -1.f;               // its first block starts at its own level
		state.resonator.string.comb.since = kStringLength; // a new line's silent: nothing kept to keep off
		state.resonator.string.clean = 0;
		state.resonator.since_settled = ResonatorState::kSettleNow;
		return state;
	}

	/// Strike or pluck again (a note on), and start a periodic exciter's waveform from the top, so every note sounds
	/// the same. A resonator still ringing goes on ringing
	void retrigger() {
		exciter.position = 0;
		exciter.pitched.reset();
		resonator.quiet = false;
		resonator.struck = 0.f;
		resonator.input.fresh = InputTrack::kFreshest;
		resonator.string.comb.primed = false;
		resonator.string.comb.left = 0;
		resonator.since_settled = ResonatorState::kSettleNow;
	}
};

} // namespace deluge::dsp::fixed::physical
