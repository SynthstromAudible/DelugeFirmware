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

/// @file
/// @brief The serialization bench list's cases decode their documents: each case's record, written back out, is the
///        document it decodes.

#include "bench/serialization_cases.h"

#include "project/midi_settings_codec.h"

#include <cstddef>
#include <string>

#include "cppspec.hpp"

using deluge::bench::SettingsBackend;
using deluge::bench::SettingsDecodeCase;
using deluge::bench::SettingsFile;

namespace {

/// One block of one decode on case @p F, @p B: its record written back out.
template <SettingsFile F, SettingsBackend B>
std::string decoded_once() {
	SettingsDecodeCase<F, B> decode;
	decode.setup(1);
	decode.block(1);
	return decode.last_decoded();
}

} // namespace

// clang-format off
describe serialization_cases("the serialization bench list's cases", ${
	it("each serialization case decodes its document", _ {
		const std::string mappings{deluge::bench::settings_document(SettingsFile::Mappings)};
		const std::string device{deluge::bench::settings_document(SettingsFile::Device)};
		expect(decoded_once<SettingsFile::Mappings, SettingsBackend::Tree>()).to_equal(mappings);
		expect(decoded_once<SettingsFile::Mappings, SettingsBackend::Stream>()).to_equal(mappings);
		expect(decoded_once<SettingsFile::Device, SettingsBackend::Tree>()).to_equal(device);
		expect(decoded_once<SettingsFile::Device, SettingsBackend::Stream>()).to_equal(device);
	});

	it("the mappings document holds 64 bindings", _ {
		const auto mappings = deluge::project::decode_midi_mappings_json(
		    deluge::bench::settings_document(SettingsFile::Mappings));
		expect(mappings.has_value() ? mappings->value.bindings.size() : std::size_t{0}).to_equal(std::size_t{64});
	});
});
// clang-format on

CPPSPEC_SPEC(serialization_cases)
