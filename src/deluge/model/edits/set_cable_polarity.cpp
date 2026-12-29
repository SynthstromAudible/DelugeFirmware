#include "model/edits/set_cable_polarity.h"

#include "base/error.h"
#include "instruments/classic/cables.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/project_bridge/param_stack.h"
#include "project/param_address.h"

import std.compat;
import deluge.instruments.classic.patch;

namespace deluge::edits {

Error SetCablePolarity::apply(Context& ctx) {
	const project::ParamAddress owner{cable_.owner, project::ParamSpace::ENGINE, {}, cable_.clip_id};
	if (!bridge::sound_lane_exact(ctx.song, owner) || !instruments::classic::is_cable_depth(cable_.id)) {
		return Error::UNSPECIFIED;
	}
	const std::optional<size_t> index = cables::index_of_depth(cables::list_at(ctx.song, owner), cable_.id);
	if (!index) {
		return Error::UNSPECIFIED;
	}
	(void)cableEditInStep(ctx.song, owner, std::nullopt, [&] {
		return cables::set_polarity(ctx.song, owner, *index,
		                            static_cast<deluge::instruments::classic::patch::CablePolarity>(polarity_));
	});
	return Error::NONE;
}

} // namespace deluge::edits
