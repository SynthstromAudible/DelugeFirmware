#include "ui/scenes/instrument_clip/words.h"

#include "gui/l10n/strings.h"
#include "ui/scenes/l10n_bridge.h"

#include <string>
#include <utility>

namespace deluge::ui::scenes::instrument_clip {

namespace {

/// Legacy's `PopupType::QUANTIZE` (`shell/notices.h` numbers them).
constexpr uint8_t kPopupTypeQuantize = 8;

std::string_view text(l10n::String id) {
	return text_lookup(static_cast<uint16_t>(id));
}

std::string_view reach_words(int32_t direction, QuantizeReach reach) {
	if (reach == QuantizeReach::Held) {
		return text(direction >= 0 ? l10n::String::STRING_FOR_QUANTIZE : l10n::String::STRING_FOR_HUMANIZE);
	}
	return text(direction >= 0 ? l10n::String::STRING_FOR_QUANTIZE_ALL : l10n::String::STRING_FOR_HUMANIZE_ALL);
}

} // namespace

NotePopup quantize_start_popup(int32_t direction, QuantizeReach reach) {
	return {.text = std::string{reach_words(direction, reach)}, .popup_type = kPopupTypeQuantize};
}

NotePopup quantize_popup(int32_t amount, QuantizeReach reach) {
	std::string words{reach_words(amount, reach)};
	words += ' ';
	words += std::to_string((amount < 0 ? -amount : amount) * 10);
	words += '%';
	return {.text = std::move(words), .popup_type = kPopupTypeQuantize};
}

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
