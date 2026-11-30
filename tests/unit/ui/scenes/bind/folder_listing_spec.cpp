/// @file
/// @brief `bind::FolderListing`: entries held in one buffer, sorted and searched in the order its lister gives, the
///        shadowed entries dropped as the legacy catalogue drops them, an entry erased.

#include "ui/scenes/bind/ports/lister.h"

#include <cppspec.hpp>

#include <cstdint>
#include <cstring>
#include <string>

namespace {

namespace bind = deluge::ui::scenes::bind;

/// Plain byte order: what a lister with no note names supplies in these examples.
int by_bytes(const char* a, const char* b, bool /*note_names*/) {
	return std::strcmp(a, b);
}

/// @return The listing's names in order, a folder's marked with a trailing `/` and a song instrument's with `*`.
std::string names(const bind::FolderListing& l) {
	std::string out;
	for (std::size_t i = 0; i < l.size(); ++i) {
		const bind::ListingEntry e = *l.at(i);
		out += (i != 0 ? " " : "") + std::string{e.name} + (e.folder ? "/" : "") + (e.in_song ? "*" : "");
	}
	return out;
}

} // namespace

// clang-format off
describe folder_listing("a folder listing", $ {
	it("holds every entry added, sorted in its lister's order", _ {
		bind::FolderListing l{"SONGS", &by_bytes, false};
		expect(l.add("SONG002.XML", false)).to_be_true();
		expect(l.add("SONG000.XML", false)).to_be_true();
		expect(l.add("A", true)).to_be_true();
		l.sort();
		expect(names(l)).to_equal(std::string{"A/ SONG000.XML SONG002.XML"});
		expect(std::string{l.dir()}).to_equal(std::string{"SONGS"});
	});

	it("searches in the order it was sorted, exact or where the name would go", _ {
		bind::FolderListing l{"SONGS", &by_bytes, false};
		(void)l.add("SONG000.XML", false);
		(void)l.add("SONG002.XML", false);
		l.sort();
		expect(l.search("SONG002.XML").index).to_equal(std::size_t{1});
		expect(l.search("SONG002.XML").exact).to_be_true();
		expect(l.search("SONG001.XML").index).to_equal(std::size_t{1});
		expect(l.search("SONG001.XML").exact).to_be_false();
		expect(l.search("ZZZ").index).to_equal(std::size_t{2});
	});

	it("drops a folder named as a file beside it with one extension, and keeps the file", _ {
		bind::FolderListing l{"KITS", &by_bytes, false};
		(void)l.add("KIT000", true);
		(void)l.add("KIT000.XML", false);
		l.sort();
		l.drop_shadowed();
		expect(names(l)).to_equal(std::string{"KIT000.XML"});
	});

	it("keeps a folder whose file twin has two extensions, or another name", _ {
		bind::FolderListing l{"KITS", &by_bytes, false};
		(void)l.add("KIT000", true);
		(void)l.add("KIT000.A.XML", false);
		(void)l.add("KIT001", true);
		l.sort();
		l.drop_shadowed();
		expect(names(l)).to_equal(std::string{"KIT000/ KIT000.A.XML KIT001/"});
	});

	it("drops the card file behind a song instrument of the same name, whichever was added first", _ {
		bind::FolderListing l{"SYNTHS", &by_bytes, false};
		(void)l.add("SYNT000.XML", false);
		(void)l.add("SYNT000.XML", false, /*in_song=*/true, /*maybe_on_card=*/true, /*instrument=*/7);
		(void)l.add("SYNT001.XML", false);
		l.sort();
		l.drop_shadowed();
		expect(names(l)).to_equal(std::string{"SYNT000.XML* SYNT001.XML"});
		expect(l.at(0)->instrument).to_equal(uint64_t{7});
	});

	it("keeps a song instrument with no file behind it", _ {
		bind::FolderListing l{"SYNTHS", &by_bytes, false};
		(void)l.add("NEW.XML", false, /*in_song=*/true, /*maybe_on_card=*/false, /*instrument=*/9);
		l.sort();
		l.drop_shadowed();
		expect(names(l)).to_equal(std::string{"NEW.XML*"});
		expect(l.at(0)->maybe_on_card).to_be_false();
	});

	it("erases an entry and keeps the rest in order", _ {
		bind::FolderListing l{"SONGS", &by_bytes, false};
		(void)l.add("A.XML", false);
		(void)l.add("B.XML", false);
		(void)l.add("C.XML", false);
		l.sort();
		l.erase(1);
		expect(names(l)).to_equal(std::string{"A.XML C.XML"});
		l.erase(5);
		expect(l.size()).to_equal(std::size_t{2});
	});

	it("is empty with no folder when default-made, and has no entry past its end", _ {
		const bind::FolderListing l;
		expect(l.empty()).to_be_true();
		expect(std::string{l.dir()}).to_equal(std::string{});
		expect(l.at(0).has_value()).to_be_false();
	});
});
// clang-format on

CPPSPEC_SPEC(folder_listing)
