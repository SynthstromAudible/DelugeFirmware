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

#include "plugin/events.h"
#include "plugin/types/param.h"

#include <clap/events.h>

#include <clap/fixedpoint.h>
#include <concepts>
#include <cstdint>
#include <optional>
#include <variant>

/// @file
/// @brief CLAP's events and ours, one to one where both have the event: notes, chokes, the three expressions the
/// Deluge sends, param values and mods, and MIDI note on and off (as notes with no id).
namespace deluge::plugin::clap {

/// @brief One CLAP event of any type this boundary sends, sized for the largest.
union ClapEvent {
	clap_event_header_t header;
	clap_event_note_t note;
	clap_event_note_expression_t expression;
	clap_event_param_value_t value;
	clap_event_param_mod_t mod;
	clap_event_midi_t midi;
};

/// @return The expression our dimension is, as CLAP numbers it.
[[nodiscard]] constexpr clap_note_expression clap_expression_of(ExpressionDim dim) {
	switch (dim) {
	case ExpressionDim::Tuning:
		return CLAP_NOTE_EXPRESSION_TUNING;
	case ExpressionDim::Brightness:
		return CLAP_NOTE_EXPRESSION_BRIGHTNESS;
	case ExpressionDim::Pressure:
		return CLAP_NOTE_EXPRESSION_PRESSURE;
	}
	return CLAP_NOTE_EXPRESSION_TUNING;
}

/// @return CLAP's expression as our dimension, or nullopt for one the Deluge does not send.
[[nodiscard]] constexpr std::optional<ExpressionDim> dim_of(clap_note_expression id) {
	switch (id) {
	case CLAP_NOTE_EXPRESSION_TUNING:
		return ExpressionDim::Tuning;
	case CLAP_NOTE_EXPRESSION_BRIGHTNESS:
		return ExpressionDim::Brightness;
	case CLAP_NOTE_EXPRESSION_PRESSURE:
		return ExpressionDim::Pressure;
	default:
		return std::nullopt;
	}
}

/// @brief @p header as our event, at its own time.
/// @return nullopt for an event this boundary does not carry (another space, transport, other expressions, MIDI
/// that is not a note on or off).
[[nodiscard]] inline std::optional<Event> to_ours(const clap_event_header_t& header) {
	if (header.space_id != CLAP_CORE_EVENT_SPACE_ID) {
		return std::nullopt;
	}
	const uint32_t at = header.time;
	switch (header.type) {
	case CLAP_EVENT_NOTE_ON:
	case CLAP_EVENT_NOTE_OFF:
	case CLAP_EVENT_NOTE_CHOKE: {
		const auto& n = reinterpret_cast<const clap_event_note_t&>(header);
		if (header.type == CLAP_EVENT_NOTE_ON) {
			return Event{.offset = at,
			             .body = NoteOn{.note_id = n.note_id,
			                            .port = n.port_index,
			                            .channel = n.channel,
			                            .key = n.key,
			                            .velocity = static_cast<float>(n.velocity)}};
		}
		if (header.type == CLAP_EVENT_NOTE_OFF) {
			return Event{.offset = at,
			             .body = NoteOff{.note_id = n.note_id,
			                             .port = n.port_index,
			                             .channel = n.channel,
			                             .key = n.key,
			                             .velocity = static_cast<float>(n.velocity)}};
		}
		return Event{.offset = at,
		             .body = NoteChoke{.note_id = n.note_id, .port = n.port_index, .channel = n.channel, .key = n.key}};
	}
	case CLAP_EVENT_NOTE_EXPRESSION: {
		const auto& e = reinterpret_cast<const clap_event_note_expression_t&>(header);
		const std::optional<ExpressionDim> dim = dim_of(e.expression_id);
		if (!dim) {
			return std::nullopt;
		}
		return Event{.offset = at,
		             .body = NoteExpression{.note_id = e.note_id,
		                                    .port = e.port_index,
		                                    .channel = e.channel,
		                                    .key = e.key,
		                                    .dim = *dim,
		                                    .value = static_cast<float>(e.value)}};
	}
	case CLAP_EVENT_PARAM_VALUE: {
		const auto& p = reinterpret_cast<const clap_event_param_value_t&>(header);
		return Event{
		    .offset = at,
		    .body = ParamValue{.id = ParamId{p.param_id}, .note_id = p.note_id, .value = static_cast<float>(p.value)}};
	}
	case CLAP_EVENT_PARAM_MOD: {
		const auto& p = reinterpret_cast<const clap_event_param_mod_t&>(header);
		return Event{
		    .offset = at,
		    .body = ParamMod{.id = ParamId{p.param_id}, .note_id = p.note_id, .amount = static_cast<float>(p.amount)}};
	}
	case CLAP_EVENT_MIDI: {
		const auto& m = reinterpret_cast<const clap_event_midi_t&>(header);
		const uint8_t status = m.data[0] & 0xF0;
		const auto channel = static_cast<int16_t>(m.data[0] & 0x0F);
		const auto key = static_cast<int16_t>(m.data[1] & 0x7F);
		const float velocity = static_cast<float>(m.data[2] & 0x7F) / 127.f;
		if (status == 0x90 && velocity > 0.f) {
			return Event{.offset = at,
			             .body = NoteOn{.note_id = kAnyNote,
			                            .port = static_cast<int16_t>(m.port_index),
			                            .channel = channel,
			                            .key = key,
			                            .velocity = velocity}};
		}
		if (status == 0x80 || status == 0x90) {
			return Event{.offset = at,
			             .body = NoteOff{.note_id = kAnyNote,
			                             .port = static_cast<int16_t>(m.port_index),
			                             .channel = channel,
			                             .key = key,
			                             .velocity = status == 0x80 ? velocity : 0.f}};
		}
		return std::nullopt;
	}
	default:
		return std::nullopt;
	}
}

/// @return CLAP's event type for our note event T.
template <class T>
[[nodiscard]] constexpr uint16_t note_type() {
	if constexpr (std::same_as<T, NoteOn>) {
		return CLAP_EVENT_NOTE_ON;
	}
	else if constexpr (std::same_as<T, NoteOff>) {
		return CLAP_EVENT_NOTE_OFF;
	}
	else {
		return CLAP_EVENT_NOTE_CHOKE;
	}
}

/// @brief A CLAP transport as ours: its tempo when it carries one, its beat when it carries a beat timeline.
[[nodiscard]] inline Transport to_ours(const clap_event_transport_t* transport) {
	if (transport == nullptr || (transport->flags & CLAP_TRANSPORT_HAS_TEMPO) == 0) {
		return {};
	}
	const bool beats = (transport->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE) != 0;
	return {.tempo = static_cast<float>(transport->tempo),
	        .beat = beats ? static_cast<double>(transport->song_pos_beats) / static_cast<double>(CLAP_BEATTIME_FACTOR)
	                      : 0.0,
	        .playing = (transport->flags & CLAP_TRANSPORT_IS_PLAYING) != 0,
	        .valid = true,
	        .beat_valid = beats};
}

/// @brief Ours as a CLAP transport event.
[[nodiscard]] inline clap_event_transport_t to_clap(const Transport& transport) {
	clap_event_transport_t t{};
	t.header = {.size = sizeof(clap_event_transport_t),
	            .time = 0,
	            .space_id = CLAP_CORE_EVENT_SPACE_ID,
	            .type = CLAP_EVENT_TRANSPORT,
	            .flags = 0};
	t.flags = CLAP_TRANSPORT_HAS_TEMPO | (transport.beat_valid ? CLAP_TRANSPORT_HAS_BEATS_TIMELINE : 0U)
	          | (transport.playing ? CLAP_TRANSPORT_IS_PLAYING : 0U);
	t.song_pos_beats = static_cast<clap_beattime>(transport.beat * static_cast<double>(CLAP_BEATTIME_FACTOR));
	t.tempo = static_cast<double>(transport.tempo);
	return t;
}

/// @brief @p event as CLAP's, its time the event's offset.
[[nodiscard]] inline ClapEvent to_clap(const Event& event) {
	ClapEvent out{};
	auto header = [&](uint16_t type, uint32_t size) {
		out.header = {
		    .size = size, .time = event.offset, .space_id = CLAP_CORE_EVENT_SPACE_ID, .type = type, .flags = 0};
	};
	std::visit(
	    [&]<class T>(const T& e) {
		    if constexpr (std::same_as<T, NoteOn> || std::same_as<T, NoteOff> || std::same_as<T, NoteChoke>) {
			    header(note_type<T>(), sizeof(clap_event_note_t));
			    out.note.note_id = e.note_id;
			    out.note.port_index = e.port;
			    out.note.channel = e.channel;
			    out.note.key = e.key;
			    if constexpr (!std::same_as<T, NoteChoke>) {
				    out.note.velocity = static_cast<double>(e.velocity);
			    }
		    }
		    else if constexpr (std::same_as<T, NoteExpression>) {
			    header(CLAP_EVENT_NOTE_EXPRESSION, sizeof(clap_event_note_expression_t));
			    out.expression.expression_id = clap_expression_of(e.dim);
			    out.expression.note_id = e.note_id;
			    out.expression.port_index = e.port;
			    out.expression.channel = e.channel;
			    out.expression.key = e.key;
			    out.expression.value = static_cast<double>(e.value);
		    }
		    else if constexpr (std::same_as<T, ParamValue>) {
			    header(CLAP_EVENT_PARAM_VALUE, sizeof(clap_event_param_value_t));
			    out.value.param_id = e.id.value;
			    out.value.cookie = nullptr;
			    out.value.note_id = e.note_id;
			    out.value.port_index = -1;
			    out.value.channel = -1;
			    out.value.key = -1;
			    out.value.value = static_cast<double>(e.value);
		    }
		    else {
			    header(CLAP_EVENT_PARAM_MOD, sizeof(clap_event_param_mod_t));
			    out.mod.param_id = e.id.value;
			    out.mod.cookie = nullptr;
			    out.mod.note_id = e.note_id;
			    out.mod.port_index = -1;
			    out.mod.channel = -1;
			    out.mod.key = -1;
			    out.mod.amount = static_cast<double>(e.amount);
		    }
	    },
	    event.body);
	return out;
}

/// @brief @p end as CLAP's note-end event at @p time.
[[nodiscard]] inline clap_event_note_t to_clap(const NoteEnd& end, uint32_t time) {
	clap_event_note_t out{};
	out.header = {.size = sizeof(clap_event_note_t),
	              .time = time,
	              .space_id = CLAP_CORE_EVENT_SPACE_ID,
	              .type = CLAP_EVENT_NOTE_END,
	              .flags = 0};
	out.note_id = end.note_id;
	out.port_index = end.port;
	out.channel = end.channel;
	out.key = end.key;
	out.velocity = 0.0;
	return out;
}

} // namespace deluge::plugin::clap
