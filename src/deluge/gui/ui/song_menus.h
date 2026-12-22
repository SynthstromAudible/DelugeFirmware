#pragma once

/// @file
/// @brief The song's context menus, as the views, the root scenes and the stem export open them: clear song, and the
///        stem export's cancel and done windows. Each is the context menu scene, opened through the guest.

import std.compat;

class Clip;

namespace deluge::gui::ui {

/// @brief A song context menu.
enum class SongMenu : uint8_t {
	ClearSong,        ///< "CLEAR SONG?": OK replaces the song with a new one.
	CancelStemExport, ///< "STOP EXPORT STEMS?": OK stops the export.
	DoneStemExport,   ///< "DONE EXPORT STEMS": the export has ended.
	MidiLearnMode,    ///< "MIDI LEARN": holds the song view's MIDI learn mode; EXIT ends it.
	SongMacros,       ///< "SONG MACROS": holds the song view's macro configuration; EXIT ends it.
	SelectScale,      ///< "SCALE": the song's active scales; SELECT changes to one (SHIFT + SCALE, main #5345).
};

/// @brief Open @p menu with the app's ports: over the open guest, in place of a context menu already up there, or in a
///        new guest over the view.
/// @return Whether it is open.
bool openSongMenu(SongMenu menu);

/// @brief Open the session's CLIP SETTINGS on @p clip, as `openSongMenu` opens a song menu.
/// @return Whether it is open.
bool openClipSettings(const Clip& clip);

/// @return Whether a context menu is what the user is looking at: a legacy one, or the context menu scene on top of the
///         open guest.
[[nodiscard]] bool contextMenuIsUp();

/// @return Whether the scale list (the SelectScale context menu) is up: its change of scale is an undo step, though the
///         list is a menu over the view.
bool scaleListOpen();

} // namespace deluge::gui::ui
