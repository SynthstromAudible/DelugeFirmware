#pragma once

/// @file
/// @brief Loading a pattern into the current clip: what the pattern load browser asks of the loader, and what it reads
///        back. The opener binds the loader to the clip's row and the visit's paste mode before the browser opens.
///
/// A preview pastes into the clip while the browser is up and is dropped if the browser closes first; a paste lands
/// after the browser has closed. The loader shows a read's error itself, as it ends.

#include <cstdint>
#include <optional>
#include <string_view>

namespace deluge::ui::scenes::bind {

/// @brief Which pattern browser a visit is: a melodic clip's, a kit's whole (affect-entire), or its selected drum's.
enum class PatternRow : uint8_t { Melodic, Kit, Drum, Count };

/// @brief How the visit pastes: over the clip's notes, added to them (CROSS SCREEN held at the open), or in the file's
///        own scale (SCALE held).
enum class PasteMode : uint8_t { Plain, NoOverwrite, NoScaling };

/// @brief How a read ended.
struct PatternOutcome {
	bool preview = false;         ///< a preview's, not a paste's
	std::optional<int16_t> error; ///< the read's error, already shown; none when it is in the clip
};

/// @brief The pattern loader, bound to the clip's row and paste mode.
class PatternLoad {
public:
	virtual ~PatternLoad() = default;
	/// @return The visit's row.
	[[nodiscard]] virtual PatternRow row() const = 0;
	/// @return The visit's paste mode.
	[[nodiscard]] virtual PasteMode mode() const = 0;
	/// @brief The visit begins: the pattern folders made if missing, an undo action opened, and without scaling the
	///        clip's notes cleared (a drum's visit, that drum's row).
	virtual void begin() = 0;
	/// @brief Preview the pattern at @p path in the clip.
	virtual void preview(std::string_view path) = 0;
	/// @brief Paste the pattern at @p path into the clip; it lands after the browser closes.
	virtual void paste(std::string_view path) = 0;
	/// @brief The selection moved: without overwriting, the last paste is undone; without scaling, the clip's
	///        notes are cleared (a drum's visit, that drum's row).
	virtual void scrolled() = 0;
	/// @brief Undo everything the visit did.
	virtual void undo_all() = 0;
	/// @brief Drop a preview still out; a paste stays.
	virtual void cancel_preview() = 0;
	/// @brief The clip view sounds the previewed pattern (PLAY's press and release).
	virtual void audition() = 0;
	/// @return Whether a read is out.
	[[nodiscard]] virtual bool in_flight() const = 0;
	/// @return The last read's end, once, or nothing while it runs or when none ended since the last take.
	[[nodiscard]] virtual std::optional<PatternOutcome> take_outcome() = 0;
	/// @return Whether a UI mode is set beneath, as an audition pad held sets one: the browser's keys wait until it
	/// ends.
	[[nodiscard]] virtual bool ui_mode_set() const = 0;
};

} // namespace deluge::ui::scenes::bind
