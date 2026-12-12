/// @file
/// @brief The instrument clip scene's screen: the clip's output's kind and name, and the clip's line.

#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

namespace deluge::ui::scenes::instrument_clip {

std::optional<views::oled::ClipNameScreen> InstrumentClipScene::present_name() const {
	if (!clip_ || ports_ == nullptr || ports_->clip_screen == nullptr) {
		return std::nullopt;
	}
	const bind::ClipScreenName name = ports_->clip_screen->name(*clip_);
	return views::oled::ClipNameScreen{.type_text = name.type_text, .name = name.name, .info = name.info};
}

} // namespace deluge::ui::scenes::instrument_clip
