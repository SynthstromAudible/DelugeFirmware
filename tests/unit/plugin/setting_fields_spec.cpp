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

#include "plugin/setting_fields.h"

#include "plugin/plugin.h"
#include "plugin/sync_codec.h"
#include "plugin/types/setting.h"
#include "plugin/types/sync.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/value_codec.h"
import deluge.serialization.value;
#include "support/printers/value_printer.h"

#include <array>
#include <cstdint>
#include <string_view>

#include <cppspec.hpp>

namespace {

namespace sch = deluge::serialization::schema;
using deluge::plugin::CodecContext;
using deluge::plugin::SettingInfo;
using deluge::plugin::SettingKind;
using deluge::plugin::SyncLevel;
using deluge::serialization::Value;

struct Delay {
	bool ping_pong{};
	int32_t amount{};
	bool operator==(const Delay&) const = default;
};

inline constexpr std::array kRows{
    SettingInfo{.path = "delay/pingPong", .kind = SettingKind::Bool},
    SettingInfo{.path = "delay/amount", .kind = SettingKind::Integer, .min = 0, .max = 50},
    SettingInfo{.path = "stutter/pingPong", .kind = SettingKind::Bool},
};
inline constexpr std::array kBoth{deluge::plugin::setting<&Delay::ping_pong>(kRows[0]),
                                  deluge::plugin::setting<&Delay::amount>(kRows[1])};
inline constexpr std::array kOne{deluge::plugin::setting<&Delay::ping_pong>(kRows[0])};
inline constexpr std::array kAmount{deluge::plugin::setting<&Delay::amount>(kRows[1])};

struct Synced {
	SyncLevel level{SyncLevel::None};
	bool operator==(const Synced&) const = default;
};
inline constexpr std::array kSyncedFields{
    sch::scalar_with<&Synced::level>("syncLevel", deluge::plugin::kSyncLevelCodec, {})};
inline constexpr sch::RecordDesc kSyncedDesc = sch::closed_record<kSyncedFields>("synced");
inline constexpr sch::Schema<Synced> kSynced{&kSyncedDesc};

/// The file value @p level is written as at @p tick_magnitude.
Value written(SyncLevel level, int32_t tick_magnitude) {
	return *sch::encode(kSynced, Synced{.level = level}, CodecContext{.input_tick_magnitude = tick_magnitude})
	            .find("syncLevel");
}

} // namespace

// clang-format off
describe setting_fields("fields made from setting rows", ${
	it("writes a setting under its path's last part", _ {
		expect(deluge::plugin::key_of(kRows[0])).to_equal(std::string_view{"pingPong"});
	});

	it("checks each row under a prefix is bound once", _ {
		expect(deluge::plugin::binds_each_row(kBoth, kRows, "delay")).to_equal(true);
		expect(deluge::plugin::binds_each_row(kOne, kRows, "delay")).to_equal(false);
		expect(deluge::plugin::binds_each_row(kOne, kRows, "delay", std::array{std::string_view{"delay/amount"}}))
		    .to_equal(true);
	});

	it("checks each row under a prefix is bound in one of several records", _ {
		expect(deluge::plugin::rows_are_bound({kOne, kAmount}, kRows, "delay")).to_equal(true);
		expect(deluge::plugin::rows_are_bound({kOne}, kRows, "delay")).to_equal(false);
		expect(deluge::plugin::rows_are_bound({kOne}, kRows, "delay", std::array{std::string_view{"delay/amount"}}))
		    .to_equal(true);
	});

	it("writes a sync level relative to the song's tick magnitude", _ {
		expect(written(SyncLevel::Sixteenth, 1)).to_equal(Value::make_integer(5));
		expect(written(SyncLevel::Sixteenth, 3)).to_equal(Value::make_integer(7));
		expect(written(SyncLevel::None, 3)).to_equal(Value::make_integer(0));
	});

	it("reads a sync level back relative to the song's tick magnitude", _ {
		Value document = Value::make_map();
		document.set("syncLevel", Value::make_integer(7));
		const auto read = sch::decode(kSynced, document, CodecContext{.input_tick_magnitude = 3});
		expect(read).to_have_value();
		expect(read->value).to_equal(Synced{.level = SyncLevel::Sixteenth});
	});
});
// clang-format on

CPPSPEC_SPEC(setting_fields)
