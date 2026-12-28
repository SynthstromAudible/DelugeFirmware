// A song or a preset saved to memory and loaded back through the firmware's own writer and reader, as the tests have
// no card.
#pragma once

#include "storage/storage_manager.h"
#include <functional>
#include <string>

class Clip;
class Instrument;
class InstrumentClip;
class ParamManager;
class Song;
class SoundDrum;

// Saves a song as saving one does (Song::writeToFile()), returning the file's text.
std::string save(Song& song);
// Saves a song as save() does, running routine where the writer runs the card routine (routineForSD()), every 256
// bytes it writes, as the firmware's services MIDI input arriving during a save.
std::string saveWhile(Song& song, std::function<void()> routine);
// What write writes through the firmware's writer, to memory as save() writes a song, returning the text.
std::string writeToMemory(std::function<void(Serializer&)> const& write);
// Loads a song from a file's text as loading one does (LoadSongUI::performLoad()), without making it the current one.
Song* load(std::string& text);
// Saves an instrument's preset as the preset save screen writes one (SaveInstrumentPresetUI::performSave()), with the
// values of clip, returning the file's text.
std::string savePreset(Song& song, Instrument& instrument, Clip* clip);
// Loads a preset of type from a file's text into a new instrument, as the load screen loads one from a card
// (StorageManager::loadInstrumentFromFile(), through loadInstrumentFromReader()), backing up its parameters in song.
// It isn't named or put in the song, and loads no audio files.
Instrument* loadPreset(Song& song, OutputType type, std::string& text);
// Saves a kit row's drum as a preset of its own, as the kit row save screen writes one (SaveKitRowUI::performSave()),
// with the values of manager, returning the file's text.
std::string saveDrumPreset(SoundDrum& drum, ParamManager& manager);
// Loads a synth preset from a file's text into a new sound drum, as loading a preset to a kit row loads one from a card
// (StorageManager::loadSynthToDrum(), through loadSynthToDrumFromReader()), backing up its parameters in song. No kit
// has the drum.
SoundDrum* loadDrumPreset(Song& song, InstrumentClip* clip, std::string& text);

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
