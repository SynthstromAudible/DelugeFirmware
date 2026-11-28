#pragma once

/// @file
/// @brief `FavouritesRow` -- a browser's favourites over its keyboard: the bank of favourite files, the row that shows
///        them (and the bank row below it), the current one's flash, and what a press on them does.
///
/// Legacy's `QwertyUI` and `Browser` draw the favourites for any browser that `canDisplayFavourites`, in the category
/// it names (`favouritesManager.setCategory`): the sample browser's `SAMPLES`, the song browser's `SONG`. A browser
/// owns one row, binds it to the favourites port when it opens, and draws it while its keyboard shows.

#include "gui/l10n/strings.h"
#include "project/device_settings.h"
#include "ui/scenes/bind/ports/device_settings.h"
#include "ui/scenes/bind/ports/favourites.h"
#include "ui/views/grid/favourites.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/grid/frame.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace deluge::ui::scenes::browser {

/// @brief The favourites row while the keyboard shows (`Browser::favouriteRow`) in the default layout, without banks;
///        with banks it is the row below, and the banks take this one.
inline constexpr int32_t kFavouriteRow = 7;
/// @brief How often the current favourite (and bank) flash: `QwertyUI::timerCallback`'s period.
inline constexpr uint32_t kFavouriteFlashMs = 500;

class FavouritesRow {
public:
	/// @brief What a press on the favourites row asks of the browser.
	struct Recall {
		std::string path; ///< list the favourite's folder and land on it (`setFileByFullPath`)
	};
	struct Refused {
		deluge::l10n::String popup; ///< shown, and nothing else happens
	};
	/// @brief Nothing more for the browser (a favourite set or unset, a bank still loading), a favourite to recall, or
	///        a popup.
	using Press = std::variant<std::monostate, Recall, Refused>;

	/// @brief Bind the row to a browser's ports and open its bank on @p category (`favouritesManager.setCategory`).
	void open(bind::Favourites* port, const bind::DeviceSettings* device, std::string_view category);
	/// @brief Close the bank (`Browser::close`).
	void close();
	/// @brief Use @p bank in place of the port's, or null to put the port's back. For specs.
	void set_override(bind::Favourites* bank) { override_ = bank; }

	[[nodiscard]] bind::Favourites& bank();
	[[nodiscard]] const bind::Favourites& bank() const;
	/// @return The DEVICE row's favourites layout.
	[[nodiscard]] project::FavouritesLayout layout() const;
	/// @return The favourites row's row: `kFavouriteRow`, or the one below it with banks.
	[[nodiscard]] int32_t row() const;
	/// @return Whether the row answers presses (`Browser::isFavouritesVisible`): the keys show and the layout has it.
	[[nodiscard]] bool shown(bool keyboard_visible) const;
	/// @return Whether the bank row answers presses (`isBanksVisible`).
	[[nodiscard]] bool banks_shown(bool keyboard_visible) const;

	/// @brief What the rows show over the keyboard, the current favourite and bank flashed when a `kFavouriteFlashMs`
	///        period has turned since the last flash; nothing when the layout has no favourites.
	[[nodiscard]] std::optional<views::grid::FavouritePads> present(uint32_t now_ms, bool keyboard_visible) const;
	/// @brief Draw the rows (the keys being drawn) and read their presses; arms the next flash.
	void render(widgets::grid::GridFrame& f, bool keyboard_visible);
	/// @return The favourite pressed in the last render, once, or nothing.
	[[nodiscard]] std::optional<uint8_t> take_favourite_press();
	/// @return The bank pressed in the last render, once, or nothing.
	[[nodiscard]] std::optional<uint8_t> take_bank_press();

	/// @brief `Browser::padAction`'s favourites-row arm: recall the favourite at @p position, or with SHIFT set it to
	///        @p selected_file (when that is a file) or unset it.
	[[nodiscard]] Press press(uint8_t position, bool shift, std::string_view selected_file);
	/// @brief `Browser::padAction`'s bank-row arm.
	void select_bank(uint8_t bank_index);
	/// @brief `Browser::verticalEncoderAction`'s SHIFT arm: recolour the current favourite.
	/// @return The popup to show when the bank could not be read, or nothing.
	[[nodiscard]] std::optional<deluge::l10n::String> recolour(int32_t delta);

	/// @brief The rows are drawn afresh (`drawKeys`), and their flash restarts.
	void changed() { flash_anchor_ms_.reset(); }
	/// @return Whether a press, a bank or a recolour changed the bank since the last take: the pads must be redrawn.
	[[nodiscard]] bool take_dirty() { return std::exchange(dirty_, false); }

private:
	/// @brief `Browser::favouritesChanged`: the bank changed; the rows are drawn afresh.
	void mutated() {
		changed();
		dirty_ = true;
	}

	[[nodiscard]] uint32_t flash_step_at(uint32_t now_ms) const;

	bind::Favourites* port_ = nullptr;
	bind::Favourites* override_ = nullptr;
	const bind::DeviceSettings* device_ = nullptr;
	deluge::ui::widgets::core::Response favourite_resp_{};
	deluge::ui::widgets::core::Response bank_resp_{};
	std::optional<uint32_t> flash_anchor_ms_;
	uint32_t flash_step_ = 0;
	bool dirty_ = false;
};

} // namespace deluge::ui::scenes::browser
