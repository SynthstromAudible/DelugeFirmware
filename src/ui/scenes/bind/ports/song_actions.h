#pragma once

/// @file
/// @brief What a song context menu asks of the song and the views beneath it.

import std.compat;

import deluge.music.core;

namespace deluge::ui::scenes::bind {

/// @brief Why a song action did not take.
enum class Refusal : uint8_t {
	ModeNotAvailable, ///< The mode the action enters could not be entered.
};

/// @brief The song's own actions, which the host performs as the legacy song menus do.
class SongActions {
public:
	virtual ~SongActions() = default;
	/// @brief Replace the song with a new default one, as CLEAR SONG's OK does. Tears the UI down, the open menu with
	///        it.
	virtual void clear_song() = 0;
	/// @brief Stop the stem export in progress.
	virtual void cancel_stem_export() = 0;
	/// @brief Start a stem export of the song's tracks, or its mixdown when the export settings ask for one, as RECORD
	///        with SAVE held starts it. Nothing while an export is in flight, a cancelled one's teardown included.
	virtual void start_stem_export() = 0;
	/// @brief Start a stem export of the current kit clip's drums, one stem each, as RECORD with SAVE held starts it
	///        in the clip view. Nothing while an export is in flight, a cancelled one's teardown included.
	virtual void start_drum_stem_export() = 0;
	/// @brief Start a stem export of the session's clips, one stem each, as the session's song menu starts it. Nothing
	///        while an export is in flight, a cancelled one's teardown included.
	virtual void start_clip_stem_export() = 0;
	/// @brief Turn the session view's MIDI learn mode on.
	/// @return Nothing when it is on; why not otherwise.
	[[nodiscard]] virtual std::expected<void, Refusal> enter_midi_learn() = 0;
	/// @brief Turn the session view's MIDI learn mode off.
	virtual void exit_midi_learn() = 0;
	/// @brief Turn the session view's song-macro configuration on.
	virtual void enter_macros_config() = 0;
	/// @brief Turn the session view's song-macro configuration off.
	virtual void exit_macros_config() = 0;
	/// @return The selected song macro's kind, as the session view names it, or nothing when no macro is selected.
	[[nodiscard]] virtual std::optional<std::string_view> selected_macro_kind() const = 0;
	/// @brief Change the song's scale to @p scale, a preset or the song's user scale, as one undo step, and redraw the
	///        view beneath with the new colours.
	virtual void select_scale(music::ScaleChoice scale) = 0;
};

} // namespace deluge::ui::scenes::bind
