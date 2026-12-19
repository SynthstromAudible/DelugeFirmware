// A song saved and loaded back through the firmware's own writer and reader (Song::writeToFile(),
// Song::readFromFile()), with every parameter of every kind set: each clip's and the song's values, a synth's and a
// drum's routes, a MIDI clip's CCs, and automation. Everything loads back as it was saved.
#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "model/clip/clip.h"
#include "modulation/automation/auto_param.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param_node.h"
#include "modulation/patch/patch_cable.h"
#include "song_files.h"
#include <format>
#include <limits>
#include <string>
#include <vector>

namespace {
// A value for each parameter, unlike any other in the song and unlike any default. The count wraps, in unsigned
// arithmetic, and each value is its bits as a signed one.
int32_t distinct(uint32_t& next) {
	next += 0x00A5A5A5U;
	return static_cast<int32_t>(next);
}

// The parameters a set's owner has: a sound's unpatched set has room for an output's.
int32_t usedParams(ParamSet& set) {
	return set.getParamKind() == params::Kind::UNPATCHED_SOUND ? params::UNPATCHED_SOUND_MAX_NUM : set.getNumParams();
}

// A parameter whose own value nothing sets, so a file doesn't hold it: a sound's volumes which only routes reach,
// velocity's and the sidechain's, fixed at 0 (Sound::initParams()); and the song's tempo, which follows the song's
// (Song::setBPM()).
bool isFixed(ParamSet& set, int32_t p) {
	switch (set.getParamKind()) {
	case params::Kind::PATCHED:
		return p == params::LOCAL_VOLUME || p == params::GLOBAL_VOLUME_POST_REVERB_SEND;
	case params::Kind::UNPATCHED_GLOBAL:
		return p == params::UNPATCHED_TEMPO;
	default:
		return false;
	}
}

// A curve's current value isn't saved: a loaded one starts at what it plays at the loop start, the value of its node
// there or else of its last node, held across the loop to the first. A MIDI clip's CC instead starts at its clip value.
int32_t valueAtLoopStart(AutoParam& param) {
	const ParamNode* first = param.nodeAt(0);
	if (first->pos == 0) {
		return param.getNodeValue(first);
	}
	// Ramping into the first node, the value at the loop start would be part way between.
	CHECK_FALSE(first->interpolated);
	return param.getNodeValue(param.nodeAt(param.nodeCount() - 1));
}

// A parameter's value as saved, as a load gives it back, or as it was read.
int32_t current(AutoParam& param, bool saved) {
	return saved && param.isAutomated() ? valueAtLoopStart(param) : param.getCurrentValue();
}

std::string nodes(AutoParam& param) {
	std::string text;
	for (int32_t i = 0; i < param.nodeCount(); ++i) {
		const ParamNode* node = param.nodeAt(i);
		text += std::format(" {}:{}{}", node->pos, param.getNodeValue(node), node->interpolated ? "~" : "");
	}
	return text;
}

// Sets each parameter of each of a parameter manager's collections to a distinct value: its parameter sets, its
// routes' strengths and its MIDI CCs.
void setAll(ParamManager& manager, uint32_t& next) {
	for (int32_t i = 0; i < PARAM_COLLECTIONS_STORAGE_NUM && manager.summaries[i].paramCollection != nullptr; ++i) {
		ParamCollection* collection = manager.summaries[i].paramCollection;
		switch (collection->getParamKind()) {
		case params::Kind::PATCH_CABLE: {
			auto* cables = static_cast<PatchCableSet*>(collection);
			for (int32_t c = 0; c < cables->numPatchCables; ++c) {
				// A route's strength is within +-2^30.
				cables->patchCables[c].param.setCurrentValueBasicForSetup(distinct(next) >> 2);
			}
			break;
		}
		case params::Kind::MIDI: {
			auto* ccs = static_cast<MIDIParamCollection*>(collection);
			for (int32_t c = 0; c < ccs->params.getNumElements(); ++c) {
				ccs->params.getElement(c)->param.setCurrentValueBasicForSetup(distinct(next));
			}
			break;
		}
		default: {
			auto* set = static_cast<ParamSet*>(collection);
			for (int32_t p = 0; p < usedParams(*set); ++p) {
				if (!isFixed(*set, p)) {
					set->params[p].setCurrentValueBasicForSetup(distinct(next));
				}
			}
		}
		}
	}
}

// Everything a parameter manager holds, a line for each parameter: its value and its automation's nodes. Saved, an
// automated parameter's value is the one a load gives it.
std::vector<std::string> contents(std::string const& owner, ParamManager& manager, bool saved) {
	std::vector<std::string> lines;
	for (int32_t i = 0; i < PARAM_COLLECTIONS_STORAGE_NUM && manager.summaries[i].paramCollection != nullptr; ++i) {
		ParamCollection* collection = manager.summaries[i].paramCollection;
		const auto kind = static_cast<int32_t>(collection->getParamKind());
		switch (collection->getParamKind()) {
		case params::Kind::PATCH_CABLE: {
			auto* cables = static_cast<PatchCableSet*>(collection);
			for (int32_t c = 0; c < cables->numPatchCables; ++c) {
				PatchCable& cable = cables->patchCables[c];
				lines.push_back(std::format("{} route {}->{:x} {} {}{}", owner, static_cast<int32_t>(cable.from),
				                            cable.destinationParamDescriptor.data, static_cast<int32_t>(cable.polarity),
				                            current(cable.param, saved), nodes(cable.param)));
			}
			break;
		}
		case params::Kind::MIDI: {
			auto* ccs = static_cast<MIDIParamCollection*>(collection);
			for (int32_t c = 0; c < ccs->params.getNumElements(); ++c) {
				MIDIParam* cc = ccs->params.getElement(c);
				lines.push_back(
				    std::format("{} CC {} {}{}", owner, cc->cc, cc->param.getCurrentValue(), nodes(cc->param)));
			}
			break;
		}
		default: {
			auto* set = static_cast<ParamSet*>(collection);
			for (int32_t p = 0; p < usedParams(*set); ++p) {
				lines.push_back(std::format("{} kind {} param {} {}{}", owner, kind, p, current(set->params[p], saved),
				                            nodes(set->params[p])));
			}
		}
		}
	}
	return lines;
}

// Everything the song's parameter managers hold: the song's, each clip's in the order the song has them, and each of a
// kit clip's rows'.
std::vector<std::string> contents(Song& song, bool saved) {
	std::vector<std::string> lines = contents("song", song.paramManager, saved);
	for (int32_t c = 0; c < song.sessionClips.getNumElements(); ++c) {
		Clip* clip = song.sessionClips.getClipAtIndex(c);
		std::string owner = std::format("clip {}", c);
		std::ranges::copy(contents(owner, clip->paramManager, saved), std::back_inserter(lines));
		if (clip->type == ClipType::INSTRUMENT) {
			auto* instrument_clip = static_cast<InstrumentClip*>(clip);
			for (int32_t r = 0; r < instrument_clip->noteRows.getNumElements(); ++r) {
				std::ranges::copy(contents(std::format("{} row {}", owner, r),
				                           instrument_clip->noteRows.getElement(r)->paramManager, saved),
				                  std::back_inserter(lines));
			}
		}
	}
	// A sound's routes load in the order the file lists them, not the order they were made.
	std::ranges::sort(lines);
	return lines;
}

// Adds a route to a sound's patch cables.
void addRoute(ParamManager& manager, PatchSource source, int32_t param) {
	ParamDescriptor destination;
	destination.setToHaveParamOnly(param);
	CHECK(manager.getPatchCableSet()->getPatchCableIndex(source, destination, nullptr, true) != 255);
}

// Automates a parameter over a step of a clip, as the automation editor writes a pad's step.
void automate(ModelStackWithAutoParam* stack, int32_t value, int32_t pos) {
	CHECK(stack->autoParam != nullptr);
	stack->autoParam->setLiveValuePossiblyForRegion(value, stack, pos, 12);
}
} // namespace

TEST_GROUP(SongRoundTripTests){};

// A song with a synth, a kit with a sound drum, an audio output and a MIDI clip, every parameter of each set apart from
// the others, routes on the synth and the drum, CCs on the MIDI clip and automation in each clip, saves and loads back
// with each value, route and automation node as it was, but an automated parameter, which starts at what its curve
// plays at the loop start.
TEST(SongRoundTripTests, EveryParameterLoadsBackAsSaved) {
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
	std::string text = save(*world.song);
	Song* loaded = load(text);
	const std::vector<std::string> read = contents(*loaded, false);
	loaded->~Song();
	delugeDealloc(loaded);

	std::vector<std::string> lost;
	std::ranges::set_difference(saved, read, std::back_inserter(lost));
	std::vector<std::string> gained;
	std::ranges::set_difference(read, saved, std::back_inserter(gained));
	std::string differences;
	for (std::string const& line : lost) {
		differences += "saved " + line + "\n";
	}
	for (std::string const& line : gained) {
		differences += " read " + line + "\n";
	}
	if (!differences.empty()) {
		FAIL(("loaded otherwise than saved:\n" + differences).c_str());
	}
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

// A synth in the SID mode loads back in it, each oscillator with its own wave, ring mod and chip, and with osc sync,
// which the mode uses as the chip's hard sync.
TEST(SongRoundTripTests, SidSettingsLoadBackAsSaved) {
	Instruments world;
	world.synth->setSynthMode(SynthMode::SID, world.song);
	world.synth->sidWaves = {SidWave::PULSE_TRIANGLE, SidWave::NOISE};
	world.synth->sidRing = {true, false};
	world.synth->sidChips = {SidChip::MOS8580, SidChip::MOS6581};
	world.synth->oscillatorSync = true;

	std::string text = save(*world.song);
	Song* loaded = load(text);
	auto* synth = static_cast<SoundInstrument*>(clipFor(*loaded, OutputType::SYNTH)->output);
	const SynthMode mode = synth->synthMode;
	const auto waves = synth->sidWaves;
	const auto ring = synth->sidRing;
	const auto chips = synth->sidChips;
	const bool sync = synth->oscillatorSync;
	loaded->~Song();
	delugeDealloc(loaded);

	CHECK(mode == SynthMode::SID);
	CHECK(waves[0] == SidWave::PULSE_TRIANGLE);
	CHECK(waves[1] == SidWave::NOISE);
	CHECK_TRUE(ring[0]);
	CHECK_FALSE(ring[1]);
	CHECK(chips[0] == SidChip::MOS8580);
	CHECK(chips[1] == SidChip::MOS6581);
	CHECK_TRUE(sync);
}

// The SID filter's two types, in a synth's LPF slot and a kit's, load back as saved: by name, so the modes added
// before the SVFs don't move any saved mode.
TEST(SongRoundTripTests, SidFilterTypesLoadBackAsSaved) {
	for (FilterMode mode : {FilterMode::SID_6581, FilterMode::SID_8580}) {
		Instruments world;
		world.synth->lpfMode = mode;
		world.kit->lpfMode = mode;
		world.synth->hpfMode = FilterMode::SVF_NOTCH;

		std::string text = save(*world.song);
		Song* loaded = load(text);
		auto* synth = static_cast<SoundInstrument*>(clipFor(*loaded, OutputType::SYNTH)->output);
		auto* kit = static_cast<Kit*>(clipFor(*loaded, OutputType::KIT)->output);
		const FilterMode synthLpf = synth->lpfMode;
		const FilterMode kitLpf = kit->lpfMode;
		const FilterMode synthHpf = synth->hpfMode;
		loaded->~Song();
		delugeDealloc(loaded);

		CHECK(synthLpf == mode);
		CHECK(kitLpf == mode);
		CHECK(synthHpf == FilterMode::SVF_NOTCH);
	}
}

// A synth in any other mode saves none of the SID mode's settings, so its file is as before.
TEST(SongRoundTripTests, OtherModesWriteNoSidSettings) {
	Instruments world;
	for (SynthMode mode : {SynthMode::SUBTRACTIVE, SynthMode::FM, SynthMode::RINGMOD, SynthMode::VIRTUAL_ANALOG}) {
		world.synth->setSynthMode(mode, world.song);
		const std::string text = save(*world.song);
		CHECK_EQUAL(std::string::npos, text.find("sidWave"));
		CHECK_EQUAL(std::string::npos, text.find("sidRing"));
		CHECK_EQUAL(std::string::npos, text.find("sidChip"));
	}
}

// In the SID mode a silent oscillator still runs while it ring modulates the other one, which is heard: but only while
// the other's wave is one that hears the ring (a triangle's), and not once the other is silent too.
TEST(SongRoundTripTests, SidRingKeepsItsSilentModulatorRunning) {
	Instruments world;
	Sound& sound = *world.synth;
	ParamManagerForTimeline& manager = world.synth_clip->paramManager;
	sound.setSynthMode(SynthMode::SID, world.song);
	ParamSet& patched = *manager.getPatchedParamSet();
	patched.params[params::LOCAL_OSC_A_VOLUME].setCurrentValueBasicForSetup(0);
	patched.params[params::LOCAL_OSC_B_VOLUME].setCurrentValueBasicForSetup(std::numeric_limits<int32_t>::min());

	sound.sidWaves = {SidWave::TRIANGLE, SidWave::SAW};
	CHECK_FALSE(sound.isSourceActiveEver(1, &manager));
	sound.sidRing[0] = true;
	CHECK_TRUE(sound.isSourceActiveEver(1, &manager));
	sound.sidWaves[0] = SidWave::SAW; // hears no ring
	CHECK_FALSE(sound.isSourceActiveEver(1, &manager));
	sound.sidWaves[0] = SidWave::PULSE_TRIANGLE;
	CHECK_TRUE(sound.isSourceActiveEver(1, &manager));
	patched.params[params::LOCAL_OSC_A_VOLUME].setCurrentValueBasicForSetup(std::numeric_limits<int32_t>::min());
	CHECK_FALSE(sound.isSourceActiveEver(1, &manager));
	CHECK_FALSE(sound.isSourceActiveEver(0, &manager));
}
