#include "ui/scenes/instrument_clip/words.h"

import std.compat;

import deluge.base.text.number_format;

namespace deluge::ui::scenes::instrument_clip {

NotePopup nudge_popup(bool several, int32_t offset) {
	if (several) {
		return {.text = offset >= 0 ? "Nudged notes right" : "Nudged notes left"};
	}
	return {.text = "Note nudge: " + deluge::base::text::int_text(offset)};
}

} // namespace deluge::ui::scenes::instrument_clip
