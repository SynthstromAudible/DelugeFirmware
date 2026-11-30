#include "CppUTest/CommandLineTestRunner.h"
#include "CppUTest/TestFailure.h"
#include "CppUTest/TestHarness.h"
#include "CppUTest/TestPlugin.h"
#include "CppUTest/TestRegistry.h"
#include "CppUTest/TestResult.h"
#include "mocks/memory.h"
#include "processing/engines/audio_engine.h"
#include <cstdio>
#include <cstdlib>

// A test destroys the song it makes, and with it the song's clips and instruments. Whatever the firmware has
// allocated which a test began without is then a leak. Counted, not released: the firmware's global objects keep
// allocations of their own.
class LeakChecks final : public TestPlugin {
public:
	LeakChecks() : TestPlugin("Instrument leak checks") {}
	void preTestAction(UtestShell& /*test*/, TestResult& /*result*/) override {
		before_ = parameter_test::liveAllocations();
	}
	void postTestAction(UtestShell& test, TestResult& result) override {
		// Every sound a test made has left the audio engine's list of them (Sound's constructor and destructor).
		// The list keeps its storage once it has had a sound, which isn't the test's to free: release it.
		result.countCheck();
		if (!AudioEngine::sounds.empty()) {
			result.addFailure(TestFailure(&test, __FILE__, __LINE__,
			                              SimpleString("Sounds left in the audio engine's list: ")
			                                  + StringFrom(static_cast<long>(AudioEngine::sounds.size()))));
		}
		decltype(AudioEngine::sounds)().swap(AudioEngine::sounds);
		size_t after = parameter_test::liveAllocations();
		result.countCheck();
		if (after != before_) {
			result.addFailure(TestFailure(&test, __FILE__, __LINE__,
			                              SimpleString("Firmware allocations left by the test: ")
			                                  + StringFrom(static_cast<long>(after) - static_cast<long>(before_))));
		}
	}

private:
	size_t before_ = 0;
};

int main(int argc, char** argv) {
	LeakChecks leaks;
	TestRegistry::getCurrentRegistry()->installPlugin(&leaks);
	int result = CommandLineTestRunner::RunAllTests(argc, argv);
	TestRegistry::getCurrentRegistry()->removePluginByName(leaks.getName());
	// The firmware never exits, so its global objects are never destroyed on the device, and some of their
	// destructors reach the SD card, which isn't built. Leave without running them.
	std::fflush(nullptr);
	std::_Exit(result);
}
