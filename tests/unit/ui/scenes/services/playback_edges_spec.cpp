#include "ui/scenes/services/playback_edges.h"

#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace svc = deluge::ui::scenes::services;

// clang-format off
describe playback_edges("services::PlaybackEdges", ${
	it("reports each start and stop once", _ {
		svc::PlaybackEdges e;
		expect(e.observe(false)).not_().to_have_value();
		expect(e.observe(true)).to_equal(std::optional{svc::PlaybackEdge::Began});
		expect(e.observe(true)).not_().to_have_value();
		expect(e.observe(false)).to_equal(std::optional{svc::PlaybackEdge::Ended});
	});
});
// clang-format on

DELUGE_SPEC(playback_edges_spec, playback_edges)
