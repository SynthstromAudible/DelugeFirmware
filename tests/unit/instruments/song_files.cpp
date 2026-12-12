#include "song_files.h"
#include "CppUTest/TestHarness.h"
#include "instruments.h"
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

} // namespace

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
