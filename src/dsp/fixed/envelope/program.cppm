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
/// @brief A fixed-point envelope as a program of segments, and the stepper that runs one a block: the sibling of
/// `deluge.dsp.fp.envelope`'s model, in its words.
/// @details Q formats: a segment's position is UQ0.23 of a stage in a `uint32_t` (2^23, kEnvelopeStageEnd, is the
/// end); a rate is UQ9.23 stages a sample; levels are Q31, 0 to full scale. fp's model has the same parts by other
/// means: Timed is fp's finite `length`, Hold its `kForever`, Follow its `follow`; `kOff`, `next`, `target`, `curve`,
/// `fall` and `resume` keep fp's names. Fixed alone has the kind itself, Pass (fp's nearest is a one-sample segment),
/// `floor`, the smoothed target (fp follows a changed setting by its own line), the fade as a shape (fp's is an event),
/// the hold that rests once at 0, and no gate-off in the program (a family's gate rules are its own events). A resume
/// at or past its segment's target stays in the segment here, short of its end; in fp it is over at once.
export module deluge.dsp.fixed.envelope:program;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.osc;
import :curve;
import :stage;

export namespace deluge::dsp::fixed {

/// @brief The most segments a program has (as fp's).
inline constexpr std::size_t kMaxSegments = 8;
/// @brief A segment index that is none: the envelope rests (fp's name).
inline constexpr uint8_t kOff = 0xFF;

/// @brief How a segment runs.
enum class SegmentKind : uint8_t {
	Pass,   ///< Hands on to `next` at the block's start, the block whole; one reached by a carry inside a block waits
	        ///< for the next block's start.
	Timed,  ///< Runs from the level it is entered at to its target along its curve, in 1 / `rate` samples.
	Hold,   ///< Stays at its target until an event; with a live level of 0 it ends once its level is 0.
	Follow, ///< Slews to its target once a block: `rate` rising, `fall` falling.
};

/// @brief What a Timed segment's level follows: its curve, or the raised half-cosine.
enum class SegmentShape : uint8_t { Curve, Fade };

/// @brief Where a segment's target comes from.
enum class SegmentTarget : uint8_t {
	Fixed,    ///< The segment's own `target`.
	Smoothed, ///< The state's smoothed level, stepped toward the program's live level (1/512 of the gap a sample, a
	          ///< bit at least) in a block that ends in this segment.
};

/// @brief Whether a call entered a segment other than the one it was in.
enum class StageChange : bool { No, Yes };

/// @return Yes when either is.
[[nodiscard]] constexpr StageChange operator|(StageChange a, StageChange b) {
	return static_cast<StageChange>(a == StageChange::Yes || b == StageChange::Yes);
}
constexpr StageChange& operator|=(StageChange& a, StageChange b) {
	a = a | b;
	return a;
}

/// @brief What a resume does besides taking the level.
enum class OnResume : uint8_t {
	Level, ///< Nothing more.
	Curve, ///< Places the position where the rising curve reaches the level.
};

/// @brief One segment of a program.
struct Segment {
	SegmentKind kind = SegmentKind::Pass;
	UQ<23> rate{}; ///< Timed: stages a sample (1 or more ends within a sample). Follow: stage-times a sample rising.
	UQ<23> fall{}; ///< Follow: falling.
	EnvelopeCurve curve{}; ///< Timed: the falling curve. Follow: a positive curve slews exponentially, else in a line.
	SegmentShape shape = SegmentShape::Curve;
	SegmentTarget target_kind = SegmentTarget::Fixed;
	OnResume resume = OnResume::Level;
	Q<31> target{};      ///< A Fixed segment's level to reach.
	Q<31> floor{};       ///< The least level the segment gives.
	uint8_t next = kOff; ///< The segment after it.
};

/// @brief A program the stepper reads a segment at a time, so a builder need not build what is not read.
template <class P>
concept segment_source = requires(const P& p, uint8_t i) {
	{ p.segment(i) } -> std::convertible_to<Segment>;
	{ p.live() } -> std::same_as<Q<31>>;
};

/// @brief A program as data (fp's Program's sibling).
struct Program {
	std::array<Segment, kMaxSegments> segments{};
	Q<31> live_level{}; ///< The level smoothed segments approach.

	[[nodiscard]] constexpr const Segment& segment(uint8_t i) const { return segments[i]; }
	[[nodiscard]] constexpr Q<31> live() const { return live_level; }
};

/// @brief One block's end: the level and whether a segment was entered.
struct ProgramStep {
	Q<31> level; ///< Uncentred.
	StageChange change;
};

/// @brief Where a program has got to: plain and copyable; ProgramState{} rests at 0.
struct ProgramState {
	EnvelopeStage position{}; ///< In the running segment.
	Q<31> level{};            ///< Where the last block ended.
	Q<31> from{};             ///< The level the running segment was entered at.
	Q<31> smoothed{};         ///< The live level smoothed.
	int32_t rest = 0;         ///< A Follow's level below `level`'s last bit, in 2^-62: a slow slew moves less a block.
	uint8_t index = kOff;     ///< The running segment, or kOff.

	/// @brief One block: the segments hand on where they end (the time past an end carried on), then the level where
	/// the block ends.
	/// @param samples At most 128.
	template <segment_source P>
	[[gnu::always_inline]] constexpr ProgramStep advance(const P& p, uint32_t samples) {
		if (index == kOff) [[unlikely]] {
			level = Q<31>{};
			return {.level = level, .change = StageChange::No};
		}
		const Segment segment = p.segment(index);
		switch (segment.kind) {
		case SegmentKind::Timed:
			// Raw: the stage position counts in the rate's integer steps
			if (const std::optional<uint64_t> over = position.advance(segment.rate.raw(), samples)) [[unlikely]] {
				return hand_on(p, segment, *over, samples, StageChange::No);
			}
			level = timed_level(p, segment, samples);
			return {.level = level, .change = StageChange::No};
		case SegmentKind::Hold: {
			const StageChange change = hold(p, segment, samples);
			return {.level = level, .change = change};
		}
		case SegmentKind::Follow:
			level = follow_level(segment, samples);
			return {.level = level, .change = StageChange::No};
		case SegmentKind::Pass:
			break;
		}
		return pass_on(p, samples);
	}

	/// @brief A gate-on: @p segment from @p start_level, the smoothed level at @p smoothed_level.
	constexpr StageChange start(uint8_t segment, Q<31> start_level, Q<31> smoothed_level) {
		const StageChange change = enter_at(segment, start_level);
		level = start_level;
		smoothed = smoothed_level;
		rest = 0;
		return change;
	}

	/// @brief Enters @p segment from the level there is, unless in it already (then nothing).
	constexpr StageChange enter(uint8_t segment) {
		return index == segment ? StageChange::No : enter_at(segment, level);
	}

	/// @brief Rests at once; the level is kept until the next block.
	constexpr StageChange stop() {
		const auto change = static_cast<StageChange>(index != kOff);
		index = kOff;
		return change;
	}

	/// @brief In segment 0 only: the level becomes @p resume_level and `from` is kept (0 after a start, so the next
	/// block stays on the exact unit rise); an OnResume::Curve segment's position goes where its rising curve reaches
	/// the level, short of the end, so the segment itself resumes.
	template <segment_source P>
	constexpr void resume(const P& p, Q<31> resume_level) {
		if (index != 0) {
			return;
		}
		level = resume_level;
		const Segment segment = p.segment(0);
		if (segment.resume == OnResume::Curve) {
			position.position = std::min(segment.curve.position_of(resume_level), kEnvelopeStageEnd - 1);
		}
	}

private:
	/// Enters @p segment from @p start_level, at its start.
	constexpr StageChange enter_at(uint8_t segment, Q<31> start_level) {
		const auto change = static_cast<StageChange>(index != segment);
		index = segment;
		position.position = 0;
		from = start_level;
		return change;
	}

	/// Steps the smoothed level toward @p live for @p samples: 1/512 of the gap a sample, rounded, a bit at least.
	/// Raw: the gap times the samples, in 2^-9 of a bit, rounded; both levels are 0 to full scale, so no word wraps
	constexpr void smooth(Q<31> live, uint32_t samples) {
		const int32_t gap = live.raw() - smoothed.raw();
		auto step = static_cast<int32_t>(((int64_t{gap} * std::min<uint32_t>(samples, 512)) + 256) >> 9);
		if (step == 0) {
			step = static_cast<int32_t>(gap > 0) - static_cast<int32_t>(gap < 0);
		}
		smoothed = Q<31>::from_raw(smoothed.raw() + step);
	}

	/// The product of two levels, rounded half up: one is never negative, so it never wraps.
	[[nodiscard]] static constexpr Q<31> product(Q<31> a, Q<31> b) { return narrow_round_wrap<Q<31>>(mul_wide(a, b)); }

	/// The raised half-cosine falling from full scale to 0 over a stage, at @p at.
	/// Raw: the sine table reads the position half a stage on as a UQ1.24 phase
	[[nodiscard]] static constexpr Q<31> fade(uint32_t at) {
		const Q<31> sine = Q<31>::from_raw(SineTable::value(at + (kEnvelopeStageEnd >> 1), 24));
		return add_wrap(halve_floor(sine), q<31>(0.5));
	}

	/// A Timed segment's level at the position.
	template <segment_source P>
	[[gnu::always_inline]] constexpr Q<31> timed_level(const P& p, const Segment& segment, uint32_t samples) {
		Q<31> target = segment.target;
		if (segment.target_kind == SegmentTarget::Smoothed) {
			smooth(p.live(), samples);
			target = smoothed;
		}
		const Q<31> falling =
		    segment.shape == SegmentShape::Fade ? fade(position.position) : segment.curve.falling(position.position);
		// A rise over the whole scale is the rising curve itself: the product by full scale is not the identity
		const Q<31> at = (from == Q<31>{} && target == Q<31>::max())
		                     ? sub_wrap(Q<31>::max(), falling)
		                     : add_wrap(target, product(falling, sub_wrap(from, target)));
		return std::max(at, segment.floor);
	}

	/// A Hold's block: its target; with a live level of 0 it rests once its level is 0.
	template <segment_source P>
	[[gnu::always_inline]] constexpr StageChange hold(const P& p, const Segment& segment, uint32_t samples) {
		if (segment.target_kind == SegmentTarget::Smoothed) {
			smooth(p.live(), samples);
			level = smoothed;
		}
		else {
			level = segment.target;
		}
		if (p.live() == Q<31>{} && level == Q<31>{}) {
			return enter_at(kOff, level);
		}
		return StageChange::No;
	}

	/// A Follow's level: the exponential slew `gap·(1 − 2^-(rate·samples·eighths/8))` with its rest below a bit, or for
	/// a curve of 0 or less a line of `rate·samples·2^8` a block (at most full scale); then the floor.
	/// Raw: the gap and its Q62 share are integer words of the level; the share is split into its high and low 31 bits
	/// so the product stays in 64 bits, the low part's remainder kept in `rest`
	[[gnu::noinline]] constexpr Q<31> follow_level(const Segment& segment, uint32_t samples) {
		const int32_t gap = segment.target.raw() - level.raw();
		const uint64_t moved = uint64_t{gap > 0 ? segment.rate.raw() : segment.fall.raw()} * samples;
		Q<31> next = level;
		if (segment.curve.eighths > 0) {
			const uint64_t octaves =
			    std::min<uint64_t>(moved * static_cast<uint32_t>(segment.curve.eighths), 31ULL << 26);
			const int64_t loss = exp2_loss_q62(static_cast<uint32_t>(octaves));
			constexpr int64_t kLow = 0x7FFF'FFFF;
			const int64_t step = (int64_t{gap} * (loss >> 31)) + ((int64_t{gap} * (loss & kLow)) >> 31);
			const int64_t at = (int64_t{level.raw()} << 31) + rest + step;
			next = Q<31>::from_raw(static_cast<int32_t>(at >> 31));
			rest = static_cast<int32_t>(at & kLow);
		}
		else {
			const auto step = static_cast<int32_t>(std::min<uint64_t>(moved << 8, uint64_t{0x7FFF'FFFF}));
			next = Q<31>::from_raw(level.raw() + std::clamp(gap, -step, step));
			rest = 0;
		}
		return std::max(next, segment.floor);
	}

	/// The block of a Pass: hands on at the block's start, then runs the block from where it lands.
	template <segment_source P>
	[[gnu::noinline]] constexpr ProgramStep pass_on(const P& p, uint32_t samples) {
		StageChange change = StageChange::No;
		while (index != kOff && p.segment(index).kind == SegmentKind::Pass) {
			change |= enter_at(p.segment(index).next, level);
		}
		const ProgramStep step = advance(p, samples);
		return {.level = step.level, .change = change | step.change};
	}

	/// A Timed segment ended @p over steps into the block: hands on through the segments that end too, the time past
	/// each end carried, then the level where the block ends.
	/// Raw: positions and the carry are the stage's integer words
	template <segment_source P>
	[[gnu::noinline]] constexpr ProgramStep hand_on(const P& p, Segment segment, uint64_t over, uint32_t samples,
	                                                StageChange change) {
		uint32_t rate = segment.rate.raw();
		for (;;) {
			const Q<31> end = segment.target_kind == SegmentTarget::Smoothed ? smoothed : segment.target;
			change |= enter_at(segment.next, end);
			if (index == kOff) {
				level = Q<31>{};
				return {.level = level, .change = change};
			}
			segment = p.segment(index);
			if (segment.kind != SegmentKind::Timed) {
				break;
			}
			const uint32_t next_rate = std::min(segment.rate.raw(), kEnvelopeStageEnd);
			const uint64_t at = carried(over, rate, next_rate);
			if (at < kEnvelopeStageEnd) {
				position.position = static_cast<uint32_t>(at);
				break;
			}
			over = at - kEnvelopeStageEnd;
			rate = next_rate;
		}
		switch (segment.kind) {
		case SegmentKind::Timed:
			level = timed_level(p, segment, samples);
			break;
		case SegmentKind::Hold:
			change |= hold(p, segment, samples);
			break;
		case SegmentKind::Follow:
			level = follow_level(segment, samples);
			break;
		case SegmentKind::Pass:
			break; // a Pass reached inside a block waits for the next block's start
		}
		return {.level = level, .change = change};
	}
};

} // namespace deluge::dsp::fixed
