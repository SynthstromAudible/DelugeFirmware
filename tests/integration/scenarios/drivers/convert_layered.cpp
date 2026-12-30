// Converts a song saved with param layers (#5425's firmware) to the firmware's JSON through the firmware's own reader.
// Run as the convert_layered scenario (scenarios/drivers/driver.h); tools/deluge-upgrade runs it for such a song:
//
//   convert_layered <song.XML> <out.json>
//
// The song is loaded as the firmware loads it (bridge::loadSong) and saved as the firmware saves it; the save is
// written to <out.json> only when the load succeeded.
//
// Exit: 0 = converted; the load's Error otherwise; 255 = usage or IO.

#include "definitions_cxx.hpp"
#include "memory/general_memory_allocator.h"
#include "model/fx/chain_params.h"
#include "model/project_bridge/song_serialization.h"
#include "model/song/song.h"
#include "scenarios/drivers/driver.h"
#include "scenarios/drivers/tree_load.h"
#include "storage/document_format.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"
#include "support/current_song.h"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <ios>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

import deluge.serialization.value;

namespace {

using deluge::scenarios::driver::Io;

constexpr int kUsage = 255;
constexpr uint32_t kCapacity = 16U * 1024 * 1024; // the largest songs are well under this

/// @p text loaded as a song file of @p format, then saved into @p out; the load's error, NONE once saved.
Error convert(std::string_view text, deluge::storage::DocumentFormat format, std::vector<char>& out) {
	void* memory = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* song = new (memory) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);

	// currentSong stays the booted song until the load is done, as the firmware's load leaves it
	std::optional<deluge::serialization::Value> tree = parseDocument(text, format);
	if (!tree) {
		return Error::FILE_CORRUPTED;
	}
	deluge::storage::ValueTreeDeserializer adapter(*tree, sourceFormatOf(format));
	Error error = openTreeFile(adapter, "song", format);
	if (error == Error::NONE) {
		error = deluge::bridge::loadSong(*song, adapter);
	}
	if (error != Error::NONE) {
		return error;
	}
	deluge::test::make_current(song); // the clip the song opens on stays: the save names it as the file did

	out.resize(kCapacity);
	const long saved = deluge::scenarios::driver::saveSongCapture(*song, out.data(), kCapacity);
	if (saved < 0) {
		return Error::WRITE_FAIL;
	}
	out.resize(static_cast<std::size_t>(saved));
	return Error::NONE;
}

int convert_layered_main(int argc, char** argv, Io io) {
	if (argc != 3) {
		std::fprintf(io.err, "usage: %s <song.XML> <out.json>\n", argv[0]);
		return kUsage;
	}
	std::ifstream in{argv[1], std::ios::binary};
	if (!in) {
		std::fprintf(io.err, "cannot open %s\n", argv[1]);
		return kUsage;
	}
	const std::string text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};

	std::vector<char> saved;
	const Error error = convert(text, deluge::storage::formatOfPath(argv[1]), saved);
	if (error != Error::NONE) {
		std::fprintf(io.err, "LOADFAIL %s -> Error %d\n", argv[1], static_cast<int>(error));
		return static_cast<int>(error);
	}
	std::ofstream out{argv[2], std::ios::binary};
	if (!out || !out.write(saved.data(), static_cast<std::streamsize>(saved.size()))) {
		std::fprintf(io.err, "cannot write %s\n", argv[2]);
		return kUsage;
	}
	std::fprintf(io.err, "CONVERTED %s -> %s (%zu bytes)\n", argv[1], argv[2], saved.size());
	return 0;
}

} // namespace

DELUGE_DRIVER_SCENARIO(convert_layered, convert_layered_main)
