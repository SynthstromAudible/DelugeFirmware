// A song saved to memory and loaded back through the firmware's own writer and reader, as the tests have no card.
#pragma once

#include <string>

class Song;

// Saves a song as saving one does (Song::writeToFile()), returning the file's text.
std::string save(Song& song);
// Loads a song from a file's text as loading one does (LoadSongUI::performLoad()), without making it the current one.
Song* load(std::string& text);
