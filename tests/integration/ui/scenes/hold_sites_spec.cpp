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
// Each hold of the render a record operation or a record edit makes, timed under its own site: the source line that
// opened it.

#include "memory/heaps.h"
#include "model/topology/track_table.h"
#include "playback/move_section.h"
#include "project/edit_guard.h"

#include <cstdint>
#include <string_view>
#include <utility>

#include "cppspec.hpp"

class Song;

namespace {

using deluge::playback::MaskedSpan;

/// How many spans the site @p name at @p line of this file has recorded so far.
uint32_t site_count(const char* name, uint32_t line) {
	static std::string_view wanted;
	static uint32_t wanted_line;
	static uint32_t found;
	wanted = name;
	wanted_line = line;
	found = 0;
	MaskedSpan::forEachSite([](const MaskedSpan::Site& each) {
		if (std::string_view{each.name} == wanted && each.file != nullptr && std::string_view{each.file} == __FILE__
		    && each.line == wanted_line) {
			found = each.count;
		}
	});
	return found;
}

/// How many spans the site named @p name, kept with no file, has recorded so far.
uint32_t named_count(const char* name) {
	static std::string_view wanted;
	static uint32_t found;
	wanted = name;
	found = 0;
	MaskedSpan::forEachSite([](const MaskedSpan::Site& each) {
		if (std::string_view{each.name} == wanted && each.file == nullptr) {
			found = each.count;
		}
	});
	return found;
}

/// Opens a record operation with no song, which only holds the render off: at @return's line.
uint32_t open_operation() {
	const uint32_t line = __LINE__ + 1;
	const deluge::model::RecordOperation operation{static_cast<::Song*>(nullptr)};
	return line;
}

/// Opens one record operation inside another: the outer one's line, then the inner one's.
std::pair<uint32_t, uint32_t> open_nested_operations() {
	const uint32_t outer_line = __LINE__ + 1;
	const deluge::model::RecordOperation outer{static_cast<::Song*>(nullptr)};
	const uint32_t inner_line = __LINE__ + 1;
	const deluge::model::RecordOperation inner{static_cast<::Song*>(nullptr)};
	return {outer_line, inner_line};
}

/// Opens a record operation that holds nothing of its own: at @return's line.
uint32_t open_unheld_operation() {
	const uint32_t line = __LINE__ + 1;
	const deluge::model::RecordOperation operation{static_cast<::Song*>(nullptr), deluge::model::RenderHold::None};
	return line;
}

/// Opens a held record operation inside one that holds nothing: the outer one's line, then the inner one's.
std::pair<uint32_t, uint32_t> open_held_in_unheld() {
	const uint32_t outer_line = __LINE__ + 1;
	const deluge::model::RecordOperation outer{static_cast<::Song*>(nullptr), deluge::model::RenderHold::None};
	const uint32_t inner_line = __LINE__ + 1;
	const deluge::model::RecordOperation inner{static_cast<::Song*>(nullptr)};
	return {outer_line, inner_line};
}

/// Opens a record hold: at @return's line.
uint32_t open_record_hold() {
	const uint32_t line = __LINE__ + 1;
	const deluge::project::EditGuard guard{deluge::project::ModelEdit::Records};
	return line;
}

} // namespace

// clang-format off
describe hold_sites("each hold of the render, timed under its site", ${
	it("times a record operation under its own site", _ {
		const uint32_t line = open_operation();
		const uint32_t before = site_count("record-op", line);
		(void)open_operation();
		expect(site_count("record-op", line)).to_equal(before + 1);
	});

	it("times only the outermost operation", _ {
		const auto [outer, inner] = open_nested_operations();
		const uint32_t outer_before = site_count("record-op", outer);
		const uint32_t inner_before = site_count("record-op", inner);
		(void)open_nested_operations();
		expect(site_count("record-op", outer)).to_equal(outer_before + 1);
		expect(site_count("record-op", inner)).to_equal(inner_before);
	});

	it("times no operation that holds nothing", _ {
		const uint32_t line = open_unheld_operation();
		const uint32_t before = site_count("record-op", line);
		(void)open_unheld_operation();
		expect(site_count("record-op", line)).to_equal(before);
	});

	it("times a held operation inside one that holds nothing", _ {
		const auto [outer, inner] = open_held_in_unheld();
		const uint32_t before = site_count("record-op", inner);
		(void)open_held_in_unheld();
		expect(site_count("record-op", inner)).to_equal(before + 1);
	});

	it("times nothing on the render", _ {
		const uint32_t line = open_operation();
		const uint32_t before = site_count("record-op", line);
		deluge::memory::noteRenderBlock(true);
		(void)open_operation();
		deluge::memory::noteRenderBlock(false);
		expect(site_count("record-op", line)).to_equal(before);
	});

	it("times a record hold under its own site", _ {
		const uint32_t line = open_record_hold();
		const uint32_t before = site_count("edit:records", line);
		const uint32_t nodes = named_count("edit:nodes");
		(void)open_record_hold();
		expect(site_count("edit:records", line)).to_equal(before + 1);
		expect(named_count("edit:nodes")).to_equal(nodes);
	});

	it("counts the sites it could not keep", _ {
		const uint32_t dropped = MaskedSpan::droppedSites();
		for (uint32_t line = 1; line <= MaskedSpan::kSpanSites + 1; line++) {
			MaskedSpan::record("hold-sites-spec", 1, nullptr, 100'000 + line);
		}
		expect(MaskedSpan::droppedSites()).to_be_greater_than(dropped);
	});
});
// clang-format on

CPPSPEC_SPEC(hold_sites)
