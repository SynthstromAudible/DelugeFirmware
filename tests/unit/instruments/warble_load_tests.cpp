// A warble LFO saves with a version, so a sound knows which of its warbles were saved before versions
// (Sound::legacyWarbles).
#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "song_files.h"
#include <string>

namespace {
// The production JSON writer, keeping what it writes instead of writing a file.
class CapturedJsonSerializer final : public JsonSerializer {
public:
	std::string bytes;
	void write(char const* output) override { bytes += output; }
};

size_t occurrences(std::string const& text, std::string const& part) {
	size_t count = 0;
	for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
		++count;
	}
	return count;
}

// A saved text as it was before warbles saved a version.
std::string withoutWarbleVersions(std::string text) {
	const std::string version = R"(warbleVersion="2")";
	for (size_t at = text.find(version); at != std::string::npos; at = text.find(version, at)) {
		text.erase(at, version.size());
	}
	return text;
}

void setLfoTypes(Sound& sound, LFOType type) {
	for (LFOConfig& config : sound.lfoConfig) {
		config.waveType = type;
	}
}

// Which LFOs of the synth in a saved song load as old warbles.
uint8_t legacyWarblesLoadedFrom(std::string text) {
	Song* loaded = load(text);
	uint8_t legacy = 0;
	int32_t synths = 0;
	for (int32_t c = 0; c < loaded->sessionClips.getNumElements(); ++c) {
		Output* output = loaded->sessionClips.getClipAtIndex(c)->output;
		if (output->type == OutputType::SYNTH) {
			legacy = static_cast<SoundInstrument*>(output)->legacyWarbles;
			++synths;
		}
	}
	loaded->~Song();
	delugeDealloc(loaded);
	CHECK_EQUAL(1, synths);
	return legacy;
}

// Reads a sound's tags into the world's synth, as loading it does (Sound::readTagFromFileOrError()).
void readSound(Instruments& world, Deserializer& reader) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithModControllable* stack =
	    world.stack(memory)
	        ->addTimelineCounter(world.synth_clip)
	        ->addOtherTwoThingsButNoNoteRow(world.synth, &world.synth_clip->paramManager);
	CHECK(world.synth->Sound::readFromFile(reader, stack, 0, &world.synth_clip->arpSettings) == Error::NONE);
}
} // namespace

TEST_GROUP(WarbleLoadTests){};

TEST(WarbleLoadTests, AWarbleSavesItsVersion) {
	Instruments world;
	setLfoTypes(*world.synth, LFOType::SINE);
	CHECK_EQUAL(0, occurrences(save(*world.song), "warbleVersion"));

	setLfoTypes(*world.synth, LFOType::WARBLER);
	const std::string text = save(*world.song);
	CHECK_EQUAL(4, occurrences(text, R"(warbleVersion="2")"));
	CHECK_EQUAL(0, legacyWarblesLoadedFrom(text));
	CHECK_EQUAL(0b1111, legacyWarblesLoadedFrom(withoutWarbleVersions(text)));
}

TEST(WarbleLoadTests, AWarbleSavesItsVersionInJson) {
	Instruments world;
	auto written = [&] {
		CapturedJsonSerializer writer;
		world.synth->Sound::writeToFile(writer, false, &world.synth_clip->paramManager, &world.synth_clip->arpSettings);
		return writer.bytes;
	};
	setLfoTypes(*world.synth, LFOType::SINE);
	CHECK_EQUAL(0, occurrences(written(), R"("warbleVersion")"));

	setLfoTypes(*world.synth, LFOType::WARBLER);
	CHECK_EQUAL(4, occurrences(written(), R"("warbleVersion")"));
}

// Each LFO is marked, or unmarked, by its own tag, whatever order its attributes are in.
TEST(WarbleLoadTests, OnlyAWarbleWithoutAVersionIsOld) {
	Instruments world;
	{
		std::string xml = R"(<sound><lfo1 type="warbler" /><lfo2 warbleVersion="2" type="warbler" />)"
		                  R"(<lfo3 type="sine" /><lfo4 type="warbler" /></sound>)";
		XmlInMemory reader(xml);
		CHECK(reader.openXMLFile(nullptr, "sound") == Error::NONE);
		world.synth->legacyWarbles = 0b0110;
		readSound(world, reader);
		CHECK_EQUAL(0b1001, world.synth->legacyWarbles);
	}
	{
		std::string json = R"({"lfo1":{"type":"warbler"},"lfo2":{"warbleVersion":2,"type":"warbler"},)"
		                   R"("lfo3":{"type":"sine"},"lfo4":{"type":"warbler"}})";
		// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
		JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
		CHECK(reader.match('{'));
		world.synth->legacyWarbles = 0b0110;
		readSound(world, reader);
		CHECK_EQUAL(0b1001, world.synth->legacyWarbles);
	}
}
