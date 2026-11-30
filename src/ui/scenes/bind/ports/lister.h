#pragma once

/// @file
/// @brief Listing a folder for a browser: what is asked (`ListingSpec`), the folder that comes back (`FolderListing`, a
///        value the browser owns), and the lister that makes one (`Lister`), polled until it lands.
///
/// A listing holds the whole folder, sorted: a browser walks, searches and types over it in memory, and lists again
/// only when it moves to another folder. The lister may wait on the card for several polls; it never touches the card
/// on the caller's tier.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace deluge::ui::scenes::bind {

/// @brief Which files a listing keeps, besides folders.
enum class FileKinds : uint8_t {
	XML,   ///< presets, songs and MIDI device definitions: `.XML` and `.json`
	AUDIO, ///< samples: `.WAV`, `.AIFF` and `.AIF`
	SYX,   ///< DX7 SysEx banks: `.SYX`
};

/// @brief Which of the song's instruments a listing shows beside the folder's files: those of one type whose folder
///        is the one listed, saved or not, hibernating or not.
enum class SongInstruments : uint8_t {
	NONE,  ///< none: the listing is the card's alone
	SYNTH, ///< the song's synths
	KIT,   ///< the song's kits
	MIDI,  ///< the song's MIDI instruments
};

/// @brief Which entries a listing reads, relative to the name it starts at.
enum class SearchFrom : uint8_t {
	LEFT,  ///< the entries before the name
	RIGHT, ///< the name and the entries after it
	BOTH,  ///< a window either side of the name
};

/// @brief What a listing does to the catalogue's folder before it reads.
enum class ListingStep : uint8_t {
	OPEN,        ///< list `path`, or the current folder when `path` is empty
	INTO_FOLDER, ///< go into the folder `path` names, below the current one
	UP_LEVEL,    ///< go to the parent folder, starting at the folder left
	BY_PATH,     ///< list the folder holding the file `path` names, starting at that file
	RELOAD,      ///< list the current folder again
};

/// @brief Sees every file name a listing reads, whatever the listing keeps: what a save browser's name survey needs.
class NameObserver {
public:
	virtual ~NameObserver() = default;
	/// @brief The read is starting over: forget what it passed before.
	virtual void restart() = 0;
	/// @brief One file the read passed (folders are not passed).
	virtual void observe(std::string_view file_name) = 0;
};

/// @brief One listing request.
struct ListingSpec {
	std::string base_dir;                 ///< the folder the browser is in, which the steps move from
	ListingStep step = ListingStep::OPEN; ///< what happens to the folder before the read
	std::string path;                     ///< OPEN: the folder; INTO_FOLDER: the child folder's name; BY_PATH: the file
	std::string start_at;                 ///< the name the read starts at; empty starts at the folder's first entry
	std::string default_dir;              ///< the folder tried, and made, when the requested one does not exist
	FileKinds kinds = FileKinds::XML;     ///< which files the listing keeps
	bool allow_folders = true;            ///< whether folders are listed
	bool allow_folders_sharing_name_with_file = false; ///< whether a folder named as a file is kept beside it
	bool interpret_note_names = false;                 ///< whether names sort note names in pitch order
	std::optional<SearchFrom> search;                  ///< empty: BOTH when there is a name to start at, else RIGHT
	NameObserver* observer = nullptr;                  ///< shown every file the read passes, or null
	SongInstruments song_instruments = SongInstruments::NONE; ///< the song's instruments listed beside the files
};

/// @brief A listing's result: the name a caller cannot read back from the catalogue, and its error.
struct ListingOutcome {
	/// @brief The error a failed listing announces, as `base::notify::notice_error_code` takes it; empty on success.
	std::optional<int16_t> error;
	std::string entered_text; ///< UP_LEVEL: the folder left; BY_PATH: the file's name, which the caller selects
};

/// @brief Where a name sorts among the listed entries.
struct SearchHit {
	std::size_t index = 0; ///< the first entry not before the name; the count when every entry is before it
	bool exact = false;    ///< whether the entry at `index` is the name
};

/// @brief One entry of a folder listing; its name is valid while the listing lives and is not changed.
struct ListingEntry {
	std::string_view name;     ///< the file's name with its extension, or the folder's
	bool folder = false;       ///< whether the entry is a folder
	bool in_song = false;      ///< whether one of the song's instruments stands behind the entry
	bool maybe_on_card = true; ///< false only for a song instrument never saved: no file behind it
	uint64_t instrument = 0;   ///< the song instrument behind the entry, as its lister names it; 0 for none
};

/// @brief A folder's entries, held in one buffer of names, sorted and searched in the order its lister gives.
class FolderListing {
public:
	/// @brief The order names sort in: negative, zero or positive as @p a sorts before, with or after @p b.
	using Order = int (*)(const char* a, const char* b, bool note_names);

	FolderListing() = default;
	/// @param dir The folder's path, empty at the card's root. @param order The names' order.
	/// @param note_names Whether names sort note names in pitch order, passed to @p order.
	FolderListing(std::string dir, Order order, bool note_names);

	/// @brief Add an entry; the listing is unsorted until `sort`.
	/// @return False when there is no memory for it: the listing is unchanged.
	[[nodiscard]] bool add(std::string_view name, bool folder, bool in_song = false, bool maybe_on_card = true,
	                       uint64_t instrument = 0);
	/// @brief Sort the entries, folders and files together, in the listing's order; of two equal names a song
	///        instrument's comes first, so `drop_shadowed` always finds the card file behind it.
	void sort();
	/// @brief Drop what a sorted listing shadows: a folder whose name is a file's beside it less one extension, and a
	///        card file beside a song instrument of the same name (`FileCatalogue::deleteFolderAndDuplicateItems`).
	void drop_shadowed();

	[[nodiscard]] std::string_view dir() const { return dir_; }
	[[nodiscard]] std::size_t size() const { return rows_.size(); }
	[[nodiscard]] bool empty() const { return rows_.empty(); }
	/// @return The entry at @p index, or none past the end.
	[[nodiscard]] std::optional<ListingEntry> at(std::size_t index) const;
	/// @brief Where @p name sorts among the entries of a sorted listing.
	[[nodiscard]] SearchHit search(std::string_view name) const;
	/// @brief Drop the entry at @p index, as a deleted file leaves the list; nothing happens past the end.
	void erase(std::size_t index);
	/// @brief Drop every entry, keeping the folder.
	void clear();
	/// @brief A song instrument left the song: its entry stays, naming no instrument and not the song's.
	void forget_instrument(uint64_t instrument);

private:
	struct Row {
		uint32_t offset = 0; ///< the name's first byte in `names_`
		uint16_t length = 0; ///< the name's length, without its NUL
		bool folder = false;
		bool in_song = false;
		bool maybe_on_card = true;
		uint64_t instrument = 0;
	};
	[[nodiscard]] const char* name_of(const Row& r) const { return names_.data() + r.offset; }
	[[nodiscard]] int compare(const char* a, const char* b) const;
	[[nodiscard]] ListingEntry entry_of(const Row& r) const;

	std::string dir_;
	Order order_ = nullptr;
	bool note_names_ = false;
	std::string names_; ///< every name, each NUL-terminated; erased entries leave their bytes
	std::vector<Row> rows_;
};

/// @brief What a lister's poll answers.
enum class ListerPoll : uint8_t {
	Idle,    ///< nothing asked, or the last answer taken
	Waiting, ///< the listing is out: poll again
	Landed,  ///< the listing is ready: `take` it
	Failed,  ///< the listing failed: `outcome` says why
};

/// @brief Lists one folder at a time for the browser that is up.
class Lister {
public:
	virtual ~Lister() = default;
	/// @brief Ask for a listing; one still out is replaced.
	virtual void request(const ListingSpec& spec) = 0;
	/// @brief Move the listing on, and say where it is.
	[[nodiscard]] virtual ListerPoll poll() = 0;
	/// @brief Hand a landed listing over; the lister is idle after.
	[[nodiscard]] virtual FolderListing take() = 0;
	/// @return The last listing's error and entered text: UP_LEVEL's folder left, BY_PATH's file.
	[[nodiscard]] virtual ListingOutcome outcome() const = 0;
	/// @brief Forget a listing still out, or one landed and not taken.
	virtual void drop() = 0;
};

} // namespace deluge::ui::scenes::bind
