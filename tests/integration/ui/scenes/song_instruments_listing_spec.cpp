/// @file
/// @brief A scene listing that shows the song's instruments beside the card's files, as the preset load browser lists:
///        a saved instrument's entry stands for its file, an unsaved one is listed with no file behind it, a
///        hibernating one is listed too, and another type's or another folder's are not. On
///        `tests/fixtures/card-preset-load.card`.

#include "support/preset_card.h"
#include "support/song_fixture.h"

#include "gui/ui/shell_host/shell_host.h"
#include "model/song/song.h"
#include "processing/sound/sound_instrument.h"
#include "storage/storage_manager.h"
#include "ui/scenes/bind/ports/catalogue.h"

#include "cppspec.hpp"

#include <optional>
#include <string>
#include <string_view>

#include "support/spec_main.h"

namespace {

namespace fx = deluge::ui::scenes::spec;
using deluge::ui::scenes::bind::CatalogueEntry;
using deluge::ui::scenes::bind::ListingSpec;
using deluge::ui::scenes::bind::SongInstruments;

/// @brief A synth song on SYNTHS/SYNT000 with an unsaved synth ZED, a synth in another folder, and a hibernating
///        SYNT001; current for the example. The catalogue is claimed for it.
struct Scope {
	fx::SongFixture song = fx::make_synth_song();
	Song* const saved = currentSong;
	const int owner = 0;
	Scope() {
		fx::write_load_presets();
		song.instrument->name = "SYNT000";
		song.instrument->dirPath = "SYNTHS";
		song.instrument->mightExistOnCard = true; // its file is on the card
		fx::add_session_synth(song, "ZED")->mightExistOnCard = false;
		fx::add_session_synth(song, "LEAD1")->dirPath = "SYNTHS/LEADS";
		ParamManagerForTimeline params;
		auto* sleeper = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
		sleeper->dirPath = "SYNTHS";
		sleeper->name = "SYNT001";
		sleeper->setupAsDefaultSynth(&params);
		song.song->live.param_backup.backUp(sleeper, nullptr, &params, true);
		song.song->addOutput(sleeper);
		song.song->moveInstrumentToHibernationList(sleeper);
		fx::make_current(song.song);
		(void)deluge::gui::shell_host::catalogue().claim(&owner);
	}
	~Scope() {
		deluge::gui::shell_host::catalogue().release(&owner);
		fx::make_current(saved);
	}
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;
};

/// @return The listed entry named @p name, bare or with its extension, or none.
std::optional<CatalogueEntry> entry_named(std::string_view name) {
	auto& catalogue = deluge::gui::shell_host::catalogue();
	for (std::size_t i = 0; i < catalogue.count(); ++i) {
		const std::optional<CatalogueEntry> e = catalogue.entry(i);
		if (e && (e->name == name || (e->name.starts_with(name) && e->name.substr(name.size()) == ".XML"))) {
			return e;
		}
	}
	return std::nullopt;
}

/// @return How many listed entries are named @p name, bare or with its extension.
std::size_t entries_named(std::string_view name) {
	auto& catalogue = deluge::gui::shell_host::catalogue();
	std::size_t n = 0;
	for (std::size_t i = 0; i < catalogue.count(); ++i) {
		const std::optional<CatalogueEntry> e = catalogue.entry(i);
		if (e && (e->name == name || (e->name.starts_with(name) && e->name.substr(name.size()) == ".XML"))) {
			++n;
		}
	}
	return n;
}

} // namespace

// clang-format off
describe song_instruments_listing("a listing with the song's instruments", $ {
	it("lists the song's synths of the folder beside its files, once each, an unsaved one with no file behind it", _ {
		Scope scope;
		const auto out = deluge::gui::shell_host::catalogue().list(
		    ListingSpec{.path = "SYNTHS", .song_instruments = SongInstruments::SYNTH});
		expect(out.error.has_value()).to_be_false();
		const std::optional<CatalogueEntry> own = entry_named("SYNT000");
		expect(own.has_value()).to_be_true();
		expect(own->in_song).to_be_true();
		expect(own->maybe_on_card).to_be_true();
		expect(entries_named("SYNT000")).to_equal(std::size_t{1});
		const std::optional<CatalogueEntry> unsaved = entry_named("ZED");
		expect(unsaved.has_value()).to_be_true();
		expect(unsaved->in_song).to_be_true();
		expect(unsaved->maybe_on_card).to_be_false();
		const std::optional<CatalogueEntry> asleep = entry_named("SYNT001");
		expect(asleep.has_value()).to_be_true();
		expect(asleep->in_song).to_be_true();
		expect(entries_named("SYNT001")).to_equal(std::size_t{1});
		const std::optional<CatalogueEntry> file = entry_named("SYNT002");
		expect(file.has_value()).to_be_true();
		expect(file->in_song).to_be_false();
		expect(entry_named("LEAD1").has_value()).to_be_false();
	});

	it("lists the card's files alone when it is not asked for the song's instruments, or for another type's", _ {
		Scope scope;
		(void)deluge::gui::shell_host::catalogue().list(ListingSpec{.path = "SYNTHS"});
		expect(entry_named("ZED").has_value()).to_be_false();
		expect(entry_named("SYNT000")->in_song).to_be_false();
		(void)deluge::gui::shell_host::catalogue().list(
		    ListingSpec{.path = "SYNTHS", .song_instruments = SongInstruments::KIT});
		expect(entry_named("ZED").has_value()).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(song_instruments_listing_spec, song_instruments_listing)
