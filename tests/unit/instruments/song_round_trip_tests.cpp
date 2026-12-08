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
#include <format>
#include <string>
#include <vector>

namespace {
// The firmware's XML reader, reading a song's text from memory, whole, rather than from a card a cluster at a time.
class XmlInMemory final : public XMLDeserializer {
public:
	explicit XmlInMemory(std::string& text) : text_(&text) { XmlInMemory::reset(); }
	void reset() override {
		XMLDeserializer::reset();
		fileClusterBuffer = text_->data();
		fileReadBufferCurrentPos = 0;
		currentReadBufferEndPos = text_->size();
		memoryBased = true;
		callRoutines = false;
	}

private:
	std::string* text_;
};

// The buffer of the writer a song is saved through (GetSerializer()), which its class keeps to itself.
struct WriterBuffer : XMLSerializer {
	static char* FileWriter::* memory() { return &WriterBuffer::writeClusterBuffer; }
	static uint32_t FileWriter::* size() { return &WriterBuffer::bufferSize; }
};

// Saves a song as saving one does, with the song's writer writing to memory, as the tests have no card. The writer's
// own buffer is one cluster, which the firmware writes to the card each time it fills: in memory, a song with every
// parameter set outgrows it, so the writer borrows one with room for the whole song.
std::string save(Song& song) {
	std::vector<char> buffer(1 << 20);
	char* const own_memory = smSerializer.*WriterBuffer::memory();
	const uint32_t own_size = smSerializer.*WriterBuffer::size();
	smSerializer.*WriterBuffer::memory() = buffer.data();
	smSerializer.*WriterBuffer::size() = buffer.size();
	smSerializer.setMemoryBased();
	song.writeToFile();
	const auto written = static_cast<size_t>(smSerializer.bytesWritten());
	smSerializer.*WriterBuffer::memory() = own_memory;
	smSerializer.*WriterBuffer::size() = own_size;
	// Had the song filled the buffer, the rest would be lost.
	CHECK(written < buffer.size());
	return {buffer.data(), written};
}

// Loads a song as loading one does (LoadSongUI::performLoad()): a new song with its own parameters, then what the
// file has.
Song* load(std::string& text) {
	Song* song = create<Song>();
	CHECK(song->paramManager.setupUnpatched() == Error::NONE);
	GlobalEffectable::initParams(&song->paramManager);
	XmlInMemory reader(text);
	CHECK(reader.openXMLFile(nullptr, "song") == Error::NONE);
	CHECK(song->readFromFile(reader) == Error::NONE);
	return song;
}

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

std::string nodes(AutoParam& param) {
	std::string text;
	for (int32_t i = 0; i < param.nodes.getNumElements(); ++i) {
		ParamNode* node = param.nodes.getElement(i);
		text += std::format(" {}:{}{}", node->pos, node->value, node->interpolated ? "~" : "");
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

// Everything a parameter manager holds, a line for each parameter: its value and its automation's nodes.
std::vector<std::string> contents(std::string const& owner, ParamManager& manager) {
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
				                            cable.param.getCurrentValue(), nodes(cable.param)));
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
				lines.push_back(std::format("{} kind {} param {} {}{}", owner, kind, p,
				                            set->params[p].getCurrentValue(), nodes(set->params[p])));
			}
		}
		}
	}
	return lines;
}

// Everything the song's parameter managers hold: the song's, each clip's in the order the song has them, and each of a
// kit clip's rows'.
std::vector<std::string> contents(Song& song) {
	std::vector<std::string> lines = contents("song", song.paramManager);
	for (int32_t c = 0; c < song.sessionClips.getNumElements(); ++c) {
		Clip* clip = song.sessionClips.getClipAtIndex(c);
		std::string owner = std::format("clip {}", c);
		std::ranges::copy(contents(owner, clip->paramManager), std::back_inserter(lines));
		if (clip->type == ClipType::INSTRUMENT) {
			auto* instrument_clip = static_cast<InstrumentClip*>(clip);
			for (int32_t r = 0; r < instrument_clip->noteRows.getNumElements(); ++r) {
				std::ranges::copy(
				    contents(std::format("{} row {}", owner, r), instrument_clip->noteRows.getElement(r)->paramManager),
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
	stack->autoParam->setValuePossiblyForRegion(value, stack, pos, 12);
}
} // namespace

TEST_GROUP(SongRoundTripTests){};

// A song with a synth, a kit with a sound drum, an audio output and a MIDI clip, every parameter of each set apart from
// the others, routes on the synth and the drum, CCs on the MIDI clip and automation in each clip, saves and loads back
// with each value, route and automation node as it was.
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

	const std::vector<std::string> saved = contents(*world.song);
	std::string text = save(*world.song);
	Song* loaded = load(text);
	const std::vector<std::string> read = contents(*loaded);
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
