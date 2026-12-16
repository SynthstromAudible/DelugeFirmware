#pragma once

/// @file
/// @brief SYNTH/KIT/MIDI/CV/CROSS_SCREEN/SCALE on a horizontal page: their presses and their LEDs --
///        `HorizontalMenu::buttonAction` and `updateSelectedMenuItemLED`.

#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_core.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/value_session.h"
#include "ui/scenes/menu/walk.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/led_frame.h"

#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::menu {

/// @brief The debounce shared by SYNTH/KIT/MIDI/CV/CROSS_SCREEN/SCALE on a horizontal page --
///        `HorizontalMenu::buttonAction`'s `navigation_buttons_debounce_threshold` (`HorizontalMenu::buttonAction` in
///        `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`), 0.14 s as milliseconds. A press is accepted only
///        when strictly more time than this has passed since the last accepted one (`MenuState::nav_press_ms`),
///        matching legacy's `time - last > threshold` (`HorizontalMenu::buttonAction`) rather than `>=`.
inline constexpr uint32_t kNavButtonDebounceMs = 140;

/// @brief One of the six buttons pressed on a horizontal page (`HorizontalMenu::buttonAction` in
/// `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
/// @param chain_root The root whose chain SHIFT + CROSS_SCREEN/SCALE steps through (`MenuWalk::switch_chained_page`).
/// @return The result when the press was the page's, else nullopt.
std::optional<deluge::ui::shell::Result> handle_page_button(MenuCore core, MenuWalk& walk, ValueSession& session,
                                                            const deluge::ui::shell::UiEvent& event,
                                                            const deluge::ui::shell::UiContext& ui,
                                                            MenuContext::Root chain_root);

/// @brief Declare the six buttons' LEDs: lit over the focused column and with more than one page, off elsewhere.
void page_button_leds(const MenuContext& ctx, const MenuState& st, deluge::ui::widgets::core::LedFrame& f);

} // namespace deluge::ui::scenes::menu
