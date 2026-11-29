#pragma once

/// @file
/// @brief A song's preview: the pad image a song file carries, read for the song browser.

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

namespace deluge::ui::scenes::bind {

/// @brief One pad of a song's preview, by channel.
struct PreviewPad {
	uint8_t r = 0;
	uint8_t g = 0;
	uint8_t b = 0;
	bool operator==(const PreviewPad&) const = default;
};

/// The grid a preview covers: the main pads and the sidebar.
/// @{
inline constexpr size_t kPreviewColumns = 18;
inline constexpr size_t kPreviewRows = 8;
/// @}

/// @brief A song's preview, `[y][x]` with y = 0 the bottom row. A song with no preview is all dark.
using PreviewPads = std::array<std::array<PreviewPad, kPreviewColumns>, kPreviewRows>;

/// @brief The song preview reader. One request at a time; the latest wins.
class SongPreview {
public:
	virtual ~SongPreview() = default;
	/// @brief Read the preview of the song at @p path; an empty path stops reading.
	virtual void request(std::string_view path) = 0;
	/// @return The last request's preview once it is read, or the error (a notice error code, already shown) it
	///         failed with; nothing while it is being read or after it was taken.
	[[nodiscard]] virtual std::optional<std::expected<PreviewPads, int16_t>> take() = 0;
	/// @return Whether the last request is still being read, or read and not yet taken.
	[[nodiscard]] virtual bool pending() const = 0;
};

} // namespace deluge::ui::scenes::bind
