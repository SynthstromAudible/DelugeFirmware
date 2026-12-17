#pragma once

/// @file
/// @brief `FileBrowse` -- what every file browser does with the card's listing, whatever it is browsing for: the
///        listing and its retries, the selection and its window, the folders, and the typed name with its prediction.
///
/// A browser scene owns one and drives it with its inputs; each call that can change what the browser shows answers a
/// `Browsed`, which the scene switches over for what is its own (the sample browser previews the file a move lands on;
/// a song browser asks for its pads). The core never draws, never names a scene and never reaches the app: it lists
/// through the lister port, and that is all.
///
/// The rules are legacy `Browser`'s (`origin/main:src/deluge/gui/ui/browser/browser.cpp`) and `QwertyUI`'s
/// (`origin/main:src/deluge/gui/ui/qwerty_ui.cpp`): how a landed listing picks its entry (`arrivedInNewFolder`,
/// `applyListingSelection`), the select encoder's walk and its window reloads at either end (`selectEncoderAction`,
/// `reloadImpl`), and typing with prediction (`padAction`, `predictExtendedText`). The listing is the whole folder, a
/// value this owns: a request goes to the lister, the scene keeps rendering, `advance()` polls the lister each tick,
/// and `collect()` applies the folder once it lands. Walking, typing and searching work on the held listing and never
/// list again; only a folder change waits.

#include "ui/gfx/oled/icon.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/views/oled/browser.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/oled/text_edit.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::ui::scenes::browser {

/// @brief The longest name the browser's text field holds. Legacy's `std::string` has no ceiling; no name on a FAT card
///        is longer than this.
inline constexpr size_t kMaxEnteredChars = 128;

/// @brief The most rows the list draws: the tallest shipped style's `menu_rows` (`kDelugeStyle64`).
inline constexpr size_t kMaxBrowserRows = 5;

/// @brief How often the scene asks to be woken while a listing is out.
///
/// The lister is polled from `after_render()`, which the shell calls only for scenes that drew this tick
/// (`Shell::tick`'s `after_render` loop). With no input arriving and nothing else asking for a frame, the browser would
/// neither render nor poll, and the listing would land into silence. So while a listing is out `next_timer()` asks the
/// shell to come back at this interval, and `Shell::tick`'s step 8b turns that answer into the repaint that makes the
/// woken tick draw.
///
/// 10 ms is one tick of the shipped UI loop, i.e. "next tick", spelled as a duration because that is
/// what both APIs take.
inline constexpr uint32_t kListingPollMs = 10;

/// @brief How long Select (or SAVE) is held before a browser answers it as a long press (`LONG_PRESS_DURATION`,
///        `gui/ui/ui.h`).
inline constexpr uint32_t kLongPressMs = 400;

/// @brief The label a listed entry shows: a file's name without its extension, a folder's whole name.
std::string_view row_label(std::string_view name, bool is_folder);

/// @brief What a call to `FileBrowse` did that the scene may answer.
enum class BrowseEvent : uint8_t {
	None,      ///< nothing to answer, nothing to repaint
	Repaint,   ///< the browser changed: repaint
	Arrived,   ///< a listing landed and picked its entry (`folderContentsReady`); `direction` is how it came
	Moved,     ///< the select encoder moved the selection (`finishSelectEncoderAction`); `direction` is the move's sign
	Predicted, ///< typing landed the selection on another entry
	ListFailed, ///< a listing other than a reload failed: the browser closes (`Browser::onListingFailed`)
};

/// @brief One answer: the event and, for `Arrived` and `Moved`, its direction (-1, 0 or 1).
struct Browsed {
	BrowseEvent event = BrowseEvent::None;
	int8_t direction = 0;
};

/// @brief The listing, the selection, the folders and the typed name of one file browser.
class FileBrowse {
public:
	/// @brief What a browser lists.
	struct Config {
		bind::FileKinds kinds = bind::FileKinds::XML;
		bool allow_folders_sharing_name_with_file = false;
		bool interpret_note_names = false;
		/// A typed name no entry starts with stays as typed, with no entry selected: a save browser's new name
		/// (legacy's `mayDefaultToBrandNewNameOnEntry`). Otherwise the selected entry's name is put back.
		bool keep_unmatched_text = false;
		bind::NameObserver* observer = nullptr; ///< shown every file each listing reads, or null
		/// The prefix slot names start with (`Browser::filePrefix`, "SONG"): SHIFT on the select encoder steps whole
		/// slots past their letter variations. Empty for a browser with no slots. Must outlive the browse.
		std::string_view slot_prefix{};
		/// The song's instruments listed beside the folder's files (the preset load browser's).
		bind::SongInstruments song_instruments = bind::SongInstruments::NONE;
	};

	/// @brief The lister to list through. Null leaves the browser listing nothing.
	void set_lister(bind::Lister* lister) { lister_ = lister; }

	/// @brief Start a visit, or begin listing anew within one: what is listed, and nothing selected or typed. The
	///        folder held stays until the next lands; `end()` lets it go.
	void begin(const Config& config);
	/// @brief End a visit: a listing still out is dropped, and the folder held is let go.
	void end();

	// --- requests ------------------------------------------------------------------------------

	/// @brief List @p dir and land on @p select, falling back to (and making) @p default_dir when @p dir is missing.
	void open(std::string dir, std::string select, std::string default_dir);
	/// @brief Clear the text and list the folder @p name inside the current one (`goIntoFolderImpl`).
	void into_folder(std::string_view name);
	/// @brief Clear the text and list the folder above, landing on the one left (`goUpOneDirectoryLevel`).
	/// @return False when the current folder is already at the top: nothing is listed.
	[[nodiscard]] bool up_level();
	/// @brief Clear the text and list the folder holding @p path, landing on it (`setFileByFullPath`).
	void by_path(std::string path);

	/// @brief Poll the lister: a folder that landed is held, for `collect()` to apply; a failure is announced. Called
	///        first in every tick's `after_render`.
	void advance();
	/// @brief Apply a folder that landed. Called every tick, from `after_render`, after `advance()`.
	[[nodiscard]] Browsed collect();

	// --- input ---------------------------------------------------------------------------------

	/// @brief The select encoder's turn (`Browser::selectEncoderAction`): one entry per detent, or with @p shift on a
	///        slot name (`Config::slot_prefix`) one whole slot, past its letter variations.
	[[nodiscard]] Browsed step(int32_t offset, bool shift = false);
	/// @brief A typed character (`QwertyUI::padAction`'s normal keys).
	[[nodiscard]] Browsed type_char(char c);
	/// @brief The backspace key (`QwertyUI::processBackspace`).
	[[nodiscard]] Browsed backspace();
	/// @brief The horizontal encoder's walk of the text cursor (`QwertyUI::horizontalEncoderAction`).
	/// @return Whether the cursor moved.
	bool cursor_turn(int32_t delta);
	/// @brief The selected file was deleted from the card: drop it and select its neighbour (`currentFileDeleted`).
	/// @return Whether @p path was the selected file.
	bool selected_file_deleted(std::string_view path);

	// --- state ---------------------------------------------------------------------------------

	/// @brief How many rows the browser shows: the window the selection is kept inside.
	void set_visible_rows(int32_t rows) { visible_rows_ = rows; }
	[[nodiscard]] int32_t visible_rows() const { return visible_rows_; }

	/// @return Whether a listing is out, or landed and not yet applied: the browser may not be driven meanwhile.
	[[nodiscard]] bool busy() const { return waiting_ || landing_.has_value(); }
	/// @return Whether a listing is out: the panel must keep ticking until it lands.
	[[nodiscard]] bool waiting() const { return waiting_; }
	/// @return Whether a listing has landed for `collect()` to apply.
	[[nodiscard]] bool has_result() const { return landing_.has_value(); }
	/// @return Whether a folder has landed this visit: until one has, the browser has nothing of its own to show. A
	/// browser
	///        with no lister lists nothing, and shows its empty list at once.
	[[nodiscard]] bool shown() const { return shown_ || lister_ == nullptr; }
	/// @return The folder held, which a scene may hand on to a port that reads the browser's list.
	[[nodiscard]] bind::FolderListing& listing() { return listing_; }

	[[nodiscard]] std::string_view entered_text() const { return entered_; }
	/// @brief Replace the text with @p s, truncated at `kMaxEnteredChars`.
	void set_entered_text(std::string_view s);
	/// @brief Select no entry, keeping the text: a name of a file that is not there yet.
	void select_none() {
		file_index_ = -1;
		scroll_ = 0;
	}
	/// @brief The text and its cursor as the text field draws them; a scene may move the cursor (a revealed keyboard
	///        starts it at 0).
	[[nodiscard]] deluge::ui::widgets::oled::TextEditState& edit() { return edit_; }
	[[nodiscard]] const deluge::ui::widgets::oled::TextEditState& edit() const { return edit_; }

	[[nodiscard]] int32_t file_index() const { return file_index_; }
	[[nodiscard]] int32_t scroll() const { return scroll_; }
	[[nodiscard]] std::string_view current_dir() const;
	[[nodiscard]] std::optional<bind::ListingEntry> entry_at(int32_t index) const;
	[[nodiscard]] std::optional<bind::ListingEntry> selected() const { return entry_at(file_index_); }
	[[nodiscard]] int32_t entry_count() const;
	[[nodiscard]] bind::SearchHit search(std::string_view name) const;
	[[nodiscard]] int32_t search_index(std::string_view name) const;
	/// @return The selected entry's path from the card's root (`getCurrentFilePath`), or empty with none selected.
	[[nodiscard]] std::string selected_path() const;

	/// @brief What the list shows (`Browser::renderOLED`): the title, then the rows from the scroll position, or the
	///        one row of a name typed that matches no entry. A name too wide for its row side-scrolls while the cursor
	///        is at its start.
	/// @param style The panel's style: its `menu_rows` is how many rows are shown.
	/// @param width The panel's width.
	/// @param rows Storage for the rows; the result's rows point into it and into the listing.
	/// @param title The screen's title. @param icon A file row's icon. @param icon_pt2 A second icon, or null.
	[[nodiscard]] views::oled::BrowserList present_rows(const widgets::core::Style& style, int32_t width,
	                                                    std::span<views::oled::BrowserRow> rows, std::string_view title,
	                                                    const gfx::oled::Icon* icon,
	                                                    const gfx::oled::Icon* icon_pt2) const;

private:
	/// What a landed listing answers `collect()` with: its step, and its error or the name it lands on.
	struct Landing {
		bind::ListingStep step = bind::ListingStep::OPEN;
		std::optional<int16_t> error;
		std::string entered_text;
	};

	[[nodiscard]] bind::ListingSpec make_request(bind::ListingStep step) const;
	void file_request(bind::ListingSpec req);
	[[nodiscard]] Browsed apply(const Landing& out);
	void clamp(bool allow_no_file_selection = true);
	void clear_text();
	void set_entered_text_from_current_filename();
	/// @return Whether an entry starts with the text left of the cursor, and whether the selection moved to it.
	[[nodiscard]] std::pair<bool, bool> search_for_entered_text();
	[[nodiscard]] Browsed run_search_after_typing(int32_t revert_cursor_to);
	/// @brief A typed name no entry starts with: kept with no selection, or undone (`Config::keep_unmatched_text`).
	void undo_unmatched(int32_t revert_cursor_to);
	[[nodiscard]] Browsed finish_select(int32_t new_index, int32_t offset);

	bind::Lister* lister_ = nullptr;
	Config config_{};
	bind::FolderListing listing_;
	/// A listing is out, of this step.
	bool waiting_ = false;
	bind::ListingStep waiting_step_ = bind::ListingStep::OPEN;
	std::optional<Landing> landing_;
	bool shown_ = false;
	std::string select_after_listing_;
	std::string entered_;
	deluge::ui::widgets::oled::TextEditState edit_{};
	int32_t file_index_ = -1;
	int32_t scroll_ = 0;
	int32_t visible_rows_ = 3;
};

} // namespace deluge::ui::scenes::browser
