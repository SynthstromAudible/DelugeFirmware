#pragma once

/// @file
/// @brief The outside calls of the five song context menus, each replaceable by a spec: the freezer that records these
///        menus' answers for the context-menu scene's differential spec runs them without swapping a song, stopping an
///        export or driving the session view.

#include <cstdint>

namespace deluge::gui::context_menu::seams {

/// @brief One function per outside call; a null field runs the real call.
struct SongMenuCalls {
	void (*clear_song)() = nullptr;                                        ///< `ClearSong`'s song replacement
	void (*stop_stem_export)() = nullptr;                                  ///< `stemExport.stopStemExportProcess`
	bool (*enter_midi_learn)() = nullptr;                                  ///< enters the mode; answers whether it took
	void (*exit_midi_learn)() = nullptr;                                   ///< `sessionView.exitMidiLearnMode`
	void (*enter_macros)() = nullptr;                                      ///< `sessionView.enterMacrosConfigMode`
	void (*exit_macros)() = nullptr;                                       ///< `sessionView.exitMacrosConfigMode`
	void (*session_pad)(int32_t x, int32_t y, int32_t velocity) = nullptr; ///< `sessionView.padAction`
	void (*macros_pad)(int32_t x, int32_t y, int32_t velocity) = nullptr;  ///< `sessionView.gridHandlePads`
	void (*session_encoder)(bool horizontal, int32_t offset) = nullptr;    ///< the session view's encoder actions
	void (*macros_scroll)(int32_t x, int32_t y) = nullptr;                 ///< `sessionView.gridHandleScroll`
	const char* (*macro_kind)() = nullptr; ///< the selected macro's kind, or null when none is selected
};

/// @brief Replace the outside calls with @p calls; a default `SongMenuCalls` restores the real ones.
void set_song_menu_calls(const SongMenuCalls& calls);

/// @return The calls in force.
[[nodiscard]] const SongMenuCalls& song_menu_calls();

} // namespace deluge::gui::context_menu::seams
