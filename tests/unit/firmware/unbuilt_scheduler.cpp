// The firmware's task scheduler (OSLikeStuff/task_scheduler), which the instrument tests don't build: they run the
// firmware's code directly, not as tasks. Each function has the firmware's signature and fails the test which calls
// it (unbuilt.h), except the clock, and scheduling a task to run once while a test collects those (OnceTasks).
#include "OSLikeStuff/scheduler_api.h"
#include "firmware_host.h"
#include "unbuilt.h"
#include <utility>

namespace {
firmware_host::OnceTasks* collecting = nullptr;
} // namespace

firmware_host::OnceTasks::OnceTasks() {
	collecting = this;
}
firmware_host::OnceTasks::~OnceTasks() {
	collecting = nullptr;
}
size_t firmware_host::OnceTasks::run() {
	const std::vector<TaskHandle> scheduled = std::exchange(tasks_, {});
	for (TaskHandle task : scheduled) {
		task();
	}
	return scheduled.size();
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
int8_t addOnceTask(TaskHandle task, uint8_t /*priority*/, double /*timeToWait*/, const char* /*name*/,
                   ResourceID /*resources*/) {
	if (collecting == nullptr) {
		unbuiltFirmware();
	}
	collecting->add(task);
	return 0;
}
void runTask(TaskID /*id*/) {
	unbuiltFirmware();
}
void yield(RunCondition /*until*/) {
	unbuiltFirmware();
}
bool yieldWithTimeout(RunCondition /*until*/, double /*timeout*/) {
	unbuiltFirmware();
}
}
