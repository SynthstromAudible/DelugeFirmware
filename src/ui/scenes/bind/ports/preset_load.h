#pragma once

/// @file
/// @brief Loading a preset into what the browser was opened on: an instrument (and the clip it plays), or a kit row's
///        sound. What the load browser asks of the loader, and what it reads back. The opener binds the loader to what
///        it loads into before the browser opens.
///
/// Every move of the browser's selection loads the preset it lands on, latest wins, and leaving puts back what the
/// visit started from. The loader shows a load's error itself, as it ends; the browser takes the outcome to know
/// whether to close.

#include "ui/scenes/bind/ports/lister.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief Which browser a visit is: the type it loads, or a synth into a kit row.
enum class PresetLoadRow : uint8_t { Synth, Kit, MidiPreset, SynthToKitRow, Count };

/// @brief The types the browser's SYNTH, KIT, MIDI and CV buttons switch to.
enum class PresetType : uint8_t { Synth, Kit, Midi, Cv };

/// @brief Where a visit lands on opening a type.
struct PresetOpening {
	std::string dir;         ///< the folder to list
	std::string search_name; ///< the file to land on, with its extension; empty for the folder's first entry
	std::string entered;     ///< the entered text
};

/// @brief The entry a load is asked for, as the browser holds it when it asks.
/// @brief The selected entry a load is asked for, as the browser's listing holds it.
struct LoadEntry {
	std::string name;          ///< the file's name with its extension, or the folder's
	bool folder = false;       ///< whether it is a folder
	bool maybe_on_card = true; ///< false only for a song instrument never saved
	uint64_t instrument = 0;   ///< the song instrument behind it, as the lister names it; 0 for none
};

struct LoadTarget {
	std::optional<LoadEntry> entry; ///< the selected entry; none for no selection
	std::string name;               ///< the entered text: the loaded instrument's (or sound's) name
	std::string dir;                ///< the folder listed
	int8_t direction = 0;           ///< the move that landed on it, for the load's animation
};

/// @brief What ended.
enum class LoadEnd : uint8_t {
	Loaded,    ///< a scroll-load
	Committed, ///< Select's load: the browser closes unless it failed
	Cloned,    ///< CLONE's load: the browser closes unless it failed
};

/// @brief A load's end. The loader has shown its error already.
struct PresetLoadOutcome {
	LoadEnd end = LoadEnd::Loaded;
	std::optional<int16_t> error; ///< as a notice error code; none when it landed
};

/// @brief One pad of the clip's sidebar, as the clip's view lights it.
struct SidebarPad {
	uint8_t r = 0;
	uint8_t g = 0;
	uint8_t b = 0;
};
/// @brief The clip's sidebar: eight rows from the bottom, the mute column then the audition column.
using ClipSidebar = std::array<std::array<SidebarPad, 2>, 8>;

/// @brief The preset loader, bound to what it loads into.
class PresetLoad {
public:
	virtual ~PresetLoad() = default;

	/// @return Which browser the visit is.
	[[nodiscard]] virtual PresetLoadRow row() const = 0;
	/// @brief The visit begins: what it starts from is remembered, the undo history cleared.
	virtual void begin() = 0;
	/// @return Where the visit lands on opening @p type.
	[[nodiscard]] virtual PresetOpening opening(PresetType type) const = 0;
	/// @brief A listing of the visit's folder landed, with an entry selected or none.
	virtual void arrived(bool has_selection) = 0;
	/// @brief The browser's folder listing, which the loader searches for a taken name and in which it forgets an
	///        instrument a swap took out of the song; null as the browser closes. It outlives the visit.
	virtual void show_listing(FolderListing* listing) = 0;

	/// @return Whether the visit may switch to @p type: not to its own, and to or from a kit only while the clip and
	///         the instrument are empty.
	[[nodiscard]] virtual bool can_change_type(PresetType type) const = 0;
	/// @brief The visit loads @p type (a synth, kit or MIDI preset) from here on.
	virtual void set_type(PresetType type) = 0;
	/// @brief Change the instrument to a CV one now; off a clip view a popup says so.
	/// @return Whether it changed: the browser then closes.
	virtual bool change_to_cv() = 0;

	/// @brief Load @p target, replacing any scroll-load still out. @return The load's ticket, for cancel().
	virtual uint32_t scroll_load(const LoadTarget& target) = 0;
	/// @brief Load @p target for good: a scroll-load of it still out is kept, not restarted.
	virtual void commit(const LoadTarget& target) = 0;
	/// @brief Load a copy of @p target under the next name its folder does not hold.
	virtual void clone(const LoadTarget& target) = 0;
	/// @brief Drop the load @p ticket names, and any older scroll-load queued to replace it.
	/// @return Whether a load still out was dropped.
	virtual bool cancel(uint32_t ticket) = 0;
	/// @brief Drop every load of the browser's still out; whatever last landed stays.
	virtual void cancel_loads() = 0;
	/// @brief Put back what the visit started from, the browser at @p at.
	virtual void revert(const LoadTarget& at) = 0;
	/// @brief The browser closes: what the visit landed stands, one undo step (none when it landed nothing). After a
	///        revert, nothing is left to close.
	virtual void end() = 0;

	/// @return Whether a load of the browser's is in flight or queued.
	[[nodiscard]] virtual bool in_flight() const = 0;
	/// @return Whether a commit or clone is in flight: the browser takes no input until it ends.
	[[nodiscard]] virtual bool commit_in_flight() const = 0;
	/// @return The last load's end, once, or nothing while it runs or when none ended since the last take.
	[[nodiscard]] virtual std::optional<PresetLoadOutcome> take_outcome() = 0;
	/// @return The error the last load left, which an audition press shows instead of auditioning; none for none.
	[[nodiscard]] virtual std::optional<int16_t> current_error() const = 0;

	/// @return Whether a UI mode is set beneath, as an audition pad held sets one: the browser's keys, encoders and
	///         exits wait until it ends.
	[[nodiscard]] virtual bool ui_mode_set() const = 0;
	/// @return Whether the view beneath shows a clip's audition pads: they stay the clip's, and the encoder is.
	[[nodiscard]] virtual bool root_shows_audition() const = 0;
	/// @brief A press (@p velocity above 0) or release on the audition column's row @p y, for the clip's view.
	virtual void audition(uint8_t y, int32_t velocity) = 0;
	/// @brief The vertical encoder, for the clip's view.
	virtual void vertical(int32_t offset) = 0;
	/// @return The clip's sidebar, which the browser draws over a view whose own sidebar is another (the keyboard's
	///         layout pads); none over a view that draws the clip's itself.
	[[nodiscard]] virtual std::optional<ClipSidebar> clip_sidebar() = 0;
};

} // namespace deluge::ui::scenes::bind
