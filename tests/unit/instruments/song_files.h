// A song saved to memory and loaded back through the firmware's own writer and reader, as the tests have no card.
#pragma once

#include "storage/storage_manager.h"
#include <functional>
#include <string>

class Song;

// Saves a song as saving one does (Song::writeToFile()), returning the file's text.
std::string save(Song& song);
// Saves a song as save() does, running routine where the writer runs the card routine (routineForSD()), every 256
// bytes it writes, as the firmware's services MIDI input arriving during a save.
std::string saveWhile(Song& song, std::function<void()> routine);
// Loads a song from a file's text as loading one does (LoadSongUI::performLoad()), without making it the current one.
Song* load(std::string& text);

// The firmware's XML reader, reading a file's text from memory, whole, rather than from a card a cluster at a time.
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
