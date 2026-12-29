#include "base/notify/dirty_set.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::base::notify;

// clang-format off
describe dirty_set("notify::DirtySet", $ {
	it("starts empty and drains to empty", _ {
		DirtySet s;
		expect(s.any()).to_be_false();
		s.raise(Dirty::Oled);
		expect(s.has(Dirty::Oled)).to_be_true();
		DirtySet got = s.drain();
		expect(got.has(Dirty::Oled)).to_be_true();
		expect(s.any()).to_be_false();
		expect(s.drain().any()).to_be_false();
	});

	it("gives each consumer its own copy of a raise", _ {
		DirtySet s;
		s.raise(Dirty::Oled);
		s.raise_clip(Dirty::ClipContent, 3);
		expect(s.pending(DirtyConsumer::Shell)).to_be_true();
		const DirtySet legacy = s.drain(DirtyConsumer::Legacy);
		expect(legacy.has(Dirty::Oled)).to_be_true();
		expect(s.pending(DirtyConsumer::Legacy)).to_be_false();
		expect(s.pending(DirtyConsumer::Shell)).to_be_true(); // the legacy drain took only its own
		const DirtySet shell = s.drain(DirtyConsumer::Shell);
		expect(shell.has(Dirty::Oled)).to_be_true();
		expect(shell.clips(Dirty::ClipContent).test(3)).to_be_true();
		expect(s.pending(DirtyConsumer::Shell)).to_be_false();
		expect(s.any()).to_be_false();
	});

	it("drains every consumer at once when asked for no one", _ {
		DirtySet s;
		s.raise(Dirty::Oled);
		(void)s.drain(DirtyConsumer::Legacy);
		s.raise(Dirty::GridMain);
		const DirtySet all = s.drain();
		expect(all.has(Dirty::Oled)).to_be_true();     // the shell's copy
		expect(all.has(Dirty::GridMain)).to_be_true();
		expect(s.pending(DirtyConsumer::Shell)).to_be_false();
		expect(s.pending(DirtyConsumer::Legacy)).to_be_false();
	});

	it("takes one plain fact from one consumer and leaves the rest", _ {
		DirtySet s;
		s.raise(Dirty::GridMain);
		s.raise(Dirty::Oled);
		expect(s.take_one(DirtyConsumer::Shell, Dirty::GridMain)).to_be_true();
		expect(s.take_one(DirtyConsumer::Shell, Dirty::GridMain)).to_be_false(); // taken once
		expect(s.pending_bits(DirtyConsumer::Shell)).to_equal(1u << std::to_underlying(Dirty::Oled));
		expect(s.drain(DirtyConsumer::Legacy).has(Dirty::GridMain)).to_be_true(); // the other consumer's copy stays
	});

	it("takes no clip fact one at a time, whose clip bits go with it", _ {
		DirtySet s;
		s.raise_clip(Dirty::ClipContent, 3);
		expect(s.take_one(DirtyConsumer::Shell, Dirty::ClipContent)).to_be_false();
		expect(s.drain(DirtyConsumer::Shell).clips(Dirty::ClipContent).test(3)).to_be_true();
	});

	it("carries clip bits for ClipContent and NoteRows only", _ {
		DirtySet s;
		s.raise_clip(Dirty::ClipContent, 3);
		s.raise_clip(Dirty::NoteRows, 200);
		s.raise_clip(Dirty::ClipContent, 999);            // out of range: coarse bit only
		DirtySet got = s.drain();
		expect(got.has(Dirty::ClipContent)).to_be_true();
		expect(got.clips(Dirty::ClipContent).test(3)).to_be_true();
		expect(got.clips(Dirty::ClipContent).test(4)).to_be_false();
		expect(got.clips(Dirty::NoteRows).test(200)).to_be_true();
		expect(got.clips(Dirty::ClipContent).test(255)).to_be_false();
	});

	it("does not lose a raise that races a drain", _ {
		DirtySet s;
		std::atomic<bool> stop{false};
		std::atomic<bool> raised{false};
		std::thread raiser([&] {
			while (!stop) {
				s.raise(Dirty::PlaybackState);
				s.raise_clip(Dirty::ClipContent, 7);
				raised = true;
			}
		});
		// The drains start once the raiser has raised, and run until both raises have been seen as well as for a minimum
		// count, so a raiser the scheduler starts late is waited for; the deadline turns one that never runs into a
		// failure with a message.
		constexpr int kMinDrains = 20000;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
		bool timed_out = false;
		int seen = 0;
		int seen_clip_flag = 0;
		for (int drains = 0; drains < kMinDrains || seen == 0 || seen_clip_flag == 0;) {
			if (std::chrono::steady_clock::now() >= deadline) {
				timed_out = true;
				break;
			}
			if (!raised) {
				std::this_thread::yield();
				continue;
			}
			drains++;
			DirtySet got = s.drain();
			if (got.has(Dirty::PlaybackState)) seen++;
			// A clip word can never be observed without its coarse flag: drain() derives
			// ClipContent's bit from the words it just took, so this must hold for every
			// snapshot, not just on average. (The converse -- flag set, word not yet in this
			// snapshot -- is fine: that is the documented "unknown, assume all" case.)
			if (got.clips(Dirty::ClipContent).test(7)) {
				expect(got.has(Dirty::ClipContent)).to_be_true();
			}
			if (got.has(Dirty::ClipContent)) seen_clip_flag++;
		}
		stop = true;
		raiser.join();
		if (timed_out) {
			std::printf("dirty_set_spec: no raise was drained within 30 s (raiser started: %d, PlaybackState seen: %d, "
			            "ClipContent seen: %d)\n",
			            raised.load() ? 1 : 0, seen, seen_clip_flag);
		}
		expect(timed_out).to_be_false();
		expect(seen).to_be_greater_than(0);
		expect(seen_clip_flag).to_be_greater_than(0);
		// Every raise is either in some drained snapshot or still pending — never dropped.
		// (The property we can assert cheaply: after the raiser stops, one more drain is empty.)
		s.drain();
		expect(s.drain().any()).to_be_false();
	});
});

DELUGE_SPEC(dirty_set_spec, dirty_set)
