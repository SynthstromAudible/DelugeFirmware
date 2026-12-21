#include "model/edits/arp_setting_for.h"
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/song/song.h"
#include "plugin/types/arp.h"
#include "plugin/types/setting.h"
#include "project/clip_address.h"
#include "project/lane_write_scope.h"

#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/model_log.h"
#include "model/project_bridge/arp_bridge.h"
#include "model/project_bridge/setting_projection.h"
#include "model/song/clip_iterators.h"
#include "modulation/arpeggiator.h"
#include "project/setting_group.h"
#include "serialization/value.h"

import std.compat;

using namespace deluge::log::literals;
using deluge::model::model_log;

namespace deluge::edits {

using deluge::project::SettingGroupId;

void clipArpSettingFor(::InstrumentClip& clip, std::string_view path, serialization::Value value) {
	if (currentSong == nullptr) {
		model_log::info("setting refused, no song: {}"_f,
		                std::string_view{path.data(), static_cast<std::size_t>(static_cast<int>(path.size()))});
		return;
	}
	if (const std::optional<deluge::project::ClipAddress> address = deluge::bridge::clipAddressOf(clip, *currentSong)) {
		deluge::bridge::seedArpRecord(clip.docClip_->values.arp, clip.arpSettings,
		                              deluge::bridge::arpHostValuesAreSettings({.clip = &clip}));
		applySettingEdit({SettingGroupId::CLIP_ARP, *address}, path, std::move(value));
		return;
	}
	if (settingRefused(SettingGroupId::CLIP_ARP, path, value)) {
		return;
	}
	if (deluge::bridge::applyArpSetting(clip.arpSettings, {.clip = &clip}, *currentSong, path, value) != Error::NONE) {
		model_log::info("setting refused: {} = {}"_f,
		                deluge::site::capped<40>(
		                    std::string_view{path.data(), static_cast<std::size_t>(static_cast<int>(path.size()))}),
		                deluge::site::capped<40>(value.str().c_str()));
	}
}

void laneArpSettingFor(::Drum& drum, std::string_view path, serialization::Value value) {
	if (currentSong == nullptr) {
		model_log::info("setting refused, no song: {}"_f,
		                std::string_view{path.data(), static_cast<std::size_t>(static_cast<int>(path.size()))});
		return;
	}
	if (const std::optional<deluge::project::LaneAddress> lane = deluge::bridge::laneAddressOf(drum, *currentSong)) {
		if (drum.doc() != nullptr) {
			// The arp's record seeded from the arp before the Edit's first write
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Fresh};
			deluge::bridge::seedArpRecord(drum.writeDoc()->arp.write(), drum.arpSettings, drum.type != DrumType::SOUND);
		}
		applySettingEdit({SettingGroupId::LANE_ARP, *lane}, path, std::move(value));
		return;
	}
	if (settingRefused(SettingGroupId::LANE_ARP, path, value)) {
		return;
	}
	if (deluge::bridge::applyArpSetting(drum.arpSettings, {.drum = &drum, .kit = drum.kit}, *currentSong, path, value)
	    != Error::NONE) {
		model_log::info("setting refused: {} = {}"_f,
		                deluge::site::capped<40>(
		                    std::string_view{path.data(), static_cast<std::size_t>(static_cast<int>(path.size()))}),
		                deluge::site::capped<40>(value.str().c_str()));
	}
}

void arpSettingFor(::ArpeggiatorSettings& arp, std::string_view path, serialization::Value value) {
	if (currentSong == nullptr) {
		model_log::info("setting refused, no song: {}"_f,
		                std::string_view{path.data(), static_cast<std::size_t>(static_cast<int>(path.size()))});
		return;
	}
	for (::Clip* clip : AllClips::everywhere(currentSong)) {
		if (clip->type == ClipType::INSTRUMENT && &static_cast<::InstrumentClip*>(clip)->arpSettings == &arp) {
			clipArpSettingFor(*static_cast<::InstrumentClip*>(clip), path, std::move(value));
			return;
		}
	}
	for (::Output* first : {currentSong->live.media.first_output, currentSong->live.parked.parked().head()}) {
		for (::Output* output = first; output != nullptr; output = output->next) {
			if (output->type != OutputType::KIT) {
				continue;
			}
			for (::Drum* drum : static_cast<::Kit*>(output)->drums()) {
				if (&drum->arpSettings == &arp) {
					laneArpSettingFor(*drum, path, std::move(value));
					return;
				}
			}
		}
	}
	// An arp no clip or kit row of the song holds takes the value on its own, with no owner to silence.
	if (!settingRefused(SettingGroupId::CLIP_ARP, path, value)
	    && deluge::bridge::applyArpSetting(arp, {}, *currentSong, path, value) != Error::NONE) {
		model_log::info("setting refused: {} = {}"_f,
		                deluge::site::capped<40>(
		                    std::string_view{path.data(), static_cast<std::size_t>(static_cast<int>(path.size()))}),
		                deluge::site::capped<40>(value.str().c_str()));
	}
}

serialization::Value arpChoice(std::string_view path, int32_t index) {
	const plugin::SettingInfo* row = plugin::find_setting(plugin::kArpSettingRows, path);
	const auto choice =
	    index >= 0 && static_cast<size_t>(index) < row->choices.size() ? row->choices[index] : row->choices.front();
	return serialization::Value::make_text(std::string{choice});
}

} // namespace deluge::edits
