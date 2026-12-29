#include "CppUTest/TestHarness.h"
#include "modulation/warble_compat.h"
#include <cstdint>
#include <utility>

namespace warble = deluge::modulation::warble;

TEST_GROUP(WarbleCompat){};

TEST(WarbleCompat, depthScaleMatchesTheTable) {
	// The increments of LFOs at 0.54, 1.65, 5, 15, 46 and 139 Hz
	const std::pair<uint32_t, double> rows[] = {
	    {52990, 1.00}, {160636, 0.54}, {486956, 0.30}, {1476175, 0.19}, {4474924, 0.13}, {13565434, 0.09},
	};
	for (auto [increment, scale] : rows) {
		DOUBLES_EQUAL(scale, warble::depthScale(increment), 0.001);
	}
	// Past either end
	DOUBLES_EQUAL(1.00, warble::depthScale(0), 0.001);
	DOUBLES_EQUAL(1.00, warble::depthScale(17480), 0.001);
	DOUBLES_EQUAL(0.09, warble::depthScale(124660736), 0.001);
	// Halfway between 1.65 and 5 Hz, in log2
	DOUBLES_EQUAL(0.42, warble::depthScale(279683), 0.005);
}

TEST(WarbleCompat, rescaleSquaredTakesTheRoot) {
	warble::Rescaled bipolar = warble::rescale(1 << 30, 0.25, true, false);
	CHECK_EQUAL(1 << 29, bipolar.amount);
	CHECK_EQUAL(0, bipolar.knobShift);
}

// Half a cable reaches half the knob's span, and its centre a quarter: 2^30, which halving it halves.
TEST(WarbleCompat, rescaleUnipolarKeepsTheCentre) {
	warble::Rescaled up = warble::rescale(1 << 29, 0.5, false, true);
	CHECK_EQUAL(1 << 28, up.amount);
	CHECK_EQUAL(1 << 29, up.knobShift);
	warble::Rescaled down = warble::rescale(-(1 << 29), 0.5, false, true);
	CHECK_EQUAL(-(1 << 28), down.amount);
	CHECK_EQUAL(-(1 << 29), down.knobShift);
}

// The centre goes by the squared amount: 2^30 squares to 2^29, and half of it to 2^27.
TEST(WarbleCompat, rescaleUnipolarSquaredKeepsTheCentre) {
	warble::Rescaled up = warble::rescale(1 << 30, 0.25, true, true);
	CHECK_EQUAL(1 << 29, up.amount);
	CHECK_EQUAL(3 << 28, up.knobShift);
	CHECK_EQUAL(-(3 << 28), warble::rescale(-(1 << 30), 0.25, true, true).knobShift);
}

TEST(WarbleCompat, rescaleKeepsALargeShiftInRange) {
	CHECK_EQUAL(INT32_MAX, warble::rescale(INT32_MAX, 0.09, false, true).knobShift);
	CHECK_EQUAL(INT32_MIN, warble::rescale(INT32_MIN, 0.09, false, true).knobShift);
}
