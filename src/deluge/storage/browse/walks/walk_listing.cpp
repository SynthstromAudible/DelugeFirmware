#include "storage/browse/walks/walk_listing.h"

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/lister.h"
#include "gui/ui/shell_host/shell_host.h"
#include "model/instrument/instrument.h"
#include "model/song/song.h"
#include "ui/scenes/bind/ports/lister.h"
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::gui::shell_host {

using deluge::ui::scenes::bind::FolderListing;
using deluge::ui::scenes::bind::ListingSpec;
using deluge::ui::scenes::bind::SongInstruments;

ListingSpec walk_spec(std::string_view dir, OutputType type, bool folders, bool songInstruments) {
	SongInstruments which = SongInstruments::NONE;
	if (songInstruments) {
		switch (type) {
		case OutputType::KIT:
			which = SongInstruments::KIT;
			break;
		case OutputType::MIDI_OUT:
			which = SongInstruments::MIDI;
			break;
		default:
			which = SongInstruments::SYNTH;
			break;
		}
	}
	return ListingSpec{.path = std::string{dir}, .allow_folders = folders, .song_instruments = which};
}

void drop_unavailable(FolderListing& listing, Availability requirement) {
	if (requirement == Availability::ANY) {
		return;
	}
	for (std::size_t i = listing.size(); i-- > 0;) {
		const auto entry = listing.at(i);
		if (!entry.has_value() || entry->instrument == 0 || !entry->in_song) {
			continue;
		}
		const bool unavailable =
		    requirement == Availability::INSTRUMENT_UNUSED
		    || (currentSong != nullptr
		        && currentSong->doesOutputHaveActiveClipInSession(instrument_of(entry->instrument)));
		if (unavailable) {
			listing.erase(i);
		}
	}
}

WalkHit hit_of(const FolderListing& listing, std::size_t index) {
	const auto entry = listing.at(index);
	return WalkHit{.dir = std::string{listing.dir()},
	               .fileName = std::string{entry->name},
	               .instrument = instrument_of(entry->instrument),
	               .inSong = entry->in_song};
}

} // namespace deluge::gui::shell_host
