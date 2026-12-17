/// @file
/// @brief The instrument clip scene's screen: the clip's output's kind and name, and the clip's line.

#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/views/oled/clip_name.h"
#include "ui/widgets/oled/scroll_text.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::ui::scenes::instrument_clip {

std::optional<views::oled::ClipNameScreen> InstrumentClipScene::present_name() const {
	if (!clip_ || ports_ == nullptr || ports_->clip_screen == nullptr) {
		return std::nullopt;
	}
	const bind::ClipScreenName name = ports_->clip_screen->name(*clip_);
	return views::oled::ClipNameScreen{.type_text = name.type_text,
	                                   .name = name.name,
	                                   .info = name.info,
	                                   .still = ports_->transport != nullptr && ports_->transport->clocks_active()};
}

std::string InstrumentClipScene::name_key(const std::optional<views::oled::ClipNameScreen>& name) {
	if (!name) {
		return {};
	}
	std::string key;
	for (const std::string_view part : {name->type_text, name->name, name->info}) {
		key.append(part);
		key.push_back('\n');
	}
	return key;
}

bool InstrumentClipScene::whole_screen_rendered(uint32_t now_ms) {
	const bool name_moved = widgets::oled::restart_scroll(name_scroll_, now_ms);
	const bool info_moved = widgets::oled::restart_scroll(info_scroll_, now_ms);
	return name_moved || info_moved || name_key(present_name()) != shown_name_;
}

} // namespace deluge::ui::scenes::instrument_clip
