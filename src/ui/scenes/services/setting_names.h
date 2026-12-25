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

#pragma once

/// @file
/// @brief The setting rows' names as a menu shows them, and the engine params' names, as text ids: callers read them
///        through the locale in use. A row is found by its owner (an engine or a setting group) and its path.

#include "effects/words.h"
#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "plugin/types/setting.h"
#include "project/setting_group.h"

import deluge.ui.l10n.id;
import std.compat;

namespace deluge::ui::scenes::services {

/// @brief The filter modes an engine param's name follows: under a ladder filter the morph params are named for what
///        they do there ("LPF drive", "HPF FM").
struct ParamNameContext {
	effects::LpfMode lpf_mode{effects::LpfMode::Transistor24dB};
	effects::HpfMode hpf_mode{effects::HpfMode::HpLadder};
};

/// @brief One setting row's text ids, as its menu item shows them.
struct SettingNames {
	/// The item's title; a `*` in its text is the owner's number, counted from 1.
	l10n::TextId title;
	/// The row's name in a list.
	l10n::TextId name;
	/// A CHOICE row's choices in its own order, or one per value a menu lists of a numeric or bool row; empty for a row
	/// whose values no menu lists.
	std::span<const l10n::TextId> choices;
	/// The choices' short spellings, for a horizontal column; empty where they are the choices themselves.
	std::span<const l10n::TextId> short_choices;
	/// The short spellings are each choice's `l10n::label` (its catalog `short`, else its text), but on a kit lane,
	/// whose drum arpeggiator items keep their full names.
	bool short_from_labels = false;
};

/// @brief The owner of a table of setting rows: one of the model's setting groups or an engine. One path can name a
///        row of two owners that a menu shows apart (the audio clip's `transpose` and the instrument's).
class NamesOwner {
public:
	/// @brief The number of owner indices: the setting groups', then the Deluge instrument's, the global
	///        effectable's and one for every other engine.
	static constexpr uint8_t kCount = project::kSettingGroupCount + 3;

	// A group or an engine passes as the owner at every lookup, so both convert.
	/// @param group A setting group, whose index is its value.
	// NOLINTNEXTLINE(*-explicit-constructor)
	constexpr NamesOwner(project::SettingGroupId group) : index_{std::to_underlying(group)} {}
	/// @param engine An engine; one without names of its own shares the last index with every other.
	// NOLINTNEXTLINE(*-explicit-constructor)
	constexpr NamesOwner(const plugin::PluginId& engine) : index_{engine_index(engine)} {}

	/// @brief The owner's index, below kCount.
	[[nodiscard]] constexpr uint8_t index() const { return index_; }
	/// @brief The setting group the owner is; nullopt for an engine.
	[[nodiscard]] constexpr std::optional<project::SettingGroupId> group() const {
		if (index_ < project::kSettingGroupCount) {
			return static_cast<project::SettingGroupId>(index_);
		}
		return std::nullopt;
	}
	[[nodiscard]] constexpr bool operator==(const NamesOwner&) const = default;

private:
	[[nodiscard]] static constexpr uint8_t engine_index(const plugin::PluginId& engine) {
		if (engine == plugin::kDelugeInstrument) {
			return project::kSettingGroupCount;
		}
		if (engine == plugin::kGlobalEffectable) {
			return project::kSettingGroupCount + 1;
		}
		return kCount - 1;
	}

	uint8_t index_;
};

/// @brief The text ids of the row at @p path in @p owner's table, as its menu shows it. The Deluge instrument's table
///        holds its settings, its effects and the arp's rows; the global effectable's its effects; a setting group's
///        the model's rows of that group.
/// @param owner Whose table holds the row.
/// @param path  The row's path.
/// @return The row's names; nullptr for a row no menu shows.
[[nodiscard]] const SettingNames* setting_names(NamesOwner owner, std::string_view path);

/// @brief As the other `setting_names`, for the row as the menu shows it to @p context, where that changes its names:
///        with no audio input plugged in, an oscillator's type lists a single input choice, "Input".
/// @param owner   Whose table holds the row.
/// @param path    The row's path.
/// @param context Whom the row is shown to.
/// @return The row's names; nullptr for a row no menu shows.
[[nodiscard]] const SettingNames* setting_names(NamesOwner owner, std::string_view path,
                                                const plugin::SettingContext& context);

/// @brief The text id of param @p id's name in @p engine's table.
/// @param engine The engine whose table numbers the id: the Deluge instrument or the global effectable.
/// @param id     The param's id there.
/// @param state  The filter modes the morph params' names follow.
/// @return Its name's id; `TextId::None` for an id the table holds no param at, and for any other engine.
[[nodiscard]] l10n::TextId param_name(plugin::PluginId engine, plugin::ParamId id, const ParamNameContext& state = {});

} // namespace deluge::ui::scenes::services
