#include "CppUTest/CommandLineTestRunner.h"
#include "CppUTest/TestFailure.h"
#include "CppUTest/TestHarness.h"
#include "CppUTest/TestPlugin.h"
#include "CppUTest/TestRegistry.h"
#include "CppUTest/TestResult.h"
#include "mocks/memory.h"
#include "modulation/params/param_value.h"
#include <array>
#include <cstdio>

class AllocationChecks final : public TestPlugin {
public:
	AllocationChecks() : TestPlugin("Parameter allocation checks") {}
	void preTestAction(UtestShell& /*test*/, TestResult& /*result*/) override { parameter_test::resetAllocator(); }
	void postTestAction(UtestShell& test, TestResult& result) override {
		size_t leaked = parameter_test::finishAllocatorTest();
		result.countCheck();
		if (leaked != 0) {
			result.addFailure(TestFailure(&test, __FILE__, __LINE__,
			                              SimpleString("Leaked firmware allocations: ")
			                                  + StringFrom(static_cast<unsigned long>(leaked))));
		}
	}
};
int main(int argc, char** argv) {
	AllocationChecks checks;
	TestRegistry::getCurrentRegistry()->installPlugin(&checks);
	int result = CommandLineTestRunner::RunAllTests(argc, argv);
	TestRegistry::getCurrentRegistry()->removePluginByName(checks.getName());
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
		return 1;
	}
#endif
	return result;
}
