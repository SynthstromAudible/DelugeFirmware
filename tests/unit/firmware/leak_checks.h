// The check the tests built on the firmware run around each test, and how their runners start and leave.
#pragma once
#include "CppUTest/TestFailure.h"
#include "CppUTest/TestPlugin.h"
#include "CppUTest/TestResult.h"
#include "gui/ui/menus.h"
#include "gui/ui/qwerty_ui.h"
#include "mocks/memory.h"
#include "processing/engines/audio_engine.h"
#include <cstdio>
#include <cstdlib>

namespace firmware_host {
// A test destroys the song it makes, and with it the song's clips and instruments. Whatever the firmware has
// allocated which a test began without is then a leak. Counted, not released: the firmware's global objects keep
// allocations of their own. Each test starts with the allocator failing nothing (parameter_test::resetAllocator()).
class LeakChecks final : public TestPlugin {
public:
	LeakChecks() : TestPlugin("Firmware leak checks") {}
	void preTestAction(UtestShell& /*test*/, TestResult& /*result*/) override {
		parameter_test::resetAllocator();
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
		// The patch cable menu keeps its list of cables' names once it has shown them, cleared but not freed as the
		// sound editor exits (SoundEditor::exitCompletely()), and the rename screens keep the last text typed until
		// the next is begun (QwertyUI::enteredText): release them too.
		decltype(deluge::gui::patchCablesMenu.options)().swap(deluge::gui::patchCablesMenu.options);
		deluge::gui::QwertyUI::enteredText.clear();
		parameter_test::resetAllocator();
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

// Sets what the firmware's start-up sets before anything runs (deluge.cpp, which isn't built), for a runner to call
// first: each parameter's range and neutral value, which the patcher renders from, a device's settings as blank flash
// leaves them (FlashStorage::readSettings()), and the community features' defaults. It also makes what the firmware
// makes once, on first use, and keeps: the DX7 engine.
void startAsTheFirmwareDoes();

// The firmware never exits, so its global objects are never destroyed on the device, and some of their destructors
// reach the SD card, which isn't built. A runner leaves without running them.
[[noreturn]] inline void exitWithoutDestroyingTheFirmware(int result) {
	std::fflush(nullptr);
	std::_Exit(result);
}
} // namespace firmware_host
