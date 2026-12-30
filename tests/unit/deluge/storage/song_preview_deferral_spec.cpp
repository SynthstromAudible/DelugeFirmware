/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "storage/deferred_load.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "support/test_paths.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {
/// A preview target: the song's path, and whether the decode lands in the scroll store. Only the two fields the
/// deferral machinery moves around matter here.
struct Target {
	std::string path;
	bool toStore;
};

/// Read a repository source file, by a path under the checkout (deluge::test::repo_root()).
std::string readSource(auto& self, const std::string& path) {
	std::FILE* f = std::fopen(path.c_str(), "rb");
	expect(f).not_().to_be_null(path);
	if (f == nullptr) {
		return {};
	}
	std::string text;
	char chunk[4096];
	while (const size_t got = std::fread(chunk, 1, sizeof(chunk), f)) {
		text.append(chunk, got);
	}
	std::fclose(f);
	return text;
}

int32_t countOf(const std::string& haystack, const char* needle) {
	int32_t count = 0;
	for (size_t at = haystack.find(needle); at != std::string::npos;
	     at = haystack.find(needle, at + std::strlen(needle))) {
		count++;
	}
	return count;
}

} // namespace

// clang-format off
describe song_preview_deferral_group("song preview deferral", ${
	/// A preview that defers is armed for the per-tick surface, and the surface re-asks. This drives only
	/// what the UI drives, so a re-ask that only a test harness's retry loop performs does not pass it.
	it("a deferred preview is re-asked by the tick surface", _ {
		deluge::storage::DeferredLoad<Target> load;
		const Target a{"SONGS/A.XML", true};
		expect(load.request(a)).to_be_true();
		const auto attempt = load.attempt();
		expect(load.is_current(attempt)).to_be_true();
		expect(load.complete(attempt, /*deferred=*/true).has_value()).to_be_false();

		const auto pending = load.take_pending();
		expect(pending.has_value()).to_be_true();
		if (!pending) {
			return;
		}
		expect(pending->path).to_equal(std::string{"SONGS/A.XML"});
	});

	/// Leaving the UI cancels: a result landing afterwards must not paint over whatever replaced it.
	it("a cancelled preview is not current and arms nothing", _ {
		deluge::storage::DeferredLoad<Target> load;
		expect(load.request(Target{"SONGS/A.XML", true})).to_be_true();
		const auto attempt = load.attempt();
		load.cancel();
		expect(load.is_current(attempt)).to_be_false();
		expect(load.complete(attempt, /*deferred=*/true).has_value()).to_be_false();
		expect(load.take_pending().has_value()).to_be_false();
	});

	/// The re-ask carries the ORIGINAL `toStore`, not a fresh guess at it.
	///
	/// `toStore` decides whether the decode lands in
	/// `PadLEDs::imageStore` (`origin/main:src/deluge/hid/led/pad_leds.h`) (behind a scroll-in that has not started
	/// yet) or straight into the live `PadLEDs::image` (`origin/main:src/deluge/hid/led/pad_leds.h`). The tick surface
	/// that re-asks knows nothing about the scroll the cursor move set up, so if the target did not carry the flag the
	/// re-drive would paint the live image while a scroll-in was still waiting on an unfilled store -- the
	/// first-two-columns-are-the-previous-song failure, arriving a few ticks later instead.
	it("a re-asked preview keeps the target it was dispatched with", _ {
		deluge::storage::DeferredLoad<Target> load;
		expect(load.request(Target{"SONGS/A.XML", /*toStore=*/false})).to_be_true();
		const auto attempt = load.attempt();
		expect(load.complete(attempt, /*deferred=*/true).has_value()).to_be_false();

		const auto pending = load.take_pending();
		expect(pending.has_value()).to_be_true();
		if (!pending) {
			return;
		}
		expect(pending->toStore).to_be_false();
	});

	/// A cursor move mid-deferral supersedes the deferral rather than joining it. Without this the
	/// browser would draw the song the cursor has LEFT once its prefix landed, then draw the current one
	/// -- visible as artwork that flashes the wrong song on a fast scroll.
	it("a newer target supersedes a deferred one", _ {
		deluge::storage::DeferredLoad<Target> load;
		expect(load.request(Target{"SONGS/A.XML", true})).to_be_true();
		const auto first = load.attempt();
		expect(load.complete(first, /*deferred=*/true).has_value()).to_be_false();

		// The cursor moves: request() drops the armed re-ask for A and makes B current.
		expect(load.request(Target{"SONGS/B.XML", true})).to_be_true();
		expect(load.pending()).to_be_false();

		const auto second = load.attempt();
		expect(second.target.path).to_equal(std::string{"SONGS/B.XML"});
		expect(load.complete(second, /*deferred=*/false).has_value()).to_be_false();
		expect(load.pending()).to_be_false();
	});

	// ── The preview port's request ──────────────────────────────────────────────

	/// Every new request drops what the one before it owed, because `request()` is the only door and it does both.
	///
	/// The invariant, stated: the song preview port (`HostSongPreview`, `ports/song_browser_ports.cpp`)
	/// holds one read and one answer, and `take()` hands the answer to whichever song the browser shows now. A request
	/// that left the previous answer, or the previous read's stall clock, behind would hand the browser the song the
	/// cursor has LEFT -- artwork that flashes the wrong song on a fast scroll -- or give up on the new read on the old
	/// one's clock. An empty path is the stop, and it must leave nothing being read.
	///
	/// **This is a source-text pin, and that is a deliberate trade rather than laziness.** The behavioural version needs
	/// the host port's translation unit, which names the display, the prefix channel and the scenes' bind layer, built
	/// into a binary that links none of them, for a property that is structural rather than dynamic. The behaviour is
	/// the song-preview-ab gate's (a newer request superseding an older one is its card-swap leg). What is pinned is
	/// exactly the structure the invariant rests on:
	///
	///   1. `request()` drops the held answer and restarts the stall clock, each once.
	///   2. Its empty-path arm stops the read before it returns.
	///   3. The answer is written in two places only, the failure and the finish, so nothing else can leave one for
	///      `take()` to hand out. A count, and therefore a tripwire: bump it deliberately; never lower it to make a run go
	///      green.
	it("every preview request drops what the one before it owed", _ {
		const std::string source =
		    readSource(self, (deluge::test::repo_root() / "src/deluge/ports/song_browser_ports.cpp").string());

		// 1. The request's body: from its signature to the first closing brace indented one tab (where an in-class
		//    member's body closes). It fails loudly rather than silently if the shape changes.
		const size_t body = source.find("void request(std::string_view path) override {");
		expect(body).not_().to_equal(std::string::npos);
		if (body == std::string::npos) {
			return;
		}
		const size_t bodyEnd = source.find("\n\t}", body);
		expect(bodyEnd).not_().to_equal(std::string::npos);
		if (bodyEnd == std::string::npos) {
			return;
		}
		const std::string requestBody = source.substr(body, bodyEnd - body);
		expect(countOf(requestBody, "result_.reset()")).to_equal(1);
		expect(countOf(requestBody, "wait_.reset()")).to_equal(1);

		// 2. The stop: an empty path clears the read in flight and returns.
		const size_t stop = requestBody.find("if (path_.empty()) {");
		expect(stop).not_().to_equal(std::string::npos);
		if (stop == std::string::npos) {
			return;
		}
		const std::string stopArm = requestBody.substr(stop, requestBody.find("return;", stop) - stop);
		expect(countOf(stopArm, "pending_ = false")).to_equal(1);

		// 3. Where an answer is written, as a tripwire. See this test's doc.
		expect(countOf(source, "result_ = ")).to_equal(2);
	});
});

DELUGE_SPEC(song_preview_deferral_spec, song_preview_deferral_group)
