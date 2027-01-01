// ThreadSanitizer stress harness for AudioEngine::RecorderLists (processing/engines/recorder_lists.h): recorders built,
// attached, detached and freed by [task] while [audio] takes the requests at each block's top and feeds every recorder
// it has attached.
//
// [audio] models the render: each iteration is a block that takes the queued requests, works out each attached
// recorder's start from its own cursor (a counter only it writes), then feeds every recorder on its list, checking
// each is whole. [task] models the interaction tier: it keeps a few recorders alive, building one and asking for its
// attach, asking for the oldest's detach, and freeing each only once the render has let go of it, walking the roster
// as it goes. A freed recorder is poisoned first, so a free the render can still reach fails its check even on a run
// TSan does not catch.
//
// At the end every recorder built has been freed, every one the render attached had its start worked out by the
// render before it was fed, and the render fed and the roster walked often enough that the two overlapped.

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <thread>

#include "processing/engines/recorder_lists.h"

namespace {

constexpr std::uint64_t kMagic = 0x5EED'50D0'CAFE'F00DULL;
constexpr int kRecorders = 50000;
constexpr std::size_t kAlive = 6;

struct FakeRecorder {
	AudioEngine::RecorderLinks<FakeRecorder> links;
	std::uint64_t magic = kMagic;
	std::int64_t start = -1; ///< [audio] the render's cursor when it attached the recorder
	std::uint64_t fed = 0;   ///< [audio]
};

AudioEngine::RecorderLists<FakeRecorder> g_lists;
std::atomic<bool> g_stop{false};
std::atomic<bool> g_ready{false};
std::atomic<std::uint64_t> g_blocks{0};
std::atomic<std::uint64_t> g_attached{0};

void fail(const char* what) {
	std::fprintf(stderr, "recorder_lists_stress: %s\n", what);
	std::abort();
}

/// [audio] One iteration per block: take the requests, then feed each recorder attached.
void renderThread() {
	std::int64_t cursor = 0;
	g_ready.store(true, std::memory_order_release);
	while (!g_stop.load(std::memory_order_relaxed)) {
		g_lists.take([&](FakeRecorder& recorder) {
			if (recorder.magic != kMagic || recorder.start != -1) {
				fail("attached a recorder that is not a new one");
			}
			recorder.start = cursor;
			g_attached.fetch_add(1, std::memory_order_relaxed);
		});
		for (FakeRecorder* recorder = g_lists.fed(); recorder != nullptr; recorder = recorder->links.feedNext) {
			if (recorder->magic != kMagic || recorder->start < 0 || recorder->start > cursor) {
				fail("fed a recorder that was freed, or one whose start the render had not worked out");
			}
			++recorder->fed;
		}
		++cursor;
		g_blocks.fetch_add(1, std::memory_order_relaxed);
	}
}

/// Free @p recorder, poisoned first so a walk that still reaches it fails its check.
void destroy(FakeRecorder* recorder) {
	recorder->~FakeRecorder();
	std::memset(static_cast<void*>(recorder), 0xDD, sizeof *recorder);
	::operator delete(static_cast<void*>(recorder));
}

} // namespace

int main() {
	std::thread render(renderThread);
	while (!g_ready.load(std::memory_order_acquire)) {
		std::this_thread::yield();
	}

	std::deque<FakeRecorder*> alive;
	std::deque<FakeRecorder*> leaving;
	int built = 0;
	int freed = 0;
	std::uint64_t walks = 0;
	while (freed < kRecorders) {
		if (built < kRecorders && alive.size() < kAlive) {
			auto* recorder = new FakeRecorder;
			if (g_lists.add(*recorder)) {
				alive.push_back(recorder);
				++built;
			}
			else {
				delete recorder;
			}
		}
		if (alive.size() == kAlive || (built == kRecorders && !alive.empty())) {
			leaving.push_back(alive.front());
			alive.pop_front();
		}
		for (FakeRecorder* recorder : leaving) {
			g_lists.ask_detach(*recorder);
		}
		while (!leaving.empty() && AudioEngine::RecorderLists<FakeRecorder>::detached(*leaving.front())) {
			FakeRecorder* recorder = leaving.front();
			leaving.pop_front();
			g_lists.forget(*recorder);
			destroy(recorder);
			++freed;
		}
		for (FakeRecorder* recorder = g_lists.roster(); recorder != nullptr; recorder = recorder->links.rosterNext) {
			if (recorder->magic != kMagic) {
				fail("the roster holds a freed recorder");
			}
			++walks;
		}
		std::this_thread::yield();
	}

	g_stop.store(true, std::memory_order_relaxed);
	render.join();

	if (g_lists.roster() != nullptr || g_lists.fed() != nullptr) {
		fail("a list still holds a recorder after every one was freed");
	}
	const std::uint64_t attached = g_attached.load(std::memory_order_relaxed);
	const std::uint64_t blocks = g_blocks.load(std::memory_order_relaxed);
	std::printf("recorder_lists_stress: %d built and freed, %llu attached, %llu blocks, %llu roster steps\n", freed,
	            static_cast<unsigned long long>(attached), static_cast<unsigned long long>(blocks),
	            static_cast<unsigned long long>(walks));
	if (attached != static_cast<std::uint64_t>(kRecorders)) {
		fail("the render did not attach every recorder built");
	}
	if (blocks < static_cast<std::uint64_t>(kRecorders) / 10) {
		fail("the render ran too few blocks to overlap the recorders' lives");
	}
	return 0;
}
