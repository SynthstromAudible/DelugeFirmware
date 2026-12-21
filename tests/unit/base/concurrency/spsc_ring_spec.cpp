// deluge.base.concurrency.spsc_ring: the bounded single-producer, single-consumer ring.
#include <cppspec.hpp>

import std;
import deluge.base.concurrency.spsc_ring;

using deluge::base::concurrency::SpscRing;

namespace {

/// @brief Simple event payload for the spec: distinguishable, default-
///        constructible, copy/move-assignable -- exactly what `SpscRing<E, N>`
///        requires of `E`.
struct Event {
	int value = -1;

	bool operator==(const Event& other) const { return value == other.value; }
};

/// @brief Prints an event as its value, e.g. `{value 1}`.
std::ostream& operator<<(std::ostream& os, const Event& e) {
	return os << "{value " << e.value << "}";
}

template <class E, std::size_t N>
concept ring_ok = requires { typename SpscRing<E, N>; };

} // namespace

// clang-format off
describe spsc_ring("deluge.base.concurrency.SpscRing<E, N>", $ {
	it("rejects at compile time what it cannot hold", _ {
		static_assert(!ring_ok<Event, 3>);            // capacity not a power of two
		static_assert(!ring_ok<std::atomic<int>, 4>); // not movable
		static_assert(ring_ok<std::unique_ptr<int>, 4>);
	});

	it("moves a move-only value through", _ {
		SpscRing<std::unique_ptr<int>, 4> ring;
		expect(ring.try_push(std::make_unique<int>(5))).to_be_true();
		std::optional<std::unique_ptr<int>> out = ring.try_pop();
		expect(out.transform([](const std::unique_ptr<int>& held) { return *held; })).to_equal(std::optional<int>{5});
	});

	it("compiles and default-constructs for a power-of-two capacity", _{
		SpscRing<Event, 4> ring;
		expect(ring.capacity()).to_equal(std::size_t{4});
		expect(ring.empty()).to_be_true();
	});

	it("try_pop fails on an empty ring", _{
		SpscRing<Event, 4> ring;
		expect(ring.try_pop()).not_().to_have_value();
	});

	it("delivers pushed elements in FIFO order", _{
		SpscRing<Event, 4> ring;
		expect(ring.try_push(Event{1})).to_be_true();
		expect(ring.try_push(Event{2})).to_be_true();
		expect(ring.try_push(Event{3})).to_be_true();
		expect(ring.try_pop().value_or(Event{})).to_equal(Event{1});
		expect(ring.try_pop().value_or(Event{})).to_equal(Event{2});
		expect(ring.try_pop().value_or(Event{})).to_equal(Event{3});
		expect(ring.try_pop()).not_().to_have_value();
	});

	it("try_push fails once the ring is full, without disturbing existing contents", _{
		SpscRing<Event, 4> ring;
		expect(ring.try_push(Event{1})).to_be_true();
		expect(ring.try_push(Event{2})).to_be_true();
		expect(ring.try_push(Event{3})).to_be_true();
		expect(ring.try_push(Event{4})).to_be_true();
		// Full: capacity 4, 4 elements queued.
		expect(ring.try_push(Event{5})).to_be_false();
		expect(ring.try_pop().value_or(Event{})).to_equal(Event{1});
	});

	it("frees a slot for reuse after try_pop, allowing push to succeed again", _{
		SpscRing<Event, 4> ring;
		expect(ring.try_push(Event{1})).to_be_true();
		expect(ring.try_push(Event{2})).to_be_true();
		expect(ring.try_push(Event{3})).to_be_true();
		expect(ring.try_push(Event{4})).to_be_true();
		expect(ring.try_push(Event{5})).to_be_false();
		expect(ring.try_pop()).to_have_value();
		expect(ring.try_push(Event{5})).to_be_true();
	});

	it("handles wrap-around across the power-of-two index boundary", _{
		SpscRing<Event, 4> ring;
		// Fill, drain some, refill past the point where the internal index
		// wraps modulo capacity -- exercises the `& (N - 1)` masking on both
		// head_ and tail_ crossing their first wrap.
		expect(ring.try_push(Event{1})).to_be_true();
		expect(ring.try_push(Event{2})).to_be_true();
		expect(ring.try_push(Event{3})).to_be_true();
		expect(ring.try_pop().value_or(Event{})).to_equal(Event{1});
		expect(ring.try_pop().value_or(Event{})).to_equal(Event{2});

		// tail_ index is now 3, head_ is 2; push three more so tail_ crosses 4
		// (wraps back to slot 0 under masking).
		expect(ring.try_push(Event{4})).to_be_true();
		expect(ring.try_push(Event{5})).to_be_true();
		expect(ring.try_push(Event{6})).to_be_true();
		// Ring holds {3, 4, 5, 6} now -- full again.
		expect(ring.try_push(Event{7})).to_be_false();

		expect(ring.try_pop().value_or(Event{})).to_equal(Event{3});
		expect(ring.try_pop().value_or(Event{})).to_equal(Event{4});
		expect(ring.try_pop().value_or(Event{})).to_equal(Event{5});
		expect(ring.try_pop().value_or(Event{})).to_equal(Event{6});
		expect(ring.try_pop()).not_().to_have_value();
	});

	context("drain(fn, max)", _{
		it("returns 0 and calls fn zero times on an empty ring", _{
			SpscRing<Event, 4> ring;
			std::vector<int> seen;
			std::size_t n = ring.drain([&](Event&& e) { seen.push_back(e.value); }, 10);
			expect(n).to_equal(std::size_t{0});
			expect(seen.size()).to_equal(std::size_t{0});
		});

		it("drains at most max elements, leaving the rest queued", _{
			SpscRing<Event, 4> ring;
			expect(ring.try_push(Event{1})).to_be_true();
			expect(ring.try_push(Event{2})).to_be_true();
			expect(ring.try_push(Event{3})).to_be_true();
			expect(ring.try_push(Event{4})).to_be_true();

			std::vector<int> seen;
			std::size_t n = ring.drain([&](Event&& e) { seen.push_back(e.value); }, 2);
			expect(n).to_equal(std::size_t{2});
			expect(seen.size()).to_equal(std::size_t{2});
			expect(seen[0]).to_equal(1);
			expect(seen[1]).to_equal(2);

			// The remaining 2 elements are still queued, in order.
			expect(ring.try_pop().value_or(Event{})).to_equal(Event{3});
			expect(ring.try_pop().value_or(Event{})).to_equal(Event{4});
		});

		it("drains everything and returns the count when max exceeds the queued count", _{
			SpscRing<Event, 4> ring;
			expect(ring.try_push(Event{1})).to_be_true();
			expect(ring.try_push(Event{2})).to_be_true();

			std::vector<int> seen;
			std::size_t n = ring.drain([&](Event&& e) { seen.push_back(e.value); }, 10);
			expect(n).to_equal(std::size_t{2});
			expect(seen.size()).to_equal(std::size_t{2});
			expect(ring.empty()).to_be_true();
		});

		it("frees slots it drains, allowing push to refill afterward", _{
			SpscRing<Event, 4> ring;
			expect(ring.try_push(Event{1})).to_be_true();
			expect(ring.try_push(Event{2})).to_be_true();
			expect(ring.try_push(Event{3})).to_be_true();
			expect(ring.try_push(Event{4})).to_be_true();

			std::vector<int> seen;
			ring.drain([&](Event&& e) { seen.push_back(e.value); }, 4);
			expect(ring.empty()).to_be_true();

			expect(ring.try_push(Event{5})).to_be_true();
			expect(ring.try_push(Event{6})).to_be_true();
			expect(ring.try_push(Event{7})).to_be_true();
			expect(ring.try_push(Event{8})).to_be_true();
			expect(ring.try_push(Event{9})).to_be_false();
		});
	});
});

CPPSPEC_SPEC(spsc_ring)
