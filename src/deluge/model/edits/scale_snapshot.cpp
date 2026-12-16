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

#include "model/edits/scale_snapshot.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/clip/note_regrouper.h"
#include "model/edits/edit.h"
#include "model/edits/scale_change_request.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/note/note_vector.h"
#include "model/output.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "music/key.h"
#include "project/topology/ids.h"
#include "util/exceptions.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace deluge::edits {

namespace {

/// A row as the snapshot keeps it: which row (NoteRow::serial), its pitch, and its notes if the change altered them.
struct RowState {
	uint32_t serial;
	int16_t y;
	std::optional<NoteVector> notes;
};

/// A melodic clip as the snapshot keeps it.
struct ClipState {
	uint32_t clip_id;
	bool in_scale_mode;
	int32_t y_scroll;
	/// The scroll the change left. Undo's step puts the clip's scroll back before this is restored, so the inverse
	/// takes its scroll from here rather than from the clip.
	int32_t y_scroll_after;
	int32_t colour_offset; ///< A transpose shifts it with the notes.
	std::vector<RowState> rows;
	std::vector<DetachedRow> detached; ///< Rows the change took out, whole, with the ids they held.
};

template <class... Ts>
struct Overloaded : Ts... {
	using Ts::operator()...;
};

InstrumentClip* clip_with_id(::Song& song, uint32_t id) {
	for (InstrumentClip* clip : InstrumentClips::everywhere(&song)) {
		if (clip->id() == id) {
			return clip;
		}
	}
	return nullptr;
}

bool is_melodic(const InstrumentClip& clip) {
	return clip.output->type != OutputType::KIT;
}

bool same_note(const Note& a, const Note& b) {
	return a.pos == b.pos && a.length == b.length && a.velocity == b.velocity && a.probability == b.probability
	       && a.iterance.packed() == b.iterance.packed() && a.fill == b.fill && a.lift == b.lift
	       && a.anchor == b.anchor;
}

bool same_notes(const NoteVector& a, const NoteVector& b) {
	return a.size() == b.size() && std::ranges::equal(a, b, same_note);
}

/// The state of @p clip, every row's notes included. Throws deluge::exception when there is no room.
ClipState capture_clip(InstrumentClip& clip) {
	ClipState state{
	    .clip_id = clip.id(),
	    .in_scale_mode = clip.inScaleMode,
	    .y_scroll = clip.yScroll,
	    .y_scroll_after = clip.yScroll,
	    .colour_offset = clip.colourOffset(),
	    .rows = {},
	    .detached = {},
	};
	state.rows.reserve(clip.noteRows.size());
	for (const NoteRow& row : clip.noteRows) {
		state.rows.push_back({.serial = row.serial(), .y = row.y(), .notes = row.notes});
	}
	return state;
}

/// Gives each clip's merged-away rows to its state in the snapshot.
class Keeper final : public DetachedRowsSink {
public:
	explicit Keeper(std::vector<ClipState>& clips) : clips_(clips) {}
	std::vector<DetachedRow>* rows_for(InstrumentClip& clip) override {
		const auto state = std::ranges::find(clips_, clip.id(), &ClipState::clip_id);
		return state != clips_.end() ? &state->detached : nullptr;
	}

private:
	std::vector<ClipState>& clips_;
};

RowState* row_state(ClipState& state, uint32_t serial) {
	const auto found = std::ranges::find(state.rows, serial, &RowState::serial);
	return found != state.rows.end() ? &*found : nullptr;
}

/// @return The clip @p request names (entering scale mode, or nudged), which may not be in scale mode yet.
std::optional<uint32_t> named_clip(const ScaleChangeRequest& request) {
	if (const auto* enter = std::get_if<scale::EnterScaleMode>(&request)) {
		return enter->clip.clip_id;
	}
	if (const auto* nudge = std::get_if<scale::NudgeRows>(&request)) {
		return nudge->clip.clip_id;
	}
	return std::nullopt;
}

/// Applies @p request. @return Error::NONE, or the error with nothing changed.
Error apply_request(::Song& song, const ScaleChangeRequest& request, DetachedRowsSink* sink) {
	return std::visit(Overloaded{
	                      [&](const scale::SetScale& r) {
		                      return song.setScaleNotes(r.target, sink) ? Error::NONE : Error::UNSPECIFIED;
	                      },
	                      [&](const scale::SetPresetScale& r) {
		                      return song.setScale(r.scale, sink).has_value() ? Error::NONE : Error::UNSPECIFIED;
	                      },
	                      [&](const scale::CycleScale&) {
		                      (void)song.cycleThroughScales(sink);
		                      return Error::NONE;
	                      },
	                      [&](const scale::LearnUserScale&) {
		                      const music::PitchClassSet notes = song.anchorsInScaleModeClips(song.project.scale.key);
		                      return song.setScaleNotes(notes, sink) ? Error::NONE : Error::UNSPECIFIED;
	                      },
	                      [&](const scale::RotateMode& r) {
		                      song.rotateMusicalMode(r.steps, 0, sink);
		                      return Error::NONE;
	                      },
	                      [&](const scale::ChangeDegree& r) {
		                      song.changeMusicalMode(r.y_visual_within_octave, r.by, sink);
		                      return Error::NONE;
	                      },
	                      [&](const scale::ChangeRoot& r) {
		                      InstrumentClip* keeping =
		                          r.clip_keeping_scroll ? clip_with_id(song, r.clip_keeping_scroll->clip_id) : nullptr;
		                      song.setRootNote(r.root, keeping);
		                      return Error::NONE;
	                      },
	                      [&](const scale::EnterScaleMode& r) {
		                      InstrumentClip* clip = clip_with_id(song, r.clip.clip_id);
		                      if (clip == nullptr) {
			                      return Error::BUG;
		                      }
		                      clip->inScaleMode = true;
		                      song.setRootNoteForClipEnteringScaleMode(r.root, *clip);
		                      return Error::NONE;
	                      },
	                      [&](const scale::Transpose& r) {
		                      song.transposeAllScaleModeClips(r.amount, r.chromatic, sink);
		                      return Error::NONE;
	                      },
	                      [&](const scale::NudgeRows& r) {
		                      InstrumentClip* clip = clip_with_id(song, r.clip.clip_id);
		                      if (clip == nullptr) {
			                      return Error::BUG;
		                      }
		                      alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		                      auto* stack = setupModelStackWithSong(memory, &song)->addTimelineCounter(clip);
		                      const bool nudged = clip->nudgeNotesVertically(
		                          r.direction, r.by_octave ? VerticalNudgeType::OCTAVE : VerticalNudgeType::ROW, stack,
		                          sink != nullptr ? sink->rows_for(*clip) : nullptr);
		                      return nudged ? Error::NONE : Error::UNSPECIFIED; // out of range: nothing changed
	                      },
	                  },
	                  request);
}

} // namespace

struct ScaleSnapshot::Held {
	music::Key key;
	music::PitchClassSet user_scale;
	/// The key and user scale the change left. Undo's step puts the key's mode notes back before this is restored, so
	/// the inverse takes them from here rather than from the song.
	music::Key key_after;
	music::PitchClassSet user_scale_after;
	std::vector<ClipState> clips;

	/// The key and the clips a scale change can touch: the given ones when @p only is set, else every melodic clip in
	/// scale mode and the one @p also names (a clip entering scale mode, or one nudged). Throws deluge::exception when
	/// there is no room.
	static std::unique_ptr<Held> capture(::Song& song, const std::vector<ClipState>* only,
	                                     std::optional<uint32_t> also = std::nullopt) {
		auto held = std::make_unique<Held>();
		held->key = song.project.scale.key;
		held->user_scale = song.project.scale.user_scale_notes;
		held->key_after = held->key;
		held->user_scale_after = held->user_scale;
		for (InstrumentClip* clip : InstrumentClips::everywhere(&song)) {
			if (!is_melodic(*clip)) {
				continue;
			}
			const bool wanted = only != nullptr
			                        ? std::ranges::find(*only, clip->id(), &ClipState::clip_id) != only->end()
			                        : clip->isScaleModeClip() || also == clip->id();
			if (wanted) {
				held->clips.push_back(capture_clip(*clip));
			}
		}
		return held;
	}

	/// Drops what the song still has as recorded: clips it left unchanged, and the notes of rows whose notes it did not
	/// change. A kept clip keeps every row's pitch.
	void prune(::Song& song) {
		std::erase_if(clips, [&](ClipState& state) {
			InstrumentClip* clip = clip_with_id(song, state.clip_id);
			if (clip == nullptr) {
				return false;
			}
			bool changed = state.in_scale_mode != clip->inScaleMode || state.y_scroll != clip->yScroll
			               || state.colour_offset != clip->colourOffset() || !state.detached.empty()
			               || std::ssize(state.rows) != std::ssize(clip->noteRows);
			for (RowState& row : state.rows) {
				const auto now = std::ranges::find(clip->noteRows, row.serial, &NoteRow::serial);
				if (now == clip->noteRows.end()) {
					changed = true;
					continue;
				}
				changed = changed || now->y() != row.y;
				if (row.notes && same_notes(*row.notes, now->notes)) {
					row.notes.reset();
				}
				else {
					changed = true;
				}
			}
			return !changed;
		});
	}
};

ScaleSnapshot::ScaleSnapshot(std::unique_ptr<Held> held) noexcept : held_(std::move(held)) {
}
ScaleSnapshot::ScaleSnapshot(ScaleSnapshot&& other) noexcept = default;
ScaleSnapshot& ScaleSnapshot::operator=(ScaleSnapshot&& other) noexcept = default;
ScaleSnapshot::~ScaleSnapshot() = default;

std::expected<std::optional<ScaleSnapshot>, Error> ScaleSnapshot::record(Context& ctx,
                                                                         const ScaleChangeRequest& request) {
	std::unique_ptr<Held> held;
	try {
		held = Held::capture(ctx.song, nullptr, named_clip(request));
	} catch (deluge::exception&) {
		held.reset(); // the change is still made, with no undo
	}
	std::optional<Keeper> keeper;
	if (held) {
		keeper.emplace(held->clips);
	}
	const Error error = apply_request(ctx.song, request, keeper ? &*keeper : nullptr);
	if (error != Error::NONE) {
		return std::unexpected(error);
	}
	if (!held) {
		return std::optional<ScaleSnapshot>{};
	}
	held->key_after = ctx.song.project.scale.key;
	held->user_scale_after = ctx.song.project.scale.user_scale_notes;
	for (ClipState& state : held->clips) {
		if (const InstrumentClip* clip = clip_with_id(ctx.song, state.clip_id)) {
			state.y_scroll_after = clip->yScroll;
		}
	}
	held->prune(ctx.song);
	return std::optional<ScaleSnapshot>{ScaleSnapshot{std::move(held)}};
}

std::optional<ScaleSnapshot> ScaleSnapshot::restore(Context& ctx) && {
	::Song& song = ctx.song;
	std::unique_ptr<Held> inverse;
	try {
		inverse = Held::capture(song, &held_->clips);
		for (ClipState& state : inverse->clips) {
			state.detached.reserve(state.rows.size());
		}
	} catch (deluge::exception&) {
		inverse.reset(); // restored anyway, with no way back
	}

	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStack* songStack = setupModelStackWithSong(memory, &song);
	for (ClipState& state : held_->clips) {
		InstrumentClip* clip = clip_with_id(song, state.clip_id);
		if (clip == nullptr) {
			continue;
		}
		clip->stopAllNotesPlaying(songStack->addTimelineCounter(clip));
		ClipState* back = nullptr;
		if (inverse) {
			const auto found = std::ranges::find(inverse->clips, state.clip_id, &ClipState::clip_id);
			back = found != inverse->clips.end() ? &*found : nullptr;
		}

		// Rows the change made go; the inverse keeps them, whole, to make them again
		for (int32_t i = std::ssize(clip->noteRows) - 1; i >= 0; i--) {
			if (row_state(state, clip->noteRows[i].serial()) != nullptr) {
				continue;
			}
			const std::optional<deluge::project::NoteRowId> id = clip->noteRows[i].row_id();
			NoteRow taken = clip->detachNoteRowAtIndex(i);
			if (back != nullptr) {
				back->detached.push_back(DetachedRow{.row = std::move(taken), .id = id}); // within what was reserved
			}
		}
		// Rows it kept go back to their pitch and notes
		for (NoteRow& row : clip->noteRows) {
			RowState* was = row_state(state, row.serial());
			row.setY(was->y);
			if (was->notes) {
				row.notes = std::move(*was->notes);
			}
		}
		for (int32_t i = 1; i < std::ssize(clip->noteRows); i++) {
			for (int32_t j = i; j > 0 && clip->noteRows[j - 1].y() > clip->noteRows[j].y(); j--) {
				clip->noteRows.swapRows(j - 1, j);
			}
		}
		// Rows it took out come back, whole, as they were
		for (DetachedRow& gone : state.detached) {
			if (RowState* was = row_state(state, gone.row.serial())) {
				gone.row.setY(was->y);
				if (was->notes) {
					gone.row.notes = std::move(*was->notes);
				}
			}
			if (clip->attachNoteRow(std::move(gone.row), gone.id) == nullptr) {
				inverse.reset(); // the row is lost: the state this would undo to never existed
				back = nullptr;
			}
		}
		clip->yScroll = state.y_scroll;
		clip->inScaleMode = state.in_scale_mode;
		clip->setColourOffset(state.colour_offset);
		clip->expectEvent();
	}
	song.project.scale.key = held_->key;
	song.project.scale.user_scale_notes = held_->user_scale;

	if (!inverse) {
		return std::nullopt;
	}
	// Restoring the inverse puts back the key and the scrolls this snapshot's change left, and records the ones it
	// restored
	inverse->key = held_->key_after;
	inverse->user_scale = held_->user_scale_after;
	inverse->key_after = held_->key;
	inverse->user_scale_after = held_->user_scale;
	for (ClipState& back : inverse->clips) {
		if (const auto was = std::ranges::find(held_->clips, back.clip_id, &ClipState::clip_id);
		    was != held_->clips.end()) {
			back.y_scroll = was->y_scroll_after;
			back.y_scroll_after = was->y_scroll;
		}
	}
	inverse->prune(song);
	return ScaleSnapshot{std::move(inverse)};
}

bool ScaleSnapshot::absorb(ScaleSnapshot&& later) {
	if (!held_ || !later.held_) {
		return false;
	}
	try {
		for (ClipState& theirs : later.held_->clips) {
			const auto mine = std::ranges::find(held_->clips, theirs.clip_id, &ClipState::clip_id);
			if (mine == held_->clips.end()) {
				// Unchanged since this snapshot was taken, or it would be here: as it was then
				held_->clips.push_back(std::move(theirs));
				continue;
			}
			mine->y_scroll_after = theirs.y_scroll_after;
			for (RowState& row : theirs.rows) {
				RowState* kept = row_state(*mine, row.serial);
				// A row made since this snapshot is removed by restoring it; one whose notes this one did not need
				// still had them as they were then
				if (kept != nullptr && !kept->notes && row.notes) {
					kept->notes = std::move(row.notes);
				}
			}
			for (DetachedRow& gone : theirs.detached) {
				// A row there when this snapshot was taken comes back; one made since goes with `later`
				if (row_state(*mine, gone.row.serial()) != nullptr) {
					mine->detached.push_back(std::move(gone));
				}
			}
		}
	} catch (deluge::exception&) {
		return false;
	}
	held_->key_after = later.held_->key_after;
	held_->user_scale_after = later.held_->user_scale_after;
	return true;
}

std::size_t ScaleSnapshot::memory_bytes() const noexcept {
	std::size_t bytes = sizeof(*this);
	if (!held_) {
		return bytes;
	}
	bytes += sizeof(Held) + held_->clips.capacity() * sizeof(ClipState);
	for (const ClipState& state : held_->clips) {
		bytes += state.rows.capacity() * sizeof(RowState) + state.detached.capacity() * sizeof(DetachedRow);
		for (const RowState& row : state.rows) {
			bytes += row.notes ? row.notes->capacity() * sizeof(Note) : 0;
		}
		for (const DetachedRow& gone : state.detached) {
			bytes += gone.row.notes.capacity() * sizeof(Note);
		}
	}
	return bytes;
}

} // namespace deluge::edits
