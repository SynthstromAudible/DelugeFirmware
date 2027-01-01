#pragma once

#include "base/error.h"
#include "model/edits/edit.h"

import deluge.midi.device;

namespace deluge::edits {

/// @brief Give every synth and sound kit row whose input is a cable that cable's velocity-to-level default, in every
///        clip it plays in -- the device menu's "for everything".
///
/// The device menu applies it as a setting step of its own, so its undo takes out the cables it made.
class SetVelocityToLevelEverywhere final : public Edit {
public:
	/// @param cable The cable whose default the inputs on it take.
	explicit SetVelocityToLevelEverywhere(const deluge::midi::Device& cable) : cable_(cable) {}

	/// @copydoc Edit::apply
	Error apply(Context& ctx) override;

private:
	const deluge::midi::Device& cable_;
};

} // namespace deluge::edits
