// The physical engine's pool of spare blocks (string lines, and parts), on the tests' allocator.
#include "CppUTest/TestHarness.h"
#include "dsp/fixed/osc/physical/state.h"
#include "mocks/memory.h"
#include "model/voice/physical_pool.h"
#include <array>
#include <cstdint>

namespace {
constexpr uint32_t kBytes = 1024;
/// Just before audioSampleTimer wraps, so each linger is measured across the wrap.
constexpr uint32_t kStart = 0xFFFFFF80u;
} // namespace

// NOLINTBEGIN(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
TEST_GROUP(PhysicalPoolTests) {
	size_t liveAtStart = 0;

	void setup() override {
		liveAtStart = parameter_test::liveAllocations();
		parameter_test::resetAllocator();
		parameter_test::allocateInternal(true);
	}

	void teardown() override {
		CHECK_EQUAL(liveAtStart, parameter_test::liveAllocations());
	}
};

TEST(PhysicalPoolTests, AcquireTakesASpareWithoutAllocating) {
	PhysicalPool pool{kBytes};
	pool.maintain(true, kStart);
	CHECK_EQUAL(2, pool.spares());
	CHECK_EQUAL(2, parameter_test::allocationAttempts());
	void* block = pool.acquire();
	CHECK(block != nullptr);
	CHECK(parameter_test::ownsBlock(block));
	CHECK_EQUAL(2, parameter_test::allocationAttempts());
	CHECK_EQUAL(1, pool.spares());

	pool.maintain(true, kStart);
	CHECK_EQUAL(2, pool.spares());
	CHECK_EQUAL(3, parameter_test::allocationAttempts());

	// The block released last is the one taken next, still warm in the cache.
	pool.release(block, kStart);
	CHECK_EQUAL(3, pool.spares());
	POINTERS_EQUAL(block, pool.acquire());
	pool.release(block, kStart);
	CHECK_EQUAL(0, parameter_test::freeCount());
}

TEST(PhysicalPoolTests, ReleaseKeepsUpToTheCapAndFreesExtrasOnlyAfterLingering) {
	PhysicalPool pool{kBytes};
	std::array<void*, 6> blocks{};
	for (void*& block : blocks) {
		block = pool.acquire();
		CHECK(block != nullptr);
	}
	CHECK_EQUAL(6, parameter_test::allocationAttempts());
	for (void* block : blocks) {
		pool.release(block, kStart);
	}
	CHECK_EQUAL(6, pool.spares());
	CHECK_EQUAL(0, parameter_test::freeCount());

	pool.maintain(true, kStart + 255);
	CHECK_EQUAL(6, pool.spares());
	CHECK_EQUAL(0, parameter_test::freeCount());

	pool.maintain(true, kStart + 256);
	CHECK_EQUAL(PhysicalPool::kMaxSpares, pool.spares());
	CHECK_EQUAL(2, parameter_test::freeCount());
	CHECK_EQUAL(6, parameter_test::allocationAttempts());

	pool.maintain(true, kStart + 100000);
	CHECK_EQUAL(PhysicalPool::kMaxSpares, pool.spares());
}

TEST(PhysicalPoolTests, FreesTheOldestSparesFirst) {
	PhysicalPool pool{kBytes};
	std::array<void*, 6> blocks{};
	for (void*& block : blocks) {
		block = pool.acquire();
	}
	for (uint32_t i = 0; i < blocks.size(); i++) {
		pool.release(blocks[i], kStart + i);
	}
	pool.maintain(true, kStart + 5 + 256);
	CHECK_EQUAL(PhysicalPool::kMaxSpares, pool.spares());
	CHECK_FALSE(parameter_test::ownsBlock(blocks[0]));
	CHECK_FALSE(parameter_test::ownsBlock(blocks[1]));
	for (uint32_t i = 2; i < blocks.size(); i++) {
		CHECK(parameter_test::ownsBlock(blocks[i]));
	}
	POINTERS_EQUAL(blocks[5], pool.acquire());
	pool.release(blocks[5], kStart);
}

TEST(PhysicalPoolTests, InactiveFreesAllSparesAfterLingering) {
	PhysicalPool pool{kBytes};
	std::array<void*, 3> blocks{};
	for (void*& block : blocks) {
		block = pool.acquire();
	}
	for (void* block : blocks) {
		pool.release(block, kStart);
	}
	CHECK_EQUAL(3, pool.spares());

	pool.maintain(false, kStart + 255);
	CHECK_EQUAL(3, pool.spares());
	pool.maintain(false, kStart + 256);
	CHECK_EQUAL(0, pool.spares());
	CHECK_EQUAL(3, parameter_test::freeCount());

	pool.maintain(false, kStart + 1000);
	CHECK_EQUAL(0, pool.spares());
	CHECK_EQUAL(3, parameter_test::allocationAttempts());
}

TEST(PhysicalPoolTests, ExternalBlocksAreFreedOnRelease) {
	parameter_test::allocateInternal(false);
	PhysicalPool pool{kBytes};
	void* block = pool.acquire();
	CHECK(block != nullptr);
	pool.release(block, kStart);
	CHECK_EQUAL(0, pool.spares());
	CHECK_EQUAL(1, parameter_test::freeCount());
	CHECK_FALSE(parameter_test::ownsBlock(block));
}

TEST(PhysicalPoolTests, MaintainStopsWhenInternalRamIsFull) {
	PhysicalPool pool{kBytes};
	parameter_test::failAllocationAfter(0);
	pool.maintain(true, kStart);
	CHECK_EQUAL(0, pool.spares());
	CHECK_EQUAL(1, parameter_test::allocationAttempts());

	pool.maintain(true, kStart);
	CHECK_EQUAL(2, pool.spares());
	CHECK_EQUAL(3, parameter_test::allocationAttempts());
}

TEST(PhysicalPoolTests, AcquireFallsBackToAllocatingWhenEmpty) {
	PhysicalPool pool{kBytes};
	void* block = pool.acquire();
	CHECK(block != nullptr);
	CHECK(parameter_test::ownsBlock(block));
	CHECK_EQUAL(1, parameter_test::allocationAttempts());
	CHECK_EQUAL(kBytes, parameter_test::requestedSizes().at(0));
	CHECK_EQUAL(0, pool.spares());

	parameter_test::failAllocationAfter(0);
	POINTERS_EQUAL(nullptr, pool.acquire());
	CHECK_EQUAL(2, parameter_test::allocationAttempts());
	pool.release(block, kStart);
}

TEST(PhysicalPoolTests, RequestsExactlyTheLineSize) {
	PhysicalPool& pool = stringLinePool();
	CHECK_EQUAL(0, pool.spares());
	pool.maintain(true, kStart);
	std::array<void*, 3> lines{};
	for (void*& line : lines) {
		line = pool.acquire();
		CHECK(line != nullptr);
	}
	CHECK_EQUAL(3, parameter_test::requestedSizes().size());
	for (uint32_t size : parameter_test::requestedSizes()) {
		CHECK_EQUAL(deluge::dsp::fixed::physical::kStringLineRequest, size);
	}

	// A song with no physical sounds: the shared pool ends up holding nothing.
	for (void* line : lines) {
		pool.release(line, kStart);
	}
	pool.maintain(false, kStart + 256);
	CHECK_EQUAL(0, pool.spares());
}
// NOLINTEND(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
