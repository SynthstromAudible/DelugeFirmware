#include "CppUTest/TestHarness.h"
#include "mocks/memory.h"
#include "model/voice/physical_memory.h"
#include "model/voice/physical_pool.h"
#include "processing/engines/audio_engine.h"
#include <array>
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

PhysicalVoiceMemory::SourceRequests noStrings() {
	PhysicalVoiceMemory::SourceRequests requests{};
	requests[0] = {.active = true, .baseIncrement = 0x10000000u, .stringSelected = false};
	return requests;
}

/// Top both pools up, as deluge.cpp's low-priority repeating task "physical pools" does while a physical sound exists
void topUpPools() {
	stringLinePool().maintain(true, AudioEngine::audioSampleTimer);
	physicalPartPool().maintain(true, AudioEngine::audioSampleTimer);
}

/// Free every spare, as when no physical sound's left and they've lingered
void drainPools() {
	const uint32_t later = AudioEngine::audioSampleTimer + PhysicalPool::kSpareLingerSamples;
	stringLinePool().maintain(false, later);
	physicalPartPool().maintain(false, later);
}

/// A line in its own block, 16-byte aligned, with its guard samples
void checkLine(float* line) {
	CHECK(line != nullptr);
	CHECK_EQUAL(0, addressValue(line - physical::kStringFront) % physical::kStringLineAlign);
	CHECK(parameter_test::contains(line - physical::kStringFront, physical::kStringStorage * sizeof(float)));
}

/// What whoever attaches a line leaves (state.h's StringState::clean)
void checkUnclean(const physical::SourceState& source) {
	CHECK_EQUAL(0, source.resonator.string.clean);
}
} // namespace

// NOLINTBEGIN(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
TEST_GROUP(PhysicalVoiceMemoryTests) {
	size_t liveAtStart = 0;
	uint32_t timerAtStart = 0;

	void setup() override {
		timerAtStart = AudioEngine::audioSampleTimer;
		AudioEngine::audioSampleTimer = 0x12345678u;
		drainPools();
		liveAtStart = parameter_test::liveAllocations();
		parameter_test::resetAllocator();
	}

	void teardown() override {
		drainPools();
		CHECK_EQUAL(0, stringLinePool().spares());
		CHECK_EQUAL(0, physicalPartPool().spares());
		CHECK_EQUAL(liveAtStart, parameter_test::liveAllocations());
		AudioEngine::audioSampleTimer = timerAtStart;
	}
};

TEST(PhysicalVoiceMemoryTests, ZeroStringsTakesOnlyAnAlignedPart) {
	PhysicalVoiceMemory::SourceRequests requests{};
	requests[0] = {.active = false, .baseIncrement = 0xFFFFFFFFu, .stringSelected = true};
	requests[1] = {.active = true, .baseIncrement = 0x80000000u, .stringSelected = true};
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(1, memory.prepare(requests));
	CHECK_EQUAL(1, parameter_test::allocationAttempts());
	CHECK(parameter_test::contains(&memory.source(0, 0), sizeof(physical::SourceState)));
	CHECK(parameter_test::contains(&memory.source(0, 1), sizeof(physical::SourceState)));
	CHECK_EQUAL(0, addressValue(&memory.source(0, 0)) % alignof(physical::SourceState));
	CHECK(memory.line(0, 0) == nullptr);
	CHECK(memory.line(0, 1) == nullptr);
}

TEST(PhysicalVoiceMemoryTests, ANoteOnTakesPooledMemoryWithoutAllocating) {
	parameter_test::allocateInternal(true);
	topUpPools();
	CHECK_EQUAL(2, stringLinePool().spares());
	CHECK_EQUAL(2, physicalPartPool().spares());
	const size_t attempts = parameter_test::allocationAttempts();

	PhysicalVoiceMemory memory;
	CHECK_EQUAL(1, memory.prepare(twoStrings()));
	CHECK_EQUAL(attempts, parameter_test::allocationAttempts());
	CHECK_EQUAL(0, stringLinePool().spares());
	CHECK_EQUAL(1, physicalPartPool().spares());
	CHECK_EQUAL(0, addressValue(&memory.source(0, 0)) % alignof(physical::SourceState));
	for (int32_t s = 0; s < 2; s++) {
		checkLine(memory.line(0, s));
		checkUnclean(memory.source(0, s));
	}
	CHECK(memory.line(0, 0) != memory.line(0, 1));
}

TEST(PhysicalVoiceMemoryTests, ReleaseReturnsLinesAndPartToThePools) {
	parameter_test::allocateInternal(true);
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(1, memory.prepare(twoStrings()));
	CHECK_EQUAL(3, parameter_test::allocationAttempts()); // the pools were empty: a part and two lines allocated
	const size_t lineSpares = stringLinePool().spares();
	const size_t partSpares = physicalPartPool().spares();
	memory.release();
	CHECK_EQUAL(0, memory.partCount());
	CHECK(memory.line(0, 0) == nullptr);
	CHECK_EQUAL(lineSpares + 2, stringLinePool().spares());
	CHECK_EQUAL(partSpares + 1, physicalPartPool().spares());
	CHECK_EQUAL(0, parameter_test::freeCount());
	memory.release(); // twice is harmless
	CHECK_EQUAL(lineSpares + 2, stringLinePool().spares());
}

TEST(PhysicalVoiceMemoryTests, AReusedLineIsNotClearedAndThePartStartsAfresh) {
	parameter_test::allocateInternal(true);
	float* line = nullptr;
	{
		PhysicalVoiceMemory memory;
		CHECK_EQUAL(1, memory.prepare(oneString()));
		line = memory.line(0, 0);
		line[-1] = 0.25f;
		line[37] = -0.5f;
		physical::ResonatorState& resonator = memory.source(0, 0).resonator;
		resonator.string.clean = 500;
		resonator.quiet = false;
		resonator.string.write = 123;
	}
	const size_t attempts = parameter_test::allocationAttempts();
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(1, memory.prepare(oneString()));
	CHECK_EQUAL(attempts, parameter_test::allocationAttempts());
	CHECK(memory.line(0, 0) == line); // the most recently released spare
	CHECK(line[37] == -0.5f);         // not cleared: the render clears what the taps would read (string.h)
	const physical::ResonatorState& resonator = memory.source(0, 0).resonator;
	checkUnclean(memory.source(0, 0));
	CHECK(resonator.quiet);
	CHECK_EQUAL(0, resonator.string.write);
	CHECK(memory.line(0, 1) == nullptr);
}

TEST(PhysicalVoiceMemoryTests, ABurstPastTheSparesStillGetsLines) {
	parameter_test::allocateInternal(true);
	topUpPools();
	const size_t attempts = parameter_test::allocationAttempts();
	std::array<PhysicalVoiceMemory, 3> voices;
	for (PhysicalVoiceMemory& voice : voices) {
		CHECK_EQUAL(1, voice.prepare(twoStrings()));
		for (int32_t s = 0; s < 2; s++) {
			checkLine(voice.line(0, s));
			checkUnclean(voice.source(0, s));
		}
	}
	// Two spare lines and two spare parts taken, then four lines and a part allocated
	CHECK_EQUAL(attempts + 5, parameter_test::allocationAttempts());
	CHECK_EQUAL(0, stringLinePool().spares());
	CHECK_EQUAL(0, physicalPartPool().spares());
	CHECK(voices[0].line(0, 0) != voices[2].line(0, 1));
	for (PhysicalVoiceMemory& voice : voices) {
		voice.release();
	}
	CHECK_EQUAL(6, stringLinePool().spares());
	CHECK_EQUAL(3, physicalPartPool().spares());
}

TEST(PhysicalVoiceMemoryTests, ExternalBlocksAreFreedOnRelease) {
	// allocateInternal(false): as when internal RAM is full, the blocks come from external RAM
	const size_t liveBefore = parameter_test::liveAllocations();
	{
		PhysicalVoiceMemory memory;
		CHECK_EQUAL(1, memory.prepare(oneString()));
		CHECK_EQUAL(2, parameter_test::allocationAttempts());
		float* line = memory.line(0, 0);
		line[-1] = 0.25f;
		line[37] = -0.5f;
		CHECK_EQUAL(1, memory.prepare(oneString()));
		CHECK_EQUAL(2, parameter_test::allocationAttempts());
		memory.retrigger();
		CHECK(memory.line(0, 0) == line);
		CHECK(line[-1] == 0.25f);
		CHECK(line[37] == -0.5f);
		memory.selectString(0, 1, true);
		checkLine(memory.line(0, 1));
		checkUnclean(memory.source(0, 1));
		CHECK_EQUAL(3, parameter_test::allocationAttempts());
		memory.release();
		CHECK_EQUAL(liveBefore, parameter_test::liveAllocations());
		CHECK_EQUAL(3, parameter_test::freeCount());
		CHECK_EQUAL(0, stringLinePool().spares());
		CHECK_EQUAL(0, physicalPartPool().spares());
	}
	CHECK_EQUAL(liveBefore, parameter_test::liveAllocations());
}

TEST(PhysicalVoiceMemoryTests, AFailedLineLeavesThatStringSilent) {
	parameter_test::failAllocationsAfter(1, 1); // the part, then the first line fails
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(1, memory.prepare(twoStrings()));
	CHECK_EQUAL(3, parameter_test::allocationAttempts());
	CHECK(memory.line(0, 0) == nullptr);
	checkLine(memory.line(0, 1));
}

TEST(PhysicalVoiceMemoryTests, AFailedPartRetriesOnlyOnANewNote) {
	parameter_test::failAllocationsAfter(0, 1);
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(0, memory.prepare(twoStrings()));
	CHECK_EQUAL(1, parameter_test::allocationAttempts()); // no lines without a part
	CHECK_EQUAL(0, memory.partCount());
	CHECK(memory.line(0, 0) == nullptr);
	CHECK_EQUAL(1, memory.prepare(twoStrings()));
	CHECK_EQUAL(4, parameter_test::allocationAttempts());
	checkLine(memory.line(0, 0));
	checkLine(memory.line(0, 1));
}

TEST(PhysicalVoiceMemoryTests, HeldNoteSwitchedToStringGetsAPooledLine) {
	parameter_test::allocateInternal(true);
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(1, memory.prepare(noStrings()));
	CHECK(memory.line(0, 0) == nullptr);
	memory.source(0, 0).resonator.string.clean = 99; // as a line attached before could have left it
	topUpPools();
	const size_t attempts = parameter_test::allocationAttempts();

	memory.selectString(0, 0, true);
	CHECK_EQUAL(attempts, parameter_test::allocationAttempts());
	CHECK_EQUAL(1, stringLinePool().spares());
	float* line = memory.line(0, 0);
	checkLine(line);
	checkUnclean(memory.source(0, 0));

	// Switched away, the line's kept till the note's released
	memory.selectString(0, 0, false);
	CHECK(memory.line(0, 0) == line);
	memory.selectString(0, 0, true);
	CHECK(memory.line(0, 0) == line);
	CHECK_EQUAL(attempts, parameter_test::allocationAttempts());
	memory.release();
	CHECK_EQUAL(2, stringLinePool().spares());
}

TEST(PhysicalVoiceMemoryTests, LiveSelectionAttemptsOnceAndRetriesOnAConfigurationTransition) {
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(1, memory.prepare(noStrings()));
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
	checkLine(memory.line(0, 0));
}

// A string the routing feeds from the other exciter takes its line at the note's start, though its own exciter isn't
// part of the note: Voice::noteOn() asks for it as active (physicalResonatorNeeded())
TEST(PhysicalVoiceMemoryTests, AStringFedByTheOtherExciterTakesItsLine) {
	PhysicalVoiceMemory::SourceRequests requests{};
	requests[0] = {.active = true, .baseIncrement = 0x10000000u, .stringSelected = false};
	requests[1] = {.active = true, .baseIncrement = 0x20000000u, .stringSelected = true};
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(1, memory.prepare(requests));
	CHECK_EQUAL(2, parameter_test::allocationAttempts());
	CHECK(memory.line(0, 0) == nullptr);
	checkLine(memory.line(0, 1));
	checkUnclean(memory.source(0, 1));
}

// A string whose source isn't asked for at the note's start isn't selected: a routing change while the note's held
// that comes to need it is a transition, which takes a line once
TEST(PhysicalVoiceMemoryTests, AStringARoutingComesToNeedTakesALineOnce) {
	PhysicalVoiceMemory::SourceRequests requests = oneString();
	requests[1] = {.active = false, .baseIncrement = 0x20000000u, .stringSelected = true};
	PhysicalVoiceMemory memory;
	CHECK_EQUAL(1, memory.prepare(requests));
	CHECK_EQUAL(2, parameter_test::allocationAttempts()); // the part and string 1's line
	CHECK(memory.line(0, 1) == nullptr);

	memory.selectString(0, 1, true);
	CHECK_EQUAL(3, parameter_test::allocationAttempts());
	float* line = memory.line(0, 1);
	checkLine(line);
	checkUnclean(memory.source(0, 1));
	memory.selectString(0, 1, true);
	CHECK_EQUAL(3, parameter_test::allocationAttempts());
	CHECK(memory.line(0, 1) == line);
}
// NOLINTEND(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
