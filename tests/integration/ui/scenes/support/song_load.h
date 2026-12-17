#pragma once

/// @file
/// @brief A song read from its XML text as a song file is read, for the specs that check what a load makes.

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "integration/scenarios/drivers/driver.h"
#include "integration/scenarios/drivers/tree_load.h"
#include "memory/general_memory_allocator.h"
#include "model/fx/chain_params.h"
#include "model/project_bridge/song_serialization.h"
#include "model/song/song.h"
#include "processing/sound/sound_instrument.h"
#include "storage/document_format.h"
#include "storage/storage_manager.h"
#include "storage/value.h"
#include "storage/value_tree_deserializer.h"
#include "support/current_song.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace deluge::ui::scenes::spec {

/// @brief Load @p xml into a new song, as a song file is read.
/// @param xml    The song file's text.
/// @param format Its format: XML, or JSON for what a save writes.
/// @return The song, or null if the read failed.
inline Song* load_song(std::string_view xml,
                       deluge::storage::DocumentFormat format = deluge::storage::DocumentFormat::XML) {
	void* memory = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* song = new (memory) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);
	std::optional<deluge::storage::Value> tree = parseDocument(xml, format);
	if (!tree) {
		return nullptr;
	}
	deluge::storage::ValueTreeDeserializer adapter(*tree, sourceFormatOf(format));
	Error error = openTreeFile(adapter, "song", format);
	if (error == Error::NONE) {
		error = deluge::bridge::loadSong(*song, adapter);
	}
	return error == Error::NONE ? song : nullptr;
}

/// @brief The first synth of @p song, playing or (with no clip) hibernating.
/// @param song The song.
/// @return The synth, or null if the song has none.
inline SoundInstrument* first_synth(Song& song) {
	for (Output* first :
	     {song.live.media.first_output, static_cast<Output*>(song.live.media.first_hibernating_instrument)}) {
		for (Output* output = first; output != nullptr; output = output->next) {
			if (output->type == OutputType::SYNTH) {
				return static_cast<SoundInstrument*>(output);
			}
		}
	}
	return nullptr;
}

/// @brief @p song as our save writes it (JSON); empty if the save failed. The song becomes the current one, with no
/// clip open (a spec has no root UI for the save to ask about one), as the convert_layered driver saves.
/// @param song The song.
/// @return The saved text.
inline std::string saved_json(Song& song) {
	deluge::test::make_current(&song);
	song.setCurrentClip(nullptr);
	std::vector<char> buffer(std::size_t{1} << 20);
	const long length = deluge::scenarios::driver::saveSongCapture(song, buffer.data(), buffer.size());
	return length > 0 ? std::string{buffer.data(), static_cast<std::size_t>(length)} : std::string{};
}

/// @brief @p json with the value of its first member named @p name (an object or array) replaced by @p value.
/// @param json  A JSON document.
/// @param name  The member's name.
/// @param value The value's text.
/// @return The document, or empty if it has no such member.
inline std::string with_member(std::string json, std::string_view name, std::string_view value) {
	const std::size_t key = json.find("\"" + std::string{name} + "\"");
	const std::size_t start = key == std::string::npos ? key : json.find_first_of("{[", key);
	if (start == std::string::npos) {
		return {};
	}
	int depth = 0;
	bool in_string = false;
	for (std::size_t i = start; i < json.size(); ++i) {
		const char c = json[i];
		if (in_string) {
			if (c == '\\') {
				++i;
			}
			else if (c == '"') {
				in_string = false;
			}
			continue;
		}
		if (c == '"') {
			in_string = true;
		}
		else if (c == '{' || c == '[') {
			++depth;
		}
		else if ((c == '}' || c == ']') && --depth == 0) {
			json.replace(start, i + 1 - start, value);
			return json;
		}
	}
	return {};
}

} // namespace deluge::ui::scenes::spec
