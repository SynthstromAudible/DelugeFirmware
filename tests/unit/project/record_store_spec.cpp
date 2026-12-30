// An owner record on versions: a store of records by key, each a shared payload written through one accessor that
// copies it only while something else holds it.
#include "project/record_store.h"

#include "project/lane_write_scope.h"

#include "model_hooks_for_tests.h"

#include <algorithm>
#include <cstdint>
#include <new>
#include <utility>
#include <vector>

#include "project/shared.h"
#include "project/unrecorded.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;
using deluge::project::Record;
using deluge::project::RecordStore;
using deluge::project::Shared;
using deluge::project::unscoped_record_writes;
using deluge::project::test::counts;

namespace {

struct Payload {
	int x{0};
};

using Store = RecordStore<int, Payload>;

/// @brief A store holding record 1 at @p x, written in a scope.
Store store_with(int x) {
	Store store;
	const LaneWriteScope scope{LaneWrite::Fresh};
	store.write(1, deluge::project::kUnrecorded)->x = x;
	return store;
}

int g_written = 0;

void count_written(const int& /*key*/, void* /*context*/) {
	++g_written;
}

} // namespace

// clang-format off
describe record_store_spec_body("an owner record store", ${
	it("edits its map as a record edit, never a param store's", _ {
		Store store;
		const int records = counts.record_edits;
		const int stores = counts.store_edits;
		{
			const LaneWriteScope scope{LaneWrite::Fresh};
			store.write(2, deluge::project::kUnrecorded)->x = 1;
		}
		store.erase(2, deluge::project::kUnrecorded);
		expect(counts.record_edits - records).to_be_greater_than(1);
		expect(counts.store_edits).to_equal(stores);
	});

	it("writes a record nothing else holds in place", _ {
		Store store = store_with(3);
		const Payload* before = store.find(1);
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			store.write(1, deluge::project::kUnrecorded)->x = 5;
		}
		expect(store.find(1)).to_equal(before);
		expect(store.find(1)->x).to_equal(5);
	});

	it("copies a held record at a write, leaving the held version as it was", _ {
		Store store = store_with(3);
		const Shared<Payload> held = store.version(1);
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			store.write(1, deluge::project::kUnrecorded)->x = 5;
		}
		expect(std::pair{held->x, store.find(1)->x}).to_equal(std::pair{3, 5});
		expect(store.version(1)).not_().to_equal(held);
	});

	it("a read taken before a held write keeps the old payload", _ {
		Store store = store_with(3);
		const Payload& before = *store.find(1);
		const Shared<Payload> held = store.version(1);
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			store.write(1, deluge::project::kUnrecorded)->x = 5;
		}
		expect(before.x).to_equal(3, "a reference read before the write is the held version's: read again after it");
	});

	it("restores a held version, and an empty one erases", _ {
		Store store = store_with(3);
		const Shared<Payload> held = store.version(1);
		{
			const LaneWriteScope scope{LaneWrite::Undo};
			store.write(1, deluge::project::kUnrecorded)->x = 5;
			store.restore(1, held, deluge::project::kUnrecorded);
		}
		expect(store.version(1)).to_equal(held);
		{
			const LaneWriteScope scope{LaneWrite::Undo};
			store.restore(1, {}, deluge::project::kUnrecorded);
		}
		expect(store.contains(1)).to_be_false();
	});

	it("tells the owner once per write, when the write ends", _ {
		Store store = store_with(3);
		store.on_written(&count_written, nullptr);
		g_written = 0;
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			auto writer = store.write(1, deluge::project::kUnrecorded);
			writer->x = 5;
			expect(g_written).to_equal(0, "not while the writer lives");
		}
		expect(g_written).to_equal(1);
	});

	it("stays as it was when a write cannot copy", _ {
		Store store = store_with(3);
		store.on_written(&count_written, nullptr);
		g_written = 0;
		const Shared<Payload> held = store.version(1);
		counts.fail_next_allocation = true;
		bool threw = false;
		try {
			const LaneWriteScope scope{LaneWrite::Edit};
			store.write(1, deluge::project::kUnrecorded)->x = 5;
		} catch (const std::bad_alloc&) {
			threw = true;
		}
		counts.fail_next_allocation = false;
		expect(threw).to_be_true();
		expect(std::pair{store.version(1) == held, g_written}).to_equal(std::pair{true, 0});
		expect(store.find(1)->x).to_equal(3);
	});

	it("counts a record write made in no scope", _ {
		Store store = store_with(3);
		const uint32_t before = unscoped_record_writes();
		store.write(1, deluge::project::kUnrecorded)->x = 4;
		expect(unscoped_record_writes()).to_equal(before + 1);
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			store.write(1, deluge::project::kUnrecorded)->x = 5;
		}
		expect(unscoped_record_writes()).to_equal(before + 1);
	});

	it("swaps versions as one guarded edit", _ {
		Store store = store_with(3);
		const Shared<Payload> held = store.version(1);
		const LaneWriteScope scope{LaneWrite::Edit};
		int edits = counts.edits;
		int unguarded = counts.unguarded_edits;
		store.write(1, deluge::project::kUnrecorded)->x = 5;
		expect(std::pair{counts.edits - edits, counts.unguarded_edits - unguarded}).to_equal(std::pair{1, 0}, "write");
		edits = counts.edits;
		unguarded = counts.unguarded_edits;
		store.restore(1, held, deluge::project::kUnrecorded);
		expect(std::pair{counts.edits - edits, counts.unguarded_edits - unguarded}).to_equal(std::pair{1, 0}, "restore");
	});

	it("renews its stamp when a record's payload may move, and keeps it for an in-place write", _ {
		Store store = store_with(3);
		const uint32_t made = store.stamp();
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			store.write(1, deluge::project::kUnrecorded)->x = 4;
		}
		expect(store.stamp()).to_equal(made, "a write to a record nothing else holds keeps the payload where it is");
		std::vector<uint32_t> stamps{made};
		const Shared<Payload> held = store.version(1);
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			store.write(1, deluge::project::kUnrecorded)->x = 5;
		}
		stamps.push_back(store.stamp());
		{
			const LaneWriteScope scope{LaneWrite::Undo};
			store.restore(1, held, deluge::project::kUnrecorded);
		}
		stamps.push_back(store.stamp());
		{
			const LaneWriteScope scope{LaneWrite::Undo};
			store.erase(1, deluge::project::kUnrecorded);
		}
		stamps.push_back(store.stamp());
		std::ranges::sort(stamps);
		const auto distinct = std::distance(stamps.begin(), std::ranges::unique(stamps).begin());
		expect(distinct).to_equal(4, "a held write's copy, a restore and an erase each renew it");
	});

	it("keeps a single record the same way", _ {
		Record<Payload> record;
		{
			const LaneWriteScope scope{LaneWrite::Fresh};
			record.write()->x = 3;
		}
		const Shared<Payload> held = record.version();
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			record.write()->x = 5;
		}
		expect(std::pair{held->x, record.get()->x}).to_equal(std::pair{3, 5});
		expect(record.held()).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(record_store_spec, record_store_spec_body)
