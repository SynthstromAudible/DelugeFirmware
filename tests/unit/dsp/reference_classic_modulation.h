// Test-local reference: classic's envelope, LFO and synced-LFO arithmetic as the legacy code had them at next
// 4cc3ee43b6, copied line for line by .superpowers' make_reference.py (functions made inline, the .cpp files' unnamed
// namespaces named). The module deluge.instruments.classic.audio.modulation is held to it bit for bit, except the
// fixes its specs name: L1 (a block landing on a period's end draws once), L2 (a re-synced walk keeps its place), L4
// (a resync share past a period wraps), L5 (a hold with nothing to hold fades, then ends) and L6 (a note-on draws
// once). The legacy arithmetic keeps its signed overflows unsanitized, as the device wraps them.
#pragma once

#include "plugin/types/sync.h"

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.envelope;
import deluge.dsp.fixed.noise;
import deluge.dsp.fixed.bandlimited;
import deluge.dsp.fixed.osc;
import deluge.instruments.classic.types;
import deluge.instruments.classic.state;

// NOLINTBEGIN
namespace deluge::dsp::test::ref_modulation {
/// @brief The fast release a soft cull runs at, in position steps a sample.
constexpr uint32_t kSoftCullIncrement = 65536;

/// @brief A classic synth voice's envelope: main's curve and modes, in integers.
///
/// Freestanding: the caller gives the params each block, drives the note with plain values and reads the stage back.
/// The params are main's: attack, decay and release are position steps a sample of a stage 2^23 long, and sustain is a
/// level.
///
/// A stage is a position (dsp::fixed::EnvelopeStage) whose curve (dsp::fixed::EnvelopeCurve) gives the level. It ends
/// at its exact sample within the block, and the next runs on for the rest. The decay is a unit curve scaled onto the
/// smoothed sustain. AR and MPE, while held, slew by main's rule once a block.
///
/// The classic instrument's alone: its place is `instruments/classic`, once the voice that holds it is templated over
/// its backend.
class Envelope {
public:
	/// The stage. Values are deliberate and ordered: @ref deluge::synth::Voice::priority_rating packs the stage into 3
	/// bits (later stages = lower voice priority), so the numbering must not change.
	enum class Stage : uint8_t {
		Attack,
		Hold, ///< AHD's hold
		Decay,
		Sustain, ///< ADSR's sustain; AR and MPE while held
		Release,
		FastRelease,
		Off,
	};
	static constexpr int32_t kNumStages = static_cast<int32_t>(Stage::Off) + 1;

	/// A stage's length in position steps.
	static constexpr uint32_t kStageEnd = deluge::dsp::fixed::kEnvelopeStageEnd;
	/// AHD's hold runs this much faster than a decay at the same param (main's kAhdHoldSpeedup).
	static constexpr uint32_t kAhdHoldSpeedup = 8;

	/// @brief Advances @p num_samples and returns the centred level.
	/// @param state The sound's, now: a note goes on under a mode that changes, from the stage and level it is at.
	/// @param follow_input What MPE mode follows, as its patch source word; other modes ignore it.
	deluge::dsp::Q<31> render(uint32_t num_samples, uint32_t attack_rate, uint32_t decay_rate,
	                          deluge::dsp::Q<31> sustain_level, uint32_t release_rate,
	                          const deluge::instruments::classic::state::EnvelopeState& state,
	                          deluge::dsp::Q<31> follow_input);
	/// @brief An audio clip's envelope: classic ADSR with its shallower release (kAudioClipEighths).
	deluge::dsp::Q<31> render_audio_clip(uint32_t num_samples, uint32_t attack_rate, uint32_t decay_rate,
	                                     deluge::dsp::Q<31> sustain_level, uint32_t release_rate);

	/// @brief Starts a classic ADSR note. @p directly_to_decay skips the attack.
	deluge::dsp::Q<31> note_on(bool directly_to_decay);
	/// @brief As above, the smoothed sustain starting at @p initial_sustain.
	deluge::dsp::Q<31> note_on(bool directly_to_decay, deluge::dsp::Q<31> initial_sustain);
	/// @brief Starts a note under @p state's mode. AR and MPE always attack.
	deluge::dsp::Q<31> note_on(bool directly_to_decay, deluge::dsp::Q<31> initial_sustain,
	                           const deluge::instruments::classic::state::EnvelopeState& state);
	/// @brief Releases the note. AHD ignores it (a one-shot); AR and MPE always release; ADSR releases when
	/// @p has_sustain, and otherwise lets the sustain stage resolve it. The mode is the last render's.
	void note_off(bool has_sustain);
	/// @brief Enters @p release_stage from the current level; a fast release runs at @p fast_release_rate or twice
	/// the release rate, whichever is faster.
	void unconditional_release(Stage release_stage = Stage::Release, uint32_t fast_release_rate = kSoftCullIncrement);
	/// @brief Stops at once.
	void unconditional_off();
	/// @brief On a note-on, carries on from @p resume_level: the attack from where its curve reaches it, AR and MPE
	/// from it.
	void resume_attack(deluge::dsp::Q<31> resume_level);

	/// @brief The stage.
	[[nodiscard]] Stage stage() const { return stage_; }
	/// @brief The uncentred level, 0 to full scale.
	[[nodiscard]] deluge::dsp::Q<31> output_level() const { return level_; }
	/// @brief The fast release's per-sample step.
	[[nodiscard]] uint32_t fast_release_rate() const { return fast_release_rate_; }
	/// @brief Whether the note has just started its attack and not yet moved.
	[[nodiscard]] bool is_at_attack_start() const { return stage_ == Stage::Attack && position_.position == 0; }
	/// @brief True once per stage change; returns and clears.
	bool take_stage_changed() {
		const bool changed = stage_changed_;
		stage_changed_ = false;
		return changed;
	}
	/// @brief Seeds the level directly. **Transitional seam:** the voice gives the envelope a value before its own
	/// params are patched, and snaps it to full when releasing a not-yet-started attack.
	void set_output_level(deluge::dsp::Q<31> level) { level_ = level; }

private:
	/// Each stage's position steps a sample, as this block's params give them.
	struct Rates {
		uint32_t attack;
		uint32_t hold;
		uint32_t decay;
		uint32_t release;
	};

	/// One block of the stages, whatever the mode: inline where ADSR renders.
	deluge::dsp::Q<31> run(uint32_t num_samples, const Rates& rates, deluge::dsp::Q<31> sustain_level,
	                       deluge::instruments::classic::state::EnvelopeEighths eighths);
	/// @ref run for the modes, and for an audio clip.
	deluge::dsp::Q<31> run_out_of_line(uint32_t num_samples, const Rates& rates, deluge::dsp::Q<31> sustain_level,
	                                   deluge::instruments::classic::state::EnvelopeEighths eighths);
	/// A block in which the running stage ends, or of a fast release.
	deluge::dsp::Q<31> run_through(uint32_t num_samples, const Rates& rates, deluge::dsp::Q<31> sustain_level,
	                               deluge::instruments::classic::state::EnvelopeEighths eighths);
	deluge::dsp::Q<31> run_mode(uint32_t num_samples, Rates rates, deluge::dsp::Q<31> sustain_level,
	                            deluge::instruments::classic::state::EnvelopeEighths eighths,
	                            deluge::dsp::Q<31> follow_input);
	deluge::dsp::Q<31> follow(uint32_t num_samples, const Rates& rates, deluge::dsp::Q<31> sustain_level,
	                          int8_t eighths, deluge::dsp::Q<31> follow_input);
	/// The running stage moved on by the block; false, and left, where it ends in it.
	bool moves(uint32_t rate, uint32_t num_samples) { return !position_.advance(rate, num_samples).has_value(); }
	// Each stage's level where the block ends
	deluge::dsp::Q<31> attack_level(int8_t eighths);
	deluge::dsp::Q<31> decay_level(uint32_t num_samples, deluge::dsp::Q<31> sustain_level, int8_t eighths);
	deluge::dsp::Q<31> sustain(uint32_t num_samples, deluge::dsp::Q<31> sustain_level);
	deluge::dsp::Q<31> release_level(int8_t eighths);
	/// The rate of @p stage; a stage with none is 0.
	[[nodiscard]] uint32_t rate_of(Stage stage, const Rates& rates) const;
	/// The running stage, at @p rate, ran @p over steps past its end: goes on to the stage the block ends in.
	void go_on(uint64_t over, uint32_t rate, const Rates& rates);
	void smooth_sustain(uint32_t num_samples, deluge::dsp::Q<31> sustain_level);
	void set_state(Stage new_stage);

	deluge::dsp::fixed::EnvelopeStage position_; ///< in the running stage
	deluge::dsp::Q<31> level_{};                 ///< 0 to full scale
	deluge::dsp::Q<31> from_{};                  ///< the level a release started at
	deluge::dsp::Q<31> smoothed_sustain_{};
	int32_t level_rest_{
	    0}; ///< a slew's level below `level_`'s last bit, in 2^-62: a slow one moves less than a bit a block
	uint32_t fast_release_rate_{1024};
	Stage stage_{Stage::Off};
	deluge::instruments::classic::state::EnvelopeMode mode_{deluge::instruments::classic::state::EnvelopeMode::Adsr};
	int8_t curve_{static_cast<int8_t>(
	    deluge::instruments::classic::state::kClassicCurve)}; ///< the note's curve control, for a resume
	bool ignored_note_off_{false};
	bool stage_changed_{false};
};

using deluge::dsp::Q;
using deluge::dsp::fixed::carried;
using deluge::dsp::fixed::EnvelopeCurve;
using deluge::instruments::classic::state::EnvelopeEighths;
using deluge::instruments::classic::state::EnvelopeMode;

namespace cpp_detail_envelope {

constexpr Q<31> kFullScale = Q<31>::max();
constexpr Q<31> kHalfScale = deluge::dsp::q<31>(0.5); ///< The output's zero-centre, and the sine's mean.
constexpr Q<31> kSilent = Q<31>::min();               ///< The centred output of a silent envelope.
/// The least level an attack or a held AR or MPE note gives: a voice is freed at exactly 0.
constexpr Q<31> kFloor = deluge::dsp::q<31>(0x1p-31);

/// A level centred about 0, as the patch source reads it: less a half, doubled.
[[nodiscard]] inline Q<31> centred(Q<31> level) {
	return scale_shl_wrap<1>(sub_wrap(level, kHalfScale));
}
/// Twice @p rate, or the greatest.
[[nodiscard]] constexpr uint32_t doubled(uint32_t rate) {
	return rate > std::numeric_limits<uint32_t>::max() / 2 ? std::numeric_limits<uint32_t>::max() : 2 * rate;
}
/// The product of two levels, rounded: at least one is not negative, so it cannot saturate.
[[gnu::always_inline, nodiscard]] inline Q<31> product(Q<31> a, Q<31> b) {
	return Q<31>::from_raw(static_cast<int32_t>(((int64_t{a.raw()} * b.raw()) + (1 << 30)) >> 31)); // Raw: Q62 to Q31
}

} // namespace cpp_detail_envelope
using namespace cpp_detail_envelope;

[[gnu::always_inline]] inline void Envelope::smooth_sustain(uint32_t num_samples, Q<31> sustain_level) {
	// Smoothed toward its target: modulating sustain would otherwise jump downstream, since params don't smooth the
	// envelope and envelopes render before the other params, their own sustain included
	// Raw: 1/512 of the gap a sample, rounded, and a word at least so it arrives
	const int32_t gap = sustain_level.raw() - smoothed_sustain_.raw();
	auto step = static_cast<int32_t>(((int64_t{gap} * std::min<uint32_t>(num_samples, 512)) + 256) >> 9);
	if (step == 0) [[unlikely]] {
		step = static_cast<int32_t>(gap > 0) - static_cast<int32_t>(gap < 0);
	}
	smoothed_sustain_ = Q<31>::from_raw(smoothed_sustain_.raw() + step);
}

[[gnu::always_inline]] inline Q<31> Envelope::attack_level(int8_t eighths) {
	level_ = std::max(sub_wrap(kFullScale, EnvelopeCurve{eighths}.falling(position_.position)), kFloor);
	return centred(level_);
}

[[gnu::always_inline]] inline Q<31> Envelope::decay_level(uint32_t num_samples, Q<31> sustain_level, int8_t eighths) {
	smooth_sustain(num_samples, sustain_level);
	level_ = add_wrap(smoothed_sustain_, product(EnvelopeCurve{eighths}.falling(position_.position),
	                                             sub_wrap(kFullScale, smoothed_sustain_)));
	return centred(level_);
}

[[gnu::always_inline]] inline Q<31> Envelope::sustain(uint32_t num_samples, Q<31> sustain_level) {
	smooth_sustain(num_samples, sustain_level);
	level_ = smoothed_sustain_;
	if (sustain_level == Q<31>{}) [[unlikely]] { // nothing to hold: as good as off
		set_state(Stage::Off);
	}
	else if (ignored_note_off_) [[unlikely]] {
		unconditional_release();
	}
	return centred(level_);
}

[[gnu::always_inline]] inline Q<31> Envelope::release_level(int8_t eighths) {
	level_ = product(EnvelopeCurve{eighths}.falling(position_.position), from_);
	return centred(level_);
}

// A voice renders this every block for each envelope it uses. Each stage is one case: its rate, whether it ends in the
// block, its level. What an end takes is out of line.
[[gnu::always_inline]] inline Q<31> Envelope::run(uint32_t num_samples, const Rates& rates, Q<31> sustain_level,
                                                  deluge::instruments::classic::state::EnvelopeEighths eighths) {
	switch (stage_) {
	case Stage::Attack:
		if (moves(rates.attack, num_samples)) [[likely]] {
			return attack_level(eighths.attack);
		}
		break;
	case Stage::Hold:
		if (moves(rates.hold, num_samples)) [[likely]] {
			level_ = kFullScale;
			return centred(level_);
		}
		break;
	case Stage::Decay:
		if (moves(rates.decay, num_samples)) [[likely]] {
			return decay_level(num_samples, sustain_level, eighths.decay);
		}
		break;
	case Stage::Sustain:
		return sustain(num_samples, sustain_level);
	case Stage::Release:
		if (moves(rates.release, num_samples)) [[likely]] {
			return release_level(eighths.release);
		}
		break;
	case Stage::FastRelease:
		break;
	default:
		level_ = Q<31>{};
		return kSilent;
	}
	return run_through(num_samples, rates, sustain_level, eighths);
}

inline Q<31> Envelope::render(uint32_t num_samples, uint32_t attack_rate, uint32_t decay_rate, Q<31> sustain_level,
                              uint32_t release_rate, const deluge::instruments::classic::state::EnvelopeState& state,
                              Q<31> follow_input) {
	// The sound's mode now: its hold and its note-off rules follow it, so a note must too
	mode_ = state.mode;
	const Rates rates{.attack = attack_rate, .hold = kStageEnd, .decay = decay_rate, .release = release_rate};
	const deluge::instruments::classic::state::EnvelopeEighths eighths =
	    deluge::instruments::classic::state::eighths_of(state.curve);
	if (mode_ != deluge::instruments::classic::state::EnvelopeMode::Adsr) [[unlikely]] {
		return run_mode(num_samples, rates, sustain_level, eighths, follow_input);
	}
	return run(num_samples, rates, sustain_level, eighths);
}

inline Q<31> Envelope::render_audio_clip(uint32_t num_samples, uint32_t attack_rate, uint32_t decay_rate,
                                         Q<31> sustain_level, uint32_t release_rate) {
	return run_out_of_line(num_samples,
	                       {.attack = attack_rate, .hold = 0, .decay = decay_rate, .release = release_rate},
	                       sustain_level, deluge::instruments::classic::state::kAudioClipEighths);
}

[[gnu::noinline]] inline Q<31> Envelope::run_mode(uint32_t num_samples, Rates rates, Q<31> sustain_level,
                                                  deluge::instruments::classic::state::EnvelopeEighths eighths,
                                                  Q<31> follow_input) {
	if (mode_ == deluge::instruments::classic::state::EnvelopeMode::Ahd) {
		// The ADSR params at other jobs: the hold from decay, the decay from release, no sustain
		rates.hold = rates.decay >= kStageEnd / kAhdHoldSpeedup ? kStageEnd : rates.decay * kAhdHoldSpeedup;
		rates.decay = rates.release;
		return run_out_of_line(num_samples, rates, Q<31>{}, eighths);
	}
	if (stage_ < Stage::Release && ignored_note_off_) {
		unconditional_release(); // its key went up under a mode that had no release
	}
	if (stage_ < Stage::Release) {
		return follow(num_samples, rates, sustain_level, eighths.decay,
		              mode_ == deluge::instruments::classic::state::EnvelopeMode::Mpe ? follow_input : Q<31>{});
	}
	return run_out_of_line(num_samples, rates, sustain_level, eighths);
}

inline uint32_t Envelope::rate_of(Stage stage, const Rates& rates) const {
	switch (stage) {
	case Stage::Attack:
		return rates.attack;
	case Stage::Hold:
		return rates.hold;
	case Stage::Decay:
		return rates.decay;
	case Stage::Release:
		return rates.release;
	case Stage::FastRelease:
		return fast_release_rate_;
	default:
		return 0;
	}
}

[[gnu::noinline]] inline Q<31> Envelope::run_out_of_line(uint32_t num_samples, const Rates& rates, Q<31> sustain_level,
                                                         deluge::instruments::classic::state::EnvelopeEighths eighths) {
	return run(num_samples, rates, sustain_level, eighths);
}

[[gnu::noinline]] inline Q<31> Envelope::run_through(uint32_t num_samples, const Rates& rates, Q<31> sustain_level,
                                                     deluge::instruments::classic::state::EnvelopeEighths eighths) {
	if (stage_ == Stage::FastRelease) {
		fast_release_rate_ = std::max(fast_release_rate_, doubled(rates.release));
	}
	const uint32_t rate = rate_of(stage_, rates);
	if (const std::optional<uint64_t> over = position_.advance(rate, num_samples)) {
		go_on(*over, rate, rates);
	}
	switch (stage_) {
	case Stage::Attack:
		return attack_level(eighths.attack);
	case Stage::Hold:
		level_ = kFullScale;
		return centred(level_);
	case Stage::Decay:
		return decay_level(num_samples, sustain_level, eighths.decay);
	case Stage::Sustain:
		return sustain(num_samples, sustain_level);
	case Stage::Release:
		return release_level(eighths.release);
	case Stage::FastRelease: {
		// The Q31 sine from its peak, made unipolar: less high-frequency content than a line
		const Q<31> sine = Q<31>::from_raw(
		    deluge::dsp::fixed::kSineTable.value(position_.position + (kStageEnd >> 1), 24)); // Raw: a Q31 word
		level_ = product(add_wrap(halve_floor(sine), kHalfScale), from_);
		return centred(level_);
	}
	default:
		level_ = Q<31>{};
		return kSilent;
	}
}

[[gnu::noinline]] inline void Envelope::go_on(uint64_t over, uint32_t rate, const Rates& rates) {
	for (;;) {
		Stage next = Stage::Off;
		switch (stage_) {
		case Stage::Attack:
			next = mode_ == deluge::instruments::classic::state::EnvelopeMode::Ahd ? Stage::Hold : Stage::Decay;
			break;
		case Stage::Hold:
			next = Stage::Decay;
			break;
		case Stage::Decay:
			next = mode_ == deluge::instruments::classic::state::EnvelopeMode::Ahd ? Stage::Off : Stage::Sustain;
			break;
		default: // a release
			break;
		}
		set_state(next);
		position_.position = 0;
		if (next == Stage::Sustain || next == Stage::Off) {
			return;
		}
		const uint32_t next_rate = std::min(rate_of(next, rates), kStageEnd);
		const uint64_t at = carried(over, rate, next_rate);
		if (at < kStageEnd) {
			position_.position = static_cast<uint32_t>(at);
			return;
		}
		over = at - kStageEnd;
		rate = next_rate;
	}
}

inline Q<31> Envelope::follow(uint32_t num_samples, const Rates& rates, Q<31> sustain_level, int8_t eighths,
                              Q<31> follow_input) {
	// While the note is held it sits in SUSTAIN, whatever the level does, so culling treats it as a held note
	set_state(Stage::Sustain);
	// The input as stored: 0 to 1 for pressure and the mod wheel, -1 to 1 for per-note MPE Y, which below centre pulls
	// the target under the level
	const Q<31> target =
	    std::max(add_sat(sustain_level, product(sub_wrap(kFullScale, sustain_level), follow_input)), Q<31>{});
	// Raw: the gap and the steps, whose products are 64 bits
	const int32_t gap = target.raw() - level_.raw();
	const uint64_t moved = uint64_t{gap > 0 ? rates.attack : rates.release} * num_samples;
	if (eighths > 0) {
		// Each stage-time leaves 2^-k of the gap: so many Q26 octaves this block, a whole 31 leaving none
		const uint64_t octaves = std::min<uint64_t>(moved * static_cast<uint32_t>(eighths), 31ULL << 26);
		const int64_t loss = deluge::dsp::fixed::exp2_loss_q62(static_cast<uint32_t>(octaves));
		// The gap times a Q62 word, as Q62: its high 31 bits' product and its low 31 bits' share
		constexpr int64_t kLow = 0x7FFF'FFFF;
		const int64_t step = (int64_t{gap} * (loss >> 31)) + ((int64_t{gap} * (loss & kLow)) >> 31);
		const int64_t level = (int64_t{level_.raw()} << 31) + level_rest_ + step;
		level_ = Q<31>::from_raw(static_cast<int32_t>(level >> 31));
		level_rest_ = static_cast<int32_t>(level & kLow);
	}
	else { // full scale per stage-time
		const auto step = static_cast<int32_t>(std::min<uint64_t>(moved << 8, kFullScale.raw()));
		level_ = Q<31>::from_raw(level_.raw() + std::clamp(gap, -step, step));
		level_rest_ = 0;
	}
	level_ = std::max(level_, kFloor);
	return centred(level_);
}

inline Q<31> Envelope::note_on(bool directly_to_decay) {
	return note_on(directly_to_decay, Q<31>{}, {});
}

inline Q<31> Envelope::note_on(bool directly_to_decay, Q<31> initial_sustain) {
	return note_on(directly_to_decay, initial_sustain, {});
}

inline Q<31> Envelope::note_on(bool directly_to_decay, Q<31> initial_sustain,
                               const deluge::instruments::classic::state::EnvelopeState& state) {
	mode_ = state.mode;
	curve_ = state.curve;
	const bool ahd = mode_ == deluge::instruments::classic::state::EnvelopeMode::Ahd;
	smoothed_sustain_ = ahd ? Q<31>{} : initial_sustain;
	ignored_note_off_ = false;
	position_.position = 0;
	level_rest_ = 0;
	// The followers reach their target on the first render even without an attack, whose rate is then huge
	if (!directly_to_decay || mode_ == deluge::instruments::classic::state::EnvelopeMode::Ar
	    || mode_ == deluge::instruments::classic::state::EnvelopeMode::Mpe) {
		level_ = Q<31>{};
		set_state(Stage::Attack);
	}
	else {
		level_ = kFullScale;
		set_state(ahd ? Stage::Hold : Stage::Decay);
	}
	return centred(level_);
}

inline void Envelope::note_off(bool has_sustain) {
	if (mode_ == deluge::instruments::classic::state::EnvelopeMode::Ahd) {
		has_sustain = false; // a one-shot
	}
	else if (mode_ != deluge::instruments::classic::state::EnvelopeMode::Adsr) {
		has_sustain = true; // held while the note is
	}
	if (!has_sustain) {
		ignored_note_off_ = true;
	}
	else if (stage_ < Stage::Release) {
		unconditional_release();
	}
}

inline void Envelope::set_state(Stage new_stage) {
	if (stage_ != new_stage) {
		stage_ = new_stage;
		stage_changed_ = true;
	}
}

inline void Envelope::unconditional_off() {
	set_state(Stage::Off);
}

inline void Envelope::unconditional_release(Stage release_stage, uint32_t fast_release_rate) {
	fast_release_rate_ = fast_release_rate;
	if (stage_ != release_stage) {
		set_state(release_stage);
		position_.position = 0;
		from_ = level_;
	}
}

inline void Envelope::resume_attack(Q<31> resume_level) {
	if (stage_ != Stage::Attack) {
		return;
	}
	level_ = resume_level; // the followers carry on from it
	if (mode_ == deluge::instruments::classic::state::EnvelopeMode::Adsr
	    || mode_ == deluge::instruments::classic::state::EnvelopeMode::Ahd) {
		// Short of the end, so that the attack is what resumes
		position_.position = std::min(
		    EnvelopeCurve{deluge::instruments::classic::state::eighths_of(curve_).attack}.position_of(resume_level),
		    kStageEnd - 1);
	}
}

/// The individual LFO waveform generators.
///
/// Each generator's @ref render reads the *pre-advance* phase, produces its q31 value, then advances the
/// phase itself — so per-waveform quirks (notably the warbler's double-rate sweep) stay self-contained. The
/// deterministic waves are stateless; the random ones own exactly the accumulator state they carry between
/// periods. The owning @ref LFO holds one of these in a `std::variant` and dispatches with `std::visit`.
///
/// Phase is unsigned UQ0.32: one full waveform period spans the whole `uint32_t` range, and a period boundary
/// is the wrap from near-max back past zero.
namespace lfo_wave {

/// Advance the shared phase accumulator.
/// @param phase_increment per-sample phase step (freq·2^32/sampleRate).
/// @param num_samples     samples in this render block.
[[gnu::always_inline]] inline void advance(deluge::dsp::UQ<32>& phase, deluge::dsp::UQ<32> phase_increment,
                                           int32_t num_samples) {
	phase = deluge::dsp::advanced(phase, phase_increment, static_cast<uint32_t>(num_samples));
}

/// @brief Whether a block of @p num_samples from @p phase crosses a period boundary: the phase wraps past 2^32.
[[gnu::always_inline]] inline bool wraps(deluge::dsp::UQ<32> phase, deluge::dsp::UQ<32> phase_increment,
                                         int32_t num_samples) {
	return deluge::dsp::advanced(phase, phase_increment, static_cast<uint32_t>(num_samples)) < phase;
}

/// @brief A random word from @p noise as a full-scale value.
[[gnu::always_inline]] inline deluge::dsp::Q<31> random_value(deluge::dsp::fixed::Cong& noise) {
	return deluge::dsp::Q<31>::from_raw(static_cast<int32_t>(noise.next()));
}

/// Rising ramp: the phase itself, reinterpreted as a signed sweep from −1 to +1.
struct Saw {
	[[gnu::always_inline]] static deluge::dsp::Q<31> render(deluge::dsp::UQ<32>& phase,
	                                                        deluge::dsp::UQ<32> phase_increment, int32_t num_samples,
	                                                        [[maybe_unused]] deluge::dsp::fixed::Cong& noise) {
		const auto value = deluge::dsp::reinterpret_bits<deluge::dsp::Q<31>>(phase); // the phase read as signed
		advance(phase, phase_increment, num_samples);
		return value;
	}
};

struct Square {
	[[gnu::always_inline]] static deluge::dsp::Q<31> render(deluge::dsp::UQ<32>& phase,
	                                                        deluge::dsp::UQ<32> phase_increment, int32_t num_samples,
	                                                        [[maybe_unused]] deluge::dsp::fixed::Cong& noise) {
		// The square's table steps the phase's word
		const auto value = deluge::dsp::Q<31>::from_raw(deluge::dsp::fixed::square(phase.raw(), 2147483648u));
		advance(phase, phase_increment, num_samples);
		return value;
	}
};

struct Sine {
	[[gnu::always_inline]] static deluge::dsp::Q<31> render(deluge::dsp::UQ<32>& phase,
	                                                        deluge::dsp::UQ<32> phase_increment, int32_t num_samples,
	                                                        [[maybe_unused]] deluge::dsp::fixed::Cong& noise) {
		// The sine table reads the phase's word
		const auto value = deluge::dsp::Q<31>::from_raw(deluge::dsp::fixed::kSineTable.value(phase.raw()));
		advance(phase, phase_increment, num_samples);
		return value;
	}
};

struct Triangle {
	[[gnu::always_inline]] static deluge::dsp::Q<31> render(deluge::dsp::UQ<32>& phase,
	                                                        deluge::dsp::UQ<32> phase_increment, int32_t num_samples,
	                                                        [[maybe_unused]] deluge::dsp::fixed::Cong& noise) {
		// The triangle folds the phase's word
		const auto value = deluge::dsp::Q<31>::from_raw(deluge::dsp::fixed::triangle(phase.raw()));
		advance(phase, phase_increment, num_samples);
		return value;
	}
};

/// Sample-and-hold: latch a fresh random value at each period boundary, then hold it steady until the next.
struct SampleHold {
	deluge::dsp::Q<31> held_value{};
	[[gnu::always_inline]] deluge::dsp::Q<31> render(deluge::dsp::UQ<32>& phase, deluge::dsp::UQ<32> phase_increment,
	                                                 int32_t num_samples,
	                                                 [[maybe_unused]] deluge::dsp::fixed::Cong& noise) {
		bool new_period = (phase == deluge::dsp::UQ<32>{}) || wraps(phase, phase_increment, num_samples);
		const deluge::dsp::Q<31> value = new_period ? (held_value = random_value(noise)) : held_value;
		advance(phase, phase_increment, num_samples);
		return value;
	}
};

/// Random walk: at each period boundary, step the held value by a random amount that is biased back towards
/// zero modulation — the further it has wandered from zero, the stronger the pull home — then hold.
struct RandomWalk {
	deluge::dsp::Q<31> held_value{};
	[[gnu::always_inline]] deluge::dsp::Q<31> render(deluge::dsp::UQ<32>& phase, deluge::dsp::UQ<32> phase_increment,
	                                                 int32_t num_samples,
	                                                 [[maybe_unused]] deluge::dsp::fixed::Cong& noise) {
		// The walk spans ±(range/2) per step; full modulation depth is reached after several steps.
		uint32_t range = 4294967295u / 20;
		if (phase == deluge::dsp::UQ<32>{}) {
			// First period: a plain centred random value, no previous value to bias against. Raw: an integer draw
			held_value = deluge::dsp::Q<31>::from_raw(static_cast<int32_t>((range / 2) - noise.next() % range));
		}
		else if (wraps(phase, phase_increment, num_samples)) {
			// (held_value / -16) is the homing bias. Its effect at the extremes:
			//   held_value ==  8*range => bias + range/2 == 0       => next value <= current (forced down)
			//   held_value ==  0       => bias + range/2 == range/2 => equal chance up or down
			//   held_value == -8*range => bias + range/2 == range   => next value >= current (forced up)
			// Raw: the step is an integer draw in the held value's units; the sum saturates.
			const auto step = static_cast<int32_t>((held_value.raw() / -16) + (range / 2) - noise.next() % range);
			held_value = add_sat(deluge::dsp::Q<31>::from_raw(step), held_value);
		}
		advance(phase, phase_increment, num_samples);
		return held_value;
	}
};

/// Warbler: a smooth random curve. It runs at *double* phase rate and, at each (doubled) period boundary,
/// picks a new random target. Rather than filtering the distance to the target, it filters the *rate* of
/// approach (a second-order response), so the curve eases out — zero derivative — at both ends.
struct Warbler {
	deluge::dsp::Q<31> held_value{};
	deluge::dsp::Q<31> target{};
	int32_t speed = 0;
	[[gnu::always_inline]]
	__attribute__((no_sanitize("signed-integer-overflow", "float-cast-overflow"))) deluge::dsp::Q<31>
	render(deluge::dsp::UQ<32>& phase, deluge::dsp::UQ<32> phase_increment, int32_t num_samples,
	       [[maybe_unused]] deluge::dsp::fixed::Cong& noise) {
		phase_increment = scale_shl_wrap<1>(phase_increment); // the warbler sweeps at twice the configured rate
		if (wraps(phase, phase_increment, num_samples)) {
			target = random_value(noise);
			speed = 0;
		}
		// Saturating: a target more than full scale away is still the way to go
		const deluge::dsp::Q<31> distance_to_target = sub_sat(target, held_value);
		// The distance scaled by the increment's top 24 bits, read as a UQ<32> fraction: the speed's change per
		// sample, in the held value's units
		const int32_t pull = mul(scale_shr_floor<8>(phase_increment), distance_to_target).raw();
		// Raw: the speed is an integer product of the block's length and the pull, wrapping
		speed = speed + (num_samples * pull);
		held_value = add_sat(held_value, deluge::dsp::Q<31>::from_raw(speed));
		advance(phase, phase_increment, num_samples);
		return held_value;
	}
};

} // namespace lfo_wave

/// A low-frequency oscillator: a free-running phase accumulator driving one of the @ref lfo_wave generators,
/// producing a q31 modulation value per render block.
///
/// Decoupled by design — render() takes the phase increment as a plain value, so the LFO knows nothing of
/// Sound/Voice/ParamManager/tempo. The caller derives the increment (from a rate parameter, or from the
/// transport for a synced LFO). The oscillator owns only its UQ0.32 @ref phase_; each random waveform owns
/// its own inter-period state inside the variant.
class LFO {
public:
	LFO() = default;

	/// Re-seat the waveform and set the phase for a fresh note (local LFOs always start at the negative
	/// extreme), resetting the waveform's accumulators.
	void set_local_initial_phase(const deluge::instruments::classic::state::LfoState& config);
	/// Set the phase for a transport re-sync (global LFOs). The waveform's accumulators are kept, so a
	/// sample-and-hold keeps holding across re-syncs, unless @p reset_state (playback start / song swap).
	void set_global_initial_phase(const deluge::instruments::classic::state::LfoState& config,
	                              bool reset_state = false);

	/// Render one block of @p config's wave (see the LFOType overload).
	[[gnu::always_inline]] deluge::dsp::Q<31> render(int32_t num_samples,
	                                                 const deluge::instruments::classic::state::LfoState& config,
	                                                 deluge::dsp::UQ<32> phase_increment,
	                                                 deluge::dsp::fixed::Cong& noise) {
		return render(num_samples, config.shape, phase_increment, noise);
	}

	/// Render one block, returning the LFO's value for it.
	/// @param phase_increment per-sample phase step (freq·2^32/sampleRate). The phase accumulates
	///        `phase_increment * num_samples` across the block.
	/// @param noise The noise stream the random waves (sample-and-hold, random walk, warbler) draw from.
	[[gnu::always_inline]] deluge::dsp::Q<31> render(int32_t num_samples,
	                                                 deluge::instruments::classic::types::LFOType wave_type,
	                                                 deluge::dsp::UQ<32> phase_increment,
	                                                 deluge::dsp::fixed::Cong& noise) {
		select_wave(wave_type);
		return std::visit([&](auto& wave) { return wave.render(phase_, phase_increment, num_samples, noise); }, wave_);
	}

	/// Advance the phase without producing output (used while rendering is skipped). Waveform-agnostic.
	void tick(int32_t num_samples, deluge::dsp::UQ<32> phase_increment) {
		// Note: if this overflows and we're using SampleAndHold or RandomWalk, the next render() won't know
		// it has overflown. Probably not an issue.
		lfo_wave::advance(phase_, phase_increment, num_samples);
	}

	[[nodiscard]] deluge::dsp::UQ<32> phase() const { return phase_; }
	void set_phase(deluge::dsp::UQ<32> phase) { phase_ = phase; }
	/// Nudge the phase forward (e.g. to align a synced global LFO to the transport position).
	void advance_phase(deluge::dsp::UQ<32> delta) { phase_ = add_wrap(phase_, delta); }

private:
	// Force a fresh waveform of `type`, resetting its accumulators (note-on / re-sync).
	void emplace_wave(deluge::instruments::classic::types::LFOType type);
	// Reseat the waveform only on an actual type change, so SampleAndHold / RandomWalk / Warbler state
	// persists across same-type render blocks.
	void select_wave(deluge::instruments::classic::types::LFOType type) {
		if (wave_.index() != static_cast<std::size_t>(type)) {
			emplace_wave(type);
		}
	}

	deluge::dsp::UQ<32> phase_{};
	// Alternatives are ordered to match the LFOType enum, so wave_.index() == static_cast<size_t>(LFOType).
	std::variant<lfo_wave::Sine, lfo_wave::Triangle, lfo_wave::Square, lfo_wave::Saw, lfo_wave::SampleHold,
	             lfo_wave::RandomWalk, lfo_wave::Warbler>
	    wave_{};
};

namespace cpp_detail_lfo {
using deluge::dsp::UQ;

inline UQ<32> get_lfo_initial_phase_for_negative_extreme(deluge::instruments::classic::types::LFOType wave_type) {
	switch (wave_type) {
	case deluge::instruments::classic::types::LFOType::Saw:
		return deluge::dsp::uq<32>(0.5); // half a cycle

	case deluge::instruments::classic::types::LFOType::Sine:
		return deluge::dsp::uq<32>(0.75); // three quarters of a cycle

	default:
		// This is actually positive extreme for square wave.
		// It is not entirely clear if that should be changed.
		return UQ<32>{};
	}
}

inline UQ<32> get_lfo_initial_phase_for_zero(deluge::instruments::classic::types::LFOType wave_type) {
	switch (wave_type) {
	case deluge::instruments::classic::types::LFOType::Triangle:
		return deluge::dsp::uq<32>(0.25); // a quarter of a cycle

	default:
		return UQ<32>{};
	}
}
} // namespace cpp_detail_lfo
using namespace cpp_detail_lfo;

inline void LFO::emplace_wave(deluge::instruments::classic::types::LFOType type) {
	// Force a fresh wave of the requested type — its accumulators (hold/target/speed) start zeroed.
	// Order mirrors the LFOType enum so wave_.index() == static_cast<size_t>(type).
	switch (type) {
	case deluge::instruments::classic::types::LFOType::Sine:
		wave_.emplace<lfo_wave::Sine>();
		break;
	case deluge::instruments::classic::types::LFOType::Triangle:
		wave_.emplace<lfo_wave::Triangle>();
		break;
	case deluge::instruments::classic::types::LFOType::Square:
		wave_.emplace<lfo_wave::Square>();
		break;
	case deluge::instruments::classic::types::LFOType::Saw:
		wave_.emplace<lfo_wave::Saw>();
		break;
	case deluge::instruments::classic::types::LFOType::SampleAndHold:
		wave_.emplace<lfo_wave::SampleHold>();
		break;
	case deluge::instruments::classic::types::LFOType::RandomWalk:
		wave_.emplace<lfo_wave::RandomWalk>();
		break;
	case deluge::instruments::classic::types::LFOType::Warbler:
		wave_.emplace<lfo_wave::Warbler>();
		break;
	}
}

// LFO2 always starts from the negative extreme (it triggers per note-on), but LFO1
// has historically waveform-specific behaviour when synced.

inline void LFO::set_local_initial_phase(const deluge::instruments::classic::state::LfoState& config) {
	emplace_wave(config.shape); // fresh wave → accumulators zeroed (matches a per-note-on reset)
	phase_ = get_lfo_initial_phase_for_negative_extreme(config.shape);
}

inline void LFO::set_global_initial_phase(const deluge::instruments::classic::state::LfoState& config,
                                          bool reset_state) {
	// Clock re-syncs call this repeatedly during playback, so they only realign the phase: the random waveforms
	// keep their held value and filter state. Playback start resets that state too.
	if (reset_state) {
		emplace_wave(config.shape);
	}
	else {
		select_wave(config.shape);
	}
	if (config.shape == deluge::instruments::classic::types::LFOType::Sine
	    || config.shape == deluge::instruments::classic::types::LFOType::Triangle) {
		phase_ = get_lfo_initial_phase_for_zero(config.shape);
	}
	else {
		phase_ = get_lfo_initial_phase_for_negative_extreme(config.shape);
	}
}

/// @file
/// @brief A synced LFO's arithmetic: its phase increment, its period in ticks, and the phase a resync moves it to.

/// @return The phase a synced LFO moves each frame: the transport's tick inverse shifted down by the level, a
/// triplet's ×3/2 and a dotted's ×2/3 (integer, as the transport's tick maths is).
/// @param tick_inverse The transport's internal tick inverse.
/// @param level The note length the LFO is synced to (not None).
/// @param type Even, triplet or dotted.
[[nodiscard]] constexpr uint32_t synced_phase_increment(uint32_t tick_inverse, deluge::plugin::SyncLevel level,
                                                        deluge::plugin::SyncType type) {
	uint32_t increment = tick_inverse >> (deluge::plugin::kMaxSyncLevel - deluge::plugin::index_of(level));
	switch (type) {
	case deluge::plugin::SyncType::Even:
		break;
	case deluge::plugin::SyncType::Triplet:
		increment = increment * 3 / 2;
		break;
	case deluge::plugin::SyncType::Dotted:
		increment = increment * 2 / 3;
		break;
	}
	return increment;
}

/// @return How many internal ticks one period of a synced LFO lasts: three 256th-note ticks per 256th, a triplet's
/// ×2/3 and a dotted's ×3/2.
/// @param level The note length the LFO is synced to (not None).
/// @param type Even, triplet or dotted.
[[nodiscard]] constexpr uint32_t synced_period_ticks(deluge::plugin::SyncLevel level, deluge::plugin::SyncType type) {
	uint32_t ticks = 3U << (deluge::plugin::kMaxSyncLevel - deluge::plugin::index_of(level));
	switch (type) {
	case deluge::plugin::SyncType::Even:
		break;
	case deluge::plugin::SyncType::Triplet:
		ticks = ticks * 2 / 3;
		break;
	case deluge::plugin::SyncType::Dotted:
		ticks = ticks * 3 / 2;
		break;
	}
	return ticks;
}

/// @return The phase a synced LFO restarted at its period's start moves on by to stand where the transport is: the
/// share of the period the time since the period began makes, as a phase word; none at the first tick or exactly on
/// a period's start.
/// @param level The note length the LFO is synced to (not None).
/// @param type Even, triplet or dotted.
/// @param last_tick_done The transport's last internal tick done.
/// @param time_since_last_tick The frames since that tick.
/// @param time_per_tick The frames per internal tick.
[[nodiscard]]
__attribute__((no_sanitize("signed-integer-overflow", "float-cast-overflow"))) inline std::optional<deluge::dsp::UQ<32>>
resync_phase(deluge::plugin::SyncLevel level, deluge::plugin::SyncType type, int64_t last_tick_done,
             uint32_t time_since_last_tick, uint32_t time_per_tick) {
	if (last_tick_done == 0 && time_since_last_tick == 0) {
		return std::nullopt;
	}
	const uint32_t period_ticks = synced_period_ticks(level, type);
	// The modulus is a 16-bit period, as it always was
	const auto offset_ticks =
	    static_cast<uint32_t>(static_cast<uint64_t>(last_tick_done) % static_cast<uint16_t>(period_ticks));
	if (time_since_last_tick == 0 && offset_ticks == 0) {
		return std::nullopt;
	}
	const uint32_t time_per_period = period_ticks * time_per_tick;
	const uint32_t offset_time = (offset_ticks * time_per_tick) + time_since_last_tick;
	// Raw: the offset's share of the period, in floating point, as a phase word
	return deluge::dsp::UQ<32>::from_raw(
	    static_cast<uint32_t>(static_cast<float>(offset_time) / static_cast<float>(time_per_period) * 4294967296.F));
}

} // namespace deluge::dsp::test::ref_modulation
// NOLINTEND
