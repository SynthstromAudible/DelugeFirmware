#pragma once

/// @file
/// @brief What a scene listing's kinds and song instruments mean on the card: the extensions each kind keeps and the
///        output type each song-instrument row lists. Shared by the host's catalogue and its lister.

#include "definitions_cxx.hpp"
#include "storage/file_catalogue.h"
#include "ui/scenes/bind/ports/lister.h"

#include <array>
#include <optional>

namespace deluge::gui::shell_host {

/// @return The extensions a listing of @p kinds keeps, NULL-terminated, compared ignoring case.
[[nodiscard]] inline char const** extensions_of(deluge::ui::scenes::bind::FileKinds kinds) {
	static std::array<char const*, 4> audio{"WAV", "AIFF", "AIF", nullptr};
	static std::array<char const*, 2> syx{"SYX", nullptr};
	switch (kinds) {
	case deluge::ui::scenes::bind::FileKinds::AUDIO:
		return audio.data();
	case deluge::ui::scenes::bind::FileKinds::SYX:
		return syx.data();
	case deluge::ui::scenes::bind::FileKinds::XML:
		break;
	}
	return allowedFileExtensionsXML;
}

/// @return The output type @p which lists, or none for `SongInstruments::NONE`.
[[nodiscard]] inline std::optional<OutputType> output_type_of(deluge::ui::scenes::bind::SongInstruments which) {
	using deluge::ui::scenes::bind::SongInstruments;
	switch (which) {
	case SongInstruments::SYNTH:
		return OutputType::SYNTH;
	case SongInstruments::KIT:
		return OutputType::KIT;
	case SongInstruments::MIDI:
		return OutputType::MIDI_OUT;
	case SongInstruments::NONE:
		break;
	}
	return std::nullopt;
}

} // namespace deluge::gui::shell_host
