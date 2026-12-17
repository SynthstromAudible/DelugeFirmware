#include "model/edits/set_kit_setting.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/settings.h"
#include "instruments/classic/sound_state.h"
#include "model/drum/drum.h"
#include "model/edits/edit.h"
#include "model/edits/set_engine_setting.h"
#include "model/instrument/kit.h"
#include "model/output.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "plugin/types/setting.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "project/instrument_slot.h"
#include "serialization/value.h"
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace deluge::edits {

namespace {

/// Whether @p rule holds for @p sound, read in its context as a kit row: the host contract's KIT_LANE playing a
/// SOUND_DRUM, its own sources and the plugged inputs.
bool ruleHolds(std::span<const deluge::plugin::SettingCondition> rule, ::Sound& sound) {
	if (rule.empty()) {
		return true;
	}
	uint8_t loaded = 0;
	for (uint8_t s = 0; s < kNumSources; ++s) {
		if (sound.sourceResources[s].hasAtLeastOneAudioFileLoaded()) {
			loaded |= static_cast<uint8_t>(1u << s);
		}
	}
	const deluge::plugin::SettingContext context{.owner = deluge::plugin::SettingContext::Owner::KitLane,
	                                             .instrument = deluge::plugin::SettingContext::Instrument::SoundDrum,
	                                             .audio_inputs_present =
	                                                 AudioEngine::micPluggedIn || AudioEngine::lineInPluggedIn,
	                                             .loaded_sources = loaded};
	const deluge::plugin::SettingReader reader{
	    .read =
	        [](const void* self, std::string_view path) {
		        return deluge::instruments::classic::held_setting(
		            *static_cast<const deluge::instruments::classic::SoundState*>(self), path);
	        },
	    .self = &sound.state()};
	return deluge::plugin::conditions_hold(rule, context, reader);
}

} // namespace

Error SetKitSetting::apply(Context& ctx) {
	drums_written_ = 0;
	Kit* kit = deluge::bridge::kitAt(ctx.song, kit_output_);
	const std::optional<deluge::serialization::Value> value =
	    deluge::instruments::classic::canonical_setting(path_, value_);
	if (kit == nullptr || !value) {
		return Error::UNSPECIFIED;
	}
	for (Drum* drum : kit->drums()) {
		if (drum->type != DrumType::SOUND) {
			continue;
		}
		auto& sound = *static_cast<SoundDrum*>(drum);
		const std::optional<deluge::project::SlotAddress> address = deluge::bridge::slotAddressOf(sound);
		const deluge::project::InstrumentSlot* slot = address ? ctx.model.resolveSlot(*address) : nullptr;
		if (slot == nullptr || !ruleHolds(fan_out_when_, sound)
		    || !deluge::instruments::classic::takes_setting(sound.state(), path_)
		    || !deluge::instruments::classic::allows_setting(sound.state(), path_, *value)) {
			continue;
		}
		if (commitEngineSetting(sound, slot, path_, *value, ctx.song) == Error::NONE) {
			drums_written_++;
		}
	}
	return Error::NONE;
}

} // namespace deluge::edits
