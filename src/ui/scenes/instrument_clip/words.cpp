#include "ui/scenes/instrument_clip/words.h"

#include <string>

namespace deluge::ui::scenes::instrument_clip {

NotePopup nudge_popup(bool several, int32_t offset) {
	if (several) {
		return {.text = offset >= 0 ? "Nudged notes right" : "Nudged notes left"};
	}
	return {.text = "Note nudge: " + std::to_string(offset)};
}

NotePopup drum_name_popup(std::optional<std::string_view> name) {
	return {.text = std::string{name.value_or("NONE")}};
}

} // namespace deluge::ui::scenes::instrument_clip
