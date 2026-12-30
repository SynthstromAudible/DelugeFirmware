// A song's clip params: each clip's param manager, a record a copy of the store shares until either side writes it.
#include "project/clip_params.h"

#include "project/lane_write_scope.h"
#include "project/param_automation.h"
#include "project/unrecorded.h"

#include <vector>

#include "support/printers/param_state_printer.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::ClipParams;
using deluge::project::DocCable;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;

// clang-format off
describe clip_params_spec_body("a song's clip params", ${
	it("shares each manager with a copy, and a write unshares it", _ {
		const LaneWriteScope scope{LaneWrite::Load};
		ClipParams params;
		(void)params.write(1, deluge::project::kUnrecorded);
		ClipParams copy = params;
		copy.write(1, deluge::project::kUnrecorded).cables.push_back(DocCable{.depth = {7}, .polarity = 0});
		expect(params.find(1)->cables.size()).to_equal(std::size_t{0});
		expect(copy.find(1)->cables).to_equal(std::vector{DocCable{.depth = {7}, .polarity = 0}});
	});

	it("finds nothing for a clip with no manager", _ {
		const ClipParams params;
		expect(params.find(3)).to_be_null();
	});

	it("is equal to another holding the same managers, whichever versions hold them", _ {
		const LaneWriteScope scope{LaneWrite::Load};
		ClipParams a;
		ClipParams b;
		a.write(1, deluge::project::kUnrecorded).cables.push_back(DocCable{.depth = {7}, .polarity = 0});
		b.write(1, deluge::project::kUnrecorded).cables.push_back(DocCable{.depth = {7}, .polarity = 0});
		expect(a).to_equal(b);
	});
});
// clang-format on

DELUGE_SPEC(clip_params_spec, clip_params_spec_body)
