#pragma once

/// @file
/// @brief What a root scene asks of the other root views and of the menu: leaving the clip, and the menus a press
///        opens. The host performs each as the legacy view's arm does.

#include "project/clip_address.h"
#include "project/param_address.h"
#include "project/topology/ids.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::bind {

struct ArrangementPlacement; // session_edits.h

/// @brief One main pad's colour in a clip's SHIFT shortcut overview, by channel.
struct OverviewPad {
	uint8_t r = 0;
	uint8_t g = 0;
	uint8_t b = 0;
	bool operator==(const OverviewPad&) const = default;
};

/// The main grid the overview covers.
/// @{
inline constexpr size_t kOverviewColumns = 16;
inline constexpr size_t kOverviewRows = 8;
/// @}

/// @brief The overview's pads, `[y][x]` with y = 0 the bottom row.
using OverviewPads = std::array<std::array<OverviewPad, kOverviewColumns>, kOverviewRows>;

/// @brief A main pad, by column and row.
struct ShortcutPad {
	uint8_t x = 0;
	uint8_t y = 0;
	bool operator==(const ShortcutPad&) const = default;
};

/// @brief The velocity shortcut: with a row auditioned, its press opens the automation view's note editor on velocity.
inline constexpr ShortcutPad kVelocityShortcut{.x = 15, .y = 1};

/// @brief How the automation view opens.
struct AutomationEntry {
	/// @brief Where the view opens: on the current clip, or on the song's arrangement.
	enum class From : uint8_t { CLIP, ARRANGEMENT };
	/// @brief What the view opens on.
	enum class Mode : uint8_t {
		RESUME,        ///< as the clip (or the song) last left it: CLIP's arm
		OVERVIEW,      ///< the overview, the clip's (or the song's) selection cleared
		PARAM,         ///< on `param`
		NOTE_VELOCITY, ///< the note editor on velocity, from `velocity_shortcut` (a kit under affect-entire opens
		               ///< folded)
	};
	From from = From::CLIP;
	Mode mode = Mode::RESUME;
	std::optional<project::ParamAddress> param{};   ///< the param `PARAM` opens on
	std::optional<ShortcutPad> velocity_shortcut{}; ///< kept as the clip's last selected shortcut
	bool operator==(const AutomationEntry&) const = default;
};

/// @brief What a root scene asks of the other root views; the host performs each as the legacy view does. Each acts
///        on the current clip, which is the clip the root scene shows. A request that changes the root view or opens a
///        UI is performed after the shell's tick.
class RootViews {
public:
	virtual ~RootViews() = default;
	/// @brief Leave the clip for the song: the arranger when the clip was entered from it (or lives only there) and
	///        the arranger will take it, otherwise the session (`ClipMinder::transitionToArrangerOrSession`).
	virtual void to_session_or_arranger() = 0;
	/// @brief Open the automation view as @p entry says: `AutomationEntry{}` is the CLIP button's arm on the current
	///        clip, `{.from = From::ARRANGEMENT}` the arranger's. The root it opens is whichever is live for the view;
	///        the note-edit session carries held presses and auditions across.
	virtual void to_automation(AutomationEntry entry) = 0;
	/// @brief The instrument clip view, its colours worked out again (the keyboard's KEYBOARD release, the automation
	///        view's CLIP back).
	virtual void to_instrument_clip() = 0;
	/// @brief The keyboard screen on the current clip (KEYBOARD over an instrument clip, or its automation view).
	virtual void to_keyboard() = 0;
	/// @brief Offer a main pad to the menu's shortcuts, as `menuShortcutPadAction` does, press and release alike: the
	///        host decides from the shortcut settings and the menu's tables whether the pad is a shortcut.
	/// @param x The pad's column. @param y The pad's row. @param on True for a press.
	/// @return True when the menu took the pad (opened at its page, showed "coming soon", or swallowed it), so the
	///         view runs nothing of its own for it.
	[[nodiscard]] virtual bool menu_shortcut_pad(uint8_t x, uint8_t y, bool on) = 0;
	/// @brief Move the current clip to the next or previous audio output (`navigateThroughAudioOutputsForAudioClip`).
	/// @param direction The select encoder's signed detents.
	virtual void next_audio_output(int8_t direction) = 0;
	/// @brief Open the current clip's own menu (SELECT without shift), as `openMenu`'s site 5 does; the host tells the
	///        scene when it has opened, which drops the scene's marker.
	virtual void open_clip_menu() = 0;
	/// @brief The SHIFT shortcut overview over the current clip (`renderClipShortcutsOverview`): each main pad the
	///        colour of the menu shortcut it opens here, black where it opens nothing.
	/// @param pads Filled, every pad.
	virtual void clip_shortcut_overview(OverviewPads& pads) = 0;
	/// @brief Open the song saver (`View::buttonAction`'s SAVE arm).
	virtual void open_song_saver() = 0;
	/// @brief Open the song loader (`View::buttonAction`'s LOAD arm).
	virtual void open_song_loader() = 0;
	/// @brief Open the clear-song menu, when it is available here (SHIFT with LOAD).
	virtual void open_clear_song() = 0;
	/// @brief Into @p clip's own view from the session, the host driving the pad transition
	/// (`transitionToViewForClip`):
	///        its row expanding in the rows layout, its pad exploding in the grid; the keyboard or automation view
	///        when the clip was last shown there; an audio clip with no sample straight into its view. @p clip becomes
	///        the song's current clip.
	/// @param clip The clip, or none for the song's current clip (CLIP's arm); nothing happens when there is none or
	///             it lives only in the arrangement.
	virtual void to_clip_view(std::optional<project::ClipAddress> clip) = 0;
	/// @brief From the session to the arranger (`goToArrangementEditor`): the clip view's zoom and scroll kept for the
	///        way back.
	virtual void to_arranger() = 0;
	/// @brief From the session to the arranger with @p clip's instance, just placed at the arranger's column @p x and
	///        row @p y (`SessionEdits::insert_into_arrangement`), held there as the arranger's pressed instance, so
	///        dragging the finger moves it (`SessionView::buttonAction`'s SESSION arm with a clip held).
	/// @param placed Where the insert landed.
	virtual void to_arranger_holding(project::ClipAddress clip, uint8_t x, uint8_t y,
	                                 const ArrangementPlacement& placed) = 0;
	/// @brief The song's own menu over the session or the arranger (SELECT with nothing held, `openMenu`'s site 2 or
	///        3: the Song FX root).
	virtual void open_song_menu() = 0;
	/// @brief From the session to the performance view, opened by KEYBOARD (`performanceViewOpenedByKeyboard`).
	virtual void to_performance() = 0;
	/// @brief From the arranger to the session (`goToSongView`): the clip view's zoom and scroll kept for the way back.
	virtual void to_session() = 0;
	/// @brief From the arranger to the session with @p clip, just moved there, held by the pad (@p x, @p y) as the
	///        rows layout's held clip (`moveClipToSession`'s hand-over).
	virtual void to_session_holding(project::ClipAddress clip, uint8_t x, uint8_t y) = 0;
	/// @brief Into @p clip's view from the arranger's instance at pad (@p x, @p y), the host driving the explode with
	///        the destination's frame (`clip_frames.h`) and the arranger's from the scene; @p instance_start is where
	///        the clip was entered from, kept for the way back.
	virtual void into_clip(project::ClipAddress clip, uint8_t x, uint8_t y, int32_t instance_start) = 0;
	/// @brief The rename scene on @p track's name (its `Output` target), the context built on the host.
	virtual void open_track_name(project::TrackId track) = 0;
	/// @brief The audio input's choice opened on audio track @p track, as MIDI learn on its audition pad opens it.
	virtual void open_audio_input(project::TrackId track) = 0;
	/// @brief The running stem export's cancel offered, as BACK offers it.
	virtual void open_stem_export_cancel() = 0;
};

} // namespace deluge::ui::scenes::bind
