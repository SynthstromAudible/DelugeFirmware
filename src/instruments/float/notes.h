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

#include "instruments/float/state.h"
#include "plugin/events.h"
#include "synth/pool/stage.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

/// @file
/// @brief The float instrument's notes: the host's note ids, the voices each layer started for them, and their
/// expressions.
namespace deluge::instruments::fp {

/// @brief A layer's voice for a note: the pool it plays in (by its address) and the pool's voice id.
struct LayerVoice {
	const void* pool = nullptr; ///< Null: the layer plays no voice for the note.
	uint32_t voice = 0;
};

/// @brief One sounding note.
struct Note {
	plugin::NoteId note_id = plugin::kAnyNote;
	int16_t port = 0;
	int16_t channel = 0;
	int16_t key = 0;
	std::array<LayerVoice, kMaxLayers> voices{};
	float tuning = 0.f;     ///< Semitones (MPE X).
	float brightness = 0.f; ///< 0 to 1 (MPE Y).
	float pressure = 0.f;   ///< 0 to 1 (MPE Z).
	bool live = false;

	/// @return Whether no layer's voice is left.
	[[nodiscard]] bool silent() const {
		return std::ranges::all_of(voices, [](const LayerVoice& v) { return v.pool == nullptr; });
	}
	/// @return The NoteEnd that reports it.
	[[nodiscard]] plugin::NoteEnd end() const {
		return {.note_id = note_id, .port = port, .channel = channel, .key = key};
	}
};

/// @brief The sounding notes, at most kNotes (every voice of every layer, fading ones too); when full the oldest is
/// taken over.
class NoteMap {
public:
	static constexpr std::size_t kNotes = kMaxLayers * (kMaxPolyphony + synth::fp::kFadeSlots);

	/// @brief A new note for @p on.
	/// @param evicted Set to the live note taken over when the map was full (its live flag set), for the caller to
	/// fade and end; else its live flag is clear.
	Note& start(const plugin::NoteOn& on, Note& evicted) {
		evicted = Note{};
		Note* slot = nullptr;
		for (Note& n : notes_) {
			if (!n.live) {
				slot = &n;
				break;
			}
		}
		if (slot == nullptr) {
			slot = &notes_[next_reuse_];
			next_reuse_ = (next_reuse_ + 1) % kNotes;
			evicted = *slot;
		}
		*slot = Note{.note_id = on.note_id, .port = on.port, .channel = on.channel, .key = on.key, .live = true};
		return *slot;
	}

	/// @brief Calls `f(note)` for each live note an event naming @p note_id, @p port, @p channel and @p key reaches
	/// (by id, or with kAnyNote by the other fields, kAnyKey matching any).
	template <class F>
	void for_each_match(plugin::NoteId note_id, int16_t port, int16_t channel, int16_t key, const F& f) {
		for (Note& n : notes_) {
			if (!n.live) {
				continue;
			}
			const bool hit = note_id != plugin::kAnyNote ? n.note_id == note_id
			                                             : (port == plugin::kAnyKey || n.port == port)
			                                                   && (channel == plugin::kAnyKey || n.channel == channel)
			                                                   && (key == plugin::kAnyKey || n.key == key);
			if (hit) {
				f(n);
			}
		}
	}

	/// @return The note playing @p voice in @p pool, or null.
	[[nodiscard]] const Note* find(const void* pool, uint32_t voice) const {
		for (const Note& n : notes_) {
			if (!n.live) {
				continue;
			}
			for (const LayerVoice& v : n.voices) {
				if (v.pool == pool && v.voice == voice) {
					return &n;
				}
			}
		}
		return nullptr;
	}

	/// @brief Notes that @p voice of @p pool retired; a note none of whose voices are left is ended through @p ended.
	template <class F>
	void retire(const void* pool, uint32_t voice, const F& ended) {
		for (Note& n : notes_) {
			if (!n.live) {
				continue;
			}
			bool touched = false;
			for (LayerVoice& v : n.voices) {
				if (v.pool == pool && v.voice == voice) {
					v = {};
					touched = true;
				}
			}
			if (touched && n.silent()) {
				n.live = false;
				ended(n);
			}
		}
	}

	/// @brief Ends every note @p pool plays, reporting each through @p ended (the pool is gone).
	template <class F>
	void drop_pool(const void* pool, const F& ended) {
		for (Note& n : notes_) {
			if (!n.live) {
				continue;
			}
			for (LayerVoice& v : n.voices) {
				if (v.pool == pool) {
					v = {};
				}
			}
			if (n.silent()) {
				n.live = false;
				ended(n);
			}
		}
	}

	/// @return Live notes.
	[[nodiscard]] std::size_t live() const {
		std::size_t count = 0;
		for (const Note& n : notes_) {
			count += n.live ? 1 : 0;
		}
		return count;
	}

private:
	std::array<Note, kNotes> notes_{};
	std::size_t next_reuse_ = 0;
};

} // namespace deluge::instruments::fp
