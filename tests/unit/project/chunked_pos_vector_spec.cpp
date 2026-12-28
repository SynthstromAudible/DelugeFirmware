#include "model_hooks_for_tests.h"
#include "project/chunked_pos_vector.h"
#include "project/lane_write_scope.h"
#include "project/ordered_pos_vector.h"
#include "project/parts.h"
#include "support/printers/project_result_printer.h"

#include <cstdint>
#include <print>
#include <random>
#include <utility>
#include <vector>

#include <cppspec.hpp>

using deluge::project::ChunkedPosVector;
using deluge::project::OrderedPosVector;
namespace test = deluge::project::test;

namespace {

struct Item {
	int32_t pos{0};
	int32_t value{0};
	bool operator==(const Item&) const = default;
};

using Chunked = ChunkedPosVector<Item>;
using Flat = OrderedPosVector<Item>;

constexpr int32_t kSpan = 100000;

template <class V>
std::vector<std::pair<int32_t, int32_t>> contents(const V& items) {
	std::vector<std::pair<int32_t, int32_t>> out;
	for (const Item& item : items) {
		out.emplace_back(item.pos, item.value);
	}
	return out;
}

Chunked chunked_of(int32_t count, int32_t step = 10) {
	Chunked items;
	for (int32_t n = 0; n < count; n++) {
		const int32_t i = items.insert_sorted(n * step, true).value();
		items[static_cast<std::size_t>(i)].value = n;
	}
	return items;
}

/// One random edit, applied to both: an insert by key or index, an erase of one or a range, a delete by key, a
/// reposition with its new key, a horizontal shift, a shrink or a clear. Keys stay unique and in [0, kSpan).
void random_edit(std::mt19937& rng, Chunked& chunked, Flat& flat, int32_t& counter) {
	auto pick = [&](int32_t below) {
		return below <= 0 ? 0 : static_cast<int32_t>(rng() % static_cast<uint32_t>(below));
	};
	const int32_t size = static_cast<int32_t>(flat.size());
	const int32_t roll = pick(100);
	const bool grow = size < 1900 || roll < 30;
	if (grow && roll < 55) {
		const int32_t key = pick(kSpan);
		if (flat.find_key(key) == flat.end()) {
			const int32_t a = flat.insertSorted(key).value();
			const int32_t b = chunked.insert_sorted(key).value();
			flat[static_cast<std::size_t>(a)].value = counter;
			chunked[static_cast<std::size_t>(b)].value = counter++;
		}
	}
	else if (grow) {
		// insertAt between two neighbours with a key gap wide enough for the run
		const int32_t at = pick(size + 1);
		const int32_t n = 1 + pick(3);
		const int32_t below = at == 0 ? -1 : flat[static_cast<std::size_t>(at - 1)].pos;
		const int32_t above = at == size ? kSpan : flat[static_cast<std::size_t>(at)].pos;
		if (above - below > n) {
			(void)flat.insertAt(at, n);
			(void)chunked.insert_at(at, n);
			for (int32_t k = 0; k < n; k++) {
				const auto index = static_cast<std::size_t>(at + k);
				flat[index] = Item{below + 1 + k, counter};
				chunked[index] = Item{below + 1 + k, counter++};
			}
		}
	}
	else if (size == 0) {
		return;
	}
	else if (roll < 75) {
		const int32_t at = pick(size);
		flat.erase(flat.begin() + at);
		chunked.erase(chunked.begin() + at);
	}
	else if (roll < 82) {
		const int32_t from = pick(size);
		const int32_t to = std::min(size, from + 1 + pick(150));
		flat.erase(flat.begin() + from, flat.begin() + to);
		chunked.erase(chunked.begin() + from, chunked.begin() + to);
	}
	else if (roll < 88) {
		const int32_t key = pick(2) == 0 ? flat[static_cast<std::size_t>(pick(size))].pos : pick(kSpan);
		flat.deleteAtKey(key);
		chunked.delete_at_key(key);
	}
	else if (roll < 94) {
		const int32_t from = pick(size);
		const int32_t key = pick(kSpan);
		if (flat.find_key(key) == flat.end()) {
			int32_t to = flat.firstAtOrAfter(key);
			if (to > from) {
				to--;
			}
			flat[static_cast<std::size_t>(from)].pos = key;
			chunked[static_cast<std::size_t>(from)].pos = key;
			flat.repositionElement(from, to);
			chunked.reposition_element(from, to);
		}
	}
	else if (roll < 98) {
		const int32_t amount = pick(2 * kSpan) - kSpan;
		flat.shiftHorizontal(amount, kSpan);
		chunked.shift_horizontal(amount, kSpan);
	}
	else if (roll < 99) {
		const auto keep = static_cast<std::size_t>(pick(size));
		flat.resize(keep);
		chunked.resize(keep);
	}
	else if (pick(4) == 0) {
		flat.clear();
		chunked.clear();
	}
}

Chunked chunked_from(std::initializer_list<Item> items) {
	Chunked out;
	for (const Item& item : items) {
		const int32_t i = out.insert_sorted(item.pos, true).value();
		out[static_cast<std::size_t>(i)] = item;
	}
	return out;
}

/// An element whose comparisons are counted, so a leg can see how much of two versions a walk reads.
struct Counted {
	int32_t pos{0};
	int32_t value{0};
	static int& comparisons() {
		static int count = 0;
		return count;
	}
	friend bool operator==(const Counted& a, const Counted& b) {
		++comparisons();
		return a.pos == b.pos && a.value == b.value;
	}
};

/// A record of parts with a sequence member, as a note row is.
struct Holder {
	int32_t y{0};
	Chunked items;
	auto parts() const { return std::tie(y, items); }
	auto parts() { return std::tie(y, items); }
	bool operator==(const Holder& other) const { return y == other.y && items == other.items; }
};

} // namespace

// clang-format off
describe chunked_pos_vector("the model's sorted container of shared chunks", ${
	before_each([] { test::counts = {}; });

	it("matches OrderedPosVector over random edits", _ {
		std::mt19937 rng{20261224};
		Chunked chunked;
		Flat flat;
		int32_t counter = 0;
		std::size_t largest = 0;
		std::size_t most_chunks = 0;
		for (int32_t step = 0; step < 5000; step++) {
			random_edit(rng, chunked, flat, counter);
			largest = std::max(largest, flat.size());
			most_chunks = std::max(most_chunks, chunked.chunk_count());
			expect(chunked.size()).to_equal(flat.size());
			if (step % 25 == 0 || step == 4999) {
				expect(contents(chunked)).to_equal(contents(flat));
				chunked.test_sequentiality("chunked");
				std::vector<int32_t> keys;
				for (int32_t k = 0; k < 6; k++) {
					keys.push_back(static_cast<int32_t>(rng() % kSpan));
				}
				std::ranges::sort(keys);
				for (int32_t key : keys) {
					expect(chunked.first_at_or_after(key)).to_equal(flat.firstAtOrAfter(key));
				}
				std::vector<int32_t> a = keys;
				std::vector<int32_t> b = keys;
				flat.searchMultiple(a.data(), static_cast<int32_t>(a.size()));
				chunked.search_multiple(b.data(), static_cast<int32_t>(b.size()));
				expect(b).to_equal(a);
			}
		}
		expect(largest).to_be_greater_than(std::size_t{1500});
		expect(most_chunks).to_be_greater_than(std::size_t{20});
	});

	it("tiles its elements with generateRepeats as OrderedPosVector does", _ {
		Chunked chunked = chunked_of(70, 3);
		Flat flat;
		for (const Item& item : chunked) {
			flat[static_cast<std::size_t>(flat.insertSorted(item.pos, true).value())].value = item.value;
		}
		expect(chunked.generate_repeats(300, 1000)).to_equal(flat.generateRepeats(300, 1000));
		expect(contents(chunked)).to_equal(contents(flat));
	});

	it("a copy shares every chunk", _ {
		const Chunked items = chunked_of(2000);
		const Chunked copy = items;
		Chunked assigned;
		assigned = items;
		std::size_t shared = 0;
		for (std::size_t c = 0; c < items.chunk_count(); c++) {
			shared += items.shares_chunk_with(copy, c) && items.shares_chunk_with(assigned, c) ? 1 : 0;
		}
		expect(shared).to_equal(items.chunk_count());
	});

	it("a copy made on the render shares no chunk", _ {
		const Chunked items = chunked_of(2000);
		deluge::project::set_render_tier_query([] { return true; });
		const Chunked copy = items;
		Chunked assigned;
		assigned = items;
		deluge::project::set_render_tier_query(nullptr);
		std::size_t shared = 0;
		for (std::size_t c = 0; c < items.chunk_count(); c++) {
			shared += items.shares_chunk_with(copy, c) || items.shares_chunk_with(assigned, c) ? 1 : 0;
		}
		expect(shared).to_equal(std::size_t{0});
		expect(contents(copy)).to_equal(contents(items));
	});

	it("a write to a copy copies only the chunk it writes", _ {
		Chunked items = chunked_of(2000);
		Chunked copy = items;
		copy[70].value = -1;
		expect(items[70].value).to_equal(70);
		expect(copy[70].value).to_equal(-1);
		std::size_t apart = 0;
		for (std::size_t c = 0; c < items.chunk_count(); c++) {
			apart += items.shares_chunk_with(copy, c) ? 0 : 1;
		}
		expect(apart).to_equal(std::size_t{1});
		expect(contents(items)).to_equal(contents(chunked_of(2000)));
	});

	it("shares chunks with share() and copies only the chunk a write reaches", _ {
		Chunked items = chunked_of(2000);
		Chunked shared = items.share();
		const std::size_t before = items.memory_bytes();
		shared[70].value = -1;
		expect(items[70].value).to_equal(70);
		expect(shared[70].value).to_equal(-1);
		std::size_t apart = 0;
		for (std::size_t c = 0; c < items.chunk_count(); c++) {
			apart += items.shares_chunk_with(shared, c) ? 0 : 1;
		}
		expect(apart).to_equal(std::size_t{1});
		expect(items.memory_bytes()).to_equal(before);
	});

	it("allocates nothing for an empty container", _ {
		{
			Chunked items;
			expect(items.memory_bytes()).to_equal(std::size_t{0});
			expect(items.first_at_or_after(5)).to_equal(0);
		}
		expect(test::counts.allocations).to_equal(0);
	});

	it("holds a one-element row in one chunk", _ {
		Chunked items = chunked_of(1);
		expect(items.chunk_count()).to_equal(std::size_t{1});
		Flat flat;
		(void)flat.insertSorted(0);
		for (int32_t count : {1, 64, 2000}) {
			Chunked chunked = chunked_of(count);
			Flat same;
			for (int32_t n = 0; n < count; n++) {
				(void)same.insertSorted(n * 10, true);
			}
			std::println("CHUNKED-BYTES elements={} chunked={} flat={} chunks={}", count, chunked.memory_bytes(),
			             same.capacity() * sizeof(Item), chunked.chunk_count());
		}
		expect(items.memory_bytes()).to_be_less_than(std::size_t{128});
	});

	it("brackets every structural edit with the host's guard, and makes none outside it", _ {
		Chunked items = chunked_of(150);
		test::counts = {};
		(void)items.insert_sorted(5);
		(void)items.insert_at(10, 3);
		(void)items.reserve_extra(8);
		items.erase(items.begin());
		items.erase(items.begin() + 20, items.begin() + 90);
		items.reposition_element(0, 0);
		items.delete_at_key(30);
		Chunked other;
		other = items;
		other = std::move(items);
		items.swap(other);
		items.shift_horizontal(1, 4096);
		(void)items.generate_repeats(4096, 8192);
		items.clear();
		expect(test::counts.edits).to_be_greater_than(12);
		expect(test::counts.enters).to_equal(test::counts.edits);
		expect(test::counts.exits).to_equal(test::counts.enters);
		expect(test::counts.unguarded_edits).to_equal(0);
		expect(test::counts.depth).to_equal(0);
	});

	it("makes every allocation of an edit inside its guard, where the render cannot run", _ {
		test::counts.hold_retires = true;
		Chunked appended = chunked_of(64);
		Chunked split = chunked_of(64);
		Chunked edited = chunked_of(300);
		test::counts.unguarded_allocations = 0;
		(void)appended.insert_sorted(10000, true);
		(void)split.insert_sorted(5);
		(void)edited.insert_at(10, 3);
		(void)edited.insert_keyed(40, 375);
		edited.erase(edited.begin() + 20, edited.begin() + 200);
		(void)edited.reserve_extra(8);
		(void)edited.generate_repeats(1000, 4000);
		(void)edited.assign(std::vector<Item>{{.pos = 1}, {.pos = 2}});
		expect(test::counts.unguarded_allocations).to_equal(0);
		test::counts.hold_retires = false;
		test::free_held();
	});

	it("keeps a note the render inserts while an edit of the same sequence is under way", _ {
		Chunked items = chunked_of(64);
		test::counts.preempt = [](void* arg) { (void)static_cast<Chunked*>(arg)->insert_sorted(5); };
		test::counts.preempt_arg = &items;
		(void)items.insert_sorted(15);
		// A render block that found no unguarded point inside the edit runs after it
		if (test::counts.preempt != nullptr) {
			std::exchange(test::counts.preempt, nullptr)(test::counts.preempt_arg);
		}
		expect(items.size()).to_equal(std::size_t{66});
		std::vector<int32_t> keys;
		for (const Item& item : items) {
			keys.push_back(item.pos);
		}
		expect(keys).to_contain(5);
		expect(keys).to_contain(15);
		expect(std::ranges::is_sorted(keys)).to_equal(true);
	});

	it("shifts, repositions and shrinks in place, needing no room", _ {
		Chunked items = chunked_of(150);
		Flat same;
		for (int32_t n = 0; n < 150; n++) {
			same[same.insertSorted(n * 10, true).value()].value = n;
		}
		test::counts.fail_next_allocation = true;
		bool threw = false;
		try {
			items.shift_horizontal(25, 2000);
			items.reposition_element(3, 100);
			items.resize(120);
		} catch (...) {
			threw = true;
		}
		same.shiftHorizontal(25, 2000);
		same.repositionElement(3, 100);
		same.resize(120);
		expect(threw).to_equal(false);
		expect(test::counts.fail_next_allocation).to_equal(true);
		test::counts.fail_next_allocation = false;
		expect(contents(items)).to_equal(contents(same));
	});

	it("reserves room for an insert at a key, so the insert needs none", _ {
		Chunked items = chunked_of(64);
		expect(items.reserve_for_key(15)).to_have_value();
		test::counts.fail_next_allocation = true;
		auto r = items.insert_sorted(15);
		expect(r).to_have_value();
		expect(test::counts.fail_next_allocation).to_equal(true);
		test::counts.fail_next_allocation = false;
	});

	it("keeps its contents when moved onto itself", _ {
		Chunked items = chunked_of(100);
		Chunked& alias = items;
		items = std::move(alias);
		expect(items.size()).to_equal(std::size_t{100});
	});

	it("leaves the contents as they were when an append, a multiple insert or a tiling finds no room", _ {
		Chunked appended = chunked_of(64);
		test::counts.fail_next_allocation = true;
		expect(appended.insert_sorted(10000, true)).not_().to_have_value();
		expect(contents(appended)).to_equal(contents(chunked_of(64)));
		Chunked inserted = chunked_of(100);
		test::counts.fail_next_allocation = true;
		expect(inserted.insert_at(10, 4)).not_().to_have_value();
		expect(contents(inserted)).to_equal(contents(chunked_of(100)));
		Chunked tiled = chunked_of(100);
		test::counts.fail_next_allocation = true;
		expect(tiled.generate_repeats(500, 4000)).to_equal(false);
		expect(contents(tiled)).to_equal(contents(chunked_of(100)));
		expect(test::counts.depth).to_equal(0);
	});

	it("takes back an added, a removed and a changed element and leaves every other as it is", _ {
		const Chunked before = chunked_from({{10, 1}, {20, 2}, {30, 3}});
		const Chunked after = chunked_from({{10, 1}, {20, 9}, {40, 4}});
		const Chunked current = chunked_from({{10, 1}, {20, 9}, {40, 4}, {50, 5}});
		Chunked result;
		expect(restore_part(before, after, current, result)).to_equal(true);
		expect(contents(result)).to_equal(contents(chunked_from({{10, 1}, {20, 2}, {30, 3}, {50, 5}})));
	});

	it("clashes where an element it changed has changed since, taking back the rest", _ {
		const Chunked before = chunked_from({{10, 1}, {20, 2}, {30, 3}});
		const Chunked after = chunked_from({{10, 1}, {20, 9}, {40, 4}});
		const Chunked current = chunked_from({{10, 1}, {20, 9}, {40, 7}});
		Chunked result;
		expect(restore_part(before, after, current, result)).to_equal(false);
		expect(contents(result)).to_equal(contents(chunked_from({{10, 1}, {20, 2}, {30, 3}, {40, 7}})));
	});

	it("clashes where an element it removed is back", _ {
		const Chunked before = chunked_from({{10, 1}, {30, 3}});
		const Chunked after = chunked_from({{10, 1}});
		const Chunked current = chunked_from({{10, 1}, {30, 8}});
		Chunked result;
		expect(restore_part(before, after, current, result)).to_equal(false);
	});

	it("restores a record's sequence member element by element through restore3", _ {
		const Holder before{.y = 1, .items = chunked_from({{10, 1}})};
		const Holder after{.y = 2, .items = chunked_from({{10, 1}, {20, 2}})};
		const Holder current{.y = 2, .items = chunked_from({{10, 1}, {20, 2}, {30, 3}})};
		const auto restored = deluge::project::restore3(before, after, current);
		expect(restored.has_value()).to_equal(true);
		expect(restored->y).to_equal(1);
		expect(contents(restored->items)).to_equal(contents(chunked_from({{10, 1}, {30, 3}})));
	});

	it("walks no chunk two versions share", _ {
		ChunkedPosVector<Counted> before;
		for (int32_t n = 0; n < 3000; n++) {
			const int32_t i = before.insert_sorted(n * 10, true).value();
			before[static_cast<std::size_t>(i)].value = n;
		}
		ChunkedPosVector<Counted> after = before.share();
		after[400].value = -1;
		const ChunkedPosVector<Counted> current = after.share();
		ChunkedPosVector<Counted> result;
		Counted::comparisons() = 0;
		expect(restore_part(before, after, current, result)).to_equal(true);
		expect(Counted::comparisons()).to_be_less_than(2 * ChunkedPosVector<Counted>::kMaxChunk + 5);
		expect(result[400].value).to_equal(400);
	});

	it("copies only the chunks it writes", _ {
		const Chunked before = chunked_of(600);
		Chunked after = before.share();
		after[300].value = -1;
		const Chunked current = after.share();
		Chunked result;
		expect(restore_part(before, after, current, result)).to_equal(true);
		std::vector<std::size_t> unshared;
		for (std::size_t c = 0; c < result.chunk_count(); c++) {
			if (!result.shares_chunk_with(current, c)) {
				unshared.push_back(c);
			}
		}
		expect(unshared.size()).to_equal(std::size_t{1});
	});

	it("joins a small chunk into a neighbour with room, with no allocation", _ {
		Chunked items = chunked_of(80);
		expect(items.chunk_count()).to_equal(2UZ);
		int allocations = test::counts.allocations;
		while (items.chunk_count() == 2) {
			allocations = test::counts.allocations;
			items.erase(items.begin());
		}
		expect(test::counts.allocations).to_equal(allocations);
		expect(items.size()).to_equal(31UZ);
	});

	it("joins no chunk another sequence shares", _ {
		Chunked items = chunked_of(64);
		expect(items.insert_sorted(5).has_value()).to_equal(true);
		expect(items.chunk_count()).to_equal(2UZ);
		const Chunked held = items.share();
		const auto kept = contents(held);
		while (items.size() > 40) {
			items.erase(items.begin() + static_cast<std::ptrdiff_t>(items.size() - 1));
		}
		expect(items.chunk_count()).to_equal(2UZ);
		expect(held.shares_chunk_with(items, 0)).to_equal(true);
		expect(contents(held)).to_equal(kept);
	});

	it("joins on the render tier only where the join needs no room", _ {
		Chunked items = chunked_of(64);
		expect(items.insert_sorted(5).has_value()).to_equal(true);
		expect(items.chunk_count()).to_equal(2UZ);
		deluge::project::set_render_tier_query([] { return true; });
		const int allocations = test::counts.allocations;
		while (items.size() > 40) {
			items.erase(items.begin() + static_cast<std::ptrdiff_t>(items.size() - 1));
		}
		deluge::project::set_render_tier_query(nullptr);
		expect(test::counts.allocations).to_equal(allocations);
		expect(items.chunk_count()).to_equal(2UZ);
	});

	it("counts the bytes of the chunks it does not share", _ {
		const Chunked before = chunked_of(300);
		const std::size_t spine = part_changed_bytes(before, before.share());
		expect(spine).to_be_greater_than(std::size_t{0});
		Chunked after = before.share();
		after[0].value = -1;
		expect(part_changed_bytes(before, after)).to_be_greater_than(spine);
		expect(part_changed_bytes(before, after)).to_be_less_than(before.memory_bytes());
	});

	it("counts a chunk shared at another index as shared", _ {
		Chunked before = chunked_of(300);
		before.erase(before.begin() + 3); // room in the first chunk, for the insert below
		Chunked written = before.share();
		written[0].value = -1;
		Chunked inserted = before.share();
		(void)inserted.insert_sorted(35); // the first chunk grows: every later shared chunk starts one index on
		expect(inserted.chunk_count()).to_equal(before.chunk_count());
		expect(part_changed_bytes(before, inserted)).to_equal(part_changed_bytes(before, written));
	});

	it("reports exhausted memory as an AllocError, leaving the contents as they were", _ {
		Chunked items = chunked_of(64);
		test::counts.fail_next_allocation = true;
		auto r = items.insert_sorted(1000);
		expect(r).not_().to_have_value();
		expect(items.size()).to_equal(std::size_t{64});
		expect(items[63].pos).to_equal(630);
		expect(test::counts.depth).to_equal(0);
	});
});

CPPSPEC_SPEC(chunked_pos_vector)
