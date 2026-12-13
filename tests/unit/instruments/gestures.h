// The engine of the gesture tests (GESTURE_TESTS.md): sequences of the gestures a user makes, each a line of text,
// generated from a seed or replayed from a file, with checks after every gesture. It knows nothing of any view:
//
// - A view's gestures (ViewGestures) are made only while the view shows, so that a sequence, and a shrunk one, keeps to
//   what a user could do. Gestures of no view (transport, undo, the buttons which change view) are made in any.
// - A scenario builds the world a sequence starts from, from the sequence's first line ("setup NAME ARGS"), and adds
//   the gestures and checks it needs (gesture_tests.cpp, Scenario).
// - A check (Check) says what's wrong after a gesture, if anything, which fails the test.
//
// A freeze (FREEZE_WITH_ERROR()) fails the test which reaches it and ends the run (../firmware/host_services.cpp), so
// gestures.py runs searches in processes of their own.
#pragma once
#include "CppUTest/TestHarness.h"
#include "gui/ui/ui.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <random>
#include <string>
#include <vector>

namespace gestures {

inline uint32_t fromEnvironment(const char* name, uint32_t fallback) {
	const char* value = std::getenv(name);
	return value != nullptr ? static_cast<uint32_t>(std::strtoul(value, nullptr, 10)) : fallback;
}

// The options, from the environment (GESTURE_TESTS.md, "Options").
struct Options {
	// The first seed, how many seeds, and the gestures each sequence has. The default seeds all pass, as CI runs them.
	uint32_t seed = fromEnvironment("DELUGE_GESTURES_SEED", 1);
	uint32_t count = fromEnvironment("DELUGE_GESTURES_COUNT", 200);
	uint32_t steps = fromEnvironment("DELUGE_GESTURES_STEPS", 150);
	// Playback between gestures while playing, in ticks. A person's gestures come tens of milliseconds apart, more than
	// a tick at any tempo, so what's found with the default is within a person's reach; 0 makes them back to back, as
	// no person can, finding races within a tick.
	uint32_t gap_ticks = fromEnvironment("DELUGE_GESTURES_GAP_TICKS", 2);
	// Whether to make the checks after each gesture; 0 looks only for what stops the run, a freeze or a crash.
	bool check = fromEnvironment("DELUGE_GESTURES_CHECK", 1) != 0;
	// 1 prints each gesture as it's made; 2 also the state before it.
	uint32_t trace = fromEnvironment("DELUGE_GESTURES_TRACE", 0);
	// A file each sequence is written to as it's made, and one to replay instead of generating sequences.
	const char* dump = std::getenv("DELUGE_GESTURES_DUMP");
	const char* replay = std::getenv("DELUGE_GESTURES_REPLAY");
	// A search names each seed as it starts, so a freeze, which ends the run, can be traced to its seed.
	bool searching = std::getenv("DELUGE_GESTURES_COUNT") != nullptr;
};
inline const Options& options() {
	static const Options read;
	return read;
}

// A gesture's arguments, as its line has them after its name.
using Args = std::array<int32_t, 4>;

// The choices a sequence is made from: a seed's random numbers, or a fuzzer's input (fuzz/gesture_fuzzer.cpp).
class Pick {
public:
	explicit Pick(std::mt19937& rng) : below_([&rng](uint32_t n) { return rng() % n; }) {}
	// From a source of choices: given n, one of 0 to n - 1.
	explicit Pick(std::function<uint32_t(uint32_t)> below) : below_(std::move(below)) {}
	// 0 to n - 1.
	int32_t below(int32_t n) { return static_cast<int32_t>(below_(static_cast<uint32_t>(n))); }
	// lowest to highest, both included.
	int32_t between(int32_t lowest, int32_t highest) { return lowest + below(highest - lowest + 1); }
	// -1 or 1: a detent either way.
	int32_t direction() { return below(2) != 0 ? 1 : -1; }

private:
	std::function<uint32_t(uint32_t)> below_;
};

// One gesture: its name and arguments, as a line has them, how often it's chosen among the gestures which can be made,
// how its arguments are chosen, and how it's made. choose returns false when the gesture can't be made now, e.g.
// doubling a clip at its longest, and the line is then "noop". A weight of 0 makes it only when replayed.
struct Gesture {
	std::string name;
	// How many arguments its line has, up to four.
	int32_t arity = 0;
	int32_t weight = 1;
	std::function<bool(Pick&, Args&)> choose = [](Pick&, Args&) { return true; };
	std::function<void(const Args&)> make;
};

// The gestures of one view, made only while it shows.
struct ViewGestures {
	std::string name;
	std::function<bool()> showing;
	std::vector<Gesture> gestures;
};

// What's wrong after a gesture, empty if nothing.
struct Check {
	std::string name;
	std::function<std::string()> wrong;
};

// A sequence's gestures and checks, which a scenario adds, generating and making its lines.
class Sequence {
public:
	void addView(ViewGestures view) { views_.push_back(std::move(view)); }
	// Gestures made in any view.
	void addAnywhere(Gesture gesture) { anywhere_.push_back(std::move(gesture)); }
	void addCheck(Check check) { checks_.push_back(std::move(check)); }
	// Done after every line, given the gesture's name, before the checks: e.g. the time a person takes before the next.
	void addAfterEach(std::function<void(const std::string&)> after) { after_each_.push_back(std::move(after)); }
	// The state before a gesture, for a trace.
	void setState(std::function<std::string()> state) { state_ = std::move(state); }

	// The next gesture's line, chosen among the showing view's and those of any view.
	std::string generate(std::mt19937& rng) {
		Pick pick(rng);
		return generate(pick);
	}
	std::string generate(Pick& pick) {
		std::vector<const Gesture*> choices;
		int32_t total = 0;
		auto offer = [&](const std::vector<Gesture>& gestures) {
			for (const Gesture& gesture : gestures) {
				if (gesture.weight > 0) {
					choices.push_back(&gesture);
					total += gesture.weight;
				}
			}
		};
		if (const ViewGestures* view = showing()) {
			offer(view->gestures);
		}
		offer(anywhere_);
		if (total == 0) {
			return "noop";
		}
		int32_t chosen = pick.below(total);
		const Gesture* gesture = choices.front();
		for (const Gesture* candidate : choices) {
			if (chosen < candidate->weight) {
				gesture = candidate;
				break;
			}
			chosen -= candidate->weight;
		}
		Args args{};
		if (!gesture->choose(pick, args)) {
			return "noop";
		}
		std::string line = gesture->name;
		for (int32_t i = 0; i < gesture->arity; ++i) {
			line += " " + std::to_string(args.at(i));
		}
		return line;
	}

	// Makes a line's gesture, if its view shows, then what's done after each, then the checks.
	void perform(const std::string& line) {
		std::array<char, 48> name{};
		Args args{};
		std::sscanf(line.c_str(), "%47s %d %d %d %d", name.data(), &args[0], &args[1], &args[2], &args[3]);
		const Gesture* gesture = find(name.data());
		if (gesture != nullptr) {
			if (options().trace >= 2 && state_) {
				std::fputs(state_().c_str(), stderr);
			}
			if (options().trace >= 1) {
				std::fputs((line + "\n").c_str(), stderr);
			}
			gesture->make(args);
		}
		for (auto& after : after_each_) {
			after(name.data());
		}
		if (!options().check) {
			return;
		}
		for (const Check& check : checks_) {
			const std::string wrong = check.wrong();
			if (!wrong.empty()) {
				FAIL((check.name + " after " + line + ": " + wrong).c_str());
			}
		}
	}

private:
	[[nodiscard]] const ViewGestures* showing() const {
		for (const ViewGestures& view : views_) {
			if (view.showing()) {
				return &view;
			}
		}
		return nullptr;
	}
	// The gesture a line names, if it can be made now: of any view, or of the view showing.
	[[nodiscard]] const Gesture* find(const std::string& name) const {
		for (const Gesture& gesture : anywhere_) {
			if (gesture.name == name) {
				return &gesture;
			}
		}
		const ViewGestures* view = showing();
		if (view == nullptr) {
			return nullptr;
		}
		for (const Gesture& gesture : view->gestures) {
			if (gesture.name == name) {
				return &gesture;
			}
		}
		return nullptr;
	}

	std::vector<ViewGestures> views_;
	std::vector<Gesture> anywhere_;
	std::vector<Check> checks_;
	std::vector<std::function<void(const std::string&)>> after_each_;
	std::function<std::string()> state_;
};

// Runs one sequence: its scenario's setup and up to steps gestures, each chosen by pick, making each and its checks as
// the gesture tests do (gesture_tests.cpp). keep_going is asked before each gesture, e.g. whether a fuzzer's input has
// choices left. Each line made is given to record, if any: a fuzzer's input is replayed as the lines it made.
void runSequence(Pick& pick, uint32_t steps, const std::function<bool()>& keep_going,
                 const std::function<void(const std::string&)>& record = {});

} // namespace gestures
