#include "CppUTest/TestHarness.h"
#include "mocks/memory.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable_set.h"
#include "patch_cable_json.h"
#include "storage/storage_manager.h"
#include <cstddef>
#include <cstdint>
#include <string>

namespace {
// Reads the cables into a sound's set and checks the field after them is read, returning how many allocations the
// read made.
size_t readCables(std::string json, ParamManager& manager) {
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(manager.setupWithPatching() == Error::NONE);
	CHECK(reader.match('{'));
	STRCMP_EQUAL("patchCables", reader.readNextTagOrAttributeName());
	size_t before = parameter_test::allocationAttempts();
	manager.getPatchCableSet()->readPatchCablesFromFile(reader, 1000);
	size_t allocations = parameter_test::allocationAttempts() - before;
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
	return allocations;
}
} // namespace

TEST_GROUP(DroppedCableReadTests){};

// A cable read once every slot is used is dropped without reading its automation: reading the file costs no memory
// for it, however long its automation.
TEST(DroppedCableReadTests, ACablePastTheLimitIsDroppedUnread) {
	using patch_cable_json::automatedAmount;
	using patch_cable_json::cable;
	using patch_cable_json::cablesJson;
	ParamManager plain;
	size_t plain_allocations =
	    readCables(cablesJson(kMaxNumPatchCables, cable(kMaxNumPatchCables, "0x20000000")), plain);
	ParamManager automated;
	size_t automated_allocations =
	    readCables(cablesJson(kMaxNumPatchCables, cable(kMaxNumPatchCables, automatedAmount(64))), automated);
	CHECK_EQUAL(kMaxNumPatchCables, automated.getPatchCableSet()->numPatchCables);
	CHECK_EQUAL(plain_allocations, automated_allocations);
}

// A cable controlling a route's depth needs a slot as well as the route's: without both, it's dropped without reading
// its automation, and the route still loads.
TEST(DroppedCableReadTests, ADepthCableWithoutRoomIsDroppedUnread) {
	using patch_cable_json::automatedAmount;
	using patch_cable_json::cable;
	using patch_cable_json::cablesJson;
	std::string depth = R"(,"depthControlledBy":[{"patchCable":{"source":")"
	                    + std::string(sourceToString(PatchSource::LFO_GLOBAL_1)) + R"(","amount":")"
	                    + automatedAmount(64) + R"("}}])";
	ParamManager plain;
	size_t plain_allocations =
	    readCables(cablesJson(kMaxNumPatchCables - 1, cable(kMaxNumPatchCables - 1, "0x20000000")), plain);
	ParamManager with_depth;
	size_t depth_allocations =
	    readCables(cablesJson(kMaxNumPatchCables - 1, cable(kMaxNumPatchCables - 1, "0x20000000", depth)), with_depth);
	CHECK_EQUAL(kMaxNumPatchCables, with_depth.getPatchCableSet()->numPatchCables);
	CHECK_EQUAL(plain_allocations, depth_allocations);
}

// A cable whose destination is "none" (as c1.3 could save one), or one this firmware doesn't know, has no param to
// patch to: it's dropped as it's read, and the cables either side of it load. Kept, its legacy unipolar conversion read
// past the patched params and crashed loading the preset.
TEST(DroppedCableReadTests, ACableToNoDestinationIsDropped) {
	using patch_cable_json::cablesJson;
	for (char const* destination : {"none", "notAParam"}) {
		std::string unknown = R"({"patchCable":{"source":"velocity","destination":")" + std::string(destination)
		                      + R"(","amount":"0x20000000"}})";
		ParamManager manager;
		readCables(cablesJson(2, unknown + "," + patch_cable_json::cable(2, "0x20000000")), manager);
		PatchCableSet* cables = manager.getPatchCableSet();
		CHECK_EQUAL(3, cables->numPatchCables);
		for (int32_t c = 0; c < cables->numPatchCables; c++) {
			CHECK(cables->patchCables[c].destinationParamDescriptor.getJustTheParam()
			      < deluge::modulation::params::kNumParams);
		}
		cables->markUnipolarAsLegacy(0);
		cables->convertLegacyUnipolarCables(manager, 0);
	}
}
