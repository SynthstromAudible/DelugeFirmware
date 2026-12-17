// The render's reader of one output's arrangement instances, over a snapshot track's views. Its other source, an
// output's instance list, is read against these on every snapshot read in host runs (RS-TOPOLOGY-INSTANCES).

#include "model/topology/instance_list.h"

#include "model/topology/topology_snapshot.h"
#include "project/topology/ids.h"
#include <span>
#include <vector>

#include "cppspec.hpp"

namespace {

using deluge::model::InstanceList;
using deluge::model::InstanceView;
using deluge::project::InstanceId;

/// Three instances with a gap between the second and the third (144..191).
std::vector<InstanceView> three() {
	return {{.id = InstanceId{1}, .clip = nullptr, .pos = 0, .length = 96},
	        {.id = InstanceId{2}, .clip = nullptr, .pos = 96, .length = 48},
	        {.id = InstanceId{3}, .clip = nullptr, .pos = 192, .length = 96}};
}

} // namespace

// clang-format off
describe instance_list("deluge::model::InstanceList", ${
	it("finds the first instance at or after a position", _ {
		const std::vector<InstanceView> views = three();
		const InstanceList list{std::span<const InstanceView>{views}};
		expect(list.first_at_or_after(0)).to_equal(0);
		expect(list.first_at_or_after(1)).to_equal(1);
		expect(list.first_at_or_after(96)).to_equal(1);
		expect(list.first_at_or_after(300)).to_equal(3);
	});

	it("names the instance playing at a position, and none in a gap or past the end", _ {
		const std::vector<InstanceView> views = three();
		const InstanceList list{std::span<const InstanceView>{views}};
		expect(list.playing_at(0).value_or(-1)).to_equal(0);
		expect(list.playing_at(95).value_or(-1)).to_equal(0);
		expect(list.playing_at(96).value_or(-1)).to_equal(1);
		expect(list.playing_at(150).has_value()).to_equal(false);
		expect(list.playing_at(288).has_value()).to_equal(false);
		expect(list.from_snapshot()).to_equal(true);
	});

});
// clang-format on

CPPSPEC_SPEC(instance_list)
