#include "ui/scenes/bind/setting_context.h"

#include <utility>
#include <variant>

namespace deluge::ui::scenes::bind {

plugin::SettingContext setting_context(const project::Song& /*model*/, project::SlotAddress slot,
                                       const SoundFacts& sound, const AudioFacts& audio) {
	using Owner = plugin::SettingContext::Owner;
	using Instrument = plugin::SettingContext::Instrument;
	const bool lane = slot.kind == project::SlotAddress::Kind::DRUM;
	return {.owner = lane ? Owner::KIT_LANE : Owner::TRACK,
	        .instrument = lane ? Instrument::SOUND_DRUM : Instrument::SYNTH,
	        .audio_inputs_present = audio.audio_inputs_present(),
	        .loaded_sources = sound.loaded_sources(slot)};
}

plugin::SettingContext setting_context(project::ChainAddress /*chain*/, ChainOwner owner) {
	using Owner = plugin::SettingContext::Owner;
	using Instrument = plugin::SettingContext::Instrument;
	switch (owner) {
	case ChainOwner::KIT:
		return {.owner = Owner::KIT, .instrument = Instrument::KIT};
	case ChainOwner::AUDIO_TRACK:
		return {.owner = Owner::TRACK, .instrument = Instrument::AUDIO};
	case ChainOwner::SONG:
		break;
	}
	return {.owner = Owner::SONG, .instrument = Instrument::NONE};
}

plugin::SettingContext setting_context(const project::Song& model, const project::SettingAddress& address,
                                       plugin::SettingContext::Instrument instrument, const AudioFacts& audio) {
	using Owner = plugin::SettingContext::Owner;
	using Instrument = plugin::SettingContext::Instrument;
	using project::SettingGroupId;
	// A kit lane is played by its drum, which its record names.
	const auto lane_of = [&](uint32_t drum_id) -> plugin::SettingContext {
		const project::DocDrum* drum = model.drum_structure.find(drum_id);
		const project::DrumType type = drum != nullptr ? drum->drum_type : project::DrumType::SOUND;
		return {.owner = Owner::KIT_LANE,
		        .instrument = type == project::DrumType::MIDI   ? Instrument::MIDI_DRUM
		                      : type == project::DrumType::GATE ? Instrument::GATE_DRUM
		                                                        : Instrument::SOUND_DRUM};
	};
	plugin::SettingContext context{.owner = Owner::CLIP, .instrument = instrument};
	switch (address.group) {
	case SettingGroupId::SONG:
		context = {.owner = Owner::SONG, .instrument = Instrument::NONE};
		break;
	case SettingGroupId::TRACK:
	case SettingGroupId::INSTRUMENT_DEVICE:
	case SettingGroupId::AUDIO_INPUT:
		context = {.owner = Owner::TRACK, .instrument = instrument};
		break;
	case SettingGroupId::LANE:
	case SettingGroupId::LANE_ARP:
		if (const auto* lane = std::get_if<project::LaneAddress>(&address.owner)) {
			context = lane_of(lane->drum_id);
		}
		break;
	case SettingGroupId::NOTE_ROW:
		if (const auto* row = std::get_if<project::NoteRowAddress>(&address.owner)) {
			const project::DocClip* clip = model.clip_structure.find(std::to_underlying(row->clip));
			const project::DocNoteRow* doc_row = clip != nullptr ? clip->find_row(row->row) : nullptr;
			if (doc_row != nullptr && doc_row->kit_row) {
				context = lane_of(std::to_underlying(*doc_row->kit_row));
			}
		}
		break;
	case SettingGroupId::AUDIO_CLIP:
		context = {.owner = Owner::CLIP, .instrument = Instrument::AUDIO};
		break;
	case SettingGroupId::CLIP:
	case SettingGroupId::CLIP_VALUES:
	case SettingGroupId::CLIP_ARP:
		break;
	case SettingGroupId::SOUND_ROUTING:
		if (const auto* lane = std::get_if<project::LaneAddress>(&address.owner)) {
			context = lane_of(lane->drum_id);
		}
		else {
			context = {.owner = Owner::TRACK, .instrument = instrument};
		}
		break;
	case SettingGroupId::DEVICE:
		context = {.owner = Owner::DEVICE, .instrument = Instrument::NONE};
		break;
	}
	context.audio_inputs_present = audio.audio_inputs_present();
	return context;
}

} // namespace deluge::ui::scenes::bind
