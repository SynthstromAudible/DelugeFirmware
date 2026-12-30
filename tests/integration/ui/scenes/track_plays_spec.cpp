/// @file
/// @brief What the render plays from a track and a kit row: built from the records alone, it equals what the engine
/// plays.

#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/output_plays.h"
#include "model/topology/track_plays.h"
#include "model/topology/track_table.h"
#include "modulation/arpeggiator.h"
#include "processing/audio_output.h"
#include "processing/sound/sound_drum.h"
#include "project/cv_mode.h"
#include "project/lane_write_scope.h"
#include "storage/storage_manager.h"
#include "util/render_model_writes.h"

#include "support/current_song.h"
#include "support/song_fixture.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import std.compat;

namespace {
namespace spec = deluge::ui::scenes::spec;
using deluge::model::audit_plays;
using deluge::model::plays_from_engine;
using deluge::model::plays_from_records;

/// @brief The fields @p song's audit finds the records would play otherwise, as "owner:field".
std::vector<std::string> mismatches(Song& song) {
	std::vector<std::string> found;
	for (const deluge::model::PlaysMismatch& m : audit_plays(song)) {
		found.push_back(m.owner + ":" + m.field);
	}
	return found;
}

/// The pass's end: the topology refreshed and the batch handed over.
void pass(Song& song) {
	deluge::bridge::refresh_topology_if_dirty(song);
	static_cast<void>(song.live.rows.publish(song));
}

/// The render's block top: the batch taken.
void take(Song& song) {
	deluge::memory::noteRenderBlock(true);
	song.live.rows.take(song);
	deluge::memory::noteRenderBlock(false);
}

/// @return What the render plays from @p owner (an output or a drum), read on the render tier.
template <class Owner>
auto on_render(const Owner& owner) {
	deluge::memory::noteRenderBlock(true);
	auto played = owner.played();
	deluge::memory::noteRenderBlock(false);
	return played;
}

/// A MIDI song settled: its first table taken.
spec::SongFixture settled_midi_song() {
	spec::SongFixture f = spec::make_midi_song();
	pass(*f.song);
	take(*f.song);
	return f;
}

} // namespace

// clang-format off
describe track_plays_spec_body("what the render plays from a track or a kit row", $ {
	it("sets an arp's settings without touching what it generated", _ {
		ArpeggiatorSettings arp;
		arp.notePattern[0] = 5;
		arp.lockedNoteProbabilityValues[0] = 9;
		ArpSettings settings;
		settings.mode = ArpMode::ARP;
		settings.numOctaves = 3;
		static_cast<ArpSettings&>(arp) = settings;
		expect(std::tuple{arp.mode, arp.numOctaves, arp.notePattern[0], arp.lockedNoteProbabilityValues[0]})
		    .to_equal(std::tuple{ArpMode::ARP, uint8_t{3}, int8_t{5}, int8_t{9}});
	});

	it("builds an output's plays from its records", _ {
		spec::SongFixture f = spec::make_midi_song();
		auto& midi = static_cast<MIDIInstrument&>(*f.instrument);
		const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
		midi.setCollapseMPE(false);
		midi.setChannel(6);
		const deluge::model::OutputPlays built = plays_from_records(*f.song, midi);
		expect(std::tuple{built.channel, built.collapse_mpe}).to_equal(std::tuple{6, false});
		expect(built).to_equal(plays_from_engine(midi));
	});

	it("derives the CV modes the engine plays", _ {
		spec::SongFixture f = spec::make_cv_song();
		auto& cv = static_cast<CVInstrument&>(*f.instrument);
		const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
		std::vector<std::string> differ;
		for (int32_t channel : {0, 1, 2}) {
			for (deluge::project::CVMode source : {deluge::project::CVMode::OFF, deluge::project::CVMode::PITCH,
			                                       deluge::project::CVMode::MOD, deluge::project::CVMode::AFTERTOUCH,
			                                       deluge::project::CVMode::VELOCITY}) {
				cv.setChannel(channel);
				cv.setCV2Mode(source);
				if (plays_from_records(*f.song, cv).cv != plays_from_engine(cv).cv) {
					differ.push_back(std::format("{}/{}", channel, std::to_underlying(source)));
				}
			}
			cv.setChannel(channel); // a channel change alone, CV2 as the channel leaves it
			if (plays_from_records(*f.song, cv).cv != plays_from_engine(cv).cv) {
				differ.push_back(std::format("{}/set", channel));
			}
		}
		expect(differ).to_equal(std::vector<std::string>{});
	});

	it("derives the monitoring as its rule says", _ {
		spec::SongFixture f = spec::make_synth_song();
		const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
		AudioOutput* first = f.song->createNewAudioOutput();
		AudioOutput* second = f.song->createNewAudioOutput();
		for (AudioOutput* audio : {first, second}) {
			audio->setInputChannel(AudioInputChannel::SPECIFIC_OUTPUT);
			audio->setOutputRecordingFrom(f.instrument);
			audio->setMode(AudioOutputMode::looper);
		}
		second->setMode(AudioOutputMode::player); // the second lets go; the first still records the synth
		// The records' rule: monitored while any audio track records it. The engine's claim is the last writer's,
		// which the second gave back: today the synth plays in the song too (W6a-ii plays the records' rule)
		expect(std::tuple{plays_from_records(*f.song, *f.instrument).monitored,
		                  plays_from_engine(*f.instrument).monitored})
		    .to_equal(std::tuple{true, false});
		first->setMode(AudioOutputMode::player); // the scene ends with no track monitoring the synth
		expect(std::tuple{plays_from_records(*f.song, *f.instrument).monitored,
		                  plays_from_engine(*f.instrument).monitored})
		    .to_equal(std::tuple{false, false});
	});

	it("audits a song with no mismatch on the fixtures", _ {
		std::vector<std::string> found;
		for (spec::SongFixture f : {spec::make_synth_song(), spec::make_midi_song(), spec::make_cv_song()}) {
			std::ranges::copy(mismatches(*f.song), std::back_inserter(found));
		}
		spec::AudioSongFixture audio = spec::make_audio_clip_song();
		std::ranges::copy(mismatches(*audio.song), std::back_inserter(found));
		expect(found).to_equal(std::vector<std::string>{});
	});

	it("audits a kit's rows with no mismatch", _ {
		spec::SongFixture f = spec::make_kit_song();
		spec::add_drum<GateDrum>(f);
		spec::add_drum<MIDIDrum>(f);
		spec::add_drum<SoundDrum>(f);
		expect(mismatches(*f.song)).to_equal(std::vector<std::string>{});
	});

	it("finds a row whose engine plays otherwise than its record", _ {
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* gate = spec::add_drum<GateDrum>(f);
		gate->arpSettings.numOctaves = 5; // the engine alone: no record write
		expect(mismatches(*f.song))
		    .to_equal(std::vector<std::string>{std::format("drum {}:arp.num_octaves", gate->id().value_or(0))});
		gate->arpSettings.numOctaves = 1;
	});

	it("reports a listed track or kit row with no record", _ {
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* gate = spec::add_drum<GateDrum>(f);
		f.instrument->unbindModel();
		gate->unbindModel();
		const std::vector<std::string> found = mismatches(*f.song);
		f.instrument->bindModel(f.song->project);
		gate->bindModel(f.song->project);
		expect(found).to_equal(std::vector<std::string>{std::format("output {}:record", f.instrument->id().value_or(0)),
		                                                std::format("drum {}:record", gate->id().value_or(0))});
	});

	it("builds no source the engine refuses", _ {
		spec::SongFixture f = spec::make_synth_song();
		const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
		AudioOutput* first = f.song->createNewAudioOutput();
		AudioOutput* second = f.song->createNewAudioOutput();
		first->setInputChannel(AudioInputChannel::SPECIFIC_OUTPUT);
		first->setOutputRecordingFrom(second);
		second->setInputChannel(AudioInputChannel::SPECIFIC_OUTPUT);
		second->writeDoc()->audio.write().recording_from_output_id = first->id(); // a cycle, as a bad file holds
		second->takeUpSource(*f.song);
		const deluge::model::OutputPlays built = plays_from_records(*f.song, *second);
		second->writeDoc()->audio.write().recording_from_output_id = std::nullopt;
		first->setOutputRecordingFrom(nullptr);
		expect(std::tuple{built.recording_from, plays_from_engine(*second).recording_from})
		    .to_equal(std::tuple{static_cast<Output*>(nullptr), static_cast<Output*>(nullptr)});
	});

	it("carries each output's plays in the table it builds", _ {
		spec::SongFixture f = settled_midi_song();
		auto& midi = static_cast<MIDIInstrument&>(*f.instrument);
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			midi.setChannel(5);
		}
		pass(*f.song);
		take(*f.song);
		const deluge::model::TrackEntry* track = deluge::model::published_tracks()->find(midi);
		expect(track->plays.channel).to_equal(5);
	});

	it("stages a table when only an output's record changed", _ {
		spec::SongFixture f = settled_midi_song();
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			static_cast<MIDIInstrument&>(*f.instrument).setChannel(3);
		}
		pass(*f.song);
		expect(deluge::model::tracks_behind_newest()).to_equal(true);
		take(*f.song);
	});

	it("stages nothing for a pass with no write", _ {
		spec::SongFixture f = settled_midi_song();
		const deluge::model::TrackTable* first = deluge::model::published_tracks();
		pass(*f.song);
		take(*f.song);
		expect(deluge::model::published_tracks()).to_equal(first);
	});

	it("plays an output's write from the take of its pass's batch", _ {
		spec::SongFixture f = settled_midi_song();
		auto& midi = static_cast<MIDIInstrument&>(*f.instrument);
		const int32_t before = on_render(midi).channel;
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			midi.setChannel(before + 4);
		}
		pass(*f.song);
		const int32_t staged = on_render(midi).channel;
		take(*f.song);
		expect(std::tuple{staged, on_render(midi).channel}).to_equal(std::tuple{before, before + 4});
	});

	it("plays a new output's channel before any take", _ {
		spec::SongFixture f = settled_midi_song();
		ParamManagerForTimeline params;
		params.setupMIDI();
		auto* added = static_cast<MIDIInstrument*>(StorageManager::createNewInstrument(OutputType::MIDI_OUT, &params));
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			added->setChannel(7);
			f.song->addOutput(added);
		}
		const uint32_t unseeded = deluge::render_plays_unseeded();
		const int32_t channel = on_render(*added).channel;
		expect(std::tuple{channel, deluge::render_plays_unseeded()}).to_equal(std::tuple{7, unseeded});
		pass(*f.song);
		take(*f.song);
	});

	it("applies a retire's table before the source goes", _ {
		spec::SongFixture f = spec::make_synth_song();
		AudioOutput* source = f.song->createNewAudioOutput(); // a track with no clip, so its deletion stops nothing
		AudioOutput* audio = f.song->createNewAudioOutput();
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			audio->setInputChannel(AudioInputChannel::SPECIFIC_OUTPUT);
			audio->setOutputRecordingFrom(source);
			audio->setMode(AudioOutputMode::looper);
		}
		pass(*f.song);
		take(*f.song);
		const Output* const named = source; // compared by value only once the source is gone
		const Output* before = on_render(*audio).recording_from;
		f.song->deleteOutputThatIsInMainList(source);
		const Output* after = on_render(*audio).recording_from;
		expect(std::tuple{before, after}).to_equal(std::tuple{named, static_cast<const Output*>(nullptr)});
	});
});
// clang-format on

DELUGE_SPEC(track_plays_spec, track_plays_spec_body)
