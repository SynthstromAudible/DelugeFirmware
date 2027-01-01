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

#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/unrecorded.h"

#include <cppspec.hpp>

import deluge.project.takes;

using deluge::project::ClipId;
using deluge::project::kUnrecorded;
using deluge::project::Shared;
using deluge::project::TakeKey;
using deluge::project::TakeKind;
using deluge::project::TakeMark;
using deluge::project::takes_back;
using deluge::project::TakeStore;

namespace {

[[nodiscard]] TakeKey take_of(uint32_t clip) {
	return TakeKey{.kind = TakeKind::Take, .clip = ClipId{clip}};
}

[[nodiscard]] TakeMark mark(uint32_t serial) {
	return TakeMark{.serial = serial};
}

} // namespace

// clang-format off
describe takes("what each recording pass began, as records", ${
	it("records a take mark by kind and clip", _ {
		TakeStore store;
		*store.write(take_of(3), kUnrecorded) = mark(7);
		*store.write(TakeKey{.kind = TakeKind::Overdub, .clip = ClipId{3}}, kUnrecorded) = mark(8);
		expect(store.find(take_of(3))->serial).to_equal(7U);
		expect(store.find(TakeKey{.kind = TakeKind::Overdub, .clip = ClipId{3}})->serial).to_equal(8U);
		expect(store.contains(take_of(4))).to_be_false();
	});

	it("restores a mark erased", _ {
		TakeStore store;
		*store.write(take_of(3), kUnrecorded) = mark(7);
		const Shared<TakeMark> held = store.version(take_of(3));
		store.erase(take_of(3), kUnrecorded);
		expect(store.contains(take_of(3))).to_be_false();
		store.restore(take_of(3), held, kUnrecorded);
		expect(store.find(take_of(3))->serial).to_equal(7U);
	});

	it("starts with no marks, as a loaded song's store does", _ {
		const TakeStore store;
		expect(store.size()).to_equal(0UZ);
		expect(store.contains(take_of(3))).to_be_false();
	});

	it("takes back what a mark began when it goes or an older one comes back", _ {
		const TakeMark newer = mark(9);
		const TakeMark older = mark(4);
		expect(takes_back(&newer, nullptr)).to_be_true();
		expect(takes_back(&newer, &older)).to_be_true();
		expect(takes_back(nullptr, &newer)).to_be_false();
		expect(takes_back(&older, &newer)).to_be_false();
	});

	it("takes nothing back between equal serials, or with no mark either side", _ {
		const TakeMark one = mark(5);
		const TakeMark same = mark(5);
		expect(takes_back(&one, &same)).to_be_false();
		expect(takes_back(nullptr, nullptr)).to_be_false();
	});
});
// clang-format on

CPPSPEC_SPEC(takes)
