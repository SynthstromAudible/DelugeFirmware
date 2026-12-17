#include "ui/scenes/browser/core/file_browse.h"

#include "base/notify/notice_queue.h"
#include "ui/gfx/oled/font.h"
#include "ui/gfx/oled/icon.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/views/oled/browser.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/oled/text.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::ui::scenes::browser {

static_assert(widgets::core::kDelugeStyle48.menu_rows <= static_cast<int32_t>(kMaxBrowserRows)
                  && widgets::core::kDelugeStyle64.menu_rows <= static_cast<int32_t>(kMaxBrowserRows),
              "the list's storage holds every shipped style's rows");

namespace {

// `src/ui/scenes` may not include `util/` (`scripts/layers.toml`'s `scenes-includes-outside`), so the few string
// helpers legacy's browser borrows from it are spelled out here.

/// @brief `charCaseEqual` (`util/functions.cpp`): equal ignoring ASCII letter case.
[[nodiscard]] constexpr bool char_case_equal(char a, char b) noexcept {
	const char la = (a >= 'A' && a <= 'Z') ? static_cast<char>(a + 32) : a;
	const char lb = (b >= 'A' && b <= 'Z') ? static_cast<char>(b + 32) : b;
	return la == lb;
}

[[nodiscard]] constexpr bool is_ascii_letter(char c) noexcept {
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/// @return Whether @p a and @p b are both at least @p n long and match over their first @p n, ignoring case
///         (`memcasecmp` == 0).
[[nodiscard]] constexpr bool case_prefix_equal(std::string_view a, std::string_view b, size_t n) noexcept {
	return a.size() >= n && b.size() >= n && std::ranges::equal(a.substr(0, n), b.substr(0, n), char_case_equal);
}

/// @return The way a listing came into its folder: 1 into a folder, -1 up one, 0 otherwise.
[[nodiscard]] constexpr int8_t entry_direction(bind::ListingStep step) noexcept {
	switch (step) {
	case bind::ListingStep::INTO_FOLDER:
		return 1;
	case bind::ListingStep::UP_LEVEL:
		return -1;
	default:
		return 0;
	}
}

/// @brief `Browser::nameAfterPrefix` then `Browser::getSlot`: the slot number @p name carries after @p prefix (its
///        zero padding skipped, at most three digits, then at most one letter), or nothing when it carries none.
[[nodiscard]] std::optional<int32_t> slot_number(std::string_view name, std::string_view prefix) noexcept {
	if (prefix.empty() || !case_prefix_equal(name, prefix, prefix.size())) {
		return std::nullopt;
	}
	std::string_view rest = name.substr(prefix.size());
	while (rest.size() > 1 && rest[0] == '0' && rest[1] >= '0' && rest[1] <= '9') {
		rest.remove_prefix(1);
	}
	size_t digits = 0;
	if (!rest.empty() && rest[0] == '0') {
		digits = 1; // a leading 0 is the whole number
	}
	else {
		while (digits < rest.size() && digits < 3 && rest[digits] >= '0' && rest[digits] <= '9') {
			++digits;
		}
	}
	if (digits == 0) {
		return std::nullopt;
	}
	const std::string_view tail = rest.substr(digits);
	if (!tail.empty() && !(tail.size() == 1 && is_ascii_letter(tail[0]))) {
		return std::nullopt;
	}
	int32_t number = 0;
	for (const char c : rest.substr(0, digits)) {
		number = number * 10 + (c - '0');
	}
	return number;
}

/// @return -1, 0 or 1: the sign of @p n.
[[nodiscard]] constexpr int8_t sign_of(int32_t n) noexcept {
	return static_cast<int8_t>((n > 0) - (n < 0));
}

constexpr Browsed kRepaint{.event = BrowseEvent::Repaint};

} // namespace

std::string_view row_label(std::string_view name, bool is_folder) {
	if (is_folder) {
		return name;
	}
	const size_t dot = name.rfind('.');
	return dot == std::string_view::npos ? name : name.substr(0, dot);
}

void FileBrowse::begin(const Config& config) {
	config_ = config;
	entered_.clear();
	file_index_ = -1;
	scroll_ = 0;
	edit_ = deluge::ui::widgets::oled::TextEditState{};
	// The listing is the visit's, let go by `end()`: a browser that begins again mid-visit (a preset type switch) keeps
	// the folder it is in drawn until the next lands.
	select_after_listing_.clear();
}

void FileBrowse::end() {
	// A listing still out is no longer wanted: the lister forgets it, and the busy indicator goes with it.
	if (waiting_) {
		if (lister_ != nullptr) {
			lister_->drop();
		}
		base::notify::notice_kind(base::notify::Notice::Kind::ClearWorking);
	}
	waiting_ = false;
	landing_.reset();
	// `Browser::close()` empties the list and keeps the folder it was in.
	listing_.clear();
	shown_ = false;
	select_after_listing_.clear();
}

// ---------------------------------------------------------------------------------------------
// Listings

bind::ListingSpec FileBrowse::make_request(bind::ListingStep step) const {
	bind::ListingSpec req;
	req.step = step;
	req.kinds = config_.kinds;
	req.allow_folders = true; // `Browser::arrivedInNewFolder` passes `allowFolders = true`
	req.allow_folders_sharing_name_with_file = config_.allow_folders_sharing_name_with_file;
	req.interpret_note_names = config_.interpret_note_names;
	req.observer = config_.observer;
	req.song_instruments = config_.song_instruments;
	return req;
}

void FileBrowse::open(std::string dir, std::string select, std::string default_dir) {
	bind::ListingSpec req = make_request(bind::ListingStep::OPEN);
	// Only the opening listing has a default folder to fall back to and create, as main's `opened()`: entering,
	// leaving and reloading a folder that has gone is the card's error.
	req.default_dir = std::move(default_dir);
	req.path = std::move(dir);
	req.start_at = select;
	select_after_listing_ = std::move(select);
	file_request(std::move(req));
}

void FileBrowse::clear_text() {
	entered_.clear();
	edit_ = deluge::ui::widgets::oled::TextEditState{};
}

void FileBrowse::into_folder(std::string_view name) {
	// `Browser::goIntoFolderImpl` clears the entered text before it lists.
	clear_text();
	bind::ListingSpec req = make_request(bind::ListingStep::INTO_FOLDER);
	req.path = name;
	file_request(std::move(req));
}

bool FileBrowse::up_level() {
	// `goUpOneDirectoryLevel`: "already at the top" is answered at once.
	const std::string_view dir = current_dir();
	const size_t slash = dir.rfind('/');
	if (slash == std::string_view::npos || slash == 0) {
		return false;
	}
	clear_text();
	file_request(make_request(bind::ListingStep::UP_LEVEL));
	return true;
}

void FileBrowse::by_path(std::string path) {
	clear_text();
	bind::ListingSpec req = make_request(bind::ListingStep::BY_PATH);
	req.path = std::move(path);
	file_request(std::move(req));
}

void FileBrowse::file_request(bind::ListingSpec req) {
	if (lister_ == nullptr) {
		return; // no lister: the browser lists nothing
	}
	req.base_dir = std::string{current_dir()};
	// The busy indicator, as legacy's `Browser::beginListing` shows "Working": once, however many requests replace
	// one another before the folder lands.
	if (!waiting_) {
		base::notify::notice_text("Working", base::notify::Notice::Kind::Working);
	}
	waiting_ = true;
	waiting_step_ = req.step;
	landing_.reset();
	lister_->request(req);
	// One poll as it asks: a folder the lister can answer at once (before boot, where the open is direct) is held
	// before the next render, as legacy's listing was; otherwise this only puts the open to the channel.
	advance();
}

void FileBrowse::advance() {
	if (!waiting_ || lister_ == nullptr) {
		return;
	}
	const bind::ListerPoll poll = lister_->poll();
	if (poll == bind::ListerPoll::Waiting) {
		return;
	}
	waiting_ = false;
	base::notify::notice_kind(base::notify::Notice::Kind::ClearWorking);
	const bind::ListingOutcome outcome = lister_->outcome();
	Landing landing{.step = waiting_step_, .entered_text = outcome.entered_text};
	if (poll == bind::ListerPoll::Landed) {
		listing_ = lister_->take();
		shown_ = true;
	}
	else {
		// Failed, or a lister that forgot the request: either way the listing ended without a folder.
		landing.error = outcome.error.value_or(static_cast<int16_t>(-1));
		// `Browser::onListingFailed`'s `displayError`; a reload is legacy's one silent failure.
		if (waiting_step_ != bind::ListingStep::RELOAD) {
			base::notify::notice_error_code(*landing.error);
		}
	}
	landing_ = std::move(landing);
}

Browsed FileBrowse::collect() {
	if (!landing_.has_value()) {
		return {};
	}
	const Landing out = std::move(*landing_);
	landing_.reset();
	return apply(out);
}

Browsed FileBrowse::apply(const Landing& out) {
	// `runPendingListing`'s failure arm -> `Browser::onListingFailed`: `displayError` (raised by `advance()`) then
	// `close()`. Reload is legacy's one silent exception: it empties the list and leaves the browser standing.
	if (out.error.has_value()) {
		if (out.step != bind::ListingStep::RELOAD) {
			return Browsed{.event = BrowseEvent::ListFailed};
		}
		listing_.clear();
		entered_.clear();
		file_index_ = -1;
		scroll_ = 0;
		edit_ = deluge::ui::widgets::oled::TextEditState{};
		return kRepaint;
	}

	// `arrivedInNewFolder`'s post-read tail.
	edit_.cursor = 0;
	edit_.scroll = 0;

	std::string name = std::move(select_after_listing_);
	select_after_listing_.clear();
	// `UpLevel` fills its own: legacy assigns the folder it just left to `enteredText` and lists starting at it, so the
	// entry to land on is the one you came out of.
	if (name.empty()) {
		name = out.entered_text;
	}

	const Browsed arrived{.event = BrowseEvent::Arrived, .direction = entry_direction(out.step)};
	if (entry_count() == 0) {
		// "No files found at all." with `mayDefaultToBrandNewNameOnEntry` false: no text, no selection, top of the
		// list.
		entered_.clear();
		file_index_ = -1;
		scroll_ = 0;
		return arrived;
	}

	file_index_ = 0;
	if (!name.empty()) {
		const bind::SearchHit hit = search(name);
		if (hit.exact) {
			file_index_ = static_cast<int32_t>(hit.index);
		}
	}

	set_entered_text_from_current_filename();
	scroll_ = file_index_;
	// "Starting in the middle or end of a short folder should still fill as many display rows as possible"
	// (`Browser::useFoundFile`).
	clamp();
	return arrived;
}

// ---------------------------------------------------------------------------------------------
// Selection and text

void FileBrowse::clamp(bool allow_no_file_selection) {
	// `Browser::clampFileSelectionAndScroll`, statement for statement.
	const int32_t count = entry_count();
	if (count <= 0) {
		file_index_ = -1;
		scroll_ = 0;
		return;
	}
	if (file_index_ >= count) {
		file_index_ = count - 1;
	}
	else if (file_index_ < 0) {
		file_index_ = allow_no_file_selection ? -1 : 0;
	}

	const int32_t rows = visible_rows_ < 1 ? 1 : visible_rows_;
	const int32_t last_allowed_scroll = std::max(count - rows, 0);

	if (file_index_ == -1) {
		scroll_ = 0;
		return;
	}
	if (scroll_ > file_index_) {
		scroll_ = file_index_;
	}
	else if (scroll_ < file_index_ - rows + 1) {
		scroll_ = file_index_ - rows + 1;
	}
	scroll_ = std::clamp(scroll_, 0, last_allowed_scroll);
}

void FileBrowse::set_entered_text(std::string_view s) {
	entered_.assign(s.substr(0, std::min(s.size(), kMaxEnteredChars)));
}

void FileBrowse::set_entered_text_from_current_filename() {
	// `Browser::setEnteredTextFromCurrentFilename`: the entry's display name, with the extension cut off for a file.
	const std::optional<bind::ListingEntry> item = selected();
	if (!item) {
		entered_.clear();
		return;
	}
	set_entered_text(row_label(item->name, item->folder));
}

std::pair<bool, bool> FileBrowse::search_for_entered_text() {
	// The in-memory half of `Browser::predictExtendedText`, which searches for the text **left of the cursor**, not the
	// whole string: typing over a prediction searches for the prefix rather than for the prediction. The listing holds
	// the whole folder, so a search that lands past its end, or on an entry the text does not start, finds nothing.
	const size_t n = static_cast<size_t>(std::max<int32_t>(edit_.cursor, 0));
	const std::string search{entered_text().substr(0, std::min(n, entered_.size()))};
	const int32_t i = search_index(search);
	if (i >= entry_count()) {
		return {false, false};
	}
	const bind::ListingEntry item = *entry_at(i);
	if (!case_prefix_equal(item.name, search, search.size())) {
		return {false, false};
	}

	const bool moved = i != file_index_;
	file_index_ = i;
	// "Typing/prediction can land on a cached item without needing to move the viewport unless it is offscreen".
	clamp();
	// The found entry's name replaces the typed text; the cursor stays where the typing left it, which is what the text
	// field draws as the prediction.
	set_entered_text_from_current_filename();
	return {true, moved};
}

Browsed FileBrowse::run_search_after_typing(int32_t revert_cursor_to) {
	const auto [found, moved] = search_for_entered_text();
	if (!found) {
		undo_unmatched(revert_cursor_to);
		return kRepaint;
	}
	// "If we're now on a different file than before, preview it".
	return moved ? Browsed{.event = BrowseEvent::Predicted} : kRepaint;
}

void FileBrowse::undo_unmatched(int32_t revert_cursor_to) {
	// `Browser::continuePrediction`'s `notFound` arm.
	if (config_.keep_unmatched_text) {
		// `mayDefaultToBrandNewNameOnEntry`: the name stays as typed, a new one, and no entry is selected.
		file_index_ = -1;
		return;
	}
	// Otherwise put the selected file's name back, and undo the cursor advance the keystroke made
	// (`QwertyUI::padAction`'s `enteredTextEditPos--`).
	if (file_index_ >= 0) {
		set_entered_text_from_current_filename();
	}
	edit_.cursor = static_cast<int16_t>(revert_cursor_to);
}

Browsed FileBrowse::type_char(char c) {
	// `QwertyUI::padAction`'s "normal keys" arm.
	const int32_t pos = edit_.cursor;

	// "First character must be alphanumerical".
	if (pos == 0 && !((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
		return kRepaint;
	}

	// "If this char was already predicted, that's easy and we can just move forward".
	if (pos < static_cast<int32_t>(entered_.size()) && char_case_equal(entered_[static_cast<size_t>(pos)], c)) {
		edit_.cursor = static_cast<int16_t>(pos + 1);
		return kRepaint;
	}

	char nc = c;
	// "If char is a letter... If following another letter, make it lowercase".
	if (nc >= 'A' && nc <= 'Z' && pos > 0 && is_ascii_letter(entered_[static_cast<size_t>(pos - 1)])) {
		nc = static_cast<char>(nc + 32);
	}
	if (pos >= static_cast<int32_t>(kMaxEnteredChars)) {
		return kRepaint; // the field's own ceiling; see `kMaxEnteredChars`
	}

	// `enteredText.resize(enteredTextEditPos); enteredText.append(...)`: typing mid-string truncates the tail.
	entered_.resize(static_cast<size_t>(pos));
	entered_.push_back(nc);
	edit_.cursor = static_cast<int16_t>(entered_.size());
	return run_search_after_typing(pos);
}

Browsed FileBrowse::backspace() {
	// `QwertyUI::processBackspace`, including its asymmetry: the edit position steps back whether or not there is any
	// text, and the string is truncated -- and the search re-run -- only when there is.
	if (edit_.cursor > 0) {
		edit_.cursor--;
	}
	if (entered_.empty()) {
		return kRepaint;
	}
	entered_.resize(static_cast<size_t>(edit_.cursor));
	return run_search_after_typing(edit_.cursor);
}

bool FileBrowse::cursor_turn(int32_t delta) {
	// `QwertyUI::horizontalEncoderAction`: walk the cursor, and at either end do nothing. Legacy's two
	// `predictExtendedText()` calls at the ends are what extend a prediction further; here the search runs on every
	// keystroke instead, so re-running it on a turn that moves nothing would only re-read the card.
	const int32_t at = edit_.cursor;
	const auto length = static_cast<int32_t>(entered_.size());
	if ((delta > 0 && at >= length) || (delta < 0 && at == 0) || delta == 0) {
		return false;
	}
	edit_.cursor = static_cast<int16_t>(std::clamp<int32_t>(at + delta, 0, length));
	return true;
}

Browsed FileBrowse::finish_select(int32_t new_index, int32_t offset) {
	// `Browser::finishSelectEncoderAction`.
	file_index_ = new_index;
	// "A fast turn may be delivered as a multi-file offset; after a folder-window re-read, that offset can still
	// overshoot."
	clamp(/*allow_no_file_selection=*/false);
	if (file_index_ == -1) {
		return {};
	}
	edit_.cursor = 0;
	edit_.scroll = 0;
	set_entered_text_from_current_filename();
	return Browsed{.event = BrowseEvent::Moved, .direction = sign_of(offset)};
}

Browsed FileBrowse::step(int32_t offset, bool shift) {
	// `Browser::selectEncoderAction`.
	const int32_t count = entry_count();
	int32_t index = 0;
	if (file_index_ < 0) {
		if (count == 0) {
			return {};
		}
		index = search_index(entered_text());
		if (offset < 0) {
			index--;
		}
	}
	else if (const std::optional<int32_t> slot =
	             shift ? slot_number(entered_text(), config_.slot_prefix) : std::nullopt;
	         slot.has_value()) {
		// SHIFT skips the slot's letter variations: the search lands on the next slot up, or after the one below's
		// variations going down.
		std::string key{config_.slot_prefix};
		key += std::to_string(*slot + offset);
		if (offset < 0) {
			key += 'A';
		}
		index = search_index(key);
		if (offset < 0) {
			index--;
		}
	}
	else {
		index = file_index_ + offset;
	}

	// Past either end the walk wraps, as legacy's does at the folder's real ends.
	if (index < 0) {
		scroll_ = 0;
		index = count - 1;
	}
	else if (index >= count) {
		scroll_ = 9999;
		index = 0;
	}
	return finish_select(index, offset);
}

bool FileBrowse::selected_file_deleted(std::string_view path) {
	// `Browser::currentFileDeleted`, only while the deleted file is still the one selected.
	const std::optional<bind::ListingEntry> item = selected();
	if (!item || item->folder || selected_path() != path) {
		return false;
	}
	listing_.erase(static_cast<size_t>(file_index_));
	if (file_index_ == entry_count()) {
		file_index_--; // none left after it: the one before, or no selection
		entered_.clear();
		edit_.cursor = 0;
	}
	else {
		set_entered_text_from_current_filename();
	}
	clamp();
	return true;
}

// ---------------------------------------------------------------------------------------------
// The listing

std::string_view FileBrowse::current_dir() const {
	return listing_.dir();
}

std::optional<bind::ListingEntry> FileBrowse::entry_at(int32_t index) const {
	if (index < 0) {
		return std::nullopt;
	}
	return listing_.at(static_cast<size_t>(index));
}

int32_t FileBrowse::entry_count() const {
	return static_cast<int32_t>(listing_.size());
}

bind::SearchHit FileBrowse::search(std::string_view name) const {
	return listing_.search(name);
}

int32_t FileBrowse::search_index(std::string_view name) const {
	return static_cast<int32_t>(search(name).index);
}

std::string FileBrowse::selected_path() const {
	const std::optional<bind::ListingEntry> item = selected();
	if (!item) {
		return {};
	}
	std::string path{current_dir()};
	if (!path.empty()) {
		path += '/';
	}
	path += item->name;
	return path;
}

views::oled::BrowserList FileBrowse::present_rows(const widgets::core::Style& style, int32_t width,
                                                  std::span<views::oled::BrowserRow> rows, std::string_view title,
                                                  const gfx::oled::Icon* icon, const gfx::oled::Icon* icon_pt2) const {
	// Legacy reads `display->getNumBrowserAndMenuLines()`, a hard-coded 3 on every panel; this reads
	// `Style::menu_rows`, 3 on the shipped 48-row panel and 5 on a 64-row one, so a taller panel fills its rows.
	const int32_t room = std::min(style.menu_rows < 1 ? 1 : style.menu_rows, static_cast<int32_t>(rows.size()));
	// "If we're currently typing a filename which doesn't (yet?) have a file...": one row, the edited text against the
	// file icon.
	const int32_t drawn = (file_index_ == -1) ? std::min<int32_t>(1, room) : room;

	// With the cursor at the start a name too wide for the row side-scrolls (`OLED::setupSideScroller`, which legacy
	// arms only for a name that does not fit).
	const int32_t text_x = views::oled::browser_text_x(style);
	const int32_t height = widgets::oled::text_height_for(style.row_font);
	const bool scrolls = edit_.cursor == 0 && ui::gfx::oled::string_width_px(entered_text(), height) > width - text_x;

	const int32_t count = entry_count();
	size_t n = 0;
	for (int32_t o = 0; o < drawn; o++) {
		if (file_index_ == -1) {
			rows[n++] = {.label = entered_text(), .folder = false, .selected = true, .scrolls = scrolls};
			continue;
		}
		const int32_t i = o + scroll_;
		if (i >= count) {
			break;
		}
		const bind::ListingEntry item = *entry_at(i);
		// The name points into the listing, which nothing changes between this and the list's draw.
		const bool selected = i == file_index_;
		rows[n++] = {.label = row_label(item.name, item.folder),
		             .folder = item.folder,
		             .selected = selected,
		             .scrolls = selected && scrolls};
	}
	return {
	    .title = title, .file_icon = icon, .file_icon_pt2 = icon_pt2, .entered = entered_text(), .rows = rows.first(n)};
}

} // namespace deluge::ui::scenes::browser
