#pragma once

/// @file
/// @brief Choosing the song after (or before) the current one in its folder, for the MIDI next-song command.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

/// @brief The song after (or before) one in its folder, chosen from the folder's names as a read passes them.
///
/// Keeps only the two candidates it needs -- the nearest name past the current one in the browsers' order, and the
/// first (or last) of all, for the wrap -- so a folder of any size is walked without a list.
class NextSong {
public:
	/// @param current The current song's file name, extension included.
	/// @param direction Which way: 1 for the next song, -1 for the one before.
	/// @param before The browsers' order: whether one name sorts before another.
	NextSong(std::string_view current, int8_t direction, bool (*before)(std::string_view, std::string_view));
	/// @brief One song file the folder holds.
	void observe(std::string_view name);
	/// @return The neighbour; the current song itself when it is alone in its folder (the wrap comes back to it);
	/// nothing
	///         when the folder holds no song at all.
	[[nodiscard]] std::optional<std::string> pick() const;

private:
	std::string current_;
	int8_t direction_;
	bool (*before_)(std::string_view, std::string_view);
	std::optional<std::string> nearest_; ///< the nearest name past the current one, the way it moves
	std::optional<std::string> end_;     ///< the first name of all (moving on) or the last (moving back), for the wrap
	std::optional<std::string> self_;    ///< the current song, when the folder holds it
};
