#pragma once

/// @file
/// @brief Loading a song: what the song browser asks of the loader, and what it reads back.

#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

namespace deluge::ui::scenes::bind {

/// @brief Where the song load is, as the browser reads it.
enum class LoadState : uint8_t {
	Idle,    ///< No load in flight.
	Staging, ///< The song is being read into memory; nothing is torn down yet, and the load may be cancelled.
	Begun,   ///< The load has taken the UIs down and runs to its end.
};

/// @brief Why a load did not begin.
enum class LoadRefusal : uint8_t {
	InFlight, ///< A load is already in flight.
};

/// @brief The song loader, as the song browser drives it.
class SongLoad {
public:
	virtual ~SongLoad() = default;
	/// @brief Begin loading the song at @p path, with the post-load settings write a chosen song gets.
	/// @param path From the card's root, extension included.
	/// @return Nothing when the load began; why not otherwise.
	[[nodiscard]] virtual std::expected<void, LoadRefusal> begin(std::string_view path) = 0;
	/// @brief Drop a load still staging; a load past it carries on.
	virtual void cancel() = 0;
	/// @return Where the load is.
	[[nodiscard]] virtual LoadState state() const = 0;
	/// @return The error the last load's stage ended with, once (as a notice error code), or nothing.
	[[nodiscard]] virtual std::optional<int16_t> take_stage_failure() = 0;
};

} // namespace deluge::ui::scenes::bind
