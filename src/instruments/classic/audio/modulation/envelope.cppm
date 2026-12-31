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

/// @file
/// @brief Classic's envelope: its modes as programs for the fixed stepper, the quirks they keep, and the events a
/// voice calls.
/// @details Rates are UQ9.23 stages a sample (a stage is 2^23 position steps); levels are Q31, 0 to full scale; the
/// output is centred, `2·level − 1`, so a silent envelope gives Q31's least value.
export module deluge.instruments.classic.audio.modulation:envelope;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.envelope;
import deluge.instruments.classic.state;

namespace deluge::instruments::classic::audio::modulation::detail {

/// A level centred about 0, as a patch source reads it: less a half, doubled.
[[gnu::always_inline, nodiscard]] constexpr dsp::Q<31> centred(dsp::Q<31> level) {
	return scale_shl_wrap<1>(sub_wrap(level, dsp::q<31>(0.5)));
}

} // namespace deluge::instruments::classic::audio::modulation::detail

export namespace deluge::instruments::classic::audio::modulation {

/// @brief An envelope's stage: the index of the classic programs' segment it runs, or Off.
/// @details The order is an interface: a voice packs the stage into 3 bits for its priority (later stages lower), and
/// callers compare stages with < and >=.
enum class EnvelopeStage : uint8_t { Attack, Hold, Decay, Sustain, Release, FastRelease, Off };
/// @brief The number of stages, Off included.
inline constexpr std::size_t kEnvelopeStageCount = std::to_underlying(EnvelopeStage::Off) + 1;
/// @brief A soft cull's fast release: a stage in 128 samples.
/// Raw: the rate is the stage position's integer steps a sample, 2^23 / 128
inline constexpr dsp::UQ<23> kSoftCullRate = dsp::UQ<23>::from_raw(65536);

/// @brief One block of a synth envelope, as a voice patches it.
struct EnvelopeParams {
	dsp::UQ<23> attack{};
	dsp::UQ<23> decay{};
	dsp::UQ<23> release{};
	dsp::Q<31> sustain{};         ///< 0 to full scale.
	state::EnvelopeState shape{}; ///< The sound's mode, follow kind and curve now: a held note follows them.
	dsp::Q<31> follow_input{};    ///< What MPE mode follows: 0 to 1 for pressure and the mod wheel, −1 to 1 for MPE Y.
};

/// @brief One block of an audio clip's envelope.
struct ClipEnvelopeParams {
	dsp::UQ<23> attack{};
	dsp::UQ<23> decay{};
	dsp::UQ<23> release{};
	dsp::Q<31> sustain{};
};

/// @brief Whether a note-on attacks, or skips a (near-)instant attack straight to its decay.
enum class AttackStart : uint8_t { Attack, SkipToDecay };

/// @brief A note-on.
struct EnvelopeStart {
	AttackStart attack = AttackStart::Attack;
	dsp::Q<31> sustain{};         ///< Where the smoothed sustain starts.
	state::EnvelopeState shape{}; ///< The sound's mode and curve.
};

/// @brief Whether the envelope has a sustain stage for a key-up to release from (an ADSR's sustain above 0).
enum class HasSustain : bool { No, Yes };

/// @brief Where a release starts.
enum class ReleaseFrom : uint8_t {
	Level,           ///< The level there is.
	FullIfUnstarted, ///< Full scale when the attack has not moved yet, else the level there is.
};

/// @brief A block's or an event's result: the centred level and whether a stage was entered.
struct EnvelopeOutput {
	dsp::Q<31> level; ///< Centred: −1 at rest, +1 at full scale.
	dsp::fixed::StageChange change;
};

/// @brief A classic program, made a segment at a time as the stepper asks for one (a segment_source).
/// @details The segment index is the EnvelopeStage. ADSR: attack → decay → sustain, the hold (full scale at a stage a
/// sample) reached only by a mode change. AHD: attack → hold → decay to 0, its live level 0. AR and MPE: the stages
/// before Sustain pass to it, and Sustain follows a target. Release and the fast release (a fade) end the note.
struct ClassicProgram {
	dsp::UQ<23> attack{};
	dsp::UQ<23> hold{};
	dsp::UQ<23> decay{};
	dsp::UQ<23> release{};
	dsp::UQ<23> fast{};
	dsp::Q<31> live_level{};    ///< The level the smoothed segments approach.
	dsp::Q<31> follow_target{}; ///< AR and MPE: what Sustain follows.
	state::EnvelopeEighths eighths{};
	state::EnvelopeMode mode = state::EnvelopeMode::Adsr;

	[[gnu::always_inline, nodiscard]] constexpr dsp::fixed::Segment segment(uint8_t i) const {
		using dsp::fixed::OnResume;
		using dsp::fixed::Segment;
		using dsp::fixed::SegmentKind;
		using dsp::fixed::SegmentShape;
		using dsp::fixed::SegmentTarget;
		const bool follows = mode == state::EnvelopeMode::Ar || mode == state::EnvelopeMode::Mpe;
		const bool ahd = mode == state::EnvelopeMode::Ahd;
		switch (static_cast<EnvelopeStage>(i)) {
		case EnvelopeStage::Attack:
			if (follows) {
				return pass();
			}
			return {.kind = SegmentKind::Timed,
			        .rate = attack,
			        .curve = dsp::fixed::EnvelopeCurve{eighths.attack},
			        .resume = OnResume::Curve,
			        .target = dsp::Q<31>::max(),
			        .floor = kFloor,
			        .next = stage(ahd ? EnvelopeStage::Hold : EnvelopeStage::Decay)};
		case EnvelopeStage::Hold:
			if (follows) {
				return pass();
			}
			return {.kind = SegmentKind::Timed,
			        .rate = hold,
			        .target = dsp::Q<31>::max(),
			        .next = stage(EnvelopeStage::Decay)};
		case EnvelopeStage::Decay:
			if (follows) {
				return pass();
			}
			return {.kind = SegmentKind::Timed,
			        .rate = ahd ? release : decay,
			        .curve = dsp::fixed::EnvelopeCurve{eighths.decay},
			        .target_kind = SegmentTarget::Smoothed,
			        .next = ahd ? dsp::fixed::kOff : stage(EnvelopeStage::Sustain)};
		case EnvelopeStage::Sustain:
			if (follows) {
				return {.kind = SegmentKind::Follow,
				        .rate = attack,
				        .fall = release,
				        .curve = dsp::fixed::EnvelopeCurve{eighths.decay},
				        .target = follow_target,
				        .floor = kFloor};
			}
			return {.kind = SegmentKind::Hold, .target_kind = SegmentTarget::Smoothed};
		case EnvelopeStage::Release:
			return {.kind = SegmentKind::Timed,
			        .rate = release,
			        .curve = dsp::fixed::EnvelopeCurve{eighths.release},
			        .next = dsp::fixed::kOff};
		default:
			return {.kind = SegmentKind::Timed, .rate = fast, .shape = SegmentShape::Fade, .next = dsp::fixed::kOff};
		}
	}
	[[nodiscard]] constexpr dsp::Q<31> live() const { return live_level; }

private:
	/// The least level an attack or a followed level gives: a voice is freed at exactly 0.
	static constexpr dsp::Q<31> kFloor = dsp::Q<31>::from_raw(1); // Raw: the least positive Q31 word
	[[nodiscard]] static constexpr uint8_t stage(EnvelopeStage s) { return std::to_underlying(s); }
	[[nodiscard]] static constexpr dsp::fixed::Segment pass() {
		return {.kind = dsp::fixed::SegmentKind::Pass, .next = stage(EnvelopeStage::Sustain)};
	}
};

/// @brief ADSR's program for one block.
[[gnu::always_inline, nodiscard]] constexpr ClassicProgram classic_adsr(const EnvelopeParams& p,
                                                                        dsp::UQ<23> fast_rate) {
	return {.attack = p.attack,
	        .hold = dsp::UQ<23>::from_raw(dsp::fixed::kEnvelopeStageEnd), // Raw: a stage a sample
	        .decay = p.decay,
	        .release = p.release,
	        .fast = fast_rate,
	        .live_level = p.sustain,
	        .eighths = state::eighths_of(p.shape.curve),
	        .mode = state::EnvelopeMode::Adsr};
}
/// @brief AHD's program: ADSR's params at other jobs (the hold from the decay param, sped up; the decay from the
/// release param) and no sustain.
[[nodiscard]] ClassicProgram classic_ahd(const EnvelopeParams& p, dsp::UQ<23> fast_rate);
/// @brief AR's program: Sustain follows the sustain level.
[[nodiscard]] ClassicProgram classic_ar(const EnvelopeParams& p, dsp::UQ<23> fast_rate);
/// @brief MPE's program: Sustain follows the sustain level raised by the follow input's share of the headroom.
[[nodiscard]] ClassicProgram classic_mpe(const EnvelopeParams& p, dsp::UQ<23> fast_rate);
/// @brief An audio clip's program: ADSR with a shallower release and a hold that never ends (it is never reached).
[[nodiscard]] ClassicProgram classic_clip(const ClipEnvelopeParams& p, dsp::UQ<23> fast_rate);
/// @brief A classic program as data, for specs and comparisons.
[[nodiscard]] dsp::fixed::Program to_program(const ClassicProgram& p);

/// @brief Twice @p rate, or the greatest.
[[nodiscard]] constexpr dsp::UQ<23> doubled(dsp::UQ<23> rate) {
	// Raw: the rate's word doubled, saturating
	constexpr uint32_t kMost = std::numeric_limits<uint32_t>::max();
	return dsp::UQ<23>::from_raw(rate.raw() > kMost / 2 ? kMost : 2 * rate.raw());
}

/// @brief A classic envelope: plain, open and copyable; Envelope{} is at rest.
struct Envelope {
	dsp::fixed::ProgramState run{};
	state::EnvelopeMode mode = state::EnvelopeMode::Adsr; ///< The last start's or render's: a key-up follows it.
	int8_t curve =
	    static_cast<int8_t>(state::kClassicCurve); ///< The note's curve control (set by start), for a resume.
	/// The fast release's rate, kept across notes. Raw: its resting value is a stage in 8192 samples
	dsp::UQ<23> fast_rate = dsp::UQ<23>::from_raw(1024);
	bool key_up_waiting = false; ///< A key-up with no stage to release from yet, released when one is reached.

	/// @brief A note-on under @p s's mode. AR and MPE always attack.
	[[nodiscard]] EnvelopeOutput start(const EnvelopeStart& s);

	/// @brief One block. The sound's mode now runs it (a held note follows a mode change).
	[[gnu::always_inline]] constexpr EnvelopeOutput render(uint32_t samples, const EnvelopeParams& p) {
		mode = p.shape.mode;
		if (mode != state::EnvelopeMode::Adsr) [[unlikely]] {
			return render_mode(samples, p);
		}
		if (stage() == EnvelopeStage::FastRelease) [[unlikely]] {
			fast_rate = std::max(fast_rate, doubled(p.release)); // never slower than twice the release
		}
		return finish(run.advance(classic_adsr(p, fast_rate), samples));
	}

	/// @brief One block of an audio clip's envelope (the mode is not the clip's to change).
	EnvelopeOutput render_clip(uint32_t samples, const ClipEnvelopeParams& p);

	/// @brief The key goes up. AHD waits (a one-shot); AR and MPE release; ADSR releases with a sustain, else waits for
	/// a stage to release from.
	[[nodiscard]] dsp::fixed::StageChange key_up(HasSustain has_sustain);
	/// @brief Releases from @p from, unless releasing already; resets the fast rate.
	[[nodiscard]] dsp::fixed::StageChange release(ReleaseFrom from = ReleaseFrom::Level);
	/// @brief Fades out at @p rate; in the fast release already, only the rate changes.
	[[nodiscard]] dsp::fixed::StageChange fast_release(dsp::UQ<23> rate = kSoftCullRate);
	/// @brief Stops at once.
	[[nodiscard]] constexpr dsp::fixed::StageChange stop() { return run.stop(); }
	/// @brief A retrigger in the attack carries on from @p level (uncentred): ADSR and AHD from where the attack's
	/// curve reaches it, AR and MPE from it.
	void resume_attack(dsp::Q<31> level);

	/// @brief The stage.
	[[nodiscard]] constexpr EnvelopeStage stage() const {
		return run.index == dsp::fixed::kOff ? EnvelopeStage::Off : static_cast<EnvelopeStage>(run.index);
	}

private:
	/// A block under AHD, AR or MPE.
	[[gnu::noinline]] EnvelopeOutput render_mode(uint32_t samples, const EnvelopeParams& p);
	/// A block's end: a waiting key-up releases from a sustain reached; the level centred.
	[[gnu::always_inline]] constexpr EnvelopeOutput finish(dsp::fixed::ProgramStep step) {
		if (key_up_waiting && stage() == EnvelopeStage::Sustain) [[unlikely]] {
			step.change |= release();
		}
		return {.level = detail::centred(step.level), .change = step.change};
	}
};

} // namespace deluge::instruments::classic::audio::modulation
