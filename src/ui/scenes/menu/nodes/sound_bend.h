#pragma once

/// @brief The bend-range subtree as data: the two-item `bend` submenu, and the single
///        `drum_bend_range` item that stands in for it on a kit row.
///
/// `inline constexpr` for the reason `sound_filters.h` explains. From
/// `origin/main:src/deluge/gui/ui/menus.cpp`'s `bendMenu` literal and the globals it names (`mainBendRangeMenu`,
/// `perFingerBendRangeMenu` and `drumBendRangeMenu`):
///
// clang-format off
/// | node | legacy global | legacy class | kind |
/// |---|---|---|---|
/// | `bend_range_main` | `mainBendRangeMenu` | `bend_range::Main` | Int |
/// | `bend_range_per_finger` | `perFingerBendRangeMenu` | `bend_range::PerFinger` | Int |
/// | `bend` | `bendMenu` | `submenu::Bend` (`origin/main:src/deluge/gui/menu_item/submenu/bend.h`) | Submenu (Vertical) |
/// | `drum_bend_range` | `drumBendRangeMenu` | `bend_range::PerFinger` | Int |
// clang-format on
///
/// @note **`bendMenu` and `drumBendRangeMenu` are siblings under the sound root sharing one name**
///       (upstream's `STRING_FOR_BEND_RANGE`). That is legacy's own doing and is not a `DuplicateName` report:
///       they are never relevant at once -- the submenu is for SYNTH/CV/MIDI outputs
///       (`origin/main:src/deluge/gui/menu_item/submenu/bend.h`'s `isRelevant`), the single item for a kit row
///       (`bend_range::PerFinger::isRelevant`) -- and `validate.cpp`'s `co_visible` is what encodes that.
///
/// @note **The two `bend_range::PerFinger` objects need different relevance**, because the class's
///       own override depends on how deep the menu is (`bend_range::PerFinger::isRelevant`) and the two are used at
///       different depths. See each node's note below.
///
/// @note **All three items read and write the clip's `ExpressionParamSet`**, creating it on demand
///       (`getOrCreateExpressionParamSet(editingKit())`, `origin/main:src/deluge/gui/menu_item/bend_range/main.h`), and
///       fall back to `FlashStorage::defaultBendRange` when there is none. That is a `ParamManager` call, not a param
///       *read*, so these are `get`/`set` items rather than `ParamRef` ones.

#include "project/setting_group.h"
#include "ui/scenes/bind/target.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/scenes/menu/relevance.h"

import std;
import deluge.ui.l10n.id;

namespace deluge::ui::scenes::menu {
struct MenuContext;
} // namespace deluge::ui::scenes::menu

namespace deluge::ui::scenes::menu::nodes {

/// @}

/// @brief `BendRange::getMaxValue` (`origin/main:src/deluge/gui/menu_item/bend_range.h`) over `Number`'s default
///        minimum of 0.
inline constexpr IntRange kBendRange{0, 96, 1};

inline constexpr Node bend_range_main = setting_item(sid(deluge::ui::l10n::TextId::Normal), Kind::Int,
                                                     {.kind = deluge::ui::scenes::bind::Target::Kind::MODEL,
                                                      .path = "bendRange",
                                                      .group = deluge::project::SettingGroupId::CLIP_VALUES},
                                                     Hint::Knob);
/// @brief The per-finger range **inside the bend submenu**, where legacy always shows it.
///
/// `bend_range::PerFinger::isRelevant` is `soundEditor.navigationDepth == 1 || editingKit()`.
/// The depth is 0 while the root list is on screen (`SoundEditor::setup` resets it;
/// `SoundEditor::enterSubmenu` increments it) and 1 inside a first-level submenu, and this object is only
/// ever reached one level down, inside `bendMenu` -- so the first arm short-circuits to true and
/// legacy shows the item unconditionally there. A null `relevant` is that fact: always relevant,
/// wherever this node is reachable. (`drum_bend_range` below is the *same class* used as a root
/// child at depth 0, where only the `editingKit()` arm can fire -- hence the predicate there and
/// not here.)
inline constexpr Node bend_range_per_finger = setting_item(sid(deluge::ui::l10n::TextId::PolyFingerMpe), Kind::Int,
                                                           {.kind = deluge::ui::scenes::bind::Target::Kind::MODEL,
                                                            .path = "bendRangeMPE",
                                                            .group = deluge::project::SettingGroupId::CLIP_VALUES},
                                                           Hint::Knob);

inline constexpr const Node* kBendChildren[] = {&bend_range_main, &bend_range_per_finger};
inline constexpr Node bend =
    submenu(sid(deluge::ui::l10n::TextId::BendRange), kBendChildren, Layout::Vertical, relevance::bend_submenu);

/// The same class and hooks as `bend_range_per_finger`, under its own name -- legacy's "the single option available for
/// Drums" (`drumBendRangeMenu` in `origin/main:src/deluge/gui/ui/menus.cpp`) -- but a **root child**, i.e. shown at
/// `navigationDepth == 0`, where `PerFinger::isRelevant`'s first arm is false and only `editingKit()` decides.
/// `with_relevant` is what attaches the predicate to the shared shape.
inline constexpr Node drum_bend_range = setting_item(sid(deluge::ui::l10n::TextId::BendRange), Kind::Int,
                                                     {.kind = deluge::ui::scenes::bind::Target::Kind::MODEL,
                                                      .path = "bendRange",
                                                      .group = deluge::project::SettingGroupId::NOTE_ROW},
                                                     Hint::Knob);

/// @brief This file's two contributions to the sound-editor root, in the order the root lists them.
///
/// Defined in the matching `.cpp`, which is also where the `get`/`set` hook bodies live.
extern const std::span<const Node* const> kSoundBendChildren;

} // namespace deluge::ui::scenes::menu::nodes
