#pragma once

/// @file
/// @brief `PresetLoadSession` -- what one visit to the preset load browser changes, and how each of its loads lands.
///
/// The browser is opened for an instrument (and the clip it plays, none from the arranger or session), or for one
/// kit row's sound. Each load it asks for replaces what the last one left: on the clip alone while another clip
/// shares the instrument, or the whole instrument where it may. The session remembers the instrument the visit
/// started from, so leaving puts it back. `InstrumentLoad` calls the session's decide and swaps; the browser binds
/// the session as it opens and asks it where to land, what may change type, and to revert.

#include "base/error.h"

#include "definitions_cxx.hpp"
#include "model/edits/preview_scope.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/track_edits.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "storage/browse/walks/preset_navigation.h"
#include "storage/load/instrument_load.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"

import std.compat;

class NoteRow;

namespace deluge::storage::load {

/// @brief Where a visit lands on opening a type: the folder listed, the file selected and the text entered.
struct PresetOpening {
	std::string dir;         ///< The folder to list.
	std::string search_name; ///< The file to land on, with its extension; empty to land on the first entry.
	std::string entered;     ///< The entered text.
};

/// @brief What the session asks of the browser's listing.
struct PresetLoadHooks {
	/// Whether the listing holds an entry named @p name, bare or with its extension: a clone's name must be free.
	bool (*nameListed)(std::string_view name) = nullptr;
	/// The listing forgets @p instrument, which a swap took out of the song.
	void (*instrumentGone)(const Instrument* instrument) = nullptr;
	/// The path a revert reads the original preset from: of type @p type, named @p name in @p dir.
	std::string (*revertPath)(OutputType type, const std::string& dir, const std::string& name) = nullptr;
};

class PresetLoadSession {
public:
	/// @brief Bind a visit for loading @p type over @p instrument, played by @p clip (null from the arranger or
	///        session).
	void bindInstrument(OutputType type, Instrument* instrument, InstrumentClip* clip);
	/// @brief Bind a visit for loading a synth into the kit row @p row of @p kit, played by @p clip; @p drum is the
	///        row's sound, or null for a row without one. The visit keeps the row's address.
	void bindSynthToKitRow(Instrument* kit, InstrumentClip* clip, SoundDrum* drum, const NoteRow& row);
	/// @brief The visit begins: remember what it started from, open its preview, the one undo step its replaces record
	///        into, and back up the clip's preset slot, which no load stores between steps. A visit is always bound to
	///        an instrument first.
	/// @param from_song_view Whether the root view the visit was opened over is the song view, where a preset change
	///        replaces the whole instrument; the visit's loads and its revert use it.
	void begin(bool from_song_view);
	/// @return The visit's serial: its replaces' undo step holds the run its preview's (`edits::PreviewScope::run`).
	[[nodiscard]] uint32_t visit() const noexcept { return preview_.run().scope; }
	/// @brief The visit ends on what it landed: its preview commits (one step, or nothing with nothing landed).
	void commit();
	/// @brief Bind the browser's listing hooks.
	void setHooks(const PresetLoadHooks& hooks) { hooks_ = hooks; }

	[[nodiscard]] OutputType outputType() const { return outputType_; }
	void setOutputType(OutputType type) { outputType_ = type; }
	[[nodiscard]] bool synthToKitRow() const { return loadingSynthToKitRow_; }
	[[nodiscard]] InstrumentClip* clip() const { return clip_; }
	[[nodiscard]] Instrument* instrument() const { return instrumentToReplace_; }

	/// @brief Where a visit lands on opening @p type: the instrument's own preset for its own type; the clip's
	///        backed-up preset for another (a kit row's sound for a kit row); otherwise the type's default folder.
	[[nodiscard]] PresetOpening opening(OutputType type) const;

	/// @brief Whether the visit may change to @p type: to or from a kit, the clip and the instrument must be empty.
	[[nodiscard]] bool canChangeType(OutputType type) const;

	/// @brief Change the instrument to a CV one now. Off a clip view, a popup says so.
	/// @param clip_screen Whether the root view shows the clip's pads, and so the new instrument at once.
	/// @return Whether it changed: the browser then closes.
	bool changeToCv(bool clip_screen);

	/// @brief Put back the instrument the visit started from, if the visit changed it: by undoing the visit's step
	///        while it is the newest (its redo dropped; a refused undo leaves the visit standing as its step), else
	///        from the song, from hibernation, a MIDI or CV one re-made on its channel, or read off the card. A clip
	///        the visit moved off an instrument it shared goes back onto it, though a later load replaced the whole
	///        instrument after.
	void revert();

	[[nodiscard]] Error currentError() const { return currentError_; }
	void setCurrentError(Error error) { currentError_ = error; }

	/// @brief The card-free prologue of a load: nothing to load, reuse an existing or hibernating instrument, or read
	///        the preset (with a clone's name found).
	InstrumentLoadDecision decide(const InstrumentLoadRequest& request);
	/// @brief Swap @p newInstrument in for the visit's instrument, in one pass, as @p decision says.
	Error swapInstrument(const InstrumentLoadRequest& request, const InstrumentLoadDecision& decision,
	                     Instrument* newInstrument);
	/// @brief [interaction] Opens the visit's preview ahead of begin(), which then keeps it: for a gesture whose edit
	///        is the visit's first (a kit row made for the browser's sound), so the edit is in the visit's step.
	void open_visit();
	/// @return The step the visit's edits open, or join while it is the newest.
	[[nodiscard]] deluge::edits::StepOpening visit_step() const noexcept { return preview_.step(); }
	/// @brief Replace the kit row's drum with @p newDrum, an edit in the visit's step: every row of the kit's clips on
	///        the replaced kit row follows it, and the replaced drum hibernates until the visit closes.
	/// @return Error::NONE, FILE_CORRUPTED when the new drum has no param manager, or the edit's error.
	Error swapKitRow(const InstrumentLoadRequest& request, SoundDrum* newDrum);
	/// @brief Put @p initialInstrument back on the clip, as @p target says.
	void swapRevert(const RevertTarget& target, Instrument* initialInstrument);

private:
	/// @return Where the visit's clip is listed: its list (arrangement-only or not) and place, or nothing with no clip.
	[[nodiscard]] std::optional<deluge::edits::ClipPlace> clipPlace() const;
	/// @brief Follow the visit's clip to the clip now at @p place, when a kit replace or its undo swapped it for
	///        another (the copy, or the original back) in that place.
	void followClip(const std::optional<deluge::edits::ClipPlace>& place);
	/// @brief Cancel the visit's preview: its step undone while it is the newest, its redo dropped, the redo history
	///        before the visit back.
	/// @return Whether the step was the newest (undone, or standing where its undo was refused); false leaves the
	///         instrument to be put back as it was found.
	bool cancelVisit();
	/// @brief The kit row's drum is the one its row plays now.
	void followRowDrum();
	/// @return The next variation of @p oldName no listed entry has: `NAME 2`, or one past its number.
	[[nodiscard]] std::string unusedVariation(const std::string& oldName) const;

	PresetLoadHooks hooks_{};
	OutputType outputType_ = OutputType::SYNTH;
	InstrumentClip* clip_{};            ///< Null from the arranger or session.
	Instrument* instrumentToReplace_{}; ///< What the last load left: the next one replaces it.
	bool loadingSynthToKitRow_{};
	bool fromSongView_{}; ///< The visit was opened over the song view (begin()).
	SoundDrum* soundDrumToReplace_{};
	std::optional<deluge::project::NoteRowAddress> row_; ///< The kit row loaded into, by address.
	Error currentError_ = Error::NONE;
	int16_t initialChannel_{};
	int8_t initialChannelSuffix_{};
	OutputType initialOutputType_ = OutputType::SYNTH;
	std::string initialName_;
	std::string initialDirPath_;
	bool changedInstrumentForClip_{};
	bool replacedWholeInstrument_{};
	bool swappedKitRow_{};                            ///< The visit put a new drum on its kit row.
	bool visitOpened_{};                              ///< open_visit() opened the preview for the next begin().
	deluge::edits::PreviewScope preview_;             ///< The visit's preview (begin()).
	std::optional<deluge::project::TrackId> track_{}; ///< The track the visit started on, while it had one.
};

extern PresetLoadSession presetLoadSession;

} // namespace deluge::storage::load
