// project::StampedMap: a model map whose stamp is renewed by every change to which entries it holds, so a reader that
// kept a pointer into it knows when to look its entry up again.
#include "project/containers.h"

#include <cstdint>
#include <type_traits>
#include <utility>

#include "support/spec_main.h"

using deluge::project::StampedMap;

namespace {

using Map = StampedMap<uint32_t, int32_t>;

/// A map holding 1 → 10 and 2 → 20.
Map two_entries() {
	Map map;
	map.emplace(1U, 10);
	map.emplace(2U, 20);
	return map;
}

} // namespace

// clang-format off
describe stamped_map_spec_body("project::StampedMap", ${
	it("keeps its stamp through finds, walks and writes to a value", _ {
		Map map = two_entries();
		const uint32_t stamp = map.stamp();
		expect(map.find(1U)->second).to_equal(10);
		int32_t sum = 0;
		for (const auto& [key, value] : map) {
			sum += value;
		}
		expect(sum).to_equal(30);
		map.find(2U)->second = 21;
		expect(map.stamp()).to_equal(stamp);
	});

	it("renews its stamp at an insert, an erase, an extract and a clear", _ {
		Map map = two_entries();
		uint32_t stamp = map.stamp();
		map.emplace(3U, 30);
		expect(map.stamp()).not_().to_equal(stamp);
		stamp = map.stamp();
		map.try_emplace(4U, 40);
		expect(map.stamp()).not_().to_equal(stamp);
		stamp = map.stamp();
		map.erase(1U);
		expect(map.stamp()).not_().to_equal(stamp);
		stamp = map.stamp();
		auto node = map.extract(2U);
		expect(map.stamp()).not_().to_equal(stamp);
		stamp = map.stamp();
		map.insert(std::move(node));
		expect(map.stamp()).not_().to_equal(stamp);
		stamp = map.stamp();
		map.clear();
		expect(map.stamp()).not_().to_equal(stamp);
	});

	it("renews its stamp at a subscript, which may insert", _ {
		Map map = two_entries();
		const uint32_t stamp = map.stamp();
		map[5U] = 50;
		expect(map.stamp()).not_().to_equal(stamp);
		expect(map.size()).to_equal(3U);
	});

	it("renews its stamp when assigned, and a copy has a stamp of its own", _ {
		Map map = two_entries();
		const Map other = two_entries();
		const uint32_t stamp = map.stamp();
		map = other;
		expect(map.stamp()).not_().to_equal(stamp);
		const Map copy = map;
		expect(copy.stamp()).not_().to_equal(map.stamp());
		expect(copy.find(2U)->second).to_equal(20);
	});

	it("gives no way to change its entries that passes the stamp by", _ {
		// A std::map reference reaches emplace_hint, merge and std::erase_if, none of which renews the stamp
		expect(std::is_convertible_v<Map&, deluge::project::model_map<uint32_t, int32_t>&>).to_equal(false);
	});
});
// clang-format on

DELUGE_SPEC(stamped_map_spec, stamped_map_spec_body)
