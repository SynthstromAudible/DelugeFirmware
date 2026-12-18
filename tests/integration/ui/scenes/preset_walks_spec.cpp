/// @file
/// @brief The preset walks a view starts, each on a `FakeLister`: what they ask for, what they land on, what they do
///        while the lister waits and when it fails. On `tests/fixtures/card-preset-load.card`.

#include "definitions_cxx.hpp"
#include "storage/preset_acquisition.h"
#include "support/song_fixture.h"

#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "storage/browse/walks/confirm_preset.h"
#include "storage/browse/walks/preset_navigation.h"
#include "storage/browse/walks/preset_walk.h"
#include "storage/browse/walks/slot_name_scan.h"
#include "storage/browse/walks/walk_listing.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/browser/naming.h"

#include "fakes.h"

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <strings.h>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace fx = deluge::ui::scenes::spec;
using deluge::storage::browse::drop_unavailable;
using deluge::storage::browse::hit_of;
using deluge::storage::browse::WalkHit;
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

/// A song instrument live in the song, as a listing names one. Never dereferenced under INSTRUMENT_UNUSED or ANY.
constexpr uint64_t kLive = 1;

/// @return The error @p r ended with, as an int, or -1 when it landed.
template <typename R>
int error_of(const R& r) {
	return r.has_value() ? -1 : static_cast<int>(r.error());
}

/// @return The folder @p r landed in, or "" when it did not land.
template <typename R>
std::string dir_of(const R& r) {
	return r.has_value() ? r->dir : std::string{};
}

/// @return The file @p r landed on, or "" when it did not land.
template <typename R>
std::string file_of(const R& r) {
	return r.has_value() ? r->fileName : std::string{};
}

/// @return A change-type to @p name in SYNTHS, under @p availability, armed on @p lister.
deluge::storage::browse::ConfirmPreset confirm_on(FakeLister& lister, std::string name, Availability availability) {
	deluge::storage::browse::ConfirmPreset c;
	c.arm(lister, {.walk = deluge::storage::AcquireWalk::Confirm,
	               .outputType = OutputType::SYNTH,
	               .availability = availability,
	               .dirPath = "SYNTHS",
	               .name = std::move(name)});
	return c;
}

/// @return A turn from @p name in SYNTHS by @p offset, armed on @p lister; @p old is the instrument turned from.
deluge::storage::browse::PresetNavigation turn_on(FakeLister& lister, std::string name, int32_t offset, Instrument* old,
                                                  Availability availability = Availability::ANY,
                                                  std::optional<deluge::storage::NavigationPile> pile = std::nullopt) {
	deluge::storage::browse::PresetNavigation n;
	n.arm(lister, {.walk = deluge::storage::AcquireWalk::Navigate,
	               .outputType = OutputType::SYNTH,
	               .availability = availability,
	               .dirPath = "SYNTHS",
	               .name = std::move(name),
	               .offset = offset,
	               .pile = std::move(pile),
	               .oldInstrument = old});
	return n;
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

	context("PresetWalk", _ {
		it("lists the start folder with its folders and the song's synths, and lands on its first usable file", _ {
			FakeLister lister;
			deluge::storage::browse::PresetWalk walk;
			walk.arm(lister, "SYNTHS", true, OutputType::SYNTH, Availability::INSTRUMENT_UNUSED);
			expect(walk.tick()).to_be_true();
			expect(lister.requested.back().path).to_equal(std::string{"SYNTHS"});
			expect(lister.requested.back().allow_folders).to_be_true();
			expect(static_cast<int>(lister.requested.back().song_instruments))
			    .to_equal(static_cast<int>(SongInstruments::SYNTH));
			lister.land_entries("SYNTHS", {{"A.XML", false, true, kLive}, {"B.XML"}, {"SUB", true}});
			expect(walk.tick()).to_be_false();
			expect(file_of(walk.result())).to_equal(std::string{"B.XML"});
			expect(dir_of(walk.result())).to_equal(std::string{"SYNTHS"});
			expect(walk.maxDepthReached()).to_equal(1);
		});

		it("lists the card alone when the song's instruments are not wanted", _ {
			FakeLister lister;
			deluge::storage::browse::PresetWalk walk;
			walk.arm(lister, "SYNTHS", false, OutputType::SYNTH, Availability::ANY);
			expect(static_cast<int>(lister.requested.back().song_instruments))
			    .to_equal(static_cast<int>(SongInstruments::NONE));
		});

		it("goes into the first subfolder when the folder has no usable file, and lists the parent again on return", _ {
			FakeLister lister;
			deluge::storage::browse::PresetWalk walk;
			walk.arm(lister, "SYNTHS", true, OutputType::SYNTH, Availability::ANY);
			(void)walk.tick();
			lister.land_entries("SYNTHS", {{"EMPTY", true}, {"FULL", true}});
			expect(walk.tick()).to_be_true();
			expect(lister.requested.back().path).to_equal(std::string{"SYNTHS/EMPTY"});
			lister.land_entries("SYNTHS/EMPTY", {});
			expect(walk.tick()).to_be_true();
			expect(lister.requested.back().path).to_equal(std::string{"SYNTHS"});
			lister.land_entries("SYNTHS", {{"EMPTY", true}, {"FULL", true}, {"STRAY.XML"}});
			expect(walk.tick()).to_be_true();
			expect(lister.requested.back().path).to_equal(std::string{"SYNTHS/FULL"}); // after EMPTY, files not offered
			lister.land_entries("SYNTHS/FULL", {{"P.XML"}});
			expect(walk.tick()).to_be_false();
			expect(dir_of(walk.result())).to_equal(std::string{"SYNTHS/FULL"});
			expect(file_of(walk.result())).to_equal(std::string{"P.XML"});
			expect(walk.maxDepthReached()).to_equal(2);
			expect(walk.reReads()).to_equal(1);
		});

		it("leaves a level with no subfolder after the one it left without listing it again", _ {
			FakeLister lister;
			deluge::storage::browse::PresetWalk walk;
			walk.arm(lister, "SYNTHS", true, OutputType::SYNTH, Availability::ANY);
			(void)walk.tick();
			lister.land_entries("SYNTHS", {{"ONLY", true}});
			(void)walk.tick();
			lister.land_entries("SYNTHS/ONLY", {});
			expect(walk.tick()).to_be_false();
			expect(lister.requested.size()).to_equal(std::size_t{2});
			expect(error_of(walk.result())).to_equal(static_cast<int>(Error::NO_FURTHER_FILES_THIS_DIRECTION));
			expect(walk.reReads()).to_equal(0);
		});

		it("lands on a hibernating instrument under INSTRUMENT_UNUSED: it is not in the song", _ {
			FakeLister lister;
			deluge::storage::browse::PresetWalk walk;
			walk.arm(lister, "SYNTHS", true, OutputType::SYNTH, Availability::INSTRUMENT_UNUSED);
			(void)walk.tick();
			lister.land_entries("SYNTHS", {{"A.XML", false, false, kLive}, {"B.XML"}});
			expect(walk.tick()).to_be_false();
			expect(file_of(walk.result())).to_equal(std::string{"A.XML"});
			expect(walk.result()->inSong).to_be_false();
		});

		it("fails NO_FURTHER_FILES_THIS_DIRECTION when nothing anywhere is usable", _ {
			FakeLister lister;
			deluge::storage::browse::PresetWalk walk;
			walk.arm(lister, "SYNTHS", true, OutputType::SYNTH, Availability::INSTRUMENT_UNUSED);
			(void)walk.tick();
			lister.land_entries("SYNTHS", {{"A.XML", false, true, kLive}});
			expect(walk.tick()).to_be_false();
			expect(error_of(walk.result())).to_equal(static_cast<int>(Error::NO_FURTHER_FILES_THIS_DIRECTION));
		});

		it("runs on through every listing that lands at once, in one tick", _ {
			FakeLister lister;
			lister.answers = {{"SYNTHS", {{"EMPTY", true}, {"FULL", true}}},
			                  {"SYNTHS/EMPTY", {}},
			                  {"SYNTHS/FULL", {{"P.XML"}}}};
			deluge::storage::browse::PresetWalk walk;
			walk.arm(lister, "SYNTHS", true, OutputType::SYNTH, Availability::ANY);
			expect(walk.tick()).to_be_false();
			expect(dir_of(walk.result())).to_equal(std::string{"SYNTHS/FULL"});
			expect(lister.requested.size()).to_equal(std::size_t{4});
		});

		it("waits while the lister waits, and fails with the lister's error", _ {
			FakeLister lister;
			deluge::storage::browse::PresetWalk walk;
			walk.arm(lister, "SYNTHS", true, OutputType::SYNTH, Availability::ANY);
			expect(walk.tick()).to_be_true();
			expect(walk.running()).to_be_true();
			lister.fail(static_cast<int16_t>(Error::SD_CARD));
			expect(walk.tick()).to_be_false();
			expect(error_of(walk.result())).to_equal(static_cast<int>(Error::SD_CARD));
		});

		it("counts a subfolder past kMaxDepth as a give-up and carries on past it", _ {
			FakeLister lister;
			deluge::storage::browse::PresetWalk walk;
			walk.arm(lister, "S", true, OutputType::SYNTH, Availability::ANY);
			std::string dir = "S";
			for (int level = 1; level < deluge::storage::browse::PresetWalk::kMaxDepth; ++level) {
				(void)walk.tick();
				lister.land_entries(dir, {{"D", true}});
				dir += "/D";
			}
			(void)walk.tick();
			lister.land_entries(dir, {{"D", true}}); // the deepest level: its subfolder is not entered
			expect(walk.tick()).to_be_false();
			expect(walk.depthGiveUps()).to_equal(1);
			expect(walk.maxDepthReached()).to_equal(deluge::storage::browse::PresetWalk::kMaxDepth);
			expect(error_of(walk.result())).to_equal(static_cast<int>(Error::NO_FURTHER_FILES_THIS_DIRECTION));
		});
	});

	context("ConfirmPreset", _ {
		it("lists the named preset's folder with the song's synths, no folders, and lands on it when usable", _ {
			FakeLister lister;
			auto c = confirm_on(lister, "B", Availability::INSTRUMENT_UNUSED);
			expect(c.tick()).to_be_true();
			expect(lister.requested.back().path).to_equal(std::string{"SYNTHS"});
			expect(lister.requested.back().allow_folders).to_be_false();
			expect(static_cast<int>(lister.requested.back().song_instruments))
			    .to_equal(static_cast<int>(SongInstruments::SYNTH));
			lister.land_entries("SYNTHS", {{"A.XML"}, {"B.XML"}, {"C.XML"}});
			expect(c.tick()).to_be_false();
			expect(file_of(c.result())).to_equal(std::string{"B.XML"});
			expect(dir_of(c.result())).to_equal(std::string{"SYNTHS"});
		});

		it("lands on the next usable one after it", _ {
			FakeLister lister;
			auto c = confirm_on(lister, "B", Availability::INSTRUMENT_UNUSED);
			lister.land_entries("SYNTHS", {{"A.XML"}, {"B.XML", false, true, kLive}, {"C.XML"}});
			expect(c.tick()).to_be_false();
			expect(file_of(c.result())).to_equal(std::string{"C.XML"});
		});

		it("lands on the next one after where a missing name sorts", _ {
			FakeLister lister;
			auto c = confirm_on(lister, "BB", Availability::INSTRUMENT_UNUSED);
			lister.land_entries("SYNTHS", {{"A.XML"}, {"B.XML"}, {"C.XML"}});
			expect(c.tick()).to_be_false();
			expect(file_of(c.result())).to_equal(std::string{"C.XML"});
		});

		it("wraps to the folder's first usable one when none after it is", _ {
			FakeLister lister;
			auto c = confirm_on(lister, "C", Availability::INSTRUMENT_UNUSED);
			lister.land_entries("SYNTHS", {{"A.XML", false, true, kLive}, {"B.XML"}, {"C.XML", false, true, kLive}});
			expect(c.tick()).to_be_false();
			expect(file_of(c.result())).to_equal(std::string{"B.XML"});
		});

		it("walks the whole type when the folder holds nothing usable", _ {
			FakeLister lister;
			auto c = confirm_on(lister, "B", Availability::INSTRUMENT_UNUSED);
			lister.land_entries("SYNTHS", {{"B.XML", false, true, kLive}});
			expect(c.tick()).to_be_true();
			expect(lister.requested.size()).to_equal(std::size_t{2});
			expect(lister.requested.back().path).to_equal(std::string{"SYNTHS"});
			expect(lister.requested.back().allow_folders).to_be_true();
			lister.land_entries("SYNTHS", {{"B.XML", false, true, kLive}, {"SUB", true}});
			expect(c.tick()).to_be_true();
			lister.land_entries("SYNTHS/SUB", {{"DEEP.XML"}});
			expect(c.tick()).to_be_false();
			expect(dir_of(c.result())).to_equal(std::string{"SYNTHS/SUB"});
			expect(file_of(c.result())).to_equal(std::string{"DEEP.XML"});
		});

		it("walks the whole type from its root when the folder does not exist", _ {
			FakeLister lister;
			deluge::storage::browse::ConfirmPreset c;
			c.arm(lister, {.walk = deluge::storage::AcquireWalk::Confirm,
			               .outputType = OutputType::KIT,
			               .availability = Availability::ANY,
			               .dirPath = "KITS/GONE",
			               .name = "X"});
			(void)c.tick();
			lister.fail(static_cast<int16_t>(Error::FOLDER_DOESNT_EXIST));
			expect(c.tick()).to_be_true();
			expect(lister.requested.back().path).to_equal(std::string{"KITS"});
			expect(lister.requested.back().allow_folders).to_be_true();
			lister.land_entries("KITS", {{"K.XML"}});
			expect(c.tick()).to_be_false();
			expect(file_of(c.result())).to_equal(std::string{"K.XML"});
		});

		it("runs on into the whole-type walk in the same tick when its listings land at once", _ {
			FakeLister lister;
			lister.answers = {{"SYNTHS", {{"B.XML", false, true, kLive}}}};
			auto c = confirm_on(lister, "B", Availability::INSTRUMENT_UNUSED);
			lister.answers["SYNTHS"] = {{"B.XML", false, true, kLive}, {"SUB", true}};
			lister.answers["SYNTHS/SUB"] = {{"DEEP.XML"}};
			expect(c.tick()).to_be_false();
			expect(file_of(c.result())).to_equal(std::string{"DEEP.XML"});
		});

		it("fails with any other lister error", _ {
			FakeLister lister;
			auto c = confirm_on(lister, "B", Availability::ANY);
			lister.fail(static_cast<int16_t>(Error::SD_CARD));
			expect(c.tick()).to_be_false();
			expect(error_of(c.result())).to_equal(static_cast<int>(Error::SD_CARD));
		});
	});

	context("PresetNavigation", _ {
		it("lists the old preset's folder with the song's synths, no folders, and steps one on either way", _ {
			Scope scope;
			scope.song.clip->activeIfNoSolo = false; // the old synth stays listed
			const uint64_t old = id_of(scope.song.instrument);
			const std::vector<FakeEntry> folder{{"A.XML"}, {"B.XML", false, true, old}, {"C.XML"}};
			FakeLister lister;
			auto forward = turn_on(lister, "B", 1, scope.song.instrument);
			expect(lister.requested.back().path).to_equal(std::string{"SYNTHS"});
			expect(lister.requested.back().allow_folders).to_be_false();
			expect(static_cast<int>(lister.requested.back().song_instruments))
			    .to_equal(static_cast<int>(SongInstruments::SYNTH));
			expect(forward.tick()).to_be_true();
			lister.land_entries("SYNTHS", folder);
			expect(forward.tick()).to_be_false();
			expect(file_of(forward.result())).to_equal(std::string{"C.XML"});
			auto back = turn_on(lister, "B", -1, scope.song.instrument);
			lister.land_entries("SYNTHS", folder);
			expect(back.tick()).to_be_false();
			expect(file_of(back.result())).to_equal(std::string{"A.XML"});
		});

		it("steps from where the old name sorts when its instrument, playing in the session, is left out", _ {
			Scope scope;
			const uint64_t old = id_of(scope.song.instrument);
			const std::vector<FakeEntry> folder{{"A.XML"}, {"B.XML", false, true, old}, {"C.XML"}};
			FakeLister lister;
			auto forward = turn_on(lister, "B", 1, scope.song.instrument);
			lister.land_entries("SYNTHS", folder);
			expect(forward.tick()).to_be_false();
			expect(file_of(forward.result())).to_equal(std::string{"C.XML"});
			auto back = turn_on(lister, "B", -1, scope.song.instrument);
			lister.land_entries("SYNTHS", folder);
			expect(back.tick()).to_be_false();
			expect(file_of(back.result())).to_equal(std::string{"A.XML"});
		});

		it("skips presets in the song under INSTRUMENT_UNUSED, and lands on them otherwise", _ {
			Scope scope;
			const std::vector<FakeEntry> folder{{"A.XML"}, {"B.XML", false, true, kLive}, {"C.XML"}};
			FakeLister lister;
			auto skipping = turn_on(lister, "A", 1, nullptr, Availability::INSTRUMENT_UNUSED);
			lister.land_entries("SYNTHS", folder);
			expect(skipping.tick()).to_be_false();
			expect(file_of(skipping.result())).to_equal(std::string{"C.XML"});
			auto landing = turn_on(lister, "A", 1, nullptr);
			lister.land_entries("SYNTHS", folder);
			expect(landing.tick()).to_be_false();
			expect(file_of(landing.result())).to_equal(std::string{"B.XML"});
			expect(landing.result()->inSong).to_be_true();
		});

		it("wraps past the folder's end to its start, a wrap main makes by reading again, which a pile does not carry", _ {
			Scope scope;
			FakeLister lister;
			auto n = turn_on(lister, "C", 1, nullptr);
			lister.land_entries("SYNTHS", {{"A.XML"}, {"B.XML"}, {"C.XML"}});
			expect(n.tick()).to_be_false();
			expect(file_of(n.result())).to_equal(std::string{"A.XML"});
			expect(n.landing().has_value()).to_be_true();
			expect(n.landing()->landed).to_equal(std::string{"A.XML"});
			expect(n.landing()->dirPath).to_equal(std::string{"SYNTHS"});
			expect(n.landing()->wraps).to_equal(0);
		});

		it("moves a pile by all its detents from a landing found by name", _ {
			Scope scope;
			FakeLister lister;
			auto n = turn_on(lister, "A", 2, nullptr, Availability::ANY,
			                 deluge::storage::NavigationPile{.dirPath = "SYNTHS/PILE", .landed = "B.XML"});
			expect(lister.requested.back().path).to_equal(std::string{"SYNTHS/PILE"});
			lister.land_entries("SYNTHS/PILE", {{"A.XML"}, {"B.XML"}, {"C.XML"}, {"D.XML"}, {"E.XML"}});
			expect(n.tick()).to_be_false();
			expect(file_of(n.result())).to_equal(std::string{"D.XML"});
		});

		it("moves a pile from a landing found by its instrument", _ {
			Scope scope;
			auto* const landed = reinterpret_cast<Instrument*>(static_cast<uintptr_t>(kLive));
			FakeLister lister;
			auto n = turn_on(lister, "A", -1, nullptr, Availability::ANY,
			                 deluge::storage::NavigationPile{.dirPath = "SYNTHS", .landed = "C.XML",
			                                                 .landedInstrument = landed});
			lister.land_entries("SYNTHS", {{"A.XML"}, {"B.XML", false, false, kLive}, {"C.XML"}});
			expect(n.tick()).to_be_false();
			expect(file_of(n.result())).to_equal(std::string{"A.XML"});
		});

		it("steps one on from where a gone landing's name sorts", _ {
			Scope scope;
			FakeLister lister;
			auto n = turn_on(lister, "A", 3, nullptr, Availability::ANY,
			                 deluge::storage::NavigationPile{.dirPath = "SYNTHS", .landed = "BB.XML"});
			lister.land_entries("SYNTHS", {{"A.XML"}, {"B.XML"}, {"C.XML"}, {"D.XML"}});
			expect(n.tick()).to_be_false();
			expect(file_of(n.result())).to_equal(std::string{"C.XML"});
		});

		it("lands back on the old preset when every other one is in the song, as main's second read of the folder does", _ {
			Scope scope;
			scope.song.clip->activeIfNoSolo = false; // the old synth stays listed
			FakeLister lister;
			auto n = turn_on(lister, "A", 1, scope.song.instrument, Availability::INSTRUMENT_UNUSED);
			lister.land_entries("SYNTHS", {{"A.XML", false, true, id_of(scope.song.instrument)},
			                               {"B.XML", false, true, kLive},
			                               {"C.XML", false, true, kLive}});
			expect(n.tick()).to_be_false();
			expect(file_of(n.result())).to_equal(std::string{"A.XML"});
		});

		it("steps one on from a landing that has since started playing in the session", _ {
			Scope scope;
			FakeLister lister;
			auto n = turn_on(lister, "A", 2, nullptr, Availability::ANY,
			                 deluge::storage::NavigationPile{
			                     .dirPath = "SYNTHS", .landed = "B.XML", .landedInstrument = scope.song.instrument});
			lister.land_entries(
			    "SYNTHS", {{"A.XML"}, {"B.XML", false, true, id_of(scope.song.instrument)}, {"C.XML"}, {"D.XML"}});
			expect(n.tick()).to_be_false();
			expect(file_of(n.result())).to_equal(std::string{"C.XML"});
		});

		it("gets out of a folder holding only the old preset", _ {
			Scope scope;
			scope.song.clip->activeIfNoSolo = false;
			FakeLister lister;
			auto n = turn_on(lister, "B", 1, scope.song.instrument);
			lister.land_entries("SYNTHS", {{"B.XML", false, true, id_of(scope.song.instrument)}});
			expect(n.tick()).to_be_false();
			expect(error_of(n.result())).to_equal(static_cast<int>(Error::NO_ERROR_BUT_GET_OUT));
			expect(n.landing().has_value()).to_be_false();
		});

		it("waits while the lister waits, and fails with the lister's error", _ {
			Scope scope;
			FakeLister lister;
			auto n = turn_on(lister, "A", 1, nullptr);
			expect(n.tick()).to_be_true();
			lister.fail(static_cast<int16_t>(Error::SD_CARD));
			expect(n.tick()).to_be_false();
			expect(error_of(n.result())).to_equal(static_cast<int>(Error::SD_CARD));
		});
	});

	context("SlotNameScan", _ {
		it("lists the folder's files and the song's synths, no folders, and names the slot after the highest", _ {
			FakeLister lister;
			deluge::storage::browse::SlotNameScan scan;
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
			deluge::storage::browse::SlotNameScan scan;
			scan.arm(lister, "KITS", OutputType::KIT);
			lister.land_entries("KITS", {{"KIT007.XML"}, {"KIT012.XML"}});
			expect(scan.tick()).to_be_false();
			expect(scan.result().value_or("")).to_equal(std::string{"KIT013"});
		});

		it("names the first slot in a folder with nothing before the numbered names", _ {
			FakeLister lister;
			deluge::storage::browse::SlotNameScan scan;
			scan.arm(lister, "SYNTHS", OutputType::SYNTH);
			lister.land_entries("SYNTHS", {{"ZED.XML"}});
			expect(scan.tick()).to_be_false();
			expect(scan.result().value_or("")).to_equal(deluge::ui::scenes::browser::next_slot_name({}, "SYNT"));
		});

		it("keeps waiting while the lister waits, and fails with the lister's error", _ {
			FakeLister lister;
			deluge::storage::browse::SlotNameScan scan;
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
