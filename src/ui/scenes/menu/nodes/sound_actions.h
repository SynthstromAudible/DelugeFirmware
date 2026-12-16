#pragma once

/// @brief The sound-editor root's actions page as data, plus the two root children that are single
///        leaves rather than subtrees (the play direction and the output-MIDI page).
///
/// `inline constexpr` for the reason `sound_filters.h` explains. From
/// `origin/main:src/deluge/gui/ui/menus.cpp`:
///
// clang-format off
/// | node | legacy global | legacy class | kind |
/// |---|---|---|---|
/// | `edit_track_name` | `audioOutputNameEditMenu` | `EditName` (`origin/main:src/deluge/gui/menu_item/edit_name.h`) | Custom (`EditNameItem`) |
/// | `edit_clip_name` | `audioClipNameEditMenu` | `EditName` | Custom (`EditNameItem`) |
/// | `edit_name` | `editNameMenu` | `Submenu` | Submenu (Vertical) |
/// | `sound_actions` | `soundEditorRootActionsMenu` | `Submenu` | Submenu (Vertical) |
/// | `sequence_direction` | `sequenceDirectionMenu` | `sequence::Direction` | Enum (dynamic) |
/// | `output_midi_channel` | `outputMidiChannelMenu` | `midi::sound::OutputMidiChannel` | Int |
/// | `output_midi_note` | `outputMidiNoteForDrumMenu` | `midi::sound::OutputMidiNoteForDrum` | Int |
/// | `output_midi` | `outputMidiSubmenu` | `Submenu` | Submenu (Vertical) |
// clang-format on
///
/// `soundEditorRootActionsMenu`'s other two children are `sample0RecorderMenu` /
/// `sample1RecorderMenu`, declared in `sound_osc.h` (`sample0_recorder` /
/// `sample1_recorder`) as the recorder page's columns. They are the *same* legacy objects, so this
/// file names the same nodes rather than declaring second copies -- which is also what keeps
/// `validate_tree`'s `TooManyCustom` count honest (it counts custom *nodes*, so a second copy of a
/// node would be a second count).
///
/// @note **Both `EditName` items are real.** `EditName::beginSession` opens `RenameUI`
///       (`origin/main:src/deluge/gui/menu_item/edit_name.cpp`); "edit-name" is one of the bespoke items, and
///       nothing about pushing another UI fits any `Kind`. They are `nodes::EditNameItem`s
///       (`nodes/edit_name.h`), which open `rename::RenameScene` on the matching `rename::TargetId` --
///       `edit_track_name` on `Output` (legacy's `Target::AUDIO_OUTPUT` -> `renameOutputUI`) and
///       `edit_clip_name` on `Clip` (`Target::CLIP` -> `renameClipUI`).
///
/// @note **`sequence::Direction` is transcribed as far as this layer reaches.** Legacy resolves an *individual note
///       row* first (`Direction::getIndividualNoteRow` in `origin/main:src/deluge/gui/menu_item/sequence/direction.h`):
///       on a kit row it asks the clip for the selected drum's note row, which is model work this context can do; off a
///       kit it consults `soundEditor.selectedNoteRow` and the clip views' selected row, both UI state
///       `src/ui/scenes` may not read, and creates a note row if none exists. The hooks below do the kit arm and
///       legacy's own no-note-row fallback (the clip's `sequenceDirectionMode`, as `Direction::readCurrentValue` and
///       `Direction::writeCurrentValue` do), and the audition arm belongs to the `NoteClipScene`. The option list is
///       dynamic for the same reason: the fourth option, NONE, is offered only when a note row was resolved
///       (`Direction::getOptions`).
///
/// @note **`sequence::Direction::checkPermissionToBeginSession`
///       (`origin/main:src/deluge/gui/menu_item/sequence/direction.h`)** refuses on a kit row with no selected drum and
///       otherwise latches `soundEditor.selectedNoteRow`. The refusal is already what `context_for` resolves to
///       `MenuContext::resolved == false`; the latch is the UI state above.

#include "gui/l10n/strings.h"
#include "project/setting_group.h"
#include "ui/scenes/bind/target.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/column_hooks.h"
#include "ui/scenes/menu/nodes/context_menu_items.h" // kResetParamValuesItem
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/scenes/menu/nodes/edit_name.h" // kEditOutputName, kEditClipName
#include "ui/scenes/menu/nodes/sound_osc.h" // sample0_recorder, sample1_recorder
#include "ui/scenes/menu/relevance.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace deluge::ui::scenes::menu {
struct MenuContext;
} // namespace deluge::ui::scenes::menu

namespace deluge::ui::scenes::menu::nodes {

/// @name Hooks. Bodies (and their citations) in the `.cpp`.
/// @{
size_t sequence_direction_names(const MenuContext& ctx, std::span<std::string_view> out);
int32_t get_sequence_direction(const MenuContext& ctx);
void set_sequence_direction(const MenuContext& ctx, int32_t value);
/// @}

inline constexpr Node edit_track_name = custom(sid(deluge::l10n::String::STRING_FOR_EDIT_TRACK_NAME), &kEditOutputName);
inline constexpr Node edit_clip_name = custom(sid(deluge::l10n::String::STRING_FOR_EDIT_CLIP_NAME), &kEditClipName);

inline constexpr const Node* kEditNameChildren[] = {&edit_track_name, &edit_clip_name};
inline constexpr Node edit_name = submenu(sid(deluge::l10n::String::STRING_FOR_EDIT_NAME), kEditNameChildren);

/// @brief #5425's `menu_item::ResetParamValues::isRelevant`: listed where the menu edits a set with main params (a
///        sound's, a kit's or audio clip's own, a MIDI track's, the song's); not a CV track's or a MIDI or gate drum's.
bool reset_param_values_relevant(const MenuContext& ctx);

/// @brief Reset Param Values (#5425's `reset_param_values_menu`): asks "ARE YOU SURE?", then returns the set the menu
///        edits to its owner's baselines.
inline constexpr Node kResetParamValues = custom(sid(deluge::l10n::String::STRING_FOR_RESET_PARAM_VALUES),
                                                 &kResetParamValuesItem, reset_param_values_relevant);

/// @brief #5425's `menu_item::TrackLink::isRelevant`: listed where Reset Param Values is, on a track's menu (not the
///        song's, whose params have no Track Link).
bool track_link_relevant(const MenuContext& ctx);

/// @brief Track Link (#5425's `track_link_menu`): the track's controls edit its baselines, every clip following.
inline constexpr Node kTrackLink =
    with_relevant(setting_item(sid(deluge::l10n::String::STRING_FOR_TRACK_LINK), Kind::Toggle,
                               {.kind = deluge::ui::scenes::bind::Target::Kind::MODEL,
                                .path = "trackLink",
                                .group = deluge::project::SettingGroupId::TRACK}),
                  track_link_relevant);

inline constexpr const Node* kActionsChildren[] = {&edit_name, &sample0_recorder, &sample1_recorder, &kResetParamValues,
                                                   &kTrackLink};
inline constexpr Node sound_actions = submenu(sid(deluge::l10n::String::STRING_FOR_ACTIONS), kActionsChildren);

inline constexpr Node sequence_direction =
    with_column_art(dynamic_enumeration(sid(deluge::l10n::String::STRING_FOR_PLAY_DIRECTION), sequence_direction_names,
                                        get_sequence_direction, set_sequence_direction),
                    sequence_direction_art);

// `OutputMidiChannel::getMinValue`/`getMaxValue` (`origin/main:src/deluge/gui/menu_item/midi/sound/channel.h`) and
// `OutputMidiNoteForDrum`'s (`origin/main:src/deluge/gui/menu_item/midi/sound/note_for_drum.h`). The channel's
// `drawInteger` names 0 Off (the l10n string, `off_at_zero_text`); the note draws a plain number.
inline constexpr Node output_midi_channel =
    with_leaf_text(with_affect_entire(setting_item(sid(deluge::l10n::String::STRING_FOR_CHANNEL), Kind::Int,
                                                   {.kind = deluge::ui::scenes::bind::Target::Kind::MODEL,
                                                    .path = "midiOutput/channel",
                                                    .group = deluge::project::SettingGroupId::SOUND_ROUTING})),
                   off_at_zero_text);
inline constexpr Node output_midi_note =
    with_affect_entire(setting_item(sid(deluge::l10n::String::STRING_FOR_NOTE), Kind::Int,
                                    {.kind = deluge::ui::scenes::bind::Target::Kind::MODEL,
                                     .path = "midiOutput/noteForDrum",
                                     .group = deluge::project::SettingGroupId::SOUND_ROUTING}));

inline constexpr const Node* kOutputMidiChildren[] = {&output_midi_channel, &output_midi_note};
inline constexpr Node output_midi = submenu(sid(deluge::l10n::String::STRING_FOR_MIDI), kOutputMidiChildren);

/// @brief This file's contributions to the sound-editor root, in the order the root lists them.
///
/// Defined in the matching `.cpp`, which is also where the `get`/`set` hook bodies live.
extern const std::span<const Node* const> kSoundActionsChildren;

} // namespace deluge::ui::scenes::menu::nodes
