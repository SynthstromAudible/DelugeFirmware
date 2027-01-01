/// @file
/// @brief What the render plays from a track and a kit row: built from the records alone, it equals what the engine
/// plays.

#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/edits/arp_setting_for.h"
#include "model/edits/edit.h"
#include "model/edits/record_pairs.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/output_plays.h"
#include "model/topology/topology_publication.h"
#include "model/topology/track_plays.h"
#include "model/topology/track_table.h"
#include "modulation/arpeggiator.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include "processing/sound/sound_drum.h"
#include "project/arp_record.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/cv_mode.h"
#include "project/doc_output.h"
#include "project/drum_type.h"
#include "project/lane_write_scope.h"
#include "project/note.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "storage/storage_manager.h"
#include "storage/value_serializer.h"
#include "util/render_model_writes.h"
#include "util/synth_noise.h"

#include "support/card_access.h"
#include "support/current_song.h"
#include "support/midi_out_tap.h"
#include "support/song_fixture.h"
#include "support/song_load.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import std.compat;

namespace {
namespace spec = deluge::ui::scenes::spec;
using deluge::model::audit_plays;
using deluge::model::plays_from_engine;
using deluge::model::plays_from_records;
using deluge::serialization::Value;

/// @brief The fields @p song's audit finds the records would play otherwise, as "owner:field".
std::vector<std::string> mismatches(Song& song) {
	std::vector<std::string> found;
	for (const deluge::model::PlaysMismatch& m : audit_plays(song)) {
		found.push_back(m.owner + ":" + m.field);
	}
	return found;
}

/// The first member named @p name anywhere in @p value, or null.
const Value* find_member(const Value& value, std::string_view name) {
	if (value.is_map()) {
		if (const Value* found = value.find(name)) {
			return found;
		}
		for (const auto& entry : value.entries()) {
			if (const Value* found = find_member(entry.second, name)) {
				return found;
			}
		}
	}
	if (value.is_array()) {
		for (const Value& item : value.items()) {
			if (const Value* found = find_member(item, name)) {
				return found;
			}
		}
	}
	return nullptr;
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

/// @brief @p f's song playing on the internal clock from its start for the scope, stopped on exit.
struct Playing {
	spec::QuietAudio quiet;
	explicit Playing(spec::SongFixture& f) {
		deluge::test::make_current(f.song);
		playbackHandler.playbackState = 0;
		playbackHandler.recording = RecordingMode::OFF;
		AudioEngine::audioSampleTimer = 10 * 44100;
		playbackHandler.timeNextTimerTickBig = 0;
		playbackHandler.timeLastTimerTickBig = 0;
		playbackHandler.lastTimerTickActioned = 0;
		playbackHandler.nextTimerTickScheduled = 0;
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		spec::midi_out::clear();
	}
	Playing(const Playing&) = delete;
	Playing& operator=(const Playing&) = delete;
	~Playing() { playbackHandler.endPlayback(); }
};

/// @brief Renders windows, each taking the waiting batch first as the render does, until the clock has actioned
///        @p tick.
void play_until(int64_t tick) {
	constexpr size_t kWindowFrames = 128;
	for (int32_t i = 0; i < 1 << 20 && playbackHandler.getActualSwungTickCount() < tick; ++i) {
		AudioEngine::audioSampleTimer += kWindowFrames;
		deluge::memory::noteRenderBlock(true);
		currentSong->live.rows.take(*currentSong);
		size_t frames = kWindowFrames;
		AudioEngine::tickSongFinalizeWindows(frames);
		deluge::memory::noteRenderBlock(false);
	}
}

/// @return The status byte of each note message for @p pitch the MIDI out sent since the last call, in order.
std::vector<std::string> note_statuses(int32_t pitch) {
	std::istringstream bytes{spec::midi_out::take()};
	std::vector<std::string> found;
	std::string status;
	std::string key;
	while (bytes >> status) {
		if (status.size() == 2 && (status[0] == '8' || status[0] == '9') && bytes >> key
		    && std::stoi(key, nullptr, 16) == pitch) {
			found.push_back(status);
		}
	}
	return found;
}

/// @return A song file holding one MIDI track whose element holds @p inner.
std::string midi_song_xml(std::string_view inner) {
	return std::string{R"(<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0-alpha" timePerTimerTick="229" timerTickFraction="-1342177280" inputTickMagnitude="2">
	<instruments>
		<midiChannel channel="2" suffix="-1">
)"} + std::string{inner}
	       + R"(
		</midiChannel>
	</instruments>
	<sessionClips>
	</sessionClips>
</song>
)";
}

/// @return @p song's first MIDI track, or null.
MIDIInstrument* first_midi(Song& song) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == OutputType::MIDI_OUT) {
			return static_cast<MIDIInstrument*>(output);
		}
	}
	return nullptr;
}

/// @return For each MIDI channel among @p statuses (status bytes, as note_statuses() gives them) whose note-ons its
///         note-offs don't match, "<channel nibble>:<ons less offs>".
std::vector<std::string> unended(const std::vector<std::string>& statuses) {
	std::array<int32_t, 16> open{};
	for (const std::string& status : statuses) {
		const int32_t channel = std::stoi(status.substr(1), nullptr, 16);
		open[static_cast<std::size_t>(channel)] += status[0] == '9' ? 1 : -1;
	}
	std::vector<std::string> found;
	for (std::size_t channel = 0; channel < open.size(); ++channel) {
		if (open[channel] != 0) {
			found.push_back(std::format("{:x}:{}", channel, open[channel]));
		}
	}
	return found;
}

/// @brief A note on @p f's clip's row for @p pitch from tick 0 for @p length ticks, its row marked for the pass.
void place_note(spec::SongFixture& f, int32_t pitch, int32_t length) {
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
	NoteRow* row = f.clip->getOrCreateNoteRowForYNote(pitch, stack)->getNoteRow();
	{
		const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
		if (const auto at = row->write_notes().insert_sorted(0)) {
			row->write_notes()[static_cast<std::size_t>(*at)] =
			    deluge::project::new_note(0, length, static_cast<uint8_t>(90));
		}
	}
	f.song->live.rows.mark(deluge::project::ClipId{f.clip->id()}, std::nullopt);
}

/// Restores the first two gate and CV channels as the case found them.
struct KeepGates {
	std::array<GateChannel, 2> gates{cvEngine.gateChannels[0], cvEngine.gateChannels[1]};
	std::array<CVChannel, 2> cvs{cvEngine.cvChannels[0], cvEngine.cvChannels[1]};
	KeepGates() {
		for (GateChannel& gate : std::span{cvEngine.gateChannels, 2}) {
			gate.on = false;
			gate.mode = GateType::V_TRIG;
		}
	}
	KeepGates(const KeepGates&) = delete;
	KeepGates& operator=(const KeepGates&) = delete;
	~KeepGates() {
		std::ranges::copy(gates, cvEngine.gateChannels);
		std::ranges::copy(cvs, cvEngine.cvChannels);
	}
};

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

	it("builds a kit row's plays without drawing an arp pattern", _ {
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* gate = spec::add_drum<GateDrum>(f);
		const auto drawn = [] {
			ArpeggiatorSettings arp;
			return arp.notePattern;
		};
		deluge::seed_pattern_noise(7);
		const auto alone = drawn();
		deluge::seed_pattern_noise(7);
		static_cast<void>(plays_from_records(*gate));
		expect(drawn()).to_equal(alone);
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

	it("plays a replacing track's channel before any take", _ {
		spec::SongFixture f = settled_midi_song();
		ParamManagerForTimeline params;
		params.setupMIDI();
		auto* added = static_cast<MIDIInstrument*>(StorageManager::createNewInstrument(OutputType::MIDI_OUT, &params));
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			added->setChannel(9); // its holder: no record yet
			f.song->replaceInstrument(f.instrument, added);
		}
		const uint32_t unseeded = deluge::render_plays_unseeded();
		const int32_t channel = on_render(*added).channel;
		expect(std::tuple{channel, deluge::render_plays_unseeded()}).to_equal(std::tuple{9, unseeded});
		pass(*f.song);
		take(*f.song);
	});

	it("plays an incoming song's tracks from its publish", _ {
		spec::SongFixture current = spec::make_synth_song();
		spec::SongFixture other = spec::make_midi_song();
		deluge::test::make_current(current.song);
		auto& midi = static_cast<MIDIInstrument&>(*other.instrument);
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			midi.setChannel(11);
		}
		const bool published = deluge::bridge::publish_incoming(*other.song);
		const int32_t channel = on_render(midi).channel;
		deluge::model::discard_incoming();
		deluge::test::make_current(nullptr);
		expect(std::tuple{published, channel}).to_equal(std::tuple{true, 11});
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

	it("collapses MPE as the take says", _ {
		spec::SongFixture f = settled_midi_song();
		auto& midi = static_cast<MIDIInstrument&>(*f.instrument);
		const auto collapses = [&] {
			deluge::memory::noteRenderBlock(true);
			const bool v = midi.collapsesMpe();
			deluge::memory::noteRenderBlock(false);
			return v;
		};
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			midi.setCollapseMPE(false);
		}
		pass(*f.song);
		const bool before = collapses();
		take(*f.song);
		expect(std::tuple{before, collapses()}).to_equal(std::tuple{true, false});
	});

	it("plays the CV2 mode the take brought", _ {
		spec::SongFixture f = spec::make_cv_song();
		pass(*f.song);
		take(*f.song);
		auto& cv = static_cast<CVInstrument&>(*f.instrument);
		const auto mode = [&] {
			deluge::memory::noteRenderBlock(true);
			const deluge::project::CVMode m = cv.cvMode(1);
			deluge::memory::noteRenderBlock(false);
			return m;
		};
		const deluge::project::CVMode old = mode();
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			cv.setCV2Mode(deluge::project::CVMode::VELOCITY);
		}
		pass(*f.song);
		const deluge::project::CVMode before = mode();
		take(*f.song);
		expect(std::tuple{before, mode()}).to_equal(std::tuple{old, deluge::project::CVMode::VELOCITY});
	});

	it("reads a MIDI track's plays once per post-arp note-on and note-off, a CV track's once per note", _ {
		spec::SongFixture midi_song = settled_midi_song();
		auto& midi = static_cast<MIDIInstrument&>(*midi_song.instrument);
		spec::SongFixture cv_song = spec::make_cv_song();
		pass(*cv_song.song);
		take(*cv_song.song);
		auto& cv = static_cast<CVInstrument&>(*cv_song.instrument);
		const auto checks = [](NonAudioInstrument& track) {
			ArpNote note;
			note.velocity = 100;
			deluge::memory::noteRenderBlock(true);
			const uint32_t before = deluge::memory::renderTierChecks();
			track.noteOnPostArp(60, &note, 0);
			track.noteOffPostArp(60, note.outputMemberChannel[0], 64, 0);
			const uint32_t made = deluge::memory::renderTierChecks() - before;
			deluge::memory::noteRenderBlock(false);
			return made;
		};
		spec::midi_out::clear();
		// A CV note's gate goes off on the pitch channel its note-on stored, reading no plays
		expect(std::tuple{checks(midi), checks(cv)}).to_equal(std::tuple{uint32_t{2}, uint32_t{1}});
	});

	it("switches an audio track's source and its monitoring in one take", _ {
		spec::SongFixture f = spec::make_synth_song();
		AudioOutput* audio = f.song->createNewAudioOutput();
		pass(*f.song);
		take(*f.song);
		const auto seen = [&] {
			deluge::memory::noteRenderBlock(true);
			const auto v = std::tuple{static_cast<const Output*>(audio->playedSource()), f.instrument->shouldRenderInSong()};
			deluge::memory::noteRenderBlock(false);
			return v;
		};
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			audio->setInputChannel(AudioInputChannel::SPECIFIC_OUTPUT);
			audio->setOutputRecordingFrom(f.instrument);
			audio->setMode(AudioOutputMode::looper);
		}
		pass(*f.song);
		const auto before = seen();
		take(*f.song);
		const auto after = seen();
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			audio->setMode(AudioOutputMode::player); // the scene ends with no track monitoring the synth
		}
		const Output* synth = f.instrument;
		expect(std::tuple{before, after})
		    .to_equal(std::tuple{std::tuple{static_cast<const Output*>(nullptr), true}, std::tuple{synth, false}});
	});

	it("plays a MIDI kit row's note from the take", _ {
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		pass(*f.song);
		take(*f.song);
		const auto note = [&] {
			deluge::memory::noteRenderBlock(true);
			const uint8_t n = drum->note();
			deluge::memory::noteRenderBlock(false);
			return n;
		};
		const uint8_t old = note();
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			drum->setNote(64);
		}
		pass(*f.song);
		const uint8_t before = note();
		take(*f.song);
		expect(std::tuple{before, note()}).to_equal(std::tuple{old, uint8_t{64}});
	});

	it("ends a MIDI track's note on the channel it went out on after a channel change", _ {
		spec::SongFixture f = settled_midi_song();
		auto& midi = static_cast<MIDIInstrument&>(*f.instrument);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		NoteRow* row = f.clip->getOrCreateNoteRowForYNote(60, stack)->getNoteRow();
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			if (const auto at = row->write_notes().insert_sorted(0)) {
				row->write_notes()[static_cast<std::size_t>(*at)] =
				    deluge::project::new_note(0, 48, static_cast<uint8_t>(90));
			}
		}
		f.song->live.rows.mark(deluge::project::ClipId{f.clip->id()}, std::nullopt);
		pass(*f.song);
		take(*f.song);
		const Playing playing{f};
		play_until(24); // the note sounds on the first channel
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			midi.setChannel(1);
		}
		pass(*f.song);
		play_until(60); // taken, then the note's end
		// The off goes where the on went (the arp note's outputMemberChannel), not on the channel the track has now
		expect(note_statuses(60)).to_equal(std::vector<std::string>{"90", "80"});
	});

	it("ends a MIDI track's note as a plain note after the track moves to an MPE zone", _ {
		spec::SongFixture f = settled_midi_song();
		auto& midi = static_cast<MIDIInstrument&>(*f.instrument);
		place_note(f, 60, 48);
		pass(*f.song);
		take(*f.song);
		const Playing playing{f};
		play_until(24); // the note sounds on the first channel
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			midi.setChannel(MIDI_CHANNEL_MPE_LOWER_ZONE);
		}
		pass(*f.song);
		play_until(60); // taken, then the note's end
		// Sent as the zone's, the off would go only to a device with that zone on: DIN, with none, would keep the note
		expect(note_statuses(60)).to_equal(std::vector<std::string>{"90", "80"});
	});

	it("ends a MIDI track's note on its channel after the track moves to an internal destination", _ {
		spec::SongFixture f = settled_midi_song();
		auto& midi = static_cast<MIDIInstrument&>(*f.instrument);
		place_note(f, 60, 48);
		pass(*f.song);
		take(*f.song);
		const Playing playing{f};
		play_until(24);
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			midi.setChannel(MIDI_CHANNEL_TRANSPOSE);
		}
		pass(*f.song);
		play_until(60);
		expect(note_statuses(60)).to_equal(std::vector<std::string>{"90", "80"});
	});

	it("ends each of an arpeggiated MIDI track's notes on its own channel across a channel change", _ {
		spec::SongFixture f = settled_midi_song();
		auto& midi = static_cast<MIDIInstrument&>(*f.instrument);
		f.clip->arpSettings.mode = ArpMode::ARP;
		place_note(f, 60, 144);
		pass(*f.song);
		take(*f.song);
		const Playing playing{f};
		play_until(50); // the arp's steps on the first channel, one of them sounding
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			midi.setChannel(1);
		}
		pass(*f.song);
		play_until(240); // taken, steps on the second channel, then the note's end
		const std::vector<std::string> statuses = note_statuses(60);
		expect(std::tuple{std::ranges::count(statuses, "90") > 1, std::ranges::count(statuses, "91") > 0})
		    .to_equal(std::tuple{true, true});
		expect(unended(statuses)).to_equal(std::vector<std::string>{});
	});

	it("ends each of an arpeggiated MIDI kit row's notes on its own channel across a channel change", _ {
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setNote(36);
			drum->setChannel(0);
		}
		deluge::edits::laneArpSettingFor(*drum, "arpeggiator/arpMode", Value::make_text("arp")); // heard from the take
		auto& kit = *static_cast<Kit*>(f.clip->output);
		pass(*f.song);
		take(*f.song);
		const Playing playing{f};
		const int16_t mpe[kNumExpressionDimensions]{};
		kit.note_on_pre_arp(*f.song, *f.clip, *drum->lane(), 90, mpe);
		play_until(50);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setChannel(1);
		}
		pass(*f.song);
		play_until(98);
		kit.note_off_pre_arp(*f.song, *f.clip, *drum->lane());
		play_until(144);
		const std::vector<std::string> statuses = note_statuses(36);
		expect(std::tuple{std::ranges::count(statuses, "90") > 1, std::ranges::count(statuses, "91") > 0})
		    .to_equal(std::tuple{true, true});
		expect(unended(statuses)).to_equal(std::vector<std::string>{});
	});

	it("ends a CV track's gate on the channel it went out on after a channel change", _ {
		const KeepGates keep;
		spec::SongFixture f = spec::make_cv_song();
		auto& cv = static_cast<CVInstrument&>(*f.instrument);
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			cv.setChannel(0);
		}
		pass(*f.song);
		take(*f.song);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		NoteRow* row = f.clip->getOrCreateNoteRowForYNote(60, stack)->getNoteRow();
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			if (const auto at = row->write_notes().insert_sorted(0)) {
				row->write_notes()[static_cast<std::size_t>(*at)] =
				    deluge::project::new_note(0, 48, static_cast<uint8_t>(90));
			}
		}
		f.song->live.rows.mark(deluge::project::ClipId{f.clip->id()}, std::nullopt);
		pass(*f.song);
		take(*f.song);
		const Playing playing{f};
		play_until(24); // the gate is on on the first channel
		const bool sounding = cvEngine.gateChannels[0].on;
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			cv.setChannel(1);
		}
		pass(*f.song);
		play_until(60); // taken, then the note's end
		expect(std::tuple{sounding, cvEngine.gateChannels[0].on, cvEngine.gateChannels[1].on})
		    .to_equal(std::tuple{true, false, false});
	});

	it("ends a MIDI kit row's note on the channel it went out on after the row's channel changes", _ {
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setNote(36);
			drum->setChannel(0);
		}
		auto& kit = *static_cast<Kit*>(f.clip->output);
		pass(*f.song);
		take(*f.song);
		const Playing playing{f};
		const int16_t mpe[kNumExpressionDimensions]{};
		kit.note_on_pre_arp(*f.song, *f.clip, *drum->lane(), 90, mpe);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setChannel(1);
		}
		kit.note_off_pre_arp(*f.song, *f.clip, *drum->lane());
		expect(note_statuses(36)).to_equal(std::vector<std::string>{"90", "80"});
	});

	it("ends a gate kit row's gate on the channel it went out on after the row's channel changes", _ {
		const KeepGates keep;
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* drum = spec::add_drum<GateDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setChannel(0);
		}
		auto& kit = *static_cast<Kit*>(f.clip->output);
		pass(*f.song);
		take(*f.song);
		const Playing playing{f};
		const int16_t mpe[kNumExpressionDimensions]{};
		kit.note_on_pre_arp(*f.song, *f.clip, *drum->lane(), 90, mpe);
		const bool sounding = cvEngine.gateChannels[0].on;
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setChannel(1);
		}
		kit.note_off_pre_arp(*f.song, *f.clip, *drum->lane());
		expect(std::tuple{sounding, cvEngine.gateChannels[0].on, cvEngine.gateChannels[1].on})
		    .to_equal(std::tuple{true, false, false});
	});
	it("plays a kit row's arp setting from the take", _ {
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* gate = spec::add_drum<GateDrum>(f);
		pass(*f.song);
		take(*f.song);
		const ArpOctaveMode old = gate->arpSettings.octaveMode;
		deluge::edits::laneArpSettingFor(*gate, "arpeggiator/octaveMode", Value::make_text("down"));
		pass(*f.song);
		const ArpOctaveMode before = gate->arpSettings.octaveMode;
		take(*f.song);
		expect(std::tuple{before, gate->arpSettings.octaveMode}).to_equal(std::tuple{old, ArpOctaveMode::DOWN});
	});

	it("turns a kit row's arp on at its silence, not at the take", _ {
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* gate = spec::add_drum<GateDrum>(f);
		pass(*f.song);
		take(*f.song);
		deluge::edits::laneArpSettingFor(*gate, "arpeggiator/arpMode", Value::make_text("arp"));
		expect(gate->arpSettings.mode).to_equal(ArpMode::ARP);
		pass(*f.song);
		take(*f.song);
	});

	it("plays a MIDI kit row's turned note on both tiers at once", _ {
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		pass(*f.song);
		take(*f.song);
		const uint8_t old = on_render(*drum).note;
		const bool turned = drum->modEncoderAction(nullptr, 4, 1);
		const uint8_t played = on_render(*drum).note;
		expect(std::tuple{turned, played, drum->note()})
		    .to_equal(std::tuple{true, static_cast<uint8_t>(old + 1), static_cast<uint8_t>(old + 1)});
		pass(*f.song);
		take(*f.song);
	});

	it("applies only the entries whose plays changed", _ {
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* first = spec::add_drum<MIDIDrum>(f);
		static_cast<void>(spec::add_drum<MIDIDrum>(f));
		pass(*f.song);
		take(*f.song);
		const uint32_t applied = deluge::model::plays_applied();
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			first->setNote(70);
		}
		pass(*f.song);
		take(*f.song);
		expect(std::tuple{deluge::model::plays_applied() - applied, on_render(*first).note})
		    .to_equal(std::tuple{uint32_t{1}, uint8_t{70}});
	});

	it("stages nothing for a record write that changes no plays", _ {
		spec::SongFixture f = spec::make_kit_song();
		static_cast<void>(spec::add_drum<MIDIDrum>(f));
		MIDIDrum* second = spec::add_drum<MIDIDrum>(f);
		pass(*f.song);
		take(*f.song);
		const deluge::model::TrackTable* published = deluge::model::published_tracks();
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			static_cast<Kit*>(f.instrument)->select_drum(second);
		}
		pass(*f.song);
		const bool behind = deluge::model::tracks_behind_newest();
		take(*f.song);
		expect(std::tuple{behind, deluge::model::published_tracks(), deluge::model::records_changed(*f.song)})
		    .to_equal(std::tuple{false, published, false});
	});

	it("restarts a kit row's arp once when a restart field changes", _ {
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* gate = spec::add_drum<GateDrum>(f);
		pass(*f.song);
		take(*f.song);
		gate->arpSettings.flagForceArpRestart = false;
		deluge::edits::laneArpSettingFor(*gate, "arpeggiator/octaveMode", Value::make_text("down"));
		deluge::edits::laneArpSettingFor(*gate, "arpeggiator/numOctaves", Value::make_integer(3));
		pass(*f.song);
		take(*f.song);
		const bool restarted = gate->arpSettings.flagForceArpRestart;
		gate->arpSettings.flagForceArpRestart = false;
		pass(*f.song);
		take(*f.song);
		expect(std::tuple{restarted, gate->arpSettings.flagForceArpRestart}).to_equal(std::tuple{true, false});
	});

	it("restarts nothing for a change of a field that asks none", _ {
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* gate = spec::add_drum<GateDrum>(f);
		pass(*f.song);
		take(*f.song);
		gate->arpSettings.flagForceArpRestart = false;
		deluge::edits::laneArpSettingFor(*gate, "arpeggiator/numOctaves", Value::make_integer(3));
		pass(*f.song);
		take(*f.song);
		expect(std::tuple{gate->arpSettings.numOctaves, gate->arpSettings.flagForceArpRestart})
		    .to_equal(std::tuple{uint8_t{3}, false});
	});

	it("keeps what the render's arp generated across a settings take", _ {
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* gate = spec::add_drum<GateDrum>(f);
		pass(*f.song);
		take(*f.song);
		gate->arpSettings.lockedNoteProbabilityValues[0] = 11; // the render's arp, as it generates
		deluge::edits::laneArpSettingFor(*gate, "arpeggiator/numOctaves", Value::make_integer(3));
		pass(*f.song);
		take(*f.song);
		expect(std::tuple{gate->arpSettings.numOctaves, gate->arpSettings.lockedNoteProbabilityValues[0]})
		    .to_equal(std::tuple{uint8_t{3}, int8_t{11}});
	});

	it("brings a record's generated values to the working arp at the take", _ {
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* gate = spec::add_drum<GateDrum>(f);
		pass(*f.song);
		take(*f.song);
		const int8_t prior = gate->arpSettings.notePattern[0];
		const int8_t wanted = prior == 3 ? int8_t{4} : int8_t{3};
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			std::optional<deluge::project::ArpRecord>& arp = gate->writeDoc()->arp.write();
			if (!arp) {
				arp.emplace();
			}
			deluge::project::ArpGenerated generated;
			generated.note_pattern[0] = wanted;
			arp->generated = generated;
		}
		pass(*f.song);
		const int8_t before = gate->arpSettings.notePattern[0];
		take(*f.song);
		expect(std::tuple{before, gate->arpSettings.notePattern[0]}).to_equal(std::tuple{prior, wanted});
	});

	it("saves what the kit row's arp generated as it played", _ {
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* gate = spec::add_drum<GateDrum>(f);
		pass(*f.song);
		take(*f.song);
		gate->arpSettings.lockedNoteProbabilityValues[0] = 13; // the render's arp, as it generates
		ValueSerializer writer;
		{
			ActiveWriterScope scope(writer);
			gate->writeArpeggiatorToFile(writer);
		}
		const std::optional<Value> written = writer.finish();
		const Value* locked = written ? find_member(*written, "lockedNoteProbArray") : nullptr;
		const std::string saved = locked != nullptr && locked->is_text() ? std::string{locked->str()} : std::string{};
		expect(saved.size() >= 2 ? std::stoi(saved.substr(0, 2), nullptr, 16) : -1).to_equal(13);
	});

	it("reads a loaded MIDI track's settings from its record", _ {
		Song* const before = currentSong;
		Song* song = spec::load_song(midi_song_xml(R"(<polyToMonoConversion aftertouch="0" mpe="0" yCC="1" />)"));
		MIDIInstrument* midi = song != nullptr ? first_midi(*song) : nullptr;
		expect(midi).not_().to_be_null();
		if (midi != nullptr && midi->doc() != nullptr) {
			deluge::test::make_current(song);
			const bool loaded = midi->collapsesMpe();
			{
				const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
				midi->writeDoc()->device.write().collapse_mpe = true; // the record alone, as an undo leaves it
			}
			expect(std::tuple{loaded, midi->collapsesMpe()}).to_equal(std::tuple{false, true});
		}
		deluge::test::make_current(before);
	});

	it("plays a decoded gate row's arp as a new one", _ {
		Song* const before = currentSong;
		Song* song = spec::load_song(R"(<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0-alpha" timePerTimerTick="229" timerTickFraction="-1342177280" inputTickMagnitude="2">
	<instruments>
		<kit presetName="RSK" presetFolder="KITS" defaultVelocity="100" modFXType="none" lpfMode="24dB">
			<soundSources>
				<gateOutput name="RSG" id="1" channel="0" />
			</soundSources>
		</kit>
	</instruments>
	<sessionClips>
		<instrumentClip instrumentPresetName="RSK" instrumentPresetFolder="KITS" isPlaying="1" length="1536" section="0">
			<kitParams volume="0x00000000" />
			<noteRows>
				<noteRow drumId="1" noteDataWithSplitProb="0x0000000000000600404014000000" />
			</noteRows>
		</instrumentClip>
	</sessionClips>
</song>)");
		Kit* kit = nullptr;
		for (Output* output = song != nullptr ? song->live.media.first_output.head() : nullptr; output != nullptr;
		     output = output->next) {
			if (output->type == OutputType::KIT) {
				kit = static_cast<Kit*>(output);
			}
		}
		auto* clip = kit != nullptr ? static_cast<InstrumentClip*>(kit->getActiveClip()) : nullptr;
		Drum* gate = clip != nullptr && std::ssize(clip->noteRows) == 1 ? clip->noteRows[0].drum : nullptr;
		expect(gate).not_().to_be_null();
		if (gate != nullptr) {
			expect(gate->doc()).not_().to_be_null();
		}
		if (gate != nullptr && gate->doc() != nullptr) {
			expect(gate->doc()->arp.value().has_value()).to_be_true();
		}
		if (gate != nullptr && gate->doc() != nullptr && gate->doc()->arp.value()) {
			deluge::test::make_current(song);
			pass(*song);
			take(*song);
			expect(std::tuple{int{gate->doc()->arp.value()->num_octaves}, int{gate->arpSettings.numOctaves},
			                  deluge::model::audit_plays(*song).size()})
			    .to_equal(std::tuple{int{deluge::project::kGateRowArpOctaves}, int{deluge::project::kGateRowArpOctaves},
			                         std::size_t{0}});
		}
		deluge::test::make_current(before);
	});

	it("writes a CV channel to the record only", _ {
		spec::SongFixture f = spec::make_cv_song();
		pass(*f.song);
		take(*f.song);
		auto& cv = static_cast<CVInstrument&>(*f.instrument);
		const auto played_mode = [&] {
			deluge::memory::noteRenderBlock(true);
			const deluge::project::CVMode m = cv.cvMode(0);
			deluge::memory::noteRenderBlock(false);
			return m;
		};
		const deluge::project::CVMode old = played_mode();
		const int32_t unbound = [&] {
			cv.unbindModel(); // what the engine holds of its own, the record aside
			const int32_t c = cv.getChannel();
			cv.bindModel(f.song->project);
			return c;
		}();
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			cv.setChannel(1); // the fixture's track plays both channels (2)
		}
		cv.unbindModel();
		const int32_t held = cv.getChannel();
		cv.bindModel(f.song->project);
		expect(std::tuple{static_cast<int32_t>(cv.doc()->device->channel), held, played_mode()})
		    .to_equal(std::tuple{1, unbound, old});
	});

	it("follows an audio track's source from its record", _ {
		spec::SongFixture f = spec::make_synth_song();
		AudioOutput* audio = f.song->createNewAudioOutput();
		AudioOutput* other = f.song->createNewAudioOutput();
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			audio->setInputChannel(AudioInputChannel::SPECIFIC_OUTPUT);
			audio->setOutputRecordingFrom(f.instrument);
			audio->setMode(AudioOutputMode::looper);
		}
		const uint32_t id = *audio->id();
		deluge::project::Shared<deluge::project::DocOutput> was = f.song->project.output_structure.version(id);
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			audio->setOutputRecordingFrom(other);
		}
		deluge::project::CapturedVersions pairs;
		pairs.of<deluge::project::OutputRecords>().push_back(
		    {.key = id, .before = std::move(was), .after = f.song->project.output_structure.version(id)});
		deluge::edits::RecordPairs undo_of{std::move(pairs)};
		deluge::edits::Context ctx{*f.song, f.song->project};
		bool undone = false;
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Runtime};
			undone = undo_of.apply(ctx).has_value();
		}
		const Output* source = audio->getOutputRecordingFrom();
		const Output* recording = f.instrument->getOutputRecordingThis();
		const Output* other_recording = other->getOutputRecordingThis();
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			audio->setMode(AudioOutputMode::player); // the scene ends with no track monitoring the synth
		}
		const Output* synth = f.instrument;
		const Output* track = audio;
		expect(std::tuple{undone, source, recording, other_recording})
		    .to_equal(std::tuple{true, synth, track, static_cast<const Output*>(nullptr)});
	});
});
// clang-format on

DELUGE_SPEC(track_plays_spec, track_plays_spec_body)
