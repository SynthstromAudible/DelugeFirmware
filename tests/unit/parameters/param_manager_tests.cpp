#include "CppUTest/TestHarness.h"
#include "memory/general_memory_allocator.h"
#include "mocks/memory.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_node.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "util/algorithm/quick_sorter.h"
#include <array>
#include <cstdint>

namespace {
using namespace parameter_test;
// Integer addresses let the test check alignment and disjoint ranges.
uintptr_t addressValue(void const* pointer) {
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	return reinterpret_cast<uintptr_t>(pointer);
}
// Assertion macro expansion accounts for the reported branching.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void checkPatchedLayout(ParamManager& manager) {
	CHECK_EQUAL(3, manager.getExpressionParamSetOffset());
	auto* unpatched = manager.getUnpatchedParamSet();
	auto* patched = manager.getPatchedParamSet();
	auto* cables = manager.getPatchCableSet();
	CHECK(ownsBlock(unpatched));
	CHECK(!ownsBlock(patched));
	CHECK(!ownsBlock(cables));
	CHECK(contains(unpatched, sizeof(*unpatched)));
	CHECK(contains(patched, sizeof(*patched)));
	CHECK(contains(cables, sizeof(*cables)));
	CHECK_EQUAL(0, addressValue(unpatched) % alignof(UnpatchedParamSet));
	CHECK_EQUAL(0, addressValue(patched) % alignof(PatchedParamSet));
	CHECK_EQUAL(0, addressValue(cables) % alignof(PatchCableSet));
	CHECK(addressValue(unpatched) + sizeof(*unpatched) <= addressValue(patched));
	CHECK(addressValue(patched) + sizeof(*patched) <= addressValue(cables));
}
void addNode(AutoParam& param, int32_t value) {
	CHECK(param.setNodeAtPos(0, value, false) >= 0);
}
// Set a live parameter's initial value, as firmware setup does.
void setupValue(AutoParam& param, int32_t value) {
	param.setCurrentValueBasicForSetup(value);
}
int32_t firstNodeValue(AutoParam const& param) {
	return param.nodeAt(0)->value;
}
// Give every concrete collection owned data. The real destructors must release
// these allocations; clearing the manager's pointers alone cannot pass the test.
void populateCollections(ParamManager& manager) {
	addNode(manager.getUnpatchedParamSet()->params[0], 11);
	addNode(manager.getPatchedParamSet()->params[0], 22);
	auto* cables = manager.getPatchCableSet();
	cables->numUsablePatchCables = cables->numPatchCables = 1;
	addNode(cables->patchCables[0].param, 33);
}
} // namespace

// CppUTest macros generate owning factories, static registration, and assertion
// branches. These diagnostics describe framework expansion rather than test logic.
// NOLINTBEGIN(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
TEST_GROUP(ParamManagerTests) {
	// The firmware's global objects keep allocations of their own, made as they're constructed. A test counts those it
	// holds.
	size_t live_at_start = liveAllocations();
	[[nodiscard]] size_t held() const {
		return liveAllocations() - live_at_start;
	}
};

// A sound's unpatched, patched and patch cable collections are set up in one allocation
// (ParamManager::setupWithPatching()), each aligned and in its own part of it, so they hold their values
// independently. Overlapping or misaligned collections would corrupt each other's parameters or fault on access.
TEST(ParamManagerTests, PatchedSetupUsesOneAlignedAllocation) {
	ParamManager manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	CHECK_EQUAL(1, allocationAttempts());
	CHECK_EQUAL(1, held());
	checkPatchedLayout(manager);
	setupValue(manager.getUnpatchedParamSet()->params[0], 123);
	setupValue(manager.getPatchedParamSet()->params[0], 456);
	CHECK_EQUAL(123, manager.getUnpatchedParamSet()->getValue(0));
	CHECK_EQUAL(456, manager.getPatchedParamSet()->getValue(0));
	CHECK_EQUAL(0, manager.getPatchCableSet()->numPatchCables);
}

// Destroying a manager frees its shared block, every collection's automation, the cable set's destination tables and
// the expression set, each exactly once, so discarding a clip neither leaks memory nor frees anything twice.
TEST(ParamManagerTests, DestructionReleasesAllCollectionsAndSharedBlock) {
	{
		ParamManager manager;
		CHECK(manager.setupWithPatching() == Error::NONE);
		populateCollections(manager);
		CHECK(manager.ensureExpressionParamSetExists());
		addNode(manager.getExpressionParamSet()->params[0], 44);
		// The concrete PatchCableSet destructor also owns destination tables.
		for (auto& destination : manager.getPatchCableSet()->destinations) {
			destination = static_cast<Destination*>(GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(Destination)));
			CHECK(destination != nullptr);
		}
		CHECK(held() > 2);
	}
	CHECK_EQUAL(0, held());
	CHECK_EQUAL(allocationAttempts(), freeCount());
}

// Setting a manager up again for another layout frees the previous main collections and moves the same expression set,
// with its values and automated flags, to the new layout's expression slot. Otherwise each change of layout would leak
// the old collections or lose the clip's expression parameters.
TEST(ParamManagerTests, RepeatedSetupPreservesExpressionAndReleasesOldCollections) {
	ParamManager manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	populateCollections(manager);
	CHECK(manager.ensureExpressionParamSetExists());
	auto* expression = manager.getExpressionParamSet();
	setupValue(expression->params[0], 77);
	manager.getExpressionParamSetSummary()->whichParamsAreAutomated[0] = 1;
	CHECK(manager.setupUnpatched() == Error::NONE);
	CHECK_EQUAL(2, held());
	CHECK_EQUAL(1, manager.getExpressionParamSetOffset());
	POINTERS_EQUAL(expression, manager.getExpressionParamSet());
	CHECK(manager.setupWithPatching() == Error::NONE);
	CHECK_EQUAL(2, held());
	POINTERS_EQUAL(expression, manager.getExpressionParamSet());
	CHECK_EQUAL(77, expression->getValue(0));
	CHECK_EQUAL(1, manager.getExpressionParamSetSummary()->whichParamsAreAutomated[0]);
	checkPatchedLayout(manager);
}

// Removing only the main collections (ParamManager::destructAndForgetMainParamCollections()) keeps the expression set
// and its automation; removing the rest frees it, and destroying the manager afterwards frees nothing twice.
TEST(ParamManagerTests, RemovingMainCollectionsRetainsExpression) {
	ParamManager manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	populateCollections(manager);
	CHECK(manager.ensureExpressionParamSetExists());
	auto* expression = manager.getExpressionParamSet();
	addNode(expression->params[0], 44);
	manager.destructAndForgetMainParamCollections();
	CHECK(!manager.containsAnyMainParamCollections());
	POINTERS_EQUAL(expression, manager.getExpressionParamSet());
	CHECK_EQUAL(44, firstNodeValue(expression->params[0]));
	manager.destructAndForgetParamCollections();
	CHECK_EQUAL(0, held());
	// Destruction after explicit cleanup must be harmless.
}

// A clone with automation, as of a duplicated clip, owns its own copy of every collection, cable and automation node.
// Shared nodes would let editing the copy change the original, and destroying either would free the other's.
TEST(ParamManagerTests, CloneOwnsIndependentCollectionsAndAutomation) {
	ParamManager source;
	CHECK(source.setupWithPatching() == Error::NONE);
	populateCollections(source);
	CHECK(source.ensureExpressionParamSetExists());
	addNode(source.getExpressionParamSet()->params[0], 44);
	size_t original_live = held();
	{
		ParamManager clone;
		CHECK(clone.cloneParamCollectionsFrom(&source, true, true) == Error::NONE);
		checkPatchedLayout(clone);
		CHECK(clone.getUnpatchedParamSet() != source.getUnpatchedParamSet());
		CHECK(clone.getExpressionParamSet() != source.getExpressionParamSet());
		CHECK_EQUAL(11, firstNodeValue(clone.getUnpatchedParamSet()->params[0]));
		CHECK_EQUAL(22, firstNodeValue(clone.getPatchedParamSet()->params[0]));
		CHECK_EQUAL(33, firstNodeValue(clone.getPatchCableSet()->patchCables[0].param));
		CHECK_EQUAL(44, firstNodeValue(clone.getExpressionParamSet()->params[0]));
		addNode(clone.getPatchedParamSet()->params[0], 99);
		CHECK_EQUAL(22, firstNodeValue(source.getPatchedParamSet()->params[0]));
	}
	CHECK_EQUAL(original_live, held());
	CHECK_EQUAL(11, firstNodeValue(source.getUnpatchedParamSet()->params[0]));
}

TEST(ParamManagerTests, CloneAllocatesOneMainBlockAndSeparateExpressionBlock) {
	ParamManager source;
	CHECK(source.setupWithPatching() == Error::NONE);
	CHECK(source.ensureExpressionParamSetExists());
	ParamManager clone;
	size_t before = allocationAttempts();
	CHECK(clone.cloneParamCollectionsFrom(&source, true, true) == Error::NONE);
	CHECK_EQUAL(2, allocationAttempts() - before);
	CHECK(ownsBlock(clone.getExpressionParamSet()));
	checkPatchedLayout(clone);
}

// Cloning into a manager which already has collections frees its main ones, takes copies of the source's and keeps its
// own expression set rather than the source's, clearing the slots left over from its longer layout. Otherwise the old
// collections would leak, or the clip would lose its expression parameters or keep stale collection pointers.
TEST(ParamManagerTests, CloneReplacesDestinationMainCollectionsButRetainsExpression) {
	ParamManager source;
	CHECK(source.setupUnpatched() == Error::NONE);
	setupValue(source.getUnpatchedParamSet()->params[0], 55);
	CHECK(source.ensureExpressionParamSetExists());
	ParamManager destination;
	CHECK(destination.setupWithPatching() == Error::NONE);
	populateCollections(destination);
	CHECK(destination.ensureExpressionParamSetExists());
	auto* expression = destination.getExpressionParamSet();
	CHECK(destination.cloneParamCollectionsFrom(&source, true, true) == Error::NONE);
	POINTERS_EQUAL(expression, destination.getExpressionParamSet());
	CHECK_EQUAL(55, destination.getUnpatchedParamSet()->getValue(0));
	CHECK_EQUAL(4, held());
	CHECK_EQUAL(1, destination.getExpressionParamSetOffset());
	for (int i = 2; i < PARAM_COLLECTIONS_STORAGE_NUM; ++i) {
		POINTERS_EQUAL(nullptr, destination.summaries[i].paramCollection);
	}
}

// Stealing (ParamManager::stealParamCollectionsFrom()) moves the source's main collections without allocating, frees
// the destination's old ones and, by default, leaves each manager its own expression set. The destination's
// collections, automation included, then survive the source's destruction.
TEST(ParamManagerTests, StealReleasesDestinationAndKeepsBothExpressionsByDefault) {
	ParamManager source;
	CHECK(source.setupWithPatching() == Error::NONE);
	populateCollections(source);
	CHECK(source.ensureExpressionParamSetExists());
	auto* source_main = source.getUnpatchedParamSet();
	auto* source_expression = source.getExpressionParamSet();
	ParamManager destination;
	CHECK(destination.setupWithPatching() == Error::NONE);
	populateCollections(destination);
	CHECK(destination.ensureExpressionParamSetExists());
	auto* destination_expression = destination.getExpressionParamSet();
	size_t before = allocationAttempts();
	destination.stealParamCollectionsFrom(&source);
	CHECK_EQUAL(before, allocationAttempts());
	POINTERS_EQUAL(source_main, destination.getUnpatchedParamSet());
	POINTERS_EQUAL(source_expression, source.getExpressionParamSet());
	POINTERS_EQUAL(destination_expression, destination.getExpressionParamSet());
	CHECK(!source.containsAnyMainParamCollections());
	CHECK_EQUAL(33, firstNodeValue(destination.getPatchCableSet()->patchCables[0].param));
	source.destructAndForgetParamCollections();
	CHECK_EQUAL(11, firstNodeValue(destination.getUnpatchedParamSet()->params[0]));
}

// Stealing with expression parameters into a manager without any moves the source's expression set across with its
// main collections, leaving the source empty, so the clip's expression parameters are neither lost nor leaked.
TEST(ParamManagerTests, StealTransfersExpressionWhenDestinationHasNone) {
	ParamManager source;
	CHECK(source.setupWithPatching() == Error::NONE);
	CHECK(source.ensureExpressionParamSetExists());
	auto* expression = source.getExpressionParamSet();
	ParamManager destination;
	destination.stealParamCollectionsFrom(&source, true);
	POINTERS_EQUAL(expression, destination.getExpressionParamSet());
	CHECK(!source.containsAnyParamCollectionsIncludingExpression());
	CHECK_EQUAL(2, held());
}

// Stealing with expression parameters into a manager which already has them keeps the destination's and frees the
// source's, leaving the source empty rather than leaking its expression set.
TEST(ParamManagerTests, StealDiscardsSourceExpressionWhenDestinationAlreadyHasOne) {
	ParamManager source;
	CHECK(source.setupWithPatching() == Error::NONE);
	CHECK(source.ensureExpressionParamSetExists());
	addNode(source.getExpressionParamSet()->params[0], 88);
	ParamManager destination;
	CHECK(destination.ensureExpressionParamSetExists());
	auto* expression = destination.getExpressionParamSet();
	destination.stealParamCollectionsFrom(&source, true);
	POINTERS_EQUAL(expression, destination.getExpressionParamSet());
	CHECK(!source.containsAnyParamCollectionsIncludingExpression());
	CHECK_EQUAL(2, held());
}

// A manager stealing from itself keeps its collections and frees nothing: releasing its own collections first would
// leave it pointing at freed memory.
TEST(ParamManagerTests, SelfStealDoesNothing) {
	ParamManager manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	populateCollections(manager);
	auto* main = manager.getUnpatchedParamSet();
	size_t live = held();
	manager.stealParamCollectionsFrom(&manager, true);
	POINTERS_EQUAL(main, manager.getUnpatchedParamSet());
	CHECK_EQUAL(live, held());
	CHECK_EQUAL(0, freeCount());
}

// When there is no memory for a new layout, setting up fails without freeing anything, leaving the existing main and
// expression collections in place, rather than a clip with none of its parameters.
TEST(ParamManagerTests, SetupFailurePreservesExistingCollections) {
	ParamManager manager;
	CHECK(manager.setupUnpatched() == Error::NONE);
	CHECK(manager.ensureExpressionParamSetExists());
	auto* main = manager.getUnpatchedParamSet();
	auto* expression = manager.getExpressionParamSet();
	failAllocationAfter(0);
	CHECK(manager.setupWithPatching() == Error::INSUFFICIENT_RAM);
	POINTERS_EQUAL(main, manager.getUnpatchedParamSet());
	POINTERS_EQUAL(expression, manager.getExpressionParamSet());
	CHECK_EQUAL(2, held());
	CHECK_EQUAL(0, freeCount());
}

// Failing to allocate an expression set reports the failure and leaves no expression set, with the main collections
// and their layout untouched.
TEST(ParamManagerTests, ExpressionAllocationFailureLeavesMainCollectionsIntact) {
	ParamManager manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	failAllocationAfter(0);
	CHECK(!manager.ensureExpressionParamSetExists());
	POINTERS_EQUAL(nullptr, manager.getExpressionParamSet());
	CHECK_EQUAL(1, held());
	checkPatchedLayout(manager);
}

// A clone failing for lack of memory, at either the main block or the expression set, frees what it had allocated and
// leaves both the destination's existing collections and the source untouched, so neither leaks nor loses parameters.
TEST(ParamManagerTests, CloneAllocationFailuresPreserveSourceAndDestination) {
	// Fail either the main block or the subsequent expression allocation.
	for (size_t successful = 0; successful < 2; ++successful) {
		ParamManager source;
		CHECK(source.setupWithPatching() == Error::NONE);
		CHECK(source.ensureExpressionParamSetExists());
		ParamManager destination;
		CHECK(destination.setupUnpatched() == Error::NONE);
		auto* old_main = destination.getUnpatchedParamSet();
		size_t live = held();
		failAllocationAfter(successful);
		CHECK(destination.cloneParamCollectionsFrom(&source, true, true) == Error::INSUFFICIENT_RAM);
		POINTERS_EQUAL(old_main, destination.getUnpatchedParamSet());
		CHECK_EQUAL(live, held());
		checkPatchedLayout(source);
	}
}

// A byte-wise copy of a manager, as a cloned clip's note rows are, gets its own collections and expression set from
// ParamManager::beenCloned(), with the automation copied. Destroying the copy then frees only its own collections, not
// the original's.
TEST(ParamManagerTests, BeenClonedRepairsShallowCopyWithoutFreeingOriginal) {
	ParamManager source;
	CHECK(source.setupWithPatching() == Error::NONE);
	populateCollections(source);
	CHECK(source.ensureExpressionParamSetExists());
	size_t live = held();
	{
		// Firmware uses this shallow-copy-then-beenCloned protocol for NoteRows.
		ParamManager clone = source;
		CHECK(clone.beenCloned() == Error::NONE);
		CHECK(clone.getUnpatchedParamSet() != source.getUnpatchedParamSet());
		CHECK(clone.getExpressionParamSet() != source.getExpressionParamSet());
		CHECK_EQUAL(22, firstNodeValue(clone.getPatchedParamSet()->params[0]));
	}
	CHECK_EQUAL(live, held());
	CHECK_EQUAL(22, firstNodeValue(source.getPatchedParamSet()->params[0]));
}

// When ParamManager::beenCloned() runs out of memory, the byte-wise copy forgets every collection pointer it borrowed
// from the original, expression set included. Keeping any would free the original's collections when the copy is
// destroyed, leaving the original clip with freed parameters.
TEST(ParamManagerTests, FailedBeenClonedClearsBorrowedPointers) {
	for (size_t successful = 0; successful < 2; ++successful) {
		ParamManager source;
		CHECK(source.setupWithPatching() == Error::NONE);
		CHECK(source.ensureExpressionParamSetExists());
		size_t live = held();
		{
			ParamManager clone = source;
			failAllocationAfter(successful);
			CHECK(clone.beenCloned() == Error::INSUFFICIENT_RAM);
			CHECK(!clone.containsAnyParamCollectionsIncludingExpression());
			CHECK_EQUAL(0, clone.getExpressionParamSetOffset());
		}
		CHECK_EQUAL(live, held());
		checkPatchedLayout(source);
	}
}

// Setting a sound's manager up for MIDI frees its patched block and keeps its expression set after the new MIDI
// collection, and a clone of the result gets its own MIDI collection and expression set. Otherwise a clip changed to a
// MIDI instrument would leak its old parameters or lose its expression parameters.
TEST(ParamManagerTests, MIDISetupReplacesPatchedBlockAndPreservesExpression) {
	ParamManager manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	populateCollections(manager);
	CHECK(manager.ensureExpressionParamSetExists());
	auto* expression = manager.getExpressionParamSet();
	CHECK(manager.setupMIDI() == Error::NONE);
	CHECK_EQUAL(1, manager.getExpressionParamSetOffset());
	CHECK_EQUAL(2, held());
	POINTERS_EQUAL(expression, manager.getExpressionParamSet());
	ParamManager clone;
	CHECK(clone.cloneParamCollectionsFrom(&manager, true, true) == Error::NONE);
	CHECK_EQUAL(4, held());
	CHECK(clone.getMIDIParamCollection() != manager.getMIDIParamCollection());
	CHECK(clone.getExpressionParamSet() != expression);
}

// Cloning a manager with no collections succeeds without allocating, and cloning one with only an expression set gives
// an independent copy of that set and its automation, with no main collections.
TEST(ParamManagerTests, EmptyAndExpressionOnlyManagersCanBeCloned) {
	ParamManager source;
	ParamManager destination;
	CHECK(destination.cloneParamCollectionsFrom(&source, true, true) == Error::NONE);
	CHECK_EQUAL(0, allocationAttempts());
	CHECK(source.ensureExpressionParamSetExists());
	addNode(source.getExpressionParamSet()->params[0], 66);
	CHECK(destination.cloneParamCollectionsFrom(&source, true, true) == Error::NONE);
	CHECK(!destination.containsAnyMainParamCollections());
	CHECK(destination.getExpressionParamSet() != source.getExpressionParamSet());
	CHECK_EQUAL(66, firstNodeValue(destination.getExpressionParamSet()->params[0]));
}

// A clone without automation, as a clip taking on another's parameters makes, keeps the clip values but none of the
// automation, rather than sharing the source's nodes, which would be freed or edited through the clone.
TEST(ParamManagerTests, CloneWithoutAutomationKeepsValuesButDoesNotShareNodes) {
	ParamManager source;
	CHECK(source.setupWithPatching() == Error::NONE);
	populateCollections(source);
	setupValue(source.getPatchedParamSet()->params[0], 99);
	ParamManager destination;
	CHECK(destination.cloneParamCollectionsFrom(&source, false) == Error::NONE);
	CHECK_EQUAL(99, destination.getPatchedParamSet()->getValue(0));
	CHECK(!destination.getUnpatchedParamSet()->params[0].isAutomated());
	CHECK(!destination.getPatchedParamSet()->params[0].isAutomated());
	CHECK(!destination.getPatchCableSet()->patchCables[0].param.isAutomated());
	CHECK_EQUAL(22, firstNodeValue(source.getPatchedParamSet()->params[0]));
}

// The collection source links QuickSorter. Exercise its host pointer arithmetic
// with records so the test also checks that sorting preserves payloads.
TEST(ParamManagerTests, ProductionSorterKeepsRecordsTogether) {
	struct Record {
		uint32_t key;
		uint32_t payload;
	};
	std::array records = {Record{.key = 3, .payload = 30}, Record{.key = 1, .payload = 10},
	                      Record{.key = 2, .payload = 20}};
	QuickSorter sorter(sizeof(Record), 32, records.data());
	sorter.sort(3);
	for (uint32_t i = 0; i < 3; ++i) {
		CHECK_EQUAL(i + 1, records.at(i).key);
		CHECK_EQUAL((i + 1) * 10, records.at(i).payload);
	}
}

// NOLINTEND(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
