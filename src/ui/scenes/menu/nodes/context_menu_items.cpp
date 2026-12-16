/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

/// @file
/// @brief `ContextMenuItem`'s three members. See `context_menu_items.h`.

#include "ui/scenes/menu/nodes/context_menu_items.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/shell/scene.h"
#include "ui/views/oled/menu.h"

#include "ui/scenes/context_menu/context_menu_scene.h" // on_focus opens this
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/profile.h"

#include "ui/shell/profile.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/text.h"
#include <cstdint>

namespace deluge::ui::scenes::menu::nodes {

// `context_menu_items.h` constructs the six items from raw `uint16_t` literals because including
// `context_menu_scene.h` there would pull the scene into every consumer of this header. Those
// literals are only correct while `DescriptorId` keeps its current numbering, so the numbering is
// pinned here, in the one translation unit that already sees both. Reorder the enum and this fires,
// instead of six menu items silently opening the wrong menu.
namespace {
namespace cm = deluge::ui::scenes::context_menu;
static_assert(static_cast<uint16_t>(cm::DescriptorId::ResetFlash) == 0);
static_assert(static_cast<uint16_t>(cm::DescriptorId::ResetCommunityFeatures) == 1);
static_assert(static_cast<uint16_t>(cm::DescriptorId::ResetMidiFollow) == 2);
static_assert(static_cast<uint16_t>(cm::DescriptorId::ResetMidiDevices) == 3);
static_assert(static_cast<uint16_t>(cm::DescriptorId::ResetAll) == 4);
static_assert(static_cast<uint16_t>(cm::DescriptorId::AudioSource) == 5);
// The sample browser's two folder menus are opened by `BrowserScene`'s long press, not by an item.
static_assert(static_cast<uint16_t>(cm::DescriptorId::SampleBrowserKit) == 6);
static_assert(static_cast<uint16_t>(cm::DescriptorId::SampleBrowserSynth) == 7);
// The delete-file menu is opened by `BrowserScene`'s Shift+SAVE.
static_assert(static_cast<uint16_t>(cm::DescriptorId::DeleteFile) == 8);
// The song menus are opened by `gui::ui::openSongMenu`, from the views, the root scenes and the stem export.
static_assert(static_cast<uint16_t>(cm::DescriptorId::ClearSong) == 9);
static_assert(static_cast<uint16_t>(cm::DescriptorId::CancelStemExport) == 10);
static_assert(static_cast<uint16_t>(cm::DescriptorId::DoneStemExport) == 11);
static_assert(static_cast<uint16_t>(cm::DescriptorId::MidiLearnMode) == 12);
static_assert(static_cast<uint16_t>(cm::DescriptorId::SongMacros) == 13);
// The save browser's menus (14, 15) and the preset load browser's LOAD PRESET are opened by those browsers.
static_assert(static_cast<uint16_t>(cm::DescriptorId::LoadPreset) == 16);
// SHIFT + SCALE's scale list is opened by `gui::ui::openSongMenu`, from the clip view and the keyboard.
static_assert(static_cast<uint16_t>(cm::DescriptorId::SelectScale) == 17);
// The session's CLIP SETTINGS is opened by `gui::ui::openClipMenu`; its CLIP MODE inside its window.
static_assert(static_cast<uint16_t>(cm::DescriptorId::LaunchStyle) == 19);
static_assert(static_cast<uint16_t>(cm::DescriptorId::ResetParamValues) == 20);
static_assert(static_cast<uint16_t>(cm::DescriptorId::Count) == 21,
              "every DescriptorId must have an item here or a scene that opens it, or a descriptor exists that "
              "nothing opens");
} // namespace

deluge::ui::widgets::core::Response ContextMenuItem::draw(deluge::ui::widgets::oled::OledFrame& f, const MenuContext&,
                                                          MenuState& state) const {
	// Drawn for at most the one tick between `on_focus` asking for the push and the router applying
	// it -- `EditNameItem::draw`'s own reasoning (`nodes/edit_name.cpp`). Legacy never draws these
	// items at all: `selectButtonPress` opens the context menu directly and returns `NO_NAVIGATION`
	// before `SoundEditor` gets to render anything.
	deluge::ui::shell::TextScratch scratch;
	deluge::ui::views::oled::menu_title(f, present(state, scratch));
	return state.tick.render_resp;
}

deluge::ui::shell::Result ContextMenuItem::handle(const deluge::ui::shell::UiEvent&,
                                                  const deluge::ui::shell::UiContext&, const MenuContext&,
                                                  MenuState&) const {
	// The context menu owns every input while it is up, and this item is only ever focused for the
	// tick before it appears. Nothing to consume.
	return {};
}

void ContextMenuItem::on_focus(const MenuContext& ctx, MenuState& state) const {
	// `Reset::selectButtonPress` (`origin/main:src/deluge/gui/menu_item/reset_settings/reset.h`) and
	// `AudioSourceSelector::selectButtonPress`
	// (`origin/main:src/deluge/gui/menu_item/audio_clip/audio_source_selector.h`) are the same three statements: point
	// the context menu at what it acts on, `setupAndCheckAvailability()`, `openUI()`. `open()` is the first -- legacy's
	// `resetSettings.setAction(...)` / `audioInputSelector.audioOutput = getCurrentOutput()`, generalised: the
	// descriptor reads whichever member of the context it needs. `on_enter` is the second (the seeding walk, or
	// `initial_option`). The third is the `pending_scene` push.
	deluge::ui::scenes::context_menu::context_menu_scene().open(ctx);
	state.walk.pending_scene =
	    deluge::ui::shell::SceneId{deluge::ui::scenes::context_menu::kContextMenuSceneKind, descriptor_id_};
}

} // namespace deluge::ui::scenes::menu::nodes
