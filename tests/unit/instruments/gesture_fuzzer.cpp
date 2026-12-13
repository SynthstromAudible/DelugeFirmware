// The gesture tests' sequences (gesture_tests.cpp), with libFuzzer making the choices a seed's random numbers make:
// which scenario and setup, which gesture, and each gesture's arguments. libFuzzer keeps the inputs that reach code no
// input reached before, measured by the edges between the firmware's basic blocks, and mutates them, so it works its
// way into what random sequences rarely reach. Anything that fails a gesture test fails an input, and stops the
// fuzzer with the input saved: a check, a freeze (FREEZE_WITH_ERROR()), a crash, or unbuilt firmware reached.
//
// Built only with DELUGE_FUZZ, by clang (FUZZING.md). Each byte of an input is one choice, so libFuzzer's mutations
// change one choice, insert one or remove one; an input ends when its bytes do. DELUGE_GESTURES_DUMP names a file an
// input's sequence is written to as a gesture file, which gestures.py replays and shrinks.
#include "CppUTest/TestFailure.h"
#include "CppUTest/TestHarness.h"
#include "CppUTest/TestOutput.h"
#include "CppUTest/TestRegistry.h"
#include "CppUTest/TestResult.h"
#include "firmware_host.h"
#include "gestures.h"
#include "leak_checks.h"
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdlib.h> // on_exit()

namespace {

// The input being run.
const uint8_t* input = nullptr;
size_t input_size = 0;

// The most gestures an input makes, however long it is.
constexpr uint32_t kMostGestures = 400;

// Prints what fails, and nothing else: libFuzzer's own lines stay readable.
class FailuresOnly final : public TestOutput {
public:
	void printBuffer(const char* /*text*/) override {}
	void printFailure(const TestFailure& failure) override {
		std::fprintf(stderr, "%s:%zu: %s\n", failure.getFileName().asCharString(), failure.getFailureLineNumber(),
		             failure.getMessage().asCharString());
	}
	void flush() override {}
};

} // namespace

TEST_GROUP(GestureFuzzer){};

// One input's sequence. It's a test so that what fails it fails as in the gesture tests.
TEST(GestureFuzzer, OneInput) {
	size_t next = 0;
	gestures::Pick pick([&](uint32_t n) -> uint32_t {
		if (n <= 1) {
			return 0;
		}
		uint32_t choice = 0;
		// One byte a choice, two where there are more than 256 to choose from; 0 once the input has run out.
		for (uint32_t span = n - 1; span != 0 && next < input_size; span >>= 8) {
			choice = (choice << 8) | input[next++];
		}
		return choice % n;
	});
	std::ofstream dump;
	if (const char* path = gestures::options().dump; path != nullptr) {
		dump.open(path);
	}
	gestures::runSequence(
	    pick, kMostGestures, [&] { return next < input_size; },
	    [&](const std::string& line) {
		    if (dump.is_open()) {
			    dump << line << '\n' << std::flush;
		    }
	    });
}

extern "C" int LLVMFuzzerInitialize(int* /*argc*/, char*** /*argv*/) {
	firmware_host::startAsTheFirmwareDoes();
	// libFuzzer leaves by exit(), which would destroy the firmware's global objects
	// (exitWithoutDestroyingTheFirmware()). Registered after they're made, this runs before their destructors, and
	// keeps libFuzzer's exit status.
	on_exit([](int status, void* /*unused*/) { firmware_host::exitWithoutDestroyingTheFirmware(status); }, nullptr);
	static firmware_host::LeakChecks leaks;
	TestRegistry::getCurrentRegistry()->installPlugin(&leaks);
	static TestFilter group("GestureFuzzer");
	group.strictMatching();
	TestRegistry::getCurrentRegistry()->setGroupFilters(&group);
	return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
	input = data;
	input_size = size;
	FailuresOnly output;
	TestResult result(output);
	TestRegistry::getCurrentRegistry()->runAllTests(result);
	if (result.getFailureCount() != 0) {
		std::abort();
	}
	return 0;
}
