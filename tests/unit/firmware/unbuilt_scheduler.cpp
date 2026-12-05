// The firmware's task scheduler (OSLikeStuff/task_scheduler), which the instrument tests don't build: they run the
// firmware's code directly, not as tasks. Each function has the firmware's signature and fails the test which calls
// it (unbuilt.h).
#include "OSLikeStuff/scheduler_api.h"
#include "unbuilt.h"

extern "C" {
void ignoreForStats() {
	unbuiltFirmware();
}
uint32_t getSystemTicks() {
	unbuiltFirmware();
}
double getSystemTime() {
	unbuiltFirmware();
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
