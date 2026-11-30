// scale_snapshot.h is the undo's only window onto engine rows: its header must stand alone, and the snapshot hold
// nothing but its private state, so that when note rows become model records only its insides change.
#include "model/edits/scale_snapshot.h"

#include "cppspec.hpp"

#include <type_traits>

using deluge::edits::ScaleSnapshot;

static_assert(!std::is_copy_constructible_v<ScaleSnapshot>, "a snapshot owns rows: it moves, it never copies");
static_assert(std::is_nothrow_move_constructible_v<ScaleSnapshot>);
static_assert(sizeof(ScaleSnapshot) == sizeof(void*), "the snapshot is one pointer to its private state");

// clang-format off
describe scale_snapshot_header("the scale snapshot's header", ${
	it("stands alone and holds only a pointer to its private state", _ {
		expect(sizeof(ScaleSnapshot)).to_equal(sizeof(void*));
	});
});
// clang-format on

CPPSPEC_SPEC(scale_snapshot_header)
