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

#include "gui/ui/shell_host/walks/preset_walk.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/walks/walk_listing.h"
#include "ui/scenes/bind/ports/lister.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string_view>
#include <utility>

namespace deluge::gui {

using deluge::gui::shell_host::drop_unavailable;
using deluge::gui::shell_host::hit_of;
using deluge::gui::shell_host::walk_spec;
using deluge::ui::scenes::bind::FolderListing;
using deluge::ui::scenes::bind::ListerPoll;

void PresetWalk::arm(deluge::ui::scenes::bind::Lister& lister, std::string_view startDir, bool songInstruments,
                     OutputType outputType, Availability availability) {
	lister_ = &lister;
	songInstruments_ = songInstruments;
	outputType_ = outputType;
	availability_ = availability;
	result_ = std::unexpected{Error::NO_FURTHER_FILES_THIS_DIRECTION};
	frames_ = {};
	frames_[0] = Frame{.dir = std::string{startDir}};
	depth_ = 1;
	maxDepthReached_ = 1;
	reReads_ = 0;
	depthGiveUps_ = 0;
	request();
}

void PresetWalk::request() {
	lister_->request(walk_spec(frames_[depth_ - 1].dir, outputType_, /*folders=*/true, songInstruments_));
	phase_ = WalkPhase::Read;
}

bool PresetWalk::tick() {
	// On through every listing that lands at once (before boot, where the open is direct): only one the channel has
	// not answered ends the pass.
	while (phase_ == WalkPhase::Read) {
		switch (lister_->poll()) {
		case ListerPoll::Idle:
		case ListerPoll::Waiting:
			return true;
		case ListerPoll::Failed:
			fail(static_cast<Error>(lister_->outcome().error.value_or(static_cast<int16_t>(Error::UNSPECIFIED))));
			return false;
		case ListerPoll::Landed:
			scan(lister_->take());
			break;
		}
	}
	return false;
}

void PresetWalk::scan(FolderListing listing) {
	drop_unavailable(listing, availability_);
	Frame& frame = frames_[depth_ - 1];
	// The files first, only on the level's first listing: a level listed again on the way back up offered its files
	// before it went down.
	std::size_t i = 0;
	if (frame.resumeAfter.empty()) {
		for (std::size_t f = 0; f < listing.size(); ++f) {
			if (!listing.at(f)->folder) {
				result_ = hit_of(listing, f);
				phase_ = WalkPhase::Done;
				return;
			}
		}
	}
	else {
		const auto hit = listing.search(frame.resumeAfter);
		i = hit.index + (hit.exact ? 1 : 0);
	}
	// The next subfolder in sort order.
	for (; i < listing.size(); ++i) {
		const auto entry = listing.at(i);
		if (!entry->folder) {
			continue;
		}
		frame.resumeAfter = std::string{entry->name};
		if (depth_ >= kMaxDepth) {
			++depthGiveUps_; // counted, and the search carries on past it
			continue;
		}
		frame.anyMoreForLater = false;
		for (std::size_t later = i + 1; later < listing.size(); ++later) {
			if (listing.at(later)->folder) {
				frame.anyMoreForLater = true;
				break;
			}
		}
		frames_[depth_] = Frame{.dir = frame.dir + "/" + std::string{entry->name}};
		++depth_;
		maxDepthReached_ = std::max(maxDepthReached_, depth_);
		request();
		return;
	}
	up();
}

void PresetWalk::up() {
	while (true) {
		frames_[depth_ - 1] = Frame{};
		--depth_;
		if (depth_ == 0) {
			fail(Error::NO_FURTHER_FILES_THIS_DIRECTION);
			return;
		}
		if (frames_[depth_ - 1].anyMoreForLater) {
			++reReads_;
			request();
			return;
		}
	}
}

void PresetWalk::fail(Error error) {
	result_ = std::unexpected{error};
	phase_ = WalkPhase::Failed;
}

} // namespace deluge::gui
