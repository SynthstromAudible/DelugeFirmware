#include "CppUTest/TestHarness.h"
#include "util/const_functions.h"
#include "util/fixedpoint.h"

TEST_GROUP(FunctionTests){};

TEST(FunctionTests, mod) {
	CHECK_EQUAL(0, mod(-3, 3));
	CHECK_EQUAL(1, mod(-2, 3));
	CHECK_EQUAL(2, mod(-1, 3));
	CHECK_EQUAL(0, mod(0, 3));
	CHECK_EQUAL(1, mod(1, 3));
	CHECK_EQUAL(2, mod(2, 3));
	CHECK_EQUAL(0, mod(3, 3));
}

TEST(FunctionTests, multiplySaturateHoldsAtTheLimits) {
	CHECK_EQUAL(-6, multiply_saturate(-2, 3));
	CHECK_EQUAL(INT32_MAX, multiply_saturate(INT32_MAX, 1));
	CHECK_EQUAL(INT32_MIN, multiply_saturate(1 << 30, -2));
	CHECK_EQUAL(INT32_MAX, multiply_saturate(1 << 30, 2));
	CHECK_EQUAL(INT32_MIN, multiply_saturate(1 << 30, -3));
	CHECK_EQUAL(INT32_MIN, multiply_saturate(-(1 << 30), 3));
	CHECK_EQUAL(INT32_MAX, multiply_saturate(INT32_MIN, -1));
}
