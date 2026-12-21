/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "storage/browse/walks/preset_navigation.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/edits/track_edits.h"
#include "model/instrument/instrument.h"
#include "project/topology/ids.h"
#include "storage/browse/walks/listing_ids.h"
#include "storage/browse/walks/walk_listing.h"
#include "storage/preset_acquisition.h"

#include "storage/load/navigation_step.h"
#include "ui/scenes/bind/ports/lister.h"
import std.compat;

using deluge::storage::load::GetOut;
using deluge::storage::load::Land;
using deluge::storage::load::NavigationDecision;
using deluge::storage::load::NavigationItem;

namespace deluge::storage::browse {

using deluge::ui::scenes::bind::FolderListing;
using deluge::ui::scenes::bind::ListerPoll;
using deluge::ui::scenes::bind::ListingSpec;

void PresetNavigation::arm(deluge::ui::scenes::bind::Lister& lister, const deluge::storage::AcquireWalkSpec& spec) {
	lister_ = &lister;
	oldName_ = spec.name + ".XML";
	oldInstrument_ = spec.oldInstrument;
	offset_ = spec.offset;
	skipInSong_ = spec.availability == Availability::INSTRUMENT_UNUSED;
	pile_ = spec.pile;
	landing_.reset();
	result_ = std::unexpected{Error::UNSPECIFIED};
	ListingSpec listing = walk_spec(pile_.has_value() ? pile_->dirPath : spec.dirPath, spec.outputType,
	                                /*folders=*/false, /*songInstruments=*/true);
	// A step back in a preset run wakes the device it started from, which its step holds (spec decision 7)
	if (oldInstrument_ != nullptr && oldInstrument_->id().has_value()) {
		listing.wake_track = deluge::edits::preset_run_origin(deluge::project::TrackId{*oldInstrument_->id()})
		                         .transform([](deluge::project::TrackId id) { return std::to_underlying(id); })
		                         .value_or(0);
	}
	lister_->request(std::move(listing));
	phase_ = Phase::Read;
}

void PresetNavigation::finish(std::expected<WalkHit, Error> result) {
	result_ = std::move(result);
	phase_ = Phase::Done;
}

bool PresetNavigation::tick() {
	if (phase_ != Phase::Read) {
		return false;
	}
	switch (lister_->poll()) {
	case ListerPoll::Idle:
	case ListerPoll::Waiting:
		return true;
	case ListerPoll::Failed:
		finish(std::unexpected{
		    static_cast<Error>(lister_->outcome().error.value_or(static_cast<int16_t>(Error::UNSPECIFIED)))});
		return false;
	case ListerPoll::Landed:
		break;
	}
	decide(lister_->take());
	return false;
}

void PresetNavigation::decide(FolderListing listing) {
	// Whether main's read, which keeps what availability drops until after it has cut the folder at the name, found
	// anything on the name's other side: the name itself counts.
	const std::string& from = pile_.has_value() ? pile_->landed : oldName_;
	const auto raw = listing.search(from);
	const bool otherSide = offset_ >= 0 ? raw.index + (raw.exact ? 1 : 0) > 0 : raw.index < listing.size();
	drop_unavailable(listing, Availability::INSTRUMENT_AVAILABLE_IN_SESSION);
	std::vector<NavigationItem> items;
	items.reserve(listing.size());
	std::optional<int32_t> landed;
	for (std::size_t i = 0; i < listing.size(); ++i) {
		const auto entry = *listing.at(i);
		Instrument* const instrument = instrument_of(entry.instrument);
		items.push_back({.isOld = instrument != nullptr && instrument == oldInstrument_,
		                 .inSong = instrument != nullptr && entry.in_song});
		if (pile_.has_value() && !landed.has_value()) {
			const bool isLanding = pile_->landedInstrument != nullptr
			                           ? instrument == pile_->landedInstrument
			                           : instrument == nullptr && entry.name == pile_->landed;
			if (isLanding) {
				landed = static_cast<int32_t>(i);
			}
		}
	}
	NavigationDecision decision = GetOut{};
	if (landed.has_value()) {
		decision = movePile(items, *landed, offset_, skipInSong_, pile_->wraps);
	}
	else {
		// One preset on from the name moved on from; for a pile whose landing has gone (a file removed meanwhile, or
		// a preset it loaded, since an instrument playing in the session), from that landing's name. The name is passed
		// over when listed, as the read from it never offered it.
		const auto at = listing.search(from);
		decision = decideNavigation(items, static_cast<int32_t>(at.index), at.exact, offset_, skipInSong_, otherSide);
	}
	const Land* land = std::get_if<Land>(&decision);
	if (land == nullptr) {
		finish(std::unexpected{Error::NO_ERROR_BUT_GET_OUT});
		return;
	}
	WalkHit hit = hit_of(listing, static_cast<std::size_t>(land->index));
	landing_ = deluge::storage::NavigationPile{
	    .dirPath = hit.dir, .landed = hit.fileName, .landedInstrument = hit.instrument, .wraps = land->wraps};
	finish(std::move(hit));
}

} // namespace deluge::storage::browse
