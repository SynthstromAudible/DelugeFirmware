#include "CppUTest/TestHarness.h"
#include "modulation/patch/polarity.h"
#include "modulation/patch/unipolar_cable.h"
#include "util/fixedpoint.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <vector>

namespace unipolar = deluge::modulation::unipolar;

namespace {
constexpr int32_t kMax = std::numeric_limits<int32_t>::max();
constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
constexpr int32_t kOne = 1 << 29;          // linear "1", and the neutral range adjustment
constexpr int32_t kFullStrength = 1 << 30; // a cable at 50
constexpr int32_t kLpfRange = 751619276;   // paramRanges[LOCAL_LPF_FREQ], 536870912 * 1.4
constexpr int32_t kDefaultRange = 1 << 30;

int32_t mul(int32_t a, int32_t b) {
	return multiply_32x32_rshift32(a, b);
}

// Today's linear maths, as in combineCablesLinear() in patcher.cpp: the knob step, then one cable multiplied in
int32_t oldKnobStep(int32_t preset, int32_t range) {
	int64_t x = (int64_t)mul(kOne, mul(preset, range) + kOne) << 3;
	return x > kMax ? kMax : (int32_t)x;
}
int32_t oldLinearWithCable(int32_t preset, int32_t range, int32_t source, int32_t strength) {
	int32_t running = oldKnobStep(preset, range);
	int32_t scaled = mul(source, strength);
	int32_t adjusted = signed_saturate<32 - 5>(mul(scaled, kOne)) << 3;
	int64_t x = (int64_t)mul(running, adjusted + kOne) << 3;
	return x > kMax ? kMax : (int32_t)x;
}

struct Emitted {
	int32_t pos;
	int32_t value;
	bool interpolated;
};

std::vector<Emitted> remap(std::vector<unipolar::Node> const& knob, int32_t knobConst,
                           std::vector<unipolar::Node> const& amount, int32_t amountConst, int32_t length) {
	std::vector<Emitted> out;
	unipolar::remapLegacyLinearAutomation(
	    knob, knobConst, amount, amountConst, kDefaultRange, length,
	    [&](int32_t pos, int32_t value, bool interpolated) { out.push_back({pos, value, interpolated}); });
	return out;
}

Emitted const* at(std::vector<Emitted> const& nodes, int32_t pos) {
	for (auto const& n : nodes) {
		if (n.pos == pos) {
			return &n;
		}
	}
	return nullptr;
}
} // namespace

TEST_GROUP(UnipolarCable){};

TEST(UnipolarCable, fullCableCoversKnobSpan) {
	CHECK(std::abs(unipolar::offset(kMax, kFullStrength, kOne, kLpfRange) - kLpfRange) <= 64);
	CHECK(std::abs(unipolar::offset(kMax, kFullStrength, kOne, kDefaultRange) - kDefaultRange) <= 64);
}

TEST(UnipolarCable, halfStrengthHalfSpan) {
	CHECK(std::abs(unipolar::offset(kMax, kFullStrength / 2, kOne, kDefaultRange) - kDefaultRange / 2) <= 64);
}

TEST(UnipolarCable, negativeStrengthNegativeOffset) {
	CHECK(std::abs(unipolar::offset(kMax, -kFullStrength, kOne, kDefaultRange) + kDefaultRange) <= 64);
}

TEST(UnipolarCable, unipolarOffsetAppliesRangeAdjustment) {
	int32_t full = unipolar::offset(kMax, kFullStrength, kOne, kDefaultRange);
	int32_t half = unipolar::offset(kMax, kFullStrength, kOne / 2, kDefaultRange);
	CHECK(std::abs(half - full / 2) <= 64);
}

TEST(UnipolarCable, unipolarLinearBaseClampsAtZero) {
	LONGS_EQUAL(0, unipolar::linearBase(-kOne, -(1 << 30)));
	LONGS_EQUAL(kMax & ~7, unipolar::linearBase(kOne, 1 << 30));
	LONGS_EQUAL(kMax & ~7, unipolar::linearBase(kOne, kMax));
}

TEST(UnipolarCable, noUnipolarMatchesOldPresetStep) {
	for (int64_t preset = kMin; preset <= kMax; preset += 9973 * 1024 + 7) {
		int32_t p = (int32_t)preset;
		LONGS_EQUAL(oldKnobStep(p, kDefaultRange), unipolar::linearBase(mul(p, kDefaultRange), 0));
	}
	LONGS_EQUAL(oldKnobStep(kMax, kDefaultRange), unipolar::linearBase(mul(kMax, kDefaultRange), 0));
}

TEST(UnipolarCable, legacyExpFactorValues) {
	DOUBLES_EQUAL(0.714285, unipolar::legacyExpFactor(kLpfRange, false, false), 1e-4);
	DOUBLES_EQUAL(0.5, unipolar::legacyExpFactor(kDefaultRange, false, false), 1e-9);
	DOUBLES_EQUAL(1.0, unipolar::legacyExpFactor(1 << 29, false, false), 1e-9);
	DOUBLES_EQUAL(1.0, unipolar::legacyExpFactor(kDefaultRange, true, false), 1e-9);
	DOUBLES_EQUAL(1.0, unipolar::legacyExpFactor(1 << 29, false, true), 1e-9);
	DOUBLES_EQUAL(std::sqrt(0.5), unipolar::legacyExpFactor(kDefaultRange, false, true), 1e-9);
}

TEST(UnipolarCable, legacyLinearAmountMatchesOldMaths) {
	constexpr int32_t source = 1 << 30; // the source halfway up
	for (int32_t preset : {kMin, -(1 << 30), 0, 1 << 30, kMax}) {
		for (int32_t amount : {1 << 30, 1 << 29, -(1 << 29)}) {
			int32_t oldValue = oldLinearWithCable(preset, kDefaultRange, source, amount);
			int32_t newAmount = unipolar::legacyLinearAmount(amount, preset, kDefaultRange);
			int32_t newValue = unipolar::linearBase(mul(preset, kDefaultRange),
			                                        unipolar::offset(source, newAmount, kOne, kDefaultRange));
			CHECK_TEXT(std::abs((int64_t)oldValue - newValue) < kMax / 1000, "old and new linear maths differ");
		}
	}
}

TEST(UnipolarCable, valueAtHoldsAndRamps) {
	std::vector<unipolar::Node> nodes{{0, 0, false}, {48, 4800, true}, {72, 100, false}};
	LONGS_EQUAL(1234, unipolar::valueAt({}, 1234, 10, 96));
	LONGS_EQUAL(2400, unipolar::valueAt(nodes, 0, 24, 96)); // ramping to 48
	LONGS_EQUAL(4800, unipolar::valueAt(nodes, 0, 60, 96)); // held: 72 is a step
	LONGS_EQUAL(100, unipolar::valueAt(nodes, 0, 90, 96));  // held across the wrap: 0 is a step
}

TEST(UnipolarCable, remapConstantKnobScalesAmount) {
	auto out = remap({}, 0, {{0, 1 << 30, false}, {96, 0, true}}, 0, 192);
	LONGS_EQUAL(2, out.size());
	LONGS_EQUAL(1 << 29, at(out, 0)->value); // B = 1 at knob 0, range 2: half
	CHECK_FALSE(at(out, 0)->interpolated);
	LONGS_EQUAL(0, at(out, 96)->value);
	CHECK(at(out, 96)->interpolated);
}

TEST(UnipolarCable, remapFollowsKnobAutomation) {
	auto out = remap({{0, kMin, false}, {48, kMax, true}}, 0, {}, 1 << 30, 96);
	LONGS_EQUAL(2, out.size());
	LONGS_EQUAL(unipolar::legacyLinearAmount(1 << 30, kMin, kDefaultRange), at(out, 0)->value);
	LONGS_EQUAL(unipolar::legacyLinearAmount(1 << 30, kMax, kDefaultRange), at(out, 48)->value);
	CHECK_FALSE(at(out, 0)->interpolated);
	CHECK(at(out, 48)->interpolated);
}

TEST(UnipolarCable, remapWrapsAcrossLoopEnd) {
	// The knob ramps from 72 back round to 24, so at 0 it's halfway between them
	int32_t v1 = 1 << 30;
	int32_t v2 = -(1 << 30);
	auto out = remap({{24, v1, true}, {72, v2, false}}, 0, {{0, 1 << 30, true}}, 0, 96);
	Emitted const* zero = at(out, 0);
	CHECK(zero != nullptr);
	LONGS_EQUAL(unipolar::legacyLinearAmount(1 << 30, 0, kDefaultRange), zero->value);
}

TEST(UnipolarCable, remapBothRampingAddsQuarterPoints) {
	auto out = remap({{0, kMin, false}, {64, kMax, true}}, 0, {{0, 0, false}, {64, 1 << 30, true}}, 0, 128);
	LONGS_EQUAL(5, out.size()); // 0, 64 and three between them
	Emitted const* mid = at(out, 32);
	CHECK(mid != nullptr);
	CHECK(mid->interpolated);
	double exact = unipolar::legacyLinearAmount(1 << 29, 0, kDefaultRange);
	CHECK(std::abs(mid->value - exact) <= std::abs(exact) / 100);
}

TEST(UnipolarCable, polarityStrings) {
	CHECK(stringToPolarity(polarityToFileString(Polarity::UNIPOLAR)) == Polarity::UNIPOLAR);
	CHECK(stringToPolarity(polarityToFileString(Polarity::BIPOLAR)) == Polarity::BIPOLAR);
	CHECK(polarityToFileString(Polarity::UNIPOLAR) == "unipolar2");
	CHECK(stringToPolarity("unipolar") == Polarity::UNIPOLAR_LEGACY);
	CHECK(stringToPolarity("nonsense") == Polarity::BIPOLAR);
	CHECK(polarityToString(Polarity::UNIPOLAR) == "unipolar"); // the menu text is unchanged
}
