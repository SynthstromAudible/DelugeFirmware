#include "song_files.h"
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "instruments.h"
#include "storage/storage_manager.h"
#include <vector>

namespace {
// The buffer of the writer a song is saved through (GetSerializer()), which its class keeps to itself.
struct WriterBuffer : XMLSerializer {
	static char* FileWriter::* memory() { return &WriterBuffer::writeClusterBuffer; }
	static uint32_t FileWriter::* size() { return &WriterBuffer::bufferSize; }
	static bool FileWriter::* toMemory() { return &WriterBuffer::memoryBased; }
	static bool FileWriter::* callsRoutines() { return &WriterBuffer::callRoutines; }
};

} // namespace

// Saves a song as saving one does, with the song's writer writing to memory, as the tests have no card. The writer's
// own buffer is one cluster, which the firmware writes to the card each time it fills: in memory, a song with every
// parameter set outgrows it, so the writer borrows one with room for the whole song. Nothing in the firmware sets the
// writer back to writing to the card, so it's given back as it was, for a later save to a card.
std::string save(Song& song) {
	return saveWhile(song, nullptr);
}

std::string saveWhile(Song& song, std::function<void()> routine) {
	std::vector<char> buffer(1 << 20);
	char* const own_memory = smSerializer.*WriterBuffer::memory();
	const uint32_t own_size = smSerializer.*WriterBuffer::size();
	smSerializer.*WriterBuffer::memory() = buffer.data();
	smSerializer.*WriterBuffer::size() = buffer.size();
	const bool own_memory_based = smSerializer.*WriterBuffer::toMemory();
	const bool own_calls_routines = smSerializer.*WriterBuffer::callsRoutines();
	smSerializer.setMemoryBased();
	firmware_host::card_routine = std::move(routine);
	smSerializer.*WriterBuffer::callsRoutines() = static_cast<bool>(firmware_host::card_routine);
	song.writeToFile();
	firmware_host::card_routine = nullptr;
	const auto written = static_cast<size_t>(smSerializer.bytesWritten());
	smSerializer.*WriterBuffer::memory() = own_memory;
	smSerializer.*WriterBuffer::size() = own_size;
	smSerializer.*WriterBuffer::toMemory() = own_memory_based;
	smSerializer.*WriterBuffer::callsRoutines() = own_calls_routines;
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

void saveToCard(Song& song, char const* path) {
	LONGS_EQUAL(static_cast<int>(Error::NONE),
	            static_cast<int>(StorageManager::createXMLFile(path, smSerializer, false, false)));
	song.writeToFile();
	LONGS_EQUAL(static_cast<int>(Error::NONE),
	            static_cast<int>(GetSerializer().closeFileAfterWriting(
	                path, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<song\n", "\n</song>\n")));
}

Song* loadFromCard(char const* path) {
	FilePointer file{};
	CHECK(StorageManager::fileExists(path, &file));
	LONGS_EQUAL(static_cast<int>(Error::NONE),
	            static_cast<int>(StorageManager::openXMLFile(&file, smDeserializer, "song")));
	Song* song = create<Song>();
	CHECK(song->paramManager.setupUnpatched() == Error::NONE);
	GlobalEffectable::initParams(&song->paramManager);
	LONGS_EQUAL(static_cast<int>(Error::NONE), static_cast<int>(song->readFromFile(smDeserializer)));
	smDeserializer.closeWriter();
	return song;
}
