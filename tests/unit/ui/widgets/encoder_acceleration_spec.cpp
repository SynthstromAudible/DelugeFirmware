#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.encoder_acceleration;

using deluge::ui::widgets::core::EncoderAcceleration;
using deluge::ui::widgets::core::kGoldEncoderAcceleration;
using deluge::ui::widgets::core::kHorizontalMenuAcceleration;

namespace {

struct EncoderAccelerationTest {
	EncoderAcceleration acceleration;

	// A movement after idle must remain precise and apply no acceleration.
	void firstMovementUsesUnitMultiplier(auto& self) {
		expect(acceleration.advance(1, 1.0)).to_be_within(0.000001).of(1.0);
	}

	// Rapid equal movements must follow the acceleration curve and stop at the configured cap.
	void repeatedMovementAcceleratesAndClamps(auto& self) {
		expect(acceleration.advance(1, 1.0)).to_be_within(0.000001).of(1.0);
		expect(acceleration.advance(1, 1.01)).to_be_within(0.000001).of(1.5);
		expect(acceleration.advance(1, 1.02)).to_be_within(0.000001).of(2.85);
		expect(acceleration.advance(1, 1.03)).to_be_within(0.000001).of(3.0);
	}

	// Reversing direction must discard momentum from the previous direction.
	void directionChangeResetsAcceleration(auto& self) {
		acceleration.advance(1, 1.0);
		acceleration.advance(1, 1.01);

		expect(acceleration.advance(-1, 1.02)).to_be_within(0.000001).of(1.0);
	}

	// A differently sized input batch must start a new acceleration run rather than inherit momentum.
	void changedTickCountInSameDirectionKeepsAccelerating(auto& self) {
		acceleration.advance(1, 1.0);
		acceleration.advance(1, 1.01);

		expect(acceleration.advance(2, 1.02)).to_be_within(0.000001).of(2.85);
	}

	// A pause at or beyond the reset threshold must return the multiplier to one.
	void inactivityResetsAcceleration(auto& self) {
		acceleration.advance(1, 1.0);
		acceleration.advance(1, 1.01);

		expect(acceleration.advance(1, 1.31)).to_be_within(0.000001).of(1.0);
	}

	// Duplicate or backward timestamps must not divide by zero or produce stale acceleration.
	void nonIncreasingTimeDoesNotProduceInvalidAcceleration(auto& self) {
		acceleration.advance(1, 1.0);
		expect(acceleration.advance(1, 1.0)).to_be_within(0.000001).of(1.0);
		expect(acceleration.advance(1, 0.9)).to_be_within(0.000001).of(1.0);
	}

	// Activity on one physical encoder must not accelerate the other encoder.
	void encodersHaveIndependentAccelerationHistory(auto& self) {
		EncoderAcceleration other;
		acceleration.advance(1, 1.0);
		acceleration.advance(1, 1.01);

		expect(other.advance(1, 1.02)).to_be_within(0.000001).of(1.0);
		expect(acceleration.advance(1, 1.02)).to_be_within(0.000001).of(2.85);
	}

	// Gold encoders cap at 2x, two parameter steps per edge (main #5391), while horizontal-menu editing keeps its 5x.
	void tuningProfilesPreserveDifferentMaximums(auto& self) {
		EncoderAcceleration gold;
		EncoderAcceleration horizontalMenu;
		gold.advance(1, 1.0, kGoldEncoderAcceleration);
		horizontalMenu.advance(1, 1.0, kHorizontalMenuAcceleration);

		expect(gold.advance(1, 1.001, kGoldEncoderAcceleration)).to_be_within(0.000001).of(2.0);
		expect(horizontalMenu.advance(1, 1.001, kHorizontalMenuAcceleration)).to_be_within(0.000001).of(5.0);
	}

	// The horizontal-menu profile must accelerate below 300 ms and reset above that threshold.
	void horizontalMenuProfileUsesItsConfiguredResetThreshold(auto& self) {
		acceleration.advance(1, 1.0, kHorizontalMenuAcceleration);
		acceleration.advance(1, 1.01, kHorizontalMenuAcceleration);

		expect(acceleration.advance(1, 1.309, kHorizontalMenuAcceleration)).to_be_greater_than(1.0);
		expect(acceleration.advance(1, 1.619, kHorizontalMenuAcceleration)).to_be_within(0.000001).of(1.0);
	}

	// Changing the selected horizontal-menu item must clear accumulated acceleration explicitly.
	void explicitResetClearsHorizontalMenuAcceleration(auto& self) {
		acceleration.advance(1, 1.0, kHorizontalMenuAcceleration);
		acceleration.advance(1, 1.01, kHorizontalMenuAcceleration);
		acceleration.reset();

		expect(acceleration.advance(1, 1.02, kHorizontalMenuAcceleration)).to_be_within(0.000001).of(1.0);
	}

	// A deliberate gold turn, an edge every 40 ms, moves one step per edge all the way: the 35 ms reset keeps it at
	// rest.
	void goldKnobStaysPreciseAtFortyMillisecondIntervals(auto& self) {
		for (const int32_t direction : {-1, 1}) {
			EncoderAcceleration gold;
			for (int32_t edge = 0; edge < 80; ++edge) {
				expect(gold.advance(direction, 1.0 + edge * 0.040, kGoldEncoderAcceleration))
				    .to_be_within(0.000001)
				    .of(1.0);
			}
		}
	}

	// A fast gold turn builds to the 2x cap over several edges, and a pause past 35 ms brings it back to 1x.
	void fastGoldTurnBuildsSpeedAndSlowingDownRestoresPrecision(auto& self) {
		for (const int32_t direction : {-1, 1}) {
			EncoderAcceleration gold;
			double time = 1.0;
			double multiplier = 0.0;
			for (int32_t edge = 0; edge < 40; ++edge) {
				time += 0.020;
				multiplier = gold.advance(direction, time, kGoldEncoderAcceleration);
				if (edge < 6) {
					expect(multiplier).to_be_less_than(2.0);
				}
			}
			expect(multiplier).to_be_within(0.000001).of(2.0);
			expect(gold.advance(direction, time + 0.100, kGoldEncoderAcceleration)).to_be_within(0.000001).of(1.0);
		}
	}

	// A cap in hundredths applies to either profile: 1.00x moves one step, 3.00x three.
	void aCapInHundredthsAppliesToEitherProfile(auto& self) {
		for (const auto profile : {kGoldEncoderAcceleration, kHorizontalMenuAcceleration}) {
			for (const int32_t direction : {-1, 1}) {
				EncoderAcceleration encoder;
				(void)encoder.scaled_offset(direction, 1.0, profile, 100);
				expect(encoder.scaled_offset(direction, 1.001, profile, 100)).to_equal(direction);
				expect(encoder.scaled_offset(direction, 1.002, profile, 300)).to_equal(direction * 3);
			}
		}
	}

	// At a cap that is no whole number the hundredths carry across fast edges: a hundred at 1.01x travel 101 steps.
	void aFractionalCapCarriesItsHundredthsAcrossFastEdges(auto& self) {
		for (const int32_t direction : {-1, 1}) {
			EncoderAcceleration encoder;
			(void)encoder.scaled_offset(direction, 1.0, kGoldEncoderAcceleration, 101);
			int32_t travel = 0;
			for (int32_t edge = 1; edge <= 100; ++edge) {
				travel += encoder.scaled_offset(direction, 1.0 + edge * 0.001, kGoldEncoderAcceleration, 101);
			}
			expect(travel).to_equal(direction * 101);
		}
	}

	// The carried hundredths go on a reversal and on a pause, as the speed does.
	void aFractionalCapForgetsItsCarryOnAReversalOrAPause(auto& self) {
		(void)acceleration.scaled_offset(1, 1.0, kGoldEncoderAcceleration, 150);
		expect(acceleration.scaled_offset(1, 1.001, kGoldEncoderAcceleration, 150)).to_equal(1);
		expect(acceleration.scaled_offset(-1, 1.002, kGoldEncoderAcceleration, 150)).to_equal(-1);
		expect(acceleration.scaled_offset(-1, 1.003, kGoldEncoderAcceleration, 150)).to_equal(-1);
		expect(acceleration.scaled_offset(-1, 1.100, kGoldEncoderAcceleration, 150)).to_equal(-1);
		expect(acceleration.scaled_offset(-1, 1.101, kGoldEncoderAcceleration, 150)).to_equal(-1);
		expect(acceleration.scaled_offset(-1, 1.102, kGoldEncoderAcceleration, 150)).to_equal(-2);
	}
};

} // namespace

// clang-format off
describe encoder_acceleration_group("encoder acceleration", ${
	it("first movement uses unit multiplier", _ { EncoderAccelerationTest{}.firstMovementUsesUnitMultiplier(self); });

	it("repeated movement accelerates and clamps", _ { EncoderAccelerationTest{}.repeatedMovementAcceleratesAndClamps(self); });

	it("direction change resets acceleration", _ { EncoderAccelerationTest{}.directionChangeResetsAcceleration(self); });

	it("changed tick count in same direction keeps accelerating", _ { EncoderAccelerationTest{}.changedTickCountInSameDirectionKeepsAccelerating(self); });

	it("inactivity resets acceleration", _ { EncoderAccelerationTest{}.inactivityResetsAcceleration(self); });

	it("non-increasing time does not produce invalid acceleration", _ { EncoderAccelerationTest{}.nonIncreasingTimeDoesNotProduceInvalidAcceleration(self); });

	it("encoders have independent acceleration history", _ { EncoderAccelerationTest{}.encodersHaveIndependentAccelerationHistory(self); });

	it("tuning profiles preserve different maximums", _ { EncoderAccelerationTest{}.tuningProfilesPreserveDifferentMaximums(self); });

	it("horizontal menu profile uses its configured reset threshold", _ { EncoderAccelerationTest{}.horizontalMenuProfileUsesItsConfiguredResetThreshold(self); });

	it("explicit reset clears horizontal menu acceleration", _ { EncoderAccelerationTest{}.explicitResetClearsHorizontalMenuAcceleration(self); });

	it("gold knob stays precise at forty millisecond intervals", _ { EncoderAccelerationTest{}.goldKnobStaysPreciseAtFortyMillisecondIntervals(self); });

	it("fast gold turn builds speed and slowing down restores precision", _ { EncoderAccelerationTest{}.fastGoldTurnBuildsSpeedAndSlowingDownRestoresPrecision(self); });

	it("a cap in hundredths applies to either profile", _ { EncoderAccelerationTest{}.aCapInHundredthsAppliesToEitherProfile(self); });

	it("a fractional cap carries its hundredths across fast edges", _ { EncoderAccelerationTest{}.aFractionalCapCarriesItsHundredthsAcrossFastEdges(self); });

	it("a fractional cap forgets its carry on a reversal or a pause", _ { EncoderAccelerationTest{}.aFractionalCapForgetsItsCarryOnAReversalOrAPause(self); });
});

DELUGE_SPEC(encoder_acceleration_spec, encoder_acceleration_group)
