#pragma once

/// @file
/// @brief The **action seam**: how a menu item says "do this beyond the menu" from a hook that has no `Result`.
///
/// `MenuWalkState::pending_scene` is the noun half of this seam: an item names a *scene* and `MenuScene::after_render`
/// turns the request into a `Push`. Five items do more than open a scene -- what their select press does is a root
/// view's or the song's:
///
// clang-format off
/// | node | legacy | what its select press does |
/// |---|---|---|
/// | `perform_editor` | `performance_session_view::EditingMode::selectButtonPress` (`origin/main:src/deluge/gui/menu_item/performance_session_view/editing_mode.h`) | the menu leaves, and the performance view takes the editing mode |
/// | `start_stem_export` | `stem_export::Start::selectButtonPress` (`origin/main:src/deluge/gui/menu_item/stem_export/start.h`) | the menu leaves, and the root view picks the export: tracks or mixdown, clips, a kit's drums |
/// | `set_clip_length` | `audio_clip::SetClipLengthEqualToSampleLength::selectButtonPress` (`origin/main:src/deluge/gui/menu_item/audio_clip/set_clip_length_equal_to_sample_length.h`) | the audio clip's view, or the automation view over it, sets the clip's length to the sample's |
/// | `song_midi_learn` | `song::MidiLearn::selectButtonPress` (`origin/main:src/deluge/gui/menu_item/song/midi_learn.h`) | the song actions' `enter_midi_learn`, then the MIDI LEARN window when it took |
/// | `configure_song_macros` | `song::ConfigureMacros::selectButtonPress` (`origin/main:src/deluge/gui/menu_item/song/configure_macros.h`) | the song actions' `enter_macros_config`, then the SONG MACROS window |
// clang-format on
///
/// ## Settings writes are not actions
///
/// A settings item's write that has a side effect -- the screensaver's timing, the pad brightness, the menu
/// highlighting, rounded corners, sticky shift, leaving the slow cursor flash, a pad colour -- calls the host
/// synchronously from its `Binding::set` hook through a port (`ui/scenes/bind/ports/`), as main's `writeCurrentValue`
/// makes both its statements at once. So does the file selector's end of a keyboard audition.
///
/// ## The shape
///
///   1. `MenuAction` -- a closed enum of the actions a menu item may request.
///   2. `MenuActionRequest` -- that enumerator plus one `uint16_t` payload, for the action whose meaning is not fixed
///      by its identity (`OpenPerformanceView` carries which editing mode).
///   3. `MenuWalkState::pending_action` -- the field an item writes from `on_focus` or `render`, exactly as it writes
///      `pending_scene` (`menu_scene.h`).
///   4. `MenuScene::after_render` drains it **where `pending_scene` is drained** and performs it
///   (`MenuScene::perform`),
///      through the ports and the scenes beneath, the menu's leaving or a window's push going into its result.
///
/// The specs in `tests/integration/ui/scenes/menu_actions_spec.cpp` press each item through the real input path and
/// assert what it does.

import std.compat;

namespace deluge::ui::scenes::menu {

/// @brief The closed set of actions a menu item may request.
///
/// Closed on purpose: `MenuScene::perform` `switch`es over it and a new enumerator breaks that switch loudly. `None` is
/// the "no request" state of `MenuWalkState::pending_action`, the way `SceneKind::Null` is `pending_scene`'s.
enum class MenuAction : uint8_t {
	/// @brief No action requested.
	None = 0,

	/// @brief Enter the performance view in the editing mode named by `MenuActionRequest::arg`
	///        (a `bind::PerformanceEditing`, and never `Disabled` -- see `nodes/actions.h`): the menu leaves and the
	///        performance view, the root beneath it, takes the mode (`EditingMode::selectButtonPress` in
	///        `origin/main:src/deluge/gui/menu_item/performance_session_view/editing_mode.h`).
	OpenPerformanceView,

	/// @brief Begin a stem export, whichever the root view picks (`Start::selectButtonPress` in
	///        `origin/main:src/deluge/gui/menu_item/stem_export/start.h`), the menu leaving first. `arg` is unused.
	StartStemExport,

	/// @brief The clip's length to its sample's: the audio clip scene's, or the automation view's over an audio clip.
	///        `arg` is unused.
	SetClipLengthToSampleLength,

	/// @brief Turn the song view's MIDI learn mode on and open its window. `arg` is unused.
	OpenSongMidiLearn,

	/// @brief Turn the song view's macro configuration on and open its window. `arg` is unused.
	OpenSongMacros,
};

/// @brief One request: which action, and the one payload word `OpenPerformanceView` needs.
///
/// A `uint16_t` rather than a variant because the payload is one small number, and
/// because it is the same width `ui::shell::SceneId::arg` uses for the same job on the noun side.
struct MenuActionRequest {
	MenuAction action = MenuAction::None;
	uint16_t arg = 0;

	constexpr bool engaged() const { return action != MenuAction::None; }
	friend constexpr bool operator==(const MenuActionRequest&, const MenuActionRequest&) = default;
};

} // namespace deluge::ui::scenes::menu
