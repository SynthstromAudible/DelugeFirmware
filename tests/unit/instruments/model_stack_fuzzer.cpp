// A parameter's automation, edited straight through its model stack, with libFuzzer choosing the parameter, the clip's
// length and each edit and its arguments (FUZZING.md). The model stack is the one the firmware builds for the
// parameter, as the automation editor asks for it; each edit is an AutoParam call with arguments in the range its
// callers give: a region the editor writes, a shift, a copy and a paste, a delete, an undo or a redo. After each, the
// parameter's nodes must run strictly up its loop. Without the UI's drawing in between, it runs edits far faster than
// the gesture fuzzer, so it digs deeper into the node code; what it finds should then be reached by gestures, as
// arguments in range don't make every state reachable.
//
// Built only with DELUGE_FUZZ, by clang. Each byte of an input is one choice; an input ends when its bytes do.
#include "CppUTest/TestFailure.h"
#include "CppUTest/TestHarness.h"
#include "CppUTest/TestOutput.h"
#include "CppUTest/TestRegistry.h"
#include "CppUTest/TestResult.h"
#include "automation_view.h"
#include "firmware_host.h"
#include "gui/views/automation_view.h"
#include "instruments.h"
#include "leak_checks.h"
#include "model/action/action_logger.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/copied_param_automation.h"
#include "modulation/params/param_manager.h"
#include <algorithm>
#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <stdlib.h> // on_exit()
#include <string>

namespace {

const uint8_t* input = nullptr;
size_t input_size = 0;
size_t next = 0;

// One of 0 to n - 1, from the input's next byte, or two where there are more than 256; 0 once it has run out.
int32_t below(int32_t n) {
	if (n <= 1) {
		return 0;
	}
	uint32_t choice = 0;
	for (uint32_t span = static_cast<uint32_t>(n) - 1; span != 0 && next < input_size; span >>= 8) {
		choice = (choice << 8) | input[next++];
	}
	return static_cast<int32_t>(choice % static_cast<uint32_t>(n));
}
int32_t between(int32_t lowest, int32_t highest) {
	return lowest + below(highest - lowest + 1);
}

constexpr int32_t kMostEdits = 200;

// The parameters edited, as the gesture tests' automation scenario has them (gesture_tests.cpp).
constexpr int32_t kLanes = 12;

class Lane {
public:
	// zoom is ticks to a pad: the grid's sixteen pads are a page of 16 * zoom.
	Lane(Instruments& world, int32_t lane, int32_t length, int32_t zoom) : world_(world), lane_(lane), zoom_(zoom) {
		auto drumRow = [&world] {
			world.kit->selectedDrum = world.drum;
			world.kit_clip->affectEntire = false;
			return world.kit_clip;
		};
		switch (lane) {
		case 0:
			editor_.emplace(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, length);
			break;
		case 1:
			editor_.emplace(world, world.synth_clip, params::Kind::PATCH_CABLE, lfoToPan(), length);
			break;
		case 2:
			editor_.emplace(world, drumRow(), params::Kind::PATCHED, params::LOCAL_LPF_FREQ, length);
			break;
		case 3:
			world.kit_clip->affectEntire = true;
			editor_.emplace(world, world.kit_clip, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ, length);
			break;
		case 4:
			editor_.emplace(world, world.addMidiClip(), params::Kind::MIDI, 74, length);
			break;
		case 5:
			arrangement_ = true;
			editor_.emplace(world, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ);
			break;
		case 6:
			editor_.emplace(world, world.audio_clip, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ,
			                length);
			break;
		case 7:
			editor_.emplace(world, world.synth_clip, params::Kind::PATCH_CABLE, envelopeToLfoToPan(), length);
			break;
		case 8:
			editor_.emplace(world, drumRow(), params::Kind::PATCH_CABLE, velocityToVolume(), length);
			break;
		case 9:
			editor_.emplace(world, world.synth_clip, params::Kind::EXPRESSION,
			                static_cast<int32_t>(Expression::X_PITCH_BEND), length);
			break;
		case 10:
			editor_.emplace(world, world.addCvClip(), params::Kind::EXPRESSION,
			                static_cast<int32_t>(Expression::Y_SLIDE_TIMBRE), length);
			break;
		default:
			editor_.emplace(world, drumRow(), params::Kind::PATCH_CABLE, lfoToVelocityToVolume(), length);
			break;
		}
		length_ = arrangement_ ? 192 : length;
	}
	~Lane() {
		if (copied_.nodes != nullptr) {
			delugeDealloc(copied_.nodes);
		}
		editor_.reset();
		world_.kit_clip->affectEntire = false;
	}
	Lane(const Lane&) = delete;
	Lane& operator=(const Lane&) = delete;
	Lane(Lane&&) = delete;
	Lane& operator=(Lane&&) = delete;

	// The parameter's model stack as the editor asks for it, creating its route or MIDI CC, as an edit does.
	ModelStackWithAutoParam* stack(std::array<char, MODEL_STACK_MAX_SIZE>& memory) const {
		if (arrangement_) {
			ModelStackWithThreeMainThings* song = currentSong->setupModelStackWithSongAsTimelineCounter(memory.data());
			return currentSong->getModelStackWithParam(song, currentSong->lastSelectedParamID);
		}
		ModelStackWithTimelineCounter* clip = currentSong->setupModelStackWithCurrentClip(memory.data());
		return automationView.getModelStackWithParamForClip(clip, getCurrentClip(),
		                                                    deluge::modulation::params::kNoParamID,
		                                                    deluge::modulation::params::Kind::NONE, true);
	}

	// One edit, chosen by the input, and its name.
	std::string edit() {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* param = stack(memory);
		if (param == nullptr || param->autoParam == nullptr) {
			return "no parameter";
		}
		AutoParam& automation = *param->autoParam;
		// A region: a pad's, cut at the loop's end as the editor cuts it, or any within the loop, as a long press's
		// ramp or a note's length gives.
		int32_t start = 0;
		int32_t width = 0;
		if (below(2) == 0) {
			start = below((length_ + zoom_ - 1) / zoom_) * zoom_;
			width = std::min(zoom_, length_ - start);
		}
		else {
			start = below(length_);
			width = 1 + below(length_ - start);
		}
		// A page the views copy from or paste onto: one which starts within the loop, as they paste only there.
		const int32_t page = 16 * zoom_;
		const int32_t page_start = below((length_ + page - 1) / page) * page;
		const bool route = param->paramCollection == param->paramManager->getPatchCableSetAllowJibberish();
		switch (below(9)) {
		case 0: {
			// A region the editor writes: a pad, a long press's ramp end, or pads selected.
			const int32_t value = param->paramCollection->knobPosToParamValue(between(-64, 64), param);
			Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED);
			if (action != nullptr) {
				action->recordParamChangeIfNotAlreadySnapshotted(param, false);
			}
			automation.setValueForRegion(start, width, value, param);
			actionLogger.closeAction(ActionType::NOTE_EDIT);
			return "write " + std::to_string(start) + " " + std::to_string(width);
		}
		case 1:
			automation.holdValueForRegion(start, width, param);
			return "hold " + std::to_string(start) + " " + std::to_string(width);
		case 2: {
			const int32_t amount = between(-(length_ - 1), length_ - 1);
			automation.shiftHorizontally(amount, length_);
			return "shift " + std::to_string(amount);
		}
		case 3:
			// As the views copy: the last copy is let go first
			// (AutomationEditorLayoutModControllable::copyAutomation()).
			if (copied_.nodes != nullptr) {
				delugeDealloc(copied_.nodes);
				copied_ = {};
			}
			automation.copy(page_start, page_start + page, &copied_, route, param);
			return "copy " + std::to_string(page_start) + " " + std::to_string(page_start + page);
		case 4: {
			if (copied_.nodes == nullptr) {
				return "paste nothing";
			}
			const int32_t end = page_start + page;
			Action* action = actionLogger.getNewAction(ActionType::AUTOMATION_PASTE, ActionAddition::NOT_ALLOWED);
			if (action != nullptr) {
				action->recordParamChangeIfNotAlreadySnapshotted(param, false);
			}
			automation.paste(page_start, end, static_cast<float>(page) / static_cast<float>(copied_.width), param,
			                 &copied_, route);
			actionLogger.closeAction(ActionType::AUTOMATION_PASTE);
			return "paste " + std::to_string(page_start) + " " + std::to_string(end);
		}
		case 5: {
			Action* action = actionLogger.getNewAction(ActionType::AUTOMATION_DELETE, ActionAddition::NOT_ALLOWED);
			automation.deleteAutomation(action, param);
			actionLogger.closeAction(ActionType::AUTOMATION_DELETE);
			return "delete";
		}
		case 6:
			// Only an MPE expression's nodes are deleted so, up to a note's next (NoteRow::clearMPEUpUntilNextNote()).
			if (lane_ != 9 && lane_ != 10) {
				return "delete region, not an expression";
			}
			automation.deleteNodesWithinRegion(param, start, width);
			return "delete region " + std::to_string(start) + " " + std::to_string(width);
		case 7:
			actionLogger.revert(BEFORE);
			return "undo";
		default:
			actionLogger.revert(AFTER);
			return "redo";
		}
	}

	// What's wrong with the parameter's nodes, if anything, and its values read at every position.
	[[nodiscard]] std::string wrong() const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* param = stack(memory);
		if (param == nullptr || param->autoParam == nullptr) {
			return "";
		}
		for (int32_t pos = 0; pos < length_; pos += 3) {
			param->autoParam->getValuePossiblyAtPos(pos, param);
		}
		// The arrangement doesn't loop, and writing its last step leaves a node at its end, so its nodes need only run
		// up it.
		return nodesMisplacedIn(*param->autoParam, arrangement_ ? INT32_MAX : length_);
	}

private:
	Instruments& world_;
	std::optional<ParamEditor> editor_;
	int32_t lane_ = 0;
	int32_t zoom_ = 12;
	bool arrangement_ = false;
	int32_t length_ = 192;
	CopiedParamAutomation copied_;
};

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

TEST_GROUP(ModelStackFuzzer){};

TEST(ModelStackFuzzer, OneInput) {
	next = 0;
	const std::array<int32_t, 5> lengths{96, 100, 192, 384, 36};
	const int32_t lane = below(kLanes);
	const int32_t length = lengths.at(below(lengths.size()));
	const std::array<int32_t, 6> zooms{3, 6, 12, 24, 48, 96};
	const int32_t zoom = zooms.at(below(zooms.size()));
	const bool trace = std::getenv("DELUGE_FUZZ_TRACE") != nullptr;
	if (trace) {
		std::fprintf(stderr, "lane %d length %d zoom %d\n", lane, length, zoom);
	}
	Instruments world;
	Lane edited(world, lane, length, zoom);
	for (int32_t i = 0; i < kMostEdits && next < input_size; ++i) {
		const std::string made = edited.edit();
		if (trace) {
			std::fprintf(stderr, "%s\n", made.c_str());
		}
		const std::string wrong = edited.wrong();
		if (!wrong.empty()) {
			FAIL(("automation nodes misplaced after " + made + ": " + wrong).c_str());
		}
	}
}

extern "C" int LLVMFuzzerInitialize(int* /*argc*/, char*** /*argv*/) {
	firmware_host::startAsTheFirmwareDoes();
	on_exit([](int status, void* /*unused*/) { firmware_host::exitWithoutDestroyingTheFirmware(status); }, nullptr);
	static firmware_host::LeakChecks leaks;
	TestRegistry::getCurrentRegistry()->installPlugin(&leaks);
	static TestFilter group("ModelStackFuzzer");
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
