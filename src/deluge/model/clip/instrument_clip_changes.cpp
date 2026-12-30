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

// The clip's structural changes: a new instrument, a claimed output, its notes nudged a row up or down. Interaction
// only (no render path reaches them, check_placement proves it), so they run from SDRAM (sdram_sources.txt).

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "io/midi/midi_device.h"
#include "io/midi/midi_engine.h"
#include "memory/heaps.h"
#include "model/channel/instance_copy.h"
#include "model/channel/recording_changes.h"
#include "model/channel/take_repeats.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/note_regrouper.h"
#include "model/drum/drum_name.h"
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
#include "model/song/song.h"
#include "model/timeline_counter.h"
#include "modulation/arpeggiator.h"
#include "modulation/automation/record_events.h"
#include "modulation/automation/working_copies.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/params/staged_repeat.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/active_clip_sets.h"
#include "processing/players/clip_player.h"
#include "processing/players/param_reads.h"
#include "processing/players/player_block.h"
#include "processing/players/row_player.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/edit_keep_alive.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"
#include "util/exceptions.h"
import std.compat;
import deluge.base.text.number_format;
import deluge.base.text.ascii;
#include "model/drum/gate_drum.h" // IWYU pragma: keep — it makes GateDrums and passes them as Drum*; kit.h declares the class opaquely
#include "model/project_bridge/topology_bridge.h"
#include "playback/mode/playback_mode.h"
import deluge.midi.protocol;
import deluge.music.key_change;
import deluge.ui.gfx.color;
import deluge.base.contract;
import deluge.base.numeric.divide;
import deluge.serialization.version;
import deluge.serialization.value;
import deluge.note_devices.arp.params;

using namespace deluge::site::literals;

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
