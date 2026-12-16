#include "ui/scenes/bind/ports/lister.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::ui::scenes::bind {

namespace {

/// @return Whether @p a and @p b are the same name, ignoring ASCII case.
[[nodiscard]] bool same_name(std::string_view a, std::string_view b) {
	return std::ranges::equal(a, b, [](char x, char y) {
		return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
	});
}

/// @return Whether @p file is @p folder's name followed by one extension: `KIT` beside `KIT.XML`, not `KIT.A.XML`.
[[nodiscard]] bool names_folder(std::string_view folder, std::string_view file) {
	if (file.size() <= folder.size() || file[folder.size()] != '.'
	    || !same_name(file.substr(0, folder.size()), folder)) {
		return false;
	}
	return file.substr(folder.size() + 1).find('.') == std::string_view::npos;
}

} // namespace

FolderListing::FolderListing(std::string dir, Order order, bool note_names)
    : dir_(std::move(dir)), order_(order), note_names_(note_names) {
}

bool FolderListing::add(std::string_view name, bool folder, bool in_song, bool maybe_on_card, uint64_t instrument) {
	if (name.size() > std::numeric_limits<uint16_t>::max()
	    || names_.size() + name.size() + 1 > std::numeric_limits<uint32_t>::max()) {
		return false;
	}
	const std::size_t names_before = names_.size();
	try {
		const auto offset = static_cast<uint32_t>(names_.size());
		names_.append(name);
		names_.push_back('\0');
		rows_.push_back(Row{.offset = offset,
		                    .length = static_cast<uint16_t>(name.size()),
		                    .folder = folder,
		                    .in_song = in_song,
		                    .maybe_on_card = maybe_on_card,
		                    .instrument = instrument});
	} catch (...) {
		// An allocation that fails throws: the listing is left as it was.
		names_.resize(names_before);
		return false;
	}
	return true;
}

int FolderListing::compare(const char* a, const char* b) const {
	return order_ != nullptr ? order_(a, b, note_names_) : std::strcmp(a, b);
}

void FolderListing::sort() {
	std::ranges::sort(rows_, [this](const Row& a, const Row& b) {
		const int c = compare(name_of(a), name_of(b));
		if (c != 0) {
			return c < 0;
		}
		return a.instrument != 0 && b.instrument == 0;
	});
}

void FolderListing::drop_shadowed() {
	// Compacted in place: nothing is allocated.
	std::size_t write = 0;
	for (std::size_t i = 0; i < rows_.size(); ++i) {
		const Row row = rows_[i];
		if (i + 1 < rows_.size()) {
			const Row& next = rows_[i + 1];
			const std::string_view name{name_of(row), row.length};
			const std::string_view next_name{name_of(next), next.length};
			if (row.folder && !next.folder && names_folder(name, next_name)) {
				continue; // the folder goes; the file stays
			}
			if (row.instrument != 0 && next.instrument == 0 && !next.folder && same_name(name, next_name)) {
				rows_[write++] = row;
				++i; // the card file behind the song's instrument goes
				continue;
			}
		}
		rows_[write++] = row;
	}
	rows_.resize(write);
}

ListingEntry FolderListing::entry_of(const Row& r) const {
	return ListingEntry{.name = std::string_view{name_of(r), r.length},
	                    .folder = r.folder,
	                    .in_song = r.in_song,
	                    .maybe_on_card = r.maybe_on_card,
	                    .instrument = r.instrument};
}

std::optional<ListingEntry> FolderListing::at(std::size_t index) const {
	if (index >= rows_.size()) {
		return std::nullopt;
	}
	return entry_of(rows_[index]);
}

SearchHit FolderListing::search(std::string_view name) const {
	const std::string key{name};
	const auto it = std::ranges::lower_bound(
	    rows_, key.c_str(), [this](const char* a, const char* b) { return compare(a, b) < 0; },
	    [this](const Row& r) { return name_of(r); });
	SearchHit hit{.index = static_cast<std::size_t>(it - rows_.begin())};
	hit.exact = it != rows_.end() && compare(name_of(*it), key.c_str()) == 0;
	return hit;
}

void FolderListing::erase(std::size_t index) {
	if (index < rows_.size()) {
		rows_.erase(rows_.begin() + static_cast<std::ptrdiff_t>(index));
	}
}

void FolderListing::forget_instrument(uint64_t instrument) {
	if (instrument == 0) {
		return;
	}
	for (Row& row : rows_) {
		if (row.instrument == instrument) {
			row.instrument = 0;
			row.in_song = false;
			return;
		}
	}
}

void FolderListing::clear() {
	rows_.clear();
	names_.clear();
}

} // namespace deluge::ui::scenes::bind
