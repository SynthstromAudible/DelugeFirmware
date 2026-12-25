/// @file
/// @brief The host's name table.
///
/// Every setting row a menu shows, in every table that owns one (the engines' and each model setting group), has names
/// under its owner. A row with no single item is one of `support/descriptor_cases.h`'s named skips, and a row no menu
/// shows is named below; neither has names. Owners whose menus differ name the same path differently, and an id
/// outside an engine's table has no name.

#include "effects/settings.h"
#include "gui/l10n/strings.h"
#include "instruments/classic/settings.h"
#include "modulation/params/param.h"
#include "plugin/types/arp.h"
#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "project/setting_group.h"

#include "ui/scenes/services/setting_names.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/descriptor_cases.h"

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

import deluge.ui.l10n;

namespace {

using deluge::project::SettingGroupId;
using deluge::ui::scenes::services::NamesOwner;
using deluge::ui::scenes::services::ParamNameContext;
using deluge::ui::scenes::services::setting_names;
using deluge::ui::scenes::services::SettingNames;
namespace params = deluge::modulation::params;
namespace plugin = deluge::plugin;

/// @brief A table and its owner, as a row of it is looked up.
struct OwnedTable {
	NamesOwner owner;
	std::string_view label;
	std::span<const SettingInfo> rows;
};

std::vector<OwnedTable> owned_tables() {
	using deluge::project::table_of;
	return {
	    {plugin::kDelugeInstrument, "instrument", deluge::instruments::classic::kSettings},
	    {plugin::kDelugeInstrument, "instrument effects", deluge::effects::kEffectSettings},
	    {plugin::kGlobalEffectable, "global effectable effects", deluge::effects::kEffectSettings},
	    {plugin::kDelugeInstrument, "instrument arp", deluge::plugin::kArpSettingRows},
	    {SettingGroupId::SONG, "SONG", table_of(SettingGroupId::SONG)},
	    {SettingGroupId::TRACK, "TRACK", table_of(SettingGroupId::TRACK)},
	    {SettingGroupId::INSTRUMENT_DEVICE, "INSTRUMENT_DEVICE", table_of(SettingGroupId::INSTRUMENT_DEVICE)},
	    {SettingGroupId::LANE, "LANE", table_of(SettingGroupId::LANE)},
	    {SettingGroupId::NOTE_ROW, "NOTE_ROW", table_of(SettingGroupId::NOTE_ROW)},
	    {SettingGroupId::AUDIO_CLIP, "AUDIO_CLIP", table_of(SettingGroupId::AUDIO_CLIP)},
	    {SettingGroupId::CLIP, "CLIP", table_of(SettingGroupId::CLIP)},
	    {SettingGroupId::CLIP_VALUES, "CLIP_VALUES", table_of(SettingGroupId::CLIP_VALUES)},
	    {SettingGroupId::AUDIO_INPUT, "AUDIO_INPUT", table_of(SettingGroupId::AUDIO_INPUT)},
	    {SettingGroupId::CLIP_ARP, "CLIP_ARP", table_of(SettingGroupId::CLIP_ARP)},
	    {SettingGroupId::LANE_ARP, "LANE_ARP", table_of(SettingGroupId::LANE_ARP)},
	    {SettingGroupId::SOUND_ROUTING, "SOUND_ROUTING", table_of(SettingGroupId::SOUND_ROUTING)},
	};
}

/// @brief Whether @p owner's tables hold @p path, or a path under it where it ends in '/'.
bool holds(const NamesOwner& owner, std::string_view path) {
	for (const OwnedTable& table : owned_tables()) {
		if (!(table.owner == owner)) {
			continue;
		}
		for (const SettingInfo& row : table.rows) {
			if (row.path == path || (path.ends_with('/') && row.path.starts_with(path))) {
				return true;
			}
		}
	}
	return false;
}

/// @brief A row, or every row under a path ending in '/', that no menu shows, and why.
struct NoMenu {
	SettingGroupId group;
	std::string_view path;
	std::string_view reason;
};

constexpr NoMenu kNoMenu[] = {
    {SettingGroupId::TRACK, "name", "a text row: the rename UI edits it, and `editNameMenu` is an action, not a value"},
    {SettingGroupId::LANE, "name", "a text row: the rename UI edits it, and `editNameMenu` is an action, not a value"},
    {SettingGroupId::CLIP, "name", "a text row: the rename UI edits it, and `editNameMenu` is an action, not a value"},
    {SettingGroupId::INSTRUMENT_DEVICE, "channel",
	 "no menu item: the MIDI channel is set by the channel selector gesture"},
    {SettingGroupId::INSTRUMENT_DEVICE, "channelSuffix",
	 "no menu item: the channel selector gesture sets the suffix with the channel"},
    {SettingGroupId::INSTRUMENT_DEVICE, "ccLabels/", "text rows: the CC rename UI edits each label"},
    {SettingGroupId::TRACK, "bendRange",
	 "no menu item: a MIDI bend-range message or a learn sets a clipless track's range (its clip's has the menu)"},
    {SettingGroupId::TRACK, "bendRangeMPE",
	 "no menu item: a MIDI bend-range message or a learn sets a clipless track's range (its clip's has the menu)"},
};

bool no_menu(SettingGroupId group, std::string_view path) {
	for (const NoMenu& row : kNoMenu) {
		if (row.group == group && (row.path == path || (row.path.ends_with('/') && path.starts_with(row.path)))) {
			return true;
		}
	}
	return false;
}

/// @brief Whether some case names @p path in @p owner's table.
bool covered(const NamesOwner& owner, std::string_view path) {
	for (const Case* c : all_name_cases()) {
		if (c->path != path) {
			continue;
		}
		for (const NamesOwner& candidate : owners_of(c->family)) {
			if (candidate == owner) {
				return true;
			}
		}
	}
	return false;
}

/// @brief The legacy kind and index of the instrument or global effectable param @p id.
struct Legacy {
	params::Kind kind;
	int32_t index;
};

} // namespace

// clang-format off
describe setting_names_spec_body("The host's name table", $ {
	it("names every row a menu shows under its owner, and no skipped row", _ {
		for (const OwnedTable& table : owned_tables()) {
			for (const SettingInfo& row : table.rows) {
				const bool shown = covered(table.owner, row.path);
				const std::optional<SettingGroupId> group = table.owner.group();
				const bool excused = skipped(table.owner, row.path) || (group && no_menu(*group, row.path));
				const std::string at = std::string{table.label} + " " + std::string{row.path};
				expect(at + (setting_names(table.owner, row.path) != nullptr ? " named" : " unnamed"))
				    .to_equal(at + (shown ? " named" : (excused ? " unnamed" : " unlisted")));
			}
		}
	});
	it("names only rows its owner holds, in the skips and the no-menu rows", _ {
		for (const Skip& skip : kSkips) {
			for (const NamesOwner& owner : skip.owners) {
				const std::string at = "skip " + std::string{skip.path} + " of owner " + std::to_string(owner.index());
				expect(at + (holds(owner, skip.path) ? " held" : " not held")).to_equal(at + " held");
			}
		}
		for (const NoMenu& row : kNoMenu) {
			const std::string at = "no-menu row " + std::string{row.path} + " of group " + std::to_string(std::to_underlying(row.group));
			expect(at + (holds(row.group, row.path) ? " held" : " not held")).to_equal(at + " held");
		}
	});
	it("names the same path differently under owners whose menus differ", _ {
		const auto text_of = [](NamesOwner owner, std::string_view path) {
			const SettingNames* names = setting_names(owner, path);
			return names != nullptr ? std::string{deluge::ui::l10n::text(names->name)} : std::string{"<none>"};
		};
		expect(text_of(plugin::kDelugeInstrument, "transpose")).to_equal(std::string{"Master transpose"});
		expect(text_of(SettingGroupId::AUDIO_CLIP, "transpose")).to_equal(std::string{"Transpose"});
		expect(text_of(SettingGroupId::NOTE_ROW, "bendRange")).to_equal(std::string{"Bend range"});
		expect(text_of(SettingGroupId::CLIP_VALUES, "bendRange")).to_equal(std::string{"Normal"});
		expect(text_of(SettingGroupId::AUDIO_INPUT, "mode")).to_equal(std::string{"Audio source"});
		expect(text_of(plugin::kDelugeInstrument, "mode")).to_equal(std::string{"Synth Mode"});
		expect(setting_names(SettingGroupId::TRACK, "mode")).to_be_null();
	});
	it("names no id outside an engine's table", _ {
		using deluge::plugin::ParamId;
		const auto none = deluge::l10n::String::STRING_FOR_NONE;
		const ParamNameContext state{};
		expect(deluge::ui::scenes::services::param_name(plugin::kGlobalEffectable, ParamId{0}, state)).to_equal(none);
		expect(deluge::ui::scenes::services::param_name(plugin::kGlobalEffectable, ParamId{89}, state)).to_equal(none);
		expect(deluge::ui::scenes::services::param_name(plugin::kGlobalEffectable, ParamId{117}, state)).to_equal(none);
		for (uint32_t id = 102; id <= 116; ++id) {
			expect(deluge::ui::scenes::services::param_name(plugin::kDelugeInstrument, ParamId{id}, state)).to_equal(none);
		}
		for (uint32_t id = 58; id < 90; ++id) {
			expect(deluge::ui::scenes::services::param_name(plugin::kDelugeInstrument, ParamId{id}, state)).to_equal(none);
		}
		expect(deluge::ui::scenes::services::param_name(plugin::kDelugeInstrument, ParamId{101}, state))
		    .to_equal(deluge::l10n::String::STRING_FOR_PORTAMENTO);
		expect(deluge::ui::scenes::services::param_name(plugin::kGlobalEffectable, ParamId{101}, state))
		    .to_equal(deluge::l10n::String::STRING_FOR_MOD_FX_RATE);
		expect(deluge::ui::scenes::services::param_name(plugin::PluginId{"other.engine"}, ParamId{90}, state)).to_equal(none);
	});
});

// clang-format on

DELUGE_SPEC(setting_names_spec, setting_names_spec_body)
