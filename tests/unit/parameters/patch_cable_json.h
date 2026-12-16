// A sound's patch cables as a song or preset writes them in JSON, for tests of the firmware's reader of them
// (PatchCableSet::readPatchCablesFromFile()).
#pragma once
#include "definitions_cxx.hpp"
#include "modulation/params/param.h"
#include "util/functions.h"
#include <cstdint>
#include <string>

namespace patch_cable_json {
// Eight hex digits, as a song writes a value or a node's position.
inline std::string hex8(uint32_t value) {
	std::string digits(8, '0');
	for (int32_t d = 7; d >= 0; --d, value >>= 4) {
		digits[d] = "0123456789ABCDEF"[value & 0xF];
	}
	return digits;
}
// A route's amount at a quarter strength, with automation of nodes 2 ticks apart.
inline std::string automatedAmount(int32_t num_nodes) {
	std::string amount = "0x20000000";
	for (int32_t n = 0; n < num_nodes; ++n) {
		amount += hex8(0x10000000 + n) + hex8(n * 2);
	}
	return amount;
}
// One cable, from the source and to the destination the count picks, so each is a different route, with the fields
// given after its amount, e.g. the routes controlling its depth.
inline std::string cable(int32_t i, std::string const& amount, std::string const& more = "") {
	namespace params = deluge::modulation::params;
	auto source = static_cast<PatchSource>(i % kNumPatchSources);
	int32_t destination = params::LOCAL_OSC_A_VOLUME + (i / kNumPatchSources);
	return R"({"patchCable":{"source":")" + std::string(sourceToString(source)) + R"(","destination":")"
	       + params::paramNameForFile(params::Kind::UNPATCHED_SOUND, destination) + R"(","amount":")" + amount + R"(")"
	       + more + "}}";
}
// A sound's cables, as a JSON reader meets them, then a field after them, "next" at 17: count cables at a quarter
// strength, and then the one given.
inline std::string cablesJson(int32_t count, std::string const& last = "") {
	std::string json = R"({"patchCables":[)";
	for (int32_t i = 0; i < count; ++i) {
		json += std::string(i != 0 ? "," : "") + cable(i, "0x20000000");
	}
	if (!last.empty()) {
		json += "," + last;
	}
	return json + R"(],"next":17})";
}
} // namespace patch_cable_json
