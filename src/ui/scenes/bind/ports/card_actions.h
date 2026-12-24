#pragma once

/// @file
/// @brief What a scene asks of the card's files.

import std;

namespace deluge::ui::scenes::bind {

/// @brief How a file deletion ended, as `DeleteFile::applyOutcome` reads the card's answer.
enum class FileDeleteOutcome : std::uint8_t {
	Removed, ///< The card removed the file.
	Missing, ///< The file was not on the card.
	Failed,  ///< The card refused it, or the channel stalled.
};

/// @brief The card's file actions, which the host performs as the legacy browser does.
class CardActions {
public:
	virtual ~CardActions() = default;
	/// @brief Stop the preview's sound, then drop the sample file @p path from memory unless the song uses it: the
	///        sample browser's Shift+SAVE, before it offers to delete the file.
	/// @return False when the song uses the file, which may then not be deleted.
	[[nodiscard]] virtual bool release_sample_file(std::string_view path) = 0;
	/// @brief Delete the file @p path from the card, as the delete menu's OK does; how it ended is shown whatever is up
	///        when the card answers, and the browser still open drops a removed file (`file_delete_done`).
	virtual void remove_file(std::string_view path) = 0;
};

} // namespace deluge::ui::scenes::bind
