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
#include "io/midi/midi_device.h"
#include "io/midi/midi_engine.h"
#include "libdeluge/system.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/channel/instance_copy.h"
#include "model/channel/recording_changes.h"
#include "model/channel/take_repeats.h"
#include "model/clip/keyboard_columns_file.h"
#include "model/clip/note_regrouper.h"
#include "model/drum/drum_name.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/edit.h"
#include "model/edits/lane_capture.h"
#include "model/edits/record_note.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/edits/track_edits.h"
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
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/arp_param_set.h"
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
#include "project/main_keys.h"
#include "project/note.h"
#include "project/note_probability.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/schema/values_schema.h"
#include "project/topology/ids.h"
#include "storage/flash_storage.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"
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
#include <strings.h>

#include "model/drum/gate_drum.h" // IWYU pragma: keep — it makes GateDrums and passes them as Drum*; kit.h declares the class opaquely
#include "model/model_log.h"
#include "model/project_bridge/topology_bridge.h"
#include "playback/mode/playback_mode.h"
#include "playback/recording_pass.h"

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

/// A pending note-on its probability, iterance or fill turned down: its row sounds nothing.
void stop_pending_row(InstrumentClip& clip, const NoteRow& row) {
	if (deluge::players::RowPlayer* player = deluge::players::row_player_of(clip, row)) {
		player->set_sounding(false);
	}
}

/// @brief A note struck just before @p clip's take began, for @p row at the take's start: the drain adds it, in the
///        take's step (the render writes no record). A row no record holds yet (between its insert and its bind) is
///        named by @p y, its pitch or, in a kit, its index, and the drain adds the note unrecorded.
void note_early_note(InstrumentClip& clip, NoteRow& row, int16_t y, uint8_t velocity, bool still_active) {
	if (!still_active) {
		// The note sounded from its strike: the row ignores note-ons until tick 1, so the take's start does not play it
		// again
		if (deluge::players::RowPlayer* player = deluge::players::row_player_to_write(clip, row)) {
			player->set_ignore_note_ons_before(1);
		}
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
		setColourOffset(colourOffset() - song.project.scale.key.root);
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
			clipModes_->remove(id());
		}
	}
}

bool InstrumentClip::in_scale_mode() const {
	const deluge::project::DocClipMode* mode = clipModes_->find(id());
	return mode != nullptr && mode->in_scale_mode;
}

void InstrumentClip::set_in_scale_mode(bool on) {
	if (in_scale_mode() != on || clipModes_->find(id()) == nullptr) {
		clipModes_->write(id())->in_scale_mode = on;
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
				noteRow.paramManager.bindMainParamSetDomStores();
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

	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];

		// This function is "supposed" to call setPosForParamManagers() on this InstrumentClip, but instead, we'll do
		// our own thing here, so we only have to iterate through NoteRows once.
		if (thisNoteRow->paramManager.mightContainAutomation()) {
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    modelStack->addNoteRowAndExtraStuff(i, thisNoteRow);
			thisNoteRow->paramManager.setPlayPos(posForParamManagers, modelStackWithThreeMainThings,
			                                     modelStackWithThreeMainThings->isCurrentlyPlayingReversed());
		}

		// And now, some setting up for NoteRows with independent play-positions.
		if (thisNoteRow->hasIndependentPlayPos()) {

			ModelStackWithNoteRow* modelStackWithNoteRow =
			    modelStack->addNoteRow(getNoteRowId(thisNoteRow, i), thisNoteRow);
			int32_t effectiveLoopLength = modelStackWithNoteRow->getLoopLength();

			deluge::players::RowPlayer* player = deluge::players::row_player_to_write(*this, *thisNoteRow);
			if (player == nullptr) {
				continue; // a row with no player plays from nothing
			}

			// The below basically mirrors the code / logic in Clip::setPos()
			player->set_repeat_count(static_cast<int32_t>((uint32_t)newPos / (uint32_t)effectiveLoopLength));

			SequenceDirection effectiveSequenceDirectionMode =
			    thisNoteRow->getEffectiveSequenceDirectionMode(modelStackWithNoteRow);

			// Syncing pingponging with repeatCount is particularly important for when resuming after
			// recording a clone of this Clip from session to arranger.
			player->set_reversed(
			    effectiveSequenceDirectionMode == SequenceDirection::REVERSE
			    || (effectiveSequenceDirectionMode == SequenceDirection::PINGPONG && (player->repeat_count() & 1)));

			player->set_pos(newPos - player->repeat_count() * effectiveLoopLength);
			if (player->reversed()) {
				if (player->pos()) {
					player->set_pos(effectiveLoopLength - player->pos());
				}
				else {
					player->set_repeat_count(player->repeat_count() - 1);
				}
			}
		}
	}
	player_.observe();
}

Error InstrumentClip::beginLinearRecording(ModelStackWithTimelineCounter* modelStack, int32_t buttonPressLatency) {
	currentlyRecordingLinearly = true;

	if (output->type == OutputType::KIT) {
		Kit* kit = (Kit*)output;

		for (Drum* thisDrum : kit->drums()) {

			int32_t velocity = thisDrum->earlyNoteVelocity;

			if (velocity != 0) {
				thisDrum->earlyNoteVelocity = 0;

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
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (thisNoteRow->paramManager.mightContainAutomation()) {
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    modelStack->addNoteRowAndExtraStuff(i, thisNoteRow);
			thisNoteRow->paramManager.setPlayPos(pos, modelStackWithThreeMainThings,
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
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (thisNoteRow->paramManager.mightContainAutomation()) {
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    modelStack->addNoteRowAndExtraStuff(i, thisNoteRow);
			thisNoteRow->paramManager.setPlayPos(actualPos, modelStackWithThreeMainThings,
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

			clonedNoteRow->resumeOriginalNoteRowFromThisClone(modelStackWithNoteRowOriginal,
			                                                  modelStackWithNoteRowClone);
		}
	}

	else {
		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* clonedNoteRow = &noteRows[i];
			NoteRow* originalNoteRow = originalClip->getNoteRowForYNote(
			    clonedNoteRow->y()); // Might come back NULL cos it doesn't exist - that's ok

			ModelStackWithNoteRow* modelStackWithNoteRowClone =
			    modelStackClone->addNoteRow(clonedNoteRow->y(), clonedNoteRow);
			ModelStackWithNoteRow* modelStackWithNoteRowOriginal =
			    modelStackOriginal->addNoteRow(clonedNoteRow->y(), originalNoteRow); // May end up with NULL noteRow

			clonedNoteRow->resumeOriginalNoteRowFromThisClone(modelStackWithNoteRowOriginal,
			                                                  modelStackWithNoteRowClone);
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
		                       if (row.paramManager.containsAnyParamCollectionsIncludingExpression()
		                           && otherNoteRow->paramManager.containsAnyParamCollectionsIncludingExpression()) {
			                       visit(row.paramManager, otherNoteRow->paramManager,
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

	// We already incremented / decremented player_.rows_ticks_behind() and player_.ticks_til_next_row_event(), in the
	// call to incrementPos().

	if (player_.ticks_til_next_row_event() <= 0) {

		// Ok, time to do some ticks

		// We need to at least come back when the Clip wraps
		if (lastProcessedPos && currentlyPlayingReversed) {
			player_.ticks_til_next_row_event() = lastProcessedPos;
		}
		else {
			player_.ticks_til_next_row_event() = loopLength() - lastProcessedPos;
		}

		// see if it's starting or ending - might be needed for iterance
		bool ending = not currentPlaybackMode->willClipContinuePlayingAtEnd(modelStack);
		static PendingNoteOnList pendingNoteOnList; // Making this static, which it really should have always been,
		                                            // actually didn't help max stack usage at all somehow...
		pendingNoteOnList.count = 0;

		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* thisNoteRow = &noteRows[i];

			ModelStackWithNoteRow* modelStackWithNoteRow =
			    modelStack->addNoteRow(getNoteRowId(thisNoteRow, i), thisNoteRow);

			int32_t noteRowTicksTilNextEvent =
			    thisNoteRow->processCurrentPos(modelStackWithNoteRow, player_.rows_ticks_behind(), &pendingNoteOnList);
			if (noteRowTicksTilNextEvent < player_.ticks_til_next_row_event()) {
				player_.ticks_til_next_row_event() = noteRowTicksTilNextEvent;
			}
		}

		player_.rows_ticks_behind() = 0;

		// Count up how many of each probability there are
		uint8_t probabilityCount[deluge::project::kProbabilityValueCount];
		memset(probabilityCount, 0, sizeof(probabilityCount));

		// Check whether special case where all probability adds up to 100%
		int32_t probabilitySum = 0;

		bool doingSumTo100 = false;
		int32_t winningI;

		for (int32_t i = 0; i < pendingNoteOnList.count; i++) {

			// If we found a 100%, we know we're not doing sum-to-100
			if (pendingNoteOnList.pendingNoteOns[i].probability == deluge::project::kProbabilityValueCount) {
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

		doingSumTo100 = (probabilitySum == deluge::project::kProbabilityValueCount);

		if (doingSumTo100) {
			int32_t probabilityValueForSummers =
			    ((uint32_t)getRandom255() * deluge::project::kProbabilityValueCount) >> 8;

			int32_t probabilitySumSecondPass = 0;

			bool foundWinner = false;

			for (int32_t i = 0; i < pendingNoteOnList.count; i++) {

				// If any follow-previous-probability, skip this statistics-grabbing
				if (pendingNoteOnList.pendingNoteOns[i].probability & 128) {
					continue;
				}

				int32_t probability = pendingNoteOnList.pendingNoteOns[i].probability;

				probabilitySumSecondPass += probability;

				player_.probability_memory().pos[probability] = lastProcessedPos;

				if (!foundWinner && probabilitySumSecondPass > probabilityValueForSummers) {
					winningI = i;
					player_.probability_memory().last[probability] = true;

					foundWinner = true;
				}

				else {
					// Mark down this "loser"
					player_.probability_memory().last[probability] = false;
				}
			}
		}

skipDoingSumTo100:

		// Go through each pending note-on
		for (int32_t i = 0; i < pendingNoteOnList.count; i++) {

			bool conditionPassed;

			// If it's a 100%, which usually will be the case...
			if (pendingNoteOnList.pendingNoteOns[i].probability == deluge::project::kProbabilityValueCount) {
				conditionPassed = true;
			}

			// Otherwise...
			else [[unlikely]] {
				int32_t probability = pendingNoteOnList.pendingNoteOns[i].probability & 127;

				// If based on a previous probability...
				if (pendingNoteOnList.pendingNoteOns[i].probability & 128) {

					// Check that that previous probability value is still valid. It normally should be, unless the
					// user has changed the probability of that "previous" note
					if (player_.probability_memory().pos[probability] == -1
					    || player_.probability_memory().pos[probability] == lastProcessedPos) {
						goto doNewProbability;
					}

					conditionPassed = player_.probability_memory().last[probability];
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
							int32_t probabilityValue =
							    ((uint32_t)getRandom255() * deluge::project::kProbabilityValueCount) >> 8;
							conditionPassed = (probabilityValue < probability);

							player_.probability_memory().last[deluge::project::kProbabilityValueCount - probability] =
							    !conditionPassed;
							player_.probability_memory().pos[deluge::project::kProbabilityValueCount - probability] =
							    lastProcessedPos;

							player_.probability_memory().last[probability] = conditionPassed;
							player_.probability_memory().pos[probability] = lastProcessedPos;

							// Store the outcome, for any neighbouring notes
							probabilityCount[probability - 1] = conditionPassed ? 255 : 254;
						}
					}
				}
			}

			// if probably setting has resulted in a note on
			if (conditionPassed) [[likely]] {
				// now we check if we should skip note based on iteration condition
				Iterance iterance = pendingNoteOnList.pendingNoteOns[i].iterance;

				// If it's an iteration dependence...
				if (iterance != deluge::project::kIteranceOff) [[unlikely]] {
					ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(
					    pendingNoteOnList.pendingNoteOns[i].noteRowId, pendingNoteOnList.pendingNoteOns[i].noteRow);

					conditionPassed =
					    iterance.passes(static_cast<uint32_t>(modelStackWithNoteRow->getRepeatCount()), ending);
				}

				// lastly, if after checking iteration we still have a note on
				// we'll check if that note should be sounded based on fill state
				if (conditionPassed) {
					// check if it's a FILL note and SYNC_SCALING is *not* pressed
					if (pendingNoteOnList.pendingNoteOns[i].fill == std::to_underlying(deluge::project::FillMode::FILL)
					    && !currentSong->isFillModeActive()) {
						conditionPassed = false;
					}
					// check if it's a NOT FILL note and SYNC_SCALING is pressed
					else if (pendingNoteOnList.pendingNoteOns[i].fill
					             == std::to_underlying(deluge::project::FillMode::NOT_FILL)
					         && currentSong->isFillModeActive()) {
						conditionPassed = false;
					}
				}

				// probability, iterance and fill conditions have passed
				if (conditionPassed) {
					sendPendingNoteOn(modelStack, &pendingNoteOnList.pendingNoteOns[i]);
				}
				else {
					stop_pending_row(*this, *pendingNoteOnList.pendingNoteOns[i].noteRow);
				}
			}
			else {
				stop_pending_row(*this, *pendingNoteOnList.pendingNoteOns[i].noteRow);
			}
		}
		player_.observe(); // the rows moved on: the interaction tier reads where they stand now
	}

	if (player_.ticks_til_next_row_event() < playbackHandler.swungTicksTilNextEvent) {
		playbackHandler.swungTicksTilNextEvent = player_.ticks_til_next_row_event();
	}
}

void InstrumentClip::sendPendingNoteOn(ModelStackWithTimelineCounter* modelStack, PendingNoteOn* pendingNoteOn) {

	ModelStackWithNoteRow* modelStackWithNoteRow =
	    modelStack->addNoteRow(pendingNoteOn->noteRowId, pendingNoteOn->noteRow);

	int16_t mpeValues[kNumExpressionDimensions];
	pendingNoteOn->noteRow->getMPEValues(modelStackWithNoteRow, mpeValues);

	if (output->type == OutputType::KIT) {
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings = modelStackWithNoteRow->addOtherTwoThings(
		    deluge::model::owner_of(*pendingNoteOn->noteRow->drum), &pendingNoteOn->noteRow->paramManager);

		pendingNoteOn->noteRow->drum->kit->noteOnPreKitArp(modelStackWithThreeMainThings, pendingNoteOn->noteRow->drum,
		                                                   pendingNoteOn->velocity, mpeValues, MIDI_CHANNEL_NONE,
		                                                   pendingNoteOn->sampleSyncLength, pendingNoteOn->ticksLate);
	}
	else {
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStackWithNoteRow->addOtherTwoThings(deluge::model::owner_of(*output), &paramManager);
		((MelodicInstrument*)output)
		    ->sendNote(modelStackWithThreeMainThings, true, pendingNoteOn->noteRow->getNoteCode(), mpeValues,
			           MIDI_CHANNEL_NONE, pendingNoteOn->velocity, pendingNoteOn->sampleSyncLength,
			           pendingNoteOn->ticksLate);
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
		if (thisNoteRow->drum && thisNoteRow->paramManager.containsAnyMainParamCollections()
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
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (!thisNoteRow->muted()) {
			int32_t noteRowId = getNoteRowId(thisNoteRow, i);
			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, thisNoteRow);
			thisNoteRow->resumePlayback(modelStackWithNoteRow, mayMakeSound);
		}
	}
	player_.observe();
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
	// The rows' play state is the render's: a stop off it holds the render while it ends their notes
	const AudioExcludedSection held;
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		ModelStackWithNoteRow* modelStackWithNoteRow =
		    modelStack->addNoteRow(getNoteRowId(thisNoteRow, i), thisNoteRow);
		thisNoteRow->stopCurrentlyPlayingNote(modelStackWithNoteRow, actuallySoundChange);
	}
	player_.observe();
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
		model_->note_row_as_is({.clip = deluge::project::ClipId{id()}, .row = *row_id});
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
	nr.bindDocNoteRow(&d, model_);
	nr.sync_kit_row();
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
		model_->note_row_as_is({.clip = deluge::project::ClipId{id()}, .row = *record.row_id});
	}
	deluge::project::DocNoteRow& d = docClip_->note_rows.emplace_back(record);
	d.clip = deluge::project::ClipId{id()};
	nr.bindDocNoteRow(&d, model_);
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
	nr.bindDocNoteRow(nullptr);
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

bool InstrumentClip::nudgeNotesVertically(int32_t direction, VerticalNudgeType type,
                                          ModelStackWithTimelineCounter* modelStack,
                                          std::vector<DetachedRow>* detached) {
	// This method transposes every note row by up to an octave per call, currently
	// used by the "hold and turn vertical encoder" and "shift + hold and turn
	// vertical encoder" shortcuts. Returns false, changing nothing, if the clip holds no
	// notes, or if the transpose would push one out of the playable range.

	if (!direction) {
		// It's not clear if we ever get "zero" as direction of change, but let's
		// make sure we behave sensibly in that case as well.
		return false;
	}

	// A Kit's rows are drums rather than pitches, and isScrollWithinRange() below must
	// not be called for one.
	if (output->type == OutputType::KIT) {
		return false;
	}

	int32_t numRows = std::ssize(noteRows);
	if (!numRows) {
		return false;
	}

	const deluge::music::Key& key = modelStack->song->project.scale.key;
	int32_t numModeNotes = key.mode.count();

	int32_t change = direction > 0 ? 1 : -1;
	if (type == VerticalNudgeType::OCTAVE) {
		change *= isScaleModeClip() ? numModeNotes : 12;
	}

	// The semitone shift each note row will receive, indexed by the row's interval above
	// the key's root. Every entry moves in the same direction as `change`, but rows can
	// move by differing amounts, since scale degrees are unevenly spaced.
	std::array<int32_t, deluge::music::kStepsPerOctave> shiftForInterval;

	if (!isScaleModeClip() || std::abs(change) == numModeNotes) {
		// Non scale clip (semitone or octave jumps), or a scale clip moving a whole
		// octave: every row moves by the same fixed amount.
		shiftForInterval.fill(isScaleModeClip() ? deluge::music::octave_steps((change > 0) ? 1 : -1) : change);
	}
	else {
		// Scale clip changing less than an octave, transpose by scale note jumps
		for (uint8_t interval = 0; interval < deluge::music::kStepsPerOctave; interval++) {
			const std::optional<uint8_t> degree = key.mode.degree_of(interval);
			if (!degree) {
				continue; // accidentals follow their display anchor, below
			}
			int32_t newDegree = *degree + change;
			// A degree outside the scale's bounds wraps into the octave above or below.
			const auto octaves = static_cast<int32_t>(deluge::base::numeric::floor_div(newDegree, numModeNotes));
			const int32_t wrappedDegree = newDegree - (octaves * numModeNotes);
			shiftForInterval[interval] = key.mode.at(wrappedDegree) + deluge::music::octave_steps(octaves) - interval;
		}

		// Out-of-scale rows (accidentals) move by the same number of semitones as the in-scale row they are displayed
		// on, so they keep their place beside it.
		const deluge::music::western::SpelledKey spelled{key};
		for (int32_t interval = 0; interval < 12; interval++) {
			if (key.mode.contains(static_cast<int8_t>(interval))) {
				continue;
			}
			const int32_t anchorNote = spelled.display_anchor(key.root + interval);
			shiftForInterval[interval] = shiftForInterval[key.interval_of(anchorNote)];
		}
	}

	auto shiftFor = [&](NoteRow* noteRow) { return shiftForInterval[key.interval_of(noteRow->getNoteCode())]; };

	// Reject the whole transpose if it would push any note out of the playable range,
	// matching the limit that vertical scrolling enforces. We scan every row for the
	// resulting extreme note rather than assuming the top/bottom row stays the extreme,
	// because rows can shift by differing amounts.
	//
	// Only rows that actually hold notes get a vote, the same way the screen transpose
	// picks its rows. An empty row is just grid state with no note to push anywhere, and
	// songs written before this range check existed can carry empty rows far outside
	// 0-127 (transposing used to be unbounded), where they would otherwise veto every
	// transpose of the clip forever.
	bool anyNotesFound = false;
	int32_t extremeNewYNote = 0;
	for (int32_t i = 0; i < numRows; i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (thisNoteRow->hasNoNotes()) {
			continue;
		}
		// Marked notes move by their anchor's shift rather than their row's, so each note gets a vote
		auto vote = [&](int32_t newYNote) {
			if (!anyNotesFound || (change > 0 ? newYNote > extremeNewYNote : newYNote < extremeNewYNote)) {
				extremeNewYNote = newYNote;
				anyNotesFound = true;
			}
		};
		vote(thisNoteRow->y() + shiftFor(thisNoteRow));
		for (const Note& note : thisNoteRow->notes()) {
			if (!note.anchor.is_derived()) {
				// A marker names its anchor outright, whatever the key
				const int32_t anchor = thisNoteRow->y() + note.anchor.semitones_to_anchor();
				vote(thisNoteRow->y() + shiftForInterval[key.interval_of(anchor)]);
			}
		}
	}
	// Nothing to transpose, and moving the rows and the scroll in step would be invisible
	// anyway. Bail out rather than advance yScroll unbounded, as the empty-clip case above.
	if (!anyNotesFound) {
		return false;
	}
	if (!isScrollWithinRange(change, extremeNewYNote)) {
		return false;
	}

	// Make sure no notes sounding
	stopAllNotesPlaying(modelStack);

	// A scale clip nudged by scale degrees moves its notes one at a time, so the nudge stays reversible. Otherwise
	// every row moves by the fixed amount.
	const bool perNote = isScaleModeClip() && std::abs(change) != numModeNotes;
	if (detached != nullptr) {
		// Room for every row this may take out, before anything moves
		try {
			detached->reserve(detached->size() + noteRows.size());
		} catch (deluge::exception&) {
			return false;
		}
	}

	for (int32_t i = 0; i < std::ssize(noteRows);) {
		NoteRow* thisNoteRow = &noteRows[i];
		int32_t newYNote = thisNoteRow->y() + shiftFor(thisNoteRow);

		// An empty row carried off the end of the note code range can never hold a note
		// again, whatever the output type, so drop it rather than let it drift further
		// out. That's what drains the stale rows described above.
		if (thisNoteRow->hasNoNotes() && (newYNote < 0 || newYNote > kMaxMIDIValue)) {
			const std::optional<deluge::project::NoteRowId> id = thisNoteRow->row_id();
			NoteRow taken = detachNoteRowAtIndex(i);
			if (detached != nullptr) {
				detached->push_back(DetachedRow{.row = std::move(taken), .id = id}); // undo brings it back, as it was
			}
			continue;
		}

		if (!perNote) {
			thisNoteRow->setY(newYNote);
		}
		i++;
	}

	if (perNote) {
		// The nudge as a semitone shift per scale degree; the mode stays. Accidentals follow their anchor, and rows
		// landing on each other merge. Without room to plan it the rows stay where they were.
		deluge::music::ScaleChange nudge{key.mode, key.mode};
		for (int32_t degree = 0; degree < numModeNotes; degree++) {
			nudge.set_offset(static_cast<uint8_t>(degree), static_cast<int8_t>(shiftForInterval[key.mode.at(degree)]));
		}
		if (!NoteRegrouper{*this, modelStack}.regroup(nudge, deluge::music::AccidentalHandling::FollowAnchor, 0,
		                                              detached)) {
			return false;
		}
	}

	yScroll += change;
	return true;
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

// Returns error code in theory - but in reality we're screwed if we get to that stage.
// newParamManager is optional - normally it's not supplied, and will be searched for
Error InstrumentClip::changeInstrument(ModelStackWithTimelineCounter* modelStack, Instrument* newInstrument,
                                       ParamManagerForTimeline* newParamManager,
                                       InstrumentRemoval instrumentRemovalInstruction,
                                       InstrumentClip* favourClipForCloningParamManager, bool keepNoteRowsWithMIDIInput,
                                       bool giveMidiAssignmentsToNewInstrument) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // a clip changing instrument: the records follow it
	// If switching to Kit
	if (newInstrument->type == OutputType::KIT) {

		// ... from non-Kit
		if (output->type != OutputType::KIT) {

			// Makes sure all NoteRows onscreen are populated, and deletes any empty NoteRows not onscreen.
			prepareToEnterKitMode(modelStack->song);
		}
	}

	Instrument* oldInstrument = (Instrument*)output;
	int32_t oldYScroll = yScroll;

	// A kit's rows give their commands up to this clip's rows, and a kit's rows take what the clip's rows hold: the
	// song's table follows each row. A song's own read leaves that to the sweep once every id is final.
	const bool rowCommandsMove = !modelStack->song->isReadingFromFile()
	                             && (oldInstrument->type == OutputType::KIT || newInstrument->type == OutputType::KIT);
	std::optional<deluge::bridge::RowCommandMoves> rowMoves;
	if (rowCommandsMove) {
		rowMoves.emplace(*modelStack->song);
	}
	const std::vector<uint32_t> oldRows = deluge::bridge::rowIdsOf(oldInstrument);

	// No audio tick runs while the instrument is swapped under this clip. Once the render reads snapshots (M4, the
	// snapshot boundary) the swap publishes a new one, and this span can shrink or go.
	std::optional<AudioEngine::AudioTickHold> hold;
	hold.emplace();

	/* Further stuff to optimize in here:
	 * -- Delete surplus NoteRows in advance (must stop those Drums playing)
	 * -- Guess we could even search out the Drums with the names beforehand
	 * -- Allocate RAM beforehand
	 * -- Save ParamManagers to a quick list to properly back up later. And if we're deleting the Instrument, don't even
	 * end up doing that
	 */

	if (isActiveOnOutput() && playbackHandler.isEitherClockActive()) {
		expectNoFurtherTicks(modelStack->song); // Still necessary? Probably.
	}

	// A MIDI and a CV clip play one arp: its values cross a change between the two.
	const auto isNonAudio = [](OutputType type) { return type == OutputType::MIDI_OUT || type == OutputType::CV; };
	std::optional<deluge::note_devices::arp::params::Values> carriedArp;
	if (isNonAudio(oldInstrument->type) && isNonAudio(newInstrument->type)) {
		if (paramManager.getArpParamSet() != nullptr) {
			carriedArp =
			    deluge::players::ManagerReads{paramManager}.arp_values(); // what plays, the player's where bound
		}
	}

	// Also unassigns NoteRows and remembers Drum names.
	detachFromOutput(modelStack, true, (newInstrument->type == OutputType::KIT), false, keepNoteRowsWithMIDIInput,
	                 giveMidiAssignmentsToNewInstrument,
	                 false); // Keep channel expression on the Clip across output-type changes.
	// The kept expression set resolves into the old instrument's tree entry, which goes with that instrument.
	if (ExpressionParamSet* expression = paramManager.getExpressionParamSet()) {
		expression->ownExternalStore();
	}
	if (rowMoves && oldInstrument->type == OutputType::KIT) {
		deluge::bridge::recordMovedDrumCommands(*static_cast<Kit*>(oldInstrument), rowMoves->before(), {},
		                                        *modelStack->song);
	}

	Error error =
	    setInstrument(newInstrument, modelStack->song, newParamManager,
		              favourClipForCloningParamManager); // Tell it not to setup patching - this will happen back here
		                                                 // in changeInstrumentPreset() after all Drums matched up
	deluge::contract::check(error == Error::NONE, "E039"_f);
	if (carriedArp) {
		if (ArpParamSet* arp = paramManager.getArpParamSet()) {
			for (std::size_t i = 0; i < deluge::note_devices::arp::params::kParamCount; ++i) {
				arp->set_word(deluge::note_devices::arp::params::id_at(i), carriedArp->words[i]);
			}
		}
	}

	// If a synth...
	if (newInstrument->type == OutputType::SYNTH) {

		SoundInstrument* synth = (SoundInstrument*)newInstrument;

		// Guard against a null PatchCableSet. Can occur when converting a duplicated MIDI clip to
		// Synth (#4014) — the paramManager ends up without patch cables in that path.
		PatchCableSet* pcs = paramManager.getPatchCableSetAllowJibberish();
		if (pcs != nullptr) {
			pcs->grabVelocityToLevelFromMIDIInput(&synth->midiInput); // Should happen before setupPatching().
		}

		// Set up patching now. If a Kit, we do the drums individually below.
		synth->setupPatching(modelStack);
	}

	// If Clip (now) has a ParamManager (i.e. is not a CV Clip (wait, not anymore?)), set its pos now. Don't do it for
	// NoteRows yet - that happens as Drums are set, below
	if (playbackHandler.isEitherClockActive() && paramManager.mightContainAutomation()
	    && modelStack->song->isClipActive(this)) {
		deluge::playback::MoveSection section{"InstrumentClip::changeInstrument"};
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);
		paramManager.setPlayPos(getLivePos(), modelStackWithThreeMainThings, currentlyPlayingReversed);
	}

	// If newInstrument has no activeClip, we must set that right now before the audio routine is called - otherwise it
	// won't be able to find its ParamManager. This prevents a crash if we just navigated this Clip into this Instrument
	// and it already existed and had no Clips
	if (!newInstrument->getActiveClip()) {
		newInstrument->setActiveClip(modelStack, PgmChangeSend::NEVER);
	}

	// Can safely call audio routine again now
	hold.reset();
	AudioEngine::bypassCulling = true;

	// If now a Kit, match NoteRows back up to Drums
	if (newInstrument->type == OutputType::KIT) {

		Kit* kit = (Kit*)newInstrument;
		kit->resetDrumTempValues();

		// For each NoteRow, see if one of the new Drums has the right name for it
		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* thisNoteRow = &noteRows[i];

			// Cycle through the backed up drum names for this NoteRow
			for (DrumName* oldDrumName = thisNoteRow->firstOldDrumName; oldDrumName; oldDrumName = oldDrumName->next) {

				// See if a Drum (which hasn't been assigned yet) has this name
				Drum* thisDrum = kit->getDrumFromName(oldDrumName->name.c_str(), true);

				// If so, and if it's not already assigned to another NoteRow...
				if (thisDrum) {

					ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(i, thisNoteRow);

					thisNoteRow->setDrum(thisDrum, kit, modelStackWithNoteRow,
					                     favourClipForCloningParamManager); // Sets up patching
					if (giveMidiAssignmentsToNewInstrument) {
						thisNoteRow->giveMidiCommandsToDrum();
					}

					// And get out
					break;
				}
			}
		}

		int32_t numNoteRowsDeletedFromBottom = (oldInstrument->type == OutputType::KIT) ? oldYScroll - yScroll : 0;

		assignDrumsToNoteRows(
		    modelStack, true,
		    numNoteRowsDeletedFromBottom); // If any unassigned Drums, give them to any NoteRows without a Drum - or
			                               // create them a new NoteRow. Sets up patching

		// If changing from a kit to a kit, we may have ended up with 0 NoteRows. We do need to keep at least 1
		if (noteRows.empty()) {
			NoteRow* newNoteRow = insertRowWithRoom(0);
			if (newNoteRow) {
				bindNoteRowStructure(*newNoteRow);
				colour_new_row(*newNoteRow, *modelStack->song);
			}
		}

		if (rowMoves) { // its rows took what the clip's rows held
			deluge::bridge::recordMovedDrumCommands(*kit, rowMoves->before(), oldRows, *modelStack->song);
		}
	}

	// Or if now a MelodicInstrument...
	else {

		// If the MelodicInstrument has an input MIDIDevice with bend range(s), we'll often want to grab those. The same
		// logic can be found in View::noteOnReceivedForMidiLearn().
		LearnedMIDI* midiInput = &((MelodicInstrument*)newInstrument)->midiInput;
		if (midiInput->containsSomething() && midiInput->cable) {
			// A stored device names a port: its bend ranges are the port's saved ones, which follow what its
			// connections received
			deluge::midi::Device& cable = *midiInput->cable;

			const std::optional<deluge::midi::Zone> zone = mpeZoneOf(midiInput->channelOrZone);

			uint8_t newBendRanges[2]{};

			// MPE input
			if (zone) {
				newBendRanges[BEND_RANGE_MAIN] = zoneBendRange(cable.expression_config(), *zone, BEND_RANGE_MAIN);
				newBendRanges[BEND_RANGE_FINGER_LEVEL] =
				    zoneBendRange(cable.expression_config(), *zone, BEND_RANGE_FINGER_LEVEL);

				if (newBendRanges[BEND_RANGE_FINGER_LEVEL]) {
					if (!hasAnyPitchExpressionAutomationOnNoteRows()) {
						// The clip's setting: its record, projected onto the set
						deluge::edits::clipValueSettingFor(
						    *this, "bendRangeMPE",
						    deluge::serialization::Value::make_integer(newBendRanges[BEND_RANGE_FINGER_LEVEL]));
					}
				}

				goto probablyApplyBendRangeMain;
			}

			// Normal single-channel MIDI input (a CC or program change names no channel and brings no bend range)
			else {
				if (midiInput->channelOrZone < IS_A_CC) {
					newBendRanges[BEND_RANGE_MAIN] =
					    channelBendRange(cable.expression_config(), midiInput->channelOrZone);
				}
probablyApplyBendRangeMain:
				// If we actually have a bend range to apply...
				if (newBendRanges[BEND_RANGE_MAIN]) {
					ExpressionParamSet* expressionParams = paramManager.getOrCreateExpressionParamSet();

					// And only if mono pitch doesn't already contain data/automation...
					if (expressionParams
					    && !expressionParams->params[0].isAutomated(*expressionParams->docForParam(0))) {
						deluge::edits::clipValueSettingFor(
						    *this, "bendRange",
						    deluge::serialization::Value::make_integer(newBendRanges[BEND_RANGE_MAIN]));
					}
				}
			}
		}

		// And if previously a kit (as well as now being a MelodicInstrument)...
		if (oldInstrument->type == OutputType::KIT) {
			prepNoteRowsForExitingKitMode(modelStack->song);

			yScroll += getYVisualFromYNote(noteRows[0].y(), modelStack->song);
		}
	}

	// Dispose of old Instrument down here, now that we can breathe (we've done all the stuff above quickly because we
	// couldn't call the audio routine during it).
	if (instrumentRemovalInstruction == InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED) {
		modelStack->song->deleteOrHibernateOutputIfNoClips(oldInstrument);
	}
	else if (instrumentRemovalInstruction == InstrumentRemoval::DELETE) {
		modelStack->song->deleteOutputThatIsInMainList(oldInstrument);
	}

	return Error::NONE;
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
				deluge::bridge::park_params(*modelStack->song, thisNoteRow->drum, *this, thisNoteRow->paramManager);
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

			bool success = deluge::bridge::take_parked(*modelStack->song, noteRow->drum, *this, noteRow->paramManager);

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

void InstrumentClip::writeDataToFile(Serializer& writer, Song* song) {

	writer.writeAttribute("clipName", fields().name.c_str());
	writer.writeAttribute("inKeyMode", in_scale_mode());
	writer.writeAttribute("yScroll", yScroll);
	writer.writeAttribute("yScrollKeyboard", keyboardState.isomorphic.scroll_offset);

	if (onKeyboardScreen) {
		writer.writeAttribute("onKeyboardScreen", 1);
	}
	if (onAutomationClipView) {
		writer.writeAttribute("onAutomationInstrumentClipView", 1);
	}
	if (const std::optional<deluge::bridge::RuntimeParam> selected = deluge::bridge::selectionPairOf(selectedParam)) {
		writer.writeAttribute(deluge::bridge::kSelectionIdAttribute, selected->index);
		writer.writeAttribute(deluge::bridge::kSelectionKindAttribute, util::to_underlying(selected->kind));
		writer.writeAttribute("lastSelectedParamShortcutX", lastSelectedParamShortcutX);
		writer.writeAttribute("lastSelectedParamShortcutY", lastSelectedParamShortcutY);
		writer.writeAttribute("lastSelectedInstrumentType", util::to_underlying(lastSelectedOutputType));
		writer.writeAttribute("lastSelectedPatchSource", util::to_underlying(lastSelectedPatchSource));
	}
	if (wrapEditing) {
		writer.writeAttribute("crossScreenEditLevel", wrapEditLevel);
	}
	if (output->type == OutputType::KIT) {
		writer.writeAttribute("affectEntire", affectEntire);
	}

	Instrument* instrument = (Instrument*)output;

	// The output's channel is its record's; an output not adopted into a song has only its own.
	const deluge::project::DocOutput* record = output->doc();
	if (output->type == OutputType::MIDI_OUT) {
		const auto* midi = static_cast<const MIDIInstrument*>(instrument);
		writer.writeAttribute("midiChannel", record != nullptr ? record->device->channel : midi->getChannel());

		if (const int32_t suffix = record != nullptr ? record->device->channel_suffix : midi->channelSuffix;
		    suffix != -1) {
			writer.writeAttribute("midiChannelSuffix", suffix);
		}

		// The MIDI program is the clip's value; 128 is none.
		for (const char* path : {"midiBank", "midiSub", "midiPGM"}) {
			if (const int32_t program = deluge::project::resolve(fields().values, path, 128); program != 128) {
				writer.writeAttribute(path, program);
			}
		}
	}
	else if (output->type == OutputType::CV) {
		writer.writeAttribute("cvChannel",
		                      record != nullptr ? record->device->channel : ((CVInstrument*)instrument)->getChannel());
	}
	else {
		writer.writeAttribute("instrumentPresetName", output->name.c_str());

		if (!instrument->dirPath.empty()) {
			writer.writeAttribute("instrumentPresetFolder", instrument->dirPath.c_str());
		}
	}

	Clip::writeDataToFile(writer, song);

	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)
	writer.writeAttribute("keyboardLayout", static_cast<int32_t>(keyboardState.layout));
	writer.writeAttribute("keyboardRowInterval", keyboardState.isomorphic.row_interval);
	writer.writeAttribute("drumsScrollOffset", keyboardState.drums.scroll_offset);
	writer.writeAttribute("drumsZoomLevel", keyboardState.drums.zoom_level);
	writer.writeAttribute("inKeyScrollOffset", keyboardState.in_key.scroll_offset);
	writer.writeAttribute("inKeyRowInterval", keyboardState.in_key.row_interval);

	writer.writeOpeningTagEnd();

	Clip::writeMidiCommandsToFile(writer, song);

	if (output->type == OutputType::MIDI_OUT) {
		paramManager.getMIDIParamCollection()->writeToFile(writer);
	}

	writer.writeOpeningTagBeginning("arpeggiator");
	deluge::bridge::writeArpAttributes(
	    writer, arpSettings, docClip_ != nullptr && fields().values.arp ? &*fields().values.arp : nullptr,
	    output->type == OutputType::MIDI_OUT || output->type == OutputType::CV, std::nullopt);
	writer.closeTag();

	if (output->type == OutputType::KIT) {
		writer.writeOpeningTagBeginning("kitParams");
		forgetStaleTimedMainKeys();
		deluge::model::writeMainKeys(writer, docClip_->extras, deluge::project::MainKeyHome::Params, kClipParamsKey);
		deluge::model::writeGlobalParamAttributes(writer, &paramManager, true);
		writer.writeOpeningTagEnd();
		deluge::model::writeGlobalParamTags(writer, &paramManager, true);
		writer.writeClosingTag("kitParams");
	}
	else if (output->type == OutputType::SYNTH) {
		writer.writeOpeningTagBeginning("soundParams");
		forgetStaleTimedMainKeys();
		deluge::model::writeMainKeys(writer, docClip_->extras, deluge::project::MainKeyHome::Params, kClipParamsKey);
		Sound::writeParamsToFile(writer, &paramManager, true, static_cast<SoundInstrument*>(output)->getSynthMode());
		writer.writeClosingTag("soundParams", true);
	}

	if (output->type != OutputType::KIT) {
		ExpressionParamSet* expressionParams = paramManager.getExpressionParamSet();
		if (expressionParams) {
			expressionParams->writeToFile(writer);

			// The ranges are the clip's values; a clip that holds none plays (and saves) its expression set's.
			writer.writeTag("bendRange", deluge::project::resolve(fields().values, "bendRange",
			                                                      expressionParams->bendRange(BEND_RANGE_MAIN)));
			writer.writeTag("bendRangeMPE",
			                deluge::project::resolve(fields().values, "bendRangeMPE",
			                                         expressionParams->bendRange(BEND_RANGE_FINGER_LEVEL)));
		}
	}

	writer.writeOpeningTag("columnControls");
	deluge::model::write_keyboard_columns(writer, keyboardState.columns);
	writer.writeClosingTag("columnControls");

	if (!noteRows.empty()) {
#if ALPHA_OR_BETA_VERSION
		// Invariant: every engine note-row must have a bound shadow by save time, and the pool holds exactly one
		// DocNoteRow per live row (no orphans). Non-fatal: surfaces a missed create/clone/load bind or a missed
		// delete-erase without crashing.
		if (docClip_ != nullptr) {
			for (int32_t i = 0; i < std::ssize(noteRows); i++) {
				if (noteRows[i].docNoteRow_ == nullptr) {
					model_log::debug("owner-2: unbound noteRow docNoteRow_ at save (index {})"_f, i);
				}
			}
			if (std::ssize(docClip_->note_rows) != std::ssize(noteRows)) {
				model_log::debug("owner-2: DocNoteRow pool size {} != live noteRow count {} at save"_f,
				                 (int32_t)std::ssize(docClip_->note_rows), (int32_t)std::ssize(noteRows));
			}
		}
#endif
		writer.writeArrayStart("noteRows");

		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* thisNoteRow = &noteRows[i];
			// A kit row names its drum by the drum's id. A row whose drum is not in the kit is not written, nor one
			// whose drum has no id, which a song's drum always has (Song::adoptDrum): such a row could not find its
			// drum again.
			std::optional<uint32_t> drum_id;
			if (output->type == OutputType::KIT && thisNoteRow->drum) {
				drum_id = thisNoteRow->drum->id();
				if (!((Kit*)output)->holds(thisNoteRow->drum) || !drum_id) {
					continue;
				}
			}
			thisNoteRow->writeToFile(writer, drum_id, this);
		}

		writer.writeArrayEnding("noteRows");
	}
}

void InstrumentClip::readShellFromTree(const deluge::serialization::Value& clipNode) {
	Clip::readShellFromTree(clipNode);
	using deluge::serialization::Value;
	if (const Value* n = clipNode.find("clipName")) {
		setName(n->str());
	}
	if (const Value* n = clipNode.find("inKeyMode")) {
		const deluge::project::DefaultWriteScope read{deluge::project::LaneWrite::Load};
		set_in_scale_mode(stringToInt(n->str().c_str()) != 0);
	}
	if (const Value* n = clipNode.find("yScroll")) {
		yScroll = stringToInt(n->str().c_str());
	}
	if (const Value* n = clipNode.find("keyboardLayout")) {
		keyboardState.layout = static_cast<deluge::project::KeyboardLayout>(stringToInt(n->str().c_str()));
	}
	if (const Value* n = clipNode.find("yScrollKeyboard")) {
		keyboardState.isomorphic.scroll_offset = stringToInt(n->str().c_str());
	}
	if (const Value* n = clipNode.find("keyboardRowInterval")) {
		keyboardState.isomorphic.row_interval = stringToInt(n->str().c_str());
	}
	if (const Value* n = clipNode.find("drumsScrollOffset")) {
		keyboardState.drums.scroll_offset = stringToInt(n->str().c_str());
	}
	if (const Value* n = clipNode.find("drumsZoomLevel")) {
		keyboardState.drums.zoom_level = stringToInt(n->str().c_str());
	}
	if (const Value* n = clipNode.find("inKeyScrollOffset")) {
		keyboardState.in_key.scroll_offset = stringToInt(n->str().c_str());
	}
	if (const Value* n = clipNode.find("inKeyRowInterval")) {
		keyboardState.in_key.row_interval = stringToInt(n->str().c_str());
	}
	if (const Value* n = clipNode.find("crossScreenEditLevel")) {
		wrapEditLevel = stringToInt(n->str().c_str());
		wrapEditing = true;
	}
	if (const Value* n = clipNode.find("onKeyboardScreen")) {
		onKeyboardScreen = stringToInt(n->str().c_str());
	}
	if (const Value* n = clipNode.find("lastSelectedInstrumentType")) {
		lastSelectedOutputType = static_cast<OutputType>(stringToInt(n->str().c_str()));
	}
	if (const Value* n = clipNode.find("lastSelectedPatchSource")) {
		lastSelectedPatchSource = static_cast<PatchSource>(stringToInt(n->str().c_str()));
	}
	if (const Value* n = clipNode.find("affectEntire")) {
		affectEntire = stringToInt(n->str().c_str());
	}
}

Error InstrumentClip::readFromFile(Deserializer& reader, Song* song) {
	const deluge::project::LaneWriteScope load_scope{deluge::project::LaneWrite::Load}; // a read: no history holds it

	Error error;

	if (false) {
ramError:

		error = Error::INSUFFICIENT_RAM;

someError:
		// No row keeps a drum, or the drum or gate channel the file named, that the load did not resolve
		discard_loaded_row_links();
		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* thisNoteRow = &noteRows[i];
			thisNoteRow->drum = nullptr;
			thisNoteRow->sync_kit_row();
		}

		return error;
	}
	reader.match('{');

	instrumentWasLoadedByReferenceFromClip = nullptr;

	char const* tagName;

	int16_t instrumentPresetSlot = 0;
	int8_t instrumentPresetSubSlot = -1;
	std::string instrumentPresetName;
	std::string instrumentPresetDirPath;
	bool dirPathHasBeenSpecified = false;

	// loopLength is read (readClipsFromFile) before this runs; bound automation reads by it (length is always
	// written before any automation). 0 (absent) -> the max.
	int32_t readAutomationUpToPos = loopLength() > 0 ? loopLength() : kMaxSequenceLength;

	while (*(tagName = reader.readNextTagOrAttributeName())) {

		int32_t temp;

		// clipName/inKeyMode + the view-state group below are read in readShellFromTree.
		if (!strcmp(tagName, "instrumentPresetSlot")) {
			int32_t slotHere = reader.readTagOrAttributeValueInt();
			std::string slotChars;
			slotChars = deluge::base::text::int_text(slotHere, 3);
			slotChars.append(instrumentPresetName);
			instrumentPresetName = slotChars;
		}

		else if (!strcmp(tagName, "instrumentPresetSubSlot")) {
			int32_t subSlotHere = reader.readTagOrAttributeValueInt();
			if (subSlotHere >= 0 && subSlotHere < 26) {
				char buffer[2];
				buffer[0] = 'A' + subSlotHere;
				buffer[1] = 0;
				instrumentPresetName.append(buffer);
			}
		}

		else if (!strcmp(tagName, "instrumentPresetName")) {
			reader.readTagOrAttributeValueString(instrumentPresetName);
		}

		else if (!strcmp(tagName, "instrumentPresetFolder")) {
			reader.readTagOrAttributeValueString(instrumentPresetDirPath);
			dirPathHasBeenSpecified = true;
		}

		else if (!strcmp(tagName, "midiChannel")) {
			outputTypeWhileLoading = OutputType::MIDI_OUT;

			// if (!instrument) instrument = reader.createNewNonAudioInstrument(OutputType::MIDI_OUT, 0, -1);
			instrumentPresetSlot = reader.readTagOrAttributeValueInt();
		}

		else if (!strcmp(tagName, "midiChannelSuffix")) {
			instrumentPresetSubSlot = reader.readTagOrAttributeValueInt();
		}

		else if (!strcmp(tagName, "cvChannel")) {
			outputTypeWhileLoading = OutputType::CV;

			// if (!instrument) instrument = reader.createNewNonAudioInstrument(OutputType::CV, 0, -1);
			instrumentPresetSlot = reader.readTagOrAttributeValueInt();
		}

		else if (!strcmp(tagName, "midiBank")) {
			midiBank = reader.readTagOrAttributeValueInt();
			write_fields().values.midi_bank = midiBank;
		}

		else if (!strcmp(tagName, "midiSub")) {
			midiSub = reader.readTagOrAttributeValueInt();
			write_fields().values.midi_sub = midiSub;
		}

		else if (!strcmp(tagName, "midiPGM")) {
			midiPGM = reader.readTagOrAttributeValueInt();
			write_fields().values.midi_pgm = midiPGM;
		}

		// The view-state group (yScroll, keyboard*/drums*/inKey*, crossScreenEditLevel, onKeyboardScreen,
		// onAutomationInstrumentClipView, lastSelectedParam*, lastSelectedInstrumentType/PatchSource, affectEntire)
		// is read in InstrumentClip::readShellFromTree.

		else if (!strcmp(tagName, "soundMidiCommand")) { // Only for pre V2.0 song files
			soundMidiCommand.readChannelFromTree(*deluge::storage::treeReaderOf(reader).currentValue(), reader);
		}

		else if (!strcmp(tagName, "modKnobs")) { // Pre V2.0 only - for compatibility

			outputTypeWhileLoading = OutputType::MIDI_OUT;

			output = song->getInstrumentFromPresetSlot(OutputType::MIDI_OUT, instrumentPresetSlot,
			                                           instrumentPresetSubSlot, nullptr, nullptr, false);
			if (!output) {
				output = StorageManager::createNewNonAudioInstrument(OutputType::MIDI_OUT, instrumentPresetSlot,
				                                                     instrumentPresetSubSlot);

				if (!output) {
					goto ramError;
				}
				song->addOutput(output);
			}

			Error error = paramManager.setupMIDI();
			if (error != Error::NONE) {
				return error;
			}

			error =
			    ((MIDIInstrument*)output)->readModKnobAssignmentsFromFile(reader, readAutomationUpToPos, &paramManager);
			if (error != Error::NONE) {
				return error;
			}

			// The CC lanes are made to interpolate as V2.0 does once they are in the model, at the song's bind
			preV2CcLoopLength = loopLength();
		}

		else if (!strcmp(tagName, "arpeggiator")) {
			reader.match('{');
			while (*(tagName = reader.readNextTagOrAttributeName())) {
				bool readAndExited = arpSettings.readCommonTagsFromFile(reader, tagName, nullptr);
				if (!readAndExited
				    && (outputTypeWhileLoading == OutputType::MIDI_OUT || outputTypeWhileLoading == OutputType::CV)) {
					readAndExited = arpSettings.readNonAudioTagsFromFile(reader, tagName);
				}

				if (!readAndExited) {
					reader.exitTag(tagName);
				}
			}
			reader.match('}'); // End arpeggiator value object.
			write_fields().values.arp =
			    deluge::bridge::arpRecordOf(arpSettings, outputTypeWhileLoading == OutputType::MIDI_OUT
			                                                 || outputTypeWhileLoading == OutputType::CV);
		}

		// For song files from before V2.0, where Instruments were stored within the Clip.
		// Loading Instrument from another Clip.
		else if (!strcmp(tagName, "instrument")) {
			reader.match('{');
			if (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "referToTrackId")) {
					if (!output) {
						int32_t clipId = reader.readTagOrAttributeValueInt();
						clipId = std::max((int32_t)0, clipId);
						if (clipId >= std::ssize(song->live.clips.session_clips)) {
							error = Error::FILE_CORRUPTED;
							goto someError;
						}
						instrumentWasLoadedByReferenceFromClip =
						    (InstrumentClip*)song->live.clips.session_clips[clipId];
						output = instrumentWasLoadedByReferenceFromClip->output;
						if (!output) {
							error = Error::FILE_CORRUPTED;
							goto someError;
						}
						outputTypeWhileLoading = output->type;
						if (outputTypeWhileLoading == OutputType::SYNTH) {
							arpSettings.cloneFrom(&((SoundInstrument*)output)->defaultArpSettings);
						}
						else if (outputTypeWhileLoading == OutputType::KIT) {
							arpSettings.cloneFrom(&((Kit*)output)->defaultArpSettings);
						}
						write_fields().values.arp = deluge::bridge::arpRecordOf(arpSettings, false);
					}
					reader.exitTag("referToTrackId");
				}
			}
		}

		// For song files from before V2.0, where Instruments were stored within the Clip
		else if (!strcmp(tagName, "sound") || !strcmp(tagName, "synth")) {
			if (!output) {
				{
					void* instrumentMemory = deluge::memory::alloc_fast(sizeof(SoundInstrument));
					if (!instrumentMemory) {
						goto ramError;
					}

					outputTypeWhileLoading = OutputType::SYNTH;

					SoundInstrument* soundInstrument = new (instrumentMemory) SoundInstrument();
					soundInstrument->setDirPath("SYNTHS");
					output = soundInstrument;
				}

loadInstrument:
				error = output->readFromFile(reader, song, this, readAutomationUpToPos);
				if (error != Error::NONE) {
					goto someError;
				}

				if (outputTypeWhileLoading == OutputType::SYNTH) {
					arpSettings.cloneFrom(&((SoundInstrument*)output)->defaultArpSettings);
				}
				else if (outputTypeWhileLoading == OutputType::KIT) {
					arpSettings.cloneFrom(&((Kit*)output)->defaultArpSettings);
				}
				write_fields().values.arp = deluge::bridge::arpRecordOf(arpSettings, false);

				// Add the Instrument to the Song
				song->addOutput(output);
			}
		}

		// For song files from before V2.0, where Instruments were stored within the Clip
		else if (!strcmp(tagName, "kit")) {
			if (!output) {
				void* instrumentMemory = deluge::memory::alloc_fast(sizeof(Kit));
				if (!instrumentMemory) {
					goto ramError;
				}

				outputTypeWhileLoading = OutputType::KIT;
				Kit* kit = new (instrumentMemory) Kit();
				kit->setDirPath("KITS");
				output = kit;
				goto loadInstrument;
			}
		}

		else if (!strcmp(tagName, "soundParams")) {
			outputTypeWhileLoading = OutputType::SYNTH;
			deluge::model::keepParamSetKeys(reader, docClip_->extras, kClipParamsKey);
			mainKeysRead();

			error = paramManager.setupWithPatching();
			if (error != Error::NONE) {
				goto someError;
			}
			Sound::initParams(&paramManager);
			Sound::readParamsFromFile(reader, &paramManager, readAutomationUpToPos);
		}

		else if (!strcmp(tagName, "kitParams")) {
			outputTypeWhileLoading = OutputType::KIT;
			deluge::model::keepParamSetKeys(reader, docClip_->extras, kClipParamsKey);
			mainKeysRead();
			error = paramManager.setupUnpatched(deluge::note_devices::arp::params::Owner::Kit);
			if (error != Error::NONE) {
				goto someError;
			}

			deluge::model::initGlobalParams(&paramManager);
			reader.match('{');
			// Read the kit clip-level FX block DOM-first so the store holds the authoritative base, not
			// just the nodes (initGlobalParams wrote the defaults into the store).
			deluge::model::readGlobalParamsDomFirst(reader, &paramManager, readAutomationUpToPos);
			reader.match('}');
		}

		else if (!strcmp(tagName, "midiParams")) {
			outputTypeWhileLoading = OutputType::MIDI_OUT;
			error = paramManager.setupMIDI();
			if (error != Error::NONE) {
				goto someError;
			}

			error = readMIDIParamsFromFile(reader, readAutomationUpToPos);
			if (error != Error::NONE) {
				goto someError;
			}
		}

		else if (!strcmp(tagName, "noteRows")) {
			// Drive NoteRow::readFromTree per row over the tree node. parse_xml gives a Map with
			// repeated "noteRow" keys; parse_json gives an Array of {noteRow:{…}} boxes -- handle both. The trailing
			// reader.exitTag() below skips the streaming noteRows element.
			int32_t minY = -32768;
			const deluge::serialization::Value* rowsNode = deluge::storage::treeReaderOf(reader).currentValue();
			if (rowsNode != nullptr) {
				const bool asArray = rowsNode->is_array();
				const size_t count = asArray ? rowsNode->items().size() : rowsNode->entries().size();
				for (size_t idx = 0; idx < count; idx++) {
					const deluge::serialization::Value* rowNode;
					if (asArray) {
						const deluge::serialization::Value& item = rowsNode->items()[idx];
						rowNode = item.is_map() ? item.find("noteRow") : nullptr;
					}
					else {
						const auto& [key, value] = rowsNode->entries()[idx];
						rowNode = (key == "noteRow") ? &value : nullptr;
					}
					if (rowNode == nullptr) {
						continue;
					}
					NoteRow* newNoteRow = insertRowWithRoom(std::ssize(noteRows));
					if (!newNoteRow) {
						goto ramError;
					}
					// Bind before readFromTree so it mirrors the loaded scalars into the shadow.
					bindNoteRowStructure(*newNoteRow);
					error = newNoteRow->readFromTree(reader, *rowNode, &minY, this, song, readAutomationUpToPos);
					if (error != Error::NONE) {
						goto someError;
					}
				}
			}
		}

		// These are the expression params for MPE
		else if (!strcmp(tagName, "pitchBend")) {
			temp = 0;
doReadExpressionParam:
			paramManager.ensureExpressionParamSetExists();
			ParamCollectionSummary* summary = paramManager.getExpressionParamSetSummary();
			ExpressionParamSet* expressionParams = (ExpressionParamSet*)summary->paramCollection;
			if (expressionParams) {
				expressionParams->readParam(reader, summary, temp, readAutomationUpToPos);
			}
		}

		else if (!strcmp(tagName, "yExpression")) {
			temp = 1;
			goto doReadExpressionParam;
		}

		else if (!strcmp(tagName, "channelPressure")) {
			temp = 2;
			goto doReadExpressionParam;
		} // -----------------------------------------------------------------------------------

		else if (!strcmp(tagName, "expressionData")) {
			paramManager.ensureExpressionParamSetExists();
			ParamCollectionSummary* summary = paramManager.getExpressionParamSetSummary();
			ExpressionParamSet* expressionParams = (ExpressionParamSet*)summary->paramCollection;
			if (expressionParams) {
				expressionParams->readFromFile(reader, summary, readAutomationUpToPos);
			}
		}

		else if (!strcmp(tagName, "bendRange")) {
			temp = BEND_RANGE_MAIN;
doReadBendRange:
			ExpressionParamSet* expressionParams = paramManager.getOrCreateExpressionParamSet();
			if (expressionParams) {
				expressionParams->setBendRange(temp, reader.readTagOrAttributeValueInt());
				deluge::project::ClipValues& values = write_fields().values;
				(temp == BEND_RANGE_MAIN ? values.bend_range : values.bend_range_mpe) =
				    expressionParams->bendRange(temp);
			}
		}

		else if (!strcmp(tagName, "bendRangeMPE")) {
			temp = BEND_RANGE_FINGER_LEVEL;
			goto doReadBendRange;
		}
		else if (!strcmp(tagName, "columnControls")) {
			deluge::model::read_keyboard_columns(reader, keyboardState.columns);
		}
		// Base-clip tags are read in Song::readClipsFromFile; anything not
		// handled above falls through to the reader.exitTag() below.

		reader.exitTag();
	}
	reader.match('}'); // Close values object.
	// Some stuff for song files before V2.0, where the Instrument would have been loaded at this point

	// For song files from before V2.0, where Instruments were stored within the Clip (which was called a Track back
	// then)
	if (output) {
		if (!instrumentWasLoadedByReferenceFromClip) {
			switch (output->type) {
			case OutputType::MIDI_OUT:
				static_cast<MIDIInstrument*>(output)->setChannelSuffix(
				    std::clamp<int8_t>(instrumentPresetSubSlot, -1, 25));
				[[fallthrough]];

			case OutputType::CV:
				// Through the base: a MIDI instrument takes the channel too, and CVInstrument's override is final
				static_cast<NonAudioInstrument*>(output)->setChannel(
				    std::clamp<int32_t>(instrumentPresetSlot, 0, kNumInstrumentSlots));
				break;

			case OutputType::SYNTH:
			case OutputType::KIT:
				((Instrument*)output)->setName(instrumentPresetName);
				break;

			default:
				__builtin_unreachable();
			}
		}

		// If we loaded an audio Instrument (with a file from before V2.0)
		if (output->type != OutputType::MIDI_OUT && output->type != OutputType::CV) {

			// If we didn't get a paramManager (means pre-September-2016 song)
			if (!paramManager.containsAnyMainParamCollections()) {

				// Try grabbing the Instrument's "backed up" one
				const deluge::model::LaneOwner owner = deluge::model::owner_of(*output);
				bool success = deluge::bridge::held_params(*output, this, &paramManager);
				if (success) {
					alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    setupModelStackWithThreeMainThingsButNoNoteRow(modelStackMemory, song, owner, this,
						                                               &paramManager);

					paramManager.trimToLength(loopLength(), modelStackWithThreeMainThings,
					                          false); // oldLength actually has no consequence anyway
				}

				// If there wasn't one, that's because another Clip already took it. Clone it from that Clip.
				else {

					// It can happen that a ParamManager was never created for a Kit (pre V2.0, or perhaps only
					// in 1.0?). Just create one now.
					if (!instrumentWasLoadedByReferenceFromClip && output->type == OutputType::KIT) {

						error = paramManager.setupUnpatched(deluge::note_devices::arp::params::Owner::Kit);
						if (error != Error::NONE) {
							goto someError;
						}

						deluge::model::initGlobalParams(&paramManager);
					}

					else {
						if (!instrumentWasLoadedByReferenceFromClip
						    || !instrumentWasLoadedByReferenceFromClip->paramManager
						            .containsAnyMainParamCollections()) {
							error = Error::FILE_CORRUPTED;
							goto someError;
						}
						error = paramManager.cloneParamCollectionsFrom(
						    &instrumentWasLoadedByReferenceFromClip->paramManager,
						    false); // No need to trim - param automation didn't exist back then
						if (error != Error::NONE) {
							goto someError;
						}
					}
				}
			}
		}
	}

	const size_t outputTypeWhileLoadingAsIdx = static_cast<size_t>(outputTypeWhileLoading);
	switch (outputTypeWhileLoading) {
	case OutputType::SYNTH:
	case OutputType::KIT:
		backedUpInstrumentName[outputTypeWhileLoadingAsIdx] = instrumentPresetName.c_str();
		if (dirPathHasBeenSpecified) {
			backedUpInstrumentDirPath[outputTypeWhileLoadingAsIdx] = instrumentPresetDirPath.c_str();
		}
		else {
			// Where dir path has not been specified (i.e. before V4.0.0), go with the default. The same has been done
			// to the Instruments which this Clip will get matched against.
			backedUpInstrumentDirPath[outputTypeWhileLoadingAsIdx] = getInstrumentFolder(outputTypeWhileLoading);
		}
		break;

	case OutputType::MIDI_OUT:
	case OutputType::CV:
		backedUpInstrumentSlot[outputTypeWhileLoadingAsIdx] = instrumentPresetSlot;
		backedUpInstrumentSubSlot[outputTypeWhileLoadingAsIdx] = instrumentPresetSubSlot;
		break;

	default:
		__builtin_unreachable();
	}

	return Error::NONE;
}

Error InstrumentClip::readMIDIParamsFromFile(Deserializer& reader, int32_t readAutomationUpToPos) {
	const deluge::project::LaneWriteScope load_scope{deluge::project::LaneWrite::Load}; // a read: no history holds it

	char const* tagName;

	reader.match('{'); // descend into <midiParams> (needed for JSON; a no-op in XML)
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "param")) {
			// Error error = reader.readMIDIParamFromFile(readAutomationUpToPos, this);
			// if (error != Error::NONE) return error;

			char const* tagName;
			int32_t paramId = CC_NUMBER_NONE;
			AutoParam* param = nullptr;
			// The DOM node store to read into: the expression param's own storage, or (for MIDI) the MIDIParam's
			// inline nodes_ store, which owner-resolution reads at runtime.
			deluge::project::DocAutoParam* readTarget = nullptr;
			ParamCollectionSummary* summary;
			ExpressionParamSet* expressionParams = nullptr;

			reader.match('{'); // descend into the <param> object (needed for JSON; a no-op in XML)
			while (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "cc")) {
					char const* contents = reader.readTagOrAttributeValue();
					if (!strcasecmp(contents, "bend")) {
						paramId = X_PITCH_BEND;
expressionParam:
						// If we're here, we're reading a pre-V3.2 file, and need to read what we're now regarding as
						// "expression".
						if (!paramManager.ensureExpressionParamSetExists()) {
							return Error::INSUFFICIENT_RAM;
						}
						summary = paramManager.getExpressionParamSetSummary();
						expressionParams = (ExpressionParamSet*)summary->paramCollection;
						param = &expressionParams->params[paramId];
						readTarget = expressionParams->docForParam(paramId); // owner-resolved store
					}
					else if (!strcasecmp(contents, "aftertouch")) {
						paramId = Z_PRESSURE;
						goto expressionParam;
					}
					else if (!strcasecmp(contents, "none")) {
						// We used to write 120 for "none", pre V2.0, but that's now bend
						paramId = CC_NUMBER_NONE;
					}
					else {
						paramId = stringToInt(contents);
						if (paramId >= 0 && paramId < kNumRealCCNumbers) {
							if (paramId == CC_EXTERNAL_MOD_WHEEL) {
								// m-m-adams - used to convert CC74 to y-axis, and I don't think that would
								// ever have been desireable. Now convert mod wheel, as mono y axis outputs as mod wheel
								if (song_firmware_version < FirmwareVersion::community({1, 1, 0})) {
									paramId = Y_SLIDE_TIMBRE;
									goto expressionParam;
								}
							}
							MIDIParam* midiParam =
							    paramManager.getMIDIParamCollection()->params.getOrCreateParamFromCC(paramId, 0);
							if (!midiParam) {
								return Error::INSUFFICIENT_RAM;
							}
							param = &midiParam->param;
							readTarget = &midiParam->nodes_; // MIDI nodes live in the MIDIParam's inline store
						}
					}
					reader.exitTag("cc");
				}
				else if (!strcmp(tagName, "value") || !strcmp(tagName, "valueLayered")) {
					// #5425's layered string (AutoParam::readFromFile reads either), with no pre-V3.2 conversion
					const bool layered = std::string_view{tagName} == "valueLayered";
					if (param) {

						// A lane being read is over baseline 0 (its owner's baselines are taken after the read)
						Error error = param->readFromFile(*readTarget, deluge::project::kUnownedBaseline, reader,
						                                  readAutomationUpToPos);
						if (error != Error::NONE) {
							return error;
						}
						if (!expressionParams) {
							paramManager.getMIDIParamCollection()->noteLaneRead();
						}

						// Most other times you don't have to think about calling this. It's just because we didn't
						// know which ParamCollection we were gonna load into, and MIDIParamCollection doesn't keep
						// track of automation. A layered dimension is automated as any other is.
						if (expressionParams && param->isAutomated(*readTarget)) {
							expressionParams->paramHasAutomationNow(summary, paramId);
						}

						if (expressionParams && !layered) {
							// Channel pressure moves and scales its values from how the pre-V3.2 firmware held them; a
							// mod wheel moved to expression Y keeps its values
							if (paramId == Z_PRESSURE) {
								param->transposeCCValuesToChannelPressureValues(deluge::project::kUnownedFrame,
								                                                *readTarget);
							}

							// Pitch bend no longer interpolates, so new nodes are placed. Even without this step, you
							// can only just tell there's any problem.
							else if (paramId == X_PITCH_BEND) {
								param->makeInterpolationGoodAgain(
								    deluge::project::kUnownedFrame, *readTarget, loopLength(),
								    22); // 22 is picked somewhat arbitrarily - see comment for function itself.
							}
						}
					}
					reader.exitTag(layered ? "valueLayered" : "value");
				}
				else {
					reader.exitTag(tagName);
				}
			}
			reader.match('}'); // close the <param> object

			reader.exitTag("param");
		}
		else {
			reader.exitTag(tagName);
		}
	}
	reader.match('}'); // close <midiParams>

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

	noteRow->stopCurrentlyPlayingNote(modelStackWithNoteRow);

	noteRow->setDrum(nullptr, (Kit*)output, modelStackWithNoteRow);
	unbindNoteRowStructure(noteRows[noteRowIndex]);
	noteRows.deleteNoteRowAtIndex(noteRowIndex);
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
	if (!noteRow || !noteRow->drum) {
		return true;
	}
	ModelStackWithSoundFlags* modelStackWithSoundFlags =
	    modelStack->addOtherTwoThings(deluge::model::owner_of(*noteRow->drum), &noteRow->paramManager)->addSoundFlags();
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
					    modelStack->addNoteRow(i, thisNoteRow)->addOtherTwoThings(sound, &thisNoteRow->paramManager);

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

		if (noteRow->paramManager.mightContainAutomation()) {
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow();
			noteRow->paramManager.setPlayPos(getLivePos(), modelStackWithThreeMainThings,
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
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow* thisNoteRow = &noteRows[i];
		if (!thisNoteRow->hasNoNotes()) {
			return true;
		}
	}
	return false;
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
		deluge::outcome::follow_up(deluge::base::notify::FollowUp::ClearWorkingNow);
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

	// NOTIFY-DEFERRED: the working animation has no notice mapping yet, so it stays a direct
	// display call.
	deluge::base::notify::notice_clear_working();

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
				*suggestedParamManager = &noteRow->paramManager;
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
					currentParamManager = &noteRow->paramManager;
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

Error InstrumentClip::claimOutput(ModelStackWithTimelineCounter* modelStack) {
	// Each row's link is resolved once, here; whatever an early exit or a clip that is not a kit leaves is dropped, so
	// it can never be taken for a later load's
	struct DiscardLinksOnExit {
		InstrumentClip& clip;
		~DiscardLinksOnExit() { clip.discard_loaded_row_links(); }
	} discard_on_exit{*this};

	if (!output) { // Would only have an output already if file from before V2.0.0 I think? So, this block normally does
	               // apply.
		const OutputType outputType = outputTypeWhileLoading;
		const size_t outputTypeAsIdx = static_cast<size_t>(outputType);

		char const* instrumentName = (outputTypeAsIdx < 2) ? backedUpInstrumentName[outputTypeAsIdx].c_str() : nullptr;
		char const* dirPath = (outputTypeAsIdx < 2) ? backedUpInstrumentDirPath[outputTypeAsIdx].c_str() : nullptr;

		output = modelStack->song->getInstrumentFromPresetSlot(outputType, backedUpInstrumentSlot[outputTypeAsIdx],
		                                                       backedUpInstrumentSubSlot[outputTypeAsIdx],
		                                                       instrumentName, dirPath, false);
		deluge::bridge::mark_topology_dirty();

		if (!output) {

			return Error::FILE_CORRUPTED;
		}
	}

	// If Instrument is a Kit, match each NoteRow to its Drum
	if (output->type == OutputType::KIT) {
		Kit* kit = (Kit*)output;

		int32_t noteRowCount = 0;

		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* thisNoteRow = &noteRows[i];

			bool paramManagerCloned = false;

			const std::optional<int32_t> gate_channel = thisNoteRow->take_loaded_gate_channel();
			const std::optional<uint32_t> drum_id = thisNoteRow->take_loaded_drum_id();
			// A row the file names no drum for plays none
			if (!gate_channel && !drum_id) {
				thisNoteRow->drum = nullptr;
				thisNoteRow->sync_kit_row();
			}
			// Or a gate drum from a pre-V2.0 Song file...
			else if (gate_channel) {
				int32_t gateChannel = *gate_channel;

				thisNoteRow->drum = kit->getGateDrumForChannel(gateChannel);
				thisNoteRow->sync_kit_row();

				if (!thisNoteRow->drum) {
					void* drumMemory = deluge::memory::alloc_fast(sizeof(GateDrum));
					if (!drumMemory) {
						return Error::INSUFFICIENT_RAM;
					}
					GateDrum* newDrum = new (drumMemory) GateDrum();

					kit->addDrum(newDrum, modelStack->song);
					// Set the channel after addDrum binds the DocDrum (setChannel writes the model).
					newDrum->setChannel(gateChannel);
					thisNoteRow->drum = newDrum;
					thisNoteRow->sync_kit_row();
				}
				thisNoteRow->giveMidiCommandsToDrum();
				// A gate drum's row holds its own arp's set, starting at its drum's values.
				if (thisNoteRow->paramManager.getArpParamSet() == nullptr) {
					const Error error =
					    thisNoteRow->paramManager.setupArpOnly(deluge::note_devices::arp::params::Owner::Row);
					if (error != Error::NONE) {
						return error;
					}
					thisNoteRow->paramManager.getArpParamSet()->set_words(thisNoteRow->drum->arpSettings.host_values);
				}
			}
			// Otherwise the file named the drum by its id
			else {

				// Don't call setDrum(), because that would overwrite the NoteRow's paramManager. It already has the
				// right one, loaded from file
				Drum* drumFromIndex = kit->drumWithId(*drum_id);

				ParamManagerForTimeline* otherParamManager;

				ModelStackWithNoteRow*
				    modelStackWithNoteRow; // Defined up here so we can do the jump to haveNoDrum, below.

				Error error; // These declared here, to allow gotos
				bool success;

				// An id the kit does not hold: the row plays no drum
				if (drumFromIndex == nullptr) {
					thisNoteRow->deleteParamManager();
					goto haveNoDrum;
				}

				// We need to see whether any other NoteRows *that we've assigned drums so far* had this same drum.
				// TODO: this could be waaaay more efficient!
				for (int32_t j = 0; j < i; j++) {
					NoteRow* thatNoteRow = &noteRows[j];
					if (thatNoteRow->drum == drumFromIndex) {
						// Oh no! That drum already has a NoteRow!

						// If any ParamManager, discard it
						thisNoteRow->deleteParamManager();

						goto haveNoDrum;
					}
				}

				// Cool ok, we found our Drum!
				thisNoteRow->drum = drumFromIndex;
				thisNoteRow->sync_kit_row();
				thisNoteRow->giveMidiCommandsToDrum();

				// If we didn't get a paramManager (means pre-September-2016 song). TODO: this whole section would lead
				// to an ugly mess if the right stuff wasn't in the file. Or if not enough RAM
				if (!thisNoteRow->paramManager.containsAnyMainParamCollections()
				    && thisNoteRow->drum->type == DrumType::SOUND) {

					modelStackWithNoteRow = modelStack->addNoteRow(i, thisNoteRow);

					// Try grabbing the Drum's "backed up" one
					success = deluge::bridge::held_params(*thisNoteRow->drum, this, &thisNoteRow->paramManager);
					if (success) {
						thisNoteRow->trimParamManager(modelStackWithNoteRow);
					}

					// If there wasn't one there, it means another Clip's NoteRow already claimed it
					else {
						otherParamManager =
						    modelStackWithNoteRow->song->findParamManagerForDrum(kit, thisNoteRow->drum, this);
						if (!otherParamManager) {
							return Error::UNSPECIFIED;
						}
						error = thisNoteRow->paramManager.cloneParamCollectionsFrom(otherParamManager, false);
						paramManagerCloned = true;

						// If wasn't enough RAM, we're really in trouble
						if (error != Error::NONE) {
							deluge::contract::fail("E011"_f);
haveNoDrum:
							thisNoteRow->drum = nullptr;
							thisNoteRow->sync_kit_row();
						}
					}
				}
				// A MIDI or gate drum's row holds its own arp's set, starting at its drum's values.
				else if (thisNoteRow->drum->type != DrumType::SOUND
				         && thisNoteRow->paramManager.getArpParamSet() == nullptr) {
					error = thisNoteRow->paramManager.setupArpOnly(deluge::note_devices::arp::params::Owner::Row);
					if (error != Error::NONE) {
						return error;
					}
					thisNoteRow->paramManager.getArpParamSet()->set_words(thisNoteRow->drum->arpSettings.host_values);
				}
			}
			noteRowCount++;
		}

		// Check scroll is within range
		if (yScroll < 1 - kDisplayHeight) {
			yScroll = 1 - kDisplayHeight;
		}
		else if (yScroll > noteRowCount - 1) {
			yScroll = noteRowCount - 1;
		}
	}

	// Otherwise, if not a Kit...
	else {

		// If we had a MIDI input channel for this Clip, as was the format pre V2.0, move this to the Instrument
		if (soundMidiCommand.containsSomething()) {
			((MelodicInstrument*)output)->midiInput = soundMidiCommand;
		}

		// Ensure all NoteRows have a NULL Drum pointer
		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* thisNoteRow = &noteRows[i];
			thisNoteRow->drum = nullptr;
			thisNoteRow->sync_kit_row();
		}

		// And...
		if (output->type == OutputType::MIDI_OUT) {
			if (!paramManager.containsAnyMainParamCollections()) {
				Error error = paramManager.setupMIDI();
				if (error != Error::NONE) {
					return error;
				}
			}
		}
		// A CV clip holds its arp's set alone.
		else if (output->type == OutputType::CV && paramManager.getArpParamSet() == nullptr) {
			Error error = paramManager.setupArpOnly(deluge::note_devices::arp::params::Owner::Clip);
			if (error != Error::NONE) {
				return error;
			}
		}
		// A MIDI or CV clip's arp element held its values; its set plays them. This runs once, as the song's read
		// resolves each clip's output, before anything has played or edited the set.
		if (output->type == OutputType::MIDI_OUT || output->type == OutputType::CV) {
			if (ArpParamSet* arp = paramManager.getArpParamSet()) {
				arp->set_words(arpSettings.host_values);
			}
		}

		// Occasionally we get a song file with a crazy scroll value. Not sure how. It happened to Tia
		if (!isScrollWithinRange(0, yScroll)) {
			yScroll = 60;
		}
	}

	return Error::NONE;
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
		deluge::players::RowPlayer* player = deluge::players::row_player_to_write(*this, row);
		if (player != nullptr) {
			player->set_ignore_note_ons_before(0); // all notes should be recorded
		}
		const bool held = static_cast<Instrument*>(output)->isNoteRowStillAuditioningAsLinearRecordingEnded(&row);
		row.mark_lengthen_at_finish(held);
		if (held && std::ssize(row.heard_notes()) == 1 && row.heard_notes()[0].pos < length) {
			Note lengthened = row.heard_notes()[0];
			lengthened.length = length - lengthened.pos;
			if (deluge::project::is_drone(lengthened, length)) {
				// A drone note: the sequencer sustains it, so auditioning and MIDI may stop
				if (player != nullptr) {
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

	deluge::players::RowPlayer* player = deluge::players::row_player_to_write(*this, *noteRow);
	if (forcePos0) {
		if (player != nullptr) {
			player->set_ignore_note_ons_before(1);
		}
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
			if (player != nullptr) {
				player->set_ignore_note_ons_before(static_cast<uint32_t>(quantizedPos + 1));
			}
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
		noteRow->paramManager.ensureExpressionParamSetExists(); // If that fails, we'll return below.
	}

	// Or if we haven't been supplied MPE values, just check if this NoteRow already has MPE data, and only
	// if so, go and overwrite it here.
	else {
		mpeValuesOrNull = zeroMPEValues;
	}

	ParamCollectionSummary* mpeParamsSummary = noteRow->paramManager.getExpressionParamSetSummary();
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
	deluge::players::RowPlayer* player = deluge::players::row_player_to_write(*this, row);
	// Just about to pass the recorded note itself, or nothing to end: not ended here
	if ((player != nullptr && off < player->ignore_note_ons_before()) || row.notes().empty()) {
		return;
	}
	{
		if (const std::optional<RecordedNoteEnd> end = row.recorded_note_end(off, modelStack)) {
			deluge::edits::record_note_end(*modelStack->song, *this, row, *end, static_cast<uint8_t>(velocity));
		}
		if (player != nullptr) {
			player->set_ignore_note_ons_before(0);
		}
	}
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
		ExpressionParamSet* expressionParams = thisNoteRow->paramManager.getExpressionParamSet();
		if (expressionParams && expressionParams->params[0].isAutomated(*expressionParams->docForParam(0))) {
			return true;
		}
	}
	return false;
}

void InstrumentClip::incrementPos(ModelStackWithTimelineCounter* modelStack, int32_t numTicks) {
	Clip::incrementPos(modelStack, numTicks);

	player_.ticks_til_next_row_event() -= numTicks; // We're one tick closer to the next event...
	player_.rows_ticks_behind() += numTicks;

	if (player_.ticks_til_next_row_event() <= 0) {

		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			NoteRow* thisNoteRow = &noteRows[i];
			if (thisNoteRow->hasIndependentPlayPos()) {
				int32_t movement = player_.rows_ticks_behind();

				ModelStackWithNoteRow* modelStackWithNoteRow =
				    modelStack->addNoteRow(getNoteRowId(thisNoteRow, i), thisNoteRow);
				if (modelStackWithNoteRow->isCurrentlyPlayingReversed()) {
					movement = -movement;
				}
				if (deluge::players::RowPlayer* player = deluge::players::row_player_to_write(*this, *thisNoteRow)) {
					player->set_pos(player->pos() + movement);
				}
			}
		}
	}
}

/*
    for (int32_t i = 0; i < std::ssize(noteRows); i++) {
        NoteRow* thisNoteRow = &noteRows[i];
*/
