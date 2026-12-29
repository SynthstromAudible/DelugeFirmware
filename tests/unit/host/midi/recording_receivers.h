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

#include "base/function_ref.h"
#include "project/device_settings.h"
#include "project/mapping_table.h"
#include "project/midi_settings.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

import deluge.host.midi.control;

namespace deluge::host::midi::control::test {

/// @brief The name a recorded call gives @p command.
[[nodiscard]] inline std::string_view name_of(project::GlobalCommand command) {
	constexpr std::array<std::string_view, project::kGlobalCommandCount> kNames{
	    "PLAYBACK_RESTART", "PLAY",      "RECORD", "TAP", "LOOP", "LOOP_CONTINUOUS_LAYERING", "UNDO", "REDO", "FILL",
	    "TRANSPOSE",        "NEXT_SONG", "SHIFT"};
	return kNames[std::to_underlying(command)];
}

/// @brief The words a recorded call gives @p edge.
[[nodiscard]] inline std::string_view name_of(Edge edge) {
	return edge == Edge::Press ? "press" : "release";
}

/// @brief Receivers that record each offer as a line of text, in order.
class RecordingReceivers final : public Receivers {
public:
	/// Whether learn takes what it is offered.
	bool learn_takes{false};
	/// One line per call: "learn", "expression", "command PLAY press", "mapping section 2 release",
	/// "mapping clip 7 press", "follow", "song knobs", "outputs knobs" or "outputs".
	std::vector<std::string> calls;

	bool learn(const Arrival& /*arrival*/) override {
		calls.emplace_back("learn");
		return learn_takes;
	}
	void expression(const Arrival& /*arrival*/) override { calls.emplace_back("expression"); }
	void command(project::GlobalCommand command, Edge edge, const Control& /*control*/) override {
		calls.push_back(std::string{"command "} + std::string{name_of(command)} + " " + std::string{name_of(edge)});
	}
	void mapping(const Target& target, Edge edge) override {
		std::string line{"mapping "};
		if (const auto* section = std::get_if<project::SectionLaunchTarget>(&target)) {
			line += "section " + std::to_string(section->section);
		}
		else if (const auto* clip = std::get_if<project::ClipMuteTarget>(&target)) {
			line += "clip " + std::to_string(clip->clip_id);
		}
		calls.push_back(line + " " + std::string{name_of(edge)});
	}
	void follow(const Arrival& /*arrival*/) override { calls.emplace_back("follow"); }
	void song_knobs(const Arrival& /*arrival*/) override { calls.emplace_back("song knobs"); }
	void outputs(const Arrival& /*arrival*/, bool knobs_may_act) override {
		calls.emplace_back(knobs_may_act ? "outputs knobs" : "outputs");
	}
};

/// @brief A lookup answering from a table: each row's target is hit by a control equal to the row's.
class TableLookup final : public Lookup {
public:
	/// The rows, in the order their hits are visited.
	std::vector<std::pair<Control, Target>> rows;
	/// The scope each visit asked for, in order.
	mutable std::vector<CommandScope> scopes;

	void visit(const Control& control, CommandScope commands,
	           base::function_ref<void(const Target&)> hit) const override {
		scopes.push_back(commands);
		for (const auto& [row, target] : rows) {
			const auto* command = std::get_if<project::CommandBindingTarget>(&target);
			const bool asked = command == nullptr || commands == CommandScope::All
			                   || std::ranges::contains(kMomentaryCommands, command->command);
			if (row == control && asked) {
				hit(target);
			}
		}
	}
};

} // namespace deluge::host::midi::control::test
