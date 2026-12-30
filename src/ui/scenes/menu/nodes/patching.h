#pragma once

/// @file
/// @brief The patching questions the cable pages and the shortcut blinks both ask: may a source modulate a
///        destination, is it patched to it, and which source a patching-source pad names.

#include "project/device_settings.h"
#include "ui/scenes/menu/context.h"

import std.compat;
import deluge.instruments.classic.patch;

namespace deluge::ui::scenes::menu::patching {

/// @brief `SourceSelection::sourceIsAllowed` (`origin/main:src/deluge/gui/menu_item/source_selection.cpp`): may @p
/// source modulate
///        @p destination on the sound @p ctx edits? The volume triple is one destination.
bool source_is_allowed(const MenuContext& ctx, deluge::instruments::classic::patch::PatchSource source,
                       deluge::instruments::classic::patch::CableTarget destination);

/// @brief `Sound::maySourcePatchToParam` != `DISALLOWED`: may @p source modulate param @p param itself? Unlike
///        `source_is_allowed`, the volume triple's members answer each for itself.
bool source_may_patch(const MenuContext& ctx, deluge::instruments::classic::patch::PatchSource source, int32_t param);

/// @brief `PatchCableSet::isSourcePatchedToDestinationDescriptorVolumeInspecific`: is a cable from @p source to
///        @p destination on the sound @p ctx edits? The volume triple is one destination.
bool source_is_patched(const MenuContext& ctx, deluge::instruments::classic::patch::PatchSource source,
                       deluge::instruments::classic::patch::CableTarget destination);

/// @brief The source the patching-source pad in column 14 + @p sx, row @p y names -- main's `modSourceShortcuts`, or
///        `modSourceShortcutsSecondLayer` for @p second_layer, under the shortcut layout @p version
///        (`SHORTCUTS_VERSION_1` names no X/Y pads).
/// @param version      The shortcut layout in force (`menu::shortcuts_version`).
/// @param sx           The pad's column, 0 or 1, counted from column 14.
/// @param y            The pad's row.
/// @param second_layer Take the pad's second-layer source.
/// @return The source, or `PatchSource::NotAvailable` for a pad with none.
deluge::instruments::classic::patch::PatchSource mod_source_shortcut(project::ShortcutsVersion version, uint8_t sx,
                                                                     uint8_t y, bool second_layer);

} // namespace deluge::ui::scenes::menu::patching
