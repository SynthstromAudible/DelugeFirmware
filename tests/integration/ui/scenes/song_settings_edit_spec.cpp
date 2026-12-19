/// @file
/// @brief `SetSetting` over a booted song: each setting group's Edit writes its record, then projects it onto the
///        engine object, and the `*SettingFor` helpers reach an owner outside the song through its setter alone.

#include "arp/params.h"
#include "definitions_cxx.hpp"
#include "effects/reverb.h"
#include "extern.h"
#include "gui/ui/menu_view_of.h"
#include "gui/views/instrument_clip_root.h"
#include "instruments/classic/state_access.h"
#include "io/midi/midi_engine.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip_array.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/edits/arp_setting_for.h"
#include "model/edits/bend_range_for.h"
#include "model/edits/edit.h"
#include "model/edits/set_setting.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/setting_projection.h"
#include "model/song/song.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/sync.h"
#include "plugin/types/setting.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "project/clip_address.h"
#include "project/groove.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"
#include "project/reverb_settings.h"
#include "project/setting_group.h"
#include "project/song_codec.h"
#include "project/structure_codec.h"
#include "storage/storage_manager.h"
#include "support/scale_presets.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/nodes/roots.h"
#include "ui/scenes/menu/nodes/sound_actions.h"
#include "ui/scenes/menu/nodes/sound_arp.h"
#include "ui/scenes/menu/nodes/sound_voice.h"

// Before <cppspec.hpp>: it #defines `it`, which collides with locals named `it` in the project headers.
#include "support/menu_engine.h"
#include "support/midi_out_tap.h"
#include "support/oracle_table.h"
#include "support/printers/arp_record_printer.h"
#include "support/printers/groove_printer.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "support/current_song.h"
#include "support/menu_context.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace spec = deluge::ui::scenes::spec;

using deluge::project::SettingAddress;
using deluge::project::SettingGroupId;
using deluge::project::SongAddress;
using deluge::serialization::Value;

namespace {

const SettingAddress kSong{SettingGroupId::SONG, SongAddress{}};

/// @brief The record's value at @p path, as text.
std::string recorded(::Song& song, const SettingAddress& address, std::string_view path) {
	const auto value = deluge::project::read_setting(song.project, address, path);
	return value ? value->str() : std::string{"<none>"};
}

/// @brief @p output's address in its track (@p path "name") or instrument-device group.
SettingAddress track_of(::Song& song, ::Output& output, std::string_view path) {
	return {deluge::bridge::trackGroupOf(path), *deluge::bridge::trackAddressOf(output, song)};
}

/// @brief The engine copy's value at @p path, as text.
std::string projected(::Song& song, const SettingAddress& address, std::string_view path) {
	const auto value = deluge::bridge::engineSettingValue(song, address, path);
	return value ? value->str() : std::string{"<none>"};
}

spec::OracleTable& table() {
	return spec::OracleTable::named("song_settings_edit");
}

/// @brief Make @p f's clip the one its instrument plays.
void activate(spec::SongFixture& f) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip));
}

/// @brief Hold a note in @p arp, as a key held into a playing arp does.
void holdNote(ArpeggiatorBase& arp, ArpeggiatorSettings& settings) {
	ArpReturnInstruction instruction;
	arp.noteOn(&settings, 60, 100, &instruction, MIDI_CHANNEL_NONE, zeroMPEValues);
}

/// @brief Whether MIDI went out on DIN since the last call.
bool midiQueued() {
	return !spec::midi_out::take().empty();
}

} // namespace

// clang-format off
describe song_settings_edit("SetSetting", $ {
	it("writes the record and projects it onto the song", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::edits::songSettingFor("swingInterval", Value::make_integer(5));
		expect(recorded(*f.song, kSong, "swingInterval")).to_equal(std::string{"5"});
		expect(projected(*f.song, kSong, "swingInterval")).to_equal(std::string{"5"});
	});

	it("refuses a value outside the row and leaves the record and the song as they were", _ {
		spec::SongFixture f = spec::make_synth_song();
		const deluge::project::Groove before = f.song->project.groove;
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetSetting edit{kSong, "swingInterval", Value::make_integer(99)};
		expect(static_cast<int>(deluge::edits::apply(ctx, edit))).to_equal(static_cast<int>(Error::UNSPECIFIED));
		expect(f.song->project.groove).to_equal(before);
	});
	it("projects every reverb path onto the engine and flags a parameter update", _ {
		spec::SongFixture f = spec::make_synth_song();
		for (const auto& row : deluge::project::table_of(SettingGroupId::SONG)) {
			if (!row.path.starts_with("reverb/")) {
				continue;
			}
			const std::string v = std::to_string(row.max);
			AudioEngine::mustUpdateReverbParamsBeforeNextRender = false;
			deluge::edits::songSettingFor(row.path, Value::make_integer(row.max));
			expect(std::string{row.path} + "=" + recorded(*f.song, kSong, row.path))
			    .to_equal(std::string{row.path} + "=" + v);
			expect(std::string{row.path} + "=" + projected(*f.song, kSong, row.path))
			    .to_equal(std::string{row.path} + "=" + v);
			expect(AudioEngine::mustUpdateReverbParamsBeforeNextRender).to_be_true();
		}
	});

	it("saves the reverb model from the record", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::edits::songSettingFor("reverb/model", Value::make_integer(2));
		expect(static_cast<int>(f.song->project.reverb.model))
		    .to_equal(static_cast<int>(deluge::project::ReverbModel::DIGITAL));
		expect(static_cast<int>(AudioEngine::reverb.model())).to_equal(static_cast<int>(deluge::effects::ReverbModel::Digital));
		const Value saved = deluge::project::encode(f.song->project.reverb, 0);
		expect(saved.find("model")).not_().to_be_null();
		if (saved.find("model") != nullptr) {
			expect(saved.find("model")->str()).to_equal("2");
		}
	});

	it("loads a song saved before reverb models as freeverb", _ {
		deluge::project::ReverbSettings settings{.model = deluge::project::ReverbModel::MUTABLE};
		Value file = Value::make_map();
		file.set("roomSize", Value::make_integer(0));
		expect(deluge::project::decode(file, settings, {}).has_value()).to_be_true();
		expect(static_cast<int>(settings.model)).to_equal(static_cast<int>(deluge::project::ReverbModel::FREEVERB));
		file.set("model", Value::make_integer(1));
		expect(deluge::project::decode(file, settings, {}).has_value()).to_be_true();
		expect(static_cast<int>(settings.model)).to_equal(static_cast<int>(deluge::project::ReverbModel::MUTABLE));
	});
	it("disables and re-enables a preset scale in the record", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetSetting disable{kSong, "scales/disabled/3", Value::make_integer(1)};
		expect(static_cast<int>(deluge::edits::apply(ctx, disable))).to_equal(static_cast<int>(Error::NONE));
		expect(f.song->project.scale.disabled_scales.contains(deluge::test::preset_at(3))).to_be_true();
		deluge::edits::songSettingFor("scales/disabled/3", Value::make_integer(0));
		expect(f.song->project.scale.disabled_scales.contains(deluge::test::preset_at(3))).to_be_false();
	});
	it("writes every instrument-device path into the record and onto the MIDI instrument", _ {
		spec::SongFixture f = spec::make_midi_song();
		auto& midi = *static_cast<MIDIInstrument*>(f.instrument);
		const std::pair<std::string_view, Value> writes[] = {
		    {"channelSuffix", Value::make_integer(3)},          {"deviceDefinitionFileName", Value::make_text("A.XML")},
		    {"outputMpeY", Value::make_text("1")},           {"collapseAftertouch", Value::make_integer(1)},
		    {"collapseMpe", Value::make_integer(0)},            {"name", Value::make_text("KEYS")},
		};
		for (const auto& [path, value] : writes) {
			deluge::edits::trackSettingFor(midi, path, value);
			const SettingAddress address = track_of(*f.song, midi, path);
			expect(std::string{path} + "=" + recorded(*f.song, address, path)).to_equal(std::string{path} + "=" + value.str());
			expect(std::string{path} + "=" + projected(*f.song, address, path)).to_equal(std::string{path} + "=" + value.str());
		}
		expect(static_cast<int>(midi.outputMPEY)).to_equal(static_cast<int>(CC_EXTERNAL_MOD_WHEEL));
	});

	it("marks a MIDI instrument edited when its Y axis or collapsing changes, so its device definition saves them", _ {
		for (const std::pair<std::string_view, Value> write :
		     {std::pair<std::string_view, Value>{"outputMpeY", Value::make_text("1")},
		      std::pair<std::string_view, Value>{"collapseAftertouch", Value::make_integer(1)},
		      std::pair<std::string_view, Value>{"collapseMpe", Value::make_integer(0)}}) {
			spec::SongFixture f = spec::make_midi_song();
			auto& midi = *static_cast<MIDIInstrument*>(f.instrument);
			midi.editedByUser = false;
			deluge::edits::trackSettingFor(midi, write.first, write.second);
			expect(std::string{write.first} + (midi.editedByUser ? " edited" : " not edited"))
			    .to_equal(std::string{write.first} + " edited");
		}
	});

	it("re-channels a MIDI instrument in place", _ {
		spec::SongFixture f = spec::make_midi_song();
		auto& midi = *static_cast<MIDIInstrument*>(f.instrument);
		deluge::edits::trackSettingFor(midi, "channel", Value::make_integer(4));
		expect(recorded(*f.song, track_of(*f.song, midi, "channel"), "channel")).to_equal(std::string{"4"});
		expect(midi.getChannel()).to_equal(4);
	});

	it("writes a CV instrument's second source", _ {
		spec::SongFixture f = spec::make_cv_song();
		auto& cv = *static_cast<CVInstrument*>(f.instrument);
		deluge::edits::trackSettingFor(cv, "cv2Source", Value::make_integer(2));
		expect(recorded(*f.song, track_of(*f.song, cv, "cv2Source"), "cv2Source")).to_equal(std::string{"2"});
		expect(static_cast<int>(cv.getCV2Mode())).to_equal(2);
	});

	it("renames a track outside the song with the setter alone", _ {
		spec::SongFixture f = spec::make_midi_song();
		MIDIInstrument loose; // not in the song: no record to write
		deluge::edits::trackSettingFor(loose, "name", Value::make_text("LOOSE"));
		expect(loose.name).to_equal(std::string{"LOOSE"});
	});
	it("renames a kit row through its lane record", _ {
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		const auto lane = deluge::bridge::laneAddressOf(*drum, *f.song);
		expect(lane.has_value()).to_be_true();
		deluge::edits::laneSettingFor(*drum, "name", Value::make_text("KICK"));
		expect(recorded(*f.song, {SettingGroupId::LANE, *lane}, "name")).to_equal(std::string{"KICK"});
		expect(projected(*f.song, {SettingGroupId::LANE, *lane}, "name")).to_equal(std::string{"KICK"});
	});

	it("sets a note row's direction in its record and on the row", _ {
		spec::SongFixture f = spec::make_synth_song();
		NoteRow* row = f.clip->create_note_row_for_pitch(f.clip->getYNoteFromYDisplay(0, f.song));
		expect(row).not_().to_be_null();
		const auto address = deluge::bridge::noteRowAddressOf(*row, *f.clip, *f.song);
		expect(address.has_value()).to_be_true();
		deluge::edits::noteRowSettingFor(*row, *f.clip, "sequenceDirection", Value::make_text("reverse"));
		expect(recorded(*f.song, {SettingGroupId::NOTE_ROW, *address}, "sequenceDirection")).to_equal(std::string{"reverse"});
		expect(projected(*f.song, {SettingGroupId::NOTE_ROW, *address}, "sequenceDirection")).to_equal(std::string{"reverse"});
	});
	it("writes every audio clip path through SetSetting and keeps record and clip equal", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		const auto clip = deluge::bridge::audioClipAddressOf(*f.clip, *f.song);
		expect(clip.has_value()).to_be_true();
		const SettingAddress address{SettingGroupId::AUDIO_CLIP, *clip};
		for (const auto& row : deluge::project::table_of(SettingGroupId::AUDIO_CLIP)) {
			if (row.path.ends_with("SamplePos")) {
				continue; // a range needs a sample: marker_scene_spec moves the markers
			}
			// Away from the default, so a write the engine never sees shows.
			const int32_t v = row.kind == deluge::plugin::SettingKind::Bool ? 1 - row.default_value
			                  : row.default_value == row.max                  ? row.min
			                                                                  : row.max;
			deluge::edits::audioClipSettingFor(*f.clip, row.path, Value::make_integer(v));
			expect(std::string{row.path} + "=" + recorded(*f.song, address, row.path))
			    .to_equal(std::string{row.path} + "=" + std::to_string(v));
			expect(std::string{row.path} + "=" + projected(*f.song, address, row.path))
			    .to_equal(std::string{row.path} + "=" + std::to_string(v));
		}
	});
	it("turns a row obeying its clip to reverse from the mirror of the clip's position, as the row's setter does", _ {
		spec::SongFixture f = spec::make_synth_song();
		NoteRow* row = f.clip->create_note_row_for_pitch(f.clip->getYNoteFromYDisplay(0, f.song));
		expect(deluge::bridge::noteRowAddressOf(*row, *f.clip, *f.song).has_value()).to_be_true();
		f.clip->lastProcessedPos = 10;
		row->lastProcessedPosIfIndependent = 999; // stale: the row has been following its clip
		deluge::edits::noteRowSettingFor(*row, *f.clip, "sequenceDirection", Value::make_text("reverse"));
		expect(row->lastProcessedPosIfIndependent).to_equal(f.clip->loopLength() - 10);
	});
	it("refuses, outside the song too, a value the setting's row refuses", _ {
		spec::SongFixture f = spec::make_midi_song();
		MIDIInstrument loose; // not in the song: the setter alone would take it
		loose.setChannel(2);
		deluge::edits::trackSettingFor(loose, "channel", Value::make_integer(99));
		expect(loose.getChannel()).to_equal(2);
		deluge::edits::trackSettingFor(loose, "channelSuffix", Value::make_text("x"));
		expect(loose.channelSuffix).to_equal(-1);
	});
	it("leaves the record as it was when the engine refuses the value", _ {
		spec::SongFixture f = spec::make_synth_song();
		const auto track = deluge::bridge::trackAddressOf(*f.instrument, *f.song);
		expect(track.has_value()).to_be_true();
		const SettingAddress device{SettingGroupId::INSTRUMENT_DEVICE, *track};
		const std::string before = recorded(*f.song, device, "collapseMpe");
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetSetting edit{device, "collapseMpe", Value::make_integer(before == "1" ? 0 : 1)};
		expect(static_cast<int>(deluge::edits::apply(ctx, edit))).to_equal(static_cast<int>(Error::UNSPECIFIED));
		expect(recorded(*f.song, device, "collapseMpe")).to_equal(before);
	});

	it("changes nothing, and does not fault, with no current song", _ {
		spec::SongFixture f = spec::make_synth_song();
		Song* const song = currentSong;
		deluge::test::make_current(nullptr);
		deluge::edits::songSettingFor("swingInterval", Value::make_integer(5));
		deluge::edits::trackSettingFor(*f.instrument, "name", Value::make_text("NOSONG"));
		deluge::test::make_current(song);
		expect(f.instrument->name).not_().to_equal("NOSONG");
	});
	it("renames a clip in its record and on the clip", _ {
		spec::SongFixture f = spec::make_synth_song();
		const auto clip = deluge::bridge::clipAddressOf(*f.clip, *f.song);
		expect(clip.has_value()).to_be_true();
		deluge::edits::clipSettingFor(*f.clip, "name", Value::make_text("VERSE"));
		expect(recorded(*f.song, {SettingGroupId::CLIP, *clip}, "name")).to_equal(std::string{"VERSE"});
		expect(f.clip->name).to_equal(std::string{"VERSE"});
	});

	it("turns a clip to reverse in its record, from the mirror of its position", _ {
		spec::SongFixture f = spec::make_synth_song();
		const auto clip = deluge::bridge::clipAddressOf(*f.clip, *f.song);
		f.clip->lastProcessedPos = 10;
		deluge::edits::clipSettingFor(*f.clip, "sequenceDirection", Value::make_text("reverse"));
		expect(recorded(*f.song, {SettingGroupId::CLIP, *clip}, "sequenceDirection")).to_equal(std::string{"reverse"});
		expect(f.clip->lastProcessedPos).to_equal(f.clip->loopLength() - 10);
		expect(f.clip->sequenceDirectionMode).to_equal(SequenceDirection::REVERSE);
	});
	it("writes a clip value into the clip's layer and onto the clip", _ {
		spec::SongFixture f = spec::make_midi_song();
		const auto clip = deluge::bridge::clipAddressOf(*f.clip, *f.song);
		expect(clip.has_value()).to_be_true();
		const SettingAddress values{SettingGroupId::CLIP_VALUES, *clip};
		expect(recorded(*f.song, values, "midiPGM")).to_equal(std::string{"128"}); // none, until the clip holds one
		deluge::edits::clipValueSettingFor(*f.clip, "midiPGM", Value::make_integer(5));
		expect(recorded(*f.song, values, "midiPGM")).to_equal(std::string{"5"});
		expect(projected(*f.song, values, "midiPGM")).to_equal(std::string{"5"});
	});
	it("sends a program change for the active MIDI clip as its program changes", _ {
		spec::SongFixture f = spec::make_midi_song();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip));
		expect(f.clip->isActiveOnOutput()).to_be_true();
		(void)midiQueued();
		deluge::edits::clipValueSettingFor(*f.clip, "midiPGM", Value::make_integer(5));
		expect(midiQueued()).to_be_true();
	});

	it("gives a clone the clip's program", _ {
		spec::SongFixture f = spec::make_midi_song();
		deluge::edits::clipValueSettingFor(*f.clip, "midiPGM", Value::make_integer(9));
		InstrumentClip copy(*f.song);
		copy.copyBasicsFrom(f.clip);
		expect(copy.docClip_->values.midi_pgm.value_or(-1)).to_equal(9);
		expect(static_cast<int>(copy.midiPGM)).to_equal(9);
	});
	it("changes an active MIDI clip's bend range so its outgoing bends use it at once", _ {
		spec::SongFixture f = spec::make_midi_song();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip));
		const SettingAddress values{SettingGroupId::CLIP_VALUES, *deluge::bridge::clipAddressOf(*f.clip, *f.song)};
		deluge::edits::clipValueSettingFor(*f.clip, "bendRange", Value::make_integer(12));
		expect(recorded(*f.song, values, "bendRange")).to_equal(std::string{"12"});
		expect(projected(*f.song, values, "bendRange")).to_equal(std::string{"12"});
		expect(static_cast<int>(static_cast<MIDIInstrument*>(f.instrument)->cachedBendRanges[BEND_RANGE_MAIN])).to_equal(12);
	});

	it("keeps a kit row's finger bend range on its note row", _ {
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		NoteRow* row = f.clip->getNoteRowForDrum(drum);
		expect(row).not_().to_be_null();
		deluge::edits::bendRangeFor(*f.instrument, f.clip, row, BEND_RANGE_FINGER_LEVEL, 24);
		const auto address = deluge::bridge::noteRowAddressOf(*row, *f.clip, *f.song);
		expect(recorded(*f.song, {SettingGroupId::NOTE_ROW, *address}, "bendRange")).to_equal(std::string{"24"});
		expect(projected(*f.song, {SettingGroupId::NOTE_ROW, *address}, "bendRange")).to_equal(std::string{"24"});
	});
	it("sets the sync-scaling clip by its id and re-derives the tick magnitude", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::edits::songSettingFor("syncScalingClip", Value::make_integer(f.clip->id()));
		expect(recorded(*f.song, kSong, "syncScalingClip")).to_equal(std::to_string(f.clip->id()));
		expect(f.song->getSyncScalingClip()).to_equal(f.clip);
		const int32_t magnitude = f.song->project.transport.inside_world_tick_magnitude;
		f.song->setInputTickScaleClip(nullptr);
		f.song->setInputTickScaleClip(f.clip);
		expect(f.song->project.transport.inside_world_tick_magnitude).to_equal(magnitude);
		deluge::edits::songSettingFor("syncScalingClip", Value::make_integer(-1));
		expect(f.song->getSyncScalingClip()).to_be_null();
	});

	it("clears the sync-scaling clip's id when the clip goes, leaving the tempo as it was", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::edits::songSettingFor("syncScalingClip", Value::make_integer(f.clip->id()));
		const int32_t magnitude = f.song->project.transport.inside_world_tick_magnitude;
		// The song's own delete: out of its list, then retired.
		ClipArray& clips = f.song->live.clips.session_clips;
		clips.erase(clips.begin() + clips.getIndexForClip(f.clip));
		f.song->deleteClipObject(f.clip, false, InstrumentRemoval::NONE);
		expect(recorded(*f.song, kSong, "syncScalingClip")).to_equal(std::string{"-1"});
		expect(f.song->getSyncScalingClip()).to_be_null();
		expect(f.song->project.transport.inside_world_tick_magnitude).to_equal(magnitude);
	});
	it("records an audio track's input and the track it records from, by id", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		AudioOutput* source = f.song->createNewAudioOutput();
		const auto track = deluge::bridge::trackAddressOf(*f.output, *f.song);
		expect(track.has_value()).to_be_true();
		const SettingAddress input{SettingGroupId::AUDIO_INPUT, *track};
		deluge::edits::audioInputSettingFor(*f.output, "inputChannel", Value::make_text("specificTrack"));
		deluge::edits::audioInputSettingFor(*f.output, "outputRecordingFrom", Value::make_integer(*source->id()));
		deluge::edits::audioInputSettingFor(*f.output, "mode", Value::make_text("Looper/FX"));
		expect(recorded(*f.song, input, "inputChannel")).to_equal(std::string{"specificTrack"});
		expect(recorded(*f.song, input, "outputRecordingFrom")).to_equal(std::to_string(*source->id()));
		expect(recorded(*f.song, input, "mode")).to_equal(std::string{"Looper/FX"});
		expect(f.output->getOutputRecordingFrom()).to_equal(source);
		expect(f.output->mode).to_equal(AudioOutputMode::looper);
		expect(projected(*f.song, input, "outputRecordingFrom")).to_equal(std::to_string(*source->id()));
	});

	it("clears the record that pointed at a source track when the source goes", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		AudioOutput* source = f.song->createNewAudioOutput();
		const SettingAddress input{SettingGroupId::AUDIO_INPUT, *deluge::bridge::trackAddressOf(*f.output, *f.song)};
		deluge::edits::audioInputSettingFor(*f.output, "inputChannel", Value::make_text("specificTrack"));
		deluge::edits::audioInputSettingFor(*f.output, "outputRecordingFrom", Value::make_integer(*source->id()));
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			f.song->clearRecordingFromReferencesTo(source);
		}
		expect(recorded(*f.song, input, "outputRecordingFrom")).to_equal(std::string{"-1"});
		expect(f.output->getOutputRecordingFrom()).to_be_null();
	});
	it("saves hide-unlabeled even on a MIDI track never otherwise edited", _ {
		spec::SongFixture f = spec::make_midi_song();
		auto& midi = *static_cast<MIDIInstrument*>(f.instrument);
		midi.editedByUser = false;
		deluge::edits::trackSettingFor(midi, "hideUnlabeledCC", Value::make_integer(1));
		const SettingAddress device = track_of(*f.song, midi, "hideUnlabeledCC");
		expect(recorded(*f.song, device, "hideUnlabeledCC")).to_equal(std::string{"1"});
		expect(midi.hideUnlabeledCC).to_be_true();
		expect(midi.editedByUser).to_be_true(); // the device element is only saved for an edited track
	});

	it("keeps a CC label in the record and on the instrument", _ {
		spec::SongFixture f = spec::make_midi_song();
		auto& midi = *static_cast<MIDIInstrument*>(f.instrument);
		deluge::edits::trackSettingFor(midi, "ccLabels/20", Value::make_text("FILTER"));
		const SettingAddress device = track_of(*f.song, midi, "ccLabels/20");
		expect(recorded(*f.song, device, "ccLabels/20")).to_equal(std::string{"FILTER"});
		expect(std::string{midi.getNameFromCC(20)}).to_equal(std::string{"FILTER"});
	});
	it("leaves a clip value it refuses unheld, so the clip keeps playing its track's", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		const auto clip = deluge::bridge::clipAddressOf(*f.clip, *f.song);
		expect(clip.has_value()).to_be_true();
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetSetting edit{{SettingGroupId::CLIP_VALUES, *clip}, "midiPGM", Value::make_integer(5)};
		expect(static_cast<int>(deluge::edits::apply(ctx, edit))).to_equal(static_cast<int>(Error::UNSPECIFIED));
		expect(f.clip->docClip_->values.midi_pgm.has_value()).to_be_false();
	});

	it("sets a clip's arp in its record and on the clip", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::edits::clipArpSettingFor(*f.clip, "arpeggiator/numOctaves", Value::make_integer(3));
		const SettingAddress arp{SettingGroupId::CLIP_ARP, *deluge::bridge::clipAddressOf(*f.clip, *f.song)};
		expect(recorded(*f.song, arp, "arpeggiator/numOctaves")).to_equal(std::string{"3"});
		expect(static_cast<int>(f.clip->arpSettings.numOctaves)).to_equal(3);
		expect(projected(*f.song, arp, "arpeggiator/numOctaves")).to_equal(std::string{"3"});
	});

	it("chooses a preset as its three fields, and flags the arp to restart", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->arpSettings.flagForceArpRestart = false;
		deluge::edits::clipArpSettingFor(*f.clip, "arpeggiator/preset", Value::make_text("down"));
		expect(f.clip->arpSettings.mode).to_equal(ArpMode::ARP);
		expect(f.clip->arpSettings.octaveMode).to_equal(ArpOctaveMode::DOWN);
		expect(f.clip->arpSettings.noteMode).to_equal(ArpNoteMode::DOWN);
		expect(f.clip->arpSettings.preset).to_equal(ArpPreset::DOWN);
		expect(f.clip->arpSettings.flagForceArpRestart).to_be_true();
		const SettingAddress arp{SettingGroupId::CLIP_ARP, *deluge::bridge::clipAddressOf(*f.clip, *f.song)};
		expect(recorded(*f.song, arp, "arpeggiator/noteMode")).to_equal(std::string{"down"});
	});

	it("shows the custom preset a clip's arp was given, so its menu chains to the mode pages", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::edits::clipArpSettingFor(*f.clip, "arpeggiator/preset", Value::make_text("custom"));
		expect(f.clip->arpSettings.preset).to_equal(ArpPreset::CUSTOM);
		expect(f.clip->arpSettings.mode).to_equal(ArpMode::ARP);
	});

	it("re-derives the preset a clip's arp shows when its note mode changes", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::edits::clipArpSettingFor(*f.clip, "arpeggiator/preset", Value::make_text("up"));
		deluge::edits::clipArpSettingFor(*f.clip, "arpeggiator/noteMode", Value::make_text("upDown"));
		expect(f.clip->arpSettings.preset).to_equal(ArpPreset::CUSTOM);
	});

	it("sets a kit row's arp in its lane record", _ {
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		deluge::edits::laneArpSettingFor(*drum, "arpeggiator/arpMode", Value::make_text("arp"));
		const SettingAddress arp{SettingGroupId::LANE_ARP, *deluge::bridge::laneAddressOf(*drum, *f.song)};
		expect(recorded(*f.song, arp, "arpeggiator/arpMode")).to_equal(std::string{"arp"});
		expect(drum->arpSettings.mode).to_equal(ArpMode::ARP);
	});

	it("holds a MIDI clip's arp rate, and refuses one on a synth clip, where the rate is a param", _ {
		spec::SongFixture midi = spec::make_midi_song();
		deluge::edits::clipArpSettingFor(*midi.clip, "arpeggiator/rate", Value::make_integer(12345));
		const SettingAddress midiArp{SettingGroupId::CLIP_ARP, *deluge::bridge::clipAddressOf(*midi.clip, *midi.song)};
		expect(recorded(*midi.song, midiArp, "arpeggiator/rate")).to_equal(std::string{"12345"});
		expect(midi.clip->arpSettings.host_values[deluge::arp::param::kRate]).to_equal(12345);
		// The clip's arp set, which the arp plays, holds it too.
		expect(midi.clip->paramManager.getArpParamSet()->word(deluge::arp::param::kRate)).to_equal(12345);

		spec::SongFixture synth = spec::make_synth_song();
		const int32_t before = synth.clip->arpSettings.host_values[deluge::arp::param::kRate];
		deluge::edits::clipArpSettingFor(*synth.clip, "arpeggiator/rate", Value::make_integer(12345));
		const SettingAddress synthArp{SettingGroupId::CLIP_ARP, *deluge::bridge::clipAddressOf(*synth.clip, *synth.song)};
		expect(deluge::project::holds_setting(synth.song->project, synthArp, "arpeggiator/rate")).to_be_false();
		expect(synth.clip->arpSettings.host_values[deluge::arp::param::kRate]).to_equal(before);
	});

	it("turning a playing MIDI clip's arp on or off sends its notes off", _ {
		spec::SongFixture f = spec::make_midi_song();
		activate(f);
		(void)midiQueued();
		deluge::edits::clipArpSettingFor(*f.clip, "arpeggiator/arpMode", Value::make_text("arp"));
		expect(midiQueued()).to_be_true();
		deluge::edits::clipArpSettingFor(*f.clip, "arpeggiator/numOctaves", Value::make_integer(4));
		expect(midiQueued()).to_be_false(); // only turning the arp on or off silences it
		deluge::edits::clipArpSettingFor(*f.clip, "arpeggiator/preset", Value::make_text("off"));
		expect(midiQueued()).to_be_true();
	});

	it("turning a playing synth's arp off lets go of the notes it held", _ {
		spec::SongFixture f = spec::make_synth_song();
		activate(f);
		deluge::edits::clipArpSettingFor(*f.clip, "arpeggiator/arpMode", Value::make_text("arp"));
		ArpeggiatorBase& arp = *static_cast<SoundInstrument*>(f.instrument)->getArp();
		holdNote(arp, f.clip->arpSettings);
		expect(arp.hasAnyInputNotesActive()).to_be_true();
		deluge::edits::clipArpSettingFor(*f.clip, "arpeggiator/arpMode", Value::make_text("off"));
		expect(arp.hasAnyInputNotesActive()).to_be_false();
	});

	it("turning a playing kit row's arp off lets go of the notes it held", _ {
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		activate(f);
		deluge::edits::laneArpSettingFor(*drum, "arpeggiator/arpMode", Value::make_text("arp"));
		holdNote(drum->arpeggiator, drum->arpSettings);
		expect(static_cast<ArpeggiatorBase&>(drum->arpeggiator).hasAnyInputNotesActive()).to_be_true();
		deluge::edits::laneArpSettingFor(*drum, "arpeggiator/arpMode", Value::make_text("off"));
		expect(static_cast<ArpeggiatorBase&>(drum->arpeggiator).hasAnyInputNotesActive()).to_be_false();
	});

	it("turning a playing kit's whole-kit arp off silences every row", _ {
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		activate(f);
		deluge::edits::laneArpSettingFor(*drum, "arpeggiator/arpMode", Value::make_text("arp"));
		deluge::edits::clipArpSettingFor(*f.clip, "arpeggiator/arpMode", Value::make_text("arp"));
		holdNote(drum->arpeggiator, drum->arpSettings);
		deluge::edits::clipArpSettingFor(*f.clip, "arpeggiator/arpMode", Value::make_text("off"));
		expect(static_cast<ArpeggiatorBase&>(drum->arpeggiator).hasAnyInputNotesActive()).to_be_false();
	});

	it("sets every kit row's arp, sound and MIDI alike, from the mode item with affect-entire held", _ {
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* sound = spec::add_drum<SoundDrum>(f);
		MIDIDrum* midi = spec::add_drum<MIDIDrum>(f);
		f.song->setCurrentClip(f.clip);
		auto ctx = deluge::ui::scenes::spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		ctx.affect_entire_held = true;
		ctx.addresses.affect_entire = deluge::ui::scenes::menu::bindings::writes_whole_kit(ctx);
		deluge::ui::scenes::menu::bindings::write(deluge::ui::scenes::menu::nodes::arp_mode, ctx, 1);
		const std::pair<const char*, Drum*> rows[] = {{"sound", sound}, {"midi", midi}};
		for (const auto& [name, drum] : rows) {
			const SettingAddress arp{SettingGroupId::LANE_ARP, *deluge::bridge::laneAddressOf(*drum, *f.song)};
			expect(recorded(*f.song, arp, "arpeggiator/arpMode")).to_equal(std::string{"arp"});
			const std::string path = std::string{"kit_arp/"} + name;
			expect(path + " " + std::to_string(static_cast<int>(drum->arpSettings.mode)))
			    .to_equal(path + " " + table().value(path, "mode"));
		}
	});

	it("turning a playing MIDI clip's arp off from the scenes sends its notes off, and records it", _ {
		spec::SongFixture f = spec::make_midi_song();
		activate(f);
		f.song->setCurrentClip(f.clip);
		const auto ctx = deluge::ui::scenes::spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		deluge::ui::scenes::menu::bindings::write(deluge::ui::scenes::menu::nodes::arp_mode, ctx, 1);
		(void)midiQueued();
		deluge::ui::scenes::menu::bindings::write(deluge::ui::scenes::menu::nodes::arp_mode, ctx, 0);
		expect(midiQueued()).to_be_true();
		const SettingAddress arp{SettingGroupId::CLIP_ARP, *deluge::bridge::clipAddressOf(*f.clip, *f.song)};
		expect(recorded(*f.song, arp, "arpeggiator/arpMode")).to_equal(std::string{"off"});
	});

	it("records a MIDI clip's arp rate set from the scenes", _ {
		spec::SongFixture f = spec::make_midi_song();
		f.song->setCurrentClip(f.clip);
		const auto ctx = deluge::ui::scenes::spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		deluge::ui::scenes::menu::bindings::write(deluge::ui::scenes::menu::nodes::arp_rate_midi, ctx, 40);
		const SettingAddress arp{SettingGroupId::CLIP_ARP, *deluge::bridge::clipAddressOf(*f.clip, *f.song)};
		expect(recorded(*f.song, arp, "arpeggiator/rate")).to_equal(std::to_string(f.clip->arpSettings.host_values[deluge::arp::param::kRate]));
		expect(deluge::project::holds_setting(f.song->project, arp, "arpeggiator/rate")).to_be_true();
	});

	it("gives a cloned clip its arp, in its record and on the clip", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::edits::clipArpSettingFor(*f.clip, "arpeggiator/numOctaves", Value::make_integer(6));
		InstrumentClip copy(*f.song);
		copy.copyBasicsFrom(f.clip);
		expect(copy.docClip_->values.arp.has_value()).to_be_true();
		expect(static_cast<int>(copy.docClip_->values.arp->num_octaves)).to_equal(6);
		expect(static_cast<int>(copy.arpSettings.numOctaves)).to_equal(6);
	});

	it("records the default arp of the instrument a clip is given", _ {
		Song* song = spec::detail::make_bare_song();
		InstrumentClip* clip = spec::detail::make_session_clip(song);
		ParamManagerForTimeline params;
		auto* synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
		synth->setupAsDefaultSynth(&params);
		synth->defaultArpSettings.mode = ArpMode::ARP;
		synth->defaultArpSettings.numOctaves = 5;
		spec::detail::attach(song, clip, synth, params);
		const SettingAddress arp{SettingGroupId::CLIP_ARP, *deluge::bridge::clipAddressOf(*clip, *song)};
		expect(recorded(*song, arp, "arpeggiator/arpMode")).to_equal(std::string{"arp"});
		expect(recorded(*song, arp, "arpeggiator/numOctaves")).to_equal(std::string{"5"});
	});

	it("keeps an arp's other settings when one changes on a clip whose arp was never recorded", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->docClip_->values.arp.reset();
		f.clip->arpSettings.syncLevel = SyncLevel::SixtyFourth;
		deluge::edits::clipArpSettingFor(*f.clip, "arpeggiator/numOctaves", Value::make_integer(3));
		const SettingAddress arp{SettingGroupId::CLIP_ARP, *deluge::bridge::clipAddressOf(*f.clip, *f.song)};
		expect(recorded(*f.song, arp, "arpeggiator/syncLevel")).to_equal(std::string{"7"});
		expect(f.clip->arpSettings.syncLevel).to_equal(SyncLevel::SixtyFourth);
	});

	it("records a new kit row's arp as the row holds it", _ {
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* gate = spec::add_drum<GateDrum>(f);
		const SettingAddress arp{SettingGroupId::LANE_ARP, *deluge::bridge::laneAddressOf(*gate, *f.song)};
		expect(recorded(*f.song, arp, "arpeggiator/numOctaves")).to_equal(std::string{"1"});
	});

	it("leaves a clip with no arp record without one when its arp refuses a value", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->docClip_->values.arp.reset();
		const SettingAddress arp{SettingGroupId::CLIP_ARP, *deluge::bridge::clipAddressOf(*f.clip, *f.song)};
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetSetting edit{arp, "arpeggiator/rate", Value::make_integer(5)}; // a param on a synth
		expect(static_cast<int>(deluge::edits::apply(ctx, edit))).to_equal(static_cast<int>(Error::UNSPECIFIED));
		expect(f.clip->docClip_->values.arp.has_value()).to_be_false();
	});

	it("keeps an arp's modes when a refused preset is rolled back", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::project::DocClip& orphan = f.song->project.clip_structure.getOrCreate(4242); // no engine clip
		deluge::project::ArpRecord& record = orphan.values.arp.emplace();
		record.mode = 1;
		record.octave_mode = 2;
		record.note_mode = 4;
		const deluge::project::ArpRecord before = record;
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetSetting edit{{SettingGroupId::CLIP_ARP, deluge::project::ClipAddress{.clip_id = 4242}},
		                               "arpeggiator/preset", Value::make_text("down")};
		expect(static_cast<int>(deluge::edits::apply(ctx, edit))).to_equal(static_cast<int>(Error::UNSPECIFIED));
		expect(*orphan.values.arp).to_equal(before);
	});

	it("records a hibernating kit row's arp", _ {
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			f.song->moveInstrumentToHibernationList(f.instrument);
		}
		deluge::edits::laneArpSettingFor(*drum, "arpeggiator/numOctaves", Value::make_integer(4));
		const auto lane = deluge::bridge::laneAddressOf(*drum, *f.song);
		expect(lane.has_value()).to_be_true();
		expect(static_cast<int>(drum->doc()->arp->num_octaves)).to_equal(4);
		expect(static_cast<int>(drum->arpSettings.numOctaves)).to_equal(4);
	});

	it("records a synth's polyphony and voice count in its state, and its MIDI output channel in its routing", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.song->setCurrentClip(f.clip);
		const auto ctx = deluge::ui::scenes::spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		// Each write is a step that holds the version it replaced: the state is read again after each
		const auto state = [&] { return &spec::menu_engine(ctx, *f.song).sound->state(); };
		deluge::ui::scenes::menu::bindings::write(deluge::ui::scenes::menu::nodes::polyphony, ctx, static_cast<int32_t>(PolyphonyMode::Legato));
		expect(deluge::instruments::classic::voicing(*state()).polyphony).to_equal(PolyphonyMode::Legato);
		deluge::ui::scenes::menu::bindings::write(deluge::ui::scenes::menu::nodes::voice_count, ctx, 5);
		expect(static_cast<int>(deluge::instruments::classic::voicing(*state()).max_voices)).to_equal(5);
		deluge::ui::scenes::menu::bindings::write(deluge::ui::scenes::menu::nodes::voice_count, ctx, 0);
		expect(static_cast<int>(deluge::instruments::classic::voicing(*state()).max_voices)).to_equal(127);
		const auto routing = [&]() -> const deluge::project::SoundRouting& { return spec::menu_engine(ctx, *f.song).sound->routing(); };
		deluge::ui::scenes::menu::bindings::write(deluge::ui::scenes::menu::nodes::output_midi_channel, ctx, 4);
		expect(routing().midi_channel).to_equal(std::optional<uint8_t>{3});
		expect(static_cast<int>(spec::menu_engine(ctx, *f.song).sound->outputMidiChannel)).to_equal(3);
		deluge::ui::scenes::menu::bindings::write(deluge::ui::scenes::menu::nodes::output_midi_channel, ctx, 0);
		expect(routing().midi_channel.has_value()).to_be_false();
		expect(static_cast<int>(spec::menu_engine(ctx, *f.song).sound->outputMidiChannel)).to_equal(static_cast<int>(MIDI_CHANNEL_NONE));
	});

	it("records the note-for-drum menu's note in the sound's routing", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.song->setCurrentClip(f.clip);
		const auto ctx = deluge::ui::scenes::spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		deluge::ui::scenes::menu::bindings::write(deluge::ui::scenes::menu::nodes::output_midi_note, ctx, 61);
		expect(spec::menu_engine(ctx, *f.song).sound->routing().midi_note).to_equal(std::optional<uint8_t>{61});
		expect(static_cast<int>(spec::menu_engine(ctx, *f.song).sound->outputMidiNoteForDrum)).to_equal(61);
	});

	it("records the note-for-drum menu's note on every sound drum of a kit when affect-entire is held", _ {
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* first = spec::add_drum<SoundDrum>(f);
		SoundDrum* second = spec::add_drum<SoundDrum>(f);
		auto ctx = deluge::ui::scenes::spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		ctx.affect_entire_held = true;
		ctx.addresses.affect_entire = deluge::ui::scenes::menu::bindings::writes_whole_kit(ctx);
		deluge::ui::scenes::menu::bindings::write(deluge::ui::scenes::menu::nodes::output_midi_note, ctx, 72);
		for (SoundDrum* drum : {first, second}) {
			expect(drum->routing().midi_note).to_equal(std::optional<uint8_t>{72});
			expect(static_cast<int>(drum->outputMidiNoteForDrum)).to_equal(72);
		}
	});

	it("stores the audio clip attack menu's value as the standard conversion, and the audio clip record's codec round-trips a stored 25", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		const auto clip = deluge::bridge::audioClipAddressOf(*f.clip, *f.song);
		expect(clip.has_value()).to_be_true();
		const SettingAddress address{SettingGroupId::AUDIO_CLIP, *clip};
		const auto ctx = deluge::ui::scenes::spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		for (const int32_t menu : {0, 1, 25, 49, 50}) {
			deluge::ui::scenes::menu::bindings::write(deluge::ui::scenes::menu::nodes::audio_clip_attack, ctx, menu);
			expect(deluge::ui::scenes::menu::bindings::read(deluge::ui::scenes::menu::nodes::audio_clip_attack, ctx))
			    .to_equal(menu);
		}
		deluge::ui::scenes::menu::bindings::write(deluge::ui::scenes::menu::nodes::audio_clip_attack, ctx, 1);
		expect(recorded(*f.song, address, "attack")).to_equal(std::string{"-2061584303"});
		deluge::ui::scenes::menu::bindings::write(deluge::ui::scenes::menu::nodes::audio_clip_attack, ctx, 50);
		expect(recorded(*f.song, address, "attack")).to_equal(std::string{"2147483647"});

		// The record's codec alone, with no song load: a stored 25 decodes and encodes unchanged.
		deluge::project::DocAudioClip saved;
		saved.attack = 25;
		deluge::project::DocAudioClip loaded;
		expect(deluge::project::decode(deluge::project::encode(saved), loaded).has_value()).to_be_true();
		expect(loaded.attack).to_equal(25);
		const auto again = deluge::project::encode(loaded);
		expect(again.find("attack")->str()).to_equal(std::string{"25"});
	});
});

describe song_settings_edit_reference_rows("SetSetting: the reference rows", $ {
	it("parses song_settings_edit.tsv clean and asks every row of it", _ {
		spec::OracleTable& t = table();
		expect(t.problems().size()).to_equal(size_t{0});
		expect(t.size()).to_be_greater_than(size_t{1});
		expect(t.unasked()).to_equal(std::string{});
	});
});
// clang-format on

DELUGE_SPEC(song_settings_edit_spec, song_settings_edit, song_settings_edit_reference_rows)
