#pragma once

/// @file
/// @brief `PatternLoader` -- reading a pattern file into the current clip for the pattern load browser: a preview while
///        the browser is up, or a paste that lands after it closes, and the undo actions around them.
///
/// A visit opens one `PATTERN_PASTE` action. A paste (not a preview) first reverts the paste before it, so the newest
/// is the one kept, except without scaling, where pastes pile up. A scroll without overwriting reverts the last paste;
/// without scaling it clears the clip view's pattern. Undoing the visit reverts everything since it opened.
///
/// The read runs on the instrument-load job, staged through the card's byte channel. The newest request replaces one
/// still out. A preview is dropped when the browser closes; a paste is not.

#include "definitions_cxx.hpp"
#include "runtime/app_loop.h"
#include "storage/storage_manager.h"

#include <cstdint>
#include <optional>
#include <string>

namespace deluge::gui {

/// @brief How a pattern is pasted: chosen as the browser opens, by what is held with LOAD.
enum class PatternPasteMode : uint8_t {
	Plain,       ///< over the clip's notes, scaled to the clip
	NoOverwrite, ///< added to the clip's notes (CROSS SCREEN held)
	NoScaling,   ///< in the file's own scale (SCALE held)
};

/// @brief One pattern read: the file, and what to do with it once it lands.
struct PatternRead {
	std::string path;
	bool preview_only = false; ///< a PLAY preview, dropped if the browser closes first
};

class PatternLoader {
public:
	/// @brief Open a visit: a preview still out from the last one dropped, a `PATTERN_PASTE` action, and the mode's
	///        clear of the clip view's pattern.
	/// @param mode How the visit pastes. @param selectedDrumOnly A kit clip's selected drum alone, not the whole kit.
	void begin(PatternPasteMode mode, bool selectedDrumOnly);

	/// @brief Ask for @p read. A paste first reverts the previous paste action, unless the mode is NoScaling; the
	///        newest request replaces one still out.
	void request(PatternRead read);

	/// @brief The selection moved: NoScaling clears the clip view's pattern; NoOverwrite reverts the last paste and
	///        opens a fresh action.
	void scrolled();

	/// @brief Revert every change since begin().
	void undoAll();

	/// @brief Drop a preview still out; a paste stays.
	void dropPreview();

	/// @brief Advance the read in flight, if there is one, and ask for the job's next run while it waits.
	void routine();

	/// @return Whether a read is in flight.
	[[nodiscard]] bool inFlight() const { return active_.has_value(); }

	/// @return Whether the channel holds the active read's buffer: the moment a newer request or a drop lands on a read
	///         the channel cannot cancel.
	[[nodiscard]] bool readIssued() const { return active_.has_value() && staging_.issued; }

	/// @return How the visit pastes.
	[[nodiscard]] PatternPasteMode mode() const { return mode_; }

	/// @brief Told how each read ended: `Error::NONE` once it is in the clip, its error otherwise. A dropped or
	///        replaced read tells it nothing.
	void (*onEnded)(Error error, bool previewOnly) = nullptr;

	/// @brief The job routine() runs on, woken by `DELUGE_WAKE_STORAGE`: the instrument load's, shared with the preset
	///        browser's loads.
	deluge::runtime::JobId jobId{deluge::runtime::kNoJob};

private:
	/// @brief Stop the active read and free its staging.
	void dropRead();

	PatternPasteMode mode_ = PatternPasteMode::Plain;
	bool selectedDrumOnly_ = false;

	/// One read in flight, with the paste's settings as they were when it was asked for.
	struct Active {
		PatternRead read;
		bool overwriteExisting;
		bool noScaling;
		bool selectedDrumOnly;
	};
	/// The read @ref routine is advancing.
	std::optional<Active> active_;
	/// How long the read may go without the byte channel finishing anything before it gives up, in µs: 18 s, the same
	/// allowance as the preset loads that share its job.
	static constexpr uint64_t kStagingStallUs = 18'000'000;
	/// The active read's bytes.
	StorageManager::StagingState staging_{.stallBound = deluge::io::StallBound{kStagingStallUs}};
};

extern PatternLoader patternLoader;

} // namespace deluge::gui
