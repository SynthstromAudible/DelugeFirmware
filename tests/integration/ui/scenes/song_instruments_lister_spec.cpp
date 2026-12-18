/// @file
/// @brief A lister listing that shows the song's instruments beside the card's files, as the preset load browser lists:
///        a saved instrument's entry stands for its file, an unsaved one is listed with no file behind it, a
///        hibernating one is listed too, and another type's or another folder's are not. On
///        `tests/fixtures/card-preset-load.card`.

#include "model/project_bridge/param_held.h"
#include "storage/browse/walks/listing_ids.h"
#include "support/preset_card.h"
#include "support/song_fixture.h"

#include "gui/ui/shell_host/lister.h"
#include "model/song/song.h"
#include "processing/sound/sound_instrument.h"
#include "storage/storage_manager.h"
#include "ui/scenes/bind/ports/lister.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "definitions_cxx.hpp"
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace fx = deluge::ui::scenes::spec;
using deluge::ui::scenes::bind::FolderListing;
using deluge::ui::scenes::bind::ListerPoll;
using deluge::ui::scenes::bind::ListingEntry;
using deluge::ui::scenes::bind::ListingSpec;
using deluge::ui::scenes::bind::SongInstruments;

/// @brief A synth song on SYNTHS/SYNT000 with an unsaved synth ZED, a synth in another folder, and a hibernating
///        SYNT001; current for the example.
struct Scope {
	fx::SongFixture song = fx::make_synth_song();
	Song* const saved = currentSong;
	SoundInstrument* sleeper = nullptr;
	Scope() {
		fx::write_load_presets();
		song.instrument->name = "SYNT000";
		song.instrument->dirPath = "SYNTHS";
		song.instrument->mightExistOnCard = true; // its file is on the card
		fx::add_session_synth(song, "ZED")->mightExistOnCard = false;
		fx::add_session_synth(song, "LEAD1")->dirPath = "SYNTHS/LEADS";
		ParamManagerForTimeline params;
		sleeper = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
		sleeper->dirPath = "SYNTHS";
		sleeper->name = "SYNT001";
		sleeper->setupAsDefaultSynth(&params);
		deluge::bridge::hold_params(sleeper, nullptr, &params, true);
		song.song->addOutput(sleeper);
		song.song->moveInstrumentToHibernationList(sleeper);
		fx::make_current(song.song);
	}
	~Scope() { fx::make_current(saved); }
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;
};

/// @return The listing of @p spec, landed on its first poll as every listing does before boot.
FolderListing listed(const ListingSpec& spec) {
	auto& lister = deluge::gui::shell_host::lister();
	lister.request(spec);
	return lister.poll() == ListerPoll::Landed ? lister.take() : FolderListing{};
}

/// @return @p listing's entries named @p name, bare or with its extension.
std::vector<ListingEntry> named(const FolderListing& listing, std::string_view name) {
	std::vector<ListingEntry> out;
	for (std::size_t i = 0; i < listing.size(); ++i) {
		const ListingEntry e = *listing.at(i);
		if (e.name == name || (e.name.starts_with(name) && e.name.substr(name.size()) == ".XML")) {
			out.push_back(e);
		}
	}
	return out;
}

} // namespace

// clang-format off
describe song_instruments_lister("a lister listing with the song's instruments", $ {
	it("lists the song's synths of the folder beside its files, once each, an unsaved one with no file behind it", _ {
		Scope scope;
		const FolderListing l = listed(ListingSpec{.path = "SYNTHS", .song_instruments = SongInstruments::SYNTH});
		const auto own = named(l, "SYNT000");
		expect(own.size()).to_equal(std::size_t{1});
		expect(own[0].in_song).to_be_true();
		expect(own[0].maybe_on_card).to_be_true();
		const auto unsaved = named(l, "ZED");
		expect(unsaved.size()).to_equal(std::size_t{1});
		expect(unsaved[0].maybe_on_card).to_be_false();
		expect(named(l, "SYNT001").size()).to_equal(std::size_t{1});
		const auto file = named(l, "SYNT002");
		expect(file.size()).to_equal(std::size_t{1});
		expect(file[0].in_song).to_be_false();
		expect(named(l, "LEAD1").empty()).to_be_true();
	});

	it("lists a hibernating instrument as out of the song, as legacy's setupWithInstrument does", _ {
		Scope scope;
		const FolderListing l = listed(ListingSpec{.path = "SYNTHS", .song_instruments = SongInstruments::SYNTH});
		const auto asleep = named(l, "SYNT001");
		expect(asleep.size()).to_equal(std::size_t{1});
		expect(asleep[0].in_song).to_be_false();
		expect(asleep[0].instrument).not_().to_equal(uint64_t{0});
	});

	it("names each song instrument so the host can find it again", _ {
		Scope scope;
		const FolderListing l = listed(ListingSpec{.path = "SYNTHS", .song_instruments = SongInstruments::SYNTH});
		const auto own = named(l, "SYNT000");
		const auto asleep = named(l, "SYNT001");
		expect(static_cast<const void*>(deluge::storage::browse::instrument_of(own[0].instrument)))
		    .to_equal(static_cast<const void*>(scope.song.instrument));
		expect(static_cast<const void*>(deluge::storage::browse::instrument_of(asleep[0].instrument)))
		    .to_equal(static_cast<const void*>(static_cast<Instrument*>(scope.sleeper)));
		expect(deluge::storage::browse::instrument_of(named(l, "SYNT002")[0].instrument)).to_be_null();
	});

	it("lists the card's files alone when it is not asked for the song's instruments, or for another type's", _ {
		Scope scope;
		expect(named(listed(ListingSpec{.path = "SYNTHS"}), "ZED").empty()).to_be_true();
		expect(named(listed(ListingSpec{.path = "SYNTHS"}), "SYNT000")[0].in_song).to_be_false();
		expect(named(listed(ListingSpec{.path = "SYNTHS", .song_instruments = SongInstruments::KIT}), "ZED").empty())
		    .to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(song_instruments_lister_spec, song_instruments_lister)
