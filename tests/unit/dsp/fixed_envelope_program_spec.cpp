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

// The fixed program stepper, rule by rule: each expected word is worked out here from the rule, not by the stepper's
// own helpers.

#include <cstdint>

#include "support/spec_main.h"
#include <cppspec.hpp>

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.envelope;
import deluge.dsp.fixed.osc;

namespace {
using deluge::dsp::Q;
using deluge::dsp::UQ;
using deluge::dsp::fixed::EnvelopeCurve;
using deluge::dsp::fixed::kEnvelopeStageEnd;
using deluge::dsp::fixed::kOff;
using deluge::dsp::fixed::OnResume;
using deluge::dsp::fixed::Program;
using deluge::dsp::fixed::ProgramState;
using deluge::dsp::fixed::Segment;
using deluge::dsp::fixed::SegmentKind;
using deluge::dsp::fixed::SegmentShape;
using deluge::dsp::fixed::SegmentTarget;
using deluge::dsp::fixed::StageChange;

constexpr int32_t kFull = 0x7FFF'FFFF;

Q<31> word(int32_t raw) {
	return Q<31>::from_raw(raw);
}
UQ<23> rate(uint32_t raw) {
	return UQ<23>::from_raw(raw);
}
/// Two levels' product rounded half up, as integers.
int32_t times(int32_t a, int32_t b) {
	return static_cast<int32_t>(((int64_t{a} * b) + (int64_t{1} << 30)) >> 31);
}
/// A linear segment's falling curve at @p position, as integers.
int32_t linear(uint32_t position) {
	return static_cast<int32_t>((kEnvelopeStageEnd - position) << 8);
}
Segment timed(uint32_t r, int32_t target, uint8_t next, int8_t eighths = 0) {
	return {.kind = SegmentKind::Timed,
	        .rate = rate(r),
	        .curve = EnvelopeCurve{eighths},
	        .target = word(target),
	        .next = next};
}

/// The same program made a segment at a time.
struct Lazy {
	int32_t sustain;
	[[nodiscard]] Segment segment(uint8_t i) const {
		switch (i) {
		case 0:
			return {.kind = SegmentKind::Timed,
			        .rate = rate(1U << 19),
			        .curve = EnvelopeCurve{32},
			        .resume = OnResume::Curve,
			        .target = Q<31>::max(),
			        .floor = word(1),
			        .next = 1};
		case 1:
			return {.kind = SegmentKind::Timed,
			        .rate = rate(1U << 18),
			        .curve = EnvelopeCurve{64},
			        .target_kind = SegmentTarget::Smoothed,
			        .next = 2};
		default:
			return {.kind = SegmentKind::Hold, .target_kind = SegmentTarget::Smoothed};
		}
	}
	[[nodiscard]] Q<31> live() const { return word(sustain); }
};
} // namespace

// clang-format off
describe fixed_envelope_program_spec_body("the fixed envelope program stepper", ${
	it("ends a timed segment on its exact sample and enters the next from its target", _ {
		Program p;
		p.segments[0] = timed(1U << 16, kFull, 1);
		p.segments[1] = timed(1U << 17, 0, kOff);
		ProgramState s;
		expect(s.start(0, Q<31>{}, Q<31>{})).to_equal(StageChange::Yes);
		const auto step = s.advance(p, 128);
		expect(s.index).to_equal(uint8_t{1});
		expect(step.change).to_equal(StageChange::Yes);
		// From full scale at position 0: full × full rounded, which is not full scale
		expect(step.level.raw()).to_equal(times(kFull, kFull));
	});

	it("carries the time past an end into the next segment at its own rate", _ {
		Program p;
		p.segments[0] = timed(1U << 20, kFull, 1);
		p.segments[1] = timed(1U << 18, 0, kOff);
		ProgramState s;
		(void)s.start(0, Q<31>{}, Q<31>{});
		(void)s.advance(p, 10);
		// Two samples past the end at 2^20 a sample, carried at 2^18: half a sample's worth of 2^20, 2^19
		expect(s.position.position).to_equal(1U << 19);
		expect(s.level.raw()).to_equal(times(linear(1U << 19), kFull));
	});

	it("hands on through two segments that end in one block, to rest", _ {
		Program p;
		p.segments[0] = timed(1U << 21, kFull, 1);
		p.segments[1] = timed(1U << 21, 0, kOff);
		ProgramState s;
		(void)s.start(0, Q<31>{}, Q<31>{});
		const auto step = s.advance(p, 10);
		expect(s.index).to_equal(kOff);
		expect(step.level.raw()).to_equal(0);
		expect(step.change).to_equal(StageChange::Yes);
	});

	it("gives the rest of a block to a hold reached inside it", _ {
		Program p;
		p.segments[0] = timed(1U << 20, kFull, 1);
		p.segments[1] = {.kind = SegmentKind::Hold, .target = word(12345)};
		ProgramState s;
		(void)s.start(0, Q<31>{}, Q<31>{});
		expect(s.advance(p, 10).level.raw()).to_equal(12345);
		expect(s.index).to_equal(uint8_t{1});
	});

	it("never ends a timed segment of rate 0", _ {
		Program p;
		p.segments[0] = timed(0, kFull, kOff);
		ProgramState s;
		(void)s.start(0, word(5), Q<31>{});
		for (int block = 0; block < 1000; ++block) {
			expect(s.advance(p, 128).change).to_equal(StageChange::No);
		}
		expect(s.index).to_equal(uint8_t{0});
	});

	it("hands on through passes at the block's start, the block whole", _ {
		Program p;
		p.segments[0] = {.kind = SegmentKind::Pass, .next = 1};
		p.segments[1] = {.kind = SegmentKind::Pass, .next = 2};
		p.segments[2] = {.kind = SegmentKind::Follow, .rate = rate(1U << 10), .fall = rate(1U << 10),
		                 .target = word(1 << 30)};
		ProgramState s;
		(void)s.start(0, Q<31>{}, Q<31>{});
		const auto step = s.advance(p, 128);
		expect(s.index).to_equal(uint8_t{2});
		expect(step.change).to_equal(StageChange::Yes);
		// A line of rate·samples·2^8 from 0
		expect(step.level.raw()).to_equal((1 << 10) * 128 * 256);
	});

	it("leaves a pass reached by a carry for the next block's start", _ {
		Program p;
		p.segments[0] = timed(1U << 20, kFull, 1);
		p.segments[1] = {.kind = SegmentKind::Pass, .next = 2};
		p.segments[2] = {.kind = SegmentKind::Hold, .target = word(777)};
		ProgramState s;
		(void)s.start(0, word(42), Q<31>{});
		expect(s.advance(p, 10).level.raw()).to_equal(42);
		expect(s.index).to_equal(uint8_t{1});
		expect(s.advance(p, 10).level.raw()).to_equal(777);
		expect(s.index).to_equal(uint8_t{2});
	});

	it("rises over the whole scale on the rising curve itself, where the product form is a bit off", _ {
		const EnvelopeCurve curve{32};
		Program p;
		p.segments[0] = timed(1, kFull, kOff, 32);
		bool product_differs = false;
		for (uint32_t at = 1; at < kEnvelopeStageEnd; at += 4099) {
			ProgramState s;
			(void)s.start(0, Q<31>{}, Q<31>{});
			s.position.position = at - 1;
			const int32_t falling = curve.falling(at).raw();
			expect(s.advance(p, 1).level.raw()).to_equal(kFull - falling);
			product_differs = product_differs || kFull - falling != kFull + times(falling, -kFull);
		}
		expect(product_differs).to_equal(true);
	});

	it("runs any other span as the target plus the falling curve's share of the distance", _ {
		const EnvelopeCurve curve{64};
		for (const auto& [from, target] : {std::pair{kFull, 1 << 29}, std::pair{1 << 20, kFull - 5}, std::pair{1 << 30, 0}}) {
			Program p;
			p.segments[0] = timed(1U << 12, target, kOff, 64);
			ProgramState s;
			(void)s.start(0, word(from), Q<31>{});
			for (uint32_t block = 1; block <= 15; ++block) { // the segment ends in the 16th
				const int32_t level = s.advance(p, 128).level.raw();
				const int32_t falling = curve.falling(block * 128 * (1U << 12)).raw();
				expect(level).to_equal(target + times(falling, from - target));
			}
		}
	});

	it("fades along the raised half-cosine", _ {
		Program p;
		p.segments[0] = {.kind = SegmentKind::Timed, .rate = rate(1U << 14), .shape = SegmentShape::Fade, .next = kOff};
		ProgramState s;
		(void)s.start(0, Q<31>::max(), Q<31>{});
		for (uint32_t block = 1; block < 4; ++block) {
			const uint32_t at = block * 128 * (1U << 14);
			const int32_t sine = deluge::dsp::fixed::kSineTable.value(at + (kEnvelopeStageEnd >> 1), 24);
			const int32_t falling = (sine >> 1) + (1 << 30);
			expect(s.advance(p, 128).level.raw()).to_equal(times(falling, kFull));
		}
	});

	it("gives no level below its floor", _ {
		Program p;
		p.segments[0] = timed(1, 0, kOff);
		p.segments[0].floor = word(1000);
		ProgramState s;
		(void)s.start(0, Q<31>::max(), Q<31>{});
		s.position.position = kEnvelopeStageEnd - 2;
		// A sample from the end: the line's last step, full scale × 2^8 / 2^31, is below the floor
		expect(times(linear(kEnvelopeStageEnd - 1), kFull)).to_be_less_than(1000);
		expect(s.advance(p, 1).level.raw()).to_equal(1000);
	});

	it("steps a smoothed target by 1/512 of the gap a sample, a bit at least, in a block ending on it", _ {
		Program p;
		p.segments[0] = {.kind = SegmentKind::Hold, .target_kind = SegmentTarget::Smoothed};
		p.live_level = word(1 << 30);
		ProgramState s;
		(void)s.start(0, Q<31>{}, word(1001));
		const int32_t gap = (1 << 30) - 1001; // 3 mod 4: the 128-sample step rounds up
		const auto step = static_cast<int32_t>(((int64_t{gap} * 128) + 256) >> 9);
		expect(s.advance(p, 128).level.raw()).to_equal(1001 + step);
		expect(step).to_equal((gap >> 2) + 1);
		ProgramState near;
		(void)near.start(0, Q<31>{}, word((1 << 30) - 1));
		expect(near.advance(p, 1).level.raw()).to_equal(1 << 30); // a gap of a bit still closes
	});

	it("moves a decay's end with its smoothed target", _ {
		Program p;
		p.segments[0] = {.kind = SegmentKind::Timed, .rate = rate(1U << 12), .target_kind = SegmentTarget::Smoothed,
		                 .next = kOff};
		p.live_level = word(1 << 29);
		ProgramState s;
		(void)s.start(0, Q<31>::max(), word(1 << 30));
		const int32_t smoothed = (1 << 30) + static_cast<int32_t>(((int64_t{(1 << 29) - (1 << 30)} * 128) + 256) >> 9);
		expect(s.advance(p, 128).level.raw()).to_equal(smoothed + times(linear(128U << 12), kFull - smoothed));
		expect(s.smoothed.raw()).to_equal(smoothed);
	});

	it("follows its target in a line for a curve of 0, at most the gap", _ {
		Program p;
		p.segments[0] = {.kind = SegmentKind::Follow, .rate = rate(1000), .fall = rate(3000), .target = word(1 << 30)};
		ProgramState s;
		(void)s.start(0, word(1 << 29), Q<31>{});
		expect(s.advance(p, 128).level.raw()).to_equal((1 << 29) + (1000 * 128 * 256));
		p.segments[0].target = word((1 << 29) - 5);
		ProgramState down;
		(void)down.start(0, word(1 << 29), Q<31>{});
		expect(down.advance(p, 128).level.raw()).to_equal((1 << 29) - 5);
	});

	it("slews exponentially with the rest below a bit carried, so a slow slew still arrives", _ {
		Program p;
		p.segments[0] = {.kind = SegmentKind::Follow, .rate = rate(1), .fall = rate(1), .curve = EnvelopeCurve{8},
		                 .target = word(1000)};
		ProgramState s;
		(void)s.start(0, word(0), Q<31>{});
		int32_t last = 0;
		int blocks = 0;
		while (s.level.raw() < 1 && blocks < 100000) {
			(void)s.advance(p, 128);
			expect(s.level.raw()).to_be_greater_than(last - 1);
			last = s.level.raw();
			++blocks;
		}
		expect(blocks).to_be_greater_than(1); // less than a bit a block
		expect(blocks).to_be_less_than(100000);
		expect(s.rest).to_be_greater_than(-1);
	});

	it("rests a hold whose live level is 0 once its level is 0, fading on the smoothing (L5)", _ {
		Program p;
		p.segments[0] = {.kind = SegmentKind::Hold, .target_kind = SegmentTarget::Smoothed};
		ProgramState s;
		(void)s.start(0, Q<31>::max(), Q<31>::max());
		int blocks = 0;
		int32_t last = kFull;
		while (s.index != kOff && blocks < 1000) {
			const auto step = s.advance(p, 128);
			expect(int64_t{step.level.raw()}).to_be_less_than(int64_t{last} + 1);
			last = step.level.raw();
			++blocks;
		}
		expect(blocks).to_be_between(70, 80);
		expect(last).to_equal(0);
	});

	it("rests a fixed hold at 0 with a live level of 0 at once, and holds while the live level is above 0", _ {
		Program p;
		p.segments[0] = {.kind = SegmentKind::Hold};
		ProgramState s;
		(void)s.start(0, word(9), Q<31>{});
		expect(s.advance(p, 128).change).to_equal(StageChange::Yes);
		expect(s.index).to_equal(kOff);
		p.segments[0].target_kind = SegmentTarget::Smoothed;
		p.live_level = word(1);
		ProgramState held;
		(void)held.start(0, Q<31>{}, Q<31>{});
		for (int block = 0; block < 10; ++block) {
			expect(held.advance(p, 128).change).to_equal(StageChange::No);
		}
		expect(held.index).to_equal(uint8_t{0});
	});

	it("starts, enters, stops and resumes as its events say", _ {
		Program p;
		p.segments[0] = {.kind = SegmentKind::Timed, .rate = rate(1U << 16), .curve = EnvelopeCurve{32},
		                 .resume = OnResume::Curve, .target = Q<31>::max(), .next = 1};
		p.segments[1] = {.kind = SegmentKind::Hold, .target = word(100)};
		ProgramState s;
		s.rest = 7;
		expect(s.start(0, word(3), word(4))).to_equal(StageChange::Yes);
		expect(s.index).to_equal(uint8_t{0});
		expect(s.level.raw()).to_equal(3);
		expect(s.from.raw()).to_equal(3);
		expect(s.smoothed.raw()).to_equal(4);
		expect(s.rest).to_equal(0);
		expect(s.enter(0)).to_equal(StageChange::No);
		s.position.position = 5;
		(void)s.enter(0);
		expect(s.position.position).to_equal(5U); // nothing when in it already

		ProgramState r;
		(void)r.start(0, Q<31>{}, Q<31>{});
		r.resume(p, word(1 << 30));
		expect(r.level.raw()).to_equal(1 << 30);
		expect(r.from.raw()).to_equal(0);
		expect(r.position.position).to_equal(EnvelopeCurve{32}.position_of(word(1 << 30)));
		r.resume(p, Q<31>::max());
		expect(r.position.position).to_equal(kEnvelopeStageEnd - 1); // short of the end

		expect(r.enter(1)).to_equal(StageChange::Yes);
		expect(r.from.raw()).to_equal(kFull);
		r.resume(p, word(5));
		expect(r.level.raw()).to_equal(kFull); // segment 0 only

		expect(r.stop()).to_equal(StageChange::Yes);
		expect(r.level.raw()).to_equal(kFull); // kept until the next block
		expect(r.stop()).to_equal(StageChange::No);
		expect(r.advance(p, 128).level.raw()).to_equal(0);
	});

	it("ORs stage changes", _ {
		expect(StageChange::No | StageChange::No).to_equal(StageChange::No);
		expect(StageChange::No | StageChange::Yes).to_equal(StageChange::Yes);
		StageChange c = StageChange::Yes;
		c |= StageChange::No;
		expect(c).to_equal(StageChange::Yes);
	});

	it("steps a lazy program as its data form", _ {
		const Lazy lazy{.sustain = 1 << 29};
		Program data;
		for (uint8_t i = 0; i < 3; ++i) {
			data.segments[i] = lazy.segment(i);
		}
		data.live_level = lazy.live();
		ProgramState a;
		ProgramState b;
		(void)a.start(0, Q<31>{}, word(1 << 30));
		(void)b.start(0, Q<31>{}, word(1 << 30));
		for (uint32_t block = 0; block < 400; ++block) {
			const uint32_t n = 1 + ((block * 37) % 128);
			const auto x = a.advance(lazy, n);
			const auto y = b.advance(data, n);
			expect(x.level.raw()).to_equal(y.level.raw());
			expect(x.change).to_equal(y.change);
			expect(a.index).to_equal(b.index);
		}
		expect(a.index).to_equal(uint8_t{2});
	});
});
// clang-format on

DELUGE_SPEC(fixed_envelope_program_spec, fixed_envelope_program_spec_body)
