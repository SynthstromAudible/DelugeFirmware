// The one write path: every write of a lane's nodes happens inside a scope that says how the history holds it (an
// Edit's record, an undo's, a recording's commit, a load, a lane nothing has seen yet), or inside a scope that says the
// history cannot (an edit with no step), which clears it. A write in no scope is counted: specs keep the count at 0.
#include "project/lane_write_scope.h"
#include "project/param_automation.h"

#include <cstdint>
#include <optional>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::current_lane_write;
using deluge::project::DocAutoParam;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;
using deluge::project::reset_unscoped_lane_writes;
using deluge::project::set_render_tier_query;
using deluge::project::set_unrecorded_write_hook;
using deluge::project::unscoped_lane_writes;

namespace {

int g_hook_calls = 0;
bool g_on_render = false;

void count_hook() {
	++g_hook_calls;
}

bool on_render() {
	return g_on_render;
}

} // namespace

// clang-format off
describe lane_write_scope_spec_body("the one write path for a lane's nodes", ${
	before_each([] {
		reset_unscoped_lane_writes();
		g_hook_calls = 0;
		g_on_render = false;
		set_unrecorded_write_hook(count_hook);
		set_render_tier_query(on_render);
	});
	after_each([] {
		set_unrecorded_write_hook(nullptr);
		set_render_tier_query(nullptr);
	});

	it("counts a write made in no scope", _ {
		DocAutoParam lane;
		(void)lane.write_nodes();
		expect(unscoped_lane_writes()).to_equal(uint32_t{1});
	});

	it("does not count a write made in a scope", _ {
		const LaneWriteScope scope{LaneWrite::Edit};
		DocAutoParam lane;
		(void)lane.write_nodes();
		expect(unscoped_lane_writes()).to_equal(uint32_t{0});
	});

	it("names the innermost scope", _ {
		const LaneWriteScope outer{LaneWrite::Edit};
		{
			const LaneWriteScope inner{LaneWrite::Load};
			expect(current_lane_write()).to_equal(std::optional<LaneWrite>{LaneWrite::Load});
		}
		expect(current_lane_write()).to_equal(std::optional<LaneWrite>{LaneWrite::Edit});
	});

	it("has no scope outside every scope", _ {
		expect(current_lane_write()).to_equal(std::optional<LaneWrite>{});
	});

	it("calls the unrecorded-write hook once per scope", _ {
		{
			const LaneWriteScope scope{LaneWrite::Unrecorded};
			DocAutoParam lane;
			(void)lane.write_nodes();
			(void)lane.write_nodes();
		}
		expect(g_hook_calls).to_equal(1);
		{
			const LaneWriteScope scope{LaneWrite::Unrecorded};
			DocAutoParam lane;
			(void)lane.write_nodes();
		}
		expect(g_hook_calls).to_equal(2);
	});

	it("counts a runtime write as scoped and clears no history", _ {
		{
			const LaneWriteScope scope{LaneWrite::Runtime};
			DocAutoParam lane;
			(void)lane.write_nodes();
		}
		expect(unscoped_lane_writes()).to_equal(uint32_t{0});
		expect(g_hook_calls).to_equal(0);
	});

	it("does not call the hook for a scope that wrote nothing", _ {
		{ const LaneWriteScope scope{LaneWrite::Unrecorded}; }
		expect(g_hook_calls).to_equal(0);
	});

	it("opens a default scope only where no scope is open", _ {
		std::optional<LaneWrite> alone;
		{
			const deluge::project::DefaultWriteScope fresh{LaneWrite::Fresh};
			alone = current_lane_write();
		}
		std::optional<LaneWrite> nested;
		{
			const LaneWriteScope edit{LaneWrite::Unrecorded};
			const deluge::project::DefaultWriteScope load{LaneWrite::Load};
			nested = current_lane_write();
		}
		expect(std::pair{alone, nested}).to_equal(std::pair{std::optional{LaneWrite::Fresh}, std::optional{LaneWrite::Unrecorded}});
	});

	it("keeps the render's scopes apart from the interaction tier's", _ {
		const LaneWriteScope edit{LaneWrite::Edit};
		g_on_render = true;
		std::optional<LaneWrite> interaction;
		std::optional<LaneWrite> render;
		{
			// The render opens its own scope while the interaction tier's is open: each tier reads its own
			const LaneWriteScope take{LaneWrite::RecordingCommit};
			render = current_lane_write();
			g_on_render = false;
			interaction = current_lane_write();
			g_on_render = true;
		}
		const std::optional<LaneWrite> renderAfter = current_lane_write();
		g_on_render = false;
		expect(std::pair{interaction, render}).to_equal(std::pair{std::optional{LaneWrite::Edit}, std::optional{LaneWrite::RecordingCommit}});
		expect(renderAfter).to_equal(std::optional<LaneWrite>{});
		expect(current_lane_write()).to_equal(std::optional{LaneWrite::Edit});
	});

	it("leaves a write the render makes to its own copy uncounted", _ {
		g_on_render = true;
		DocAutoParam copy;
		(void)copy.write_nodes();
		expect(unscoped_lane_writes()).to_equal(uint32_t{0});
	});
});
// clang-format on

DELUGE_SPEC(lane_write_scope_spec, lane_write_scope_spec_body)
