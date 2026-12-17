#include "ui/scenes/browser/core/favourites_row.h"

#include "gui/l10n/strings.h"
#include "project/device_settings.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/device_settings.h"
#include "ui/scenes/bind/ports/favourites.h"
#include "ui/views/grid/favourites.h"
#include "ui/widgets/grid/favourites.h"
#include "ui/widgets/grid/frame.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace deluge::ui::scenes::browser {

namespace {

static_assert(bind::kFavouriteSlots == deluge::ui::widgets::grid::kFavourites,
              "the favourites port's bank is the favourites row the grid draws");

/// @brief The bank a browser shows with no favourites port: one whose read never answers.
class NoFavourites final : public bind::Favourites {
public:
	void set_category(std::string_view) override {}
	void close() override {}
	[[nodiscard]] bind::FavouritesBank bank_state() const override { return bind::FavouritesBank::Unavailable; }
	[[nodiscard]] std::array<std::optional<uint8_t>, bind::kFavouriteSlots> colours() const override { return {}; }
	[[nodiscard]] std::optional<uint8_t> current_favourite() const override { return std::nullopt; }
	[[nodiscard]] uint8_t current_bank() const override { return 0; }
	[[nodiscard]] bool is_empty(uint8_t) const override { return true; }
	std::string recall(uint8_t) override { return {}; }
	void set(uint8_t, std::string_view) override {}
	void unset(uint8_t) override {}
	void select_bank(uint8_t) override {}
	void change_colour(uint8_t, int32_t) override {}
};

} // namespace

void FavouritesRow::open(bind::Favourites* port, const bind::DeviceSettings* device, std::string_view category) {
	port_ = port;
	device_ = device;
	favourite_resp_ = {};
	bank_resp_ = {};
	flash_anchor_ms_.reset();
	bank().set_category(category);
}

void FavouritesRow::close() {
	bank().close();
}

bind::Favourites& FavouritesRow::bank() {
	if (override_ != nullptr) {
		return *override_;
	}
	if (port_ != nullptr) {
		return *port_;
	}
	static NoFavourites none;
	return none;
}

const bind::Favourites& FavouritesRow::bank() const {
	if (override_ != nullptr) {
		return *override_;
	}
	if (port_ != nullptr) {
		return *port_;
	}
	static const NoFavourites none;
	return none;
}

project::FavouritesLayout FavouritesRow::layout() const {
	return bind::read_device<project::FavouritesLayout>(device_, project::device_path::kFavouritesLayout);
}

int32_t FavouritesRow::row() const {
	// `QwertyUI::opened`: row 7, or 6 with the bank row beneath it.
	return layout() == project::FavouritesLayout::FAVOURITES_AND_BANKS ? kFavouriteRow - 1 : kFavouriteRow;
}

bool FavouritesRow::shown(bool keyboard_visible) const {
	return keyboard_visible && layout() != project::FavouritesLayout::OFF;
}

bool FavouritesRow::banks_shown(bool keyboard_visible) const {
	return keyboard_visible && layout() == project::FavouritesLayout::FAVOURITES_AND_BANKS;
}

uint32_t FavouritesRow::flash_step_at(uint32_t now_ms) const {
	return (now_ms - *flash_anchor_ms_) / kFavouriteFlashMs;
}

std::optional<views::grid::FavouritePads> FavouritesRow::present(uint32_t now_ms, bool keyboard_visible) const {
	// The rows stay drawn with the keys once the keyboard is hidden, as `main`'s pads keep them; only the flash and the
	// presses need the keyboard visible.
	const project::FavouritesLayout l = layout();
	if (l == project::FavouritesLayout::OFF) {
		return std::nullopt;
	}
	// `QwertyUI::renderFavourites`, then `timerCallback`'s flash of the current favourite and bank every 500 ms from
	// the draw.
	const bind::Favourites& b = bank();
	views::grid::FavouritePads d{.row = row(),
	                             .colours = widgets::grid::favourite_row_colours(b.colours()),
	                             .banks = std::nullopt,
	                             .flash_favourite = std::nullopt,
	                             .flash_bank = std::nullopt};
	if (l == project::FavouritesLayout::FAVOURITES_AND_BANKS) {
		d.banks = widgets::grid::favourite_bank_colours();
	}
	// A flash restarts from the draw that finds no anchor, and that draw's period has nothing to flash.
	if (!shown(keyboard_visible) || !flash_anchor_ms_.has_value()) {
		return d;
	}
	if (flash_step_at(now_ms) != flash_step_) {
		d.flash_favourite = b.current_favourite();
		if (banks_shown(keyboard_visible)) {
			d.flash_bank = b.current_bank();
		}
	}
	return d;
}

void FavouritesRow::render(widgets::grid::GridFrame& f, bool keyboard_visible) {
	const std::optional<views::grid::FavouritePads> rows = present(f.now_ms(), keyboard_visible);
	if (!rows.has_value()) {
		return;
	}
	const views::grid::FavouriteResponses pressed = views::grid::favourites(f, *rows);
	favourite_resp_ = pressed.favourite;
	if (rows->banks.has_value()) {
		bank_resp_ = pressed.bank;
	}
	if (!shown(keyboard_visible)) {
		flash_anchor_ms_.reset();
		return;
	}
	const uint32_t now = f.now_ms();
	if (!flash_anchor_ms_.has_value()) {
		flash_anchor_ms_ = now;
	}
	const uint32_t step = flash_step_at(now);
	flash_step_ = step;
	f.grid_gate().request_repaint_after(*flash_anchor_ms_ + (step + 1) * kFavouriteFlashMs - now, now);
}

std::optional<uint8_t> FavouritesRow::take_favourite_press() {
	const deluge::ui::widgets::core::Response r = std::exchange(favourite_resp_, {});
	return r.index >= 0 ? std::optional<uint8_t>{static_cast<uint8_t>(r.index)} : std::nullopt;
}

std::optional<uint8_t> FavouritesRow::take_bank_press() {
	const deluge::ui::widgets::core::Response r = std::exchange(bank_resp_, {});
	return r.index >= 0 ? std::optional<uint8_t>{static_cast<uint8_t>(r.index)} : std::nullopt;
}

FavouritesRow::Press FavouritesRow::press(uint8_t position, bool shift, std::string_view selected_file) {
	// A bank still arriving, or one that could not be read, may be neither edited nor recalled from.
	switch (bank().bank_state()) {
	case bind::FavouritesBank::Loading:
		return std::monostate{};
	case bind::FavouritesBank::Unavailable:
		return Refused{.popup = deluge::l10n::String::STRING_FOR_SD_CARD_ERROR};
	case bind::FavouritesBank::Loaded:
		break;
	}
	if (shift) {
		if (bank().is_empty(position)) {
			if (!selected_file.empty()) {
				bank().set(position, selected_file);
				mutated();
			}
		}
		else {
			bank().unset(position);
			mutated();
		}
		return std::monostate{};
	}
	std::string path = bank().recall(position);
	mutated();
	if (path.empty()) {
		return Refused{.popup = deluge::l10n::String::STRING_FOR_FAVOURITES_EMPTY};
	}
	return Recall{.path = std::move(path)};
}

void FavouritesRow::select_bank(uint8_t bank_index) {
	bank().select_bank(bank_index);
	mutated();
}

std::optional<deluge::l10n::String> FavouritesRow::recolour(int32_t delta) {
	if (bank().bank_state() == bind::FavouritesBank::Unavailable) {
		return deluge::l10n::String::STRING_FOR_SD_CARD_ERROR;
	}
	if (const std::optional<uint8_t> current = bank().current_favourite()) {
		bank().change_colour(*current, delta);
		mutated();
	}
	return std::nullopt;
}

} // namespace deluge::ui::scenes::browser
