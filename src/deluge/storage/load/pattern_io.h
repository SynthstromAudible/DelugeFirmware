#pragma once

#include "definitions_cxx.hpp"

class Deserializer;
class Serializer;

/// @file
/// @brief How the pattern loader and saver reach the notes the clip view shows: through functions the shell-host's
///        engine host installs (over the note clipboard and the shown clip window), so the engines name no view.

namespace deluge::storage::load {

/// @brief The pattern operations over the clip the view shows.
struct PatternIo {
	/// Read @p reader's pattern into the clipboard and paste it over the shown window.
	/// @return `Error::NONE`, or why it was not read.
	Error (*read)(Deserializer& reader, bool overwrite, bool no_scaling, bool preview_only,
	              bool selected_drum_only) = nullptr;
	/// Clear the shown clip's notes (the selected drum's row alone with @p selected_drum_only).
	void (*clear)(bool selected_drum_only) = nullptr;
	/// Write the shown clip's notes (the selected drum's row alone with @p selected_drum_only) to @p writer.
	void (*write)(Serializer& writer, bool selected_drum_only) = nullptr;
};

namespace detail {
inline PatternIo& pattern_io_slot() {
	static PatternIo io;
	return io;
}
} // namespace detail

/// @brief Install the pattern operations; the engine host calls it once.
inline void set_pattern_io(const PatternIo& io) {
	detail::pattern_io_slot() = io;
}

/// @return The installed pattern operations.
[[nodiscard]] inline const PatternIo& pattern_io() {
	return detail::pattern_io_slot();
}

} // namespace deluge::storage::load
