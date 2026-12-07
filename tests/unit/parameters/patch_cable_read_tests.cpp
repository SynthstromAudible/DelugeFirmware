#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable_set.h"
#include "patch_cable_json.h"
#include "storage/storage_manager.h"
#include <cstdint>
#include <string>

namespace {
// Reads the cables into a sound's set and checks the field after them is read, and that reading them showed nothing:
// what it drops is for the load to show once it's finished.
void readCables(std::string json, ParamManager& manager) {
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(manager.setupWithPatching() == Error::NONE);
	CHECK(reader.match('{'));
	STRCMP_EQUAL("patchCables", reader.readNextTagOrAttributeName());
	firmware_host::shownError() = Error::NONE;
	manager.getPatchCableSet()->readPatchCablesFromFile(reader, 1000);
	CHECK(firmware_host::shownError() == Error::NONE);
	firmware_host::shownError() = Error::NONE;
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}
} // namespace

TEST_GROUP(PatchCableReadTests){};

// A sound whose file has more cables than a sound holds loads those that fit. What it drops is noted for the load to
// show once it's finished, not shown as it's read: a loading animation after the read would hide it.
TEST(PatchCableReadTests, CablesPastTheLimitAreNotedForTheLoadToShow) {
	ParamManager manager;
	readCables(patch_cable_json::cablesJson(kMaxNumPatchCables + 1), manager);
	CHECK_EQUAL(kMaxNumPatchCables, manager.getPatchCableSet()->numPatchCables);
}

// A file within the limit loads every cable and shows nothing dropped.
TEST(PatchCableReadTests, CablesWithinTheLimitNoteNothingDropped) {
	ParamManager manager;
	readCables(patch_cable_json::cablesJson(kMaxNumPatchCables), manager);
	CHECK_EQUAL(kMaxNumPatchCables, manager.getPatchCableSet()->numPatchCables);
}
