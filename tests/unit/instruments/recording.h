// Values recorded from the firmware, kept in a text file for each test (recorded/), which the test checks what it reads
// against. Each line is a key, then ": ", then what was read for it; the lines are in the order the test reads them.
//
// A test calls check() for each thing it reads, then finish(), which fails showing each line that differs, each key
// read with no line and each line no longer read. With DELUGE_RECORD=1 set, finish() writes what was read to the file
// instead and passes: re-record after a deliberate change, and the file's diff shows which values it changed.
#pragma once
#include "CppUTest/TestHarness.h"
#include <cstdint>
#include <cstdlib>
#include <format>
#include <fstream>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#ifndef RECORDED_DIR
#error "RECORDED_DIR must name the directory of the recorded files"
#endif

class Recording {
public:
	explicit Recording(std::string_view file) : file_(file), path_(std::format("{}/{}", RECORDED_DIR, file)) {
		char const* record = std::getenv("DELUGE_RECORD"); // NOLINT(concurrency-mt-unsafe): the tests run one thread
		recording_ = record != nullptr && !std::string_view(record).empty() && std::string_view(record) != "0";
		std::ifstream in(path_);
		found_ = in.is_open();
		for (std::string line; std::getline(in, line);) {
			if (line.empty() || line.starts_with('#')) {
				continue;
			}
			const size_t split = line.find(": ");
			const std::string key = line.substr(0, split);
			recorded_.emplace(key, split == std::string::npos ? std::string{} : line.substr(split + 2));
			recorded_order_.push_back(key);
		}
	}

	// What was read for a key, as text.
	void check(std::string const& key, std::string value) {
		CHECK_TEXT(!key.contains(": "), ("a key can't hold \": \": " + key).c_str());
		CHECK_TEXT(read_keys_.insert(key).second, ("two things are recorded as " + key).c_str());
		read_.emplace_back(key, std::move(value));
	}
	// What was read for a key, as numbers.
	void check(std::string const& key, std::span<const int64_t> values) {
		std::string text;
		for (int64_t value : values) {
			text += text.empty() ? std::format("{}", value) : std::format(" {}", value);
		}
		check(key, std::move(text));
	}

	// Fails if what was read differs from the file, or, recording, writes it to the file.
	void finish() {
		if (recording_) {
			write();
			return;
		}
		if (!found_) {
			FAIL(std::format("no recording at {}: run the test with DELUGE_RECORD=1", path_).c_str());
		}
		std::string shown;
		for (auto const& [key, value] : read_) {
			auto line = recorded_.find(key);
			if (line != recorded_.end() && line->second == value) {
				continue;
			}
			if (line != recorded_.end()) {
				shown += std::format("- {}: {}\n", key, line->second);
			}
			shown += std::format("+ {}: {}\n", key, value);
		}
		for (std::string const& key : recorded_order_) {
			if (!read_keys_.contains(key)) {
				shown += std::format("- {}: {}\n", key, recorded_.at(key));
			}
		}
		if (!shown.empty()) {
			FAIL(std::format("read otherwise than {} (- recorded, + read; re-record a deliberate change with "
			                 "DELUGE_RECORD=1):\n{}",
			                 file_, shown)
			         .c_str());
		}
	}

private:
	void write() const {
		std::ofstream out(path_, std::ios::trunc);
		CHECK_TEXT(out.is_open(), ("can't write " + path_).c_str());
		UtestShell* test = UtestShell::getCurrent();
		out << std::format("# Recorded by TEST({}, {}). After a deliberate change, re-record with DELUGE_RECORD=1.\n",
		                   test->getGroup().asCharString(), test->getName().asCharString());
		for (auto const& [key, value] : read_) {
			out << key << ": " << value << '\n';
		}
	}

	std::string file_;
	std::string path_;
	bool recording_ = false;
	bool found_ = false;
	std::unordered_map<std::string, std::string> recorded_;
	std::vector<std::string> recorded_order_;
	std::vector<std::pair<std::string, std::string>> read_;
	std::set<std::string> read_keys_;
};
