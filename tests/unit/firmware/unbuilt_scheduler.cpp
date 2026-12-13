// The firmware's task scheduler (OSLikeStuff/task_scheduler), which the instrument tests don't build: they run the
// firmware's code directly, not as tasks. Each function has the firmware's signature and fails the test which calls
// it (unbuilt.h), except the clock, and a wait for input, which gives what the test queued (firmware_host.h).
#include "CppUTest/TestHarness.h"
#include "OSLikeStuff/scheduler_api.h"
#include "firmware_host.h"
#include "unbuilt.h"
#include <cstdlib>
#include <deque>
#include <functional>

namespace {
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::deque<std::function<void()>> input_while_waiting;
} // namespace

void firmware_host::giveWhileWaiting(std::function<void()> input) {
	input_while_waiting.push_back(std::move(input));
}
void firmware_host::clearInputWhileWaiting() {
	input_while_waiting.clear();
}

extern "C" {
void ignoreForStats() {
	unbuiltFirmware();
}
// The scheduler's clock, which doesn't run: time stands still, so, e.g., encoder acceleration takes each turn as a
// slow one, and the MIDI output, which times what it sends, sends at the same moment each time.
uint32_t getSystemTicks() {
	return 0;
}
double getSystemTime() {
	return 0;
}
void runTask(TaskID /*id*/) {
	unbuiltFirmware();
}
// The firmware waits for input, which the scheduler would handle meanwhile: the input the test queued is given until
// the wait ends.
void yield(RunCondition until) {
	while (!until()) {
		if (input_while_waiting.empty()) {
			FAIL("The firmware waits for input the test doesn't give (yield())");
			std::abort();
		}
		std::function<void()> input = std::move(input_while_waiting.front());
		input_while_waiting.pop_front();
		input();
	}
}
bool yieldWithTimeout(RunCondition /*until*/, double /*timeout*/) {
	unbuiltFirmware();
}
}
