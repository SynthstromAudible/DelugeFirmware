// Records of shared parts: a record's copy shares every part and a write copies only the part it changes, and an undo
// puts back, part by part, what a step changed, refusing where a part it changed has changed since.
#include "project/containers.h"
#include "project/controller_mapping.h"
#include "project/doc_drum.h"
#include "project/parts.h"

#include "model_hooks_for_tests.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <new>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::changed_bytes;
using deluge::project::KeyedList;
using deluge::project::model_map;
using deluge::project::Part;
using deluge::project::PartArray;
using deluge::project::parts_cover;
using deluge::project::put_back3;
using deluge::project::restore3;
using deluge::project::test::counts;

namespace {

struct Name {
	std::string text;
	bool operator==(const Name&) const = default;
};

struct Level {
	int32_t value{0};
	bool operator==(const Level&) const = default;
};

struct Item {
	uint32_t id{0};
	int32_t pos{0};
	int32_t length{1};
	bool operator==(const Item&) const = default;
};

using Items = KeyedList<Item, &Item::id, &Item::pos>;

/// @brief A record of parts: a plain id, two parts, a map and a sorted list held by value.
struct R {
	uint32_t id{0};
	Part<Name> name;
	Part<Level> level;
	model_map<uint8_t, int32_t> by_key;
	Items items;

	auto parts() { return std::tie(id, name, level, by_key, items); }
	[[nodiscard]] auto parts() const { return std::tie(id, name, level, by_key, items); }
	bool operator==(const R&) const = default;

	/// @return Whether no two items overlap.
	friend bool validate(const R& r) {
		const Item* last = nullptr;
		for (const Item& item : r.items) {
			if (last != nullptr && last->pos + last->length > item.pos) {
				return false;
			}
			last = &item;
		}
		return true;
	}
};

static_assert(parts_cover<R>());

/// @brief A record whose parts() leaves out a member that fits in its tail padding.
struct Gap {
	int32_t a{0};
	uint8_t b{0};
	uint8_t left_out{0};
	auto parts() { return std::tie(a, b); }
	[[nodiscard]] auto parts() const { return std::tie(a, b); }
};

/// @brief A record of one array of shared entries, restored index by index.
struct Knobs {
	PartArray<int32_t> ccs;
	auto parts() { return std::tie(ccs); }
	[[nodiscard]] auto parts() const { return std::tie(ccs); }
	bool operator==(const Knobs&) const = default;
};

/// @return Knobs holding @p values.
Knobs knobs(std::initializer_list<int32_t> values) {
	Knobs k;
	for (const int32_t v : values) {
		k.ccs.push_back(v);
	}
	return k;
}

/// @return @p k's values.
std::vector<int32_t> values(const Knobs& k) {
	return {k.ccs.begin(), k.ccs.end()};
}

/// @brief A record holding name @p name, level @p level, key 1 at 10 and items 1 (at 0) and 2 (at 10).
R made(const std::string& name, int32_t level) {
	R r;
	r.name.write().text = name;
	r.level.write().value = level;
	r.by_key[1] = 10;
	r.items.insert(Item{.id = 1, .pos = 0});
	r.items.insert(Item{.id = 2, .pos = 10});
	return r;
}

} // namespace

// clang-format off
describe parts_spec_body("a record of shared parts", ${
	it("a copy shares every part; a write copies only its part", _ {
		R r = made("a", 1);
		R copy = r;
		copy.name.write().text = "b";
		expect(&*copy.level).to_equal(&*r.level);
		expect(&*copy.name).not_().to_equal(&*r.name);
		expect(std::pair{r.name->text, copy.name->text}).to_equal(std::pair{std::string{"a"}, std::string{"b"}});
	});

	it("writes a part nothing else holds in place", _ {
		R r = made("a", 1);
		const Name* before = &*r.name;
		r.name.write().text = "b";
		expect(&*r.name).to_equal(before);
	});

	it("puts back a part the step changed", _ {
		const R before = made("a", 1);
		R after = before;
		after.name.write().text = "b";
		const auto restored = restore3(before, after, after);
		expect(restored.has_value()).to_be_true();
		expect(restored->name->text).to_equal(std::string{"a"});
		expect(restored->name.version()).to_equal(before.name.version());
	});

	it("keeps a part changed since that the step did not change", _ {
		const R before = made("a", 1);
		R after = before;
		after.name.write().text = "b";
		R current = after;
		current.level.write().value = 4;
		const auto restored = restore3(before, after, current);
		expect(std::pair{restored->name->text, restored->level->value}).to_equal(std::pair{std::string{"a"}, 4});
	});

	it("clashes on a part changed by both", _ {
		const R before = made("a", 1);
		R after = before;
		after.name.write().text = "b";
		R current = after;
		current.name.write().text = "c";
		expect(restore3(before, after, current).has_value()).to_be_false();
	});

	it("a part already back is no clash", _ {
		const R before = made("a", 1);
		R after = before;
		after.name.write().text = "b";
		const auto restored = restore3(before, after, before);
		expect(restored->name->text).to_equal(std::string{"a"});
	});

	it("a plain field the step changed goes back, and clashes when changed since", _ {
		const R before = made("a", 1);
		R after = before;
		after.id = 7;
		expect(restore3(before, after, after)->id).to_equal(0U);
		R current = after;
		current.id = 9;
		expect(restore3(before, after, current).has_value()).to_be_false();
	});

	it("a write to a drum's name shares its instrument and controls", _ {
		deluge::project::DocDrum drum;
		drum.instrument.write().emplace();
		const deluge::project::DocDrum copy = drum;
		drum.identity.write().name = "KICK";
		expect(&*drum.instrument).to_equal(&*copy.instrument);
		expect(&*drum.controls).to_equal(&*copy.controls);
		expect(copy.identity->name).to_equal(std::string{});
	});

	it("a drum record counts the heap its instrument holds", _ {
		deluge::project::DocDrum drum;
		drum.instrument.write().emplace();
		const std::size_t bare = drum.heap_bytes();
		drum.instrument.write()->plugin = std::string(96, 'x');
		expect(drum.heap_bytes()).to_equal(bare + drum.instrument->plugin.capacity());
	});

	it("restores a drum part by part", _ {
		deluge::project::DocDrum before;
		before.identity.write().name = "A";
		deluge::project::DocDrum after = before;
		after.identity.write().name = "B";
		deluge::project::DocDrum current = after;
		current.controls.write().push_back(deluge::project::ControllerMapping{});
		const auto restored = restore3(before, after, current);
		expect(restored.has_value()).to_be_true();
		expect(restored->identity->name).to_equal(std::string{"A"});
		expect(&*restored->controls).to_equal(&*current.controls);
	});

	it("restores a map by key", _ {
		const R before = made("a", 1);
		R after = before;
		after.by_key[1] = 11;
		after.by_key[3] = 30;
		R current = after;
		current.by_key[2] = 20;
		const auto restored = restore3(before, after, current);
		expect(restored->by_key).to_equal(model_map<uint8_t, int32_t>{{1, 10}, {2, 20}});
	});

	it("restores a key the step erased", _ {
		const R before = made("a", 1);
		R after = before;
		after.by_key.erase(1);
		const auto restored = restore3(before, after, after);
		expect(restored->by_key).to_equal(model_map<uint8_t, int32_t>{{1, 10}});
	});

	it("clashes on a key changed by both", _ {
		const R before = made("a", 1);
		R after = before;
		after.by_key[1] = 11;
		R current = after;
		current.by_key[1] = 12;
		expect(restore3(before, after, current).has_value()).to_be_false();
	});

	it("restores a list by key and keeps its order", _ {
		const R before = made("a", 1);
		R after = before;
		after.items.write(1)->pos = 20;
		after.items.sort();
		R current = after;
		current.items.insert(Item{.id = 3, .pos = 5});
		const auto restored = restore3(before, after, current);
		expect(restored.has_value()).to_be_true();
		std::vector<std::pair<uint32_t, int32_t>> order;
		for (const Item& item : restored->items) {
			order.emplace_back(item.id, item.pos);
		}
		expect(order).to_equal(std::vector<std::pair<uint32_t, int32_t>>{{1, 0}, {3, 5}, {2, 10}});
	});

	it("a result the record's validate refuses is a clash", _ {
		const R before = made("a", 1);
		R after = before;
		after.items.write(1)->pos = 20;
		after.items.sort();
		R current = after;
		current.items.insert(Item{.id = 3, .pos = 0, .length = 5});
		expect(restore3(before, after, current).has_value()).to_be_false();
	});

	it("a member left out of parts() is found, though it fits in padding", _ {
		expect(parts_cover<Gap>()).to_equal(false);
	});

	it("counts the bytes of the changed parts only", _ {
		const R before = made("a", 1);
		R after = before;
		after.level.write().value = 2;
		const std::size_t level_only = changed_bytes(before, after);
		after.name.write().text = std::string(200, 'x');
		expect(level_only).to_be_less_than(changed_bytes(before, after));
		expect(changed_bytes(before, before)).to_equal(0UZ);
	});

	it("a write that cannot copy leaves the part as it was", _ {
		const R r = made("a", 1);
		R copy = r;
		const auto held = copy.name.version();
		counts.fail_next_allocation = true;
		bool threw = false;
		try {
			copy.name.write().text = "b";
		} catch (const std::bad_alloc&) {
			threw = true;
		}
		counts.fail_next_allocation = false;
		expect(threw).to_be_true();
		expect(copy.name.version()).to_equal(held);
		expect(copy.name->text).to_equal(std::string{"a"});
	});

	it("swaps a part as one guarded edit", _ {
		const R r = made("a", 1);
		R copy = r;
		const int edits = counts.edits;
		const int unguarded = counts.unguarded_edits;
		copy.name.write().text = "b";
		expect(std::pair{counts.edits - edits, counts.unguarded_edits - unguarded}).to_equal(std::pair{1, 0});
	});

	it("a default part holds a default payload without allocating", _ {
		const int allocations = counts.allocations;
		const Part<Level> part;
		expect(std::pair{part->value, counts.allocations - allocations}).to_equal(std::pair{0, 0});
	});
	it("restores an array index by index while its length holds", _ {
		const Knobs before = knobs({1, 2, 3});
		Knobs after = before;
		after.ccs.write(0) = 10;
		Knobs current = after;
		current.ccs.write(2) = 30;
		expect(values(*restore3(before, after, current))).to_equal(std::vector<int32_t>{1, 2, 30});
	});

	it("an array the step resized goes back whole, and clashes when changed since", _ {
		const Knobs before = knobs({1, 2});
		Knobs after = before;
		after.ccs.push_back(3);
		expect(values(*restore3(before, after, after))).to_equal(std::vector<int32_t>{1, 2});
		Knobs current = after;
		current.ccs.write(0) = 9;
		expect(restore3(before, after, current).has_value()).to_be_false();
	});

	it("a part holding a range reads as the range", _ {
		Part<std::vector<int32_t>> part;
		part.write().push_back(4);
		expect(std::pair{part.size(), part[0]}).to_equal(std::pair{1UZ, 4});
		int32_t sum = 0;
		for (const int32_t v : part) {
			sum += v;
		}
		expect(sum).to_equal(4);
	});
	it("put_back3 puts back every part nothing changed since", _ {
		const R before = made("a", 1);
		R after = before;
		after.name.write().text = "b";
		after.level.write().value = 2;
		const R back = put_back3(before, after, after);
		expect(std::pair{back.name->text, back.level->value}).to_equal(std::pair{std::string{"a"}, 1});
	});

	it("put_back3 keeps a part changed since and puts back the rest", _ {
		const R before = made("a", 1);
		R after = before;
		after.name.write().text = "b";
		after.level.write().value = 2;
		R current = after;
		current.name.write().text = "c";
		const R back = put_back3(before, after, current);
		expect(std::pair{back.name->text, back.level->value}).to_equal(std::pair{std::string{"c"}, 1});
	});

	it("put_back3 keeps a whole-value record changed since", _ {
		expect(put_back3(Level{.value = 1}, Level{.value = 2}, Level{.value = 3}).value).to_equal(3);
		expect(put_back3(Level{.value = 1}, Level{.value = 2}, Level{.value = 2}).value).to_equal(1);
	});

	it("put_back3 puts back a keyed entry added by the step, unless it changed since", _ {
		const R before = made("a", 1);
		R after = before;
		after.items.insert(Item{.id = 3, .pos = 30});
		after.items.insert(Item{.id = 4, .pos = 40});
		R current = after;
		current.items.write(4)->length = 5;
		const R back = put_back3(before, after, current);
		expect(std::pair{back.items.find(3U) == nullptr, back.items.find(4U) != nullptr}).to_equal(std::pair{true, true});
	});
});
// clang-format on

DELUGE_SPEC(parts_spec, parts_spec_body)
