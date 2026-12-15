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
#include "midi/message.h"
#include "project/device_settings.h"
#include "project/mapping_table.h"
#include "project/midi_settings.h"

#include <array>
#include <cstdint>
#include <optional>
#include <variant>

/// @file
/// @brief What a received MIDI message reaches: learn, MPE expression, global commands, the song's section and clip
/// mappings, MIDI follow, the song's knobs and the outputs, in what order, and which of them claims it. Which commands
/// and mappings a control hits is the lookup's to say; what each receiver then does is the receivers'.

namespace deluge::control {

/// @brief Where a message's channel sits among the input zones of the group it arrived on.
enum class ChannelRole : uint8_t {
	Plain,      ///< in no zone
	ZoneMaster, ///< a zone's master channel
	ZoneMember, ///< one of a zone's member channels: per-note expression
};

/// @brief A received channel-voice message and what the input zones say about its channel.
struct Arrival {
	midi::Message message{
	    .kind = midi::Kind::NoteOff, .channel = 0, .data1 = 0, .data2 = 0}; ///< the message as it arrived
	ChannelRole role{ChannelRole::Plain};                                   ///< its channel's place in the zones
	std::optional<uint8_t> zone; ///< 16 (lower) or 17 (upper) when the channel is in a zone
	bool operator==(const Arrival&) const = default;
};

/// @brief What kind of control a lookup is asked about.
enum class ControlKind : uint8_t {
	Note,          ///< a note (on or off), or all notes off
	Cc,            ///< a control change
	ProgramChange, ///< a program change
};

/// @brief The control a message is, as a lookup is asked about it.
struct Control {
	ControlKind kind{ControlKind::Note}; ///< what kind of control
	uint8_t channel{0};                  ///< the channel it arrived on, 0 to 15
	std::optional<uint8_t> zone;         ///< 16 (lower) or 17 (upper) when that channel is in a zone
	int32_t number{0};                   ///< the note, CC or program; -32768 for all notes off
	bool operator==(const Control&) const = default;
};

/// @brief Something a control can be bound to that the dispatcher routes: a global command, a section's launch or a
/// session clip's mute.
using Target = std::variant<project::CommandBindingTarget, project::SectionLaunchTarget, project::ClipMuteTarget>;

/// @brief The commands a release lets go of: the momentary ones. A note-off is claimed only by these (and by mappings).
inline constexpr std::array kMomentaryCommands{project::GlobalCommand::TRANSPOSE, project::GlobalCommand::FILL,
                                               project::GlobalCommand::SHIFT};

/// @brief The CC whose value 0 is all notes off; it and the channel-mode CCs above 119 are not controls.
inline constexpr uint8_t kAllNotesOffCc = 123;
/// @brief The note number all notes off is offered as.
inline constexpr int32_t kAllNotes = -32768;

/// @brief Which commands a visit asks about.
enum class CommandScope : uint8_t {
	All,       ///< every command (a press, or a CC at 0, which any command hit claims)
	Momentary, ///< only kMomentaryCommands (a note-off, which nothing else claims)
};

/// @brief Says which targets a control hits.
class Lookup {
public:
	virtual ~Lookup() = default;
	/// @brief Call @p hit with each target @p control hits: commands in slot order, then sections ascending, then
	/// session clips from the session's end. Every hit is found before the first call; a target an earlier call
	/// removed (a session clip a toggle deleted) is skipped, and nothing a call adds is visited.
	/// @param control  The control.
	/// @param commands Which commands to ask about; commands outside it are never visited.
	/// @param hit      Called once per target hit.
	virtual void visit(const Control& control, CommandScope commands,
	                   base::function_ref<void(const Target&)> hit) const = 0;
};

/// @brief Whether a control is pressed or let go.
enum class Edge : uint8_t {
	Press,   ///< a note-on, or a CC above 0, or a program change
	Release, ///< a note-off, or a CC at 0, or all notes off
};

/// @brief The parts of the app a message can reach. The dispatcher decides which are offered it and in what order;
/// each does its own work.
class Receivers {
public:
	virtual ~Receivers() = default;
	/// @brief Offer the message to MIDI learn.
	/// @param arrival The message.
	/// @return Whether learn took it; nothing else then sees it.
	virtual bool learn(const Arrival& arrival) = 0;
	/// @brief Apply a member channel's message as per-note expression.
	/// @param arrival The message.
	virtual void expression(const Arrival& arrival) = 0;
	/// @brief Press or let go a global command.
	/// @param command The command.
	/// @param edge    Press or release.
	/// @param control The control that hit it (TRANSPOSE reads its note).
	virtual void command(project::GlobalCommand command, Edge edge, const Control& control) = 0;
	/// @brief Press or let go a section's launch or a clip's mute.
	/// @param target The section or clip.
	/// @param edge   Press or release.
	virtual void mapping(const Target& target, Edge edge) = 0;
	/// @brief Offer the message to MIDI follow.
	/// @param arrival The message.
	virtual void follow(const Arrival& arrival) = 0;
	/// @brief Offer the message to the song's learned knobs.
	/// @param arrival The message.
	virtual void song_knobs(const Arrival& arrival) = 0;
	/// @brief Offer the message to each output: its learned knobs, then its instrument.
	/// @param arrival     The message.
	/// @param knobs_may_act Whether an output's learned knobs may act on it (never on a member channel).
	virtual void outputs(const Arrival& arrival, bool knobs_may_act) = 0;
};

/// @brief Route a received message to the receivers that hear it.
/// @param arrival   The message and its channel's place in the zones.
/// @param lookup    Which commands and mappings its control hits.
/// @param receivers What it reaches.
void dispatch(const Arrival& arrival, const Lookup& lookup, Receivers& receivers);

} // namespace deluge::control
