// The render→model working-copy channel's table: slots, generation-stamped handles, and a take's lifecycle (written,
// committed, ended, released through the retire list), on a toy payload.

#include "model/channel/working_copy_table.h"

#include <cstddef>
#include <vector>

#include "cppspec.hpp"

namespace {

/// The copies the table handed to the retire list, in order.
std::vector<void*> g_retired;
/// Whether the next reserve succeeds.
bool g_room = true;

/// A toy payload: what it is a copy of, and a pointer standing for its copy.
struct ToyCopy {
	int key = 0;
	int* copy = nullptr;
	[[nodiscard]] bool holds_copy() const noexcept { return copy != nullptr; }
	[[nodiscard]] deluge::channel::RetiredCopy take_copy() noexcept {
		void* memory = copy;
		copy = nullptr;
		return {.memory = memory, .destroy = nullptr};
	}
};

using Table = deluge::channel::WorkingCopyTable<ToyCopy, 2>;
using deluge::channel::CopyHandle;
using deluge::channel::Hold;

int g_a = 1;
int g_b = 2;
int g_c = 3;

} // namespace

namespace deluge::channel {
bool reserve_retirements(std::size_t /*count*/) noexcept {
	return g_room;
}
void retire(RetiredCopy copy) {
	g_retired.push_back(copy.memory);
}
} // namespace deluge::channel

// clang-format off
describe working_copy_table("deluge::channel::WorkingCopyTable", ${
	before_each([] {
		g_retired.clear();
		g_room = true;
	});

	it("finds a copy by the handle it was installed under", _ {
		Table table;
		Table::Slot* slot = table.free_slot();
		expect(slot != nullptr).to_equal(true);
		const CopyHandle handle = table.install(*slot, ToyCopy{.key = 7, .copy = &g_a}, Hold::TAKE);
		expect(handle.generation).not_().to_equal(0U);
		expect(table.at(handle) == slot).to_equal(true);
		expect(table.held()).to_equal(std::size_t{1});
	});

	it("names nothing by a handle whose slot was emptied and holds another copy since", _ {
		Table table;
		Table::Slot* slot = table.free_slot();
		const CopyHandle first = table.install(*slot, ToyCopy{.key = 1, .copy = &g_a}, Hold::TAKE);
		(void)table.release([](const Table::Slot&) { return true; }, [](ToyCopy&, bool) {});
		Table::Slot* again = table.free_slot();
		expect(again == slot).to_equal(true);
		const CopyHandle second = table.install(*again, ToyCopy{.key = 2, .copy = &g_b}, Hold::TAKE);
		expect(table.at(first) == nullptr).to_equal(true);
		expect(table.at(second) == again).to_equal(true);
	});

	it("names nothing by a handle whose take ended", _ {
		Table table;
		Table::Slot* slot = table.free_slot();
		const CopyHandle handle = table.install(*slot, ToyCopy{.key = 1, .copy = &g_a}, Hold::TAKE);
		slot->ended.store(true);
		expect(table.at(handle) == nullptr).to_equal(true);
	});

	it("has no free slot once every slot holds a copy", _ {
		Table table;
		(void)table.install(*table.free_slot(), ToyCopy{.key = 1, .copy = &g_a}, Hold::TAKE);
		(void)table.install(*table.free_slot(), ToyCopy{.key = 2, .copy = &g_b}, Hold::TAKE);
		expect(table.free_slot() == nullptr).to_equal(true);
	});

	it("frees the picked copies through the retire list and tells whether their take had ended", _ {
		Table table;
		Table::Slot* ended = table.free_slot();
		(void)table.install(*ended, ToyCopy{.key = 1, .copy = &g_a}, Hold::TAKE);
		ended->ended.store(true);
		(void)table.install(*table.free_slot(), ToyCopy{.key = 2, .copy = &g_b}, Hold::TAKE);
		std::vector<int> told;
		const bool ended_freed = table.release([](const Table::Slot& slot) { return slot.payload.key == 1; },
		                                       [&](ToyCopy& copy, bool was_ended) { told.push_back(copy.key * (was_ended ? -1 : 1)); });
		expect(ended_freed).to_equal(true);
		expect(told).to_equal(std::vector<int>{-1});
		expect(g_retired).to_equal(std::vector<void*>{&g_a});
		expect(table.held()).to_equal(std::size_t{1});
	});

	it("ends the picked copies instead of freeing them when there is no room to retire them", _ {
		Table table;
		Table::Slot* slot = table.free_slot();
		const CopyHandle handle = table.install(*slot, ToyCopy{.key = 1, .copy = &g_c}, Hold::TAKE);
		g_room = false;
		const bool ended_freed = table.release([](const Table::Slot&) { return true; }, [](ToyCopy&, bool) {});
		expect(ended_freed).to_equal(false);
		expect(g_retired.empty()).to_equal(true);
		expect(table.at(handle) == nullptr).to_equal(true);
		expect(table.held()).to_equal(std::size_t{1});
	});
});
// clang-format on

CPPSPEC_SPEC(working_copy_table)
