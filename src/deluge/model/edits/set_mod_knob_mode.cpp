#include "model/edits/set_mod_knob_mode.h"

#include "base/error.h"
#include "board_layout.hpp"
#include "model/edits/edit.h"
#include "model/output.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/song/song.h"
#include "project/setting_group.h"
#include "project/song_settings.h"
import std.compat;

namespace deluge::edits {

Error SetModKnobMode::apply(Context& ctx) {
	if (mode_ >= kNumModButtons) {
		return Error::UNSPECIFIED;
	}
	if (std::holds_alternative<project::SongAddress>(owner_)) {
		deluge::project::SongSettings after = ctx.song.settings();
		after.mod_knob_mode = mode_;
		ctx.song.writeSettings(after); // folds into the newest step
		return Error::NONE;
	}
	Output* output = deluge::bridge::outputWithId(ctx.song, std::get<project::TrackAddress>(owner_).output_id);
	if (output == nullptr) {
		return Error::UNSPECIFIED;
	}
	output->setModKnobMode(mode_); // the record and the engine field together
	return Error::NONE;
}

bool modKnobModeFor(KnobModeOwner owner, uint8_t mode) {
	if (currentSong == nullptr) {
		return false;
	}
	Context ctx{*currentSong, currentSong->project};
	SetModKnobMode edit{owner, mode};
	return deluge::edits::apply(ctx, edit) == Error::NONE;
}

} // namespace deluge::edits
