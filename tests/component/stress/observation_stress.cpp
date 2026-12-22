// ThreadSanitizer stress harness for deluge::base::concurrency::Observation -- the newest-wins triple buffer the
// render reports sampled state up through.
//
// [audio] publishes {seq, seq ^ magic, a filler} in a tight loop; [task] takes and reads as fast as it can. Every
// value [task] sees must be whole (its check word matches its sequence: a torn read, or a buffer the writer is
// overwriting, breaks it), and the sequence must never go backwards (a stale buffer handed back as new). TSan reports
// any unordered access to a buffer; the invariant checks catch a wrong handoff even where TSan's run happens not to.
//
// Built and run in the ThreadSanitizer tree (tests/trees/tsan) beside the other stress binaries.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

import deluge.base.concurrency.observation;

namespace {

constexpr std::uint64_t kMagic = 0xA5A5'0B5E'4A7E'D00DULL;

struct Sample {
	std::uint64_t seq = 0;
	std::uint64_t check = kMagic; // seq ^ kMagic
	std::uint64_t filler[6] = {}; // wide enough that a torn copy is possible were the handoff wrong
};

} // namespace

int main() {
	deluge::base::concurrency::Observation<Sample> slot;
	std::atomic<bool> stop{false};

	std::thread audio([&] {
		std::uint64_t seq = 0;
		while (!stop.load(std::memory_order_relaxed)) {
			++seq;
			Sample s{.seq = seq, .check = seq ^ kMagic, .filler = {}};
			for (std::uint64_t& w : s.filler) {
				w = seq;
			}
			slot.publish(s);
		}
	});

	const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
	std::uint64_t last = 0;
	std::uint64_t taken = 0;
	int failures = 0;
	while (std::chrono::steady_clock::now() < end && failures == 0) {
		const auto got = (taken & 1) == 0 ? slot.take_new() : std::optional<Sample>{slot.latest()};
		if (!got) {
			continue;
		}
		const Sample& s = *got;
		bool whole = s.check == (s.seq ^ kMagic);
		for (const std::uint64_t w : s.filler) {
			whole = whole && w == s.seq;
		}
		if (!whole) {
			std::fprintf(stderr, "torn read: seq %llu\n", static_cast<unsigned long long>(s.seq));
			failures++;
		}
		if (s.seq < last) {
			std::fprintf(stderr, "went backwards: %llu after %llu\n", static_cast<unsigned long long>(s.seq),
			             static_cast<unsigned long long>(last));
			failures++;
		}
		last = s.seq;
		taken++;
	}
	stop.store(true, std::memory_order_relaxed);
	audio.join();

	if (taken == 0) {
		std::fprintf(stderr, "never took a value\n");
		return 1;
	}
	std::printf("observation_stress: %llu values taken, last seq %llu, %u publishes counted\n",
	            static_cast<unsigned long long>(taken), static_cast<unsigned long long>(last), slot.sequence());
	return failures == 0 ? 0 : 1;
}
