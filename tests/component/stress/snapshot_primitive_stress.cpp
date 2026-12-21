// ThreadSanitizer stress harness for deluge::base::concurrency::Publication<T, Retire> and SpscRing<E, N> -- the
// empirical correctness gate for the publish spine's primitives. Their modules (src/base/concurrency/) carry the
// memory-model arguments for why they are race-free; this binary reproduces the real [task]/[audio] split under
// ThreadSanitizer, which instruments the actual concurrent accesses (the slots, the epoch, the ring's indices, the
// retired values) and reports any data race or use-after-free the analytical review might have missed.
//
// Built in the ThreadSanitizer tree (tests/trees/tsan), where every object is instrumented, and run there as a ctest
// (`./dbt test snapshot-primitive-tsan`).
//
// Threads:
//   [audio] consumer -- a tight loop modelling one render block per iteration: domain.advance_epoch(), then a take of
//   whatever successor waits, then current(): read the whole Snapshot and check its invariant, then drain a bounded
//   batch of Events and check each one's invariant and strictly increasing sequence number. Never holds a pointer
//   across an iteration, matching the real reader contract.
//
//   [task] producer -- a tight loop staging fresh self-consistent Snapshots (b == a ^ kSnapshotMagic), publishing one
//   directly every few iterations, retiring what the takes displaced, reclaiming, and pushing a sequenced Event
//   stream. Every value the slot retires goes through a RetireList whose destroy poisons the Snapshot before freeing
//   it, so a use-after-free read is likely both to break the invariant check below and to be caught by TSan as a race
//   between the poison store and an in-flight reader.
//
// A failed invariant fails the process (nonzero exit); a data race or use-after-free is reported by TSan itself (and,
// with halt_on_error=1, aborts the process).

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>

import deluge.base.concurrency.publication;
import deluge.base.concurrency.retire_list;
import deluge.base.concurrency.snapshot_domain;
import deluge.base.concurrency.spsc_ring;

namespace {

using deluge::base::concurrency::Publication;
using deluge::base::concurrency::RetireList;
using deluge::base::concurrency::SnapshotDomain;
using deluge::base::concurrency::SpscRing;

constexpr std::uint64_t kSnapshotMagic = 0x9E3779B97F4A7C15ULL;
constexpr std::uint64_t kEventMagic = 0xD1B54A32D192ED03ULL;

/// The immutable snapshot payload under test. `b` is a deterministic function of `a`; a torn write, torn read or
/// use-after-free read is overwhelmingly likely to break this invariant.
struct Snapshot {
	std::uint64_t a;
	std::uint64_t b;
};

[[nodiscard]] bool snapshotValid(const Snapshot& s) noexcept {
	return s.b == (s.a ^ kSnapshotMagic);
}

/// One [task]->[audio] event. `seq` is a per-producer monotonic counter; `payload` is a deterministic function of
/// `seq`, for the same reason.
struct Event {
	std::uint64_t seq = 0;
	std::uint64_t payload = 0;
};

[[nodiscard]] bool eventValid(const Event& e) noexcept {
	return e.payload == (e.seq ^ kEventMagic);
}

/// Scribbles a poison pattern over a retired Snapshot before freeing it, so a use-after-free read (a) very likely
/// breaks snapshotValid() even where it doesn't crash, and (b) races the poison store, which TSan catches.
void poisonAndDelete(void* object) {
	std::memset(object, 0xDE, sizeof(Snapshot));
	delete static_cast<Snapshot*>(object);
}

/// The slot's retire policy: every replaced Snapshot onto the retire list, into room reserved first.
struct ListRetire {
	RetireList* list;

	[[nodiscard]] static std::size_t room_for(const Snapshot& /*old*/, const Snapshot* /*successor*/) noexcept {
		return 1;
	}
	void reserve(std::size_t n) { list->reserve(n); }
	void retire(Snapshot* old, const Snapshot* /*successor*/) noexcept { list->retire_reserved(old, &poisonAndDelete); }
};

std::atomic<bool> g_failed{false};

void fail(const char* what) {
	// First failure wins verbosely; later ones just keep the flag set so both threads wind down promptly.
	if (!g_failed.exchange(true, std::memory_order_relaxed)) {
		std::fprintf(stderr, "FAIL: %s\n", what);
	}
}

constexpr std::chrono::milliseconds kRunDuration{1500};
constexpr std::size_t kRingCapacity = 1024;
constexpr std::size_t kDrainBudget = 16;
constexpr std::size_t kReclaimPeriod = 7;   // iterations between reclaim() sweeps
constexpr std::uint64_t kPublishPeriod = 4; // every 4th iteration publishes directly instead of only staging

using Slot = Publication<Snapshot, ListRetire>;
using EventRing = SpscRing<Event, kRingCapacity>;

/// [audio] Consumer loop: one iteration == one render block.
void audioThread(SnapshotDomain& domain, Slot& slot, EventRing& ring, const std::atomic<bool>& stop) {
	std::uint64_t lastEventSeq = 0;
	bool haveLastEvent = false;

	while (!stop.load(std::memory_order_relaxed) && !g_failed.load(std::memory_order_relaxed)) {
		domain.advance_epoch();

		(void)slot.take_staged([](const Snapshot& next) {
			if (!snapshotValid(next)) {
				fail("Publication::take_staged() offered a torn/poisoned/UAF successor");
			}
			return true;
		});
		if (const Snapshot* s = slot.current()) {
			const Snapshot local = *s; // whole-object read, scoped to this block only
			if (!snapshotValid(local)) {
				fail("Publication::current() returned a torn/poisoned/UAF snapshot");
			}
		}

		ring.drain(
		    [&](Event&& e) {
			    if (!eventValid(e)) {
				    fail("SpscRing::drain() returned a torn event");
			    }
			    else if (haveLastEvent && e.seq <= lastEventSeq) {
				    fail("SpscRing::drain() delivered an out-of-order/duplicate seq");
			    }
			    lastEventSeq = e.seq;
			    haveLastEvent = true;
		    },
		    kDrainBudget);
	}
}

/// [task] Producer loop: stage and publish fresh Snapshots, retire what the takes displaced, push Events.
void taskThread(Slot& slot, RetireList& list, EventRing& ring, const std::atomic<bool>& stop) {
	std::uint64_t a = 0;
	std::uint64_t seq = 0;
	std::size_t sinceReclaim = 0;

	while (!stop.load(std::memory_order_relaxed) && !g_failed.load(std::memory_order_relaxed)) {
		++a;
		slot.reserve_stage();
		slot.stage(std::make_unique<Snapshot>(Snapshot{a, a ^ kSnapshotMagic}));
		if (a % kPublishPeriod == 0) {
			++a;
			auto next = std::make_unique<Snapshot>(Snapshot{a, a ^ kSnapshotMagic});
			slot.reserve_publish(next.get());
			slot.publish(std::move(next));
		}
		slot.reserve_displaced();
		slot.retire_displaced();
		if (++sinceReclaim >= kReclaimPeriod) {
			list.reclaim();
			sinceReclaim = 0;
		}

		++seq;
		// Dropping on a full ring is fine: only the ordering and validity of what IS delivered are checked.
		(void)ring.try_push(Event{seq, seq ^ kEventMagic});

		// Vary the interleaving rather than always spinning lock-step against the consumer.
		if ((a & 0xF) == 0) {
			std::this_thread::yield();
		}
	}
}

} // namespace

int main() {
	SnapshotDomain domain;
	RetireList list{domain};
	EventRing ring;
	std::atomic<bool> stop{false};
	{
		Slot slot{ListRetire{&list}};
		slot.publish(std::make_unique<Snapshot>(Snapshot{0, kSnapshotMagic}));

		std::thread audio(audioThread, std::ref(domain), std::ref(slot), std::ref(ring), std::cref(stop));
		std::thread task(taskThread, std::ref(slot), std::ref(list), std::ref(ring), std::cref(stop));

		std::this_thread::sleep_for(kRunDuration);
		stop.store(true, std::memory_order_relaxed);
		task.join();
		audio.join();
		// The slot's destructor deletes what it still holds, single-threaded now: ordinary teardown.
	}
	// Two more blocks' worth of epochs prove every retired Snapshot unreachable.
	domain.advance_epoch();
	domain.advance_epoch();
	list.reclaim();
	if (list.size() != 0) {
		fail("RetireList kept Snapshots past their grace period");
	}

	if (g_failed.load(std::memory_order_relaxed)) {
		std::fprintf(stderr, "STRESS RESULT: FAIL\n");
		return 1;
	}
	std::fprintf(stderr, "STRESS RESULT: PASS\n");
	return 0;
}
