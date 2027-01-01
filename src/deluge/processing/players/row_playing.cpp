/*
 * Copyright © 2014-2026 Synthstrom Audible Limited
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

// A clip's rows as its clip player plays them: each row's step through its notes (the note-ons gathered, their
// probability, iterance and fill decided once every row has stepped), its seek, its resume and its stop. Moved from
// NoteRow and InstrumentClip with their bodies kept (the order of the random draws included): the render plays a
// melodic clip's rows from their published records, and walks the model's row list only for a clip whose render still
// does (players::render_walks_rows()) or off the render.

#include "definitions.h"
#include "memory/heaps.h"
#include "model/note/note.h"
#include "model/note/note_vector.h"
#include "processing/players/clip_player.h"
#include "processing/players/played_row.h"

#include "definitions_cxx.hpp"
#include "model/channel/take_repeats.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/lane_owner.h"
#include "model/model_log.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/note/row_params.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/params/staged_repeat.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/active_clip_sets.h"
#include "processing/players/player_block.h"
#include "processing/players/row_play_hold.h"
#include "processing/players/row_player.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/iterance.h"
#include "project/lane_play.h"
#include "project/note.h"
#include "project/note_probability.h"
#include "util/functions.h"
#include "util/render_model_writes.h"

#include "util/notify.h"

import deluge.base.contract;
import std.compat;

using namespace deluge::site::literals;
using deluge::model::model_log;

namespace deluge::players {

namespace {
/// @return @p clip_stack naming @p row as the render plays it: by its model row where the walk has one, else by its
///         stack id alone (its published place, or a kit row's slot).
ModelStackWithNoteRow* row_stack_of(ModelStackWithTimelineCounter& clip_stack, const PlayedRow& row) {
	return row.kit_slot ? clip_stack.addKitSlot(row.stack_id) : clip_stack.addNoteRow(row.stack_id, row.model);
}
} // namespace

bool ClipPlayer::plays_published() const {
	return memory::onRenderTier() && !render_walks_rows(clip_) && reachable();
}

const RowPlayer* ClipPlayer::slot_player(int32_t slot) const noexcept {
	if (slot < 0 || slot >= std::ssize(rows_)) {
		return nullptr;
	}
	const RowPlayer& player = rows_[static_cast<std::size_t>(slot)];
	return player.pending || player.record == nullptr ? nullptr : &player;
}

std::optional<SlotPlay> ClipPlayer::slot_play(int32_t slot) const {
	const RowPlayer* player = slot_player(slot);
	if (player == nullptr) {
		return std::nullopt;
	}
	const PlayedRow row{.player = const_cast<RowPlayer*>(player), .record = player->record};
	const bool playing_reversed = reversed(row);
	return SlotPlay{.pos = last_pos(row),
	                .live_pos = static_cast<int32_t>(live_pos(row, playing_reversed)),
	                .length = length(row),
	                .repeat_count = repeat_count_of(row),
	                .reversed = playing_reversed,
	                .independent = row.independent(),
	                .direction = direction_of(row)};
}

bool ClipPlayer::seek_kit_params(ModelStackWithTimelineCounter& stack, uint32_t pos) {
	if (clip_.output == nullptr || clip_.output->type != OutputType::KIT || !plays_published()) {
		return false;
	}
	for (RowPlayer& row : rows_) {
		if (row.pending || row.record == nullptr || row.params == nullptr) {
			continue;
		}
		ParamManagerForTimeline& manager = row.params->manager;
		if (!manager.mightContainAutomation()) {
			continue;
		}
		const model::LaneOwner owner =
		    row.drum != nullptr ? model::owner_of(*row.drum) : model::owner_of(*clip_.output);
		const PlayedRow played{.player = &row, .record = row.record, .stack_id = slot_of(row), .kit_slot = true};
		ModelStackWithThreeMainThings* rowStack = row_stack_of(stack, played)->addOtherTwoThings(owner, &manager);
		manager.setPlayPos(pos, rowStack, rowStack->isCurrentlyPlayingReversed());
	}
	return true;
}

bool ClipPlayer::slot_allows_note_tails(ModelStackWithNoteRow& stack) const {
	const RowPlayer* row = slot_player(stack.noteRowId);
	if (row == nullptr || row->drum == nullptr || row->params == nullptr) {
		return true;
	}
	return row->drum->allowNoteTails(
	    stack.addOtherTwoThings(model::owner_of(*row->drum), &row->params->manager)->addSoundFlags());
}

PlayedRow ClipPlayer::played_row(NoteRow& row, int32_t stack_id, RowPlayer& scratch) noexcept {
	RowPlayer* player = row_player_to_write(clip_, row);
	return {.player = player != nullptr ? player : &scratch,
	        .model = &row,
	        .stack_id = stack_id,
	        .scratch = player == nullptr};
}

template <class Fn>
void ClipPlayer::for_each_row(Fn fn) {
	if (plays_published()) {
		const RowListOffLimits off_limits; // the rows play from their records: a model row read is a fault
		// A kit row's stack id is its place in the rows (the published table's order), a melodic row's its y
		const bool kit = kit_;
		for (RowPlayer& player : rows_) {
			if (player.pending || player.record == nullptr) {
				player.missed_steps = true; // made since the table the render took: it plays from the next, sought
				continue;
			}
			PlayedRow row{.player = &player,
			              .record = player.record,
			              .stack_id = kit ? slot_of(player) : player.record->y,
			              .kit_slot = kit};
			fn(row);
		}
		return;
	}
	for (int32_t i = 0; i < std::ssize(clip_.noteRows); i++) {
		NoteRow& model = clip_.noteRows[i];
		RowPlayer scratch;
		PlayedRow row = played_row(model, clip_.getNoteRowId(&model, i), scratch);
		fn(row);
	}
}

bool ClipPlayer::reversed(const PlayedRow& row) const noexcept {
	// Under a few different conditions, we just use the Song's or the parent Clip's reversing status
	if (row.direction() == SequenceDirection::OBEY_PARENT
	    && (row.loop_length() == 0 || clip_.sequenceDirectionMode != SequenceDirection::PINGPONG)) {
		return clip_.currentlyPlayingReversed;
	}
	return row.player->reversed(); // Otherwise, we use the row's local one
}

int32_t ClipPlayer::length(const PlayedRow& row) const noexcept {
	const int32_t own = row.loop_length();
	return own != 0 ? own : clip_.getLoopLength();
}

int32_t ClipPlayer::last_pos(const PlayedRow& row) const noexcept {
	return row.independent() ? row.player->pos() : clip_.getLastProcessedPos();
}

int32_t ClipPlayer::repeat_count_of(const PlayedRow& row) const noexcept {
	return row.independent() && row.player != nullptr ? row.player->repeat_count() : clip_.repeatCount;
}

SequenceDirection ClipPlayer::direction_of(const PlayedRow& row) const noexcept {
	return row.direction() == SequenceDirection::OBEY_PARENT ? clip_.sequenceDirectionMode : row.direction();
}

// That's *cut* - as in, cut out abruptly. If it's looping, and the user isn't stopping it, that's not a cut.
// A cut could be if the Session-Clip is armed to stop, or if we're getting to the end of a instance in Arranger
int32_t ClipPlayer::cut_pos(const PlayedRow& row, const ModelStackWithTimelineCounter& clip_stack) const {
	if (!row.independent()) {
		return clip_.getPosAtWhichPlaybackWillCut(&clip_stack);
	}
	if (currentPlaybackMode != &session) {
		return 2147483647; // TODO: this
	}
	// Might need Arrangement-recording logic here, like in Session::getPosAtWhichClipWillCut()...
	// FYI that function's code basically mirrors this one - you should look at them together.
	bool playing_reversed = reversed(row);
	int32_t cutPos;
	if (session.willClipContinuePlayingAtEnd(&clip_stack)) {
		cutPos = playing_reversed ? (-2147483648) : 2147483647; // If it's gonna loop, it's not gonna cut
	}
	else {
		int32_t ticksTilLaunchEvent = session.launchEventAtSwungTickCount - playbackHandler.lastSwungTickActioned;
		if (playing_reversed) {
			ticksTilLaunchEvent = -ticksTilLaunchEvent;
		}
		cutPos = last_pos(row) + ticksTilLaunchEvent; // Might return a pos beyond the loop length
	}
	// If pingponging, that's actually going to get referred to as a cut.
	if (direction_of(row) == SequenceDirection::PINGPONG) {
		if (playing_reversed) {
			if (cutPos < 0) {
				// Check we're not right at pos 0, as we briefly will be when we pingpong at the right-hand end
				cutPos = last_pos(row) ? 0 : -length(row);
			}
		}
		else {
			cutPos = std::min(cutPos, length(row));
		}
	}
	return cutPos;
}

Advance ClipPlayer::advance_at(const PlayedRow& row, const ModelStackWithTimelineCounter& clip_stack,
                               int32_t ticks_since_last, bool playing_reversed, bool did_pingpong,
                               bool may_interpolate) const {
	namespace lane_play = project::lane_play;
	const bool recording = playbackHandler.isCurrentlyRecording();
	return {.ticks_since_last = ticks_since_last,
	        .at = {.pos = last_pos(row),
	               .length = length(row),
	               .reversed = playing_reversed,
	               .pingponged = did_pingpong,
	               .may_interpolate = may_interpolate},
	        .recording = {
	            .active = recording,
	            .arranging_song = false, // a clip's row, never the song
	            .ticks_to_clear = recording ? static_cast<int32_t>((uint16_t)lane_play::kSamplesToClearAfterRecord
	                                                               / playbackHandler.getTimePerInternalTick())
				                            : 0,
	            .cut_pos = recording ? cut_pos(row, clip_stack) : 0,
	        }};
}

OwnerPlayers ClipPlayer::players_of(const PlayedRow& row) {
	Instrument& instrument = *static_cast<Instrument*>(clip_.output);
	if (row.model != nullptr) {
		return instrument.playersFor(clip_, *row.model);
	}
	ActiveClipSets& sets = instrument.active_sets();
	OwnerPlayers players{.clip = sets.clip() == &clip_ ? &sets : nullptr, .row_id = row.player->id};
	// A kit's sound drum row played as published: its drum's player, where it plays the row's params
	if (row.kit_slot) {
		deluge::contract::audit(clip_.output->type == OutputType::KIT); // a clip changes kind only as a copy
		players.instance = static_cast<Kit&>(instrument).drum_player_of(*row.player);
	}
	return players;
}

bool ClipPlayer::auditioning(const PlayedRow& row) const {
	if (clip_.output->type == OutputType::KIT) {
		Drum* drum = row.drum();
		return drum != nullptr && drum->auditioned;
	}
	return static_cast<MelodicInstrument*>(clip_.output)->notesAuditioned.contains(row.y());
}

void ClipPlayer::mpe_values(const PlayedRow& row, int16_t* values) {
	if (row.model != nullptr) {
		row.model->getMPEValues(nullptr, values); // its own expression set
		return;
	}
	// A melodic row's expression is what its instrument's clip player plays of its set
	ActiveClipSets& sets = static_cast<Instrument*>(clip_.output)->active_sets();
	for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
		const std::optional<int32_t> value =
		    sets.clip() == &clip_ ? sets.row_value_of(row.player->id, m) : std::optional<int32_t>{};
		values[m] = static_cast<int16_t>(value.value_or(0) >> 16);
	}
}

// Returns num ticks til next event
int32_t ClipPlayer::play_row(ModelStackWithTimelineCounter& clip_stack, PlayedRow& row, int32_t ticksSinceLast,
                             PendingNoteOnList* pendingNoteOnList) {
	InstrumentClip* clip = &clip_;
	ModelStackWithNoteRow* modelStack = row_stack_of(clip_stack, row);
	RowPlayer& player = *row.player;

	int32_t effectiveLength = length(row);
	bool playingReversedNow = reversed(row);
	bool didPingpong = false;

	// If we have an independent play-pos, we need to check if we've reached the end (right of left) of this NoteRow.
	if (row.independent()) {

		// Remember, the row's position has already been incremented during call to Clip::incrementPos().

		// Deal with recording from session to arrangement (a take's rows are the model's: render_walks_rows()).
		if (row.model != nullptr && row.loop_length() // Only if independent *length* - which isn't always the case when
		                                              // we have independent play pos.
		    && playbackHandler.recording == RecordingMode::ARRANGEMENT
		    && player.pos() == (playingReversedNow ? 0 : effectiveLength) // If reached end (or start) of row length.
		    && clip->isArrangementOnlyClip()) {
			NoteRow& take = *row.model;

			alignas(ModelStackWithAutoParam) char otherModelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithNoteRow* otherModelStackWithNoteRow =
			    clip->duplicateModelStackForClipBeingRecordedFrom(modelStack, otherModelStackMemory);

			NoteRow* otherNoteRow = otherModelStackWithNoteRow->getNoteRowAllowNull();

			if (otherNoteRow) {

				// The notes are already past the length, written ahead by the drain (keepNoteRepeatsAhead()); the
				// render grows the length into them. The interaction tier appends the repeat's automation before its
				// next job
				if (!take.repeat_ready(effectiveLength)) {
					channel::note_take_repeat_late();
				}
				take.grow_take_length(otherNoteRow->heard_loop_length());
				effectiveLength = take.heard_loop_length(); // Re-get, since we changed it.

				modulation::appendRepeatIntoRowCopies(take, modelStack, otherModelStackWithNoteRow);
				// The repeat plays from its staged snapshots, published here
				(void)modulation::swapStagedRowRepeat(take, modelStack, otherModelStackWithNoteRow);
				modulation::countRowRepeat(take);
				modulation::takeLoopEnded(*clip, &take);
			}
		}

		if (playingReversedNow) {

			// If actually got left of zero, it's time to loop, and normally this wouldn't happen if pingponging
			// because direction changes right when we hit zero.
			if (player.pos() < 0) {
				player.set_pos(player.pos() + effectiveLength);
			}

			// Normally we do the pingpong when we hit pos 0, so the direction will change and we'll start going
			// right again now, in time for NoteRows and stuff to know the direction as they're processed and
			// predict what notes we're going to hit next etc.
			if (!player.pos()) { // Possibly only just became the case
				player.set_repeat_count(player.repeat_count() + 1);
				if (direction_of(row) == SequenceDirection::PINGPONG) {
					player.set_pos(-player.pos()); // In case it did get left of zero.
					playingReversedNow = !playingReversedNow;
					player.set_reversed(playingReversedNow);
					didPingpong = true;
				}
			}
		}
		else {

			int32_t ticksTilEnd = effectiveLength - player.pos();
			if (ticksTilEnd <= 0) { // Yes, note it might not always arrive directly at the end. When (Audio)
			                        // Clip length is shortened,
				// the lastProcessedPos is altered, but it could be that many swung ticks have actually passed
				// since we last processed, so there might be a big jump forward and we end up past the loop
				// point.

				player.set_pos(player.pos() - effectiveLength);
				player.set_repeat_count(player.repeat_count() + 1);

				if (direction_of(row) == SequenceDirection::PINGPONG) {
					// Normally we'll have hit the exact loop point, meaning lastProcessedPos will have wrapped
					// to 0, above. But just in case we went further, and need to wrap back to somewhere nearish
					// the right-hand edge of the Clip...
					if (player.pos() > 0) {
						player.set_pos(effectiveLength - player.pos());
					}
					playingReversedNow = !playingReversedNow;
					player.set_reversed(playingReversedNow);
					didPingpong = true;
				}
			}
		}
	}

	int32_t ticksTilNextParamManagerEvent = 2147483647;

	// The players the row's sets play from. A sound drum's player no switch has bound yet is bound now, where it stands
	Drum* drum = row.drum();
	OwnerPlayers players = players_of(row);
	if (drum != nullptr && drum->type == DrumType::SOUND && players.instance == nullptr
	    && clip->output->type == OutputType::KIT && clip->output->getActiveClip() == clip) {
#if ALPHA_OR_BETA_VERSION
		playerDemandBinds++;
#endif
		static_cast<Kit*>(clip->output)->bindDrum(*static_cast<SoundDrum*>(drum));
		players = players_of(row);
	}
	// Stepped where a player has automation to step
	if (players.has_automation()) {
		if (didPingpong) {
			players.pingponged();
		}

		bool mayInterpolate = drum ? drum->type == DrumType::SOUND : (clip->output->type == OutputType::SYNTH);
		// We'll not interpolate for CV, just for efficiency. Since our CV output steps are limited anyway, this
		// is probably reasonably reasonable.

		if (const std::optional<int32_t> next = players.advance(
		        advance_at(row, clip_stack, ticksSinceLast, playingReversedNow, didPingpong, mayInterpolate))) {
			ticksTilNextParamManagerEvent = *next;
		}
	}

	int32_t ticksTilNextNoteEvent = 2147483647;
	// A take's row may hold its next repeat past its length: the notes that play are those within it
	const int32_t played = row.played_until(effectiveLength);
	int32_t effectiveCurrentPos = last_pos(row); // May have got incremented above
	int32_t effectiveForwardPos =
	    playingReversedNow ? (effectiveLength - effectiveCurrentPos - 1) : effectiveCurrentPos;

	// If we've "arrived" at a note we actually just recorded, reset the ignore state
	if (effectiveForwardPos >= player.ignore_note_ons_before()
	    || (effectiveForwardPos < ticksSinceLast
	        && (effectiveForwardPos + effectiveLength - ticksSinceLast) >= player.ignore_note_ons_before())) {
		player.set_ignore_note_ons_before(0);
	}

	const NoteVector& notes = row.notes();

	if (row.muted()) {
		// A note the row sounds ends here: the render may have started it from the record from before the mute, in
		// the pass the mute's own stop came before
		if (player.sounding()) {
			stop_row(*modelStack, row, true);
		}
noFurtherNotes:
		// If this NoteRow has independent length set, make sure we come back at its end. Otherwise, the Clip
		// handles this.
		if (row.loop_length()) {
			ticksTilNextNoteEvent = effectiveCurrentPos;
			if (!playingReversedNow) {
				ticksTilNextNoteEvent = row.loop_length() - ticksTilNextNoteEvent;
			}
			else if (!ticksTilNextNoteEvent) {
				ticksTilNextNoteEvent =
				    row.loop_length(); // Wrap from 0 up to length. Need to do this when playing reversed.
			}
		}
	}

	else {
		bool justStoppedConstantNote = false;
		bool alreadySearchedBackwards = false;
		const Note* thisNote = nullptr;

		// If user is auditioning note...
		if (auditioning(row)) {

			// If they've also just recorded a note and it was quantized later, we do need to keep an eye out
			// for it, despite the fact that we're auditioning.
			if (effectiveForwardPos < player.ignore_note_ons_before()) {
				goto currentlyOff;
			}

			// There's nothing else we can do.
			goto noFurtherNotes;
		}

		// If a note is currently playing, all we can do is see if it's stopped yet.
		if (player.sounding()) {

			if (played == 0) {
stopNote:
				// Ideally (but optionally) supply the note, so lift-velocity can be used
				stop_row(*modelStack, row, true, thisNote);
			}
			else {

				// First search for the (should-be-existent) note which begins "earlier" than our current pos.
				int32_t searchLessThan = effectiveCurrentPos;

				// If we're playing backwards, we want to include notes whose pos is *equal* to the current pos,
				// which would mean ending right now (cos we're playing backwards).
				searchLessThan += (bool)playingReversedNow;
				// Buuut, a special condition for pingponging to allow notes touching the right-end of this Clip
				// / NoteRow to just keep sounding as the direction changes. Nah actually don't do that.
				//&& (effectiveCurrentPos || getEffectiveSequenceDirectionMode(modelStack) !=
				// SequenceDirection::PINGPONG));

				int32_t i = notes.first_at_or_after(searchLessThan) - 1;
				bool wrapping = (i == -1);
				if (wrapping) {
					i = played - 1;
				}
				thisNote = &notes[i];

				// If playing reversed, we have to check that we've even reached this note yet. Maybe we
				// haven't, and there's actually no note that should be currently playing (e.g. after an undo).
				if (playingReversedNow) {
					int32_t posRelativeToNoteLeftEdge = effectiveCurrentPos - thisNote->pos;
					if (posRelativeToNoteLeftEdge < 0) {
						posRelativeToNoteLeftEdge += effectiveLength;
					}
					if (posRelativeToNoteLeftEdge >= thisNote->length) {
						goto stopNote; // This is probably fine as either ">" or ">="
					}
				}

				int32_t noteLateEdgePos = thisNote->pos; // Depending on play direction, this will be either the
				                                         // left or right edge of the Note.
				if (!playingReversedNow) {
					noteLateEdgePos += thisNote->length;
				}

				if (wrapping) {
					noteLateEdgePos -= effectiveLength;
				}

				ticksTilNextNoteEvent = noteLateEdgePos - effectiveCurrentPos;
				if (playingReversedNow) {
					ticksTilNextNoteEvent = -ticksTilNextNoteEvent;
				}

				// If note ends right now (or even earlier, which shouldn't normally happen but let's be
				// safe)...
				if (ticksTilNextNoteEvent <= 0) {

					// If it's a droning, full-length note...
					if (project::is_drone(*thisNote, effectiveLength)) {

						// If it's a cut-mode sample, though, we want it to stop, so it can get retriggered
						// again from the start. Same for time-stretching - although those can loop themselves,
						// caching comes along and stuffs that up, so let's just stop em.
						if (clip->output->type == OutputType::SYNTH
						    && clip->arpSettings.mode == ArpMode::OFF) { // For Sounds

							if (((SoundInstrument*)clip->output)->hasCutModeSamples(&clip->paramManager)) {
								goto stopNote;
							}

							if (((SoundInstrument*)clip->output)->hasAnyTimeStretchSyncing(&clip->paramManager)) {
								goto stopNote;
							}
						}
						else if (clip->output->type == OutputType::KIT && drum && drum->type == DrumType::SOUND
						         && clip->arpSettings.mode == ArpMode::OFF) { // For Kits
							if (((SoundDrum*)drum)->hasCutModeSamples(row.params())) {
								goto stopNote;
							}

							if (((SoundDrum*)drum)->hasAnyTimeStretchSyncing(row.params())) {
								goto stopNote;
							}
						}

						justStoppedConstantNote = true;
						player.set_sounding(false);
					}

					// Or normal case - just stop sounding the Note.
					else {
						goto stopNote;
					}
				}
			}
		}

		// Now, if no note is playing (even if that only became the case just now as one ended, above)...
		if (!player.sounding()) {
currentlyOff:
			ticksTilNextNoteEvent = 2147483647; // Do it again

			// If no Notes at all...
			if (played == 0) {
				goto noFurtherNotes;
			}

			// Or, more normally, when some Notes do exist...
			else {

				// We want to search for the next note which will sound (which depends on our play direction)...
				int32_t searchPos = effectiveCurrentPos;
				int32_t nextNoteI;

				bool allowingNoteTailsNow; // We'll only bother populating this if playingReversedNow

				// If playing reversed, a bunch of extra logic needs applying
				if (playingReversedNow) {
					allowingNoteTailsNow = clip->allowNoteTails(modelStack);

					// Special case for currentPos 0...
					if (searchPos == 0) {
						if (!allowingNoteTailsNow) {
							if (!alreadySearchedBackwards && played != 0 && !notes[0].pos) {
								nextNoteI = 0;
								goto gotValidNoteIndex;
							}
						}
						effectiveCurrentPos = effectiveLength;
						searchPos = effectiveLength;
					}

					// Or normal case, for all other currentPos's...
					else {
						// Basic case for say synth sounds, when playing reversed, is we want to stop sounding
						// each Note at its "pos". So it's appropriate to just search further-left than that.
						// But for one-shot sounds, we do still sound the Note at the "pos", so we need to
						// include that in the search so we'll see that Note now. But, not if we've actually
						// already sounded it just before (on previous loop of this code) and are now wanting to
						// search past it.
						searchPos += (!allowingNoteTailsNow && !alreadySearchedBackwards);
					}
				}

				// When playing reversed this wants one left of the lower bound (the old LESS), else the bound itself
				nextNoteI = notes.first_at_or_after(searchPos) - (int32_t)playingReversedNow;

				// Or if no further Notes until end of this NoteRow...
				if (nextNoteI < 0 || nextNoteI >= played) {
					// If playing reversed, we might still want to try again, taking notice of a "wrapping" note
					// at the right-hand end of this NoteRow.
					if (playingReversedNow && allowingNoteTailsNow) {
						nextNoteI = played - 1;
					}

					// Otherwise, yeah, there are no further notes, so change course.
					else {
						goto noFurtherNotes;
					}
				}

				// Or if still here, we've decided on a valid note index
gotValidNoteIndex:
				const Note* nextNote = &notes[nextNoteI];
				int32_t newTicksTil = nextNote->pos - effectiveCurrentPos; // Assumes we're playing forwards - it'll get
				                                                           // modified just below otherwise

				// If playing reversed...
				if (playingReversedNow) {
					newTicksTil = -newTicksTil;

					// So long as notes have tails (e.g. they're synth sounds, not one-shot), we of course want
					// to start sounding the note at its right-most edge, which we'll hit a while sooner.
					if (allowingNoteTailsNow) {
						newTicksTil -= nextNote->length;
					}

					// If it's past the wrap-point, we don't care where the Note is anymore. But we might care
					// where the wrap-point is.
					if (newTicksTil < 0) {
						goto noFurtherNotes;
					}
				}

				// If we've arrived at a Note right now...
				if (newTicksTil <= 0) {
					if (effectiveForwardPos >= player.ignore_note_ons_before()) {
						play_note(true, *modelStack, row, nextNote, 0, 0, justStoppedConstantNote, pendingNoteOnList);
					}

					// If playing reversed and not allowing note tails (i.e. doing one-shot drums), we're
					// already at the left-most edge of the note, so immediately stop it again
					// - and we'll then come back near here and look at the *next* Note further to the left, too
					if (playingReversedNow && !allowingNoteTailsNow) {
						alreadySearchedBackwards = true;
						thisNote = nextNote;
						goto stopNote;
					}

					newTicksTil =
					    nextNote->length; // Want this even if we're "skipping" playing the note (why exactly?)
				}

				ticksTilNextNoteEvent = newTicksTil;
			}
		}
	}

	return std::min(ticksTilNextNoteEvent, ticksTilNextParamManagerEvent);
}

int32_t ClipPlayer::play_row(ModelStackWithNoteRow& stack, NoteRow& row, int32_t ticks_since_last,
                             PendingNoteOnList& pending) {
	RowPlayer scratch;
	PlayedRow played = played_row(row, stack.noteRowId, scratch);
	return play_row(*stack.toWithTimelineCounter(), played, ticks_since_last, &pending);
}

void ClipPlayer::play_rows(ModelStackWithTimelineCounter& clip_stack) {
	InstrumentClip& clip = clip_;

	// We need to at least come back when the Clip wraps
	if (clip.lastProcessedPos && clip.currentlyPlayingReversed) {
		ticks_til_next_row_event_ = clip.lastProcessedPos;
	}
	else {
		ticks_til_next_row_event_ = clip.played_loop_length() - clip.lastProcessedPos;
	}

	// see if it's starting or ending - might be needed for iterance
	bool ending = not currentPlaybackMode->willClipContinuePlayingAtEnd(&clip_stack);
	static PendingNoteOnList pendingNoteOnList; // Making this static, which it really should have always been,
	                                            // actually didn't help max stack usage at all somehow...
	pendingNoteOnList.count = 0;

	for_each_row([&](PlayedRow& row) {
		int32_t noteRowTicksTilNextEvent = play_row(clip_stack, row, rows_ticks_behind_, &pendingNoteOnList);
		if (noteRowTicksTilNextEvent < ticks_til_next_row_event_) {
			ticks_til_next_row_event_ = noteRowTicksTilNextEvent;
		}
	});

	rows_ticks_behind_ = 0;

	// Count up how many of each probability there are
	uint8_t probabilityCount[project::kProbabilityValueCount];
	std::memset(probabilityCount, 0, sizeof(probabilityCount));

	// Check whether special case where all probability adds up to 100%
	int32_t probabilitySum = 0;

	bool doingSumTo100 = false;
	int32_t winningI;

	for (int32_t i = 0; i < pendingNoteOnList.count; i++) {

		// If we found a 100%, we know we're not doing sum-to-100
		if (pendingNoteOnList.pendingNoteOns[i].probability == project::kProbabilityValueCount) {
			goto skipDoingSumTo100;
		}

		// If any follow-previous-probability, skip this statistics-grabbing
		if (pendingNoteOnList.pendingNoteOns[i].probability & 128) {
			continue;
		}

		// Add to probability total sum - only if we hadn't already found a pending note-on with this probability
		// value
		// if (probabilityCount[pendingNoteOnList.pendingNoteOns[i].probability - 1] == 0)
		probabilitySum += pendingNoteOnList.pendingNoteOns[i].probability;

		probabilityCount[pendingNoteOnList.pendingNoteOns[i].probability - 1]++;
	}

	doingSumTo100 = (probabilitySum == project::kProbabilityValueCount);

	if (doingSumTo100) {
		int32_t probabilityValueForSummers = ((uint32_t)getRandom255() * project::kProbabilityValueCount) >> 8;

		int32_t probabilitySumSecondPass = 0;

		bool foundWinner = false;

		for (int32_t i = 0; i < pendingNoteOnList.count; i++) {

			// If any follow-previous-probability, skip this statistics-grabbing
			if (pendingNoteOnList.pendingNoteOns[i].probability & 128) {
				continue;
			}

			int32_t probability = pendingNoteOnList.pendingNoteOns[i].probability;

			probabilitySumSecondPass += probability;

			probability_.pos[probability] = clip.lastProcessedPos;

			if (!foundWinner && probabilitySumSecondPass > probabilityValueForSummers) {
				winningI = i;
				probability_.last[probability] = true;

				foundWinner = true;
			}

			else {
				// Mark down this "loser"
				probability_.last[probability] = false;
			}
		}
	}

skipDoingSumTo100:

	// Go through each pending note-on
	for (int32_t i = 0; i < pendingNoteOnList.count; i++) {
		PendingNoteOn& pending = pendingNoteOnList.pendingNoteOns[i];

		bool conditionPassed;

		// If it's a 100%, which usually will be the case...
		if (pending.probability == project::kProbabilityValueCount) {
			conditionPassed = true;
		}

		// Otherwise...
		else [[unlikely]] {
			int32_t probability = pending.probability & 127;

			// If based on a previous probability...
			if (pending.probability & 128) {

				// Check that that previous probability value is still valid. It normally should be, unless the
				// user has changed the probability of that "previous" note
				if (probability_.pos[probability] == -1 || probability_.pos[probability] == clip.lastProcessedPos) {
					goto doNewProbability;
				}

				conditionPassed = probability_.last[probability];
			}

			// Or if not based on a previous probability...
			else {

				// If we're summing to 100...
				if (doingSumTo100) {
					conditionPassed = (i == winningI);
				}

				// Or if not summing to 100...
				else {
doNewProbability:
					// If the outcome of this probability has already been decided (by another note with same
					// probability)
					if (probabilityCount[probability - 1] >= 254) {
						conditionPassed = probabilityCount[probability - 1] == 255;
					}

					// Otherwise, decide it now
					else {
						int32_t probabilityValue = ((uint32_t)getRandom255() * project::kProbabilityValueCount) >> 8;
						conditionPassed = (probabilityValue < probability);

						probability_.last[project::kProbabilityValueCount - probability] = !conditionPassed;
						probability_.pos[project::kProbabilityValueCount - probability] = clip.lastProcessedPos;

						probability_.last[probability] = conditionPassed;
						probability_.pos[probability] = clip.lastProcessedPos;

						// Store the outcome, for any neighbouring notes
						probabilityCount[probability - 1] = conditionPassed ? 255 : 254;
					}
				}
			}
		}

		// if probably setting has resulted in a note on
		if (conditionPassed) [[likely]] {
			// now we check if we should skip note based on iteration condition
			project::Iterance iterance = pending.iterance;

			// If it's an iteration dependence...
			if (iterance != project::kIteranceOff) [[unlikely]] {
				conditionPassed = iterance.passes(static_cast<uint32_t>(pending.repeat_count), ending);
			}

			// lastly, if after checking iteration we still have a note on
			// we'll check if that note should be sounded based on fill state
			if (conditionPassed) {
				// check if it's a FILL note and SYNC_SCALING is *not* pressed
				if (pending.fill == std::to_underlying(project::FillMode::FILL) && !currentSong->isFillModeActive()) {
					conditionPassed = false;
				}
				// check if it's a NOT FILL note and SYNC_SCALING is pressed
				else if (pending.fill == std::to_underlying(project::FillMode::NOT_FILL)
				         && currentSong->isFillModeActive()) {
					conditionPassed = false;
				}
			}

			// probability, iterance and fill conditions have passed
			if (conditionPassed) {
				send_pending(clip_stack, pending);
				continue;
			}
		}
		// A pending note-on its probability, iterance or fill turned down: its row sounds nothing
		if (pending.row.player != nullptr) {
			pending.row.player->set_sounding(false);
		}
	}
	observe(); // the rows moved on: the interaction tier reads where they stand now
}

void ClipPlayer::send_pending(ModelStackWithTimelineCounter& clip_stack, PendingNoteOn& pending) {
	ModelStackWithNoteRow* modelStackWithNoteRow = row_stack_of(clip_stack, pending.row);

	int16_t mpeValues[kNumExpressionDimensions];
	mpe_values(pending.row, mpeValues);

	if (clip_.output->type == OutputType::KIT) {
		Drum* drum = pending.row.drum();
		if (drum == nullptr || pending.row.params() == nullptr) {
			return; // a row played as published whose drum or params its table does not name
		}
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStackWithNoteRow->addOtherTwoThings(model::owner_of(*drum), pending.row.params());

		drum->kit->noteOnPreKitArp(modelStackWithThreeMainThings, drum, pending.velocity, mpeValues, MIDI_CHANNEL_NONE,
		                           pending.sampleSyncLength, pending.ticksLate);
	}
	else {
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStackWithNoteRow->addOtherTwoThings(model::owner_of(*clip_.output), &clip_.paramManager);
		((MelodicInstrument*)clip_.output)
		    ->sendNote(modelStackWithThreeMainThings, true, pending.row.y(), mpeValues, MIDI_CHANNEL_NONE,
			           pending.velocity, pending.sampleSyncLength, pending.ticksLate);
	}
}

/// If a note is on in a SoundInstrument and it's allowed to have tails it might be a drone
bool ClipPlayer::note_still_sounding(ModelStackWithNoteRow& modelStack, const PlayedRow& row, SoundInstrument* output) {
	return output->noteIsOn(row.y(), true)
	       && output->allowNoteTails(
	           modelStack.addOtherTwoThings(model::owner_of(*clip_.output), &clip_.paramManager)->addSoundFlags());
}

// Note may be NULL if it's a note-off, in which case you don't get lift-velocity
void ClipPlayer::play_note(bool on, ModelStackWithNoteRow& modelStack, PlayedRow& row, const Note* thisNote,
                           int32_t ticksLate, uint32_t samplesLate, bool noteMightBeConstant,
                           PendingNoteOnList* pendingNoteOnList) {
	InstrumentClip* clip = &clip_;
	Output* output = clip->output;
	Drum* drum = row.drum();

	if (output->type != OutputType::KIT) {
		// If it's a note-on, we'll send it "soon", after all note-offs

		if (on) {
			if (noteMightBeConstant) {

				// Special case for Sounds
				if (output->type == OutputType::SYNTH) {
					if (note_still_sounding(modelStack, row, static_cast<SoundInstrument*>(output))) {
						// Alright yup the note's still sounding from before - no need to do anything
					}

					// Or if those conditions failed, then yes we need to send the note again
					else {
						goto doSentNoteForMelodicInstrument;
					}
				}

				// Or for all other MelodicInstruments, we just don't send
			}
			else {

doSentNoteForMelodicInstrument:
				// If there's room in the buffer, store the note-on to send soon
				if (pendingNoteOnList && pendingNoteOnList->count < kMaxNumNoteOnsPending) {
storePendingNoteOn:
					PendingNoteOn& pending = pendingNoteOnList->pendingNoteOns[pendingNoteOnList->count];
					pending.row = row;
					pending.repeat_count = repeat_count_of(row); // read now: a scratch is gone once the step ends
					if (row.scratch) {
						pending.row.player = nullptr;
					}
					pending.velocity = thisNote->velocity;
					pending.probability = thisNote->probability;
					pending.iterance = thisNote->iterance;
					pending.fill = thisNote->fill;
					pending.sampleSyncLength = thisNote->length;
					pending.ticksLate = ticksLate;
					pendingNoteOnList->count++;
				}
				// FIXME: this is almost certainly a bad idea, we can't handle more than 8-10 note ons per
				// render without culling Otherwise, just send it now.
				else {
					int16_t mpeValues[kNumExpressionDimensions];
					mpe_values(row, mpeValues);

					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    modelStack.addOtherTwoThings(model::owner_of(*clip->output), &clip->paramManager);
					((MelodicInstrument*)output)
					    ->sendNote(modelStackWithThreeMainThings, true, row.y(), mpeValues, MIDI_CHANNEL_NONE,
						           thisNote->velocity, thisNote->length, ticksLate, samplesLate);
				}
			}
		}

		// Or if a note-off, we can just send it now
		else {
			int32_t lift = kDefaultLiftValue;
			if (thisNote) {
				lift = thisNote->lift;
			}

			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    modelStack.addOtherTwoThings(model::owner_of(*clip->output), &clip->paramManager);
			((MelodicInstrument*)output)
			    ->sendNote(modelStackWithThreeMainThings, false, row.y(), nullptr, MIDI_CHANNEL_NONE, lift);
		}
	}
	else if (drum && row.params() != nullptr) {
		ParamManagerForTimeline* paramManager = row.params();
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStack.addOtherTwoThings(model::owner_of(*drum), paramManager);

		if (on) {
			if (noteMightBeConstant && drum->hasActiveVoices()
			    && drum->allowNoteTails(modelStackWithThreeMainThings->addSoundFlags())) {
				// Alright yup the note's still sounding from before - no need to do anything
				if (drum->type == DrumType::SOUND) {
					((SoundDrum*)drum)->resetTimeEnteredState();
				}
			}
			else {

				// If there's room in the buffer, store the note-on to send soon
				if (pendingNoteOnList && pendingNoteOnList->count < kMaxNumNoteOnsPending) {
					goto storePendingNoteOn;
				}
				// FIXME: this is almost certainly a bad idea, we can't handle more than 8-10 note ons per
				// render without culling Otherwise, just send it now.
				else {
					int16_t mpeValues[kNumExpressionDimensions];
					mpe_values(row, mpeValues);

					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    modelStack.addOtherTwoThings(model::owner_of(*drum), paramManager);
					drum->kit->noteOnPreKitArp(modelStackWithThreeMainThings, drum, thisNote->velocity, mpeValues,
					                           MIDI_CHANNEL_NONE, thisNote->length, ticksLate, samplesLate);
				}
			}
		}
		else {
			int32_t lift = kDefaultLiftValue;
			if (thisNote) {
				lift = thisNote->lift;
			}

			drum->kit->noteOffPreKitArp(modelStackWithThreeMainThings, drum, lift);
		}
	}

	// And for all cases of a note-on, remember that that's what's happening, for later.
	if (on) {
		if (clip->allowNoteTails(&modelStack)) {
			row.player->set_sounding(true);
		}
	}
}

// note is usually supplied as NULL, and that means you don't get the lift-velocity
void ClipPlayer::stop_row(ModelStackWithNoteRow& modelStack, PlayedRow& row, bool actuallySoundChange,
                          const Note* note) {
	if (!row.player->sounding()) {
		return;
	}
	if (actuallySoundChange) {
		play_note(false, modelStack, row, note);
	}
	row.player->set_sounding(false);
}

void ClipPlayer::stop_row(ModelStackWithNoteRow& stack, NoteRow& row, bool sound_change, const Note* note) {
	const RowPlayHold held;
	RowPlayer scratch;
	PlayedRow played = played_row(row, stack.noteRowId, scratch);
	stop_row(stack, played, sound_change, note);
}

// Only call if we already know the "next note" should have already started
void ClipPlayer::late_start(ModelStackWithNoteRow& modelStack, PlayedRow& row, const Note* note) {

	bool currentlyPlayingReversed = reversed(row);

	if (currentlyPlayingReversed && !clip_.allowNoteTails(&modelStack)) {
		// Not supported yet - would be tricky cos by the time it's "late", we'd be left of note->pos
		return;
	}

	int32_t numSwungTicksInSinceLastActionedOne = playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick();

	int32_t noteBeginsSoundingAtPos = note->pos;
	if (currentlyPlayingReversed) {
		noteBeginsSoundingAtPos += note->length; // We already know that allowNoteTails() is true, from check above
	}

	int32_t swungTicksAgo = last_pos(row) - noteBeginsSoundingAtPos;
	if (currentlyPlayingReversed) {
		swungTicksAgo = -swungTicksAgo;
	}
	swungTicksAgo += numSwungTicksInSinceLastActionedOne;

	int32_t effectiveLoopLength = length(row);

	if (swungTicksAgo < 0) {
		swungTicksAgo += effectiveLoopLength;

		// We also have to check and wrap if swungTicksAgo is >= length, which can happen when doing an
		// instant-(late)-start because the last actioned swung tick might have been a while ago, and so
		// clip->currentPos is sitting at some fairly high number (leading to a big swungTicksAgo), because the
		// expectation is it's about to wrap around when it gets a big increment when we do action a tick very
		// shortly. Seems to happen when instant-launching long Clips with short quantization, e.g. the one-bar
		// when no other Clips active. This obviously isn't really ideal - could we do something like
		// "actioning" the tick before we get here, to keep the numbers making more sense? Fix only applied 1
		// Mar 2021, for V3.1.6
	}
	else if (swungTicksAgo >= effectiveLoopLength) {
		swungTicksAgo -= effectiveLoopLength;
	}

	int32_t swungTicksBeforeLastActionedOne =
	    swungTicksAgo - numSwungTicksInSinceLastActionedOne; // This may end up negative, meaning after; that's ok

	int32_t noteOnTime = playbackHandler.getInternalTickTime(playbackHandler.lastSwungTickActioned
	                                                         - swungTicksBeforeLastActionedOne); // Might be negative!

	int32_t timeAgo = AudioEngine::audioSampleTimer - noteOnTime;

	model_log::debug("timeAgo:  {}"_f, timeAgo);

	if (timeAgo < 0) { // Gregory J got this. And Vinz
#if ALPHA_OR_BETA_VERSION
		base::notify::notice("E336"); // Popup only
#endif
		timeAgo = 0; // Just don't crash
	}

	Sound* sound = nullptr;
	ParamManagerForTimeline* thisParamManager;
	Drum* drum = row.drum();
	if (drum && drum->type == DrumType::SOUND && row.params() != nullptr) {
		sound = (SoundDrum*)drum;
		thisParamManager = row.params();
	}
	else if (clip_.output->type == OutputType::SYNTH) {
		sound = (SoundInstrument*)clip_.output;
		thisParamManager = &clip_.paramManager;
	}

	bool allows = false;

	if ((sound && (allows = sound->allowsVeryLateNoteStart(&clip_, thisParamManager)))
	    || timeAgo < kAmountNoteOnLatenessAllowed) {

		model_log::debug("doing late"_f);

		if (!allows) {
			swungTicksBeforeLastActionedOne = 0;
			timeAgo = 0; // For one-shot samples, we don't want the sample to start part-way through.
		}
		play_note(true, modelStack, row, note, swungTicksBeforeLastActionedOne, timeAgo);
	}
}

void ClipPlayer::late_start(ModelStackWithNoteRow& stack, NoteRow& row, const Note& note) {
	const RowPlayHold held;
	RowPlayer scratch;
	PlayedRow played = played_row(row, stack.noteRowId, scratch);
	late_start(stack, played, &note);
}

uint32_t ClipPlayer::live_pos(const PlayedRow& row, bool playing_reversed) const {
	// Often this is up to the parent Clip
	if (!row.independent()) {
		return clip_.getLivePos();
	}

	int32_t effectiveLastProcessedPos =
	    row.model != nullptr ? row_play_view(clip_, *row.model).pos : row.player->pos(); // We established this, above

	int32_t numSwungTicksInSinceLastActioned =
	    playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick() + rows_ticks_behind_view(clip_);

	if (playing_reversed) {
		numSwungTicksInSinceLastActioned = -numSwungTicksInSinceLastActioned;
	}

	int32_t livePos = effectiveLastProcessedPos + numSwungTicksInSinceLastActioned;

	if (livePos < 0) {
		livePos += length(row); // Could happen if reversing and currentPosHere is 0.
	}

	return livePos;
}

bool ClipPlayer::plays_any_notes() const noexcept {
	// The render plays a clip whose rows it does not walk from its players' records alone, none before it takes a table
	if (memory::onRenderTier() && !render_walks_rows(clip_)) {
		return std::ranges::any_of(rows_, [](const RowPlayer& player) {
			return !player.pending && player.record != nullptr && !player.record->notes.empty();
		});
	}
	for (int32_t i = 0; i < std::ssize(clip_.noteRows); i++) {
		if (!clip_.noteRows[i].heard_notes().empty()) {
			return true;
		}
	}
	return false;
}

uint32_t ClipPlayer::live_pos(const ModelStackWithNoteRow& stack, NoteRow& row) {
	RowPlayer scratch;
	// The row's position comes from row_play_view(), on the render and off it: no player is claimed, and the scratch's
	// player is never read
	const PlayedRow played{.player = &scratch, .model = &row, .stack_id = stack.noteRowId, .scratch = true};
	return live_pos(played, stack.isCurrentlyPlayingReversed());
}

void ClipPlayer::maybe_start_late(ModelStackWithNoteRow& modelStack, PlayedRow& row,
                                  int32_t effectiveActualCurrentPos) {
	// See if our play-pos is inside of a note, which we might want to try playing...
	const int32_t played = row.played_until(length(row)); // a take's repeat ahead is past the loop
	if (played == 0) {
		return;
	}
	const NoteVector& notes = row.notes();
	int32_t i = notes.first_at_or_after(effectiveActualCurrentPos) - 1;
	bool wrapping = (i == -1);
	if (wrapping) {
		i = played - 1;
	}
	const Note* note = &notes[i];
	int32_t noteEnd = note->pos + note->length;
	if (wrapping) {
		noteEnd -= length(row);
	}

	if (noteEnd > effectiveActualCurrentPos) {
		// if we're not allowed we'll just come back here later (next tick)
		late_start(modelStack, row, note);
	}
}

// Attempts (possibly late) start of any note at or overlapping the currentPos
void ClipPlayer::resume_row(ModelStackWithNoteRow& modelStack, PlayedRow& row, bool clipMayMakeSound) {
	RowPlayer& player = *row.player;
	if (clipMayMakeSound && !row.muted() && !player.sounding() && !auditioning(row)) {

		if (row.notes().empty()) {
			return;
		}

		int32_t effectiveActualCurrentPos = static_cast<int32_t>(live_pos(row, reversed(row)));

		if ((runtimeFeatureSettings.get(RuntimeFeatureSettingType::CatchNotes) == RuntimeFeatureStateToggle::On)) {
			maybe_start_late(modelStack, row, effectiveActualCurrentPos);
		}
	}

	player.set_ignore_note_ons_before(0);
}

void ClipPlayer::resume_row(ModelStackWithNoteRow& stack, NoteRow& row, bool may_make_sound) {
	const RowPlayHold held;
	RowPlayer scratch;
	PlayedRow played = played_row(row, stack.noteRowId, scratch);
	resume_row(stack, played, may_make_sound);
}

void ClipPlayer::resume_rows(ModelStackWithTimelineCounter& clip_stack, bool may_make_sound) {
	const RowPlayHold held;
	for_each_row([&](PlayedRow& row) {
		if (!row.muted()) {
			resume_row(*row_stack_of(clip_stack, row), row, may_make_sound);
		}
	});
	observe();
}

void ClipPlayer::stop_rows(ModelStackWithTimelineCounter& clip_stack, bool sound_change) {
	const RowPlayHold held;
	for_each_row([&](PlayedRow& row) { stop_row(*row_stack_of(clip_stack, row), row, sound_change); });
	observe();
}

void ClipPlayer::advance_rows(int32_t ticks) {
	ticks_til_next_row_event_ -= ticks; // We're one tick closer to the next event...
	rows_ticks_behind_ += ticks;

	if (ticks_til_next_row_event_ > 0) {
		return;
	}
	for_each_row([&](PlayedRow& row) {
		if (!row.independent() || row.scratch) {
			return; // a row with no player plays from nothing
		}
		int32_t movement = rows_ticks_behind_;
		if (reversed(row)) {
			movement = -movement;
		}
		row.player->set_pos(row.player->pos() + movement);
	});
}

void ClipPlayer::seek_rows(int32_t new_pos) {
	const RowPlayHold held;
	for_each_row([&](PlayedRow& row) { seek_row(row, new_pos); });
	observe();
}

void ClipPlayer::seek_row(PlayedRow& row, int32_t new_pos) {
	// Some setting up for rows with independent play-positions
	if (!row.independent() || row.scratch) {
		return; // a row with no player plays from nothing
	}
	RowPlayer& player = *row.player;
	int32_t effectiveLoopLength = length(row);

	// The below basically mirrors the code / logic in Clip::setPos()
	player.set_repeat_count(static_cast<int32_t>((uint32_t)new_pos / (uint32_t)effectiveLoopLength));

	SequenceDirection effectiveSequenceDirectionMode = direction_of(row);

	// Syncing pingponging with repeatCount is particularly important for when resuming after
	// recording a clone of this Clip from session to arranger.
	player.set_reversed(
	    effectiveSequenceDirectionMode == SequenceDirection::REVERSE
	    || (effectiveSequenceDirectionMode == SequenceDirection::PINGPONG && (player.repeat_count() & 1)));

	player.set_pos(new_pos - player.repeat_count() * effectiveLoopLength);
	if (player.reversed()) {
		if (player.pos()) {
			player.set_pos(effectiveLoopLength - player.pos());
		}
		else {
			player.set_repeat_count(player.repeat_count() - 1);
		}
	}
}

void ClipPlayer::reseek_row(RowPlayer& player) {
	PlayedRow row{.player = &player, .record = player.record, .stack_id = player.record->y};
	// Where the clip stands, as from its start: what a seek to the clip's position gives the row
	seek_row(row, std::max<int32_t>(clip_.repeatCount, 0) * clip_.played_loop_length()
	                  + clip_.getCurrentPosAsIfPlayingInForwardDirection());
}

void ClipPlayer::stop_dropped(::Song& song, RowPlayer& row) {
	if (!row.sounding() || row.record == nullptr || clip_.output == nullptr) {
		return;
	}
	const bool kit = kit_; // set by the take that drops the row, before it stops it
	// A kit row's note ends on its drum, with its params box: the box is freed only through the retire queue once
	// this take has ended (RowPublishing::reclaim_sets()), and the drum through AudioEngine::retire. A row the take
	// names no drum or box for (its drum gone from the track table, or its sets dropped at its deletion) has no note
	// left to end
	if (kit && (row.drum == nullptr || row.params == nullptr)) {
		return;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* clip_stack = setupModelStackWithTimelineCounter(memory, &song, &clip_);
	PlayedRow played{
	    .player = &row, .record = row.record, .stack_id = kit ? slot_of(row) : row.record->y, .kit_slot = kit};
	stop_row(*row_stack_of(*clip_stack, played), played, true);
}

// TODO: make this compatible with reverse playback
void ClipPlayer::silently_resume(ModelStackWithNoteRow& /*stack*/, PlayedRow& row) {

	const int32_t played = row.played_until(length(row)); // a take's repeat ahead is past the loop
	if (played == 0) {
		return; // No notes, so the play-pos can't be inside one (and the lookup below would have no element)
	}

	int32_t effectiveCurrentPos = last_pos(row); // Why did we not opt for the "actual" one?

	// See if our play-pos is inside of a note
	const NoteVector& notes = row.notes();
	int32_t i = notes.first_at_or_after(effectiveCurrentPos) - 1;
	bool wrapping = (i == -1);
	if (wrapping) {
		i = played - 1;
	}
	const Note* note = &notes[i];
	int32_t noteEnd = note->pos + note->length;
	if (wrapping) {
		noteEnd -= length(row);
	}

	if (noteEnd > effectiveCurrentPos) {
		row.player->set_sounding(true);
	}
}

void ClipPlayer::silently_resume(ModelStackWithNoteRow& stack, NoteRow& row) {
	const RowPlayHold held;
	RowPlayer scratch;
	PlayedRow played = played_row(row, stack.noteRowId, scratch);
	silently_resume(stack, played);
}

// This gets called on the "unique" copy of the original NoteRow
void ClipPlayer::resume_row_from_clone(ModelStackWithNoteRow& original_stack, NoteRow* original_row,
                                       ModelStackWithNoteRow& clone_stack, NoteRow& clone_row) {
	const RowPlayHold held;
	ClipPlayer& original = static_cast<InstrumentClip*>(original_stack.getTimelineCounter())->player();

	const RowPlayer* clone_player = find(clone_row);
	bool wasSounding = (!clone_row.muted() && clone_player != nullptr && clone_player->sounding());

	if (original_row && !original_row->muted()) {
		RowPlayer scratch;
		PlayedRow played = original.played_row(*original_row, original_stack.noteRowId, scratch);
		original.silently_resume(original_stack, played);
	}

	const RowPlayer* original_player = original_row != nullptr ? original.find(*original_row) : nullptr;
	bool stillSounding =
	    (original_row && !original_row->muted() && original_player != nullptr && original_player->sounding());

	bool shouldSoundNoteOffNow = (wasSounding && !stillSounding);

	stop_row(clone_stack, clone_row, shouldSoundNoteOffNow);
}

void ClipPlayer::resume_row_from_clone_at_y(ModelStackWithTimelineCounter& original_stack,
                                            ModelStackWithNoteRow& clone_stack, NoteRow& clone_row) {
	const RowPlayHold held;
	auto& original_clip = *static_cast<InstrumentClip*>(original_stack.getTimelineCounter());
	ClipPlayer& original = original_clip.player();
	const int32_t y = clone_row.y();
	const bool published = original.plays_published();
	// The original's model row, where the render walks it: null where it has none, which is ok
	NoteRow* original_row = published ? nullptr : original_clip.getNoteRowForYNote(y);
	ModelStackWithNoteRow& original_row_stack = *original_stack.addNoteRow(y, original_row);
	if (!published) {
		resume_row_from_clone(original_row_stack, original_row, clone_stack, clone_row);
		return;
	}
	const RowPlayer* clone_player = find(clone_row);
	const bool was_sounding = !clone_row.muted() && clone_player != nullptr && clone_player->sounding();
	bool still_sounding = false;
	for (RowPlayer& player : original.rows_) {
		if (player.pending || player.record == nullptr || player.record->y != y) {
			continue;
		}
		if (!player.record->muted) {
			PlayedRow played{.player = &player, .record = player.record, .stack_id = y};
			original.silently_resume(original_row_stack, played);
			still_sounding = player.sounding();
		}
		break;
	}
	stop_row(clone_stack, clone_row, was_sounding && !still_sounding);
}

} // namespace deluge::players
