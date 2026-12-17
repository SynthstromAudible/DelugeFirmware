#include "CppUTest/TestHarness.h"
#include "mocks/memory.h"
#include "model/voice/physical_memory.h"
#include <cstdint>

namespace {
namespace physical = deluge::dsp::fixed::physical;

uintptr_t addressValue(void const* address) {
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	return reinterpret_cast<uintptr_t>(address);
}

PhysicalVoiceMemory::SourceRequests oneString() {
	PhysicalVoiceMemory::SourceRequests requests{};
	requests[0] = {.active = true, .baseIncrement = 0x10000000u, .stringSelected = true};
	return requests;
}

PhysicalVoiceMemory::SourceRequests twoStrings() {
	PhysicalVoiceMemory::SourceRequests requests{};
	requests[0] = {.active = true, .baseIncrement = 0x10000000u, .stringSelected = true};
	requests[1] = {.active = true, .baseIncrement = 0x20000000u, .stringSelected = true};
	return requests;
}
} // namespace

// NOLINTBEGIN(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
TEST_GROUP(PhysicalVoiceMemoryTests) {
	size_t liveAtStart = 0;

	void setup() override {
		liveAtStart = parameter_test::liveAllocations();
		parameter_test::resetAllocator();
	}

	void teardown() override {
		CHECK_EQUAL(liveAtStart, parameter_test::liveAllocations());
	}
};

TEST(PhysicalVoiceMemoryTests, ZeroStringsUsesOneAlignedPartAllocation) {
	PhysicalVoiceMemory::SourceRequests requests{};
	requests[0] = {.active = false, .baseIncrement = 0xFFFFFFFFu, .stringSelected = true};
	requests[1] = {.active = true, .baseIncrement = 0x80000000u, .stringSelected = true};
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(1, memory.prepare(requests));
	CHECK_EQUAL(1, parameter_test::allocationAttempts());
	CHECK(parameter_test::contains(&memory.source(0, 0), sizeof(physical::SourceState)));
	CHECK_EQUAL(0, addressValue(&memory.source(0, 0)) % alignof(physical::SourceState));
	CHECK(memory.line(0, 0) == nullptr);
	CHECK(memory.line(0, 1) == nullptr);
}

TEST(PhysicalVoiceMemoryTests, OneAndTwoStringLayoutsUseOneAllocation) {
	{
		PhysicalVoiceMemory memory;
		CHECK_EQUAL(1, memory.prepare(oneString()));
		CHECK_EQUAL(1, parameter_test::allocationAttempts());
		float* line = memory.line(0, 0);
		CHECK(line != nullptr);
		CHECK(memory.source(0, 0).resonator.line_fresh);
		CHECK(memory.line(0, 1) == nullptr);
		CHECK_EQUAL(0, addressValue(line) % 16);
		CHECK(parameter_test::contains(line - physical::kStringFront, physical::kStringStorage * sizeof(float)));
		CHECK(line[-1] == 0.f);
		CHECK(line[0] == 0.f);
		CHECK(line[physical::kStringLength - 1] == 0.f);
		CHECK(line[physical::kStringLength + physical::kStringBack - 1] == 0.f);
		memory.selectString(0, 0, true);
		CHECK_EQUAL(1, parameter_test::allocationAttempts());
	}
	{
		PhysicalVoiceMemory memory;
		CHECK_EQUAL(1, memory.prepare(twoStrings()));
		CHECK_EQUAL(1, parameter_test::allocationAttempts());
		CHECK(memory.line(0, 0) != nullptr);
		CHECK(memory.line(0, 1) != nullptr);
		CHECK(parameter_test::contains(&memory.source(0, 1), sizeof(physical::SourceState)));
	}
}

TEST(PhysicalVoiceMemoryTests, CombinedFailureFallsBackToOnePlayableString) {
	parameter_test::failAllocationAfter(0);
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(1, memory.prepare(twoStrings()));
	CHECK_EQUAL(2, parameter_test::allocationAttempts());
	CHECK(memory.line(0, 0) != nullptr);
	CHECK(memory.line(0, 1) == nullptr);
}

TEST(PhysicalVoiceMemoryTests, SingleStringFailureFallsBackWithoutRepeatingTheSameRequest) {
	parameter_test::failAllocationAfter(0);
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(1, memory.prepare(oneString()));
	CHECK_EQUAL(2, parameter_test::allocationAttempts());
	CHECK(memory.line(0, 0) == nullptr);
}

TEST(PhysicalVoiceMemoryTests, FallsBackToTheOtherStringAndThenStateOnly) {
	parameter_test::failAllocationsAfter(0, 2);
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(1, memory.prepare(twoStrings()));
	CHECK_EQUAL(3, parameter_test::allocationAttempts());
	CHECK(memory.line(0, 0) == nullptr);
	CHECK(memory.line(0, 1) != nullptr);

	parameter_test::resetAllocator();
	parameter_test::failAllocationsAfter(0, 3);
	PhysicalVoiceMemory stateOnly;
	CHECK_EQUAL(1, stateOnly.prepare(twoStrings()));
	CHECK_EQUAL(4, parameter_test::allocationAttempts());
	CHECK(stateOnly.line(0, 0) == nullptr);
	CHECK(stateOnly.line(0, 1) == nullptr);
}

TEST(PhysicalVoiceMemoryTests, FailedInitialLayoutRetriesOnlyOnANewNote) {
	parameter_test::failAllocationsAfter(0, 4);
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(0, memory.prepare(twoStrings()));
	CHECK_EQUAL(4, parameter_test::allocationAttempts());
	CHECK_EQUAL(0, memory.partCount());
	CHECK_EQUAL(1, memory.prepare(twoStrings()));
	CHECK_EQUAL(5, parameter_test::allocationAttempts());
	CHECK(memory.line(0, 0) != nullptr);
	CHECK(memory.line(0, 1) != nullptr);
}

TEST(PhysicalVoiceMemoryTests, LiveSelectionAttemptsOnceAndRetriesOnAConfigurationTransition) {
	PhysicalVoiceMemory::SourceRequests requests{};
	requests[0] = {.active = true, .baseIncrement = 0x10000000u, .stringSelected = false};
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(1, memory.prepare(requests));
	CHECK_EQUAL(1, parameter_test::allocationAttempts());
	parameter_test::failAllocationAfter(0);
	memory.selectString(0, 0, true);
	CHECK_EQUAL(2, parameter_test::allocationAttempts());
	CHECK(memory.line(0, 0) == nullptr);
	memory.selectString(0, 0, true);
	CHECK_EQUAL(2, parameter_test::allocationAttempts());
	memory.selectString(0, 0, false);
	memory.selectString(0, 0, true);
	CHECK_EQUAL(3, parameter_test::allocationAttempts());
	CHECK(memory.line(0, 0) != nullptr);
}

TEST(PhysicalVoiceMemoryTests, RetriggerPreservesLinesAndReleaseFreesOriginalBlocks) {
	const size_t liveBefore = parameter_test::liveAllocations();
	{
		PhysicalVoiceMemory memory;
		CHECK_EQUAL(1, memory.prepare(oneString()));
		CHECK_EQUAL(1, parameter_test::allocationAttempts());
		float* line = memory.line(0, 0);
		line[-1] = 0.25f;
		line[37] = -0.5f;
		CHECK_EQUAL(1, memory.prepare(oneString()));
		CHECK_EQUAL(1, parameter_test::allocationAttempts());
		memory.retrigger();
		CHECK(line[-1] == 0.25f);
		CHECK(line[37] == -0.5f);
		memory.selectString(0, 1, true);
		float* supplemental = memory.line(0, 1);
		CHECK(supplemental != nullptr);
		CHECK(memory.source(0, 1).resonator.line_fresh);
		CHECK_EQUAL(2, parameter_test::allocationAttempts());
		memory.release();
		CHECK_EQUAL(liveBefore, parameter_test::liveAllocations());
		CHECK_EQUAL(2, parameter_test::freeCount());
	}
	CHECK_EQUAL(liveBefore, parameter_test::liveAllocations());
}
// NOLINTEND(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)