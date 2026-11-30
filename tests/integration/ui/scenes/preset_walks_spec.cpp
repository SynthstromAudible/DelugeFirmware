/// @file
/// @brief The preset walks a view starts, each on a `FakeLister`: what they ask for, what they land on, what they do
///        while the lister waits and when it fails. On `tests/fixtures/card-preset-load.card`.

#include "support/song_fixture.h"

#include "gui/ui/browser/default_name.h"
#include "gui/ui/shell_host/walks/slot_name_scan.h"
#include "gui/ui/shell_host/walks/walk_listing.h"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "ui/scenes/bind/ports/lister.h"

#include "fakes.h"

#include "cppspec.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <strings.h>

#include "support/spec_main.h"

namespace {

namespace fx = deluge::ui::scenes::spec;
using deluge::gui::shell_host::drop_unavailable;
using deluge::gui::shell_host::hit_of;
using deluge::gui::shell_host::WalkHit;
using deluge::ui::scenes::bind::FolderListing;
using deluge::ui::scenes::bind::SongInstruments;
using deluge::ui::scenes::bind::test::FakeEntry;
using deluge::ui::scenes::bind::test::FakeLister;

/// The specs' name order: ASCII case ignored.
int spec_order(const char* a, const char* b, bool /*note_names*/) {
	return strcasecmp(a, b);
}

/// @return @p instrument as a listing names it.
uint64_t id_of(Instrument* instrument) {
	return reinterpret_cast<uintptr_t>(instrument);
}

/// @brief A synth song whose synth has an active session clip; current for the example.
struct Scope {
	fx::SongFixture song = fx::make_synth_song();
	Song* const saved = currentSong;
	Scope() { fx::make_current(song.song); }
	~Scope() { fx::make_current(saved); }
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;
};

/// @return A listing of SYNTHS: a card file, the song's synth live, and the same synth listed as hibernating.
FolderListing synths(Instrument* synth) {
	FolderListing l{"SYNTHS", &spec_order, false};
	(void)l.add("A.XML", false);
	(void)l.add("LIVE.XML", false, true, true, id_of(synth));
	(void)l.add("HIB.XML", false, false, true, id_of(synth));
	l.sort();
	return l;
}

} // namespace

// clang-format off
describe preset_walks("the preset walks", $ {
	context("walk_listing", _ {
		it("drops instruments live in the song under INSTRUMENT_UNUSED, keeping hibernating ones and files", _ {
			Scope scope;
			FolderListing l = synths(scope.song.instrument);
			drop_unavailable(l, Availability::INSTRUMENT_UNUSED);
			expect(l.size()).to_equal(std::size_t{2});
			expect(l.search("LIVE.XML").exact).to_be_false();
			expect(l.search("HIB.XML").exact).to_be_true();
		});

		it("drops a live instrument under INSTRUMENT_AVAILABLE_IN_SESSION only while it has an active session clip", _ {
			Scope scope;
			FolderListing active = synths(scope.song.instrument);
			drop_unavailable(active, Availability::INSTRUMENT_AVAILABLE_IN_SESSION);
			expect(active.search("LIVE.XML").exact).to_be_false();
			scope.song.clip->activeIfNoSolo = false;
			FolderListing idle = synths(scope.song.instrument);
			drop_unavailable(idle, Availability::INSTRUMENT_AVAILABLE_IN_SESSION);
			expect(idle.size()).to_equal(std::size_t{3});
		});

		it("keeps everything under ANY", _ {
			Scope scope;
			FolderListing l = synths(scope.song.instrument);
			drop_unavailable(l, Availability::ANY);
			expect(l.size()).to_equal(std::size_t{3});
		});

		it("names the hit's folder, file, instrument and liveness", _ {
			Scope scope;
			FolderListing l{"SYNTHS/SUB", &spec_order, false};
			(void)l.add("LIVE.XML", false, true, true, id_of(scope.song.instrument));
			(void)l.add("FILE.XML", false);
			l.sort();
			const WalkHit live = hit_of(l, l.search("LIVE.XML").index);
			expect(live.dir).to_equal(std::string{"SYNTHS/SUB"});
			expect(live.fileName).to_equal(std::string{"LIVE.XML"});
			expect(static_cast<const void*>(live.instrument)).to_equal(static_cast<const void*>(scope.song.instrument));
			expect(live.inSong).to_be_true();
			const WalkHit file = hit_of(l, l.search("FILE.XML").index);
			expect(file.instrument).to_be_null();
			expect(file.inSong).to_be_false();
		});
	});

	context("SlotNameScan", _ {
		it("lists the folder's files and the song's synths, no folders, and names the slot after the highest", _ {
			FakeLister lister;
			deluge::gui::SlotNameScan scan;
			scan.arm(lister, "SYNTHS", OutputType::SYNTH);
			expect(scan.tick()).to_be_true();
			expect(lister.requested.size()).to_equal(std::size_t{1});
			expect(lister.requested[0].path).to_equal(std::string{"SYNTHS"});
			expect(lister.requested[0].allow_folders).to_be_false();
			expect(static_cast<int>(lister.requested[0].song_instruments))
			    .to_equal(static_cast<int>(SongInstruments::SYNTH));
			lister.land_entries("SYNTHS", {{"BASS.XML"}, {"SYNT004.XML"}, {"SYNT010.XML", false, true, 1}, {"ZED.XML"}});
			expect(scan.tick()).to_be_false();
			expect(scan.result().value_or("")).to_equal(std::string{"SYNT011"});
		});

		it("names a kit's slot from the kits", _ {
			FakeLister lister;
			deluge::gui::SlotNameScan scan;
			scan.arm(lister, "KITS", OutputType::KIT);
			lister.land_entries("KITS", {{"KIT007.XML"}, {"KIT012.XML"}});
			expect(scan.tick()).to_be_false();
			expect(scan.result().value_or("")).to_equal(std::string{"KIT013"});
		});

		it("names the first slot in a folder with nothing before the numbered names", _ {
			FakeLister lister;
			deluge::gui::SlotNameScan scan;
			scan.arm(lister, "SYNTHS", OutputType::SYNTH);
			lister.land_entries("SYNTHS", {{"ZED.XML"}});
			expect(scan.tick()).to_be_false();
			expect(scan.result().value_or("")).to_equal(deluge::gui::browser::nextSlotName({}, "SYNT"));
		});

		it("keeps waiting while the lister waits, and fails with the lister's error", _ {
			FakeLister lister;
			deluge::gui::SlotNameScan scan;
			scan.arm(lister, "SYNTHS", OutputType::SYNTH);
			expect(scan.tick()).to_be_true();
			expect(scan.tick()).to_be_true();
			expect(scan.running()).to_be_true();
			lister.fail(static_cast<int16_t>(Error::SD_CARD));
			expect(scan.tick()).to_be_false();
			expect(static_cast<int>(scan.result().error())).to_equal(static_cast<int>(Error::SD_CARD));
		});
	});
});
// clang-format on

DELUGE_SPEC(preset_walks_spec, preset_walks)
