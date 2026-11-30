#pragma once

/// @file
/// @brief Saving the song: what the save browser asks of the saver, and what it reads back.

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::ui::scenes::bind {

/// @brief One save: where, under what name, and how.
struct SaveRequest {
	std::string dir;            ///< the folder, from the card's root
	std::string name;           ///< the name, without extension
	bool may_overwrite = false; ///< whether a file of that name may be replaced
	bool collect_media = false; ///< whether the song's media are collected into its own folder
	bool operator==(const SaveRequest&) const = default;
};

/// @brief How a save ended.
enum class SaveResult : uint8_t {
	Saved,  ///< written and verified; the song is now named as saved
	Exists, ///< the name is taken and the request may not overwrite it; nothing was written
	Failed, ///< nothing usable was written; the error was shown
};

/// @brief A save's end: its result and, for `Failed`, the error as a notice error code.
struct SaveOutcome {
	SaveResult result = SaveResult::Saved;
	std::optional<int16_t> error;
	bool operator==(const SaveOutcome&) const = default;
};

/// @brief Why a save did not start.
enum class SaveRefusal : uint8_t {
	InFlight,        ///< another save (the song's or a preset's) is in flight
	OverdubsPending, ///< the song has overdubs pending; the popup is shown
};

/// @brief The song saver, as the save browser drives it.
class SongSave {
public:
	virtual ~SongSave() = default;
	/// @brief Start saving the song. The saver shows "Saving" and its own errors.
	/// @return Nothing when the save started; why not otherwise.
	[[nodiscard]] virtual std::expected<void, SaveRefusal> save(const SaveRequest& request) = 0;
	/// @return The last save's end, once, or nothing while it runs or when none ended since the last take.
	[[nodiscard]] virtual std::optional<SaveOutcome> take_outcome() = 0;
	/// @return Whether a save is in flight.
	[[nodiscard]] virtual bool in_flight() const = 0;
	/// @return Whether the song has overdubs pending, which refuse a save.
	[[nodiscard]] virtual bool overdubs_pending() const = 0;
	/// @return The current song's folder, from the card's root.
	[[nodiscard]] virtual std::string_view song_dir() const = 0;
	/// @return The current song's name, without extension.
	[[nodiscard]] virtual std::string_view song_name() const = 0;
	/// @return The extension the current song was loaded from, dot included: the file the save browser opens on.
	[[nodiscard]] virtual std::string_view song_extension() const = 0;
	/// @return The extension a song saves with, dot included.
	[[nodiscard]] virtual std::string_view save_extension() const = 0;
	/// @brief Ask for the folder @p path, and any above it that are missing, to be made. It is made on the card's
	///        own tier; `take_make_folder` answers once it has been.
	virtual void request_make_folder(std::string_view path) = 0;
	/// @return The answer to the folder asked for, once: nothing on success, the card's error as a notice error code
	///         otherwise; none while it is still being made, or with none asked for.
	[[nodiscard]] virtual std::optional<std::expected<void, int16_t>> take_make_folder() = 0;
};

} // namespace deluge::ui::scenes::bind
