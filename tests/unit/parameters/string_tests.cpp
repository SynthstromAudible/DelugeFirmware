// The firmware's String, on the tests' allocator, which knows each block it has given out.
#include "CppUTest/TestHarness.h"
#include "definitions_cxx.hpp"
#include "util/d_string.h"

TEST_GROUP(StringTests){};

// A string set from another shares its memory, counting the strings which share it, and leaves it to the last of
// them. Before sharing, it checks the memory is a block the allocator gave out: a block starts at the count, before
// the text, so that's the address to ask the allocator about.
TEST(StringTests, ACopySharesTheOriginalsMemory) {
	String original;
	CHECK(original.set("text") == Error::NONE);
	{
		String copy;
		copy.set(&original);
		POINTERS_EQUAL(original.get(), copy.get());
		LONGS_EQUAL(2, original.getNumReasons());
	}
	LONGS_EQUAL(1, original.getNumReasons());
	STRCMP_EQUAL("text", original.get());
}
