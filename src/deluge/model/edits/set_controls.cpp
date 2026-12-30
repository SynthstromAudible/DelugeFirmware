#include "model/edits/set_controls.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/controls_bridge.h"
#include "project/controller_mapping.h"
import std;

namespace deluge::edits {

Error SetControls::apply(Context& ctx) {
	std::vector<deluge::project::ControllerMapping>* record =
	    ctx.model.write_controls(owner_, deluge::edits::recorder());
	if (record == nullptr || !deluge::bridge::effectsOwnerAt(ctx.song, owner_)) {
		return Error::UNSPECIFIED;
	}
	if (::Sound* sound = deluge::bridge::soundAt(ctx.song, owner_)) { // only a sound has mod knobs
		deluge::bridge::applyControls(*sound, controls_);
	}
	*record = controls_;
	return Error::NONE;
}

} // namespace deluge::edits
