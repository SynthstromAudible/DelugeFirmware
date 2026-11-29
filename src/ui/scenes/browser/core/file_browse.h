#pragma once

/// @file
/// @brief `FileBrowse` -- what every file browser does with the card's listing, whatever it is browsing for: the
///        listing and its retries, the selection and its window, the folders, and the typed name with its prediction.
///
/// A browser scene owns one and drives it with its inputs; each call that can change what the browser shows answers a
/// `Browsed`, which the scene switches over for what is its own (the sample browser previews the file a move lands on;
/// a song browser asks for its pads). The core never draws, never names a scene and never reaches the app: it lists
/// through the catalogue port, and that is all.
///
/// The rules are legacy `Browser`'s (`gui/ui/browser/browser.cpp`) and `QwertyUI`'s (`gui/ui/qwerty_ui.cpp`): how a
/// landed listing picks its entry (`arrivedInNewFolder`, `applyListingSelection`), the select encoder's walk and its
/// window reloads at either end (`selectEncoderAction`, `reloadImpl`), and typing with prediction (`padAction`,
/// `predictExtendedText`). The listing itself is asynchronous (`browser::Listing`): a request goes out, the scene
/// keeps rendering, and `collect()` in `after_render` applies the result when it lands.
///
/// @warning **A `FileBrowse` must be a member of a long-lived scene.** Its `Listing` holds `this` while a listing is in
///          flight (see `browser::Listing`).

#include "ui/scenes/bind/ports/catalogue.h"
#include "ui/scenes/browser/listing.h"
#include "ui/views/oled/browser.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/oled/text_edit.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace deluge::ui::scenes::browser {

/// @brief The longest name the browser's text field holds. Legacy's `std::string` has no ceiling; no name on a FAT card
///        is longer than this.
inline constexpr size_t kMaxEnteredChars = 128;

/// @brief The most rows the list draws: the tallest shipped style's `menu_rows` (`kDelugeStyle64`).
inline constexpr size_t kMaxBrowserRows = 5;

/// @brief How often the scene asks to be woken while a listing is outstanding.
///
/// **This is what keeps the seam from jamming, and it is not decoration.** `Listing` must be polled
/// every tick (`listing.h`'s `@warning`: an uncollected `Ready` refuses every later request), and
/// the only hook that can file an `Action` is `after_render()` -- which the shell calls only for
/// scenes that actually *drew* this tick (`Shell::tick`'s `after_render` loop). With no input arriving and
/// nothing else asking for a frame, the browser would neither render nor poll, and the listing would
/// land into silence. So while a request is in flight or waiting to be retried, `next_timer()` asks
/// the shell to come back at this interval, and `Shell::tick`'s step 8b turns that answer into the
/// repaint that makes the woken tick draw. `render_oled` arms the panel's own gate at the same
/// interval as well, so a reader of this scene sees the poll where the listing is drawn.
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

	/// @brief The catalogue to list through. Null leaves the browser listing nothing.
	void set_catalogue(bind::Catalogue* catalogue);
	/// @brief The listing's dispatcher, for specs that defer it.
	void set_dispatch(Listing::Dispatch dispatch) { listing_.set_dispatch(dispatch); }

	/// @brief Start a visit: what is listed, and nothing selected or typed.
	void begin(const Config& config);
	/// @brief End a visit: collect anything landed (it holds the catalogue's claim) and forget what is queued.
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

	/// @brief Apply a landed listing, or retry a refused request. Called every tick, from `after_render`.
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

	/// @return Whether a listing is out, landed uncollected, or queued: the browser may not be driven meanwhile.
	[[nodiscard]] bool busy() const { return listing_.in_flight() || listing_.has_result() || pending_.has_value(); }
	/// @return Whether a listing is out or queued: the panel must keep ticking until it lands.
	[[nodiscard]] bool awaiting_listing() const { return listing_.in_flight() || pending_.has_value(); }
	[[nodiscard]] bool listing_in_flight() const { return listing_.in_flight(); }
	/// @return Whether a listing has landed for `collect()` to apply.
	[[nodiscard]] bool has_result() const { return listing_.has_result(); }
	/// @return Whether a refused request is waiting for `collect()` to retry it.
	[[nodiscard]] bool retry_due() const { return pending_.has_value() && !listing_.in_flight(); }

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
	[[nodiscard]] std::optional<bind::CatalogueEntry> entry_at(int32_t index) const;
	[[nodiscard]] std::optional<bind::CatalogueEntry> selected() const { return entry_at(file_index_); }
	[[nodiscard]] int32_t entry_count() const;
	[[nodiscard]] bind::SearchHit search(std::string_view name);
	[[nodiscard]] int32_t search_index(std::string_view name);
	[[nodiscard]] bool culled_before() const;
	[[nodiscard]] bool culled_after() const;
	/// @return The selected entry's path from the card's root (`getCurrentFilePath`), or empty with none selected.
	[[nodiscard]] std::string selected_path() const;

	/// @brief What the list shows (`Browser::renderOLED`): the title, then the rows from the scroll position, or the
	///        one row of a name typed that matches no entry. A name too wide for its row side-scrolls while the cursor
	///        is at its start.
	/// @param style The panel's style: its `menu_rows` is how many rows are shown.
	/// @param width The panel's width.
	/// @param rows Storage for the rows; the result's rows point into it and into the catalogue.
	/// @param title The screen's title. @param icon A file row's icon. @param icon_pt2 A second icon, or null.
	[[nodiscard]] views::oled::BrowserList present_rows(const widgets::core::Style& style, int32_t width,
	                                                    std::span<views::oled::BrowserRow> rows, std::string_view title,
	                                                    const gfx::oled::Icon* icon,
	                                                    const gfx::oled::Icon* icon_pt2) const;

private:
	enum class SearchOutcome : uint8_t { Found, NotFound, NeedsRead };

	[[nodiscard]] bind::ListingSpec make_request(bind::ListingStep step) const;
	void file_request(bind::ListingSpec req);
	[[nodiscard]] Browsed apply(const ListingResult& out);
	void clamp(bool allow_no_file_selection = true);
	void clear_text();
	void set_entered_text_from_current_filename();
	[[nodiscard]] std::pair<SearchOutcome, bool> search_for_entered_text();
	[[nodiscard]] Browsed run_search_after_typing(int32_t revert_cursor_to);
	/// @brief A typed name no entry starts with: kept with no selection, or undone (`Config::keep_unmatched_text`).
	void undo_unmatched(int32_t revert_cursor_to);
	[[nodiscard]] Browsed finish_select(int32_t new_index, int32_t offset);
	void request_reload(bool from_end, bind::SearchFrom direction, int32_t offset);

	bind::Catalogue* catalogue_ = nullptr;
	Config config_{};
	Listing listing_;
	std::optional<bind::ListingSpec> pending_;
	std::string select_after_listing_;
	bool reload_from_end_ = false;
	bind::SearchFrom reload_direction_ = bind::SearchFrom::RIGHT;
	int32_t reload_offset_ = 0;
	bool searching_ = false;
	int32_t search_revert_cursor_ = 0;
	std::string entered_;
	deluge::ui::widgets::oled::TextEditState edit_{};
	int32_t file_index_ = -1;
	int32_t scroll_ = 0;
	int32_t visible_rows_ = 3;
};

} // namespace deluge::ui::scenes::browser
