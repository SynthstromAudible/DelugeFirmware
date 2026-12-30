#include "support/model_fixture.h"

#include "effects/state.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/sound_state.h"
#include "plugin/state_handle.h"
#include "project/clip_address.h"
#include "project/doc_note_row.h"
#include "project/drum_type.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/setting_group.h"
#include "project/topology/ids.h"
#include "project/unrecorded.h"

#include <utility>

import deluge.serialization.value;

namespace deluge::ui::scenes::bind::test {

ModelFixture::ModelFixture() {
	host.tracks.bend_main = kDeviceBendRange;
	host.tracks.bend_mpe = kDeviceBendRangeMpe;
	(void)song.output_structure.write(kSynth.id, deluge::project::kUnrecorded);
	(void)song.drum_structure.write(kDrum.id, deluge::project::kUnrecorded);
	set_state(kSynth, instruments::classic::SoundState{});
	set_state(kDrum, instruments::classic::SoundState{});
	for (const project::ChainAddress chain : {kKitChain, kAudioChain}) {
		(*song.output_structure.write(chain.id, deluge::project::kUnrecorded)).effects.write() = project::FxChain{};
	}
	for (const project::ChainAddress chain : {kKitChain, kAudioChain, kMasterChain}) {
		host.tracks.chains[FakeTrackFacts::chain_key(chain)] = effects::EffectStates{};
	}
	for (const project::TrackAddress track : {kMidiTrack, kCvTrack, kAudioTrack}) {
		(void)(*song.output_structure.write(track.output_id, deluge::project::kUnrecorded));
	}
	(void)project::write_setting(song, {project::SettingGroupId::INSTRUMENT_DEVICE, kCvTrack}, "channel",
	                             serialization::Value::make_integer(2), deluge::project::kUnrecorded);
	for (const project::ClipAddress clip : {kSynthClip, kMidiClip, kKitClip}) {
		song.clip_structure.getOrCreate(clip.clip_id).fields.values.arp.emplace();
	}
	(void)song.audio_clip_structure.write(kAudioClip.clip_id, deluge::project::kUnrecorded);
	(void)(*song.output_structure.write(kKit, deluge::project::kUnrecorded));
	(*song.drum_structure.write(kSoundLane.drum_id, deluge::project::kUnrecorded)).arp.write().emplace();
	for (const auto& [lane, type] :
	     {std::pair{kMidiLane, project::DrumType::MIDI}, std::pair{kGateLane, project::DrumType::GATE}}) {
		project::DocDrum& drum = (*song.drum_structure.write(lane.drum_id, deluge::project::kUnrecorded));
		drum.identity.write().drum_type = type;
		drum.arp.write().emplace();
	}
	project::DocNoteRow& row = song.clip_structure.getOrCreate(kKitClip.clip_id).note_rows.emplace_back();
	row.kit_row = project::KitRowId{kDrum.id};
	row.row_id = kSoundRow.row;
}

void ModelFixture::set_state(project::SlotAddress slot, const instruments::classic::SoundState& state) {
	host.sound.states[slot.id] = state;
	project::InstrumentSlot made{
	    .plugin = "deluge.instrument",
	    .state = plugin::StateHandle::of<instruments::classic::DelugeSynth>(instruments::classic::SoundState(state)),
	    .tick_magnitude = 1};
	if (slot.kind == project::SlotAddress::Kind::OUTPUT) {
		(*song.output_structure.write(slot.id, deluge::project::kUnrecorded)).instrument.write() = std::move(made);
	}
	else {
		(*song.drum_structure.write(slot.id, deluge::project::kUnrecorded)).instrument.write() = std::move(made);
	}
}

} // namespace deluge::ui::scenes::bind::test
