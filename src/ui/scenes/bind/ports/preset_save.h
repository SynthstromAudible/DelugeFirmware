#pragma once

/// @file
/// @brief Saving a preset: the instrument the browser was opened on, or a kit row's sound. What the save browser asks
///        of the saver, and what it reads back. The opener binds the saver to what it saves before the browser opens.

#include "ui/scenes/bind/ports/song_save.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

namespace deluge::ui::scenes::bind {

/// @brief A preset's saver, bound to what it saves.
class PresetSave {
public:
	virtual ~PresetSave() = default;
	/// @brief Start saving what the saver is bound to. The saver shows "Saving" and its own errors; a slot another
	///        instrument in the song holds is refused with SAME NAME, as a failure with no error code.
	/// @return Nothing when the save started; why not otherwise.
	[[nodiscard]] virtual std::expected<void, SaveRefusal> save(const SaveRequest& request) = 0;
	/// @return The last save's end, once, or nothing while it runs or when none ended since the last take.
	[[nodiscard]] virtual std::optional<SaveOutcome> take_outcome() = 0;
	/// @return Whether a save is in flight.
	[[nodiscard]] virtual bool in_flight() const = 0;
	/// @return The name of what is saved, without extension; empty for one never named.
	[[nodiscard]] virtual std::string_view target_name() const = 0;
	/// @return The folder of what is saved, from the card's root; empty for none.
	[[nodiscard]] virtual std::string_view target_dir() const = 0;
	/// @return The extension a preset saves with, dot included.
	[[nodiscard]] virtual std::string_view extension() const = 0;
	/// @brief Ask for the folder @p path, and any above it that are missing, to be made. It is made on the card's
	///        own tier; `take_make_folder` answers once it has been.
	virtual void request_make_folder(std::string_view path) = 0;
	/// @return The answer to the folder asked for, once: nothing on success, the card's error as a notice error code
	///         otherwise; none while it is still being made, or with none asked for.
	[[nodiscard]] virtual std::optional<std::expected<void, int16_t>> take_make_folder() = 0;
};

} // namespace deluge::ui::scenes::bind
