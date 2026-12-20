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

#include "base/error.h"
#include "model/action/action_logger.h"
#include "model/clip/clip_writes.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "modulation/action/action_type.h"
#include "project/topology/ids.h"

import std.compat;

class Action;
class AudioOutput;
class Clip;
class Instrument;
class InstrumentClip;
class Output;
class Song;

/// Track Edits: a track made or taken away, naming its output by its track id. The topology is the only truth of the
/// track list; the list follows it (model::reconcile_tracks), an output off it waiting in the song's pool, held by the
/// steps that can bring its track back.
namespace deluge::edits {

/// The step a track gesture opens: one of its own; with none to open (a menu up), the history breaks rather than leave
/// older steps undoing onto a list they never saw.
inline constexpr StepOpening kTrackStep{
    .type = ActionType::TRACK_EDIT, .addition = ActionAddition::NOT_ALLOWED, .break_history_without_step = true};

/// @brief Adds a track for the output the song's pool holds under its id, at a place in the song's order. Its undo is
///        the versions of the records it wrote: the track, the order, and the output's own records (Song::adoptOutput,
///        written here so the step holds them).
class CreateTrack final : public ReversibleEdit {
public:
	/// @param id    The track's id: the output's, held in the song's pool (park_new_output).
	/// @param place Its place in the song's order (clamped to the end).
	CreateTrack(project::TrackId id, int32_t place) : id_{id}, place_{place} {}

	/// @return No inverse (its undo is versions); Error::BUG, with nothing written, when the pool holds no output
	///         under its id or a track already has it.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::TrackId id_;
	int32_t place_;
};

/// @brief Takes a track out of the song: its empty instances erased, every track recording from it recording from none,
///        then its track record and its place in the order. The list follows, its output parked while a step holds it
///        (OutputPool). Its undo is the versions of the records it wrote.
class DeleteTrack final : public ReversibleEdit {
public:
	/// @param id The track to delete.
	explicit DeleteTrack(project::TrackId id) : id_{id} {}

	/// @return No inverse (its undo is versions); Error::BUG, with nothing written, when there is no such track or no
	///         listed output for it, an instance of it plays a clip, or it is the song's last track.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::TrackId id_;
};

/// @brief Moves a track one place through the song's order, the list following it. Its undo is the version of the order
///        it replaced.
class MoveTrack final : public ReversibleEdit {
public:
	/// @param track     The track to move.
	/// @param direction +1 for the next place in the song's order, -1 for the previous.
	MoveTrack(project::TrackId track, int8_t direction) : track_{track}, direction_{direction} {}

	/// @return No inverse (its undo is versions), with nothing written at either end of the order; Error::BUG, with
	///         nothing written, for no such track or a @p direction other than +1 or -1.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::TrackId track_;
	int8_t direction_;
};

/// @brief Puts the instrument the song's pool holds under one track id on another instrument's track
///        (model::replace_track_records), or an audio output on a track with no clips left (a convert to audio). Its
///        undo is the versions of the records it wrote, and an inverse moving the clips back (their track records are
///        not versioned).
class ReplaceTrack final : public ReversibleEdit {
public:
	/// @param old_track The track whose instrument is replaced: a listed instrument.
	/// @param new_track The replacing output's id: one the song's pool holds (park_new_output); an audio output only
	///                  for a track with no clips.
	/// @param keep_rows_with_midi_input The clips' rows with a learned MIDI input stay rows of their clips.
	/// @param moves_clips_back Its undo moves the clips back: not within a run, whose first replace's undo moves them
	///                         back from wherever the run left them (and whose pairs then fold, holding no device the
	///                         run passed over).
	ReplaceTrack(project::TrackId old_track, project::TrackId new_track, bool keep_rows_with_midi_input = true,
	             bool moves_clips_back = true)
	    : old_track_{old_track}, new_track_{new_track}, keep_rows_with_midi_input_{keep_rows_with_midi_input},
	      moves_clips_back_{moves_clips_back} {}

	/// @return A SetClipsTrack moving the clips back beside the versions (none for a kit on either side, an audio
	///         output, or @p moves_clips_back false); Error::BUG, with nothing changed, when either output is missing,
	///         the old one is audio, or an audio output would replace a track with clips.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::TrackId old_track_;
	project::TrackId new_track_;
	bool keep_rows_with_midi_input_;
	bool moves_clips_back_;
};

/// @brief Moves clips onto a track's output, their track records naming it (the clips stage moves them). The inverse a
///        ReplaceTrack keeps beside its versions: it reverts after them, once the track it names is listed again.
class SetClipsTrack final : public ReversibleEdit {
public:
	SetClipsTrack(std::vector<project::ClipId> clips, project::TrackId track, bool keep_rows_with_midi_input)
	    : clips_{std::move(clips)}, track_{track}, keep_rows_with_midi_input_{keep_rows_with_midi_input} {}

	/// @return A SetClipsTrack back to the track the first clip was on; a clip the records no longer hold is left out.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool follows_versions() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override {
		return sizeof(*this) + (clips_.capacity() * sizeof(project::ClipId));
	}

private:
	std::vector<project::ClipId> clips_;
	project::TrackId track_;
	bool keep_rows_with_midi_input_;
};

/// @brief Hands a clip's launch state to the clip taking its place (a kit replace's copy), and back on undo. It reverts
///        after the step's others: the clip it hands to is listed again by then, stopped as an undo lists it.
class ClipLaunchHandOver final : public ReversibleEdit {
public:
	/// @param copy_mute The receiving clip takes the other's learned mute command too: the forward apply's, whose step
	///                  holds the table's versions; its inverses leave the table to them.
	/// @param back      The launch state the way back gives @p from (a convert's audio clip starts silent, its
	///                  original plays on after the undo); none: @p launch.
	ClipLaunchHandOver(project::ClipId from, project::ClipId to, model::ClipLaunch launch, bool copy_mute,
	                   std::optional<model::ClipLaunch> back = std::nullopt)
	    : from_{from}, to_{to}, launch_{launch}, back_{back.value_or(launch)}, copy_mute_{copy_mute} {}

	/// @return The hand-over back; Error::BUG, with nothing changed, when @p to is not listed.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return copy_mute_; }
	[[nodiscard]] bool follows_versions() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipId from_;
	project::ClipId to_;
	model::ClipLaunch launch_;
	model::ClipLaunch back_;
	bool copy_mute_;
};

/// @brief [interaction] Replaces @p old's instrument by @p now (made, or woken from the pool) as one step: @p now
///        parked for the step (park_new_output), then a ReplaceTrack. With a kit on either side, @p old's clips are
///        swapped for copies first in the same step (an AddClip copy each in its original's place, its instances
///        pointed at the copy, the original removed and kept, its launch state handed over): the replace remaps only
///        the copies, and undo brings the originals back as they were. Within a run (the newest step holds @p
///        opening's run): a kit's clips are the run's copies already, and move with no swap; a kit replacing any
///        other instrument reverts the run's step and replaces the device the run started from afresh, the run still
///        one step. A run's step opened afresh is keyed by @p old's track (a broken run's completion starts its own).
/// @return The edit's result; Error::UNSPECIFIED when the run's step would not revert, with nothing changed.
/// @param keep_rows_with_midi_input The clips' rows with a learned MIDI input stay rows of their clips.
[[nodiscard]] Error replace_track(Context& ctx, ::Instrument& old, ::Instrument& now, StepOpening opening,
                                  Action** step = nullptr, bool keep_rows_with_midi_input = true);

/// @brief [interaction] Moves @p clip, which has no arrangement instance, onto @p target's track as one step: a target
///        not yet in the song parked and listed first (a CreateTrack at the song's start, as Song::addOutput lists
///        one); with a kit on either side, the clip swapped for a copy on the target's track, the original removed and
///        kept; otherwise moved (SetClipTrack). The track it leaves, with no clips left, is deleted in the same step.
///        A holder of @p clip follows it by place (place_of, clip_at).
/// @return The first edit's error, with what came before it in the step.
[[nodiscard]] Error move_clip_to_output(Context& ctx, ::InstrumentClip& clip, ::Output& target, StepOpening opening,
                                        Action** step = nullptr);

/// @brief [interaction] Turns @p old's track into an audio track as one step: @p clip, its one clip (none: a track with
///        no clips), leaves the list, kept for the undo; a new audio output takes the track's place, state and
///        instances (ReplaceTrack), @p old kept in the pool; and an audio clip made from @p clip is handed in in its
///        place, taking its launch state.
/// @return The audio output; Error::BUG for an audio @p old or a clip not its, and the first edit's error, with what
///         came before it in the step.
[[nodiscard]] std::expected<::AudioOutput*, Error> convert_to_audio(Context& ctx, ::Output& old, ::InstrumentClip* clip,
                                                                    StepOpening opening);

/// A clip's place: its list and its index there. A replace or move with a kit on either side swaps a clip for a copy
/// in its place, so a holder of the clip finds the copy there.
struct ClipPlace {
	model::ClipList list;
	int32_t index;
};

/// @return @p clip's place in @p song's lists; none when it is in neither.
[[nodiscard]] std::optional<ClipPlace> place_of(const ::Song& song, const ::Clip& clip);

/// @return The clip at @p place in @p song's lists; null when there is none there, or no place.
[[nodiscard]] ::Clip* clip_at(const ::Song& song, const std::optional<ClipPlace>& place);

/// @return The step a preset step on a track opens, or joins while it holds the run from @p origin, the track the run
///         started from (a replace gives the track a new id).
[[nodiscard]] constexpr StepOpening preset_run_step(project::TrackId origin) {
	return StepOpening{.type = kTrackStep.type,
	                   .addition = ActionAddition::ALLOWED,
	                   .break_history_without_step = true,
	                   .join_same_scope_only = true,
	                   .run = RunKey{.key = MergeKey::PresetRun, .scope = std::to_underlying(origin)}};
}

/// @return The step a preset step on @p track opens or joins: the run's from the track it started on while the run is
///         on @p track (preset_run_landed), else a run from @p track.
[[nodiscard]] StepOpening preset_step_on(project::TrackId track);

/// @brief The run @p opening is of (preset_step_on's) is on @p now: a replace gave its track a new id.
void preset_run_landed(const StepOpening& opening, project::TrackId now);

/// @return The track the preset run now on @p current started from, while the history's newest step is that run's:
///         its device, which the run holds, a step back in the run wakes on @p current (spec decision 7). Nullopt
///         when no run is on @p current.
[[nodiscard]] std::optional<project::TrackId> preset_run_origin(project::TrackId current);

/// @brief A preset step on @p current that landed on @p landed: when that is the device the run started from (which
///        its step holds, so it is woken only so), the step is the run's undo, which lists it again as the run found
///        it, and leaves nothing to redo; the run then records nothing (spec decision 7).
/// @return Whether @p landed was the run's first device, and the run was undone.
[[nodiscard]] bool step_back_to_run_origin(const ::Output& landed, project::TrackId current);

/// @return The step a preset browser's visit @p visit opens, or joins while it holds the visit's run.
[[nodiscard]] constexpr StepOpening preset_visit_step(uint32_t visit) {
	return StepOpening{.type = kTrackStep.type,
	                   .addition = ActionAddition::ALLOWED,
	                   .break_history_without_step = true,
	                   .join_same_scope_only = true,
	                   .run = RunKey{.key = MergeKey::PresetVisit, .scope = visit}};
}

/// @return The run of @p track's moves while it is held: one step, which its release closes.
[[nodiscard]] constexpr RunKey track_order_run(project::TrackId track) {
	return RunKey{.key = MergeKey::TrackOrder, .scope = std::to_underlying(track)};
}

/// @return The step a held track's moves open, or join while it holds their run; with none to open (a menu up), the
///         history breaks, as a track gesture's does.
[[nodiscard]] constexpr StepOpening track_order_step(project::TrackId track) {
	return StepOpening{.type = kTrackStep.type,
	                   .addition = ActionAddition::ALLOWED,
	                   .break_history_without_step = true,
	                   .join_same_scope_only = true,
	                   .run = track_order_run(track)};
}

/// @brief [interaction] Puts @p output, made or woken for a new track, in @p song's pool for a CreateTrack to list: its
///        id first (a new one when it has none, or one another output's record holds); one already parked keeps its
///        place and its id.
/// @return Its track id.
[[nodiscard]] project::TrackId park_new_output(::Song& song, ::Output& output);

} // namespace deluge::edits
