#include "project/capture_stores.h"
#include "project/captured_versions.h"

#include <cppspec.hpp>

import std;
import deluge.project.change_feed;

using deluge::project::CapturedVersions;
using deluge::project::Cause;
using deluge::project::Change;
using deluge::project::ChangeFeed;
using deluge::project::DrumRecords;
using deluge::project::MappingRecords;
using deluge::project::OutputRecords;
using deluge::project::ParamLaneRecords;

namespace {

/// @return Changes holding one pair of output 1, and nothing else.
CapturedVersions output_pairs() {
	CapturedVersions pairs;
	pairs.of<OutputRecords>().push_back({.key = 1, .before = {}, .after = {}});
	return pairs;
}

} // namespace

// clang-format off
describe change_feed("a change feed delivering a write's record changes", ${
	it("calls a store's follower with the change", _ {
		ChangeFeed feed;
		std::size_t seen = 0;
		Cause cause = Cause::Write;
		auto follower = [&](const Change& change) {
			seen = change.pairs().of<OutputRecords>().size();
			cause = change.cause();
		};
		feed.follow<OutputRecords>(follower);
		const CapturedVersions pairs = output_pairs();
		feed.deliver(Change{pairs, Cause::Restore});
		expect(std::pair{seen, std::to_underlying(cause)}).to_equal(std::pair{std::size_t{1}, std::to_underlying(Cause::Restore)});
	});

	it("calls the followers in store order", _ {
		ChangeFeed feed;
		std::vector<std::string> calls;
		auto mappings = [&](const Change&) { calls.emplace_back("mappings"); };
		auto outputs = [&](const Change&) { calls.emplace_back("outputs"); };
		auto lanes = [&](const Change&) { calls.emplace_back("lanes"); };
		feed.follow<MappingRecords>(mappings);
		feed.follow<OutputRecords>(outputs);
		feed.follow<ParamLaneRecords>(lanes);
		CapturedVersions pairs = output_pairs();
		pairs.of<ParamLaneRecords>().push_back({});
		pairs.of<MappingRecords>().push_back({});
		feed.deliver(Change{pairs, Cause::Write});
		expect(calls).to_equal(std::vector<std::string>{"outputs", "lanes", "mappings"});
	});

	it("skips a store with no pairs", _ {
		ChangeFeed feed;
		int32_t calls = 0;
		auto drums = [&](const Change&) { calls++; };
		feed.follow<DrumRecords>(drums);
		const CapturedVersions pairs = output_pairs();
		feed.deliver(Change{pairs, Cause::Write});
		expect(calls).to_equal(0);
	});

	it("skips a store with no follower", _ {
		const ChangeFeed feed;
		CapturedVersions pairs;
		pairs.of<DrumRecords>().push_back({.key = 4, .before = {}, .after = {}});
		feed.deliver(Change{pairs, Cause::Restore});
		expect(pairs.of<DrumRecords>().size()).to_equal(std::size_t{1});
	});

	it("delivers each change once", _ {
		ChangeFeed feed;
		int32_t calls = 0;
		auto outputs = [&](const Change&) { calls++; };
		feed.follow<OutputRecords>(outputs);
		const CapturedVersions pairs = output_pairs();
		feed.deliver(Change{pairs, Cause::Write});
		feed.deliver(Change{pairs, Cause::Restore});
		expect(calls).to_equal(2);
	});
});
// clang-format on

CPPSPEC_SPEC(change_feed)
