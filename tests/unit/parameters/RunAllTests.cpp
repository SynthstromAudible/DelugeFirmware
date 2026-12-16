#include "CppUTest/CommandLineTestRunner.h"
#include "CppUTest/TestRegistry.h"
#include "leak_checks.h"
#include "modulation/params/param_value.h"
#include <array>
#include <cstdio>

int main(int argc, char** argv) {
	firmware_host::startAsTheFirmwareDoes();
	firmware_host::LeakChecks leaks;
	TestRegistry::getCurrentRegistry()->installPlugin(&leaks);
	int result = CommandLineTestRunner::RunAllTests(argc, argv);
	TestRegistry::getCurrentRegistry()->removePluginByName(leaks.getName());
#ifdef PARAMETER_RESOLVED_VERIFY
	// What the firmware's verifier counted over the whole run. A read which disagreed with the parameter's layers
	// fails the run, whichever test made it.
	const uint32_t mismatches = parameterVerifyMismatches;
	// The firmware's printf.h replaces printf; fputs is left alone.
	std::array<char, 200> line{};
	std::snprintf(line.data(), line.size(),
	              "Render verify: %u reads (%u of held ramps), %u mismatches, %u held ramp ticks, %u ramps stored\n",
	              static_cast<unsigned>(parameterVerifyReads), static_cast<unsigned>(parameterVerifyHeldReads),
	              static_cast<unsigned>(mismatches), static_cast<unsigned>(parameterVerifyRampTicks),
	              static_cast<unsigned>(parameterVerifyRampStores));
	std::fputs(line.data(), stdout);
	if (mismatches != 0) {
		result = 1;
	}
#endif
	firmware_host::exitWithoutDestroyingTheFirmware(result);
}
