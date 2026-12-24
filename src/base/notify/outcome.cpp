#include "base/notify/outcome.h"

#include "board_config.h"

namespace deluge::base::notify {

namespace {
/// The channel's hooks and drop count, beside the ring `outcomes()` owns.
struct Hooks {
	std::atomic<OutcomeHost> host{nullptr};
	std::atomic<OutcomeHost> observer{nullptr};
	std::atomic<uint32_t> dropped{0};
};

Hooks& hooks() {
	static Hooks h;
	return h;
}

/// What a kind says about the working state: +1 begins it, -1 ends it, 0 leaves it.
int working_effect(OutcomeKind k) {
	switch (k) {
	case OutcomeKind::LoadBegan:
	case OutcomeKind::SaveBegan:
	case OutcomeKind::ImportBegan:
		return 1;
	case OutcomeKind::LoadEnded:
	case OutcomeKind::SaveEnded:
	case OutcomeKind::ImportEnded:
	case OutcomeKind::SongWillBegin:
	case OutcomeKind::SongHeld:
		return -1;
	default:
		return 0;
	}
}
} // namespace

bool OutcomeQueue::raise(const Outcome& o) {
	if (const int effect = working_effect(o.kind); effect != 0) {
		working_up_.store(effect > 0, std::memory_order_relaxed);
	}
	const uint32_t head = head_.load(std::memory_order_relaxed);
	bool kept = true;
	if (head - tail_.load(std::memory_order_acquire) >= kOutcomeCapacity) {
		tail_.fetch_add(1, std::memory_order_acq_rel);
		kept = false;
	}
	ring_[head % kOutcomeCapacity] = o;
	head_.store(head + 1, std::memory_order_release);
	return kept;
}

bool OutcomeQueue::pop(Outcome& out) {
	const uint32_t tail = tail_.load(std::memory_order_relaxed);
	if (tail == head_.load(std::memory_order_acquire)) {
		return false;
	}
	out = ring_[tail % kOutcomeCapacity];
	tail_.store(tail + 1, std::memory_order_release);
	return true;
}

OutcomeQueue& outcomes() {
	// Cold, interaction-tier only: kept out of on-chip SRAM. `.sdram_data`, not `.sdram_bss`: its initial state is not
	// all zero.
	PLACE_SDRAM_DATA static OutcomeQueue queue;
	return queue;
}

void set_outcome_host(OutcomeHost host) {
	hooks().host.store(host, std::memory_order_release);
}
void set_outcome_observer(OutcomeHost observer) {
	hooks().observer.store(observer, std::memory_order_release);
}

bool outcome_host_installed() {
	return hooks().host.load(std::memory_order_acquire) != nullptr;
}

void raise_outcome(const Outcome& o) {
	if (OutcomeHost observer = hooks().observer.load(std::memory_order_acquire)) {
		observer(o);
	}
	// The ring takes the outcome before the host runs, so whatever the host raises in turn follows it. A host-only
	// kind is acted on at the raise and no service reads it, so it takes no slot: a launch that begins many takes in
	// one tick must not push a presenter's outcome out.
	if (!host_only(o.kind) && !outcomes().raise(o)) {
		hooks().dropped.fetch_add(1, std::memory_order_relaxed);
	}
	if (OutcomeHost host = hooks().host.load(std::memory_order_acquire)) {
		host(o);
	}
}

uint32_t dropped_outcomes() {
	return hooks().dropped.load(std::memory_order_relaxed);
}

} // namespace deluge::base::notify
