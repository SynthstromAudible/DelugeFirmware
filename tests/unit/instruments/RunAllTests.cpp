#include "CppUTest/CommandLineTestRunner.h"
#include "CppUTest/TestRegistry.h"
#include "leak_checks.h"

int main(int argc, char** argv) {
	firmware_host::startAsTheFirmwareDoes();
	firmware_host::LeakChecks leaks;
	TestRegistry::getCurrentRegistry()->installPlugin(&leaks);
	int result = CommandLineTestRunner::RunAllTests(argc, argv);
	TestRegistry::getCurrentRegistry()->removePluginByName(leaks.getName());
	firmware_host::exitWithoutDestroyingTheFirmware(result);
}
