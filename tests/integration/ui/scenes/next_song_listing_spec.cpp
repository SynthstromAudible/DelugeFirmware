/// @file
/// @brief The MIDI next-song command's listing and pick: the neighbour of the current song in its folder, in the
///        browsers' order, wrapping at either end, listed through a lister.

#include "definitions_cxx.hpp"
#include "storage/browse/walks/next_song_listing.h"
#include "ui/scenes/bind/ports/lister.h"

#include "fakes.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.storage.files.name_order;

using deluge::storage::browse::nextSongIn;
using deluge::storage::browse::NextSongListing;

namespace {

using deluge::storage::browse::nextSongIn;
using deluge::storage::browse::NextSongListing;
using deluge::ui::scenes::bind::FolderListing;
using deluge::ui::scenes::bind::test::FakeLister;

/// The browsers' order, as the host's lister sorts.
int browsers_order(const char* a, const char* b, bool note_names) {
	const std::weak_ordering o = deluge::storage::files::compare_names(a, b, {.note_names = note_names});
	return o < 0 ? -1 : (o > 0 ? 1 : 0);
}

FolderListing folder(const std::vector<std::string>& names) {
	FolderListing l{"SONGS", &browsers_order, false};
	for (const std::string& n : names) {
		(void)l.add(n, false);
	}
	l.sort();
	return l;
}

const std::vector<std::string> kFolder{"SONG010.XML", "SONG002.XML", "MY_SONG.json", "SONG001.XML"};
using Name = std::optional<std::string>;

} // namespace

// clang-format off
describe next_song_listing("the MIDI next-song command's pick", $ {
	context("nextSongIn", _ {
		it("picks the next song in the browsers' order", _ {
			expect(nextSongIn(folder(kFolder), "SONG001.XML", 1)).to_equal(Name{"SONG002.XML"});
			expect(nextSongIn(folder(kFolder), "SONG002.XML", 1)).to_equal(Name{"SONG010.XML"});
		});
		it("wraps from the last to the first", _ {
			expect(nextSongIn(folder(kFolder), "SONG010.XML", 1)).to_equal(Name{"MY_SONG.json"});
		});
		it("picks the one before, and wraps from the first to the last", _ {
			expect(nextSongIn(folder(kFolder), "SONG002.XML", -1)).to_equal(Name{"SONG001.XML"});
			expect(nextSongIn(folder(kFolder), "MY_SONG.json", -1)).to_equal(Name{"SONG010.XML"});
		});
		it("starts from where a song no longer on the card would sort, either way", _ {
			expect(nextSongIn(folder(kFolder), "SONG005.XML", 1)).to_equal(Name{"SONG010.XML"});
			expect(nextSongIn(folder(kFolder), "SONG005.XML", -1)).to_equal(Name{"SONG002.XML"});
		});
		it("wraps from a vanished name past the end, either way", _ {
			expect(nextSongIn(folder(kFolder), "ZZZ.XML", 1)).to_equal(Name{"MY_SONG.json"});
			expect(nextSongIn(folder(kFolder), "ZZZ.XML", -1)).to_equal(Name{"SONG010.XML"});
		});
		it("finds the current song whatever its case", _ {
			expect(nextSongIn(folder(kFolder), "song002.xml", 1)).to_equal(Name{"SONG010.XML"});
		});
		it("wraps a song alone in its folder back onto itself, and offers nothing from an empty folder", _ {
			expect(nextSongIn(folder({"SONG001.XML"}), "SONG001.XML", 1)).to_equal(Name{"SONG001.XML"});
			expect(nextSongIn(folder({"SONG001.XML"}), "SONG001.XML", -1)).to_equal(Name{"SONG001.XML"});
			expect(nextSongIn(folder({}), "SONG001.XML", 1)).to_equal(Name{});
		});
	});

	context("NextSongListing", _ {
		it("asks for the song's folder: its song files (FileKinds::XML), no folders, no song instruments, no default folder",
		   _ {
			FakeLister lister;
			NextSongListing next;
			next.arm(lister, "SONGS/LIVE", "A.XML", 1);
			expect(lister.requested.size()).to_equal(std::size_t{1});
			expect(lister.requested[0].path).to_equal(std::string{"SONGS/LIVE"});
			expect(lister.requested[0].allow_folders).to_be_false();
			expect(lister.requested[0].default_dir.empty()).to_be_true();
			expect(static_cast<int>(lister.requested[0].kinds))
			    .to_equal(static_cast<int>(deluge::ui::scenes::bind::FileKinds::XML));
			expect(static_cast<int>(lister.requested[0].song_instruments))
			    .to_equal(static_cast<int>(deluge::ui::scenes::bind::SongInstruments::NONE));
		});
		it("waits while the lister waits, then picks from what lands", _ {
			FakeLister lister;
			NextSongListing next;
			next.arm(lister, "SONGS", "A.XML", 1);
			expect(next.tick()).to_be_true();
			expect(next.running()).to_be_true();
			lister.land("SONGS", {{"A.XML", false}, {"B.XML", false}});
			expect(next.tick()).to_be_false();
			expect(next.result()).to_equal(Name{"B.XML"});
		});
		it("ends with nothing on a failed listing or an empty folder", _ {
			FakeLister lister;
			NextSongListing failed;
			failed.arm(lister, "SONGS", "A.XML", 1);
			lister.fail(static_cast<int16_t>(Error::SD_CARD));
			expect(failed.tick()).to_be_false();
			expect(failed.result()).to_equal(Name{});
			NextSongListing empty;
			empty.arm(lister, "SONGS", "A.XML", 1);
			lister.land("SONGS", {});
			expect(empty.tick()).to_be_false();
			expect(empty.result()).to_equal(Name{});
		});
		it("drops a listing still out", _ {
			FakeLister lister;
			NextSongListing next;
			next.arm(lister, "SONGS", "A.XML", 1);
			next.drop();
			expect(lister.dropped).to_equal(1);
			expect(next.running()).to_be_false();
		});
	});
});
// clang-format on

DELUGE_SPEC(next_song_listing_spec, next_song_listing)
