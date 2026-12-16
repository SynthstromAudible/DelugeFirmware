#include "ui/scenes/bind/chain_reader.h"

#include "effects/settings.h"
#include "plugin/types/setting.h"
#include "project/fx_chain.h"
#include "project/song.h"
#include "ui/scenes/bind/ports/track_facts.h"
#include <cstdint>
#include <optional>
#include <string_view>

namespace deluge::ui::scenes::bind {

ChainReader::ChainReader(const project::Song& model, project::ChainAddress chain, const TrackFacts& tracks) {
	if (model.resolveChain(chain) != nullptr) {
		effects_ = tracks.chain_effects(chain);
	}
}

std::optional<int32_t> ChainReader::read(std::string_view path) const {
	return effects_ != nullptr ? effects::held_effect_setting(*effects_, path) : std::nullopt;
}

plugin::SettingReader ChainReader::reader() const {
	return {.read = [](const void* self,
	                   std::string_view path) { return static_cast<const ChainReader*>(self)->read(path); },
	        .self = this};
}

} // namespace deluge::ui::scenes::bind
