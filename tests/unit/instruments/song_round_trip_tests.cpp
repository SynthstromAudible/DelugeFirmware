// A song saved and loaded back through the firmware's own writer and reader (Song::writeToFile(),
// Song::readFromFile()), with every parameter of every kind set: each clip's and the song's values, a synth's and a
// drum's routes, a MIDI clip's CCs, and automation. Everything loads back as it was saved.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "instruments.h"
#include "loaded_song.h"
#include "model/clip/clip.h"
#include "model/clip/clip_instance.h"
#include "modulation/automation/auto_param.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param_node.h"
#include "modulation/patch/patch_cable.h"
#include "param_contents.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "song_files.h"
#include <array>
#include <cmath>
#include <format>
#include <functional>
#include <string>
#include <vector>

using param_contents::addRoute;
using param_contents::automate;
using param_contents::contents;
using param_contents::distinct;
using param_contents::setAll;

TEST_GROUP(SongRoundTripTests){};

namespace {
// A song with a synth, a kit with a sound drum, an audio output and a MIDI clip, every parameter of each set apart from
// the others, routes on the synth and the drum, CCs on the MIDI clip and automation in each clip, saves and loads back
// through saveAndLoad with each value, route and automation node as it was, but an automated parameter, which starts at
// what its curve plays at the loop start.
void everyParameterLoadsBack(std::function<Song*(Song&)> const& saveAndLoad) {
	Instruments world;
	InstrumentClip* midi_clip = world.addMidiClip();
	addRoute(world.synth_clip->paramManager, PatchSource::LFO_GLOBAL_1, params::LOCAL_PITCH_ADJUST);
	addRoute(world.synth_clip->paramManager, PatchSource::ENVELOPE_1, params::LOCAL_LPF_FREQ);
	addRoute(world.synth_clip->paramManager, PatchSource::VELOCITY, params::GLOBAL_VOLUME_POST_FX);
	addRoute(world.row->paramManager, PatchSource::RANDOM, params::LOCAL_PAN);
	// Expression: what MPE and a controller's bend, pressure and mod wheel set, which a load makes for each sound and
	// each MIDI clip. A kit clip has none: its rows do.
	CHECK(world.synth_clip->paramManager.getOrCreateExpressionParamSet() != nullptr);
	CHECK(world.row->paramManager.getOrCreateExpressionParamSet(true) != nullptr);
	CHECK(midi_clip->paramManager.getOrCreateExpressionParamSet() != nullptr);
	MIDIParamCollection* ccs = midi_clip->paramManager.getMIDIParamCollection();
	for (int32_t cc : {1, 7, 74, 119}) {
		CHECK(ccs->params.getOrCreateParamFromCC(cc) != nullptr);
	}
	uint32_t next = 0;
	const std::array<ParamManager*, 6> managers{&world.song->paramManager,       &world.synth_clip->paramManager,
	                                            &world.kit_clip->paramManager,   &world.row->paramManager,
	                                            &world.audio_clip->paramManager, &midi_clip->paramManager};
	for (ParamManager* manager : managers) {
		setAll(*manager, next);
	}

	// The song's tempo, as its tempo knob sets it.
	world.song->setBPM(137.25F, false);

	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto clip_stack = [&](Clip* clip, ModControllable* controls, ParamManager& manager) {
		return world.stack(memory)->addTimelineCounter(clip)->addOtherTwoThingsButNoNoteRow(controls, &manager);
	};
	automate(clip_stack(world.synth_clip, world.synth, world.synth_clip->paramManager)
	             ->getPatchedAutoParamFromId(params::LOCAL_LPF_FREQ),
	         distinct(next), 24);
	automate(clip_stack(world.synth_clip, world.synth, world.synth_clip->paramManager)
	             ->getUnpatchedAutoParamFromId(params::UNPATCHED_PORTAMENTO),
	         distinct(next), 36);
	automate(clip_stack(world.kit_clip, world.kit, world.kit_clip->paramManager)
	             ->getUnpatchedAutoParamFromId(params::UNPATCHED_MOD_FX_RATE),
	         distinct(next), 48);
	automate(world.stack(memory)
	             ->addTimelineCounter(world.kit_clip)
	             ->addNoteRow(0, world.row)
	             ->addOtherTwoThings(world.drum, &world.row->paramManager)
	             ->getPatchedAutoParamFromId(params::LOCAL_LPF_FREQ),
	         distinct(next), 12);
	automate(clip_stack(world.audio_clip, world.audio, world.audio_clip->paramManager)
	             ->getUnpatchedAutoParamFromId(params::UNPATCHED_PAN),
	         distinct(next), 60);

	const std::vector<std::string> saved = contents(*world.song, true);
	Song* loaded = saveAndLoad(*world.song);
	CHECK(loaded != nullptr);
	const std::vector<std::string> read = contents(*loaded, false);
	loaded->~Song();
	delugeDealloc(loaded);

	std::string differences = param_contents::differences(saved, read);
	if (!differences.empty()) {
		FAIL(("loaded otherwise than saved:\n" + differences).c_str());
	}
}
} // namespace

// Saved to memory and loaded from it.
TEST(SongRoundTripTests, EveryParameterLoadsBackAsSaved) {
	everyParameterLoadsBack([](Song& song) {
		std::string text = save(song);
		return load(text);
	});
}

// Saved to a card as the song save screen saves it and loaded from it as the song load screen loads it, the writer and
// reader going a cluster at a time, so the song's values and nodes cross clusters' ends.
TEST(SongRoundTripTests, EveryParameterLoadsBackFromACard) {
	firmware_host::CardIn card;
	CHECK(card.mounted == Error::NONE);
	everyParameterLoadsBack([](Song& song) {
		saveToCard(song, "SONGS/SONG001.XML");
		return loadFromCard("SONGS/SONG001.XML");
	});
}

// A song's tempo automation, saved to a card and loaded back, plays in the arrangement: arrangement playback
// (Arrangement::setupPlayback(), resetPlayPos(), doTickForward()) gives the song each node's tempo, holding it until
// the next, and started part way up a ramp, the tempo part way up it. A song loads into session playback, which plays
// the song's own tempo, and leaving the arrangement plays it again.
TEST(SongRoundTripTests, ASongsTempoAutomationFromACardPlaysInTheArrangement) {
	firmware_host::CardIn card;
	CHECK(card.mounted == Error::NONE);
	Instruments world;
	// The song's own tempo, as its tempo knob sets it.
	world.song->setBPM(97.5F, false);
	// Tempo automation, in hundredths of a BPM (playback/tempo.h): 120 from the start, ramping to 137.25 by tick 192,
	// then 90.5 from tick 384.
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithAutoParam* tempo = world.song->getModelStackWithParam(
	    world.song->addToModelStack(setupModelStackWithSong(memory.data(), world.song)), params::UNPATCHED_TEMPO);
	CHECK(tempo->autoParam != nullptr);
	int32_t old_value = tempo->autoParam->getCurrentValue();
	CHECK(tempo->autoParam->setNodeAtPos(0, 12000, false) >= 0);
	CHECK(tempo->autoParam->setNodeAtPos(192, 13725, true) >= 0);
	CHECK(tempo->autoParam->setNodeAtPos(384, 9050, false) >= 0);
	tempo->paramCollection->notifyParamModifiedInSomeWay(tempo, old_value, true, false, true);
	// The synth's clip in the arrangement, past the automation's last node: with nothing left to play, arrangement
	// playback stops (Arrangement::doTickForward()).
	const int32_t i = world.synth->clipInstances.insertAtKey(0);
	ClipInstance* instance = world.synth->clipInstances.getElement(i);
	CHECK(instance != nullptr);
	instance->length = 960;
	instance->clip = world.synth_clip;

	saveToCard(*world.song, "SONGS/TEMPO.XML");
	Song* loaded = loadFromCard("SONGS/TEMPO.XML");
	CHECK(loaded != nullptr);
	DOUBLES_EQUAL(97.5, loaded->calculateBPM(), 0.01);

	// The arrangement plays the current song on the internal clock, made the playback mode as the playback handler
	// makes it to play the arrangement (PlaybackHandler::switchToArrangement()): the song plays its automation only
	// then (Song::isPlayingAutomationNow()).
	Song* const session_song = currentSong;
	PlaybackMode* const session_mode = currentPlaybackMode;
	const int32_t ticks_til_next_event = playbackHandler.swungTicksTilNextEvent;
	currentSong = loaded;
	currentPlaybackMode = &arrangement;
	playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
	arrangement.setupPlayback();
	// The tempo the song's clock runs at, in hundredths of a BPM, once played to pos as the playback handler plays a
	// swung tick (PlaybackHandler::actionSwungTick()).
	auto playTo = [&](int32_t pos) {
		playbackHandler.swungTicksTilNextEvent = 2147483647;
		arrangement.doTickForward(pos - arrangement.lastProcessedPos);
		CHECK(playbackHandler.isEitherClockActive());
		return static_cast<int32_t>(std::lround(loaded->calculateBPM() * 100));
	};
	auto startAt = [&](int32_t pos) {
		arrangement.resetPlayPos(pos);
		return playTo(pos);
	};
	// Rendering moves a ramp along between ticks (Song::renderAudio()), which these tests don't run, so the ramp is
	// checked where playback starts: half way up it, the song plays the tempo half way between its nodes', and after
	// it, its end node's.
	LONGS_EQUAL(12000, startAt(0));
	LONGS_EQUAL((12000 + 13725) / 2, startAt(96));
	LONGS_EQUAL(13725, startAt(288));
	// Played on to the step, the song plays the step's tempo, and holds it.
	LONGS_EQUAL(9050, playTo(384));
	LONGS_EQUAL(9050, playTo(480));

	// Leaving the arrangement, the song plays its own tempo again.
	playbackHandler.playbackState = 0;
	currentPlaybackMode = session_mode;
	loaded->setParamsInAutomationMode(false);
	DOUBLES_EQUAL(97.5, loaded->calculateBPM(), 0.01);

	currentSong = session_song;
	playbackHandler.swungTicksTilNextEvent = ticks_til_next_event;
	loaded->~Song();
	delugeDealloc(loaded);
}

namespace {

TimeSignature signatureOf(const char* text) {
	auto parsed = TimeSignature::parse(text);
	CHECK_TRUE(parsed.has_value());
	return *parsed;
}

// The session clip of a song with the given output type.
Clip* clipFor(Song& song, OutputType type) {
	for (int32_t i = 0; i < song.sessionClips.getNumElements(); ++i) {
		Clip* clip = song.sessionClips.getClipAtIndex(i);
		if (clip->output->type == type) {
			return clip;
		}
	}
	FAIL("no clip of that type");
	return nullptr;
}

} // namespace

// A section's time signature, with its grouping, and a clip's own override load back as saved; a clip without one
// still follows its section.
TEST(SongRoundTripTests, TimeSignaturesLoadBackAsSaved) {
	Instruments world;
	world.song->sections[1].timeSignature = signatureOf("7/8:2+2+3");
	world.kit_clip->section = 1;
	world.synth_clip->timeSignatureOverride = signatureOf("5/4");

	std::string text = save(*world.song);
	Song* loaded = load(text);
	Clip* synth = clipFor(*loaded, OutputType::SYNTH);
	Clip* kit = clipFor(*loaded, OutputType::KIT);
	const bool sectionsLoaded =
	    loaded->sections[1].timeSignature == signatureOf("7/8:2+2+3") && !loaded->sections[0].timeSignature.has_value();
	const bool synthLoaded = synth->timeSignatureOverride == signatureOf("5/4");
	const bool kitLoaded =
	    !kit->timeSignatureOverride.has_value() && kit->getEffectiveTimeSignature(*loaded) == signatureOf("7/8:2+2+3");
	loaded->~Song();
	delugeDealloc(loaded);

	CHECK_TRUE(sectionsLoaded);
	CHECK_TRUE(synthLoaded);
	CHECK_TRUE(kitLoaded);
}

// The song's time signature loads back, and a section set to 4/4 in a song that isn't stays 4/4, not following the
// song's.
TEST(SongRoundTripTests, TheSongsTimeSignatureLoadsBack) {
	Instruments world;
	world.song->timeSignature = signatureOf("3/4");
	world.song->sections[1].timeSignature = TimeSignature{};
	world.kit_clip->section = 1;

	std::string text = save(*world.song);
	Song* loaded = load(text);
	Clip* synth = clipFor(*loaded, OutputType::SYNTH);
	Clip* kit = clipFor(*loaded, OutputType::KIT);
	const bool songLoaded = loaded->timeSignature == signatureOf("3/4");
	const bool sectionsLoaded =
	    loaded->sections[1].timeSignature == TimeSignature{} && !loaded->sections[0].timeSignature.has_value();
	const bool clipsFollow = synth->getEffectiveTimeSignature(*loaded) == signatureOf("3/4")
	                         && kit->getEffectiveTimeSignature(*loaded).isDefault();
	loaded->~Song();
	delugeDealloc(loaded);

	CHECK_TRUE(songLoaded);
	CHECK_TRUE(sectionsLoaded);
	CHECK_TRUE(clipsFollow);
}

// A 4/4 song, with sections and clips that follow it, writes nothing, so a song that doesn't use time signatures saves
// as before.
TEST(SongRoundTripTests, DefaultsWriteNoTimeSignature) {
	Instruments world;
	CHECK_EQUAL(std::string::npos, save(*world.song).find("timeSignature"));
}

// A complex sound's modulators load back with the detune they were saved with
TEST(SongRoundTripTests, TheModulatorsDetunesLoadBack) {
	Instruments world;
	world.synth->synthMode = SynthMode::VIRTUAL_ANALOG;
	world.synth->analogWarpDetunes = {-50, 7};

	std::string text = save(*world.song);
	Song* loaded = load(text);
	const auto detunes = static_cast<SoundInstrument*>(clipFor(*loaded, OutputType::SYNTH)->output)->analogWarpDetunes;
	loaded->~Song();
	delugeDealloc(loaded);

	CHECK_EQUAL(-50, detunes[0]);
	CHECK_EQUAL(7, detunes[1]);
}

namespace {

// The synth clip's automation selection after a save and load of @p world's song, with @p edit applied to the saved
// text between them
template <class Edit>
std::pair<params::Kind, int32_t> selectionAfterLoad(Instruments& world, Edit edit) {
	std::string text = save(*world.song);
	edit(text);
	Song* loaded = load(text);
	auto* synth = static_cast<InstrumentClip*>(clipFor(*loaded, OutputType::SYNTH));
	const std::pair<params::Kind, int32_t> selection{synth->lastSelectedParamKind, synth->lastSelectedParamID};
	loaded->~Song();
	delugeDealloc(loaded);
	return selection;
}

// Replaces the one @p from in @p text with @p to
void replaceOnce(std::string& text, std::string const& from, std::string const& to) {
	const size_t at = text.find(from);
	CHECK_TRUE(at != std::string::npos);
	CHECK_EQUAL(std::string::npos, text.find(from, at + 1));
	text.replace(at, from.size(), to);
}

// A route's descriptor: @p source to param @p p
int32_t route(PatchSource source, int32_t p) {
	ParamDescriptor descriptor;
	descriptor.setToHaveParamAndSource(p, source);
	return static_cast<int32_t>(descriptor.data);
}

} // namespace

// A clip's automation selection loads back as saved: a patched param and a route's strength
TEST(SongRoundTripTests, AClipsAutomationSelectionLoadsBackAsSaved) {
	for (const auto& [kind, id] :
	     {std::pair{params::Kind::PATCHED, static_cast<int32_t>(params::LOCAL_PAN)},
	      std::pair{params::Kind::PATCH_CABLE, route(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_FREQ)}}) {
		Instruments world;
		world.synth_clip->lastSelectedParamKind = kind;
		world.synth_clip->lastSelectedParamID = id;
		const auto [loadedKind, loadedId] = selectionAfterLoad(world, [](std::string&) {});
		CHECK_TRUE(loadedKind == kind);
		CHECK_EQUAL(id, loadedId);
	}
}

// A song saved before the modulators' pulse widths went in, just before LOCAL_PAN, numbers every patched param from
// there on 2 lower and saves no name with the selection: it loads as the param it was saved on
TEST(SongRoundTripTests, AnOldSongsAutomationSelectionIsRenumbered) {
	struct Case {
		params::Kind kind;
		int32_t now;      // the selection as numbered now
		int32_t old;      // as an old song saved it
		char const* name; // its param's file name
	};
	const int32_t pan = params::LOCAL_PAN;
	const int32_t lpf = params::LOCAL_LPF_FREQ;
	const int32_t osc = params::LOCAL_OSC_A_VOLUME;
	for (const Case c :
	     {Case{params::Kind::PATCHED, pan, pan - 2, "pan"}, Case{params::Kind::PATCHED, osc, osc, "oscAVolume"},
	      Case{params::Kind::PATCH_CABLE, route(PatchSource::LFO_GLOBAL_1, lpf),
	           route(PatchSource::LFO_GLOBAL_1, lpf - 2), "lpfFrequency"}}) {
		Instruments world;
		world.synth_clip->lastSelectedParamKind = c.kind;
		world.synth_clip->lastSelectedParamID = c.now;
		const auto [kind, id] = selectionAfterLoad(world, [&](std::string& text) {
			replaceOnce(text, std::format("lastSelectedParamName=\"{}\"", c.name), "");
			replaceOnce(text, std::format("lastSelectedParamID=\"{}\"", c.now),
			            std::format("lastSelectedParamID=\"{}\"", c.old));
		});
		CHECK_TRUE(kind == c.kind);
		CHECK_EQUAL(c.now, id);
	}
}

namespace {

// Where an automation selection is kept: the clip of one of the outputs, or the song
enum class Selector { SYNTH, KIT, AUDIO, SONG };

char const* nameOf(Selector where) {
	switch (where) {
	case Selector::SYNTH:
		return "synth";
	case Selector::KIT:
		return "kit";
	case Selector::AUDIO:
		return "audio";
	case Selector::SONG:
		return "song";
	}
	return "";
}

OutputType outputTypeOf(Selector where) {
	switch (where) {
	case Selector::KIT:
		return OutputType::KIT;
	case Selector::AUDIO:
		return OutputType::AUDIO;
	default:
		return OutputType::SYNTH;
	}
}

void select(Song& song, Selector where, params::Kind kind, int32_t id) {
	if (where == Selector::SONG) {
		song.lastSelectedParamKind = kind;
		song.lastSelectedParamID = id;
		return;
	}
	Clip* clip = clipFor(song, outputTypeOf(where));
	clip->lastSelectedParamKind = kind;
	clip->lastSelectedParamID = id;
}

// A selection's param, as its name in a song file and the collection it's in
std::string describeSelection(params::Kind kind, int32_t id) {
	int32_t in_file = id;
	switch (kind) {
	case params::Kind::UNPATCHED_SOUND:
	case params::Kind::UNPATCHED_GLOBAL:
		in_file = params::UNPATCHED_START + id;
		break;
	case params::Kind::SEQUENCER:
		in_file = params::SEQUENCER_START + id;
		break;
	default:
		break;
	}
	return std::format("{} (kind {})", params::paramNameForFile(kind, in_file), static_cast<int32_t>(kind));
}

std::string selectionIn(Song& song, Selector where) {
	if (where == Selector::SONG) {
		return describeSelection(song.lastSelectedParamKind, song.lastSelectedParamID);
	}
	Clip* clip = clipFor(song, outputTypeOf(where));
	return describeSelection(clip->lastSelectedParamKind, clip->lastSelectedParamID);
}

// The automation selection where it's kept, after a save and load of @p world's song with @p edit applied to the saved
// text between them
template <class Edit>
std::string selectionAfterLoad(Instruments& world, Selector where, Edit edit) {
	std::string text = save(*world.song);
	edit(text);
	Song* loaded = load(text);
	std::string selection = selectionIn(*loaded, where);
	loaded->~Song();
	delugeDealloc(loaded);
	return selection;
}

// Takes the attribute @p name, if there's one, out of @p text
void eraseAttribute(std::string& text, std::string const& name) {
	const size_t at = text.find(name + "=\"");
	if (at == std::string::npos) {
		return;
	}
	const size_t end = text.find('"', at + name.size() + 2);
	CHECK_TRUE(end != std::string::npos);
	text.erase(at, end + 1 - at);
	CHECK_EQUAL(std::string::npos, text.find(name + "=\""));
}

} // namespace

// A clip's and the song's automation selection of an unpatched or a sequencer param loads back as saved: a sound's
// portamento and arp gate, a kit's arp rate, an audio clip's volume and the song's LPF frequency
TEST(SongRoundTripTests, AnUnpatchedOrSequencerAutomationSelectionLoadsBackAsSaved) {
	struct Case {
		Selector where;
		params::Kind kind;
		int32_t id;
	};
	std::string expected;
	std::string loaded;
	for (const Case c : {Case{Selector::SYNTH, params::Kind::UNPATCHED_SOUND, params::UNPATCHED_PORTAMENTO},
	                     Case{Selector::SYNTH, params::Kind::SEQUENCER, params::SEQUENCER_ARP_GATE},
	                     Case{Selector::KIT, params::Kind::SEQUENCER, params::SEQUENCER_KIT_ARP_RATE},
	                     Case{Selector::AUDIO, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_VOLUME},
	                     Case{Selector::SONG, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ}}) {
		Instruments world;
		select(*world.song, c.where, c.kind, c.id);
		expected += std::format("{}: {}\n", nameOf(c.where), describeSelection(c.kind, c.id));
		loaded += std::format("{}: {}\n", nameOf(c.where), selectionAfterLoad(world, c.where, [](std::string&) {}));
	}
	STRCMP_EQUAL(expected.c_str(), loaded.c_str());
}

// A song saved before the arpeggiator's params moved from the unpatched collections to the sequencer one numbers the
// unpatched params as they were then, and saves no name with a selection of one: it loads as the param it was saved on,
// in the collection it's kept in now
TEST(SongRoundTripTests, AnOldSongsUnpatchedAutomationSelectionIsRenumbered) {
	struct Case {
		Selector where;
		params::Kind old_kind;
		int32_t old_id; // as an old song numbered it
		params::Kind kind;
		int32_t id; // as numbered now
	};
	// The unpatched params as numbered then: the 12 shared before the arpeggiator's, its 15 from 12, then a sound's
	// portamento at 27 and a global collection's own from 27, among them the arp rate at 31, the LPF frequency at 33
	// and the volume at 40
	const params::Kind sound = params::Kind::UNPATCHED_SOUND;
	const params::Kind global = params::Kind::UNPATCHED_GLOBAL;
	const params::Kind sequencer = params::Kind::SEQUENCER;
	std::string expected;
	std::string loaded;
	for (const Case c : {Case{Selector::SYNTH, sound, 5, sound, params::UNPATCHED_SAMPLE_RATE_REDUCTION},
	                     Case{Selector::SYNTH, sound, 12, sequencer, params::SEQUENCER_ARP_GATE},
	                     Case{Selector::SYNTH, sound, 26, sequencer, params::SEQUENCER_SPREAD_VELOCITY},
	                     Case{Selector::SYNTH, sound, 27, sound, params::UNPATCHED_PORTAMENTO},
	                     Case{Selector::KIT, global, 17, sequencer, params::SEQUENCER_NOTE_PROBABILITY},
	                     Case{Selector::KIT, global, 31, sequencer, params::SEQUENCER_KIT_ARP_RATE},
	                     Case{Selector::AUDIO, global, 40, global, params::UNPATCHED_VOLUME},
	                     Case{Selector::SONG, global, 33, global, params::UNPATCHED_LPF_FREQ}}) {
		Instruments world;
		select(*world.song, c.where, c.kind, c.id);
		expected += std::format("{} {}: {}\n", nameOf(c.where), c.old_id, describeSelection(c.kind, c.id));
		loaded += std::format(
		    "{} {}: {}\n", nameOf(c.where), c.old_id, selectionAfterLoad(world, c.where, [&](std::string& text) {
			    eraseAttribute(text, "lastSelectedParamName");
			    replaceOnce(text, std::format("lastSelectedParamKind=\"{}\"", static_cast<int32_t>(c.kind)),
			                std::format("lastSelectedParamKind=\"{}\"", static_cast<int32_t>(c.old_kind)));
			    replaceOnce(text, std::format("lastSelectedParamID=\"{}\"", c.id),
			                std::format("lastSelectedParamID=\"{}\"", c.old_id));
		    }));
	}
	STRCMP_EQUAL(expected.c_str(), loaded.c_str());
}

namespace {

// The synth's routing after a save and load of @p world's song, with @p edit applied to the saved text between them
template <class Edit>
PhysicalRouting routingAfterLoad(Instruments& world, Edit edit) {
	std::string text = save(*world.song);
	edit(text);
	Song* loaded = load(text);
	auto* synth = static_cast<SoundInstrument*>(clipFor(*loaded, OutputType::SYNTH)->output);
	const bool physical = synth->synthMode == SynthMode::PHYSICAL;
	const PhysicalRouting routing = synth->physicalRouting;
	loaded->~Song();
	delugeDealloc(loaded);
	CHECK_TRUE(physical);
	return routing;
}

} // namespace

// A physical synth's routing loads back as saved
TEST(SongRoundTripTests, APhysicalSynthsRoutingLoadsBackAsSaved) {
	for (const PhysicalRouting routing : {PhysicalRouting::CHAIN, PhysicalRouting::PARALLEL, PhysicalRouting::PAIRS}) {
		Instruments world;
		world.synth->setSynthMode(SynthMode::PHYSICAL, world.song);
		world.synth->physicalRouting = routing;
		CHECK_TRUE(routingAfterLoad(world, [](std::string&) {}) == routing);
	}
}

// A physical synth saved without a routing, from before there was one, or with one this firmware doesn't know, loads
// as Pairs
TEST(SongRoundTripTests, APhysicalSynthWithoutAKnownRoutingLoadsAsPairs) {
	for (char const* replacement : {"", "routing=\"spiral\""}) {
		Instruments world;
		world.synth->setSynthMode(SynthMode::PHYSICAL, world.song);
		world.synth->physicalRouting = PhysicalRouting::CHAIN;
		const PhysicalRouting routing =
		    routingAfterLoad(world, [&](std::string& text) { replaceOnce(text, "routing=\"chain\"", replacement); });
		CHECK_TRUE(routing == PhysicalRouting::PAIRS);
	}
}

// A sound in another mode writes no routing, whatever it holds
TEST(SongRoundTripTests, AVirtualAnalogSynthWritesNoRouting) {
	Instruments world;
	world.synth->setSynthMode(SynthMode::VIRTUAL_ANALOG, world.song);
	world.synth->physicalRouting = PhysicalRouting::PARALLEL;
	CHECK_EQUAL(std::string::npos, save(*world.song).find("routing=\""));
}

namespace {
// Each of a song's outputs' Track Link, in the song's order: "1" for on, "0" for off.
std::string trackLinks(Song const& song) {
	std::string links;
	for (Output* output = song.firstOutput; output != nullptr; output = output->next) {
		links += output->isTrackLinked() ? '1' : '0';
	}
	return links;
}
// A song with every kind of track: a synth, a kit, an audio track, and a MIDI and a CV track.
void addMidiAndCv(Instruments& world) {
	world.addMidiClip();
	world.addCvClip();
}
} // namespace

// A new song's tracks are created with Track Link on, whatever their kind
TEST(SongRoundTripTests, ANewSongsTracksAreCreatedWithTrackLinkOn) {
	Instruments world;
	addMidiAndCv(world);
	STRCMP_EQUAL("11111", trackLinks(*world.song).c_str());
}

// A song saved before Track Link, which wrote none, loads with every track's Track Link on
TEST(SongRoundTripTests, ASongFromBeforeTrackLinkLoadsWithItOn) {
	Instruments world;
	addMidiAndCv(world);
	for (Output* output = world.song->firstOutput; output != nullptr; output = output->next) {
		output->setTrackLink(false);
	}
	std::string text = save(*world.song);
	CHECK_EQUAL(5U, occurrences(text, "trackLink=\"0\""));
	Loaded loaded{without(text, "trackLink=\"0\"")};
	STRCMP_EQUAL("11111", trackLinks(*loaded.song).c_str());
}

// A track saved with Track Link off loads with it off, and one saved with it on loads with it on
TEST(SongRoundTripTests, EachTracksTrackLinkLoadsBackAsSaved) {
	Instruments world;
	addMidiAndCv(world);
	bool on = false;
	for (Output* output = world.song->firstOutput; output != nullptr; output = output->next) {
		output->setTrackLink(on);
		on = !on;
	}
	const std::string saved = trackLinks(*world.song);
	Loaded loaded{save(*world.song)};
	STRCMP_EQUAL(saved.c_str(), trackLinks(*loaded.song).c_str());
}
