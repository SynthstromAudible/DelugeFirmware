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

#include "model/instrument/kit.h"
#include "definitions_cxx.hpp"
#include "dsp/core/stereo_sample.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "instruments/classic/params.h"
#include "io/debug/log.h"
#include "io/midi/mapping_index.h"
#include "io/midi/mapping_index_stale.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "libdeluge/system.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/drum/non_audio_drum.h"
#include "model/edits/bend_range_for.h"
#include "model/fx/chain_codec.h"
#include "model/fx/chain_inputs.h"
#include "model/fx/stutter_gesture.h"
#include "model/instrument/kit_reconciler.h"
#include "model/note/note_row.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/midi_command.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/stem_export/stem_export.h"
#include "project/topology/topology.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/storage_manager.h"
#include "storage/value.h"
#include "storage/value_tree_deserializer.h"
#include "util/functions.h" // stringToInt (id-first drum peek)
#include "util/notify.h"
#include "util/sound_menu_open.h"
#include "util/structural_edit_probe.h"
#include <cstring>
#include <limits>
#include <variant>

namespace params = deluge::modulation::params;

namespace {
// Report a splice of a kit's drum list to the structural-edit probe (util/structural_edit_probe.h). Every splice runs
// inside an AudioExcludedSection, so nothing the render reaches through the list sees it half-relinked. The MIDI
// mapping index offers a row's bindings at its place in its kit, so a splice of a kit of the current song marks it
// stale. @p song is the kit's song when the caller knows it, else nullptr (taken to be the current song's): another
// song (one a load is building) is indexed once it is made current, which marks the index itself.
void noteDrumListEdit(const Song* song) {
	deluge::noteStructuralEdit(deluge::StructuralContainer::DRUM_LIST);
	deluge::bridge::mark_topology_dirty();
	if (song == nullptr || song == currentSong) {
		deluge::markMappingIndexStale();
	}
}
} // namespace

Kit::Kit() : Instrument(OutputType::KIT), arpeggiator(), defaultArpSettings() {
	defaultArpSettings.numOctaves = 1;
	firstDrum = nullptr;
}

void Kit::select_drum(Drum* drum) {
	selected_drum_ = drum;
	if (docOutput_ != nullptr) {
		docOutput_->selected_drum = drum != nullptr ? drum->id() : std::nullopt;
	}
}

void Kit::resolve_selected_drum() {
	if (docOutput_ != nullptr) {
		selected_drum_ = docOutput_->selected_drum ? drumWithId(*docOutput_->selected_drum) : nullptr;
	}
}

std::span<Drum* const> Kit::list_of(std::vector<Drum*>& scratch) const {
	scratch.clear();
	for (Drum* drum = firstDrum; drum != nullptr; drum = drum->next) {
		scratch.push_back(drum);
	}
	return scratch;
}

void Kit::relink_drums(std::span<Drum* const> drums, const Song& song) {
	bool same = true;
	const Drum* listed = firstDrum;
	for (const Drum* drum : drums) {
		same = same && listed == drum;
		listed = listed != nullptr ? listed->next : nullptr;
	}
	if (same && listed == nullptr) {
		return;
	}
	AudioExcludedSection section; // the render reaches this kit's drums: see noteDrumListEdit()
	noteDrumListEdit(&song);
	Drum** link = &firstDrum;
	for (Drum* drum : drums) {
		*link = drum;
		link = &drum->next;
	}
	*link = nullptr;
}

Kit::~Kit() {
#if ALPHA_OR_BETA_VERSION
	// A drum still in the rendering list here would be walked by the render after it is destroyed below.
	if (!renderingDrums.empty()) {
		FREEZE_WITH_ERROR("E462");
	}
#endif
	// Reset arpeggiator
	arpeggiator.reset();

	// A kit destroyed in a song drops its record (its rows' too) here, while its channel is alive: ~Output runs after
	// the channel is destroyed, and a record's removal hands the owner back what the record held.
	if (currentSong != nullptr && docOutput_ != nullptr) {
		currentSong->removeDocOutput(this);
		docOutput_ = nullptr;
	}

	// A kit destroyed in a song takes its rows' records with it (each sound row takes its state back first), as their
	// removal one by one does. Guarded as drumRemoved is: whole-song teardown drops the project wholesale.
	if (currentSong != nullptr) {
		for (Drum* drum = firstDrum; drum != nullptr; drum = drum->next) {
			if (drum->docDrum_ != nullptr) {
				currentSong->removeDocDrum(drum);
				drum->docDrum_ = nullptr;
			}
		}
	}

	// Delete all Drums
	while (firstDrum) {
		Drum* toDelete = firstDrum;
		firstDrum = firstDrum->next;

		void* toDealloc = dynamic_cast<void*>(toDelete);

		toDelete->~Drum();
		delugeDealloc(toDealloc);
	}
	deluge::model::endStutterIfStuttering(channel_.core());
}

Drum* Kit::getNextDrum(Drum* fromDrum) {
	if (fromDrum == nullptr) {
		return firstDrum;
	}
	else {
		return fromDrum->next;
	}
}

Drum* Kit::getPrevDrum(Drum* fromDrum) {
	if (fromDrum == firstDrum) {
		return nullptr;
	}

	Drum* thisDrum = firstDrum;
	while (thisDrum->next != fromDrum) {
		thisDrum = thisDrum->next;
	}
	return thisDrum;
}

bool Kit::writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) {

	Instrument::writeDataToFile(writer, clipForSavingOutputOnly, song);

	ParamManager* paramManager;
	// saving preset
	if (clipForSavingOutputOnly) {

		paramManager = &clipForSavingOutputOnly->paramManager;
	}
	// saving song
	else {
		paramManager = nullptr;

		// If no activeClip, that means no Clip has this Instrument, so there should be a backedUpParamManager that we
		// should use
		if (!activeClip) {
			paramManager = song->live.param_backup.getPreferablyWithClip(this, NULL);
		}
	}

	deluge::model::writeChainAttributes(writer, *effectsOwner());

	writer.writeOpeningTagEnd();
	// Attributes end

	// saving song
	if (!clipForSavingOutputOnly) {
		// A kit the song does not hold (one loaded outside it) has no table, so it writes its own input.
		if (!deluge::bridge::holdsOutput(*song, *this)) {
			midiInput.writeNoteToFile(writer, "MIDIInput");
		}
		else if (const deluge::project::Mapping* input =
		             song->project.mappings.find(deluge::project::TrackInputTarget{*id()})) {
			deluge::bridge::write_command(writer, "MIDIInput", input->source, MIDI_MESSAGE_NOTE);
		}
	}
	deluge::model::writeEffectTags(writer, *effectsOwner(), paramManager, clipForSavingOutputOnly == nullptr, song,
	                               ownControlsAddress());

	writer.writeArrayStart("soundSources"); // TODO: change this?
	int32_t selectedDrumIndex = -1;
	int32_t drumIndex = 0;

	Drum* newFirstDrum = nullptr;
	Drum** newLastDrum = &newFirstDrum;

	Clip* clipToTakeDrumOrderFrom = clipForSavingOutputOnly;
	if (!clipToTakeDrumOrderFrom) {
		clipToTakeDrumOrderFrom = song->getClipWithOutput(this, false, NULL);
	}

	// If we have a Clip to take the Drum order from...
	if (clipToTakeDrumOrderFrom) {
		// First, write Drums in the order of their NoteRows. Remove these drums from our list - we'll re-add them in a
		// moment, at the start, i.e. in the same order they appear in the file
		for (int32_t i = 0; i < std::ssize(((InstrumentClip*)clipToTakeDrumOrderFrom)->noteRows); i++) {
			NoteRow* thisNoteRow = &((InstrumentClip*)clipToTakeDrumOrderFrom)->noteRows[i];
			if (thisNoteRow->drum) {
				Drum* drum = thisNoteRow->drum;

				ParamManagerForTimeline* paramManagerForDrum = nullptr;

				// If saving Kit (not Song)
				if (clipForSavingOutputOnly) {
					paramManagerForDrum = &thisNoteRow->paramManager;
				}
				// Or if saving Song, we know there's a NoteRow, so no need to save the ParamManager

				writeDrumToFile(writer, drum, paramManagerForDrum, (clipForSavingOutputOnly == nullptr),
				                &selectedDrumIndex, &drumIndex, song);

				removeDrumFromLinkedList(drum);
				{
					AudioExcludedSection section; // the render reaches this kit's drums: see noteDrumListEdit()
					noteDrumListEdit(song);
					drum->next = nullptr;
					*newLastDrum = drum;
				}
				newLastDrum = &drum->next;
			}
		}
	}

	// Then, write remaining Drums (or all Drums in the case of saving Song) whose order we didn't take from a NoteRow
	Drum** prevPointer = &firstDrum;
	while (true) {

		Drum* thisDrum = *prevPointer;
		if (!thisDrum) {
			break;
		}

		ParamManager* paramManagerForDrum = nullptr;

		// If saving Kit (not song), only save Drums if some other NoteRow in the song has it - in which case, save as
		// "default" the params from that NoteRow
		if (clipForSavingOutputOnly) {
			D_PRINTLN("yup, clipForSavingOutputOnly");
			NoteRow* noteRow = song->findNoteRowForDrum(this, thisDrum);
			if (!noteRow) {
				goto moveOn;
			}
			paramManagerForDrum =
			    &noteRow->paramManager; // Of course there won't be one if it's a NonAudioDrum, but that's fine
		}

		// Or if saving song...
		else {
			// If no activeClip, this means we want to store all Drums
			// - and for SoundDrums, save as "default" any backedUpParamManagers (if none for a SoundDrum, definitely
			// skip it)
			if (!activeClip) {
				D_PRINTLN("nah, !activeClip");
				if (thisDrum->type == DrumType::SOUND) {
					paramManagerForDrum = song->live.param_backup.getPreferablyWithClip(*thisDrum, NULL);
					if (!paramManagerForDrum) {
						goto moveOn;
					}
				}
			}

			// Otherwise, if some Clip does have this Kit, then yes do save this Drum - with no ParamManager though
			else {

				// ... but, if no NoteRow has this Drum, we actually want to delete it now, so that its existence
				// doesn't affect drumIndexes!
				if (!song->findNoteRowForDrum(this, thisDrum)) {
					// findNoteRowForDrum() does not see the deleted clips the undo log keeps, and their rows still
					// name their drums so the deletion can be undone: undoing after this prune would restore a row
					// naming a freed drum. Discard the log first. It holds only detached clips, which the save walks
					// none of, and discarding it hands them to the render rather than freeing them here.
					if (song == currentSong) {
						actionLogger.deleteAllLogs();
					}

					{
						AudioExcludedSection section; // the render reaches this kit's drums: see noteDrumListEdit()
						noteDrumListEdit(song);
						*prevPointer = thisDrum->next;
					}

					if (thisDrum->type == DrumType::SOUND) {
						auto* soundDrum = static_cast<SoundDrum*>(thisDrum);
						song->live.param_backup.deleteFor(soundDrum);
						if (std::optional<uint32_t> drumId = thisDrum->id()) { // retire its tree stores
							song->project.backed_params.removeOwner(deluge::project::OwnerId::drum(*drumId));
						}

						// No NoteRow has this drum, so there is no note to stop. The render only ever reaches a drum
						// in this kit's renderingDrums: take it out before removing it, as
						// InstrumentClipView::deleteDrum and PresetLoadSession::swapKitRow do. Its voices are
						// ended by the render when it lets go of the retired drum, below.
						renderingDrums.remove(soundDrum);
						removeDrum(soundDrum);
						// Out of the kit for good: the render's let-go of the drum must not write back into
						// renderingDrums, which may be freed by then (SoundDrum::setSkippingRendering
						// skips a null kit). Erase again first: a sequencer note-on between the first erase and here
						// re-inserts the drum, and after this nothing can name it.
						renderingDrums.remove(soundDrum);
						soundDrum->kit = nullptr;
						AudioEngine::retire(soundDrum);
					}
					else {
						// MIDI and gate drums have no voices and are never in renderingDrums: there is
						// nothing for the render to let go of, so destroy them directly.
						drumRemoved(thisDrum);

						void* toDealloc = dynamic_cast<void*>(thisDrum);
						thisDrum->~Drum();
						delugeDealloc(toDealloc);
					}

					continue;
				}
			}
		}

		writeDrumToFile(writer, thisDrum, paramManagerForDrum, clipForSavingOutputOnly == nullptr, &selectedDrumIndex,
		                &drumIndex, song);

moveOn:
		prevPointer = &thisDrum->next;
	}

	writer.writeArrayEnding("soundSources");

	{
		AudioExcludedSection section; // the render reaches this kit's drums: see noteDrumListEdit()
		noteDrumListEdit(song);
		*newLastDrum = firstDrum;
		firstDrum = newFirstDrum;
	}
	// The save reorders the rows and drops those no clip plays: the records' rows follow
	if (song != nullptr) {
		if (deluge::project::Kit* rows = deluge::model::kit_record(*song, *this)) {
			deluge::model::RecordOperation operation{song};
			rows->rows.clear();
			for (const Drum* drum = firstDrum; drum != nullptr; drum = drum->next) {
				if (const std::optional<uint32_t> drum_id = drum->id()) {
					rows->rows.push_back(deluge::project::KitRow{.id = deluge::project::KitRowId{*drum_id}});
				}
			}
		}
	}

	if (selectedDrumIndex != -1) {
		writer.writeTag((char*)"selectedDrumIndex", selectedDrumIndex);
	}

	return true;
}

void Kit::writeDrumToFile(Serializer& writer, Drum* thisDrum, ParamManager* paramManagerForDrum, bool savingSong,
                          int32_t* selectedDrumIndex, int32_t* drumIndex, Song* song) {
	if (thisDrum == selected_drum()) {
		*selectedDrumIndex = *drumIndex;
	}

	// Lazily assign the drum's stable per-song serial identity on first song-save (see Drum::id), before it
	// writes its tags. Only within a song — a standalone kit/preset save carries no intra-song ids.
	if (savingSong && song != nullptr && !thisDrum->id().has_value()) {
		thisDrum->setId(song->generateNewDrumId());
	}

	thisDrum->writeToFile(writer, savingSong, paramManagerForDrum, song);
	(*drumIndex)++;
}

Error Kit::readFromFile(Deserializer& reader, Song* song, Clip* clip, int32_t readAutomationUpToPos) {
	const deluge::storage::Value* element = deluge::storage::treeReaderOf(reader).currentElement();
	if (element == nullptr) {
		return Error::FILE_CORRUPTED;
	}

	int32_t selectedDrumIndex = -1;

	ParamManagerForTimeline paramManager;

	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {

		if (!strcmp(tagName, "soundSources")) {
			reader.match('[');
			while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {
				DrumType drumType;

				if (!strcmp(tagName, "sample") || !strcmp(tagName, "synth") || !strcmp(tagName, "sound")) {
					drumType = DrumType::SOUND;
doReadDrum:
					reader.match('{');
					Error error = readDrumFromFile(reader, song, clip, drumType, readAutomationUpToPos);
					if (error != Error::NONE) {
						return error;
					}
					reader.match('}');             // Exit value.
					reader.exitTag(nullptr, true); // Exit box.
				}
				else if (!strcmp(tagName, "midiOutput")) {
					drumType = DrumType::MIDI;
					goto doReadDrum;
				}
				else if (!strcmp(tagName, "gateOutput")) {
					drumType = DrumType::GATE;
					goto doReadDrum;
				}
				else {
					reader.exitTag(tagName);
				}
			}
			reader.match(']');
			reader.exitTag("soundSources");
		}
		else if (!strcmp(tagName, "selectedDrumIndex")) {
			selectedDrumIndex = reader.readTagOrAttributeValueInt();
			reader.exitTag("selectedDrumIndex");
		}
		else if (!strcmp(tagName, "MIDIInput")) {
			midiInput.readNoteFromTree(*deluge::storage::treeReaderOf(reader).currentValue(), reader);
			reader.exitTag();
		}
		else {
			Error result = deluge::model::readEffectTag(reader, tagName, *effectsOwner(), &paramManager,
			                                            readAutomationUpToPos, &defaultArpSettings, nullptr, song);
			if (result == Error::NONE) {}
			else if (result != Error::RESULT_TAG_UNUSED) {
				return result;
			}
			else {
				if (Instrument::readTagFromFile(reader, tagName)) {}
				else {
					Error result = reader.tryReadingFirmwareTagFromFile(tagName, false);
					if (result != Error::NONE && result != Error::RESULT_TAG_UNUSED) {
						return result;
					}
					reader.exitTag(tagName);
				}
			}
		}
	}

	if (selectedDrumIndex != -1) {
		select_drum(getDrumFromIndex(selectedDrumIndex));
	}
	deluge::model::readEffectsFromElement(*effectsOwner(), *element, song->getInputTickMagnitude());

	if (paramManager.containsAnyMainParamCollections()) {
		song->live.param_backup.backUp(this, clip, &paramManager, true);
	}

	return Error::NONE;
}

Error Kit::readDrumFromFile(Deserializer& reader, Song* song, Clip* clip, DrumType drumType,
                            int32_t readAutomationUpToPos) {

	Drum* newDrum = StorageManager::createNewDrum(drumType);
	if (!newDrum) {
		return Error::INSUFFICIENT_RAM;
	}

	// Bind the drum to its DOM record BEFORE reading its tags, so the name/channel/note tag reads write straight into
	// the bound DocDrum. Peek the durable id from the tree node id-first (mirroring Song::readClipsFromFile) so
	// adoptDrum keys the record by the file id rather than minting a throwaway that the later "id" tag would orphan;
	// the element is the one a JSON reader has entered as well as the one an XML reader has just named. A drum with
	// no id (old song / standalone) mints one in adoptDrum.
	if (song != nullptr) {
		if (const deluge::storage::Value* drumNode = deluge::storage::treeReaderOf(reader).currentElement()) {
			if (const deluge::storage::Value* idNode = drumNode->find("id")) {
				newDrum->setId(static_cast<uint32_t>(stringToInt(idNode->str().c_str())));
			}
		}
		song->adoptDrum(newDrum);
	}

	Error error = newDrum->readFromFile(
	    reader, song, clip,
	    readAutomationUpToPos); // Will create and "back up" a new ParamManager if anything to read into it
	if (error != Error::NONE) {
		if (song != nullptr) {
			song->removeDocDrum(newDrum); // drop the DOM record adoptDrum created before freeing the drum
		}
		void* toDealloc = dynamic_cast<void*>(newDrum);
		newDrum->~Drum();
		delugeDealloc(toDealloc);
		return error;
	}
	addDrum(newDrum, song); // linked-list + kit assignment; the adoptDrum() inside is an idempotent no-op

	return Error::NONE;
}

deluge::storage::Walk Kit::walkSampleDemands(deluge::storage::SampleLoadVisitor& visitor) {
	// A kit read on its own also looks for its samples in its own folder. Within a song's load, in the song's.
	visitor.beginInstrumentScope(dirPath, name, ThingType::KIT, deluge::storage::ScopeRule::WhenReading);
	AudioEngine::logAction("Kit::loadAllSamples");
	deluge::storage::Walk walk = deluge::storage::Walk::Continue;
	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		if (visitor.drumCheckpoint() == deluge::storage::Walk::Stop
		    || thisDrum->walkSampleDemands(visitor) == deluge::storage::Walk::Stop) {
			walk = deluge::storage::Walk::Stop;
			break;
		}
	}
	visitor.endInstrumentScope();

	return walk;
}

// Caller must check that there is an activeClip.
deluge::storage::Walk Kit::walkCrucialSampleDemands(deluge::storage::SampleLoadVisitor& visitor) {
	visitor.beginInstrumentScope(dirPath, name, ThingType::KIT, deluge::storage::ScopeRule::Always);
	AudioEngine::logAction("Kit::loadCrucialSamplesOnly");
	for (int32_t i = 0; i < std::ssize(((InstrumentClip*)activeClip)->noteRows); i++) {
		NoteRow* thisNoteRow = &((InstrumentClip*)activeClip)->noteRows[i];
		if (!thisNoteRow->muted() && !thisNoteRow->hasNoNotes() && thisNoteRow->drum) {
			(void)thisNoteRow->drum->walkSampleDemands(visitor); // Why don't we deal with the error?
		}
	}
	visitor.endInstrumentScope();

	return deluge::storage::Walk::Continue;
}

void Kit::addDrum(Drum* newDrum, Song* adoptSong) {
	newDrum->kit = this;
	Song* song = adoptSong != nullptr ? adoptSong : currentSong;
	// A kit the records hold rows for gains the drum as a row: its record first, then the row, which the reconciler
	// gives the drum (handed to it through the hibernation); what the drum brings arrives once it is in the list
	if (song != nullptr && deluge::model::kit_record(*song, *this) != nullptr) {
		song->adoptDrum(newDrum, false);
		if (const std::optional<uint32_t> drum_id = newDrum->id()) {
			const deluge::project::KitRowId row{*drum_id};
			song->live.drum_hibernation.keep(row, newDrum); // first: the write's end reconciles, and takes it
			{
				deluge::model::RecordOperation operation{song};
				deluge::project::Kit& rows = *deluge::model::kit_record(*song, *this);
				if (!std::ranges::contains(rows.rows, row, &deluge::project::KitRow::id)) {
					rows.rows.push_back(deluge::project::KitRow{.id = row});
				}
			}
			deluge::model::reconcile_kit(*song, *this); // inside an outer write, the drum is linked now all the same
			song->drum_arrived(*newDrum);
			return;
		}
	}
	Drum** prevPointer = &firstDrum;
	while (*prevPointer != nullptr) {
		prevPointer = &((*prevPointer)->next);
	}
	{
		AudioExcludedSection section; // the render reaches this kit's drums: see noteDrumListEdit()
		noteDrumListEdit(adoptSong);
		*prevPointer = newDrum;
	}

	newDrum->kit = this;

	// Bind the drum to its DOM structural record. Idempotent — during load the drum is (re)bound by
	// assignMissingIds against the loading song, so this hook is for runtime-created drums. Bind into the song that
	// owns this kit (`adoptSong`, threaded through by the load callers) rather than the ambient `currentSong`, which
	// during a load-while-another-song-plays is still the *previous* song. Runtime callers pass nullptr and fall back
	// to `currentSong` (correct at runtime). Guarded for null (early boot / whole-song teardown), mirroring the DOM
	// binding's other call sites.
	Song* songForAdopt = (adoptSong != nullptr) ? adoptSong : currentSong;
	if (songForAdopt != nullptr) {
		songForAdopt->adoptDrum(newDrum);
	}
}

void Kit::removeDrumFromKitArpeggiator(int32_t drumIndex) {
	arpeggiator.removeDrumIndex(getArpSettings(), drumIndex);
}

void Kit::removeDrum(Drum* drum) {
	// A kit the records hold rows for loses the row; the reconciler detaches the drum, which the caller takes back
	if (currentSong != nullptr && drum->id().has_value() && deluge::model::kit_record(*currentSong, *this) != nullptr) {
		const deluge::project::KitRowId row{*drum->id()};
		{
			deluge::model::RecordOperation operation{currentSong};
			deluge::project::Kit& rows = *deluge::model::kit_record(*currentSong, *this);
			std::erase_if(rows.rows, [&](const deluge::project::KitRow& r) { return r.id == row; });
		}
		deluge::model::reconcile_kit(*currentSong, *this);
		(void)currentSong->live.drum_hibernation.take(row);
		drumRemoved(drum);
		return;
	}
	removeDrumFromLinkedList(drum);
	drumRemoved(drum);
}

void Kit::removeDrumFromLinkedList(Drum* drum) {
	Drum** prevPointer = &firstDrum;
	while (*prevPointer) {
		if (*prevPointer == drum) {
			AudioExcludedSection section; // the render reaches this kit's drums: see noteDrumListEdit()
			noteDrumListEdit(nullptr);
			*prevPointer = drum->next;
			return;
		}
		prevPointer = &((*prevPointer)->next);
	}
}

void Kit::drumRemoved(Drum* drum) {
	// Drop the drum's DOM structural record on genuine removal. Guarded on currentSong && docDrum_ so
	// whole-song teardown (currentSong nulled first, the project destroyed wholesale) does no per-drum removal.
	if (currentSong != nullptr && drum->docDrum_ != nullptr) {
		currentSong->removeDocDrum(drum);
		drum->docDrum_ = nullptr;
	}

	// The runtime lets go of the drum; the record's selection is the model's, which a rebuilt drum takes back
	if (selected_drum_ == drum) {
		selected_drum_ = nullptr;
	}

	// The Drum is usually about to be deallocated, so it must not stay in the render list, or
	// renderContent() would use it after it's freed. Remove it in all builds.
	if (drum->type == DrumType::SOUND && renderingDrums.contains(static_cast<SoundDrum*>(drum))) {
		if constexpr (ALPHA_OR_BETA_VERSION) {
			FREEZE_WITH_ERROR("E321");
		}
		renderingDrums.remove(static_cast<SoundDrum*>(drum));
	}
}

Drum* Kit::getFirstUnassignedDrum(InstrumentClip* clip) {
	for (Drum* thisDrum = firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
		if (!clip->getNoteRowForDrum(thisDrum)) {
			return thisDrum;
		}
	}

	return nullptr;
}

int32_t Kit::getDrumIndex(Drum* drum) {
	int32_t index = 0;
	Drum* thisDrum;
	for (thisDrum = firstDrum; thisDrum && thisDrum != drum; thisDrum = thisDrum->next) {
		index++;
	}
	return thisDrum ? index : -1;
}

Drum* Kit::getDrumFromIndex(int32_t index) {
	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		if (index == 0) {
			return thisDrum;
		}
		index--;
	}

	// Drum not found. Just return the first one
	return firstDrum;
}

Drum* Kit::getDrumFromIndexAllowNull(int32_t index) {
	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		if (index == 0) {
			return thisDrum;
		}
		index--;
	}

	// Drum not found, return nullptr
	return nullptr;
}

Drum* Kit::drumWithId(uint32_t id) const {
	for (Drum* thisDrum = firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
		if (thisDrum->id() == id) {
			return thisDrum;
		}
	}
	return nullptr;
}

Drum* Kit::getDrumFromName(std::string_view name, bool onlyIfNoNoteRow) {
	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {

		if (onlyIfNoNoteRow && thisDrum->noteRowAssignedTemp) {
			continue;
		}

		if (deluge::string::caselessEquals(name, thisDrum->name())) {
			return thisDrum;
		}
	}

	return nullptr;
}

void Kit::cutAllSound() {
	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		thisDrum->killAllVoices();
	}
}

// Beware - unlike usual, modelStack, a ModelStackWithThreeMainThings*,  might have a NULL timelineCounter
bool Kit::renderContent(ModelStackWithTimelineCounter* modelStack, std::span<StereoSample> buffer,
                        int32_t* bufferToTransferTo, deluge::dsp::Q<31>* reverbBuffer,
                        deluge::model::RenderAdjustments& adjustments, int32_t sideChainHitPending,
                        bool shouldLimitDelayFeedback, bool isClipActive, int32_t amplitudeAtStart,
                        int32_t amplitudeAtEnd) {
	bool rendered = false;
	// Render Drums. The walk copes with a drum that stops rendering (leaves the list) as it renders, and with one whose
	// render removes the next (see RenderingDrums::walk).
	renderingDrums.walk([&](SoundDrum* soundDrum) {
		Drum* thisDrum = soundDrum;

		// Only SoundDrums may be in this list - don't render anything else as one
		if (thisDrum->type != DrumType::SOUND) {
			if constexpr (ALPHA_OR_BETA_VERSION) {
				FREEZE_WITH_ERROR("E253");
			}
			return;
		}

		if (ALPHA_OR_BETA_VERSION && soundDrum->skippingRendering) {
			FREEZE_WITH_ERROR("E254");
		}

		ParamManager* drumParamManager;
		NoteRow* thisNoteRow = nullptr;
		int32_t noteRowIndex;

		if (activeClip) {
			thisNoteRow = ((InstrumentClip*)activeClip)->getNoteRowForDrum(thisDrum, &noteRowIndex);

			// If a new Clip had just launched on this Kit, but an old Drum was still sounding which isn't present in
			// the new Clip. In a perfect world, maybe we'd instead have it check and cut the voice / Drum on switch.
			// This used to be E255
			if (!thisNoteRow) {
				soundDrum->killAllVoices();
				return;
			}
			drumParamManager = &thisNoteRow->paramManager;
		}

		else {
			drumParamManager = modelStack->song->live.param_backup.getPreferablyWithClip(soundDrum, NULL);
		}

		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStack->addNoteRow(noteRowIndex, thisNoteRow)->addOtherTwoThings(soundDrum, drumParamManager);

		// According to our volume, we tell Drums to send less reverb
		soundDrum->render(modelStackWithThreeMainThings, buffer, reverbBuffer, sideChainHitPending,
		                  adjustments.reverbAmount(), shouldLimitDelayFeedback, adjustments.pitch(), nullptr);
		rendered = true;
	});

	// Tick ParamManagers
	if (playbackHandler.isEitherClockActive() && !playbackHandler.ticksLeftInCountIn && isClipActive) {

		NoteRowVector* noteRows = &((InstrumentClip*)activeClip)->noteRows;

		for (int32_t i = 0; i < std::ssize(*noteRows); i++) {
			NoteRow* thisNoteRow = &(*noteRows)[i];

			// Just don't bother ticking other ones for now - their MPE doesn't need to interpolate.
			if (thisNoteRow->drum && thisNoteRow->drum->type == DrumType::SOUND) {

				// No time to call the proper function and do error checking, sorry.
				ParamCollectionSummary* patchedParamsSummary = &thisNoteRow->paramManager.summaries[1];

				bool anyInterpolating = false;
				if constexpr (deluge::modulation::params::kNumParams > 64) {
					anyInterpolating = patchedParamsSummary->whichParamsAreInterpolating[0]
					                   || patchedParamsSummary->whichParamsAreInterpolating[1]
					                   || patchedParamsSummary->whichParamsAreInterpolating[2];
				}
				else {
					anyInterpolating = patchedParamsSummary->whichParamsAreInterpolating[0]
					                   || patchedParamsSummary->whichParamsAreInterpolating[1];
				}
				if (anyInterpolating) {
yesTickParamManager:
					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    modelStack->addNoteRow(i, thisNoteRow)
					        ->addOtherTwoThings((SoundDrum*)thisNoteRow->drum, &thisNoteRow->paramManager);
					thisNoteRow->paramManager.tickSamples(buffer.size(), modelStackWithThreeMainThings);
					continue;
				}

				// Try other options too.

				// No time to call the proper function and do error checking, sorry.
				ParamCollectionSummary* unpatchedParamsSummary = &thisNoteRow->paramManager.summaries[0];
				if constexpr (deluge::instruments::classic::kParamBlocks[1].count > 32) {
					if (unpatchedParamsSummary->whichParamsAreInterpolating[0]
					    || unpatchedParamsSummary->whichParamsAreInterpolating[1]) {
						goto yesTickParamManager;
					}
				}
				else {
					if (unpatchedParamsSummary->whichParamsAreInterpolating[0]) {
						goto yesTickParamManager;
					}
				}

				// No time to call the proper function and do error checking, sorry.
				ParamCollectionSummary* patchCablesSummary = &thisNoteRow->paramManager.summaries[2];
				if constexpr (kMaxNumPatchCables > 32) {
					if (patchCablesSummary->whichParamsAreInterpolating[0]
					    || patchCablesSummary->whichParamsAreInterpolating[1]) {
						goto yesTickParamManager;
					}
				}
				else {
					if (patchCablesSummary->whichParamsAreInterpolating[0]) {
						goto yesTickParamManager;
					}
				}

				// The arp's params interpolate as the unpatched ones do.
				if (ParamCollectionSummary* arpSummary = thisNoteRow->paramManager.getArpParamSetSummary();
				    arpSummary != nullptr && arpSummary->whichParamsAreInterpolating[0]) {
					goto yesTickParamManager;
				}

				ParamCollectionSummary* expressionParamsSummary =
				    thisNoteRow->paramManager.getExpressionParamSetSummary();
				if constexpr (kNumExpressionDimensions > 32) {
					if (expressionParamsSummary->whichParamsAreInterpolating[0]
					    || expressionParamsSummary->whichParamsAreInterpolating[1]) {
						goto yesTickParamManager;
					}
				}
				else {
					if (expressionParamsSummary->whichParamsAreInterpolating[0]) {
						goto yesTickParamManager;
					}
				}
				// Was that right? Until Jan 2022 I didn't have it checking for expression params automation here for
				// some reason...
			}
		}
	}
	return rendered;
}

void Kit::renderOutput(ModelStack* modelStack, std::span<StereoSample> output, deluge::dsp::Q<31>* reverbBuffer,
                       int32_t reverbAmountAdjust, int32_t sideChainHitPending, bool shouldLimitDelayFeedback,
                       bool isClipActive) {

	ParamManager* paramManager = getParamManager(modelStack->song);

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(activeClip);
	// Beware - modelStackWithThreeMainThings might have a NULL timelineCounter

	// Kit arp, get arp settings, perform setup and render arp pre-output
	setupAndRenderArpPreOutput(modelStackWithTimelineCounter, paramManager, output);

	// if you're exporting drum stems and includeKitFX configuration setting is disabled
	// render kit row without kit affect entire FX (but leave in kit affect entire pitch adjustment)
	if (stemExport.processStarted && (stemExport.currentStemExportType == StemExportType::DRUM)
	    && !stemExport.includeKitFX) [[unlikely]] {
		deluge::model::RenderAdjustments adjustments = channel_.bypassAdjustments(*paramManager, reverbAmountAdjust);
		channel_.rendered_last_time =
		    renderContent(modelStackWithTimelineCounter, output, nullptr, reverbBuffer, adjustments,
		                  sideChainHitPending, shouldLimitDelayFeedback, isClipActive, 134217728, 134217728);
	}
	// render kit row with kit affect entire FX
	else {
		channel_.render(modelStackWithTimelineCounter, *paramManager, output,
		                {.reverb_buffer = reverbBuffer,
		                 .reverb_amount_adjust = reverbAmountAdjust,
		                 .side_chain_hit_pending = sideChainHitPending,
		                 .should_limit_delay_feedback = shouldLimitDelayFeedback,
		                 .is_clip_active = isClipActive,
		                 .output_type = OutputType::KIT,
		                 .recorder = recorder,
		                 .tick_owner = this},
		                [&](const deluge::model::ContentBlock& c) {
			                return renderContent(modelStackWithTimelineCounter, c.buffer, nullptr, c.reverb_buffer,
			                                     *c.adjustments, c.side_chain_hit_pending,
			                                     c.should_limit_delay_feedback, c.is_clip_active, 134217728, 134217728);
		                });
	}

	// For Midi and Gate rows, we need to call the render method of the arpeggiator post-output
	renderNonAudioArpPostOutput(output);
}

namespace {
/// @brief Give the kit's own arp its arp set's values for this block, less those the kit's arp does not play (so a
///        followed CC cannot move them).
void playKitArpValues(ArpeggiatorSettings& arp, ParamManager& paramManager) {
	arp.values = paramManager.getArpParamSet()->values();         // every kit's manager holds its arp's set
	constexpr int32_t kOff = std::numeric_limits<int32_t>::min(); // an unsigned field's 0
	arp.values.set(deluge::arp::param::kChordPolyphony, kOff);
	arp.values.set(deluge::arp::param::kChordProbability, kOff);
	arp.values.set(deluge::arp::param::kSpreadOctave, kOff);
}
} // namespace

void Kit::setupAndRenderArpPreOutput(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                     ParamManager* paramManager, std::span<StereoSample> output) {
	ArpeggiatorSettings* arpSettings = getArpSettings();
	if (arpSettings == nullptr) {
		return;
	}
	playKitArpValues(*arpSettings, *paramManager);

	if (arpSettings->mode != ArpMode::OFF) {
		uint32_t gateThreshold = arpSettings->values.unsigned_word(deluge::arp::param::kGate);
		// The kit's arp set holds the rate as the knob, Q31 (playKitArpValues copied the same word).
		uint32_t phaseIncrement = arpSettings->getPhaseIncrement(ArpeggiatorSettings::rate_from_knob(
		    paramManager->getArpParamSet()->getKnob(static_cast<int32_t>(deluge::arp::param::kRate.value))));

		ArpReturnInstruction kitInstruction;
		arpeggiator.render(arpSettings, &kitInstruction, output.size(), gateThreshold, phaseIncrement);

		if (kitInstruction.glideNoteCodeOffPostArp[0] != ARP_NOTE_NONE) {
			// Glide note off
			if (kitInstruction.glideNoteCodeOffPostArp[0] < std::ssize(((InstrumentClip*)activeClip)->noteRows)) {
				NoteRow* thisNoteRow =
				    &((InstrumentClip*)activeClip)->noteRows[kitInstruction.glideNoteCodeOffPostArp[0]];
				if (thisNoteRow->drum != nullptr) {
					// Reset invertReverse for drum arpeggiator (done for every noteOff)
					thisNoteRow->drum->arpeggiator.invertReversedFromKitArp = false;
					// Do row note off
					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    modelStackWithTimelineCounter
					        ->addNoteRow(kitInstruction.glideNoteCodeOffPostArp[0], thisNoteRow)
					        ->addOtherTwoThings(deluge::model::owner_of(*thisNoteRow->drum),
					                            &thisNoteRow->paramManager);
					thisNoteRow->drum->noteOff(modelStackWithThreeMainThings);
				}
			}
		}
		if (kitInstruction.noteCodeOffPostArp[0] != ARP_NOTE_NONE) {
			// Normal note off
			if (kitInstruction.noteCodeOffPostArp[0] < std::ssize(((InstrumentClip*)activeClip)->noteRows)) {
				NoteRow* thisNoteRow = &((InstrumentClip*)activeClip)->noteRows[kitInstruction.noteCodeOffPostArp[0]];
				if (thisNoteRow->drum != nullptr) {
					// Reset invertReverse for drum arpeggiator (done for every noteOff)
					thisNoteRow->drum->arpeggiator.invertReversedFromKitArp = false;
					// Do row note off
					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    modelStackWithTimelineCounter->addNoteRow(kitInstruction.noteCodeOffPostArp[0], thisNoteRow)
					        ->addOtherTwoThings(deluge::model::owner_of(*thisNoteRow->drum),
					                            &thisNoteRow->paramManager);
					thisNoteRow->drum->noteOff(modelStackWithThreeMainThings);
				}
			}
		}
		if (kitInstruction.arpNoteOn != nullptr && kitInstruction.arpNoteOn->noteCodeOnPostArp[0] != ARP_NOTE_NONE) {
			// Note on
			if (kitInstruction.arpNoteOn->noteCodeOnPostArp[0] < std::ssize(((InstrumentClip*)activeClip)->noteRows)) {
				NoteRow* thisNoteRow =
				    &((InstrumentClip*)activeClip)->noteRows[kitInstruction.arpNoteOn->noteCodeOnPostArp[0]];
				if (thisNoteRow->drum != nullptr) {
					// Set the invertReverse flag for the drum arpeggiator
					thisNoteRow->drum->arpeggiator.invertReversedFromKitArp = kitInstruction.invertReversed;
					// Do row note on
					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    modelStackWithTimelineCounter
					        ->addNoteRow(kitInstruction.arpNoteOn->noteCodeOnPostArp[0], thisNoteRow)
					        ->addOtherTwoThings(deluge::model::owner_of(*thisNoteRow->drum),
					                            &thisNoteRow->paramManager);
					thisNoteRow->drum->noteOn(modelStackWithThreeMainThings, kitInstruction.arpNoteOn->velocity,
					                          kitInstruction.arpNoteOn->mpeValues, 0, kitInstruction.sampleSyncLengthOn,
					                          0, 0);
					kitInstruction.arpNoteOn->noteStatus[0] = ArpNoteStatus::PLAYING;
				}
			}
		}
	}
}

ArpeggiatorSettings* Kit::getArpSettings(InstrumentClip* clip) {
	if (clip != nullptr) {
		return &clip->arpSettings;
	}
	else if (activeClip != nullptr) {
		return &((InstrumentClip*)activeClip)->arpSettings;
	}
	else {
		return nullptr;
	}
}

void Kit::renderNonAudioArpPostOutput(std::span<StereoSample> output) {
	if (activeClip == nullptr) {
		return;
	}
	for (int32_t i = 0; i < std::ssize(((InstrumentClip*)activeClip)->noteRows); i++) {
		NoteRow* thisNoteRow = &((InstrumentClip*)activeClip)->noteRows[i];
		// For Midi and Gate rows, we need to call the render method of the arpeggiator
		if (thisNoteRow->drum == nullptr) {
			continue;
		}
		if (thisNoteRow->drum->type != DrumType::MIDI && thisNoteRow->drum->type != DrumType::GATE) {
			continue;
		}

		NonAudioDrum* nonAudioDrum = (NonAudioDrum*)thisNoteRow->drum;
		// The row's arp plays its own set's values.
		if (const ArpParamSet* rowArp = thisNoteRow->paramManager.getArpParamSet()) {
			nonAudioDrum->arpSettings.values = rowArp->values();
		}

		if (nonAudioDrum->arpSettings.mode != ArpMode::OFF) {
			uint32_t gateThreshold = nonAudioDrum->arpSettings.values.unsigned_word(deluge::arp::param::kGate);
			// The arp's stored rate word is the knob, Q31.
			uint32_t phaseIncrement = nonAudioDrum->arpSettings.getPhaseIncrement(ArpeggiatorSettings::rate_from_knob(
			    deluge::dsp::Q<31>::from_raw(nonAudioDrum->arpSettings.values[deluge::arp::param::kRate])));

			ArpReturnInstruction instruction;
			nonAudioDrum->arpeggiator.render(&nonAudioDrum->arpSettings, &instruction, output.size(), gateThreshold,
			                                 phaseIncrement);
			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				if (instruction.glideNoteCodeOffPostArp[n] == ARP_NOTE_NONE) {
					break;
				}
				nonAudioDrum->noteOffPostArp(instruction.glideNoteCodeOffPostArp[n]);
			}
			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				if (instruction.noteCodeOffPostArp[n] == ARP_NOTE_NONE) {
					break;
				}
				nonAudioDrum->noteOffPostArp(instruction.noteCodeOffPostArp[n]);
			}
			if (instruction.arpNoteOn != nullptr) {
				for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
					if (instruction.arpNoteOn->noteCodeOnPostArp[n] == ARP_NOTE_NONE) {
						break;
					}
					nonAudioDrum->noteOnPostArp(instruction.arpNoteOn->noteCodeOnPostArp[n], instruction.arpNoteOn, n);
					instruction.arpNoteOn->noteStatus[n] = ArpNoteStatus::PLAYING;
				}
			}
		}
	}
}

void Kit::beenEdited(bool shouldMoveToEmptySlot) {
	if (activeClip) {
		defaultArpSettings.cloneFrom(&((InstrumentClip*)activeClip)->arpSettings);
	}
	Instrument::beenEdited(shouldMoveToEmptySlot);
}

void Kit::choke() {
	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		thisDrum->choke(nullptr);
	}
}

void Kit::resyncLFOs(bool reset_state) {
	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		if (thisDrum && thisDrum->type == DrumType::SOUND) {
			((SoundDrum*)thisDrum)->resyncGlobalLFOs(reset_state);
		}
	}
}

// newName must be allowed to be edited by this function
Error Kit::makeDrumNameUnique(std::string* name, int32_t startAtNumber) {

	D_PRINTLN("making unique newName:");

	int32_t originalLength = name->size();

	do {
		char numberString[12];
		intToString(startAtNumber, numberString);
		(*name).resize(originalLength);
		(*name).append(numberString);
		startAtNumber++;
	} while (getDrumFromName(name->c_str()));

	return Error::NONE;
}

void Kit::setupWithoutActiveClip(ModelStack* modelStack) {

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(nullptr);

	setupPatching(modelStackWithTimelineCounter);

	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		if (thisDrum->type == DrumType::SOUND) {

			SoundDrum* soundDrum = (SoundDrum*)thisDrum;

			ParamManager* paramManager =
			    modelStackWithTimelineCounter->song->live.param_backup.getPreferablyWithClip(soundDrum, nullptr);
			if (!paramManager) {
				FREEZE_WITH_ERROR("E174");
			}

			soundDrum->performInitialPatching(
			    soundDrum->matrixBlock(*(ParamManagerForTimeline*)paramManager, Sound::PresetGather::ALL));
		}
	}

	Instrument::setupWithoutActiveClip(modelStack);
}

// Accepts a ModelStack with NULL TimelineCounter
void Kit::setupPatching(ModelStackWithTimelineCounter* modelStack) {

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounterAllowNull();

	if (clip) {
		for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
			NoteRow* thisNoteRow = &clip->noteRows[i];
			if (thisNoteRow->drum && thisNoteRow->drum->type == DrumType::SOUND) {

				SoundDrum* soundDrum = (SoundDrum*)thisNoteRow->drum;

				ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
				    modelStack->addNoteRow(i, thisNoteRow)->addOtherTwoThings(soundDrum, &thisNoteRow->paramManager);

				soundDrum->ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(modelStackWithThreeMainThings);

				ModelStackWithParamCollection* modelStackWithParamCollection =
				    modelStackWithThreeMainThings->addParamCollectionSummary(
				        thisNoteRow->paramManager.getPatchCableSetSummary());
				((PatchCableSet*)modelStackWithParamCollection->paramCollection)
				    ->setupPatching(deluge::model::sound_of(modelStackWithParamCollection->owner),
				                    *modelStackWithParamCollection->paramManager);
			}
		}
	}

	else {
		for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
			if (thisDrum->type == DrumType::SOUND) {

				SoundDrum* soundDrum = (SoundDrum*)thisDrum;

				ParamManager* paramManager =
				    modelStack->song->live.param_backup.getPreferablyWithClip(soundDrum, nullptr);
				if (!paramManager) {
					FREEZE_WITH_ERROR("E172");
				}

				soundDrum->ensureInaccessibleParamPresetValuesWithoutKnobsAreZeroWithMinimalDetails(
				    (ParamManagerForTimeline*)paramManager, modelStack->song);

				ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
				    modelStack->addOtherTwoThingsButNoNoteRow(soundDrum, paramManager);
				ModelStackWithParamCollection* modelStackWithParamCollection =
				    modelStackWithThreeMainThings->addParamCollectionSummary(paramManager->getPatchCableSetSummary());

				((PatchCableSet*)modelStackWithParamCollection->paramCollection)
				    ->setupPatching(deluge::model::sound_of(modelStackWithParamCollection->owner),
				                    *modelStackWithParamCollection->paramManager);
			}
		}
	}
}

bool Kit::setActiveClip(ModelStackWithTimelineCounter* modelStack, PgmChangeSend maySendMIDIPGMs) {
	bool clipChanged = Instrument::setActiveClip(modelStack, maySendMIDIPGMs);

	if (clipChanged) {

		resetDrumTempValues();
		if (modelStack) {
			NoteRowVector* noteRows = &((InstrumentClip*)modelStack->getTimelineCounter())->noteRows;
			for (int32_t i = 0; i < std::ssize(*noteRows); i++) {
				NoteRow* thisNoteRow = &(*noteRows)[i];

				if (thisNoteRow->drum) { // In a perfect world we'd do this for every Drum, even any without NoteRows in
					                     // new Clip, but meh this'll be fine

					thisNoteRow->drum->noteRowAssignedTemp = true;
					thisNoteRow->drum->earlyNoteVelocity = 0;

					if (thisNoteRow->drum->type == DrumType::SOUND) {

						SoundDrum* soundDrum = (SoundDrum*)thisNoteRow->drum;

						soundDrum->performInitialPatching(
						    soundDrum->matrixBlock(thisNoteRow->paramManager, Sound::PresetGather::ALL));
					}
				}
			}
		}
		for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
			if (!thisDrum->noteRowAssignedTemp) {
				thisDrum->drumWontBeRenderedForAWhile();
			}
		}

		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	}
	return clipChanged;
}

void Kit::prepareForHibernationOrDeletion() {
	deluge::model::chainWontRender(*effectsOwner());

	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		thisDrum->prepareForHibernation();
	}
}

void Kit::deleteBackedUpParamManagers(Song* song) {
	song->live.param_backup.deleteFor(this);
	// Retire the kit's clip-level-FX tree stores (keyed by Output::id) and, below, each
	// SoundDrum's per-drum stores (keyed by Drum::id), mirroring the param_backup purges. See
	// SoundInstrument::deleteBackedUpParamManagers for the safety rationale. No-op when never saved (no id).
	if (std::optional<uint32_t> ownId = id()) {
		song->project.backed_params.removeOwner(deluge::project::OwnerId::instrument(*ownId));
	}

	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		if (thisDrum->type == DrumType::SOUND) {
			song->live.param_backup.deleteFor(*thisDrum);
			if (std::optional<uint32_t> drumId = thisDrum->id()) {
				song->project.backed_params.removeOwner(deluge::project::OwnerId::drum(*drumId));
			}
		}
	}
}

// Returns num ticks til next arp event
int32_t Kit::doTickForwardForArp(ModelStack* modelStack, int32_t currentPos) {
	if (!activeClip) {
		return 2147483647;
	}

	bool clipIsActive = modelStack->song->isClipActive(activeClip);

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(activeClip);

	int32_t ticksTilNextArpEvent = 2147483647;

	// kit arp

	ParamManager* paramManager = getParamManager(modelStack->song);

	ArpeggiatorSettings* arpSettings = getArpSettings();

	playKitArpValues(*arpSettings, *paramManager);

	ArpReturnInstruction kitInstruction;
	int32_t ticksTilNextKitArpEvent =
	    arpeggiator.doTickForward(arpSettings, &kitInstruction, currentPos, activeClip->currentlyPlayingReversed);

	if (kitInstruction.glideNoteCodeOffPostArp[0] != ARP_NOTE_NONE) {
		// Glide note off
		if (kitInstruction.glideNoteCodeOffPostArp[0] < std::ssize(((InstrumentClip*)activeClip)->noteRows)) {
			NoteRow* thisNoteRow = &((InstrumentClip*)activeClip)->noteRows[kitInstruction.glideNoteCodeOffPostArp[0]];
			if (thisNoteRow->drum != nullptr) {
				// reset invertReverse for drum arpeggiator (done for every noteOff)
				thisNoteRow->drum->arpeggiator.invertReversedFromKitArp = false;
				// Do row note off
				ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
				    modelStackWithTimelineCounter->addNoteRow(kitInstruction.glideNoteCodeOffPostArp[0], thisNoteRow)
				        ->addOtherTwoThings(deluge::model::owner_of(*thisNoteRow->drum), &thisNoteRow->paramManager);
				thisNoteRow->drum->noteOff(modelStackWithThreeMainThings);
			}
		}
	}
	if (kitInstruction.noteCodeOffPostArp[0] != ARP_NOTE_NONE) {
		// Normal note off
		if (kitInstruction.noteCodeOffPostArp[0] < std::ssize(((InstrumentClip*)activeClip)->noteRows)) {
			NoteRow* thisNoteRow = &((InstrumentClip*)activeClip)->noteRows[kitInstruction.noteCodeOffPostArp[0]];
			if (thisNoteRow->drum != nullptr) {
				// reset invertReverse for drum arpeggiator (done for every noteOff)
				thisNoteRow->drum->arpeggiator.invertReversedFromKitArp = false;
				// Do row note off
				ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
				    modelStackWithTimelineCounter->addNoteRow(kitInstruction.noteCodeOffPostArp[0], thisNoteRow)
				        ->addOtherTwoThings(deluge::model::owner_of(*thisNoteRow->drum), &thisNoteRow->paramManager);
				thisNoteRow->drum->noteOff(modelStackWithThreeMainThings);
			}
		}
	}
	if (kitInstruction.arpNoteOn != nullptr && kitInstruction.arpNoteOn->noteStatus[0] == ArpNoteStatus::PENDING
	    && kitInstruction.arpNoteOn->noteCodeOnPostArp[0] != ARP_NOTE_NONE) {
		// Note on
		if (kitInstruction.arpNoteOn->noteCodeOnPostArp[0] < std::ssize(((InstrumentClip*)activeClip)->noteRows)) {
			NoteRow* thisNoteRow =
			    &((InstrumentClip*)activeClip)->noteRows[kitInstruction.arpNoteOn->noteCodeOnPostArp[0]];
			if (thisNoteRow->drum != nullptr) {
				// Set the invertReverse flag for the drum arpeggiator
				thisNoteRow->drum->arpeggiator.invertReversedFromKitArp = kitInstruction.invertReversed;
				// Do row note on
				ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
				    modelStackWithTimelineCounter
				        ->addNoteRow(kitInstruction.arpNoteOn->noteCodeOnPostArp[0], thisNoteRow)
				        ->addOtherTwoThings(deluge::model::owner_of(*thisNoteRow->drum), &thisNoteRow->paramManager);
				thisNoteRow->drum->noteOn(modelStackWithThreeMainThings, kitInstruction.arpNoteOn->velocity,
				                          kitInstruction.arpNoteOn->mpeValues, 0, kitInstruction.sampleSyncLengthOn, 0,
				                          0);
				// no check needed - will be held by the drum's own arp if it can't start immediately
				kitInstruction.arpNoteOn->noteStatus[0] = ArpNoteStatus::PLAYING;
			}
		}
	}

	ticksTilNextArpEvent = std::min(ticksTilNextArpEvent, ticksTilNextKitArpEvent);

	for (int32_t i = 0; i < std::ssize(((InstrumentClip*)activeClip)->noteRows); i++) {
		NoteRow* thisNoteRow = &((InstrumentClip*)activeClip)->noteRows[i];
		if (thisNoteRow->drum) {
			Drum* drum = (Drum*)thisNoteRow->drum;

			ArpReturnInstruction instruction;

			ModelStackWithNoteRow* modelStackWithNoteRow = modelStackWithTimelineCounter->addNoteRow(i, thisNoteRow);

			bool shouldUseIndependentPlayPos = (clipIsActive && thisNoteRow->hasIndependentPlayPos());
			int32_t currentPosThisRow =
			    shouldUseIndependentPlayPos ? thisNoteRow->lastProcessedPosIfIndependent : currentPos;

			bool reversed = (clipIsActive && modelStackWithNoteRow->isCurrentlyPlayingReversed());

			int32_t ticksTilNextArpEventThisDrum =
			    drum->arpeggiator.doTickForward(&drum->arpSettings, &instruction, currentPosThisRow, reversed);

			if (thisNoteRow->drum->type == DrumType::SOUND) {
				SoundDrum* soundDrum = (SoundDrum*)thisNoteRow->drum;

				ModelStackWithSoundFlags* modelStackWithSoundFlags =
				    modelStackWithNoteRow->addOtherTwoThings(soundDrum, &thisNoteRow->paramManager)->addSoundFlags();

				for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
					if (instruction.glideNoteCodeOffPostArp[n] == ARP_NOTE_NONE) {
						break;
					}
					soundDrum->noteOffPostArpeggiator(modelStackWithSoundFlags, instruction.glideNoteCodeOffPostArp[n]);
				}
				for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
					if (instruction.noteCodeOffPostArp[n] == ARP_NOTE_NONE) {
						break;
					}
					soundDrum->noteOffPostArpeggiator(modelStackWithSoundFlags, instruction.noteCodeOffPostArp[n]);
				}
				soundDrum->process_postarp_notes(modelStackWithSoundFlags, &drum->arpSettings, instruction);
			}
			else if (thisNoteRow->drum->type == DrumType::MIDI || thisNoteRow->drum->type == DrumType::GATE) {
				NonAudioDrum* nonAudioDrum = (NonAudioDrum*)thisNoteRow->drum;

				for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
					if (instruction.glideNoteCodeOffPostArp[n] == ARP_NOTE_NONE) {
						break;
					}
					nonAudioDrum->noteOffPostArp(instruction.glideNoteCodeOffPostArp[n]);
				}
				for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
					if (instruction.noteCodeOffPostArp[n] == ARP_NOTE_NONE) {
						break;
					}
					nonAudioDrum->noteOffPostArp(instruction.noteCodeOffPostArp[n]);
				}
				for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
					if (instruction.arpNoteOn == nullptr
					    || instruction.arpNoteOn->noteCodeOnPostArp[n] == ARP_NOTE_NONE) {
						break;
					}
					nonAudioDrum->noteOnPostArp(instruction.arpNoteOn->noteCodeOnPostArp[n], instruction.arpNoteOn, n);
					instruction.arpNoteOn->noteStatus[n] = ArpNoteStatus::PLAYING;
				}
			}

			ticksTilNextArpEvent = std::min(ticksTilNextArpEvent, ticksTilNextArpEventThisDrum);
		}
	}

	return ticksTilNextArpEvent;
}

// The active Clip's NoteRow for drum, and its index. The sequencer and auditioning already pass that NoteRow in the
// model stack, so use it when it's the right one, rather than searching every row for every note (O(rows^2) per step).
// A drum has at most one NoteRow in a Clip, so this finds the same row as getNoteRowForDrum().
NoteRow* Kit::getNoteRowForDrumInActiveClip(ModelStackWithThreeMainThings* modelStack, Drum* drum, int32_t* index) {
	auto* clip = static_cast<InstrumentClip*>(activeClip);
	NoteRow* noteRow = modelStack->getNoteRowAllowNull();
	if (noteRow != nullptr && noteRow->drum == drum && modelStack->getTimelineCounterAllowNull() == clip) {
		const int32_t noteRowId = modelStack->noteRowId;
		if (noteRowId >= 0 && noteRowId < std::ssize(clip->noteRows) && &clip->noteRows[noteRowId] == noteRow) {
			*index = noteRowId;
			return noteRow;
		}
	}
	return clip->getNoteRowForDrum(drum, index);
}

void Kit::noteOnPreKitArp(ModelStackWithThreeMainThings* modelStack, Drum* drum, uint8_t velocity,
                          int16_t const* mpeValues, int32_t fromMIDIChannel, uint32_t sampleSyncLength,
                          int32_t ticksLate, uint32_t samplesLate) {
	ArpeggiatorSettings* arpSettings = getArpSettings();
	ArpReturnInstruction kitInstruction;
	// Run everything by the Kit Arp...
	int32_t drumIndex = -1;
	if (activeClip == nullptr || arpSettings == nullptr) {
		drum->noteOn(modelStack, velocity, mpeValues, fromMIDIChannel, sampleSyncLength, ticksLate, samplesLate);
		return;
	}
	NoteRow* thisNoteRow = getNoteRowForDrumInActiveClip(modelStack, drum, &drumIndex);
	if (drumIndex != -1 && thisNoteRow->drum != nullptr) {
		// Check if kit arp is bypassed
		if (!thisNoteRow->drum->arpSettings.includeInKitArp) {
			thisNoteRow->drum->noteOn(modelStack, velocity, mpeValues, fromMIDIChannel, sampleSyncLength, ticksLate,
			                          samplesLate);
			return;
		}
		else if (thisNoteRow->drum->type == DrumType::SOUND) {
			ModelStackWithSoundFlags* modelStackWithSoundFlags = modelStack->addSoundFlags();
			if (!((SoundDrum*)thisNoteRow->drum)->allowNoteTails(modelStackWithSoundFlags, true)) {
				// If sound doesn't allow note tails, it cannot be included in the kit arp, as it doesn't produce note
				// offs and will get us stuck notes
				thisNoteRow->drum->noteOn(modelStack, velocity, mpeValues, fromMIDIChannel, sampleSyncLength, ticksLate,
				                          samplesLate);
				return;
			}
		}

		// If kit arp not bypassed, execute instruction
		kitInstruction.sampleSyncLengthOn = sampleSyncLength;
		arpeggiator.noteOn(arpSettings, drumIndex, velocity, &kitInstruction, fromMIDIChannel, mpeValues);
		if (kitInstruction.arpNoteOn != nullptr && kitInstruction.arpNoteOn->noteCodeOnPostArp[0] != ARP_NOTE_NONE) {
			// Set the invertReverse flag for the drum arpeggiator
			thisNoteRow->drum->arpeggiator.invertReversedFromKitArp = kitInstruction.invertReversed;
			// Do row note on
			thisNoteRow->drum->noteOn(modelStack, kitInstruction.arpNoteOn->velocity,
			                          kitInstruction.arpNoteOn->mpeValues, 0, sampleSyncLength, ticksLate, samplesLate);
			kitInstruction.arpNoteOn->noteStatus[0] = ArpNoteStatus::PLAYING;
		}
	}
}

void Kit::noteOffPreKitArp(ModelStackWithThreeMainThings* modelStack, Drum* drum, int32_t velocity) {
	ArpeggiatorSettings* arpSettings = getArpSettings();
	ArpReturnInstruction kitInstruction;
	// Run everything by the Kit Arp...
	int32_t drumIndex = -1;
	if (activeClip == nullptr || arpSettings == nullptr) {
		drum->noteOff(modelStack, velocity);
		return;
	}
	NoteRow* thisNoteRow = getNoteRowForDrumInActiveClip(modelStack, drum, &drumIndex);
	if (drumIndex != -1 && thisNoteRow->drum != nullptr) {
		// Check if kit arp is bypassed
		if (!thisNoteRow->drum->arpSettings.includeInKitArp) {
			// Forced to be excluded from kit arp
			// reset invertReverse for drum arpeggiator (done for every noteOff)
			thisNoteRow->drum->arpeggiator.invertReversedFromKitArp = false;
			// Do row note off
			thisNoteRow->drum->noteOff(modelStack, velocity);
			return;
		}
		else if (thisNoteRow->drum->type == DrumType::SOUND) {
			ModelStackWithSoundFlags* modelStackWithSoundFlags = modelStack->addSoundFlags();
			if (!((SoundDrum*)thisNoteRow->drum)->allowNoteTails(modelStackWithSoundFlags, true)) {
				// If sound doesn't allow note tails, it cannot be included in the kit arp, as it doesn't produce note
				// offs and will get us stuck notes
				// Just send the note directly to the drum
				// reset invertReverse for drum arpeggiator (done for every noteOff)
				thisNoteRow->drum->arpeggiator.invertReversedFromKitArp = false;
				// Do row note off
				thisNoteRow->drum->noteOff(modelStack, velocity);
				return;
			}
		}

		// If kit arp not bypassed, execute instruction
		arpeggiator.noteOff(arpSettings, drumIndex, &kitInstruction);
		if (kitInstruction.noteCodeOffPostArp[0] != ARP_NOTE_NONE) {
			// reset invertReverse for drum arpeggiator (done for every noteOff)
			thisNoteRow->drum->arpeggiator.invertReversedFromKitArp = false;
			// Do row note off
			thisNoteRow->drum->noteOff(modelStack, velocity);
		}
	}
}

GateDrum* Kit::getGateDrumForChannel(int32_t gateChannel) {
	std::vector<Drum*> scratch;
	const std::span<Drum* const> rows =
	    currentSong != nullptr ? deluge::model::kit_rows_of(*currentSong, *this, scratch) : list_of(scratch);
	for (Drum* thisDrum : rows) {
		if (thisDrum->type == DrumType::GATE) {
			GateDrum* gateDrum = (GateDrum*)thisDrum;
			if (gateDrum->channel() == gateChannel) {
				return gateDrum;
			}
		}
	}
	return nullptr;
}

void Kit::resetDrumTempValues() {
	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		thisDrum->noteRowAssignedTemp = 0;
	}
}

deluge::model::ReverbCandidate Kit::reverbCandidate(deluge::model::ReverbCandidate best) {
	if (!activeClip) {
		return best;
	}
	// The kit's own send first, then its drums', in note-row order.
	best = channel_.reverbCandidate(best, activeClip->paramManager);
	auto* clip = static_cast<InstrumentClip*>(activeClip);
	for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
		NoteRow* thisNoteRow = &clip->noteRows[i];
		if (!thisNoteRow->drum || thisNoteRow->drum->type != DrumType::SOUND) {
			continue;
		}
		best = static_cast<SoundDrum*>(thisNoteRow->drum)->reverbCandidate(best, thisNoteRow->paramManager);
	}
	return best;
}

void Kit::receivedNoteForDrum(ModelStackWithTimelineCounter* modelStack, MIDICable& cable, bool on, int32_t channel,
                              int32_t note, int32_t velocity, bool shouldRecordNotes, bool* doingMidiThru,
                              Drum* thisDrum) {
	InstrumentClip* instrumentClip = (InstrumentClip*)modelStack->getTimelineCounterAllowNull(); // Yup it might be NULL

	// do we need to update the selected_drum()?
	possiblySetSelectedDrumAndRefreshUI(thisDrum);

	bool recordingNoteOnEarly = false;

	bool shouldRecordNoteOn = shouldRecordNotes && instrumentClip && currentSong->isClipActive(instrumentClip)
	                          && instrumentClip->armedForRecording; // Even if this comes out as false here,
	                                                                // there are some special cases below where
	                                                                // we might insist on making it true
	// If MIDIDrum, outputting same note, then don't additionally do thru
	if (doingMidiThru && thisDrum->type == DrumType::MIDI && ((MIDIDrum*)thisDrum)->channel() == channel
	    && ((MIDIDrum*)thisDrum)->note() == note) {
		*doingMidiThru = false;
	}

	// Just once, for first Drum we're doing a note-on on, see if we want to switch to a different InstrumentClip, for a
	// couple of reasons For simplicity we can do this every time, it only matters if you have multiple drums mapped to
	// the same note
	if (on && instrumentClip && shouldRecordNotes) {

		// Firstly, if recording session to arranger...
		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {

			instrumentClip->possiblyCloneForArrangementRecording(modelStack);

			instrumentClip = (InstrumentClip*)modelStack->getTimelineCounter(); // Re-get it, cos it might have changed

			if (instrumentClip->isArrangementOnlyClip()) {
				shouldRecordNoteOn = true;
			}
		}

		// If count-in is on, we only got here if it's very nearly finished
		else if (currentUIMode == UI_MODE_RECORD_COUNT_IN) {
goingToRecordNoteOnEarly:
			recordingNoteOnEarly = true;
			shouldRecordNoteOn = false;
		}

		// And another special case - if there's a pending overdub beginning really soon,
		// and activeClip is not linearly recording (and maybe not even active)...
		else if (currentPlaybackMode == &session && session.launchEventAtSwungTickCount
		         && !instrumentClip->getCurrentlyRecordingLinearly()) {
			int32_t ticksTilLaunch = session.launchEventAtSwungTickCount - playbackHandler.getActualSwungTickCount();
			int32_t samplesTilLaunch = ticksTilLaunch * playbackHandler.getTimePerInternalTick();
			if (samplesTilLaunch <= kLinearRecordingEarlyFirstNoteAllowance) {
				Clip* clipAboutToRecord = currentSong->getClipWithOutputAboutToBeginLinearRecording(this);
				if (clipAboutToRecord) {
					goto goingToRecordNoteOnEarly;
				}
			}
		}
	}

	ModelStackWithNoteRow* modelStackWithNoteRow;

	NoteRow* thisNoteRow = nullptr; // Will only be set to true if there's a Clip / activeClip

	if (instrumentClip) {
		modelStackWithNoteRow = instrumentClip->getNoteRowForDrum(modelStack, thisDrum);
		thisNoteRow = modelStackWithNoteRow->getNoteRowAllowNull();
		if (!thisNoteRow) {
			return; // Yeah, we won't even let them sound one with no NoteRow
		}
	}
	else {
		modelStackWithNoteRow = modelStack->addNoteRow(0, nullptr);
	}

	if (recordingNoteOnEarly) {
		bool allowingNoteTails = instrumentClip && instrumentClip->allowNoteTails(modelStackWithNoteRow);
		thisDrum->recordNoteOnEarly(velocity, allowingNoteTails);
	}

	// Note-on
	if (on) {

		// If input is MPE, we need to give the Drum the most recent MPE expression values received on the channel on
		// the Device. It doesn't keep track of these when a note isn't on, and even if it did this new note might be on
		// a different channel (just same notecode).
		if (cable.ports[MIDI_DIRECTION_INPUT_TO_DELUGE].isChannelPartOfAnMPEZone(channel)) {
			for (int32_t i = 0; i < kNumExpressionDimensions; i++) {
				thisDrum->lastExpressionInputsReceived[BEND_RANGE_FINGER_LEVEL][i] =
				    cable.inputChannels[channel].defaultInputMPEValues[i] >> 8;
			}
		}

		// And if non-MPE input, just set those finger-level MPE values to 0. If an MPE instrument had been used just
		// before, it could have left them set to something.
		else {
			for (int32_t i = 0; i < kNumExpressionDimensions; i++) {
				thisDrum->lastExpressionInputsReceived[BEND_RANGE_FINGER_LEVEL][i] = 0;
			}
		}

		int16_t mpeValues[kNumExpressionDimensions];
		thisDrum->getCombinedExpressionInputs(mpeValues);

		// MPE stuff - if editing note, we need to take note of the initial values which might have been sent before
		// this note-on.
		instrumentClipView.reportMPEInitialValuesForNoteEditing(modelStackWithNoteRow, mpeValues);

		if (!thisNoteRow || !thisNoteRow->sequenced) {

			if (thisNoteRow && shouldRecordNoteOn) {

				int16_t const* mpeValuesOrNull = nullptr;

				if (cable.ports[MIDI_DIRECTION_INPUT_TO_DELUGE].isChannelPartOfAnMPEZone(channel)) {
					mpeValuesOrNull = mpeValues;
				}

				instrumentClip->recordNoteOn(modelStackWithNoteRow, velocity, false, mpeValuesOrNull);
				if (getRootUI()) {
					instrumentClip->notify_content_changed();
					deluge::base::notify::raise(deluge::base::notify::Dirty::NoteRows);
				}
			}
			// TODO: possibly should change the MPE params' currentValue to the initial values, since that usually does
			// get updated by the subsequent MPE that will come in. Or does that not matter?

			if (thisNoteRow && thisDrum->type == DrumType::SOUND
			    && !thisNoteRow->paramManager.containsAnyMainParamCollections()) {
				FREEZE_WITH_ERROR("E326"); // Trying to catch an E313 that Vinz got
			}

			beginAuditioningforDrum(modelStackWithNoteRow, thisDrum, velocity, mpeValues, channel);
		}
	}

	// Note-off
	else {
		if (thisNoteRow) {
			if (shouldRecordNotes && thisDrum->auditioned
			    && ((playbackHandler.recording == RecordingMode::ARRANGEMENT && instrumentClip->isArrangementOnlyClip())
			        || currentSong->isClipActive(instrumentClip))) {

				if (playbackHandler.recording == RecordingMode::ARRANGEMENT
				    && !instrumentClip->isArrangementOnlyClip()) {}
				else {
					instrumentClip->recordNoteOff(modelStackWithNoteRow, velocity);
					if (getRootUI()) {
						instrumentClip->notify_content_changed();
						deluge::base::notify::raise(deluge::base::notify::Dirty::NoteRows);
					}
				}
			}
			instrumentClipView.reportNoteOffForMPEEditing(modelStackWithNoteRow);

			// MPE-controlled params are a bit special in that we can see (via this note-off) when the user has removed
			// their finger and won't be sending more values. So, let's unlatch those params now.
			ExpressionParamSet* mpeParams = thisNoteRow->paramManager.getExpressionParamSet();
			if (mpeParams) {
				mpeParams->cancelAllOverriding();
			}
		}
		endAuditioningForDrum(modelStackWithNoteRow, thisDrum,
		                      velocity); // Do this even if not marked as auditioned, to avoid stuck notes in cases like
		                                 // if two note-ons were sent
	}
}

void Kit::possiblySetSelectedDrumAndRefreshUI(Drum* thisDrum) {
	if (midiEngine.midiSelectKitRow) {
		instrumentClipView.setSelectedDrum(thisDrum, true, this);
	}
}

void Kit::offerReceivedNote(ModelStackWithTimelineCounter* modelStack, MIDICable& cable, bool on, int32_t channel,
                            int32_t note, int32_t velocity, bool shouldRecordNotes, bool* doingMidiThru) {
	InstrumentClip* instrumentClip = (InstrumentClip*)modelStack->getTimelineCounterAllowNull(); // Yup it might be NULL
	MIDIMatchType match = midiInput.checkMatch(&cable, channel);
	if (match != MIDIMatchType::NO_MATCH) {
		auto rootNote = midiInput.noteOrCC == 255 ? 0 : midiInput.noteOrCC;
		receivedNoteForKit(modelStack, cable, on, channel, note - rootNote, velocity, shouldRecordNotes, doingMidiThru,
		                   instrumentClip);
		return;
	}

	if (!id()) {
		return;
	}
	// Each row whose input the note sounds (any kind of MPE match sounds it) or, failing that, whose mute it matches.
	// The hits are collected before any is acted on.
	deluge::midi::IndexedHits hits;
	deluge::midi::mappingIndex().forEachLaneMatch(*id(), cable, channel, note,
	                                              [&](const deluge::midi::IndexedEntry& hit) { hits.push_back(hit); });
	for (const deluge::midi::IndexedEntry& hit : hits) {
		const auto* input = std::get_if<deluge::project::LaneInputTarget>(&hit.target);
		const auto* mute = std::get_if<deluge::project::DrumMuteTarget>(&hit.target);
		Drum* thisDrum = drumWithId(input != nullptr ? input->drum_id : mute->drum_id);
		if (thisDrum == nullptr) {
			continue;
		}

		if (input != nullptr) {
			receivedNoteForDrum(modelStack, cable, on, channel, note, velocity, shouldRecordNotes, doingMidiThru,
			                    thisDrum);
		}
		// Or if this is the Drum's mute command. A row the note sounds is never muted by it, so learning one note to
		// both does not confuse the two.
		else if (instrumentClip && on) {

			ModelStackWithNoteRow* modelStackWithNoteRow = instrumentClip->getNoteRowForDrum(modelStack, thisDrum);

			NoteRow* thisNoteRow = modelStackWithNoteRow->getNoteRowAllowNull();

			if (thisNoteRow) {
				instrumentClip->toggleNoteRowMute(modelStackWithNoteRow);

				UI* currentUI = getCurrentUI();
				if (currentUI->getUIContextType() == UIType::INSTRUMENT_CLIP) {
					deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
				}
			}
		}
	}
}

void Kit::receivedPitchBendForDrum(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, Drum* thisDrum,
                                   uint8_t data1, uint8_t data2, MIDIMatchType match, uint8_t channel,
                                   bool* doingMidiThru) {
	int32_t level;
	switch (match) {
		using enum MIDIMatchType;
	case NO_MATCH:
		return;
	case MPE_MEMBER:
		if (channel != thisDrum->lastMIDIChannelAuditioned) {
			return;
		}
		level = BEND_RANGE_FINGER_LEVEL;
		break;
	case MPE_MASTER:
		[[fallthrough]];
	case CHANNEL:
		level = BEND_RANGE_MAIN;
	}
	int16_t value16 = (((uint32_t)data1 | ((uint32_t)data2 << 7)) - 8192) << 2;
	thisDrum->expressionEventPossiblyToRecord(modelStackWithTimelineCounter, value16, X_PITCH_BEND, level);
}

void Kit::offerReceivedPitchBend(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, MIDICable& cable,
                                 uint8_t channel, uint8_t data1, uint8_t data2, bool* doingMidiThru) {
	InstrumentClip* instrumentClip =
	    (InstrumentClip*)modelStackWithTimelineCounter->getTimelineCounterAllowNull(); // Yup it might be NULL
	MIDIMatchType match = midiInput.checkMatch(&cable, channel);
	if (match != MIDIMatchType::NO_MATCH) {
		receivedPitchBendForKit(modelStackWithTimelineCounter, cable, match, channel, data1, data2, doingMidiThru);
		return;
	}

	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		MIDIMatchType match = thisDrum->midiInput.checkMatch(&cable, channel);
		receivedPitchBendForDrum(modelStackWithTimelineCounter, thisDrum, data1, data2, match, channel, doingMidiThru);
	}
}

void Kit::receivedMPEYForDrum(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, Drum* thisDrum,
                              MIDIMatchType match, uint8_t channel, uint8_t value) {

	int32_t level;
	switch (match) {
		using enum MIDIMatchType;
	case NO_MATCH:
		return;
	// note that in melodic instruments channel matches send Y on channel 1 but
	// with the different data model it doesn't make sense for kit rows, all kit rows
	// on that channel would send it out again later
	case CHANNEL:
		return;
	case MPE_MEMBER:
		if (channel != thisDrum->lastMIDIChannelAuditioned) {
			return;
		}
		level = BEND_RANGE_FINGER_LEVEL;
		break;
	case MPE_MASTER:
		level = BEND_RANGE_MAIN;
		break;
	}
	int16_t value16 = (value - 64) << 9;
	thisDrum->expressionEventPossiblyToRecord(modelStackWithTimelineCounter, value16, Y_SLIDE_TIMBRE, level);
}
void Kit::offerReceivedCC(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, MIDICable& cable,
                          uint8_t channel, uint8_t ccNumber, uint8_t value, bool* doingMidiThru) {
	InstrumentClip* instrumentClip =
	    (InstrumentClip*)modelStackWithTimelineCounter->getTimelineCounterAllowNull(); // Yup it might be NULL
	MIDIMatchType match = midiInput.checkMatch(&cable, channel);
	if (match != MIDIMatchType::NO_MATCH) {
		receivedCCForKit(modelStackWithTimelineCounter, cable, match, channel, ccNumber, value, doingMidiThru,
		                 instrumentClip);
		return;
	}
	if (ccNumber != 74) {
		return;
	}
	if (!cable.ports[MIDI_DIRECTION_INPUT_TO_DELUGE].isChannelPartOfAnMPEZone(channel)) {
		return;
	}

	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		MIDIMatchType match = thisDrum->midiInput.checkMatch(&cable, channel);
		if (match == MIDIMatchType::MPE_MASTER || match == MIDIMatchType::MPE_MEMBER) {
			// this will make sure that the channel matches the drums last received one
			receivedMPEYForDrum(modelStackWithTimelineCounter, thisDrum, match, channel, value);
		}
	}
}
/// find the drum matching the noteCode, counting up from 0
Drum* Kit::getDrumFromNoteCode(InstrumentClip* clip, int32_t noteCode) {
	Drum* thisDrum = nullptr;
	// bottom kit noteRowId = 0
	// default middle C1 note number = 36
	// noteRowId + 36 = C1 up for kit sounds
	// this is configurable through the default menu
	// No clip when the Kit has no active Clip: callers pass the model stack's timeline counter, which can be null.
	if (noteCode >= 0 && clip != nullptr) {
		int32_t index = noteCode;
		if (index < std::ssize(clip->noteRows)) {
			NoteRow* noteRow = clip->noteRows.tryGet(index);
			if (noteRow) {
				thisDrum = noteRow->drum;
			}
		}
	}
	return thisDrum;
}

/// for pitch bend received on a channel learnt to a whole clip
void Kit::receivedPitchBendForKit(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, MIDICable& cable,
                                  MIDIMatchType match, uint8_t channel, uint8_t data1, uint8_t data2,
                                  bool* doingMidiThru) {

	std::vector<Drum*> scratch;
	for (Drum* thisDrum : deluge::model::kit_rows_of(*modelStackWithTimelineCounter->song, *this, scratch)) {
		receivedPitchBendForDrum(modelStackWithTimelineCounter, thisDrum, data1, data2, match, channel, doingMidiThru);
	}
}

/// maps a note received on kit input channel to a drum. Note is zero indexed to first drum
void Kit::receivedNoteForKit(ModelStackWithTimelineCounter* modelStack, MIDICable& cable, bool on, int32_t channel,
                             int32_t note, int32_t velocity, bool shouldRecordNotes, bool* doingMidiThru,
                             InstrumentClip* clip) {
	Drum* thisDrum = getDrumFromNoteCode(clip, note); // clip can be null; this Kit is its output anyway

	if (thisDrum) {
		receivedNoteForDrum(modelStack, cable, on, channel, note, velocity, shouldRecordNotes, doingMidiThru, thisDrum);
	}
}

/// for learning a whole kit to a single channel, offer cc to all drums
void Kit::receivedCCForKit(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, MIDICable& cable,
                           MIDIMatchType match, uint8_t channel, uint8_t ccNumber, uint8_t value, bool* doingMidiThru,
                           Clip* clip) {
	if (match != MIDIMatchType::MPE_MASTER && match != MIDIMatchType::MPE_MEMBER) {
		return;
	}
	if (ccNumber != 74) {
		return;
	}
	if (!cable.ports[MIDI_DIRECTION_INPUT_TO_DELUGE].isChannelPartOfAnMPEZone(channel)) {
		return;
	}

	// clip can be null (no active Clip); this Kit is its output anyway
	for (Drum* thisDrum = getDrumFromIndex(0); thisDrum; thisDrum = thisDrum->next) {
		receivedMPEYForDrum(modelStackWithTimelineCounter, thisDrum, match, channel, value);
	}
}

void Kit::receivedAftertouchForKit(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, MIDICable& cable,
                                   MIDIMatchType match, int32_t channel, int32_t value, int32_t noteCode,
                                   bool* doingMidiThru) {
	// Channel pressure message...
	if (noteCode == -1) {
		Drum* firstDrum = getDrumFromIndex(0);
		for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
			int32_t level = BEND_RANGE_FINGER_LEVEL;
			receivedAftertouchForDrum(modelStackWithTimelineCounter, thisDrum, match, channel, value);
		}
	}
	// Or a polyphonic aftertouch message - these aren't allowed for MPE except on the "master" channel.
	else {
		Drum* thisDrum = getDrumFromNoteCode((InstrumentClip*)activeClip, noteCode);
		if ((thisDrum != nullptr) && (channel == thisDrum->lastMIDIChannelAuditioned)) {
			receivedAftertouchForDrum(modelStackWithTimelineCounter, thisDrum, MIDIMatchType::CHANNEL, channel, value);
		}
	}
}

void Kit::receivedAftertouchForDrum(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, Drum* thisDrum,
                                    MIDIMatchType match, uint8_t channel, uint8_t value) {
	int32_t level = BEND_RANGE_MAIN;
	switch (match) {
		using enum MIDIMatchType;
	case NO_MATCH:
		return;
	case MPE_MEMBER:
		if (channel != thisDrum->lastMIDIChannelAuditioned) {
			return;
		}
		level = BEND_RANGE_FINGER_LEVEL;
		[[fallthrough]];
	case MPE_MASTER:
		[[fallthrough]];
	case CHANNEL:
		int32_t value15 = value << 8;
		thisDrum->expressionEventPossiblyToRecord(modelStackWithTimelineCounter, value15, Z_PRESSURE, level);
		break;
	}
}

// noteCode -1 means channel-wide, including for MPE input (which then means it could still then just apply to one
// note). This function could be optimized a bit better, there are lots of calls to similar functions.
void Kit::offerReceivedAftertouch(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, MIDICable& cable,
                                  int32_t channel, int32_t value, int32_t noteCode, bool* doingMidiThru) {

	InstrumentClip* instrumentClip =
	    (InstrumentClip*)modelStackWithTimelineCounter->getTimelineCounterAllowNull(); // Yup it might be NULL
	MIDIMatchType match = midiInput.checkMatch(&cable, channel);
	if (match != MIDIMatchType::NO_MATCH) {
		receivedAftertouchForKit(modelStackWithTimelineCounter, cable, match, channel, value, noteCode, doingMidiThru);
		return;
	}

	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		int32_t level = BEND_RANGE_FINGER_LEVEL;
		if (noteCode == -1) { // Channel pressure message...
			MIDIMatchType match = thisDrum->midiInput.checkMatch(&cable, channel);
			if (match != MIDIMatchType::NO_MATCH) {
				receivedAftertouchForDrum(modelStackWithTimelineCounter, thisDrum, match, channel, value);
			}
		}

		// Or a polyphonic aftertouch message - these aren't allowed for MPE except on the "master" channel.
		else {
			if (thisDrum->midiInput.equalsNoteOrCCAllowMPEMasterChannels(&cable, channel, noteCode)
			    && channel == thisDrum->lastMIDIChannelAuditioned) {
				receivedAftertouchForDrum(modelStackWithTimelineCounter, thisDrum, MIDIMatchType::CHANNEL, channel,
				                          value);
			}
		}
	}
}

void Kit::offerBendRangeUpdate(ModelStack* modelStack, MIDICable& cable, int32_t channelOrZone, int32_t whichBendRange,
                               int32_t bendSemitones) {

	if (whichBendRange == BEND_RANGE_MAIN) {
		return; // This is not used in Kits for Drums. Drums use their BEND_RANGE_FINGER_LEVEL for both kinds of bend.
	}
	// TODO: Hmm, for non-MPE instruments we'd want to use this kind of bend range update and just paste it into
	// BEND_RANGE_FINGER_LEVEL though...

	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		if (thisDrum->midiInput.equalsChannelOrZone(&cable, channelOrZone)) {

			if (activeClip) {
				NoteRow* noteRow = ((InstrumentClip*)activeClip)->getNoteRowForDrum(thisDrum);
				if (noteRow) {
					ExpressionParamSet* expressionParams = noteRow->paramManager.getOrCreateExpressionParamSet();
					if (expressionParams) {
						if (!expressionParams->params[0].isAutomated(*expressionParams->docForParam(0))) {
							deluge::edits::bendRangeFor(static_cast<InstrumentClip*>(activeClip), noteRow->paramManager,
							                            whichBendRange, bendSemitones);
						}
					}
				}
			}
			else {
				// ParamManager* paramManager = modelStack->song->live.param_backup.getPreferablyWithClip(thisDrum,
				// NULL); // TODO...
			}
		}
	}
}

bool Kit::isNoteRowStillAuditioningAsLinearRecordingEnded(NoteRow* noteRow) {
	return (noteRow->drum && noteRow->drum->auditioned && !noteRow->drum->earlyNoteVelocity);
}

void Kit::stopAnyAuditioning(ModelStack* modelStack) {

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(activeClip);

	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		if (thisDrum->auditioned) {
			ModelStackWithNoteRow* modelStackWithNoteRow =
			    activeClip ? ((InstrumentClip*)activeClip)->getNoteRowForDrum(modelStackWithTimelineCounter, thisDrum)
			               : modelStackWithTimelineCounter->addNoteRow(0, nullptr);

			endAuditioningForDrum(modelStackWithNoteRow, thisDrum);
		}
	}
}

bool Kit::isAnyAuditioningHappening() {
	for (Drum* thisDrum = firstDrum; thisDrum; thisDrum = thisDrum->next) {
		if (thisDrum->auditioned) {
			return true;
		}
	}
	return false;
}

// You must supply noteRow if there is an activeClip with a NoteRow for that Drum. The TimelineCounter should be the
// activeClip. Drum must not be NULL - check first if not sure!
void Kit::beginAuditioningforDrum(ModelStackWithNoteRow* modelStack, Drum* drum, int32_t velocity,
                                  int16_t const* mpeValues, int32_t fromMIDIChannel) {
	if (!drum) {
		return;
	}
	ParamManager* paramManagerForDrum = nullptr;

	NoteRow* noteRow = modelStack->getNoteRowAllowNull();

	// don't audition this note row if there is a drone note that is currently sounding
	if (noteRow) {
		if (noteRow->isDroning(modelStack->getLoopLength()) && noteRow->sequenced) {
			return;
		}

		paramManagerForDrum = &noteRow->paramManager;
		if (!paramManagerForDrum->containsAnyMainParamCollections() && drum->type == DrumType::SOUND) {
			FREEZE_WITH_ERROR("E313"); // Vinz got this!
		}
	}
	else {
		if (drum->type == DrumType::SOUND) {
			paramManagerForDrum = modelStack->song->live.param_backup.getPreferablyWithClip(*drum, NULL);
			if (!paramManagerForDrum) {
				// Ron got this, June 2020, while "dragging" a row vertically in arranger
				FREEZE_WITH_ERROR("E314");
			}
		}
	}

	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addOtherTwoThings(deluge::model::owner_of(*drum), paramManagerForDrum);

	noteOnPreKitArp(modelStackWithThreeMainThings, drum, velocity, mpeValues, fromMIDIChannel);

	if (!activeClip || ((InstrumentClip*)activeClip)->allowNoteTails(modelStack)) {
		drum->auditioned = true;
	}

	drum->lastMIDIChannelAuditioned = fromMIDIChannel;
}

// Check that it's auditioned before calling this if you don't want it potentially sending an extra note-off in some
// rare cases. You must supply noteRow if there is an activeClip with a NoteRow for that Drum. The TimelineCounter
// should be the activeClip.
void Kit::endAuditioningForDrum(ModelStackWithNoteRow* modelStack, Drum* drum, int32_t velocity) {
	NoteRow* noteRow = modelStack->getNoteRowAllowNull();

	drum->auditioned = false;
	drum->lastMIDIChannelAuditioned = MIDI_CHANNEL_NONE; // So it won't record any more MPE
	drum->earlyNoteStillActive = false;

	// here we check if this note row has a drone note that is currently sounding
	// in which case we don't want to stop it from sounding
	if (noteRow && noteRow->isDroning(modelStack->getLoopLength()) && noteRow->sequenced) {
		return;
	}

	ParamManager* paramManagerForDrum = nullptr;

	if (drum->type == DrumType::SOUND) {
		if (noteRow) {
			paramManagerForDrum = &noteRow->paramManager;
			goto gotParamManager;
		}

		// If still here, haven't found paramManager yet
		paramManagerForDrum = modelStack->song->live.param_backup.getPreferablyWithClip(*drum, NULL);
		if (!paramManagerForDrum) {
			FREEZE_WITH_ERROR("E312"); // Should make ALPHA_OR_BETA_VERSION after V3.0.0 release
		}
	}

gotParamManager:

	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addOtherTwoThings(deluge::model::owner_of(*drum), paramManagerForDrum);

	noteOffPreKitArp(modelStackWithThreeMainThings, drum);

	if (activeClip) {
		activeClip->expectEvent(); // Because the absence of auditioning here means sequenced notes may play
	}
}

// for (Drum* drum = firstDrum; drum; drum = drum->next) {

/// for a kit we have two types of automation: with Affect Entire and without Affect Entire
ModelStackWithAutoParam* Kit::getModelStackWithParam(ModelStackWithTimelineCounter* modelStack, Clip* clip,
                                                     deluge::project::ParamTarget target, bool affectEntire,
                                                     bool useMenuStack, bool forEdit) {
	if (affectEntire) {
		return getModelStackWithParamForKit(modelStack, clip, target, useMenuStack, forEdit);
	}
	else {
		return getModelStackWithParamForKitRow(modelStack, clip, target, useMenuStack, forEdit);
	}
}

/// for a kit we have two types of automation: with Affect Entire and without Affect Entire
/// for a kit with affect entire on, we are automating information at the kit level
ModelStackWithAutoParam* Kit::getModelStackWithParamForKit(ModelStackWithTimelineCounter* modelStack, Clip* clip,
                                                           deluge::project::ParamTarget target, bool useMenuStack,
                                                           bool forEdit) {
	ModelStackWithAutoParam* modelStackWithParam = nullptr;

	ModelStackWithThreeMainThings* modelStackWithThreeMainThings = nullptr;

	if (useMenuStack) {
		modelStackWithThreeMainThings = modelStack->addOtherTwoThingsButNoNoteRow(
		    deluge::gui::ui::sound_menu_owner(), deluge::gui::ui::soundMenuParamManager());
	}
	else {
		modelStackWithThreeMainThings =
		    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*this), &clip->paramManager);
	}

	if (modelStackWithThreeMainThings) {
		modelStackWithParam = deluge::bridge::autoParamOf(
		    modelStackWithThreeMainThings, deluge::bridge::OwnerPlugin::GLOBAL_EFFECTABLE, target, forEdit);
	}

	return modelStackWithParam;
}

/// for a kit we have two types of automation: with Affect Entire and without Affect Entire
/// for a kit with affect entire off, we are automating information at the noterow level
ModelStackWithAutoParam* Kit::getModelStackWithParamForKitRow(ModelStackWithTimelineCounter* modelStack, Clip* clip,
                                                              deluge::project::ParamTarget target, bool useMenuStack,
                                                              bool forEdit) {
	ModelStackWithAutoParam* modelStackWithParam = nullptr;

	if (selected_drum() && selected_drum()->type == DrumType::SOUND) { // no automation for MIDI or CV kit drum types

		ModelStackWithNoteRow* modelStackWithNoteRow = ((InstrumentClip*)clip)->getNoteRowForSelectedDrum(modelStack);

		if (modelStackWithNoteRow->getNoteRowAllowNull()) {
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings = nullptr;

			if (useMenuStack) {
				modelStackWithThreeMainThings = modelStackWithNoteRow->addOtherTwoThings(
				    deluge::gui::ui::sound_menu_owner(), deluge::gui::ui::soundMenuParamManager());
			}
			else {
				modelStackWithThreeMainThings = modelStackWithNoteRow->addOtherTwoThingsAutomaticallyGivenNoteRow();
			}

			if (modelStackWithThreeMainThings) {
				modelStackWithParam = deluge::bridge::autoParamOf(
				    modelStackWithThreeMainThings, deluge::bridge::OwnerPlugin::INSTRUMENT, target, forEdit);
			}
		}
	}

	return modelStackWithParam;
}
