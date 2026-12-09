#include "CppUTest/TestHarness.h"
#include "util/cfunctions.h"
#include <array>
#include <cstdint>

TEST_GROUP(IntToStringTests){};

// A number is written with its sign and digits, padded with leading zeros to the minimum digit count as preset numbers
// in file names are, up to the largest positive number.
TEST(IntToStringTests, WritesANumbersDigitsAndSign) {
	std::array<char, 16> buffer{};
	intToString(0, buffer.data(), 1);
	STRCMP_EQUAL("0", buffer.data());
	intToString(-42, buffer.data(), 1);
	STRCMP_EQUAL("-42", buffer.data());
	intToString(7, buffer.data(), 3);
	STRCMP_EQUAL("007", buffer.data());
	intToString(INT32_MAX, buffer.data(), 1);
	STRCMP_EQUAL("2147483647", buffer.data());
}

// The most negative number has no positive counterpart in 32 bits, so it's written from its magnitude, unsigned. As a
// signed number its digits overflowed, which undefined behaviour checks stop at.
TEST(IntToStringTests, WritesTheMostNegativeNumber) {
	std::array<char, 16> buffer{};
	intToString(INT32_MIN, buffer.data(), 1);
	STRCMP_EQUAL("-2147483648", buffer.data());
}
