#include "song_files.h"
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "instruments.h"
#include <vector>

namespace {
// The buffer of the writer a song is saved through (GetSerializer()), which its class keeps to itself.
struct WriterBuffer : XMLSerializer {
	static char* FileWriter::* memory() { return &WriterBuffer::writeClusterBuffer; }
	static uint32_t FileWriter::* size() { return &WriterBuffer::bufferSize; }
	static bool FileWriter::* routines() { return &WriterBuffer::callRoutines; }
};

} // namespace

// Saves a song as saving one does, with the song's writer writing to memory, as the tests have no card. The writer's
// own buffer is one cluster, which the firmware writes to the card each time it fills: in memory, a song with every
// parameter set outgrows it, so the writer borrows one with room for the whole song.
std::string save(Song& song) {
	return saveWhile(song, nullptr);
}

namespace {
// What write writes through the song's writer, to memory as save() writes a song.
std::string writtenToMemory(std::function<void()> const& write, std::function<void()> routine) {
	std::vector<char> buffer(1 << 20);
	char* const own_memory = smSerializer.*WriterBuffer::memory();
	const uint32_t own_size = smSerializer.*WriterBuffer::size();
	smSerializer.*WriterBuffer::memory() = buffer.data();
	smSerializer.*WriterBuffer::size() = buffer.size();
	smSerializer.setMemoryBased();
	firmware_host::card_routine = std::move(routine);
	smSerializer.*WriterBuffer::routines() = static_cast<bool>(firmware_host::card_routine);
	write();
	smSerializer.*WriterBuffer::routines() = false;
	firmware_host::card_routine = nullptr;
	const auto written = static_cast<size_t>(smSerializer.bytesWritten());
	smSerializer.*WriterBuffer::memory() = own_memory;
	smSerializer.*WriterBuffer::size() = own_size;
	// Had the song filled the buffer, the rest would be lost.
	CHECK(written < buffer.size());
	return {buffer.data(), written};
}
} // namespace

std::string saveWhile(Song& song, std::function<void()> routine) {
	return writtenToMemory([&] { song.writeToFile(); }, std::move(routine));
}

std::string writeToMemory(std::function<void(Serializer&)> const& write) {
	return writtenToMemory([&] { write(smSerializer); }, nullptr);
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

std::string savePreset(Song& song, Instrument& instrument, Clip* clip) {
	return writtenToMemory([&] { instrument.writeToFile(clip, &song); }, nullptr);
}

Instrument* loadPreset(Song& song, OutputType type, std::string& text) {
	XmlInMemory reader(text);
	// The first tag, as StorageManager::openInstrumentFile() opens a preset: an old synth preset's is "synth".
	char const* const tag = type == OutputType::SYNTH ? "sound" : type == OutputType::MIDI_OUT ? "midi" : "kit";
	CHECK(reader.openXMLFile(nullptr, tag, type == OutputType::SYNTH ? "synth" : "") == Error::NONE);
	Instrument* instrument = nullptr;
	LONGS_EQUAL(static_cast<int>(Error::NONE),
	            static_cast<int>(StorageManager::loadInstrumentFromReader(reader, &song, nullptr, type, &instrument)));
	return instrument;
}

std::string saveDrumPreset(SoundDrum& drum, ParamManager& manager) {
	return writtenToMemory([&] { drum.writeToFileAsInstrument(false, &manager); }, nullptr);
}

SoundDrum* loadDrumPreset(Song& song, InstrumentClip* clip, std::string& text) {
	XmlInMemory reader(text);
	CHECK(reader.openXMLFile(nullptr, "sound", "synth") == Error::NONE);
	SoundDrum* drum = nullptr;
	LONGS_EQUAL(static_cast<int>(Error::NONE),
	            static_cast<int>(StorageManager::loadSynthToDrumFromReader(reader, &song, clip, &drum)));
	return drum;
}
