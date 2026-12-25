#include "model_hooks_for_tests.h"
#include "project/chunked_pos_vector.h"
#include "project/ordered_pos_vector.h"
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

	it("copies deeply", _ {
		Chunked items = chunked_of(200);
		Chunked copy = items;
		copy[70].value = -1;
		expect(items[70].value).to_equal(70);
		for (std::size_t c = 0; c < items.chunk_count(); c++) {
			expect(items.shares_chunk_with(copy, c)).to_equal(false);
		}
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
