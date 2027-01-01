/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "model/clip/instrument_clip.h"
#include "base/function_ref.h"
#include "base/notify/message.h"
#include "base/notify/outcome.h"
#include "board_layout.hpp"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "io/midi/midi_engine.h"
#include "libdeluge/system.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/channel/instance_copy.h"
#include "model/channel/recording_changes.h"
#include "model/channel/take_repeats.h"
#include "model/clip/note_regrouper.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/edit.h"
#include "model/edits/lane_capture.h"
#include "model/edits/record_note.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/track_edits.h"
#include "model/edits/write_recorder.h"
#include "model/fx/chain_codec.h"
#include "model/fx/chain_params.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/drum_pool.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/note/row_params.h"
#include "model/note/row_publication.h"
#include "model/output.h"
#include "model/project_bridge/arp_bridge.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_tree.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "model/timeline_counter.h"
#include "modulation/action/action_type.h"
#include "modulation/arpeggiator.h"
#include "modulation/automation/record_events.h"
#include "modulation/automation/working_copies.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/staged_repeat.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include "processing/players/active_clip_sets.h"
#include "processing/players/clip_player.h"
#include "processing/players/param_reads.h"
#include "processing/players/player_block.h"
#include "processing/players/row_play_hold.h"
#include "processing/players/row_player.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/clip_address.h"
#include "project/clip_mode.h"
#include "project/colour_key.h"
#include "project/doc_clip_fields.h"
#include "project/doc_note_row.h"
#include "project/edit_guard.h"
#include "project/edit_keep_alive.h"
#include "project/iterance.h"
#include "project/keyboard_state.h"
#include "project/lane_write_scope.h"
#include "project/note.h"
#include "project/param_automation.h"
#include "project/param_node.h"
#include "project/topology/ids.h"
#include "storage/flash_storage.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"
#include "util/container/ordered_pos_vector.h"
#include "util/exceptions.h"
#include "util/functions.h"
#include "util/misc.h"
#include "util/notify.h"
#include "util/outcome.h"
#include "util/render_model_writes.h"
import std.compat;
import deluge.base.text.number_format;
import deluge.base.text.ascii;

#include "model/drum/gate_drum.h" // IWYU pragma: keep — it makes GateDrums and passes them as Drum*; kit.h declares the class opaquely
#include "model/model_log.h"
#include "model/project_bridge/topology_bridge.h"
#include "playback/mode/playback_mode.h"
#include "playback/recording_pass.h"
#include "project/capture_stores.h"

import deluge.midi.protocol;
import deluge.music.key_change;
import deluge.ui.gfx.color;
import deluge.base.contract;
import deluge.base.numeric.divide;
import deluge.serialization.version;
import deluge.serialization.value;
import deluge.note_devices.arp.params;

using namespace deluge::site::literals;

using deluge::model::model_log;

using deluge::ui::gfx::Color;

using deluge::project::Iterance;

namespace params = deluge::modulation::params;

namespace {

/// @brief Tells @p row's player to pass over its note-ons before @p pos (0: none): a note recorded there sounded from
///        its strike. The row's play state is the render's, so it is written with the render held; a claim unheld
///        while the render plays the clip goes nowhere (players::ClipPlayer::claim()).
void ignore_note_ons_before(InstrumentClip& clip, const NoteRow& row, uint32_t pos) {
	const deluge::players::RowPlayHold held;
	if (deluge::players::RowPlayer* player = deluge::players::row_player_to_write(clip, row)) {
		player->set_ignore_note_ons_before(pos);
	}
}

/// @brief A note struck just before @p clip's take began, for @p row at the take's start: the drain adds it, in the
///        take's step (the render writes no record). A row no record holds yet (between its insert and its bind) is
///        named by @p y, its pitch or, in a kit, its index, and the drain adds the note unrecorded.
void note_early_note(InstrumentClip& clip, NoteRow& row, int16_t y, uint8_t velocity, bool still_active) {
	if (!still_active) {
		// The note sounded from its strike: the row ignores note-ons until tick 1, so the take's start does not play it
		// again
		ignore_note_ons_before(clip, row, 1);
	}
	Note early;
	early.pos = 0;
	early.length = 1;
	early.velocity = velocity;
	const std::optional<deluge::project::NoteRowId> row_id = row.heard_row_id();
	if (!row_id) {
		deluge::channel::note_recording_change({.kind = deluge::channel::RecordingChange::Kind::NOTE_DEFERRED,
		                                        .clip = deluge::project::ClipId{clip.id()},
		                                        .y = y,
		                                        .record = false,
		                                        .row_defaults = true,
		                                        .still_active = still_active,
		                                        .after = early});
		return;
	}
	deluge::channel::note_recording_change({.kind = deluge::channel::RecordingChange::Kind::NOTE_ADDED,
	                                        .clip = deluge::project::ClipId{clip.id()},
	                                        .row = *row_id,
	                                        .row_defaults = true,
	                                        .after = early});
}

/// [render] As note_early_note(), for @p drum's row of a kit clip the render plays as published: the row its player
/// plays, else (a row no record holds) the clip row of the drum's kit row, which the drain finds.
void note_early_kit_note(InstrumentClip& clip, Drum& drum, uint8_t velocity, bool still_active) {
	Note early;
	early.pos = 0;
	early.length = 1;
	early.velocity = velocity;
	deluge::players::RowPlayer* player = clip.player().row_player_of(drum);
	if (player != nullptr && !player->pending && player->record != nullptr) {
		if (!still_active) {
			player->set_ignore_note_ons_before(
			    1); // it sounded from its strike: the take's start does not play it again
		}
		deluge::channel::note_recording_change({.kind = deluge::channel::RecordingChange::Kind::NOTE_ADDED,
		                                        .clip = deluge::project::ClipId{clip.id()},
		                                        .row = player->id,
		                                        .row_defaults = true,
		                                        .after = early});
		return;
	}
	if (const std::optional<uint32_t> id = drum.id()) {
		deluge::channel::note_recording_change({.kind = deluge::channel::RecordingChange::Kind::NOTE_DEFERRED,
		                                        .clip = deluge::project::ClipId{clip.id()},
		                                        .record = false,
		                                        .row_defaults = true,
		                                        .still_active = still_active,
		                                        .after = early,
		                                        .kit_row = deluge::project::KitRowId{*id}});
	}
}

} // namespace

// Supplying song is optional, and basically only for the purpose of setting yScroll according to root note
InstrumentClip::InstrumentClip(Song& song, bool initViewFromSong, uint32_t loadedId)
    : Clip(ClipType::INSTRUMENT, song, loadedId), noteRows() {
	midiBank = 128; // Means none
	midiSub = 128;  // Means none
	midiPGM = 128;  // Means none

	// A new clip's keyboard opens on the device's default layout; a song's clip then reads its own.
	keyboardState.layout = static_cast<deluge::project::KeyboardLayout>(FlashStorage::defaultKeyboardLayout);

	currentlyRecordingLinearly = false;

	if (initViewFromSong) {
		setColourOffset(fields_to_write().colour_offset - song.project.scale.key.root);
	}

	wrapEditing = false;
	for (int32_t i = 0; i < 4; i++) {
		backedUpInstrumentSlot[i] = 0;
		backedUpInstrumentSubSlot[i] = -1;
	}

	affectEntire = true;

	// Bind this clip's mode record under its durable id, as the Clip base binds docClip_
	clipModes_ = &song.project.clip_modes;
	const deluge::project::DefaultWriteScope fresh{deluge::project::LaneWrite::Fresh}; // a record nothing holds yet
	set_in_scale_mode(!std::holds_alternative<deluge::music::NoScale>(
	    deluge::music::default_scale_from_flash_code(FlashStorage::defaultScale)));
	onKeyboardScreen = false;

	if (initViewFromSong) {
		int32_t yNote = deluge::music::note_from(5, deluge::music::pitch_class(song.project.scale.key.root));
		if (yNote > 66) {
			yNote = deluge::music::shift_octaves(yNote, -1);
		}
		yScroll = getYVisualFromYNote(yNote,
		                              &song); // This takes into account the rootNote, which could be anything. Must be
		                                      // called after the above stuff is set up
	}
	else {
		yScroll =
		    0; // Only for safety. Shouldn't actually get here if we're not going to overwrite this elsewhere I think...
	}

	outputTypeWhileLoading = OutputType::SYNTH; // NOTE: (Kate) was 0, should probably be NONE
	update_fields(
	    [&](deluge::project::DocClipFields& own) { own.values.arp = deluge::bridge::arpRecordOf(arpSettings, false); });
}

// You must call prepareForDestruction() before this, preferably by calling Song::deleteClipObject()
// Will call audio routine!!! Necessary to avoid voice cuts, especially when switching song
InstrumentClip::~InstrumentClip() {
	delete played_rows.load(std::memory_order_acquire); // a clip being destroyed is out of the render's reach

	// Note: it's possible that we might be currentlyRecordingLinearly if we're being destructed because of a song-swap.
	// That's ok. Whereas, for AudioClips, it's made sure that all linear recording is stopped first

	// Drop this clip's mode record, as ~Clip drops its structure record: only while the record is currentSong's (a song
	// torn down whole takes its project, clip_modes with it)
	if (currentSong != nullptr && isDomBound()) {
		std::optional<deluge::project::ClipAddress> addr = deluge::edits::clipAddressFor(*this);
		if (addr && currentSong->project.resolveClip(*addr) == docClip_) {
			const deluge::project::DefaultWriteScope record_scope{
			    deluge::project::LaneWrite::Load}; // the record follows a clip leaving the song
			clipModes_->remove(id(), deluge::edits::sink<deluge::project::ClipModeRecords>(currentSong->project));
		}
	}
}

bool InstrumentClip::in_scale_mode() const {
	const deluge::project::DocClipMode* mode = clipModes_->find(id());
	return mode != nullptr && mode->in_scale_mode;
}

void InstrumentClip::set_in_scale_mode(bool on) {
	if (in_scale_mode() != on || clipModes_->find(id()) == nullptr) {
		clipModes_->write(id(), deluge::edits::sink<deluge::project::ClipModeRecords>(*model_))->in_scale_mode = on;
	}
}

void InstrumentClip::copyBasicsFrom(Clip const* otherClip) {
	Clip::copyBasicsFrom(otherClip);

	auto otherInstrumentClip = static_cast<InstrumentClip const*>(otherClip);

	midiBank = otherInstrumentClip->midiBank;
	midiSub = otherInstrumentClip->midiSub;
	midiPGM = otherInstrumentClip->midiPGM;
	update_fields([&](deluge::project::DocClipFields& own) { own.values = otherInstrumentClip->fields().values; });

	onKeyboardScreen = otherInstrumentClip->onKeyboardScreen;
	{
		const deluge::project::DefaultWriteScope fresh{deluge::project::LaneWrite::Fresh}; // the copy's own record
		set_in_scale_mode(otherInstrumentClip->in_scale_mode());
	}
	wrapEditing = otherInstrumentClip->wrapEditing;
	wrapEditLevel = otherInstrumentClip->wrapEditLevel;
	yScroll = otherInstrumentClip->yScroll;
	keyboardState = otherInstrumentClip->keyboardState;
	setSequenceDirectionModeRaw(otherInstrumentClip->sequenceDirectionMode);

	affectEntire = otherInstrumentClip->affectEntire;

	memcpy(backedUpInstrumentSlot, otherInstrumentClip->backedUpInstrumentSlot, sizeof(backedUpInstrumentSlot));
	memcpy(backedUpInstrumentSubSlot, otherInstrumentClip->backedUpInstrumentSubSlot,
	       sizeof(backedUpInstrumentSubSlot));
	for (int32_t i = 0; i < 2; i++) {
		backedUpInstrumentName[i] = otherInstrumentClip->backedUpInstrumentName[i];
	}
	for (int32_t i = 0; i < 2; i++) {
		backedUpInstrumentDirPath[i] = otherInstrumentClip->backedUpInstrumentDirPath[i];
	}

	arpSettings.cloneFrom(&otherInstrumentClip->arpSettings);
}

// Will replace the Clip in the modelStack, if success.

Error InstrumentClip::clone(ModelStackWithTimelineCounter* modelStack, bool shouldFlattenReversing,
                            uint32_t clone_id) const {

	void* clipMemory = deluge::memory::alloc_fast(sizeof(InstrumentClip));
	if (!clipMemory) {
		return Error::INSUFFICIENT_RAM;
	}

	auto newClip = new (clipMemory)
	    InstrumentClip(*modelStack->song, /*initViewFromSong=*/false, clone_id); // yScroll set in copyBasicsFrom()

	newClip->copyBasicsFrom(this);

	int32_t reverseWithLength = 0;
	if (shouldFlattenReversing && sequenceDirectionMode == SequenceDirection::REVERSE) {
		reverseWithLength = loopLength();
	}
	if (reverseWithLength == 0) { // flattening rewrites the lanes main's were timed against
		newClip->copyMainKeysFrom(*this);
	}

	Error error = newClip->paramManager.cloneParamCollectionsFrom(&paramManager, true, true, reverseWithLength);
	if (error != Error::NONE) {
deleteClipAndGetOut:
		newClip->~InstrumentClip();
		delugeDealloc(clipMemory);
		return error;
	}

	newClip->activeIfNoSolo = false;
	newClip->soloingInSessionMode = false;
	newClip->output = output;

	// Bind the freshly-cloned (unbound) clip-level param sets to fresh DOM stores, like AudioClip::clone.
	// Synth = unpatched + patched; kit clip-level = unpatched FX. Only SOUND managers (the helper's precondition --
	// MIDI/CV skipped). Per-drum kit rows are bound after the noteRows copy below.
	if (output->type == OutputType::SYNTH || output->type == OutputType::KIT) {
		newClip->paramManager.bindMainParamSetDomStores();
	}

	try {
		newClip->noteRows = noteRows; // each NoteRow's param manager copied, its notes sharing their chunks
	} catch (deluge::exception&) {
		error = Error::INSUFFICIENT_RAM;
		goto deleteClipAndGetOut;
	}

	// The copied engine rows are unbound (NoteRow's copy ctor drops docNoteRow_). Rebuild the clone's own note-row
	// pool by copying each SOURCE row's DocNoteRow (the authoritative field values) in vector order, then binding the
	// cloned row to it: the record copy carries the notes. A clone's values flow model->model, never through an engine
	// field.
	if (newClip->docClip_ != nullptr && docClip_ != nullptr) {
		newClip->docClip_->note_rows.clear();
		for (int32_t n = 0; n < std::ssize(newClip->noteRows); n++) {
			deluge::project::DocNoteRow* src = noteRows[n].docNoteRow_;
			if (src == nullptr) {
				// Invariant: a live source row is always bound. Its values live only in the DOM, so an
				// unbound source is unrecoverable — loudly flag it (beta) and skip rather than emit wrong clone data.
				if (ALPHA_OR_BETA_VERSION) {
					model_log::debug("clone: source note row unbound, so its DOM record isn't copied"_f);
				}
				continue;
			}
			deluge::note_model_write(deluge::ModelWriteSite::ROW_RECORD);
			deluge::project::DocNoteRow* d = nullptr;
			try {
				d = &newClip->docClip_->note_rows.emplace_back(*src); // the record and its notes
			} catch (deluge::exception&) {
				error = Error::INSUFFICIENT_RAM;
				goto deleteClipAndGetOut;
			}
			// A clone's row is a new row: its own id, in its own clip
			d->clip = deluge::project::ClipId{newClip->id()};
			if (newClip->topology_ != nullptr) {
				d->row_id = newClip->topology_->mint_note_row();
			}
			newClip->noteRows[n].bindDocNoteRow(d, newClip->model_);
		}
	}
	else {
		// No records to carry them: each cloned row holds a copy of its source's notes
		for (int32_t n = 0; n < std::ssize(newClip->noteRows); n++) {
			if (noteRows[n].docNoteRow_ != nullptr) {
				try {
					newClip->noteRows[n].write_notes() = noteRows[n].notes(); // unbound: the row's own
				} catch (deluge::exception&) {
					error = Error::INSUFFICIENT_RAM;
					goto deleteClipAndGetOut;
				}
			}
		}
	}

	// Kit: each cloned SoundDrum row's param manager is a fresh, unbound deep copy — bind them too.
	if (output->type == OutputType::KIT) {
		for (int32_t i = 0; i < std::ssize(newClip->noteRows); i++) {
			NoteRow& noteRow = newClip->noteRows[i];
			if (noteRow.drum != nullptr && noteRow.drum->type == DrumType::SOUND) {
				noteRow.params().bindMainParamSetDomStores();
			}
		}
	}

	// A clone's rows start where its source's stand, as a row's copy did when it held its play state
	(void)newClip->player_.reserve_rows(static_cast<int32_t>(std::ssize(newClip->noteRows)));
	newClip->player_.copy_rows_from(player_);

	modelStack->setTimelineCounter(newClip);
	deluge::bridge::bind_clip_to_tree(modelStack->song->project, *newClip);

	// The copy-assign above deep-copied each row (param manager + notes). Only flatten-reversing needs a
	// per-row pass — flattenReverse() reverses notes/automation for effectively-reversed rows and collapses
	// every row's direction mode.
	if (shouldFlattenReversing) {
		for (int32_t i = 0; i < std::ssize(newClip->noteRows); i++) {
			NoteRow* noteRow = &newClip->noteRows[i];
			int32_t noteRowId = newClip->getNoteRowId(noteRow, i);
			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, noteRow);
			noteRow->flattenReverse(modelStackWithNoteRow);
			// On failure we keep going (a row's notes must not be left half-done).
		}
	}

	if (shouldFlattenReversing && newClip->sequenceDirectionMode == SequenceDirection::REVERSE) {
		newClip->setSequenceDirectionModeRaw(SequenceDirection::FORWARD);
	}
	// Leave PINGPONG as it is, because we haven't actually flattened that - its effect wouldn't be seen until a repeat
	// happened. And we may be about to flatten it with a increaseLengthWithRepeats(), so need to keep this designation
	// for now.

	// Its rows are records the song was not told of: published whole (a clone the render makes, once handed in)
	modelStack->song->live.rows.mark(deluge::project::ClipId{newClip->id()}, std::nullopt);
	return Error::NONE;
}

// newLength might not be any longer than we already were - but this function still gets called in case any shorter
// NoteRows need lengthening. So, this function must allow for that case (Clip length staying the same).
void InstrumentClip::increaseLengthWithRepeats(ModelStackWithTimelineCounter* modelStack, int32_t newLength,
                                               IndependentNoteRowLengthIncrease independentNoteRowInstruction,
                                               bool completelyRenderOutIterationDependence, bool repeatLanes) {

	int32_t numRepeatsRounded = completelyRenderOutIterationDependence
	                                ? 0
	                                : (uint32_t)(newLength + (loopLength() >> 1)) / (uint32_t)loopLength();

	// Tell all the noteRows
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		int32_t noteRowId = getNoteRowId(thisNoteRow, i);

		int32_t numRepeatsRoundedHere = numRepeatsRounded;
		int32_t oldLengthHere = loopLength();
		int32_t newLengthHere = newLength;

		// Deal specially with NoteRows with independent length.
		if (thisNoteRow->loopLengthIfIndependent()) {

			switch (independentNoteRowInstruction) {
			case IndependentNoteRowLengthIncrease::DOUBLE:
				newLengthHere = thisNoteRow->loopLengthIfIndependent() << 1;
				break;

			case IndependentNoteRowLengthIncrease::ROUND_UP:
				newLengthHere = ((uint32_t)(newLength - 1) / (uint32_t)thisNoteRow->loopLengthIfIndependent() + 1)
				                * thisNoteRow->loopLengthIfIndependent();
				break;

			default:
				__builtin_unreachable();
			}

			numRepeatsRoundedHere = completelyRenderOutIterationDependence
			                            ? 0
			                            : (uint32_t)(newLengthHere + (thisNoteRow->loopLengthIfIndependent() >> 1))
			                                  / (uint32_t)thisNoteRow->loopLengthIfIndependent();

			oldLengthHere = thisNoteRow->loopLengthIfIndependent();
		}

		if (newLengthHere > oldLengthHere) { // Or do nothing if length staying the same
			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, thisNoteRow);
			thisNoteRow->generateRepeats(modelStackWithNoteRow, oldLengthHere, newLengthHere, numRepeatsRoundedHere,
			                             repeatLanes);
		}

		if (thisNoteRow->loopLengthIfIndependent()) {
			thisNoteRow->setLoopLengthIfIndependent(newLengthHere);
		}
	}

	bool pingponging = (sequenceDirectionMode == SequenceDirection::PINGPONG);

	if (repeatLanes && newLength > loopLength()) {
		ModelStackWithThreeMainThings* modelStackWithParamManager =
		    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);
		paramManager.generateRepeats(modelStackWithParamManager, loopLength(), newLength, pingponging);
	}

	if (pingponging) {
		// Pingponging has been flattened out, and although there are arguments either way, I think removing that
		// setting now is best.
		setSequenceDirectionModeRaw(SequenceDirection::FORWARD);
	}

	setLoopLength(newLength);
}

// If action is NULL, that means this is being called as part of an undo
// Call this *after* you've set length to its new value (why did I do it this way?)
void InstrumentClip::lengthChanged(ModelStackWithTimelineCounter* modelStack, int32_t oldLength) {

	if (loopLength() < oldLength) {
		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* thisNoteRow = &noteRows[i];

			// Only if NoteRow doesn't have independent length set, then trim it and stuff
			if (!thisNoteRow->loopLengthIfIndependent()) {
				ModelStackWithNoteRow* modelStackWithNoteRow =
				    modelStack->addNoteRow(getNoteRowId(thisNoteRow, i), thisNoteRow);
				thisNoteRow->trimToLength(loopLength(), modelStackWithNoteRow);
			}

			// Or if it does have independent length, are we now the same length as it?
			else {
				if (thisNoteRow->loopLengthIfIndependent() == loopLength()) {
					thisNoteRow->setLoopLengthIfIndependent(0);
				}
			}
		}
	}

	Clip::lengthChanged(modelStack, oldLength);
}

// Does this individually for each NoteRow, because they might be different lengths, and some might need repeating while
// others need chopping.
void InstrumentClip::repeatOrChopToExactLength(ModelStackWithTimelineCounter* modelStack, int32_t newLength) {
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		int32_t oldLengthHere = thisNoteRow->loopLengthIfIndependent();
		if (!oldLengthHere) {
			oldLengthHere = loopLength();
		}

		if (oldLengthHere != newLength) {
			int32_t noteRowId = getNoteRowId(thisNoteRow, i);
			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, thisNoteRow);

			if (newLength > oldLengthHere) {
				int32_t numRepeatsRounded = (uint32_t)(newLength + (oldLengthHere >> 1)) / (uint32_t)oldLengthHere;
				thisNoteRow->generateRepeats(modelStackWithNoteRow, oldLengthHere, newLength, numRepeatsRounded);
			}

			else {
				thisNoteRow->trimToLength(newLength, modelStackWithNoteRow);
			}
		}

		thisNoteRow->setLoopLengthIfIndependent(0); // It doesn't need to be independent anymore.
	}

	if (newLength > loopLength()) {
		bool pingponging = (sequenceDirectionMode == SequenceDirection::PINGPONG);

		ModelStackWithThreeMainThings* modelStackWithParamManager =
		    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);

		paramManager.generateRepeats(modelStackWithParamManager, loopLength(), newLength, pingponging);

		if (pingponging) {
			// Pingponging has been flattened out, and although there are arguments either way, I think removing that
			// setting now is best.
			setSequenceDirectionModeRaw(SequenceDirection::FORWARD);
		}
	}

	int32_t oldLength = loopLength();

	setLoopLength(newLength);

	// Call this on Clip::, not us InstrumentClip, because we've done our own version above of what that call would do.
	Clip::lengthChanged(modelStack, oldLength);

	if (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(this)) {
		resumePlayback(modelStack);
	}
}

// This only gets called when undoing a "multiply Clip".
void InstrumentClip::halveNoteRowsWithIndependentLength(ModelStackWithTimelineCounter* modelStack) {
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* noteRow = &noteRows[i];

		ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(getNoteRowId(noteRow, i), noteRow);

		if (noteRow->loopLengthIfIndependent()) {
			noteRow->setLength(modelStackWithNoteRow, noteRow->loopLengthIfIndependent() >> 1,
			                   modelStackWithNoteRow->getLastProcessedPos(), true);
		}
	}
}

// Accepts any pos >= -length
void InstrumentClip::setPos(ModelStackWithTimelineCounter* modelStack, int32_t newPos,
                            bool useActualPosForParamManagers) {
	Clip::setPos(modelStack, newPos, useActualPosForParamManagers); // This will also call our own virtual expectEvent()

	player_.rows_ticks_behind() = 0;

	Clip::setPosForParamManagers(
	    modelStack,
	    useActualPosForParamManagers); // Call on Clip:: only - below in this function, we're going to do the equivalent
	// of our own setPosForParamManagers().

	uint32_t posForParamManagers = useActualPosForParamManagers ? getLivePos() : lastProcessedPos;

	// A list the render does not walk: its rows' sets seek through the instrument's row blocks, once the rows stand
	// at their new positions
	const bool published = deluge::memory::onRenderTier() && !noteRows.render_walks();
	const bool kit_published = published && player_.seek_kit_params(*modelStack, posForParamManagers);
	for (int32_t i = 0; !published && i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];

		// This function is "supposed" to call setPosForParamManagers() on this InstrumentClip, but instead, we'll do
		// our own thing here, so we only have to iterate through NoteRows once.
		if (thisNoteRow->params().mightContainAutomation()) {
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    modelStack->addNoteRowAndExtraStuff(i, thisNoteRow);
			thisNoteRow->params().setPlayPos(posForParamManagers, modelStackWithThreeMainThings,
			                                 modelStackWithThreeMainThings->isCurrentlyPlayingReversed());
		}
	}
	player_.seek_rows(
	    newPos); // the rows with their own play-positions, after their param managers read where they were
	if (published && !kit_published) {
		static_cast<void>(seek_published_row_sets());
	}
}

Error InstrumentClip::beginLinearRecording(ModelStackWithTimelineCounter* modelStack, int32_t buttonPressLatency) {
	currentlyRecordingLinearly = true;

	if (output->type == OutputType::KIT) {
		Kit* kit = (Kit*)output;

		for (Drum* thisDrum : kit->drums()) {

			int32_t velocity = thisDrum->earlyNoteVelocity;

			if (velocity != 0) {
				thisDrum->earlyNoteVelocity = 0;

				if (player_.plays_published()) {
					note_early_kit_note(*this, *thisDrum, static_cast<uint8_t>(velocity),
					                    thisDrum->earlyNoteStillActive);
					continue;
				}
				int32_t noteRowIndex;
				NoteRow* noteRow = getNoteRowForDrum(
				    thisDrum, &noteRowIndex); // Remember, I'm planning to introduce a faster search/index for this
				if (noteRow) {
					note_early_note(*this, *noteRow, static_cast<int16_t>(noteRowIndex), static_cast<uint8_t>(velocity),
					                thisDrum->earlyNoteStillActive);
				}
			}
		}
	}

	else {
		MelodicInstrument* melodicInstrument = (MelodicInstrument*)output;
		if (!melodicInstrument->earlyNotes.empty()) {
			for (auto [note, noteInfo] : melodicInstrument->earlyNotes) {
				const auto [velocity, still_active] = noteInfo;

				ModelStackWithNoteRow* modelStackWithNoteRow = getNoteRowForYNote(note, modelStack);
				NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();
				if (noteRow == nullptr) {
					// The render makes no row: the commit makes it and adds the note, milliseconds later (its sound
					// played from the strike)
					Note early;
					early.pos = 0;
					early.length = 1;
					early.velocity = velocity;
					deluge::channel::note_recording_change(
					    {.kind = deluge::channel::RecordingChange::Kind::NOTE_DEFERRED,
						 .clip = deluge::project::ClipId{id()},
						 .y = static_cast<int16_t>(note),
						 .record = true,
						 .row_defaults = true,
						 .still_active = still_active,
						 .after = early});
				}
				else {
					note_early_note(*this, *noteRow, static_cast<int16_t>(note), static_cast<uint8_t>(velocity),
					                still_active);
				}
			}

			melodicInstrument->earlyNotes.clear();
		}
	}

	return Clip::beginLinearRecording(modelStack, buttonPressLatency);
}

// Gets called by Clip::setPos()
void InstrumentClip::setPosForParamManagers(ModelStackWithTimelineCounter* modelStack, bool useActualPos) {

	uint32_t pos = useActualPos ? getLivePos() : lastProcessedPos;
	const bool published = player_.seek_kit_params(*modelStack, pos) || seek_published_row_sets();
	for (int32_t i = 0; !published && i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (thisNoteRow->params().mightContainAutomation()) {
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    modelStack->addNoteRowAndExtraStuff(i, thisNoteRow);
			thisNoteRow->params().setPlayPos(pos, modelStackWithThreeMainThings,
			                                 modelStackWithThreeMainThings->isCurrentlyPlayingReversed());
		}
	}

	Clip::setPosForParamManagers(modelStack, useActualPos); // I think the order is not important here
}

// Grabs automated values from current play-pos. To be called after a possible big change made to automation data, e.g.
// after an undo. This is only to be called if playbackHandler.isEitherClockActive().
void InstrumentClip::reGetParameterAutomation(ModelStackWithTimelineCounter* modelStack) {

	if (!isActiveOnOutput()) {
		return; // Definitely don't do this if we're not an active Clip!
	}

	Clip::reGetParameterAutomation(modelStack);

	uint32_t actualPos = getLivePos();
	const bool published = player_.seek_kit_params(*modelStack, actualPos) || seek_published_row_sets();
	for (int32_t i = 0; !published && i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (thisNoteRow->params().mightContainAutomation()) {
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    modelStack->addNoteRowAndExtraStuff(i, thisNoteRow);
			thisNoteRow->params().setPlayPos(actualPos, modelStackWithThreeMainThings,
			                                 modelStackWithThreeMainThings->isCurrentlyPlayingReversed());
		}
	}
}

Error InstrumentClip::transferVoicesToOriginalClipFromThisClone(ModelStackWithTimelineCounter* modelStackOriginal,
                                                                ModelStackWithTimelineCounter* modelStackClone) {
	InstrumentClip* originalClip = (InstrumentClip*)modelStackOriginal->getTimelineCounter();

	if (output->type == OutputType::KIT) {
		if (std::ssize(noteRows) != std::ssize(originalClip->noteRows)) {
			return Error::UNSPECIFIED;
		}

		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* clonedNoteRow = &noteRows[i];
			NoteRow* originalNoteRow = &originalClip->noteRows[i];

			ModelStackWithNoteRow* modelStackWithNoteRowClone = modelStackClone->addNoteRow(i, clonedNoteRow);
			ModelStackWithNoteRow* modelStackWithNoteRowOriginal = modelStackOriginal->addNoteRow(i, originalNoteRow);

			player_.resume_row_from_clone(*modelStackWithNoteRowOriginal, originalNoteRow, *modelStackWithNoteRowClone,
			                              *clonedNoteRow);
		}
	}

	else {
		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* clonedNoteRow = &noteRows[i];
			ModelStackWithNoteRow* modelStackWithNoteRowClone =
			    modelStackClone->addNoteRow(clonedNoteRow->y(), clonedNoteRow);
			// The original's row at the clone row's pitch, as the render plays it
			player_.resume_row_from_clone_at_y(*modelStackOriginal, *modelStackWithNoteRowClone, *clonedNoteRow);
		}
	}

	return Error::NONE;
}

namespace {
/// Call @p visit with each note row of the take @p thisModelStack names and the source's (@p otherModelStack) row it
/// repeats: a kit's by index, another instrument's by note. Those whose source row has its own length when @p ownLength
/// (they repeat at their own end), else the rest (they repeat with the clip). Stops at the first error @p visit
/// returns.
/// @return Error::UNSPECIFIED for a kit whose rows no longer match its source's, else the first error.
template <typename Visit>
Error forEachRepeatedRow(InstrumentClip& clip, ModelStackWithTimelineCounter* thisModelStack,
                         ModelStackWithTimelineCounter* otherModelStack, Visit visit, bool ownLength = false) {
	auto* otherInstrumentClip = (InstrumentClip*)otherModelStack->getTimelineCounter();
	if (clip.output->type == OutputType::KIT) {
		if (std::ssize(clip.noteRows) != std::ssize(otherInstrumentClip->noteRows)) {
			return Error::UNSPECIFIED;
		}
		for (int32_t i = 0; i < std::ssize(clip.noteRows); i++) {
			NoteRow* otherNoteRow = &otherInstrumentClip->noteRows[i];
			if ((otherNoteRow->heard_loop_length() != 0) != ownLength) {
				continue;
			}
			NoteRow* thisNoteRow = &clip.noteRows[i];
			Error error = visit(*thisNoteRow, thisModelStack->addNoteRow(i, thisNoteRow),
			                    otherModelStack->addNoteRow(i, otherNoteRow));
			if (error != Error::NONE) {
				return error;
			}
		}
		return Error::NONE;
	}
	for (int32_t i = 0; i < std::ssize(otherInstrumentClip->noteRows); i++) {
		NoteRow* otherNoteRow = &otherInstrumentClip->noteRows[i];
		if ((otherNoteRow->heard_loop_length() != 0) != ownLength) {
			continue;
		}
		int32_t noteRowId = otherNoteRow->heard_y();
		ModelStackWithNoteRow* thisModelStackWithNoteRow = clip.getNoteRowForYNote(noteRowId, thisModelStack);
		NoteRow* thisNoteRow = thisModelStackWithNoteRow->getNoteRowAllowNull();
		if (thisNoteRow) {
			Error error =
			    visit(*thisNoteRow, thisModelStackWithNoteRow, otherModelStack->addNoteRow(noteRowId, otherNoteRow));
			if (error != Error::NONE) {
				return error;
			}
		}
	}
	return Error::NONE;
}
} // namespace

// Returns error
Error InstrumentClip::appendClip(ModelStackWithTimelineCounter* thisModelStack,
                                 ModelStackWithTimelineCounter* otherModelStack) {
	InstrumentClip* otherInstrumentClip = (InstrumentClip*)otherModelStack->getTimelineCounter();
	int32_t whichRepeatThisIs = (uint32_t)loopLength() / (uint32_t)otherInstrumentClip->loopLength();

	Error error =
	    forEachRepeatedRow(*this, thisModelStack, otherModelStack,
		                   [&](NoteRow& row, ModelStackWithNoteRow* thisRow, ModelStackWithNoteRow* otherRow) {
		                       return row.appendNoteRow(thisRow, otherRow, loopLength(), whichRepeatThisIs,
							                            otherInstrumentClip->loopLength());
	                       });
	if (error != Error::NONE) {
		return error;
	}
	return Clip::appendClip(thisModelStack, otherModelStack);
}

void InstrumentClip::posReachedEnd(ModelStackWithTimelineCounter* thisModelStack) {
	Clip::posReachedEnd(thisModelStack);

	if (playbackHandler.recording == RecordingMode::ARRANGEMENT && isArrangementOnlyClip()) {

		alignas(ModelStackWithAutoParam) char otherModelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* otherModelStack =
		    setupModelStackWithSong(otherModelStackMemory, thisModelStack->song)
		        ->addTimelineCounter(beingRecordedFromClip);

		// The notes are already past the length, written ahead by the drain (keepNoteRepeatsAhead()): the render grows
		// the length into them. A kit whose rows no longer match its source's repeats nothing. The interaction tier
		// appends the repeat's automation before its next job
		bool late = false;
		const Error rows = forEachRepeatedRow(*this, thisModelStack, otherModelStack,
		                                      [&](NoteRow& row, ModelStackWithNoteRow*, ModelStackWithNoteRow*) {
			                                      late = late || !row.repeat_ready(loopLength());
			                                      return Error::NONE;
		                                      });
		if (rows == Error::NONE) {
			if (late) {
				deluge::channel::note_take_repeat_late();
			}
			(void)Clip::appendClip(thisModelStack, otherModelStack);
			deluge::modulation::appendRepeatIntoTakeCopies(*this, thisModelStack, otherModelStack);
			// The repeat plays from its staged snapshots, published here
			(void)deluge::modulation::swapStagedRepeat(*this, thisModelStack, otherModelStack);
			deluge::modulation::countRepeat(*this);
			deluge::modulation::takeLoopEnded(*this);
		}
	}
}

void InstrumentClip::forEachRowWithOwnLength(
    ModelStackWithTimelineCounter* thisModelStack, ModelStackWithTimelineCounter* otherModelStack,
    deluge::base::function_ref<void(NoteRow&, ModelStackWithNoteRow*, ModelStackWithNoteRow*)> visit, bool ownLength) {
	(void)forEachRepeatedRow(
	    *this, thisModelStack, otherModelStack,
	    [&](NoteRow& row, ModelStackWithNoteRow* thisRow, ModelStackWithNoteRow* otherRow) {
		    visit(row, thisRow, otherRow);
		    return Error::NONE;
	    },
	    ownLength);
}

void InstrumentClip::forEachRepeatedManager(
    ModelStackWithTimelineCounter* thisModelStack, ModelStackWithTimelineCounter* otherModelStack, int32_t offset,
    deluge::base::function_ref<void(ParamManagerForTimeline&, ParamManagerForTimeline&, const RepeatArgs&)> visit) {
	InstrumentClip* otherInstrumentClip = (InstrumentClip*)otherModelStack->getTimelineCounter();
	const int32_t otherLength = otherInstrumentClip->loopLength();
	int32_t whichRepeatThisIs = (uint32_t)offset / (uint32_t)otherLength;
	Error error =
	    forEachRepeatedRow(*this, thisModelStack, otherModelStack,
		                   [&](NoteRow& row, ModelStackWithNoteRow*, ModelStackWithNoteRow* otherRow) {
		                       NoteRow* otherNoteRow = otherRow->getNoteRow();
		                       if (row.params().containsAnyParamCollectionsIncludingExpression()
		                           && otherNoteRow->params().containsAnyParamCollectionsIncludingExpression()) {
			                       visit(row.params(), otherNoteRow->params(),
								         NoteRow::repeatArgs(otherRow, offset, whichRepeatThisIs, otherLength));
		                       }
		                       return Error::NONE;
	                       });
	if (error != Error::NONE) {
		return; // a kit whose rows no longer match its source's: appendClip() appended nothing
	}
	if (paramManager.containsAnyParamCollectionsIncludingExpression()
	    && otherInstrumentClip->paramManager.containsAnyParamCollectionsIncludingExpression()) {
		visit(paramManager, otherInstrumentClip->paramManager, repeatArgs(*otherInstrumentClip, offset));
	}
}

bool InstrumentClip::wantsToBeginLinearRecording(Song* song) {
	if (!Clip::wantsToBeginLinearRecording(song)) {
		return false;
	}

	if (isPendingOverdub) {
		return true; // Must take precedence - because we may have already placed some new notes at 0 if user hit key
		             // just now
	}

	return !containsAnyNotes();
}

void InstrumentClip::pingpongOccurred(ModelStackWithTimelineCounter* /*modelStack*/) {
	// Each row that plays from the clip's position turns round with it, in the players its sets play from
	Instrument& instrument = *static_cast<Instrument*>(output);
	if (player_.plays_published()) {
		// The rows as the render plays them: by their players, each row's sets found by its id
		deluge::players::ActiveClipSets& sets = instrument.active_sets();
		for (deluge::players::RowPlayer& row : player_.row_players()) {
			const std::optional<deluge::players::SlotPlay> at = player_.slot_play(player_.slot_of(row));
			if (!at || at->independent) {
				continue;
			}
			const deluge::players::OwnerPlayers players{
			    .instance =
			        output->type == OutputType::KIT ? static_cast<Kit&>(instrument).drum_player_of(row) : nullptr,
			    .clip = sets.clip() == this ? &sets : nullptr,
			    .row_id = row.id};
			if (players.has_automation()) {
				players.pingponged();
			}
		}
		return;
	}
	for (NoteRow& row : noteRows) {
		if (!row.hasIndependentPlayPos()) {
			if (const deluge::players::OwnerPlayers players = instrument.playersFor(*this, row);
			    players.has_automation()) {
				players.pingponged();
			}
		}
	}
}

void InstrumentClip::processCurrentPos(ModelStackWithTimelineCounter* modelStack, uint32_t ticksSinceLast) {

	Clip::processCurrentPos(modelStack, ticksSinceLast);
	if (modelStack->getTimelineCounter() != this) {
		return; // Is this in case it's created a new Clip or something?
	}

	// We already incremented / decremented the rows' ticks behind and their next event, in the call to incrementPos().
	if (player_.ticks_til_next_row_event() <= 0) {
		player_.play_rows(*modelStack); // Ok, time to do some ticks
	}

	if (player_.ticks_til_next_row_event() < playbackHandler.swungTicksTilNextEvent) {
		playbackHandler.swungTicksTilNextEvent = player_.ticks_til_next_row_event();
	}
}

// May set noteRow to NULL, of course.
ModelStackWithNoteRow* InstrumentClip::getNoteRowOnScreen(int32_t yDisplay, ModelStackWithTimelineCounter* modelStack) {
	int32_t noteRowIndex;
	NoteRow* noteRow = getNoteRowOnScreen(yDisplay, modelStack->song, &noteRowIndex);
	// Initialised, not left indeterminate. `ModelStackWithNoteRow::noteRowId` is documented
	// "valid and mandatory, iff noteRow is set" (model_stack.h), so on the null path below no
	// conforming consumer reads this value — but passing an uninitialised local is still UB, and
	// UB is exactly what a codegen change converts from "harmless garbage nobody looked at" into
	// an observable fault. 0 is arbitrary and deliberately so: any defined value satisfies the
	// contract, and picking one costs nothing.
	int32_t noteRowId = 0;
	if (noteRow) {
		noteRowId = getNoteRowId(noteRow, noteRowIndex);
	}
	return modelStack->addNoteRow(noteRowId, noteRow);
}

/// can be called with null song if the clip is a kit
NoteRow* InstrumentClip::getNoteRowOnScreen(int32_t yDisplay, Song* song, int32_t* getIndex) {
	// Kit
	if (output->type == OutputType::KIT) {
		int32_t i = yDisplay + yScroll;
		if (i < 0 || i >= std::ssize(noteRows)) {
			return nullptr;
		}
		if (getIndex) {
			*getIndex = i;
		}
		return &noteRows[i];
	}

	// Non-kit
	else {
		int32_t yNote = getYNoteFromYDisplay(yDisplay, song);
		return getNoteRowForYNote(yNote, getIndex);
	}
}

// Will set noteRow to NULL if one couldn't be found.
ModelStackWithNoteRow* InstrumentClip::getNoteRowForYNote(int32_t yNote, ModelStackWithTimelineCounter* modelStack) {
	int32_t noteRowIndex;
	NoteRow* noteRow = getNoteRowForYNote(yNote, &noteRowIndex);
	// Initialised, not left indeterminate — same reasoning as `getNoteRowOnScreen`'s sibling fix:
	// this function's own comment advertises a null `noteRow`, `ModelStackWithNoteRow::noteRowId` is
	// documented "valid and mandatory, iff noteRow is set", and passing an uninitialised local is UB
	// regardless of whether a conforming consumer reads it.
	int32_t noteRowId = 0;
	if (noteRow) {
		noteRowId = getNoteRowId(noteRow, noteRowIndex);
	}
	return modelStack->addNoteRow(noteRowId, noteRow);
}

NoteRow* InstrumentClip::getNoteRowForYNote(int32_t yNote, int32_t* getIndex) {

	int32_t i = noteRows.firstAtOrAfter(yNote);
	if (i < std::ssize(noteRows)) {
		NoteRow* noteRow = &noteRows[i];
		if (noteRow->heard_y() == yNote) {
			if (getIndex) {
				*getIndex = i;
			}
			return noteRow;
		}
	}

	return nullptr;
}

NoteRow* InstrumentClip::getNoteRowForDrum(Drum* drum, int32_t* getIndex) {
	if (deluge::memory::onRenderTier() && !noteRows.render_walks()) {
		deluge::render_row_list_read(); // the render plays the rows as published: a drum's row is its row player's
		return nullptr;
	}
	const int32_t numRows = static_cast<int32_t>(std::ssize(noteRows));

	// The interaction tier reads the model: the row whose link names the drum. The render reads its own view, the rows'
	// cached drums below (one word each, which the track table's shadow holds to the links), since a link is written
	// with the render running. A clip with no records links none of its rows: the cache finds those.
	if (drum != nullptr && drum->id() && !deluge::memory::onRenderTier()) {
		const deluge::project::KitRowId row_id{*drum->id()};
		for (int32_t i = 0; i < numRows; i++) {
			if (noteRows[i].doc_kit_row() == row_id) {
				if (getIndex) {
					*getIndex = i;
				}
				return &noteRows[i];
			}
		}
	}

	return row_playing(drum, getIndex);
}

NoteRow* InstrumentClip::row_playing(Drum* drum, int32_t* getIndex) {
	const int32_t numRows = static_cast<int32_t>(std::ssize(noteRows));

	// A SoundDrum has at most one row in a clip, so if the row where it was last found still has it, it is the one: a
	// kit looks up every sounding drum's row on every render (main #5385). Not for other drums: a song from before V2.0
	// can have two rows on one gate channel's GateDrum, and many rows can have no drum at all; for those the first
	// row is the one to find.
	const bool useHint = drum != nullptr && drum->type == DrumType::SOUND;
	if (useHint) {
		const int32_t hint = std::atomic_ref{drum->noteRowIndexHint}.load(std::memory_order_relaxed);
		if (hint >= 0 && hint < numRows && noteRows[hint].drum == drum) {
			if (getIndex) {
				*getIndex = hint;
			}
			return &noteRows[hint];
		}
	}

	for (int32_t i = 0; i < numRows; i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (thisNoteRow->drum == drum) {
			if (useHint) {
				std::atomic_ref{drum->noteRowIndexHint}.store(static_cast<int16_t>(i), std::memory_order_relaxed);
			}
			if (getIndex) {
				*getIndex = i;
			}
			return thisNoteRow;
		}
	}

	return nullptr;
}

// Should only be called for Kit Clips
ModelStackWithNoteRow* InstrumentClip::getNoteRowForDrumName(ModelStackWithTimelineCounter* modelStack,
                                                             char const* name) {

	int32_t i;
	NoteRow* thisNoteRow;

	for (i = 0; i < std::ssize(noteRows); i++) {
		thisNoteRow = &noteRows[i];
		if (thisNoteRow->drum && thisNoteRow->params().containsAnyMainParamCollections()
		    && thisNoteRow->drum->type == DrumType::SOUND) {
			SoundDrum* thisDrum = (SoundDrum*)thisNoteRow->drum;

			if (deluge::base::text::caseless_equal(thisDrum->name(), name)) {
				goto foundIt;
			}
		}
	}

	thisNoteRow = nullptr;

foundIt:
	return modelStack->addNoteRow(i, thisNoteRow);
}

// This never changes the scale: a note outside the scale of a scale-mode clip gets a row of its own, an accidental.
ModelStackWithNoteRow* InstrumentClip::getOrCreateNoteRowForYNote(int32_t yNote,
                                                                  ModelStackWithTimelineCounter* modelStack) {
	ModelStackWithNoteRow* modelStackWithNoteRow = getNoteRowForYNote(yNote, modelStack);
	if (modelStackWithNoteRow->getNoteRowAllowNull() == nullptr) {
		int32_t noteRowIndex;
		NoteRow* thisNoteRow = noteRows.insertNoteRowAtY(yNote, &noteRowIndex);
		if (thisNoteRow != nullptr) { // enough RAM
			bindNoteRowStructure(*thisNoteRow);
			colour_new_row(*thisNoteRow, *modelStack->song);
			modelStackWithNoteRow->setNoteRow(thisNoteRow, yNote);
		}
	}
	return modelStackWithNoteRow;
}

// I think you need to check (playbackHandler.isEitherClockActive() && song->isClipActive(thisClip)) before calling
// this.
void InstrumentClip::resumePlayback(ModelStackWithTimelineCounter* modelStack, bool mayMakeSound) {
	player_.resume_rows(*modelStack, mayMakeSound);
	expectEvent();
}

void InstrumentClip::expectNoFurtherTicks(Song* song, bool actuallySoundChange) {

	// If it's actually another Clip, that we're recording into the arranger...
	if (output->getActiveClip() && output->getActiveClip()->beingRecordedFromClip == this) {
		output->getActiveClip()->expectNoFurtherTicks(song, actuallySoundChange);
		return;
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithTimelineCounter(modelStackMemory, song, this); // TODO: make caller supply this

	stopAllNotesPlaying(modelStack, actuallySoundChange && !currentlyRecordingLinearly); // Stop all sound

	if constexpr (PLAYBACK_STOP_SHOULD_CLEAR_MONO_EXPRESSION) {
		if (output->type == OutputType::SYNTH || output->type == OutputType::CV) {
			ParamCollectionSummary* expressionParamsSummary = paramManager.getExpressionParamSetSummary();
			if (expressionParamsSummary->paramCollection) {
				ModelStackWithParamCollection* modelStackWithParamCollection =
				    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager)
				        ->addParamCollectionSummary(expressionParamsSummary);

				((ExpressionParamSet*)modelStackWithParamCollection->paramCollection)
				    ->clearValues(modelStackWithParamCollection);
			}
		}
	}

	currentlyRecordingLinearly = false;
}

// Stops currently-playing notes by actually sending a note-off right now.
// Check that we're allowed to make sound before you call this (nowhere does, is that bad?)
void InstrumentClip::stopAllNotesPlaying(ModelStackWithTimelineCounter* modelStack, bool actuallySoundChange) {
	player_.stop_rows(*modelStack, actuallySoundChange);
}

void InstrumentClip::reserveRowRoom(int32_t rows) {
	if (deluge::memory::onRenderTier()) {
		return;
	}
	(void)player_.reserve_rows(rows);
	if (output == nullptr) {
		return;
	}
	if (const int32_t room = deluge::players::rowRoomFor(output->type, rows); room > 0) {
		(void)static_cast<Instrument*>(output)->active_sets().reserve_rows(room);
	}
}

NoteRow* InstrumentClip::insertRowWithRoom(int32_t index) {
	// Room first: the insert announces itself, and a render block that follows may bind the row
	reserveRowRoom(static_cast<int32_t>(std::ssize(noteRows)) + 1);
	return noteRows.insertNoteRowAtIndex(index);
}

// Seed a fresh DocNoteRow from this engine row's current scalars and bind it.
void InstrumentClip::bindNoteRowStructure(NoteRow& nr, std::optional<deluge::project::NoteRowId> given) {
	// A new row has no set yet: room for it now, before one can be bound
	reserveRowRoom(static_cast<int32_t>(std::ssize(noteRows)));
	if (docClip_ == nullptr) {
		return;
	}
	// A new record, so a new id (a cloned row is a new row), unless the row comes back under the id it had
	const std::optional<deluge::project::NoteRowId> row_id =
	    given ? given : (topology_ != nullptr ? std::optional{topology_->mint_note_row()} : std::nullopt);
	if (row_id && model_ != nullptr) {
		model_->note_row_as_is({.clip = deluge::project::ClipId{id()}, .row = *row_id}, deluge::edits::recorder());
	}
	deluge::note_model_write(deluge::ModelWriteSite::ROW_RECORD);
	deluge::project::DocNoteRow& d = docClip_->note_rows.emplace_back();
	d.y = nr.y();
	d.loop_length_if_independent = nr.loopLengthIfIndependent();
	d.colour_offset = nr.colourOffset();
	d.sequence_direction = nr.sequenceDirectionMode();
	d.muted = nr.muted();
	d.note_defaults = nr.note_defaults();
	d.clip = deluge::project::ClipId{id()};
	d.row_id = row_id;
	// The link from the row's drum, which is a real pointer or nullptr here (bind runs at create/clone or before a
	// load reads the row), is kept in step from then on
	nr.bindDocNoteRow(&d, model_, noteRows.edits_hold());
	nr.sync_kit_row();
	claim_walked_row(nr);
}

void InstrumentClip::claim_walked_row(const NoteRow& row) {
	// The render plays a row of a list it walks from its first step: its player is made now, with the render held,
	// or each step would play it from a scratch that keeps no state (a sounding note, its own position)
	if (deluge::memory::onRenderTier() || !noteRows.render_walks() || !player_.reachable()) {
		return;
	}
	const AudioExcludedSection section;
	static_cast<void>(player_.claim(row));
}

void InstrumentClip::colour_new_row(NoteRow& row, const Song& song) {
	using namespace deluge::project;
	if (output != nullptr && output->type == OutputType::KIT) {
		// A row bound with no topology has no id (no song's row does): its clip and y key it instead
		const std::optional<NoteRowId> row_id = row.row_id();
		const ColourKey key = row_id ? ColourKey{KitRowColourKey{*row_id}}
		                             : ColourKey{PitchRowColourKey{.clip = ClipId{id()}, .y = row.y()}};
		row.setColourOffset(static_cast<int8_t>(colour_offset_for(song.colour_seed(), key, kRowColourMax)));
		return;
	}
	row.setColourOffset(static_cast<int8_t>(
	    colour_offset_for(song.colour_seed(), PitchRowColourKey{.clip = ClipId{id()}, .y = row.y()}, kRowColourMax)));
}

void InstrumentClip::bind_note_row_record(NoteRow& nr, const deluge::project::DocNoteRow& record) {
	if (docClip_ == nullptr) {
		return;
	}
	if (record.row_id && model_ != nullptr) {
		model_->note_row_as_is({.clip = deluge::project::ClipId{id()}, .row = *record.row_id},
		                       deluge::edits::recorder());
	}
	deluge::project::DocNoteRow& d = docClip_->note_rows.emplace_back(record);
	d.clip = deluge::project::ClipId{id()};
	nr.bindDocNoteRow(&d, model_, noteRows.edits_hold());
	claim_walked_row(nr);
}

// On note-row delete, unbind (the row takes its notes back from its record) and erase its DocNoteRow from the pool,
// keeping the pool size == live-row count. O(n) address scan by pointer is fine (per-clip pools are small; std::list
// addresses are stable).
std::optional<deluge::project::DocNoteRow> InstrumentClip::unbindNoteRowStructure(NoteRow& nr) {
	if (docClip_ == nullptr || nr.docNoteRow_ == nullptr) {
		return std::nullopt;
	}
	const deluge::project::DocNoteRow* record = nr.docNoteRow_;
	nr.note_write(); // the record goes: an open capture frame holds the row as it was
	nr.bindDocNoteRow(nullptr, nullptr, noteRows.edits_hold());
	auto& pool = docClip_->note_rows;
	for (auto it = pool.begin(); it != pool.end(); ++it) {
		if (&*it == record) {
			std::optional<deluge::project::DocNoteRow> erased{std::move(*it)}; // its notes are the row's now
			pool.erase(it);
			return erased;
		}
	}
	return std::nullopt;
}

NoteRow InstrumentClip::detachNoteRowAtIndex(int32_t index) {
	unbindNoteRowStructure(noteRows[index]);
	NoteRow row = std::move(noteRows[index]);
	noteRows.deleteNoteRowAtIndex(index);
	return row;
}

NoteRow* InstrumentClip::attachNoteRow(NoteRow&& row, std::optional<deluge::project::NoteRowId> id) {
	const auto at = static_cast<int32_t>(std::distance(noteRows.begin(), noteRows.lower_bound(row.y())));
	reserveRowRoom(static_cast<int32_t>(std::ssize(noteRows)) + 1); // the row comes back with its sets
	if (!noteRows.insertAt(at)) {
		return nullptr;
	}
	ParamCollection::noteSetChanged(); // the rows after it moved: their players re-point at the next block start
	noteRows[at] = std::move(row);
	bindNoteRowStructure(noteRows[at], id); // the row it was, when given: undo records naming it find it again
	return &noteRows[at];
}

NoteRow* InstrumentClip::make_row_at(int32_t y) {
	if (output != nullptr && output->type == OutputType::KIT) {
		return nullptr;
	}
	if (getNoteRowForYNote(y) != nullptr) {
		return nullptr;
	}
	return create_note_row_for_pitch(y);
}

NoteRow* InstrumentClip::make_row_at(int32_t y, deluge::project::NoteRowId id) {
	if (output != nullptr && output->type == OutputType::KIT) {
		return nullptr; // a kit row comes back with its drum, by its own Edit
	}
	if (getNoteRowForYNote(y) != nullptr) {
		return nullptr; // another row holds the y: never two rows at one
	}
	NoteRow* row = noteRows.insertNoteRowAtY(y);
	if (row == nullptr) {
		return nullptr;
	}
	bindNoteRowStructure(*row, id); // the id the undo record names
	colour_new_row(*row, *currentSong);
	return row;
}

// Returns false in rare case that there wasn't enough ram to do this
NoteRow* InstrumentClip::createNewNoteRowForYVisual(int32_t yVisual, Song* song) {
	return create_note_row_for_pitch(getYNoteFromYVisual(yVisual, song));
}

NoteRow* InstrumentClip::create_note_row_for_pitch(int32_t pitch) {
	NoteRow* row = noteRows.insertNoteRowAtY(pitch);
	if (row != nullptr) {
		bindNoteRowStructure(*row);
		colour_new_row(*row, *currentSong);
	}
	return row;
}

// Returns false in rare case that there wasn't enough ram to do this
NoteRow* InstrumentClip::createNewNoteRowForKit(ModelStackWithTimelineCounter* modelStack, bool atStart,
                                                int32_t* getIndex) {

	int32_t index = atStart ? 0 : std::ssize(noteRows);

	Drum* newDrum = ((Kit*)output)->getFirstUnassignedDrum(this);

	NoteRow* newNoteRow = insertRowWithRoom(index);
	if (!newNoteRow) {
		return nullptr;
	}

	ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(index, newNoteRow);

	newNoteRow->setDrum(newDrum, (Kit*)output, modelStackWithNoteRow); // It might end up NULL. That's fine

	bindNoteRowStructure(*newNoteRow);
	colour_new_row(*newNoteRow, *modelStack->song);

	if (atStart) {
		yScroll++;

		// Adjust colour offset, because colour offset is relative to the lowest NoteRow, and we just made a new lowest
		// one
		setColourOffset(colourOffset() - 1);
	}

	if (getIndex) {
		*getIndex = index;
	}
	return newNoteRow;
}

Color InstrumentClip::getMainColourFromY(int32_t yNote, int8_t noteRowColourOffset) {
	return Color::from_hue((yNote + colourOffset() + noteRowColourOffset) * -8 / 3);
}

std::expected<bool, Error> InstrumentClip::replaceMusicalMode(const deluge::music::KeyChange& changes,
                                                              ModelStackWithTimelineCounter* modelStack,
                                                              deluge::music::AccidentalHandling accidentalHandling,
                                                              int32_t pendingTranspose,
                                                              std::vector<DetachedRow>* detached) {
	if (!isScaleModeClip()) {
		return false;
	}
	const std::expected<bool, Error> restructured =
	    NoteRegrouper{*this, modelStack}.regroup(changes, accidentalHandling, pendingTranspose, detached);
	if (!restructured) {
		return restructured; // the clip's notes stay where they were
	}

	uint8_t oldSize = deluge::music::source_scale(changes).scale_size();
	uint8_t newSize = deluge::music::target_scale(changes).scale_size();

	// Which octave & scale degree was at the bottom of the view before scale change?
	int yOctave = yScroll / oldSize;
	int yDegree = yScroll - (yOctave * oldSize);
	// Take scale size changes into account and adjust yScroll to keep same octave visible
	yScroll = yOctave * newSize + yDegree;
	return restructured;
}

void InstrumentClip::seeWhatNotesWithinOctaveArePresent(deluge::music::PitchClassSet& notesWithinOctavePresent,
                                                        deluge::music::Key key) const {
	for (const NoteRow& row : noteRows) {
		if (!row.hasNoNotes()) {
			notesWithinOctavePresent.add(key.interval_of(row.getNoteCode()));
		}
	}
}

void InstrumentClip::seeWhatAnchorsWithinOctaveArePresent(deluge::music::PitchClassSet& anchorsWithinOctavePresent,
                                                          const deluge::music::Key& key,
                                                          const deluge::music::Key& lineageKey) const {
	const deluge::music::western::SpelledKey spelledLineageKey{lineageKey};
	for (const NoteRow& row : noteRows) {
		// An in-key row is its own anchor, and an accidental row has the anchor it is displayed on. Its unmarked notes
		// share that, so only the first of them counts; marked notes name their own.
		const int32_t y = row.getNoteCode();
		bool unmarkedCounted = false;
		for (const Note& note : row.notes()) {
			if (note.anchor.is_derived() && unmarkedCounted) {
				continue;
			}
			unmarkedCounted = unmarkedCounted || note.anchor.is_derived();
			const int32_t anchor = deluge::music::lineage_anchor(y, note.anchor, spelledLineageKey);
			// An anchor no longer in the key counts for nothing
			if (deluge::music::western::is_in_key(lineageKey, anchor)) {
				anchorsWithinOctavePresent.add(static_cast<int8_t>(key.interval_of(anchor)));
			}
		}
	}
}

int32_t InstrumentClip::getDisplayAnchorYNote(int32_t yNote, Song* song) {
	if (!isScaleModeClip()) {
		return yNote;
	}
	return deluge::music::western::SpelledKey{song->project.scale.key}.display_anchor(yNote);
}

/* Chromatic tranpose of all notes by fixed semitone amount */
void InstrumentClip::transpose(int32_t semitones, ModelStackWithTimelineCounter* modelStack) {
	// Make sure no notes sounding
	stopAllNotesPlaying(modelStack);

	// Must also do auditioned notes, since transpose can now be sequenced and change
	// noterows while we hold an audition pad.
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStackWithSong = setupModelStackWithSong(modelStackMemory, currentSong);
	output->stopAnyAuditioning(modelStackWithSong);

	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		thisNoteRow->setY(thisNoteRow->y() + semitones);
	}

	yScroll += semitones;
	setColourOffset(colourOffset() - semitones);
}

int32_t InstrumentClip::getYVisualFromYNote(int32_t yNote, Song* song) { // TODO: this necessary?
	return in_scale_mode() ? song->project.scale.key.scale_position(yNote) : yNote;
}

int32_t InstrumentClip::getYNoteFromYVisual(int32_t yVisual, Song* song) {
	if (output->type == OutputType::KIT) {
		return yVisual;
	}
	else {
		return in_scale_mode() ? song->project.scale.key.note_at(yVisual) : yVisual;
	}
}

int32_t InstrumentClip::getNumNoteRows() {
	return std::ssize(noteRows);
}

bool InstrumentClip::seek_published_row_sets() {
	if (!deluge::memory::onRenderTier() || noteRows.render_walks()) {
		return false;
	}
	if (output != nullptr && output->type != OutputType::AUDIO) {
		static_cast<Instrument*>(output)->active_sets().seek_rows_of(*this);
	}
	return true;
}

bool InstrumentClip::render_needs_row_list() const noexcept {
	return output == nullptr || beingRecordedFromClip != nullptr || currentlyRecordingLinearly
	       || isArrangementOnlyClip();
}

void InstrumentClip::sync_row_list_walk(bool take_source) noexcept {
	// Walked until the render plays a table of the clip's: before that it reaches the rows only in the model
	noteRows.set_render_walks(take_source || render_needs_row_list() || !player_.reachable());
}

Error InstrumentClip::setNonAudioInstrument(Instrument* newInstrument, Song* song, ParamManager* newParamManager) {

	// New addition - need expression params... hopefully fine?
	// Maybe this function should have the ability to do something equivalent to solicitParamManager(), for the purpose
	// of getting bend ranges from other Clips with same Instrument? Though it's an obscure requirement that's probably
	// hardly needed.
	if (newParamManager) {
		paramManager.receive(*newParamManager); // made for this clip: it is the clip's
	}

	if (newInstrument->type == OutputType::MIDI_OUT) {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithModControllable* modelStack =
		    setupModelStackWithModControllable(modelStackMemory, song, this, deluge::model::owner_of(*newInstrument));
		takeParkedMidiLanes(modelStack, newInstrument);
		if (!paramManager.containsAnyMainParamCollections()) {
			Error error = paramManager.setupMIDI();
			if (error != Error::NONE) {
				if (ALPHA_OR_BETA_VERSION) {
					deluge::contract::fail("E052"_f);
				}
				return error;
			}
		}
		if (MIDIParamCollection* ccs = paramManager.getMIDIParamCollection()) {
			// The clip's lanes are framed to the track it is still bound to, at the values they play; the bind's
			// topology refresh then moves them onto the new track's baselines, keeping those values. The last
			// preset's values go, unless edited since, and the new one's are given.
			deluge::bridge::rebase_to_owner(song->project, deluge::bridge::ParamOwnerKey{deluge::project::ClipId{id()}},
			                                paramManager);
			ccs->withdrawPresetValues(presetCcValuesGiven_);
			presetCcValuesGiven_ = static_cast<MIDIInstrument*>(newInstrument)->givePresetCcValues(*ccs);
		}
	}
	else if (newInstrument->type == OutputType::CV && paramManager.getArpParamSet() == nullptr) {
		Error error = paramManager.setupArpOnly(deluge::note_devices::arp::params::Owner::Clip);
		if (error != Error::NONE) {
			return error;
		}
	}
	output = newInstrument;
	sync_row_list_walk(); // a kit's rows the render walks, a melodic clip's it plays as published
	deluge::bridge::mark_topology_dirty();
	affectEntire = true; // Moved here from changeInstrument, March 2021
	deluge::bridge::bind_clip_to_tree(song->project, *this);

	return Error::NONE;
}

// Does not set up patching!
Error InstrumentClip::setInstrument(Instrument* newInstrument, Song* song, ParamManager* newParamManager,
                                    InstrumentClip* favourClipForCloningParamManager) {

	// If MIDI or CV...
	if (newInstrument->type == OutputType::MIDI_OUT || newInstrument->type == OutputType::CV) {
		return setNonAudioInstrument(newInstrument, song, newParamManager);
	}

	// Or if Synth or Kit...
	return setAudioInstrument(
	    newInstrument, song, false, newParamManager,
	    favourClipForCloningParamManager); // Tell it not to setup patching - this will happen back here in
		                                   // changeInstrumentPreset() after all Drums matched up
}

void InstrumentClip::prepareToEnterKitMode(Song* song) {
	// Make sure all rows on screen have a NoteRow. Any RAM problems and we'll just quit
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		NoteRow* noteRow = getNoteRowOnScreen(yDisplay, song);
		if (!noteRow) {
			noteRow = createNewNoteRowForYVisual(yDisplay + yScroll, song);
			if (!noteRow) {
				return;
			}
		}
	}

	// Delete empty NoteRows that aren't onscreen
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];

		int32_t yDisplay = getYVisualFromYNote(thisNoteRow->y(), song) - yScroll;

		if ((yDisplay < 0 || yDisplay >= kDisplayHeight) && thisNoteRow->hasNoNotes()) {
			unbindNoteRowStructure(noteRows[i]);
			noteRows.deleteNoteRowAtIndex(i);
		}
		else {
			i++;
		}
	}

	// Figure out the new scroll value
	if (!noteRows.empty()) {
		yScroll -= getYVisualFromYNote(noteRows[0].y(), song);
	}
	else {
		yScroll = 0;
	}
}

void InstrumentClip::deleteEmptyNoteRowsAtEitherEnd(bool onlyIfNoDrum, ModelStackWithTimelineCounter* modelStack,
                                                    bool mustKeepLastOne, bool keepOnesWithMIDIInput) {

	// Prioritize deleting from end of list first, cos this won't mess up scroll
	int32_t firstToDelete = std::ssize(noteRows);
	for (int32_t i = std::ssize(noteRows) - 1; i >= mustKeepLastOne; i--) {
		NoteRow* thisNoteRow = &noteRows[i];

		// If we're keeping this one, stop searching
		if (!possiblyDeleteEmptyNoteRow(thisNoteRow, onlyIfNoDrum, modelStack->song, false, keepOnesWithMIDIInput)) {
			break;
		}

		firstToDelete = i;
	}

	int32_t numToDelete = std::ssize(noteRows) - firstToDelete;
	if (numToDelete > 0) {
		for (int32_t i = firstToDelete; i < std::ssize(noteRows); i++) {
			NoteRow* noteRow = &noteRows[i];
			if (noteRow->drum) {
				int32_t noteRowId = getNoteRowId(noteRow, i);
				ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, noteRow);
				noteRow->setDrum(nullptr, (Kit*)output, modelStackWithNoteRow);
			}
			unbindNoteRowStructure(*noteRow);
		}
		noteRows.deleteNoteRowAtIndex(firstToDelete, numToDelete);
	}

	// Then try deleting from start
	int32_t firstToKeep = 0;
	for (int32_t i = 0; i < std::ssize(noteRows) - mustKeepLastOne; i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (!possiblyDeleteEmptyNoteRow(thisNoteRow, onlyIfNoDrum, modelStack->song, true, keepOnesWithMIDIInput)) {
			break;
		}

		firstToKeep = i + 1;
	}

	if (firstToKeep > 0) {
		for (int32_t i = 0; i < firstToKeep; i++) {
			NoteRow* noteRow = &noteRows[i];
			if (noteRow->drum) {
				int32_t noteRowId = getNoteRowId(noteRow, i);
				ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, noteRow);
				noteRow->setDrum(nullptr, (Kit*)output, modelStackWithNoteRow);
			}
			unbindNoteRowStructure(*noteRow);
		}
		noteRows.deleteNoteRowAtIndex(0, firstToKeep);

		yScroll -= firstToKeep;
	}
}

void InstrumentClip::actuallyDeleteEmptyNoteRow(ModelStackWithNoteRow* modelStack) {
	NoteRow* noteRow = modelStack->getNoteRow();
	if (noteRow->drum) {
		noteRow->setDrum(nullptr, (Kit*)output, modelStack);
	}
	noteRow->~NoteRow();
	delugeDealloc(noteRow);
}

// Returns whether to delete it
bool InstrumentClip::possiblyDeleteEmptyNoteRow(NoteRow* noteRow, bool onlyIfNoDrum, Song* song, bool onlyIfNonNumeric,
                                                bool keepIfHasMIDIInput) {
	// If it has notes, our work is done
	if (!noteRow->hasNoNotes()) {
		return false;
	}

	// If MIDI assignment on NoteRow, keep it
	if (noteRow->midiInput.containsSomething() || noteRow->muteMIDICommand.containsSomething()) {
		return false;
	}

	Drum* drum = noteRow->drum;
	// If it has a drum, our work might be done, depending on what the caller wanted
	if (drum) {
		if (onlyIfNoDrum) {
			return false;
		}

		if (onlyIfNonNumeric && drum->type == DrumType::SOUND && deluge::base::text::all_digits(drum->name())) {
			return false;
		}

		if (keepIfHasMIDIInput) {
			// If MIDI assignment on Drum, keep it
			if (drum->midiInput.containsSomething() || drum->muteMIDICommand.containsSomething()) {
				return false;
			}
		}
	}

	return true;
}

// Before calling this, you must ensure that each Drum's temp value represents whether it has a NoteRow assigned
void InstrumentClip::assignDrumsToNoteRows(ModelStackWithTimelineCounter* modelStack,
                                           bool shouldGiveMIDICommandsToDrums,
                                           int32_t numNoteRowsPreviouslyDeletedFromBottom) {

	Kit* kit = (Kit*)output;

	// A cursor through the kit's drums, in its rows' order
	const deluge::model::RowDrums kitDrums = kit->drums();
	auto drumCursor = kitDrums.begin();
	const auto advanceDrum = [&]() -> Drum* {
		++drumCursor;
		return drumCursor != kitDrums.end() ? *drumCursor : nullptr;
	};
	Drum* nextPotentiallyUnassignedDrum = drumCursor != kitDrums.end() ? *drumCursor : nullptr;

	// We first need to know whether any NoteRows already have a Drum
	int32_t firstNoteRowToHaveADrum = -1;
	Drum* lowestDrumOnscreen = nullptr;
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (thisNoteRow->drum) {
			firstNoteRowToHaveADrum = i;
			lowestDrumOnscreen = thisNoteRow->drum;
			break;
		}
	}

	int32_t maxNumNoteRowsToInsertAtBottom;

	// If at least one NoteRow already did have a Drum, then we want to put the first unassigned drums (up til the first
	// assigned one) and their new NoteRows at the bottom of the screen
	if (firstNoteRowToHaveADrum >= 0) {

		// If first NoteRow already had a Drum, we can insert as many new ones below it as we want
		if (firstNoteRowToHaveADrum == 0) {
			maxNumNoteRowsToInsertAtBottom = 2147483647;

			// Otherwise, only allow enough new ones to be inserted that, combined with the drum-less ones at the
			// bottom, it'll take us up to the drum in question
		}
		else {
			maxNumNoteRowsToInsertAtBottom = kit->index_of(lowestDrumOnscreen).value_or(-1) - firstNoteRowToHaveADrum;
		}

insertSomeAtBottom:
		int32_t numNoteRowsInsertedAtBottom = 0;

		while (nextPotentiallyUnassignedDrum && numNoteRowsInsertedAtBottom < maxNumNoteRowsToInsertAtBottom) {

			Drum* thisDrum = nextPotentiallyUnassignedDrum;
			nextPotentiallyUnassignedDrum = advanceDrum();

			// If this Drum is already assigned to a NoteRow...
			if (thisDrum->noteRowAssignedTemp) {
				break;
			}

			// Create the NoteRow
			NoteRow* newNoteRow = insertRowWithRoom(numNoteRowsInsertedAtBottom);
			if (!newNoteRow) {
				break;
			}

			int32_t noteRowId = getNoteRowId(newNoteRow, numNoteRowsInsertedAtBottom);
			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, newNoteRow);

			newNoteRow->setDrum(thisDrum, kit, modelStackWithNoteRow);
			bindNoteRowStructure(*newNoteRow);
			colour_new_row(*newNoteRow, *modelStack->song);
			numNoteRowsInsertedAtBottom++;
		}
		yScroll += numNoteRowsInsertedAtBottom;
	}

	else {
		if (numNoteRowsPreviouslyDeletedFromBottom > 0) {
			// We don't actually get here very often at all
			maxNumNoteRowsToInsertAtBottom = numNoteRowsPreviouslyDeletedFromBottom;
			goto insertSomeAtBottom;
		}
	}

	bool anyNoteRowsRemainingWithoutDrum = false;

	// For any NoteRow without a Drum assigned, give it an unused Drum if there is one
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (!thisNoteRow->drum) {

			if (!nextPotentiallyUnassignedDrum) {
noUnassignedDrumsLeft:
				anyNoteRowsRemainingWithoutDrum = true;
				continue;
			}

			while (nextPotentiallyUnassignedDrum->noteRowAssignedTemp) {
				nextPotentiallyUnassignedDrum = advanceDrum();
				if (!nextPotentiallyUnassignedDrum) {
					goto noUnassignedDrumsLeft;
				}
			}

			int32_t noteRowId = getNoteRowId(thisNoteRow, i);
			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, thisNoteRow);

			thisNoteRow->setDrum(nextPotentiallyUnassignedDrum, kit, modelStackWithNoteRow);
			nextPotentiallyUnassignedDrum = advanceDrum();

			if (shouldGiveMIDICommandsToDrums) {
				thisNoteRow->giveMidiCommandsToDrum();
			}
		}
	}

	// If any NoteRows with no Drum remain (which means more NoteRows than Drums), then delete them if they're at the
	// end of the list and are empty (but not if it's the last one left)
	if (anyNoteRowsRemainingWithoutDrum) {
		deleteEmptyNoteRowsAtEitherEnd(true, modelStack);
	}

	// Or, if all NoteRows which exist (possibly none) have a Drum, we'd better check if there are any Drums with no
	// NoteRow, and make them one
	else {

		for (; nextPotentiallyUnassignedDrum; nextPotentiallyUnassignedDrum = advanceDrum()) {

			// If this Drum is already assigned to a NoteRow...
			if (nextPotentiallyUnassignedDrum->noteRowAssignedTemp) {
				continue;
			}

			// Create the NoteRow
			int32_t i = std::ssize(noteRows);
			NoteRow* newNoteRow = insertRowWithRoom(i);
			if (!newNoteRow) {
				break;
			}

			int32_t noteRowId = getNoteRowId(newNoteRow, i);
			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, newNoteRow);

			newNoteRow->setDrum(nextPotentiallyUnassignedDrum, kit, modelStackWithNoteRow);
			bindNoteRowStructure(*newNoteRow);
			colour_new_row(*newNoteRow, *modelStack->song);
		}
	}
}

void InstrumentClip::unassignAllNoteRowsFromDrums(ModelStackWithTimelineCounter* modelStack,
                                                  bool shouldRememberDrumNames, bool shouldRetainLinksToSounds,
                                                  bool shouldGrabMidiCommands, bool shouldBackUpExpressionParamsToo) {
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (thisNoteRow->drum) {
			if (shouldRememberDrumNames) {
				thisNoteRow->rememberDrumName();
			}

			// If we're retaining links to Sounds, like if we're undo-ably "deleting" a Clip, just backup (and remove
			// link to) the paramManager
			if (shouldRetainLinksToSounds) {
				deluge::bridge::park_params(*modelStack->song, thisNoteRow->drum, *this, thisNoteRow->params());
			}

			// Or, the more normal thing...
			else {
				if (shouldGrabMidiCommands) {
					thisNoteRow->grabMidiCommandsFromDrum();
				}

				int32_t noteRowId = getNoteRowId(thisNoteRow, i);
				ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, thisNoteRow);
				thisNoteRow->setDrum(nullptr, (Kit*)output, modelStackWithNoteRow);
			}
		}
	}
}

// Returns error code.
// Should only call for Kit Clips.
Error InstrumentClip::undoUnassignmentOfAllNoteRowsFromDrums(ModelStackWithTimelineCounter* modelStack) {
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* noteRow = &noteRows[i];
		if (noteRow->drum && noteRow->drum->type == DrumType::SOUND) {

			bool success = deluge::bridge::take_parked(*modelStack->song, noteRow->drum, *this, noteRow->params());

			if (!success) {
				if (ALPHA_OR_BETA_VERSION) {
					deluge::contract::fail("E229"_f);
				}
				return Error::BUG;
			}

			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(i, noteRow);
			noteRow->trimParamManager(modelStackWithNoteRow);
		}
	}

	return Error::NONE;
}

// Do *not* use this function to set it to NULL if you don't want to completely delete the old one
// I should make this "steal".
void InstrumentClip::parkMidiLanes(ParamManagerForTimeline* newOne) {
	deluge::bridge::park_params(*currentSong, output, *this, *newOne); // the CC lanes stay in the model, by the clip
	midi_lanes_parked_ = true;
}

void InstrumentClip::takeParkedMidiLanes(ModelStackWithModControllable* modelStack, Output* midiOutput) {
	if (!midi_lanes_parked_) {
		return;
	}
	midi_lanes_parked_ = false;
	const deluge::bridge::ParamOwnerKey key{deluge::project::ClipId{id()}}; // a MIDI clip's lanes are its own
	if (!deluge::bridge::build_from_model(modelStack->song->project, midiOutput, key, paramManager)) {
		return;
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings = modelStack->addParamManager(&paramManager);

	paramManager.trimToLength(loopLength(), modelStackWithThreeMainThings,
	                          false); // oldLength actually has no consequence anyway
}

// Can assume there always was an old Instrument to begin with.
// Does not dispose of the old Instrument - the caller has to do this.
// You're likely to want to call pickAnActiveClipIfPossible() after this.
void InstrumentClip::detachFromOutput(ModelStackWithTimelineCounter* modelStack, bool shouldRememberDrumNames,
                                      bool shouldDeleteEmptyNoteRowsAtEitherEnd, bool shouldRetainLinksToOutput,
                                      bool keepNoteRowsWithMIDIInput, bool shouldGrabMidiCommands,
                                      bool shouldBackUpExpressionParamsToo) {

	if (isActiveOnOutput()) {
		output->detachActiveClip(modelStack->song);
	}

	if (output->type == OutputType::MIDI_OUT) {
		if (paramManager.containsAnyMainParamCollections()) { // Wouldn't this always be? Or is there some case where we
		                                                      // might be calling this just after it's been created, and
		                                                      // no paramManager yet?
			parkMidiLanes(&paramManager);
		}
	}
	else if (output->type != OutputType::CV) {

		if (output->type == OutputType::KIT) {

			if (shouldDeleteEmptyNoteRowsAtEitherEnd) { // Only true when called from changeInstrument()
				deleteEmptyNoteRowsAtEitherEnd(
				    false, modelStack, false,
				    keepNoteRowsWithMIDIInput); // Might call audio routine (?). Will back up ParamManagers for any
					                            // NoteRows deleted with Drums
				// That does not enforce keeping the last NoteRow. This is ok because we know if we're here that we're
				// remaining a Kit
			}
			unassignAllNoteRowsFromDrums(modelStack, shouldRememberDrumNames, shouldRetainLinksToOutput,
			                             shouldGrabMidiCommands, shouldBackUpExpressionParamsToo);
		}

		deluge::bridge::park_params(*modelStack->song, output, *this, paramManager);
	}

	if (!shouldRetainLinksToOutput) {
		output = nullptr;
		deluge::bridge::mark_topology_dirty();
	}
}

// Returns error code
Error InstrumentClip::undoDetachmentFromOutput(ModelStackWithTimelineCounter* modelStack) {

	// We really just need all our ParamManagers back

	if (output->type == OutputType::MIDI_OUT) {

		ModelStackWithModControllable* modelStackWithModControllable =
		    modelStack->addModControllableButNoNoteRow(deluge::model::owner_of(*output));
		takeParkedMidiLanes(modelStackWithModControllable, output);

		if (!paramManager.containsAnyMainParamCollections()) {
			if (ALPHA_OR_BETA_VERSION) {
				deluge::contract::fail("E230"_f);
			}
			return Error::BUG;
		}
	}
	else if (output->type != OutputType::CV) {

		if (output->type == OutputType::KIT) {
			Error error = undoUnassignmentOfAllNoteRowsFromDrums(modelStack);
			if (error != Error::NONE) {
				return error;
			}
		}

		return Clip::undoDetachmentFromOutput(modelStack);
	}

	return Error::NONE;
}

// If newInstrument is a Kit, you must call assignDrumsToNoteRows() after this
Error InstrumentClip::setAudioInstrument(Instrument* newInstrument, Song* song, bool shouldSetupPatching,
                                         ParamManager* newParamManager,
                                         InstrumentClip* favourClipForCloningParamManager) {

	output = newInstrument;
	sync_row_list_walk(); // a kit's rows the render walks, a melodic clip's it plays as published
	deluge::bridge::mark_topology_dirty();
	affectEntire = (newInstrument->type != OutputType::KIT); // Moved here from changeInstrument, March 2021

	Error error = solicitParamManager(song, newParamManager, favourClipForCloningParamManager);
	if (error != Error::NONE) {
		return error;
	}

	// Arp stuff, so long as not a Kit (but remember, Sound/Synth is the only other option in this function)
	if (newInstrument->type == OutputType::SYNTH) {
		arpSettings.cloneFrom(&((SoundInstrument*)newInstrument)->defaultArpSettings);
	}
	else if (newInstrument->type == OutputType::KIT) {
		arpSettings.cloneFrom(&((Kit*)newInstrument)->defaultArpSettings);
	}
	update_fields(
	    [&](deluge::project::DocClipFields& own) { own.values.arp = deluge::bridge::arpRecordOf(arpSettings, false); });

	if (shouldSetupPatching) {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = setupModelStackWithTimelineCounter(modelStackMemory, song, this);
		((Instrument*)output)->setupPatching(modelStack);
	}

	// Bind the (freshly set up / cloned-from-favour) clip-level param sets to DOM stores.
	// Synth = unpatched + patched; kit clip-level = unpatched FX. Idempotent, so a manager built from the model
	// (whose store travelled with the ParamSet) is left untouched. Per-drum kit rows are bound in NoteRow::setDrum.
	if (newInstrument->type == OutputType::SYNTH || newInstrument->type == OutputType::KIT) {
		paramManager.bindMainParamSetDomStores();
	}
	deluge::bridge::bind_clip_to_tree(song->project, *this);

	return Error::NONE;
}

// This function also unassigns individual NoteRows from their "sound" MIDI commands
void InstrumentClip::prepNoteRowsForExitingKitMode(Song* song) {

	// If for some reason no NoteRows, just return. This shouldn't ever happen
	if (noteRows.empty()) {
		return;
	}

	// We want to select one NoteRow, pinned to a yNote

	NoteRow* chosenNoteRow = nullptr;
	int32_t chosenNoteRowIndex;
	deluge::music::Key key = song->project.scale.key;

	// If we're in scale mode...
	if (in_scale_mode()) {

		// See if any NoteRows are a root note
		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* thisNoteRow = &noteRows[i];
			if (thisNoteRow->y() != -32768 && key.interval_of(thisNoteRow->y()) == 0) {
				chosenNoteRow = thisNoteRow;
				chosenNoteRowIndex = i;
				break;
			}
		}
	}

	// If none found yet, just grab the first one with a "valid" yNote
	if (!chosenNoteRow) {

		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* thisNoteRow = &noteRows[i];
			if (thisNoteRow->y() != -32768) {

				// But, if we're in key-mode, make sure this yNote fits within the scale!
				if (in_scale_mode()) {
					uint8_t yNoteWithinOctave = key.interval_of(thisNoteRow->y());

					// Make sure this yNote fits the scale/mode
					if (!song->project.scale.key.mode.contains(yNoteWithinOctave)) {
						goto noteRowFailed;
					}
				}

				chosenNoteRow = thisNoteRow;
				chosenNoteRowIndex = i;
				break;
			}
noteRowFailed:
			{}
		}
	}

	// Occasionally we get a crazy scroll value. Not sure how. It happened to Jon Hutton
	if (chosenNoteRow) {
		if (chosenNoteRow->y() < -256 || chosenNoteRow->y() >= 256) {
			goto useRootNote; // Can't use isScrollWithinRange, cos that relies on existing note positions, which are
			                  // messed up
		}
	}

	// If still none, just pick the first one
	else {
		chosenNoteRow = &noteRows[0];
		chosenNoteRowIndex = 0;
useRootNote:
		chosenNoteRow->setY(deluge::music::note_from(
		    5, deluge::music::pitch_class(song->project.scale.key.root))); // Just do this even if we're not in key-mode
	}

	// Now, give all the other NoteRows yNotes
	const int32_t chosenNoteRowYVisual = in_scale_mode() ? key.scale_position(chosenNoteRow->y()) : chosenNoteRow->y();

	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (i != chosenNoteRowIndex) {
			const int32_t visual = chosenNoteRowYVisual - chosenNoteRowIndex + i;
			thisNoteRow->setY(in_scale_mode() ? key.note_at(visual) : visual);
		}
	}
}

namespace {
/// Whether any clip of @p clip's kit other than @p clip has a NoteRow for @p drum.
bool drumIsUsedByAnotherClipOf(Song* song, InstrumentClip* clip, Drum* drum) {
	const auto uses = [&](Clip* other) {
		return other != clip && other->output == clip->output
		       && static_cast<InstrumentClip*>(other)->getNoteRowForDrum(drum) != nullptr;
	};
	for (Clip* other : AllClips::everywhere(song)) {
		if (uses(other)) {
			return true;
		}
	}
	for (Clip* other : deluge::channel::pending_made_clips(*song)) {
		if (uses(other)) {
			return true; // a take the render made since the last commit
		}
	}
	return false;
}
} // namespace

// Returns whether whole Clip should be deleted
bool InstrumentClip::deleteSoundsWhichWontSound(Song* song) {

	if (output->type == OutputType::KIT) {
		Kit* kit = (Kit*)output;

		bool clipIsActive = song->isClipActive(this);

		for (int32_t i = 0; i < std::ssize(noteRows);) {
			NoteRow* noteRow = &noteRows[i];

			// If the NoteRow isn't gonna make any more sound...
			if ((!clipIsActive || noteRow->muted() || noteRow->hasNoNotes())
			    // ...and it doesn't have a currently still-rendering Drum Sound
			    && (!noteRow->drum || noteRow->drum->type != DrumType::SOUND
			        || ((SoundDrum*)noteRow->drum)->skippingRendering)
			    && (!noteRow->drum || noteRow->drum->type != DrumType::SOUND || !noteRow->drum->id()
			        || !deluge::project::edit_keep_alive().keeps_drum(*noteRow->drum->id()))) {

				// OI!! Don't nest any of those conditions inside other if statements. We need the "else" below to take
				// effect. Thanks

				// We'd ultimately love to just delete the Drum. But beware that multiple NoteRows in different Clips
				// may have the same Drum, so it is deleted only from the active Clip, and only when no other Clip of
				// this Kit has a NoteRow for it: other Clips of the Kit can survive Song::deleteSoundsWhichWontSound()
				// (the one the view's knobs are on, for one).
				if (clipIsActive && noteRow->drum && !drumIsUsedByAnotherClipOf(song, this, noteRow->drum)) {

					// This check is ALPHA_OR_BETA_VERSION-only, so it compiles out on a release build: a drum with
					// genuinely active voices could still reach the SoundDrum branch below on release. What actually
					// guards that build is AudioEngine::retire()'s let-go, which kills a drum's voices
					// unconditionally before it is ever destroyed.
					if constexpr (ALPHA_OR_BETA_VERSION) {
						deluge::contract::check(!(noteRow->drum->type == DrumType::SOUND
						                          && static_cast<SoundDrum*>(noteRow->drum)->hasActiveVoices()),
						                        "E176"_f);
					}

					Drum* drum = noteRow->drum;

					if (drum->type == DrumType::SOUND) {
						auto* soundDrum = static_cast<SoundDrum*>(drum);
						// We're about to delete this NoteRow, so there is no note to stop -- and no killAllVoices
						// either: the render only ever reaches a drum in the kit's renderingDrums, so take
						// it out before removing it, as the clip view's drum deletion and
						// PresetLoadSession::swapKitRow do. Its voices are ended by the render when it lets go
						// of the retired drum, below.
						kit->renderingDrums.remove(soundDrum);
						kit->removeDrum(soundDrum);
						// Out of the kit for good: the render's let-go of the drum must not write back into the
						// kit's renderingDrums, which may be freed by then (SoundDrum::setSkippingRendering
						// skips a null kit). Erase again first: a sequencer note-on between the first erase and here
						// re-inserts the drum, and after this nothing can name it.
						kit->renderingDrums.remove(soundDrum);
						soundDrum->kit = nullptr;
						AudioEngine::retire(soundDrum);
					}
					else {
						// MIDI and gate drums have no voices and are never in renderingDrums, but the published
						// track table may still name one: it leaves through the retire list too.
						kit->removeDrum(drum);
						drum->kit = nullptr;
						AudioEngine::retire(drum);
					}
				}

				unbindNoteRowStructure(noteRows[i]);
				noteRows.deleteNoteRowAtIndex(i);
			}
			else {
				i++;
			}
		}

		return false;
	}

	// For MelodicInstruments, we can delete the Clip (which we know is active on the Instrument) if the Clip is
	// inactive in the Song and the Instrument isn't still rendering anything
	else {
		return Clip::deleteSoundsWhichWontSound(song);
	}
}

// Will cause serious problems if the NoteRow doesn't exist in here
void InstrumentClip::deleteNoteRow(ModelStackWithTimelineCounter* modelStack, int32_t noteRowIndex) {

	NoteRow* noteRow = &noteRows[noteRowIndex];

	ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(getNoteRowId(noteRow, noteRowIndex), noteRow);

	{
		const AudioExcludedSection section; // the render may be playing the row's player: its stop writes it
		player_.stop_row(*modelStackWithNoteRow, *noteRow);
		player_.drop_row_sets(*noteRow); // the render plays nothing of the sets parked below, until its take
		noteRow->setDrum(nullptr, (Kit*)output, modelStackWithNoteRow);
	}

	unbindNoteRowStructure(noteRows[noteRowIndex]);
	noteRows.deleteNoteRowAtIndex(noteRowIndex);
	if (output != nullptr && output->type == OutputType::KIT) {
		static_cast<Kit*>(output)->rederive_arp_after_rows(*this); // a held note of the row's ends
	}
}

void InstrumentClip::stopAllNotesForMIDIOrCV(ModelStackWithTimelineCounter* modelStack) {

	// This didn't use to be here but seems a good idea. Call this so that any drone notes will restart next loop
	// around. Also, not all synths necessarily support the all-notes-off message, which the further below sends.
	stopAllNotesPlaying(modelStack);

	// And then we still need this but in case any notes have been sent out via audition, or I guess being echoed thru

	// CV - easy
	if (output->type == OutputType::CV) {
		cvEngine.sendNote(false, ((CVInstrument*)output)->getChannel());
	}

	// MIDI - hard
	else if (output->type == OutputType::MIDI_OUT) {
		((MIDIInstrument*)output)->allNotesOff();
	}
}

int16_t InstrumentClip::getTopYNote() {
	if (noteRows.empty()) {
		return 64;
	}
	return noteRows[std::ssize(noteRows) - 1].y();
}

int16_t InstrumentClip::getBottomYNote() {
	if (noteRows.empty()) {
		return 64;
	}
	return noteRows[0].y();
}

uint32_t InstrumentClip::getWrapEditLevel() {
	return wrapEditing ? wrapEditLevel : kMaxSequenceLength; // Used to return the Clip length in this case, but that
	                                                         // causes problems now that NoteRows may be longer.
}

bool InstrumentClip::hasSameInstrument(InstrumentClip* otherClip) {
	return (output == otherClip->output);
}

bool InstrumentClip::isScaleModeClip() {
	return (in_scale_mode() && output->type != OutputType::KIT);
}

// TODO: this should be a virtual function in Instrument
// modelStack could contain a NULL noteRow if there isn't one - e.g. in a Synth Clip
bool InstrumentClip::allowNoteTails(ModelStackWithNoteRow* modelStack) {
	if (output->type == OutputType::MIDI_OUT || output->type == OutputType::CV) {
		return true;
	}

	if (output->type == OutputType::SYNTH) {
		ModelStackWithSoundFlags* modelStackWithSoundFlags =
		    modelStack->addOtherTwoThings((SoundInstrument*)output, &paramManager)->addSoundFlags();
		return ((SoundInstrument*)output)->allowNoteTails(modelStackWithSoundFlags);
	}

	// Or if kit...
	NoteRow* noteRow = modelStack->getNoteRowAllowNull();
	if (modelStack->isKitSlot()) {
		return player_.slot_allows_note_tails(*modelStack); // a row the render plays as published
	}
	if (!noteRow || !noteRow->drum) {
		return true;
	}
	ModelStackWithSoundFlags* modelStackWithSoundFlags =
	    modelStack->addOtherTwoThings(deluge::model::owner_of(*noteRow->drum), &noteRow->params())->addSoundFlags();
	return noteRow->drum->allowNoteTails(
	    modelStackWithSoundFlags); // Needs to survive a NULL noteRow, even if this generally wouldn't happen (it might
		                           // if auditioning a Drum via MIDI or arranger audition pad which doesn't have one)
}

// What does this do exactly, again?
void InstrumentClip::ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(ModelStackWithTimelineCounter* modelStack,
                                                                            Sound* sound) {
	if (output) {
		if (output->type == OutputType::SYNTH) {
			if ((SoundInstrument*)output == sound) {

				ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
				    modelStack->addOtherTwoThingsButNoNoteRow(sound, &paramManager);

				sound->ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(modelStackWithThreeMainThings);
			}
		}
		else { // KIT

			SoundDrum* soundDrum = (SoundDrum*)sound;
			for (int32_t i = 0; i < std::ssize(noteRows); i++) {
				NoteRow* thisNoteRow = &noteRows[i];
				if (thisNoteRow->drum == soundDrum) {

					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    modelStack->addNoteRow(i, thisNoteRow)->addOtherTwoThings(sound, &thisNoteRow->params());

					sound->ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(modelStackWithThreeMainThings);
				}
			}
		}
	}
}

// For the purpose of deciding a region length for parameter automation manual editing
int32_t InstrumentClip::getDistanceToNextNote(const Note* givenNote, ModelStackWithNoteRow* modelStack) {

	int32_t distance;

	// If non-affect-entire Kit, only think about one NoteRow
	if (output->type == OutputType::KIT && !affectEntire) {
		distance = modelStack->getNoteRow()->getDistanceToNextNote(givenNote->pos, modelStack);
	}

	// Otherwise, take all NoteRows into account
	else {
		distance = 2147483647;

		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* thisNoteRow = &noteRows[i];
			int32_t earliestThisRow = thisNoteRow->getDistanceToNextNote(givenNote->pos, modelStack);
			distance = std::min(earliestThisRow, distance);
		}
	}

	return std::max(distance, givenNote->length);
}

// Make sure noteRow not NULL before you call!
std::optional<deluge::project::NoteRowId> InstrumentClip::row_id_at(int32_t stack_id) {
	if (output != nullptr && output->type == OutputType::KIT) {
		return stack_id >= 0 && stack_id < std::ssize(noteRows) ? noteRows[stack_id].row_id() : std::nullopt;
	}
	for (const NoteRow& row : noteRows) {
		if (row.y() == stack_id) {
			return row.row_id();
		}
	}
	return std::nullopt;
}

NoteRow* InstrumentClip::find_row(deluge::project::NoteRowId row_id, int32_t* place) {
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		if (noteRows[i].row_id() == row_id) {
			if (place != nullptr) {
				*place = i;
			}
			return &noteRows[i];
		}
	}
	return nullptr;
}

int32_t InstrumentClip::getNoteRowId(NoteRow* noteRow, int32_t noteRowIndex) {
	deluge::contract::check(noteRow, "E380"_f);
	if (output->type == OutputType::KIT) {
		return noteRowIndex;
	}
	else {
		return noteRow->heard_y();
	}
}

NoteRow* InstrumentClip::getNoteRowFromId(int32_t id) {
	if (output->type == OutputType::KIT) {
		deluge::contract::check(!(id < 0 || id >= std::ssize(noteRows)), "E177"_f);
		return &noteRows[id];
	}

	else {
		NoteRow* noteRow = getNoteRowForYNote(id);

		// Might need to create, possibly if scale/mode changed
		if (!noteRow) {
			noteRow = noteRows.insertNoteRowAtY(id);
			if (noteRow) {
				bindNoteRowStructure(*noteRow);
				colour_new_row(*noteRow, *currentSong);
			}
		}
		return noteRow;
	}
}

bool InstrumentClip::shiftHorizontally(ModelStackWithTimelineCounter* modelStack, int32_t amount,
                                       bool shiftSequenceAndMPE) {
	// Its lanes, MPE included, are the caller's: the rows' notes move here, and the automation is read again
	if (shiftSequenceAndMPE) {
		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* thisNoteRow = &noteRows[i];
			int32_t noteRowId = getNoteRowId(thisNoteRow, i);
			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, thisNoteRow);
			thisNoteRow->shiftHorizontally(amount, modelStackWithNoteRow, true);
		}
	}

	if (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(this)) {
		deluge::playback::MoveSection section{"InstrumentClip::shiftHorizontally"};
		expectEvent();
		reGetParameterAutomation(modelStack); // Re-gets all NoteRow-level param automation too
	}
	return true;
}

void InstrumentClip::shiftOnlyOneNoteRowHorizontally(ModelStackWithNoteRow* modelStack, int32_t shiftAmount,
                                                     bool shiftSequenceAndMPE) {
	NoteRow* noteRow = modelStack->getNoteRow();

	noteRow->shiftHorizontally(shiftAmount, modelStack, shiftSequenceAndMPE);

	if (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(this)) {
		deluge::playback::MoveSection section{"InstrumentClip::shiftOnlyOneNoteRowHorizontally"};
		expectEvent();

		if (noteRow->params().mightContainAutomation()) {
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow();
			noteRow->params().setPlayPos(getLivePos(), modelStackWithThreeMainThings,
			                             modelStackWithThreeMainThings->isCurrentlyPlayingReversed());
		}
	}
}

void InstrumentClip::sendMIDIPGM() {
	MIDIInstrument* midiInstrument = (MIDIInstrument*)output;

	int32_t outputFilter = midiInstrument->getChannel();
	int32_t masterChannel = midiInstrument->getOutputMasterChannel();

	// Send MIDI PGM if there is one...
	if (midiBank != 128) {
		midiEngine.sendBank(midiInstrument, masterChannel, midiBank, outputFilter);
	}
	if (midiSub != 128) {
		midiEngine.sendSubBank(midiInstrument, masterChannel, midiSub, outputFilter);
	}
	if (midiPGM != 128) {
		midiEngine.sendPGMChange(midiInstrument, masterChannel, midiPGM, outputFilter);
	}
}

void InstrumentClip::clear(Action* action, ModelStackWithTimelineCounter* modelStack, bool clearAutomation,
                           bool clearSequenceAndMPE) {
	// this clears automations when "affectEntire" is enabled
	Clip::clear(action, modelStack, clearAutomation, clearSequenceAndMPE);

	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		ModelStackWithNoteRow* modelStackWithNoteRow =
		    modelStack->addNoteRow(getNoteRowId(thisNoteRow, i), thisNoteRow);
		thisNoteRow->clear(modelStackWithNoteRow, clearAutomation, clearSequenceAndMPE);
	}

	// Paul: Note rows were lingering, delete them immediately instead of relying they get deleted along the way
	// Mark: BayMud immediately had 2 crashes related to missing note rows - E105 and E177
	// noteRows.deleteNoteRowAtIndex(0, std::ssize(noteRows));
}

bool InstrumentClip::doesProbabilityExist(int32_t apartFromPos, int32_t probability, int32_t secondProbability) {

	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (thisNoteRow->doesProbabilityExist(apartFromPos, probability, secondProbability)) {
			return true;
		}
	}
	return false;
}

void InstrumentClip::clearArea(ModelStackWithTimelineCounter* modelStack, int32_t startPos, int32_t endPos) {
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];

		int32_t noteRowId = getNoteRowId(thisNoteRow, i);
		ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, thisNoteRow);

		thisNoteRow->clearArea(startPos, endPos - startPos, modelStackWithNoteRow, loopLength()); // No cross-screen
	}
}

ScaleType InstrumentClip::getScaleType() {

	if (output->type == OutputType::KIT) {
		return ScaleType::KIT;
	}
	else {
		if (in_scale_mode()) {
			return ScaleType::SCALE;
		}
		else {
			return ScaleType::CHROMATIC;
		}
	}
}

void InstrumentClip::backupPresetSlot() {
	const size_t outputTypeAsIdx = static_cast<size_t>(output->type);
	switch (output->type) {
	case OutputType::MIDI_OUT:
		backedUpInstrumentSubSlot[outputTypeAsIdx] = ((MIDIInstrument*)output)->channelSuffix;
		// No break

	case OutputType::CV:
		backedUpInstrumentSlot[outputTypeAsIdx] = ((NonAudioInstrument*)output)->getChannel();
		break;

	case OutputType::SYNTH:
	case OutputType::KIT:
		backedUpInstrumentName[outputTypeAsIdx] = output->name.c_str();
		backedUpInstrumentDirPath[outputTypeAsIdx] = ((Instrument*)output)->dirPath.c_str();
		break;

	default:
		__builtin_unreachable();
	}
}

void InstrumentClip::deleteOldDrumNames() {
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		thisNoteRow->deleteOldDrumNames();
	}
}

void InstrumentClip::ensureScrollWithinKitBounds() {
	if (yScroll < 1 - kDisplayHeight) {
		yScroll = 1 - kDisplayHeight;
	}
	else {
		int32_t maxYScroll = getNumNoteRows() - 1;
		if (yScroll > maxYScroll) {
			yScroll = maxYScroll;
		}
	}
}

// Make sure not a Kit before calling this
bool InstrumentClip::isScrollWithinRange(int32_t scrollAmount, int32_t newYNote) {

	if (output->type == OutputType::SYNTH) {

		if (scrollAmount >= 0) {
			int32_t transposedNewYNote = newYNote + ((SoundInstrument*)output)->getMinOscTranspose();
			if (transposedNewYNote > 127 && newYNote > getTopYNote()) {
				return false;
			}
		}

		if (scrollAmount <= 0) {
			int32_t transposedNewYNote = newYNote + ((SoundInstrument*)output)->getMaxOscTranspose(this);
			if (transposedNewYNote < 0 && newYNote < getBottomYNote()) {
				return false;
			}
		}
	}

	else if (output->type == OutputType::CV) {
		// getChannel() is 2 in "both" mode, which isn't a CV channel; pitch is on getPitchChannel()
		int32_t newVoltage = cvEngine.calculateVoltage(newYNote, ((CVInstrument*)output)->getPitchChannel());
		if (scrollAmount >= 0) {
			if (newVoltage >= 65536 && newYNote > getTopYNote()) {
				return false;
			}
		}
		if (scrollAmount <= 0) {
			if (newVoltage < 0 && newYNote < getBottomYNote()) {
				return false;
			}
		}
	}

	else { // OutputType::MIDI_OUT
		if (scrollAmount >= 0) {
			if (newYNote > 127 && newYNote > getTopYNote()) {
				return false;
			}
		}
		if (scrollAmount <= 0) {
			if (newYNote < 0 && newYNote < getBottomYNote()) {
				return false;
			}
		}
	}
	return true;
}

bool InstrumentClip::isEmpty() {
	// does this clip have notes?
	return !containsAnyNotes();
}

bool InstrumentClip::refusedForNotes(InstrumentClip* clip, Output* output) {
	if ((clip != nullptr && !clip->isEmpty()) || (output != nullptr && !output->isEmpty())) {
		deluge::base::notify::notice(deluge::base::notify::Message::ClipNotEmpty);
		return true;
	}
	return false;
}

bool InstrumentClip::containsAnyNotes() {
	// On the render (a launch beginning a recording asks it there) the rows as it plays them, off it the model's
	return player_.plays_any_notes();
}

int32_t InstrumentClip::getYNoteFromYDisplay(int32_t yDisplay, Song* song) {
	return getYNoteFromYVisual(yDisplay + yScroll, song);
}

// Called when the user presses one of the instrument-type buttons (synth/kit/MIDI/CV). This function takes care of
// deciding what Instrument / preset to switch to.
Instrument* InstrumentClip::changeOutputType(ModelStackWithTimelineCounter* modelStack, OutputType newOutputType,
                                             bool from_song_view, const deluge::edits::StepOpening* opening) {
	OutputType oldOutputType = output->type;

	if (oldOutputType == newOutputType) {
		return nullptr;
	}

	Availability availabilityRequirement;
	bool canReplaceWholeInstrument =
	    modelStack->song->shouldOldOutputBeReplaced(this, from_song_view, &availabilityRequirement);

	modelStack->song->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E061", "H061");

	backupPresetSlot();

	// Retrieve backed up slot numbers
	const size_t newOutputTypeAsIdx = static_cast<size_t>(newOutputType);
	int16_t newSlot = backedUpInstrumentSlot[newOutputTypeAsIdx];
	int8_t newSubSlot = backedUpInstrumentSubSlot[newOutputTypeAsIdx];

	Instrument* newInstrument = nullptr;

	bool instrumentAlreadyInSong = false;

	// MIDI / CV
	if (newOutputType == OutputType::MIDI_OUT || newOutputType == OutputType::CV) {
		newInstrument = modelStack->song->getNonAudioInstrumentToSwitchTo(
		    newOutputType, availabilityRequirement, newSlot, newSubSlot, &instrumentAlreadyInSong);
		if (!newInstrument) {
			return nullptr;
		}
	}

	// Synth / Kit: acquired by InstrumentLoad, see beginChangeOutputType() and applyChangeOutputType().
	else {
		return nullptr;
	}

	return finishChangeOutputType(modelStack, newOutputType, newInstrument, instrumentAlreadyInSong,
	                              canReplaceWholeInstrument, opening != nullptr ? *opening : deluge::edits::kTrackStep);
}

bool InstrumentClip::beginChangeOutputType(ModelStackWithTimelineCounter* modelStack, OutputType newOutputType,
                                           bool from_song_view, deluge::storage::AcquireWalkSpec* walk) {
	if (output->type == newOutputType) {
		return false;
	}

	Availability availabilityRequirement;
	(void)modelStack->song->shouldOldOutputBeReplaced(this, from_song_view, &availabilityRequirement);

	modelStack->song->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E061", "H061");

	backupPresetSlot();

	const size_t newOutputTypeAsIdx = static_cast<size_t>(newOutputType);
	*walk = {.walk = deluge::storage::AcquireWalk::Confirm,
	         .outputType = newOutputType,
	         .availability = availabilityRequirement,
	         .dirPath = backedUpInstrumentDirPath[newOutputTypeAsIdx],
	         .name = backedUpInstrumentName[newOutputTypeAsIdx]};
	if (walk->dirPath.empty()) {
		walk->dirPath = getInstrumentFolder(newOutputType);
	}
	return true;
}

Instrument* InstrumentClip::applyChangeOutputType(ModelStackWithTimelineCounter* modelStack, OutputType newOutputType,
                                                  bool from_song_view, const deluge::storage::AcquireResult& acquired) {
	if (acquired.error != Error::NONE) {
		deluge::base::notify::notice(acquired.error);
		return nullptr;
	}
	bool canReplaceWholeInstrument = modelStack->song->shouldOldOutputBeReplaced(this, from_song_view);
	if (acquired.wasHibernating) {
		modelStack->song->removeInstrumentFromHibernationList(acquired.instrument);
	}
	return finishChangeOutputType(modelStack, newOutputType, acquired.instrument, acquired.alreadyInSong,
	                              canReplaceWholeInstrument, deluge::edits::kTrackStep);
}

Instrument* InstrumentClip::finishChangeOutputType(ModelStackWithTimelineCounter* modelStack, OutputType newOutputType,
                                                   Instrument* newInstrument, bool instrumentAlreadyInSong,
                                                   bool canReplaceWholeInstrument,
                                                   const deluge::edits::StepOpening& opening) {
	Song& song = *modelStack->song;
	deluge::edits::Context ctx{song, song.project};
	// A kit on either side swaps this clip for a copy in its place: from the swap on, only the copy is touched
	const std::optional<deluge::edits::ClipPlace> place = deluge::edits::place_of(song, *this);
	// A kit comes with no row selected: chosen before the swap, so the step holds the kit's record as it leaves it (a
	// selection is a write no step holds, which would leave the step's record refused)
	if (newOutputType == OutputType::KIT && static_cast<Kit*>(newInstrument)->selected_drum() != nullptr) {
		static_cast<Kit*>(newInstrument)->select_drum(nullptr);
	}
	const Error error =
	    canReplaceWholeInstrument && !instrumentAlreadyInSong
	        ? deluge::edits::replace_track(ctx, *static_cast<Instrument*>(output), *newInstrument, opening)
	        : deluge::edits::move_clip_to_output(ctx, *this, *newInstrument, opening);
	auto* const clip = static_cast<InstrumentClip*>(deluge::edits::clip_at(song, place));
	if (error != Error::NONE || clip == nullptr) {
		deluge::outcome::failed(error != Error::NONE ? error : Error::BUG, deluge::outcome::Where::OutputSwap);
		deluge::outcome::follow_up(deluge::base::notify::FollowUp::ClearWorking);
		return nullptr;
	}
	modelStack->setTimelineCounter(clip); // the copy, when a kit swap made one

	// Turning into Kit
	if (newOutputType == OutputType::KIT) {
		// Make sure we're not scrolled too far up (this has to happen amongst this code down here - NoteRows are
		// deleted in the functions called above)
		int32_t maxScroll = (int32_t)clip->getNumNoteRows() - kDisplayHeight;
		maxScroll = std::max(0_i32, maxScroll);
		clip->yScroll = std::min(clip->yScroll, maxScroll);
	}

	clip->outputChanged(modelStack, newInstrument);
	song.ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E062", "H062");

	deluge::outcome::follow_up(deluge::base::notify::FollowUp::ClearWorking);

	return newInstrument;
}

void InstrumentClip::getSuggestedParamManager(Clip* newClip, ParamManagerForTimeline** suggestedParamManager,
                                              Sound* sound) {
	if (&paramManager == *suggestedParamManager) {
		Clip::getSuggestedParamManager(newClip, suggestedParamManager, sound);
	}
	else {
		InstrumentClip* newInstrumentClip = (InstrumentClip*)newClip;
		for (int32_t i = 0; i < std::ssize(newInstrumentClip->noteRows); i++) {
			NoteRow* noteRow = &newInstrumentClip->noteRows[i];
			if (noteRow->drum && noteRow->drum->type == DrumType::SOUND && (SoundDrum*)noteRow->drum == sound) {
				*suggestedParamManager = &noteRow->params();
				break;
			}
		}
	}
}

ParamManagerForTimeline* InstrumentClip::getCurrentParamManager() {
	ParamManagerForTimeline* currentParamManager = nullptr;

	if (output->type == OutputType::KIT && !affectEntire) {
		Drum* selectedDrum = ((Kit*)output)->selected_drum();

		// If a SoundDrum is selected...
		if (selectedDrum) {
			if (selectedDrum->type == DrumType::SOUND) {
				NoteRow* noteRow = getNoteRowForDrum(selectedDrum);
				if (noteRow != nullptr) {
					currentParamManager = &noteRow->params();
				}
			}
		}
	}
	else {
		currentParamManager = &paramManager;
	}

	return currentParamManager;
}

void InstrumentClip::discard_loaded_row_links() {
	for (NoteRow& row : noteRows) {
		(void)row.take_loaded_drum_id();
		(void)row.take_loaded_gate_channel();
	}
}

void InstrumentClip::finishLinearRecording(ModelStackWithTimelineCounter* modelStack, Clip* nextPendingLoop,
                                           int32_t buttonLatencyForTempolessRecord) {

	notify_content_changed();

	InstrumentClip* newInstrumentClip = nullptr;
	if (nextPendingLoop) {
		newInstrumentClip = (InstrumentClip*)nextPendingLoop;
	}

	// The render writes no record of the finish: it notes which rows are still auditioned, and the drain trims the
	// take, moves a note quantized to its end into the next overdub and lengthens a held note to the end, in the take's
	// step (finish_take_notes()); the arrangement's takes, with no undo. A finish off the render lands at once.
	const int32_t length = loopLength();
	for (NoteRow& row : noteRows) {
		ignore_note_ons_before(*this, row, 0); // all notes should be recorded
		const bool held = static_cast<Instrument*>(output)->isNoteRowStillAuditioningAsLinearRecordingEnded(&row);
		row.mark_lengthen_at_finish(held);
		if (held && std::ssize(row.heard_notes()) == 1 && row.heard_notes()[0].pos < length) {
			Note lengthened = row.heard_notes()[0];
			lengthened.length = length - lengthened.pos;
			if (deluge::project::is_drone(lengthened, length)) {
				// A drone note: the sequencer sustains it, so auditioning and MIDI may stop
				const deluge::players::RowPlayHold hold; // the row's play state is the render's
				if (deluge::players::RowPlayer* player = deluge::players::row_player_to_write(*this, row)) {
					player->set_sounding(true);
				}
			}
		}
	}
	const bool arrangement = playbackHandler.recording == RecordingMode::ARRANGEMENT;
	if (!deluge::memory::onRenderTier()) {
		// A finish off the render (a tempoless take's, an arrangement take's ended by a stop) lands at once: a length
		// written next must meet it done. The arrangement's takes record no undo.
		deluge::channel::land_take_finish(
		    *modelStack->song, *this, newInstrumentClip,
		    arrangement ? nullptr : actionLogger.step_for(ActionType::RECORD, deluge::playback::current_pass()));
	}
	else if (arrangement) {
		deluge::channel::note_recording_change(
		    {.kind = deluge::channel::RecordingChange::Kind::TAKE_FINISHED, .clip = deluge::project::ClipId{id()}});
	}
	else {
		deluge::channel::note_recording_change(
		    {.kind = deluge::channel::RecordingChange::Kind::TAKE_FINISHED,
			 .clip = deluge::project::ClipId{id()},
			 .next_clip = newInstrumentClip != nullptr ? std::optional{deluge::project::ClipId{newInstrumentClip->id()}}
			                                           : std::nullopt});
	}

	// If we did create a new Clip, we want to leave currentlyRecordingLinearly true just a bit longer so that when
	// expectNoFurtherTicks() gets called as the new Clip begins playing, it knows not to switch our currently
	// sounding/auditioning notes off. Otherwise, since that won't be happening, we just want to ensure that recording
	// stops now.
	currentlyRecordingLinearly = newInstrumentClip;

	if (isUnfinishedAutoOverdub) {
		isUnfinishedAutoOverdub = false;
	}

	notify_content_changed(); // Notes might have been lengthened - we'd better render it.
}

void InstrumentClip::finish_take_notes(deluge::base::function_ref<void(const NoteRow&, const Note&)> moved_out) {
	const int32_t length = loopLength();
	for (NoteRow& row : noteRows) {
		const bool held = row.take_lengthen_at_finish();
		bool may_lengthen = true;
		// A note quantized forward lands at the end, before the take knew whether it would be cancelled: most likely
		// one, but any number may
		while (!row.notes().empty()) {
			const int32_t last = static_cast<int32_t>(std::ssize(row.notes())) - 1;
			const Note note = row.notes()[last];
			if (note.pos < length) {
				if (may_lengthen && held) {
					row.write_notes()[last].length = length - note.pos;
				}
				break;
			}
			may_lengthen = false;
			row.deleteNoteByIndex(last);
			moved_out(row, note);
		}
	}
}

Clip* InstrumentClip::cloneAsNewOverdub(ModelStackWithTimelineCounter* modelStack, OverDubType newOverdubNature) {

	// Allocate memory for Clip
	void* clipMemory = deluge::memory::alloc_fast(sizeof(InstrumentClip));
	if (!clipMemory) {
ramError:
		deluge::base::notify::notice(Error::INSUFFICIENT_RAM);
		return nullptr;
	}

	ParamManagerForTimeline newParamManager;

	Error error = newParamManager.cloneParamCollectionsFrom(&paramManager, false, true);
	if (error != Error::NONE) {
		delugeDealloc(clipMemory);
		deluge::base::notify::notice(error);
		return nullptr;
	}

	InstrumentClip* newInstrumentClip = new (clipMemory) InstrumentClip(*modelStack->song);
	newInstrumentClip->setInstrument((Instrument*)output, modelStack->song, &newParamManager);

	newInstrumentClip->setupForRecordingAsAutoOverdub(
	    this, modelStack->song,
	    newOverdubNature); // Hopefully fine - I've moved this to after setInstrument in March 2021, so we can override
		                   // the new affectEntire default value set there.

	alignas(ModelStackWithAutoParam) char modelStackMemoryNewClip[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStackNewClip =
	    setupModelStackWithTimelineCounter(modelStackMemoryNewClip, modelStack->song, newInstrumentClip);

	newInstrumentClip->setupAsNewKitClipIfNecessary(modelStackNewClip);

	// If Kit, copy NoteRow colours
	if (output->type == OutputType::KIT && std::ssize(noteRows) == std::ssize(newInstrumentClip->noteRows)) {
		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* oldNoteRow = &noteRows[i];
			NoteRow* newNoteRow = &newInstrumentClip->noteRows[i];

			newNoteRow->setColourOffset(oldNoteRow->colourOffset());
		}
	}

	return newInstrumentClip;
}

bool InstrumentClip::cloneOutput(ModelStackWithTimelineCounter* modelStack) {
	return false;
}

bool InstrumentClip::isAbandonedOverdub() {
	return (isUnfinishedAutoOverdub && !containsAnyNotes());
}

void InstrumentClip::quantizeLengthForArrangementRecording(ModelStackWithTimelineCounter* modelStack,
                                                           int32_t lengthSoFar, uint32_t timeRemainder,
                                                           int32_t suggestedLength, int32_t alternativeLongerLength) {

	if (alternativeLongerLength) {
		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* thisNoteRow = &noteRows[i];
			int32_t numNotes = std::ssize(thisNoteRow->write_notes());
			if (numNotes) {
				Note* lastNote = &thisNoteRow->write_notes()[numNotes - 1];
				if (lastNote->pos + lastNote->length > suggestedLength) {
					goto useAlternativeLength;
				}
			}
		}

		if (false) {
useAlternativeLength:
			suggestedLength = alternativeLongerLength;
		}
	}

	int32_t oldLength = loopLength();
	setLoopLength(suggestedLength);
	lengthChanged(modelStack, oldLength);
}

// Call this after setInstrument() / setAudioInstrument(). I forget exactly where setupPatching() fits into this
// picture... Arranger view calls that before this...
void InstrumentClip::setupAsNewKitClipIfNecessary(ModelStackWithTimelineCounter* modelStack) {
	if (output->type == OutputType::KIT) {
		((Kit*)output)->resetDrumTempValues();
		assignDrumsToNoteRows(modelStack);
		yScroll = 0;
	}
}

bool InstrumentClip::getCurrentlyRecordingLinearly() {
	return currentlyRecordingLinearly;
}

void InstrumentClip::abortRecording() {
	currentlyRecordingLinearly = false;
}

// ----- PlayPositionCounter implementation -------

ActiveModOwner InstrumentClip::getActiveModOwner(bool song_or_arranger_root) {
	if (output->type == OutputType::KIT && !affectEntire && !song_or_arranger_root) {
		// A kit without affect-entire: its selected sound row's, where the drum has a note row in this clip (it may
		// have been deleted); else nothing.
		Drum* selected = static_cast<Kit*>(output)->selected_drum();
		if (selected == nullptr || selected->type != DrumType::SOUND || getNoteRowForDrum(selected) == nullptr) {
			return {};
		}
		return {.timeline = this, .owner = deluge::model::owner_of(*selected)};
	}
	return Clip::getActiveModOwner(song_or_arranger_root);
}

void InstrumentClip::expectEvent() {
	player_.ticks_til_next_row_event() = 0;
	if (!deluge::memory::onRenderTier() && currentSong != nullptr) {
		currentSong->live.rows.expect(deluge::project::ClipId{id()}); // an edit's rows reach the render with its batch
	}
	Clip::expectEvent();
}

void InstrumentClip::instrumentBeenEdited() {
	((Instrument*)output)->beenEdited();
}

// May return NULL NoteRow - you must check for that.
ModelStackWithNoteRow* InstrumentClip::duplicateModelStackForClipBeingRecordedFrom(ModelStackWithNoteRow* modelStack,
                                                                                   char* otherModelStackMemory) {
	copyModelStack(otherModelStackMemory, modelStack, sizeof(ModelStackWithNoteRowId));
	ModelStackWithNoteRowId* otherModelStack = (ModelStackWithNoteRowId*)otherModelStackMemory;
	otherModelStack->setTimelineCounter(beingRecordedFromClip);
	ModelStackWithNoteRow* otherModelStackWithNoteRow = otherModelStack->automaticallyAddNoteRowFromId();
	return otherModelStackWithNoteRow;
}

extern int16_t zeroMPEValues[kNumExpressionDimensions];

void InstrumentClip::recordNoteOn(ModelStackWithNoteRow* modelStack, int32_t velocity, bool forcePos0,
                                  int16_t const* mpeValuesOrNull, int32_t fromMIDIChannel) {
	deluge::modulation::commitRecording(*modelStack->song); // the note's MPE values land after what was recorded

	NoteRow* noteRow = modelStack->getNoteRow();

	// Rounded position in sequencer ticks of the note-on event.
	int32_t quantizedPos = 0;

	bool reversed = modelStack->isCurrentlyPlayingReversed();
	int32_t effectiveLength = modelStack->getLoopLength();

	if (forcePos0) {
		ignore_note_ons_before(*this, *noteRow, 1);
	}
	else {
		uint32_t unquantizedPos = modelStack->getLivePos();

		bool quantizedLater = false;

		if (FlashStorage::recordQuantizeLevel) {
			// If triplets are currently enabled in the song
			uint32_t baseThing = modelStack->song->persistentView.tripletsOn ? 4 : 3;
			// Number of sequencer ticks we're quantizing to.
			//
			// If this is larger than 0x7fffffff we have significant problems down the line, so just cast here so we're
			// honest.
			auto quantizeInterval = static_cast<int32_t>(
			    baseThing << (8 + modelStack->song->getInputTickMagnitude() - FlashStorage::recordQuantizeLevel));
			auto offset = static_cast<int32_t>(unquantizedPos % quantizeInterval);
			quantizedPos = static_cast<int32_t>(unquantizedPos - static_cast<uint32_t>(offset));

			int32_t amountLaterThanMiddle = offset - (quantizeInterval / 2);
			if (reversed) {
				// Invert the sense of "amountLaterThanMiddle", and offset by 1 to account for the reversed sense of
				// time.
				amountLaterThanMiddle = 1 - amountLaterThanMiddle;
			}
			quantizedLater = (amountLaterThanMiddle >= 0);

			// If quantizing to the right...
			if (quantizedLater != reversed) {
				quantizedPos += static_cast<int32_t>(quantizeInterval);

				// If that's quantized it right to the end of the loop-length or maybe beyond...
				if (quantizedPos >= effectiveLength) {

					// If recording to arrangement, go and extend the Clip/NoteRow early, to create the place where
					// we'll put the Note.
					if (playbackHandler.recording == RecordingMode::ARRANGEMENT && isArrangementOnlyClip()) {

						Error error{Error::NONE};

						// If the NoteRow has independent *length* (not just independent play-pos), then it needs to be
						// treated individually.
						if (noteRow->loopLengthIfIndependent() != 0) {
							if (output->type == OutputType::KIT
							    && std::ssize(noteRows)
							           != std::ssize(static_cast<InstrumentClip*>(beingRecordedFromClip)->noteRows)) {
								error = Error::UNSPECIFIED;
							}

							else {
								alignas(ModelStackWithAutoParam) char otherModelStackMemory[MODEL_STACK_MAX_SIZE];
								ModelStackWithNoteRow* otherModelStackWithNoteRow =
								    duplicateModelStackForClipBeingRecordedFrom(modelStack, otherModelStackMemory);

								NoteRow* otherNoteRow = otherModelStackWithNoteRow->getNoteRowAllowNull();
								if (otherNoteRow != nullptr) { // It "should" always have it...

									int32_t whichRepeatThisIs =
									    noteRow->loopLengthIfIndependent() / otherNoteRow->loopLengthIfIndependent();
									// As at the row's own end, with the repeat's automation appended at once
									noteRow->appendNoteRow(modelStack, otherModelStackWithNoteRow,
									                       noteRow->loopLengthIfIndependent(), whichRepeatThisIs,
									                       otherNoteRow->loopLengthIfIndependent());
									noteRow->setLoopLengthIfIndependent(noteRow->loopLengthIfIndependent()
									                                    + otherNoteRow->loopLengthIfIndependent());
									deluge::modulation::countRowRepeat(*noteRow);
									deluge::modulation::catchUpArrangementTakes(*modelStack->song);
								}
							}
						}

						// Otherwise, just extend the whole Clip.
						else {
							alignas(ModelStackWithAutoParam) char thisModelStackMemory[MODEL_STACK_MAX_SIZE];
							copyModelStack(thisModelStackMemory, modelStack, sizeof(ModelStackWithTimelineCounter));
							ModelStackWithTimelineCounter* thisModelStack =
							    (ModelStackWithTimelineCounter*)thisModelStackMemory;

							alignas(ModelStackWithAutoParam) char otherModelStackMemory[MODEL_STACK_MAX_SIZE];
							ModelStackWithTimelineCounter* otherModelStack =
							    setupModelStackWithSong(otherModelStackMemory, modelStack->song)
							        ->addTimelineCounter(beingRecordedFromClip);

							// As at the loop end, with the repeat's automation appended at once: the model's
							// automation catches up to the clip's length before the note is placed in it
							error = appendClip(thisModelStack, otherModelStack);
							if (error == Error::NONE) {
								deluge::modulation::countRepeat(*this);
								deluge::modulation::catchUpArrangementTakes(*modelStack->song);
							}
						}

						if (error != Error::NONE) {
							goto doNormal;
						}
					}

					// If recording linearly...
					else if (getCurrentlyRecordingLinearly()) {
						// Don't do anything - let the note begin at or past (?) the Clip length
					}
					else {
doNormal: // Wrap it back to the start.
						quantizedPos = 0;
					}
				}
			}

			// If we're quantized later to a pingpong-point, we have to consider the play-direction to have changed.
			if (quantizedLater && !quantizedPos) {
				if (noteRow->getEffectiveSequenceDirectionMode(modelStack) == SequenceDirection::PINGPONG) {
					reversed = !reversed;
				}
			}
		}

		else {
			quantizedPos = unquantizedPos;
		}

		// If we quantized later, make sure that that note doesn't get played really soon when the play-pos reaches it
		if (quantizedLater || playbackHandler.ticksLeftInCountIn) {
			ignore_note_ons_before(*this, *noteRow, static_cast<uint32_t>(quantizedPos + 1));
			expectEvent();
		}
	}

	// The note, a frame of the take's: its pass's RECORD step holds the row's versions either side
	const int32_t distanceToNextNote = deluge::edits::record_note_on(*modelStack->song, *this, *noteRow, quantizedPos,
	                                                                 static_cast<uint8_t>(velocity), reversed);

	// If that didn't work, get out - but not in the special case for linear recording, discussed below.
	if (!distanceToNextNote && quantizedPos < effectiveLength) {
		return;
	}

	// If we're doing MPE, we'll want to place a node here at the Note's start, so it's got the correct stuff
	// to sound during its note-on when we play back.

	// If we've been supplied MPE values, we definitely want to record these.
	if (mpeValuesOrNull) {
		noteRow->params().ensureExpressionParamSetExists(); // If that fails, we'll return below.
	}

	// Or if we haven't been supplied MPE values, just check if this NoteRow already has MPE data, and only
	// if so, go and overwrite it here.
	else {
		mpeValuesOrNull = zeroMPEValues;
	}

	ParamCollectionSummary* mpeParamsSummary = noteRow->params().getExpressionParamSetSummary();
	ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;
	if (!mpeParams) {
		return;
	}

	int32_t posAtWhichClipWillCut = modelStack->getPosAtWhichPlaybackWillCut();

	ModelStackWithParamCollection* modelStackWithParamCollection =
	    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(mpeParams, mpeParamsSummary);
	// The note's values are written into the model's lanes, not the render's working copies: their take ends first
	deluge::modulation::endTake(*mpeParams);

	// The take's step holds the lanes the note's values land in
	std::optional<deluge::edits::LaneCapture> capture;
	if (Action* action = actionLogger.step_for(ActionType::RECORD, deluge::playback::current_pass())) {
		capture.emplace(*action, *modelStack->song);
	}
	for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
		AutoParam* param = &mpeParams->params[m];
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStackWithParamCollection->addAutoParam(m, param);

		if (capture) {
			capture->note(deluge::bridge::target_of(*modelStackWithAutoParam, std::nullopt));
		}

		int32_t value = (int32_t)mpeValuesOrNull[m] << 16;

		// Special case for MPE - in this case where we're setting the value for the whole length, we still do want to
		// place one - just one - node at pos. It'll be for the start of a note.
		if (effectiveLength == distanceToNextNote) {
			param->deleteAutomation(modelStackWithAutoParam, false);

			// The node is placed inside the insert's section: the render never sees it at pos 0 with no value.
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
			Error error = deluge::error_of(mpeParams->docForParam(m)->write_nodes().insertAt(0));
			if (error == Error::NONE) {
				deluge::project::DocAutoParam& lane = *mpeParams->docForParam(m);
				deluge::project::RelativeParamNode& firstNode = lane.write_nodes()[0];
				firstNode.pos = quantizedPos;
				deluge::project::set_node_value(0, lane, firstNode, value); // an expression lane: baseline 0
				firstNode.set_interpolated(reversed);
			}
		}

		else if (reversed) {
doHomogenize:
			if constexpr (deluge::contract::kAudit) { // docForParam is out of line: evaluated even with audits off
				mpeParams->docForParam(m)->nodes().testSequentiality("E442");
			}

			param->homogenizeRegion(deluge::bridge::target_of(*modelStackWithAutoParam, std::nullopt), quantizedPos,
			                        distanceToNextNote, value, reversed, reversed, effectiveLength, reversed,
			                        posAtWhichClipWillCut);
		}

		else {

			// Special case for if linear recording, quantized later, right to end of effectiveLength.
			if (quantizedPos >= effectiveLength) {
				param->setNodeAtPos(mpeParams->frameOf(m), *mpeParams->docForParam(m), quantizedPos, value, false);
			}

			// Or, normal case
			else {
				goto doHomogenize;
			}
		}

		mpeParams->paramHasAutomationNow(mpeParamsSummary, m);
	}
}

void InstrumentClip::recordNoteOff(ModelStackWithNoteRow* modelStack, int32_t velocity) {

	if (!allowNoteTails(modelStack)) {
		return;
	}

	NoteRow& row = *modelStack->getNoteRow();
	const uint32_t off = getLivePos();
	// Just about to pass the recorded note itself, or nothing to end: not ended here. Read and cleared under separate
	// holds: the render only ever clears it, to the same 0
	if (off < deluge::players::row_ignore_note_ons_before(*this, row) || row.notes().empty()) {
		return;
	}
	if (const std::optional<RecordedNoteEnd> end = row.recorded_note_end(off, modelStack)) {
		deluge::edits::record_note_end(*modelStack->song, *this, row, *end, static_cast<uint8_t>(velocity));
	}
	ignore_note_ons_before(*this, row, 0);
	expectEvent();
}

// This function looks a bit weird... probably old... should it maybe instead call a function on the MelodicInstrument /
// Kit?
void InstrumentClip::yDisplayNoLongerAuditioning(int32_t yDisplay, Song* song) {
	if (output->type == OutputType::KIT) {
		int32_t noteRowIndex = yDisplay + yScroll;
		if (noteRowIndex >= 0 && noteRowIndex < std::ssize(noteRows)) {
			NoteRow* noteRow = &noteRows[noteRowIndex];
			if (noteRow->drum) {
				noteRow->drum->auditioned = false;
				noteRow->drum->lastMIDIChannelAuditioned = MIDI_CHANNEL_NONE; // So it won't record any more MPE
			}
		}
	}

	else {
		int32_t yNote = getYNoteFromYDisplay(yDisplay, song);
		static_cast<MelodicInstrument*>(output)->notesAuditioned.erase(yNote);
	}

	expectEvent();
}

int32_t InstrumentClip::getMaxLength() {
	int32_t maxLength = loopLength();

	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (thisNoteRow->loopLengthIfIndependent() > maxLength) {
			maxLength = thisNoteRow->loopLengthIfIndependent();
		}
	}

	return maxLength;
}

bool InstrumentClip::hasAnyPitchExpressionAutomationOnNoteRows() {
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		ExpressionParamSet* expressionParams = thisNoteRow->params().getExpressionParamSet();
		if (expressionParams && expressionParams->params[0].isAutomated(*expressionParams->docForParam(0))) {
			return true;
		}
	}
	return false;
}

void InstrumentClip::incrementPos(ModelStackWithTimelineCounter* modelStack, int32_t numTicks) {
	Clip::incrementPos(modelStack, numTicks);
	player_.advance_rows(numTicks);
}

/*
    for (int32_t i = 0; i < std::ssize(noteRows); i++) {
        NoteRow* thisNoteRow = &noteRows[i];
*/
