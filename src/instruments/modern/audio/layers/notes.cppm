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

module;

#include "plugin/events.h"

/// @file
/// @brief The modern instrument's notes: the host's note ids, the voices each layer started for them, and their
/// expressions.
export module deluge.instruments.modern.audio.layers:notes;

import std.compat;
import deluge.instruments.modern.audio.pool;
import deluge.instruments.modern.state;

export namespace deluge::instruments::modern::audio::layers {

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
	std::array<LayerVoice, modern::state::kMaxLayers> voices{};
	float tuning = 0.f;     ///< Semitones (MPE X).
	float brightness = 0.f; ///< 0 to 1 (MPE Y).
	float pressure = 0.f;   ///< 0 to 1 (MPE Z).
	bool live = false;
	bool held = false;   ///< Its key is down: no note-off or choke has reached it.
	uint32_t serial = 0; ///< The map's count of notes started, at its start: a later note has a higher one.

	/// @return Whether no layer's voice is left.
	[[nodiscard]] constexpr bool silent() const {
		return std::ranges::all_of(voices, [](const LayerVoice& v) { return v.pool == nullptr; });
	}
	/// @return Its pitch in semitones: its key plus its tuning.
	[[nodiscard]] constexpr float pitch() const { return static_cast<float>(key) + tuning; }
	/// @return The NoteEnd that reports it.
	[[nodiscard]] constexpr plugin::NoteEnd end() const {
		return {.note_id = note_id, .port = port, .channel = channel, .key = key};
	}
};

/// @brief The sounding notes, at most kNotes (every voice of every layer, fading ones too); when full the oldest is
/// taken over.
class NoteMap {
public:
	static constexpr std::size_t kNotes =
	    modern::state::kMaxLayers * (modern::state::kMaxPolyphony + instruments::modern::audio::pool::kFadeSlots);

	/// @brief A new note for @p on.
	/// @param evicted Set to the live note taken over when the map was full (its live flag set), for the caller to
	/// fade and end; else its live flag is clear.
	constexpr Note& start(const plugin::NoteOn& on, Note& evicted) {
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
			remember(*slot);
		}
		*slot = Note{.note_id = on.note_id,
		             .port = on.port,
		             .channel = on.channel,
		             .key = on.key,
		             .live = true,
		             .held = true,
		             .serial = ++serial_};
		return *slot;
	}

	/// @brief Records @p note, its layers' voices given, as the latest note each of those layers started.
	constexpr void started(const Note& note) {
		for (std::size_t l = 0; l < modern::state::kMaxLayers; ++l) {
			if (note.voices[l].pool != nullptr) {
				last_[l] = {.slot = static_cast<std::size_t>(&note - notes_.data()),
				            .serial = note.serial,
				            .pitch = note.pitch()};
			}
		}
	}

	/// @brief @p note's key lifts (a note-off or a choke reached it).
	constexpr void release(Note& note) {
		remember(note);
		note.held = false;
	}

	/// @return The pitch of the latest note layer @p layer started, with its tuning, in semitones; once it has ended,
	/// its pitch as it ended (middle C before any).
	[[nodiscard]] constexpr float last_note(std::size_t layer) const {
		const Latest& latest = last_[layer];
		const Note& n = notes_[latest.slot];
		return n.live && n.serial == latest.serial ? n.pitch() : latest.pitch;
	}

	/// @return The pitch of the lowest key held in layer @p layer, with its tuning, in semitones; while none is held,
	/// the lowest as the last key lifted (middle C before any). A held key whose layer voice was stolen no longer
	/// counts there: it plays nothing in the layer.
	[[nodiscard]] constexpr float lowest_held(std::size_t layer) const {
		const std::optional<float> held = lowest_in(layer);
		return held ? *held : lowest_[layer];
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
	[[nodiscard]] constexpr const Note* find(const void* pool, uint32_t voice) const {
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
				remember(n);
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
				remember(n);
				n.live = false;
				ended(n);
			}
		}
	}

	/// @return Live notes.
	[[nodiscard]] constexpr std::size_t live() const {
		std::size_t count = 0;
		for (const Note& n : notes_) {
			count += n.live ? 1 : 0;
		}
		return count;
	}

private:
	/// The latest note a layer started: where it is, which it was, and its pitch when it was last seen live.
	struct Latest {
		std::size_t slot = 0;
		uint32_t serial = 0;
		float pitch = 60.f;
	};

	/// The lowest pitch held among @p layer's notes, or nullopt.
	[[nodiscard]] constexpr std::optional<float> lowest_in(std::size_t layer) const {
		std::optional<float> lowest;
		for (const Note& n : notes_) {
			if (n.live && n.held && n.voices[layer].pool != nullptr && (!lowest || n.pitch() < *lowest)) {
				lowest = n.pitch();
			}
		}
		return lowest;
	}

	/// Keeps what @p note, about to stop being live or held, gives the note sources: its pitch as the latest note of
	/// each layer it was that for, and each of its layers' lowest held pitch as it stands before it goes.
	constexpr void remember(const Note& note) {
		if (!note.live) {
			return;
		}
		for (std::size_t l = 0; l < modern::state::kMaxLayers; ++l) {
			if (note.voices[l].pool == nullptr) {
				continue;
			}
			if (last_[l].serial == note.serial && &notes_[last_[l].slot] == &note) {
				last_[l].pitch = note.pitch();
			}
			if (note.held) {
				if (const std::optional<float> lowest = lowest_in(l)) {
					lowest_[l] = *lowest;
				}
			}
		}
	}

	std::array<Note, kNotes> notes_{};
	std::size_t next_reuse_ = 0;
	uint32_t serial_ = 0;
	std::array<Latest, modern::state::kMaxLayers> last_{};
	std::array<float, modern::state::kMaxLayers> lowest_{60.f, 60.f, 60.f, 60.f};
};

} // namespace deluge::instruments::modern::audio::layers
