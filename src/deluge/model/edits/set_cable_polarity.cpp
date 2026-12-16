#include "model/edits/set_cable_polarity.h"

#include "base/error.h"
#include "instruments/classic/cables.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/patch/patch_cable_set.h"
#include "project/param_address.h"
#include "synth/modulation/cable.h"

#include <cstddef>
#include <optional>
#include <utility>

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
	if (std::optional<CableEdit> edit =
	        cables::set_polarity(ctx.song, owner, *index, static_cast<deluge::synth::CablePolarity>(polarity_))) {
		recordCableEdit(owner, std::move(*edit));
	}
	return Error::NONE;
}

} // namespace deluge::edits
