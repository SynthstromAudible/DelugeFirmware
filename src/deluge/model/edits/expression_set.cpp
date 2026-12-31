#include "model/edits/expression_set.h"

#include "base/error.h"
#include "model/edits/param_address_for.h"
#include "model/edits/structure_write.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "project/param_address.h"

import std.compat;

namespace deluge::edits {

bool make_expression_set(::Song& song, const project::ParamAddress& lane) {
	if (!bridge::expression_set_missing(song, lane)) {
		return true;
	}
	(void)in_structure_step(song, [&]() -> StructureWrite {
		if (!bridge::ensure_expression_set(song, lane)) {
			return {.error = Error::INSUFFICIENT_RAM};
		}
		// The set's store moves into its manager record's part, which the step's manager pair then holds
		if (const std::optional<bridge::LaneTarget> target = bridge::lane_exact_found(song, lane)) {
			(void)relocateAndResolve(*target);
		}
		return {.changed = true};
	});
	return !bridge::expression_set_missing(song, lane);
}

} // namespace deluge::edits
