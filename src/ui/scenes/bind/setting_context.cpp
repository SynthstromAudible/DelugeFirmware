#include "ui/scenes/bind/setting_context.h"
#include "plugin/types/setting.h"
#include "project/doc_clip.h"
#include "project/doc_drum.h"
#include "project/doc_note_row.h"
#include "project/drum_type.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/note_address.h"
#include "project/setting_group.h"
#include "project/song.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/sound_facts.h"
#include "ui/scenes/bind/target.h"

#include <cstdint>
#include <utility>
#include <variant>

namespace deluge::ui::scenes::bind {

plugin::SettingContext setting_context(const project::Song& /*model*/, project::SlotAddress slot,
                                       const SoundFacts& sound, const AudioFacts& audio) {
	using Owner = plugin::SettingContext::Owner;
	using Instrument = plugin::SettingContext::Instrument;
	const bool lane = slot.kind == project::SlotAddress::Kind::DRUM;
	return {.owner = lane ? Owner::KitLane : Owner::Track,
	        .instrument = lane ? Instrument::SoundDrum : Instrument::Synth,
	        .audio_inputs_present = audio.audio_inputs_present(),
	        .loaded_sources = sound.loaded_sources(slot)};
}

plugin::SettingContext setting_context(project::ChainAddress /*chain*/, ChainOwner owner) {
	using Owner = plugin::SettingContext::Owner;
	using Instrument = plugin::SettingContext::Instrument;
	switch (owner) {
	case ChainOwner::Kit:
		return {.owner = Owner::Kit, .instrument = Instrument::Kit};
	case ChainOwner::AudioTrack:
		return {.owner = Owner::Track, .instrument = Instrument::Audio};
	case ChainOwner::Song:
		break;
	}
	return {.owner = Owner::Song, .instrument = Instrument::None};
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
		Instrument drum_instrument = Instrument::SoundDrum;
		if (type == project::DrumType::MIDI) {
			drum_instrument = Instrument::MidiDrum;
		}
		else if (type == project::DrumType::GATE) {
			drum_instrument = Instrument::GateDrum;
		}
		return {.owner = Owner::KitLane, .instrument = drum_instrument};
	};
	plugin::SettingContext context{.owner = Owner::Clip, .instrument = instrument};
	switch (address.group) {
	case SettingGroupId::SONG:
		context = {.owner = Owner::Song, .instrument = Instrument::None};
		break;
	case SettingGroupId::TRACK:
	case SettingGroupId::INSTRUMENT_DEVICE:
	case SettingGroupId::AUDIO_INPUT:
		context = {.owner = Owner::Track, .instrument = instrument};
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
		context = {.owner = Owner::Clip, .instrument = Instrument::Audio};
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
			context = {.owner = Owner::Track, .instrument = instrument};
		}
		break;
	case SettingGroupId::DEVICE:
		context = {.owner = Owner::Device, .instrument = Instrument::None};
		break;
	}
	context.audio_inputs_present = audio.audio_inputs_present();
	return context;
}

} // namespace deluge::ui::scenes::bind
