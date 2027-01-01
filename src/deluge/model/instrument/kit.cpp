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
#include "base/notify/dirty_set.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "io/midi/learned_midi.h"
#include "io/midi/mapping_index.h"
#include "io/midi/mapping_index_stale.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "libdeluge/system.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/drum/non_audio_drum.h"
#include "model/edits/bend_range_for.h"
#include "model/edits/note_address_for.h"
#include "model/edits/row_mute.h"
#include "model/fx/chain_codec.h"
#include "model/fx/chain_inputs.h"
#include "model/fx/effects_owner.h"
#include "model/fx/reverb_candidate.h"
#include "model/fx/stutter_gesture.h"
#include "model/fx/track_channel.h"
#include "model/instrument/drum_pool.h"
#include "model/instrument/kit_reconciler.h"
#include "model/instrument/live_note.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/note/mpe_capture.h"
#include "model/note/note_row.h"
#include "model/note/row_params.h"
#include "model/project_bridge/baseline_codec.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/midi_command.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/param_tree.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/binding.h"
#include "processing/players/clip_player.h"
#include "processing/players/param_reads.h"
#include "processing/players/played_set.h"
#include "processing/players/player_block.h"
#include "processing/players/row_player.h"
#include "processing/sound/sound_drum.h"
#include "processing/stem_export/stem_export.h"
#include "project/lane_write_scope.h"
#include "project/mapping_table.h"
#include "project/note_address.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/audio/sample_load_walk.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"
#include "util/functions.h" // stringToInt (id-first drum peek)
#include "util/sound_menu_open.h"
#include "util/structural_edit_probe.h"
import std.compat;
import deluge.base.text.ascii;
import deluge.midi.protocol;
import deluge.base.contract;
import deluge.serialization.value;
import deluge.note_devices.arp.params;

using namespace deluge::site::literals;
#include "model/model_log.h"
#include <cstddef>
#include <cstring>
import deluge.dsp.core;
import deluge.instruments.classic.types;
import deluge.base.text.number_format;

using deluge::model::model_log;

namespace params = deluge::modulation::params;

namespace {
// Report a write of a kit's drum pool to the structural-edit probe (util/structural_edit_probe.h). Every write runs
// inside an AudioExcludedSection, so nothing the render reaches through the pool sees it half-written. The MIDI
// mapping index offers a row's bindings at its place in its kit, so a write to a kit of the current song marks it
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
}

void Kit::select_drum(Drum* drum) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Runtime}; // the kit's selected row: a view state no history holds
	selected_drum_ = drum;
	if (doc() != nullptr) {
		writeDoc()->selected_drum = drum != nullptr ? drum->id() : std::nullopt;
	}
}

void Kit::projectRecord(Song& song) {
	Instrument::projectRecord(song);
	if (doc() != nullptr) {
		resolve_selected_drum();
		deluge::model::followRecord(*effectsOwner());
	}
}

void Kit::resolve_selected_drum() {
	if (doc() != nullptr) {
		selected_drum_ = doc()->selected_drum ? drumWithId(*doc()->selected_drum) : nullptr;
	}
}

#ifdef DELUGE_HOST
namespace {
std::atomic<uint32_t> g_render_rows_view_reads{0};
} // namespace

uint32_t deluge::model::render_rows_view_reads() noexcept {
	return g_render_rows_view_reads.load(std::memory_order_relaxed);
}
#endif

const deluge::project::Kit& Kit::rows_view() const {
#ifdef DELUGE_HOST
	if (deluge::memory::onRenderTier()) {
		g_render_rows_view_reads.fetch_add(1, std::memory_order_relaxed);
	}
#endif
	if (rows_song_ != nullptr && id()) {
		const deluge::project::Track* track = rows_song_->project.topology.track(deluge::project::TrackId{*id()});
		if (track != nullptr && track->device.kit) {
			return *track->device.kit;
		}
	}
	return own_rows_;
}

int32_t Kit::row_count() const {
	return static_cast<int32_t>(std::ssize(rows_view().rows));
}

deluge::model::RowDrums::RowDrums(const ::Kit& kit) : kit_(&kit) {
	if (memory::onRenderTier()) {
		// A kit the render plays is the current song's
		const ::Song* song = kit.rows_song_ != nullptr ? kit.rows_song_ : currentSong;
		rows_ = song != nullptr ? published_rows(*song, kit) : std::span<Drum* const>{};
		table_ = true;
	}
}

Drum* deluge::model::RowDrums::iterator::operator*() const {
	return table_ != nullptr ? (*table_)[static_cast<std::size_t>(at_)] : kit_->drum_at(at_);
}

bool deluge::model::RowDrums::iterator::done() const {
	if (table_ != nullptr) {
		return at_ < 0 || at_ >= std::ssize(*table_);
	}
	return at_ < 0 || at_ >= kit_->row_count();
}

void deluge::model::RowDrums::iterator::skip() {
	if (at_ < 0 || table_ != nullptr) {
		return; // the table's rows hold built drums only
	}
	const auto& rows = kit_->rows_view().rows;
	while (at_ < std::ssize(rows) && kit_->drum(rows[at_].id) == nullptr) {
		++at_;
	}
}

bool Kit::holds(const Drum* drum) const noexcept {
	return drum != nullptr && std::ranges::contains(pool_.unordered(), drum);
}

Drum* Kit::drum_at(int32_t index) const {
	const auto& rows = rows_view().rows;
	return index >= 0 && index < std::ssize(rows) ? pool_.find(rows[index].id) : nullptr;
}

std::optional<int32_t> Kit::index_of(const Drum* drum) const {
	if (drum == nullptr || !drum->id()) {
		return std::nullopt;
	}
	const auto& rows = rows_view().rows;
	const auto at = std::ranges::find(rows, deluge::project::KitRowId{*drum->id()}, &deluge::project::KitRow::id);
	return at != rows.end() ? std::optional{static_cast<int32_t>(at - rows.begin())} : std::nullopt;
}

void Kit::relink_drums(std::span<Drum* const> drums, const Song& song) {
	if (drums.size() == pool_.size() && std::ranges::all_of(drums, [&](const Drum* drum) { return holds(drum); })) {
		return;
	}
	AudioExcludedSection section; // the render reaches this kit's drums: see noteDrumListEdit()
	noteDrumListEdit(&song);
	pool_.assign(drums);
}

Kit::~Kit() {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // the records follow a kit going
#if ALPHA_OR_BETA_VERSION
	// A drum still in the rendering list here would be walked by the render after it is destroyed below.
	deluge::contract::check(renderingDrums.empty(), "E462"_f);
#endif
	// Reset arpeggiator
	arpeggiator.reset();

	// A kit destroyed in a song drops its record (its rows' too) here, while its channel is alive: ~Output runs after
	// the channel is destroyed, and a record's removal hands the owner back what the record held.
	if (currentSong != nullptr && doc() != nullptr) {
		currentSong->removeDocOutput(this);
		unbindModel();
	}

	// A kit destroyed in a song takes its rows' records with it (each sound row takes its state back first), as their
	// removal one by one does. Guarded as drumRemoved is: whole-song teardown drops the project wholesale.
	if (currentSong != nullptr) {
		for (Drum* drum : pool_.unordered()) {
			if (drum->doc() != nullptr) {
				currentSong->removeDocDrum(drum);
				drum->unbindModel();
			}
		}
	}

	// Delete all Drums
	const std::vector<Drum*> drums(pool_.unordered().begin(), pool_.unordered().end());
	pool_.assign({});
	for (Drum* toDelete : drums) {
		void* toDealloc = dynamic_cast<void*>(toDelete);
		toDelete->~Drum();
		delugeDealloc(toDealloc);
	}
	deluge::model::endStutterIfStuttering(channel_.core());
}

bool Kit::writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) {

	Instrument::writeDataToFile(writer, clipForSavingOutputOnly, song);
	if (clipForSavingOutputOnly == nullptr) {
		deluge::bridge::writeBaselines(writer, *song, deluge::bridge::baselineOwnerOf(*this),
		                               deluge::bridge::BaselineHolder::Kit);
	}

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
			paramManager = deluge::bridge::held_params(this, NULL);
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

	writer.writeArrayStart("soundSources");
	int32_t selectedDrumIndex = -1;
	int32_t drumIndex = 0;

	// The order the drums are written in: first those the first clip's rows play, in its rows' order, then the others
	// in the kit's order. Saving the song, a drum no row of any clip plays is left out of the file (so it does not
	// count in the drums' places); the save reads the kit and changes nothing in it.
	std::vector<Drum*> order;
	Clip* clipToTakeDrumOrderFrom = clipForSavingOutputOnly;
	if (!clipToTakeDrumOrderFrom) {
		clipToTakeDrumOrderFrom = song->getClipWithOutput(this, false, NULL);
	}
	if (clipToTakeDrumOrderFrom) {
		for (const NoteRow& row : static_cast<InstrumentClip*>(clipToTakeDrumOrderFrom)->noteRows) {
			if (row.drum != nullptr && !std::ranges::contains(order, row.drum)) {
				order.push_back(row.drum);
			}
		}
	}
	const std::size_t fromRows = order.size();
	for (Drum* thisDrum : drums()) {
		if (std::ranges::contains(order, thisDrum)) {
			continue;
		}
		if (!clipForSavingOutputOnly && activeClip && !song->findNoteRowForDrum(this, thisDrum)) {
			continue;
		}
		order.push_back(thisDrum);
	}

	for (std::size_t i = 0; i < order.size(); i++) {
		Drum* thisDrum = order[i];
		ParamManager* paramManagerForDrum = nullptr;
		if (i < fromRows) {
			// Saving the kit, a drum a row of its clip plays saves that row's params; saving the song, the row has them
			if (clipForSavingOutputOnly) {
				NoteRow* row = static_cast<InstrumentClip*>(clipToTakeDrumOrderFrom)->getNoteRowForDrum(thisDrum);
				paramManagerForDrum = row != nullptr ? &row->params() : nullptr;
			}
		}
		else if (clipForSavingOutputOnly) {
			// Saving the kit, only a drum some row of the song plays, its params as that row's
			NoteRow* noteRow = song->findNoteRowForDrum(this, thisDrum);
			if (!noteRow) {
				continue;
			}
			paramManagerForDrum = &noteRow->params(); // none for a non-audio drum, which is fine
		}
		else if (!activeClip && thisDrum->type == DrumType::SOUND) {
			// A kit no clip plays keeps every drum, a sound's params from its backup (skipped when it has none)
			paramManagerForDrum = deluge::bridge::held_params(*thisDrum, NULL);
			if (!paramManagerForDrum) {
				continue;
			}
		}
		writeDrumToFile(writer, thisDrum, paramManagerForDrum, clipForSavingOutputOnly == nullptr, &selectedDrumIndex,
		                &drumIndex, song);
	}

	writer.writeArrayEnding("soundSources");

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
	const deluge::project::LaneWriteScope load_scope{deluge::project::LaneWrite::Load}; // a read: no history holds it
	const deluge::serialization::Value* element = deluge::storage::treeReaderOf(reader).currentElement();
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
		else if (deluge::bridge::readBaselineTag(reader, tagName, static_cast<const Output*>(this),
		                                         deluge::bridge::BaselineHolder::Kit)) {}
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
		// An index past the drums selects the first, as the file's position form always has
		Drum* selected = drum_at(selectedDrumIndex);
		select_drum(selected != nullptr ? selected : drum_at(0));
	}
	deluge::model::readEffectsFromElement(*effectsOwner(), *element, song->getInputTickMagnitude());

	if (paramManager.containsAnyMainParamCollections()) {
		deluge::bridge::hold_params(this, clip, &paramManager, true);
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
		if (const deluge::serialization::Value* drumNode = deluge::storage::treeReaderOf(reader).currentElement()) {
			if (const deluge::serialization::Value* idNode = drumNode->find("id")) {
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
	addDrum(newDrum, song); // the kit takes the drum: its pool and its row; the adoptDrum() inside is a no-op

	return Error::NONE;
}

deluge::storage::Walk Kit::walkSampleDemands(deluge::storage::SampleLoadVisitor& visitor) {
	// A kit read on its own also looks for its samples in its own folder. Within a song's load, in the song's.
	visitor.beginInstrumentScope(dirPath, name, ThingType::KIT, deluge::storage::ScopeRule::WhenReading);
	deluge::storage::Walk walk = deluge::storage::Walk::Continue;
	for (Drum* thisDrum : drums()) {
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
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // the kit's records follow a drum joining it
	if (holds(newDrum)) {
		return; // the kit's already: its row is, and nothing may keep it as a drum whose row went
	}
	newDrum->kit = this;
	// The kit's song: the one a load threads through (`adoptSong`), else the current one. A
	// load-while-another-song-plays passes its own, since the current song is still the previous one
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
	// The drum's record first (adoptDrum is idempotent, and gives the drum its id, which its row is); with no song at
	// all (early boot, whole-song teardown) there is none
	if (song != nullptr) {
		song->adoptDrum(newDrum);
	}
	{
		AudioExcludedSection section; // the render reaches this kit's drums: see noteDrumListEdit()
		noteDrumListEdit(adoptSong);
		// A kit no track's record holds keeps its rows itself. A drum takes its id from its song: one with none (no
		// song at all) would be in no row
		if (!pool_.add(newDrum)) {
#if ALPHA_OR_BETA_VERSION
			deluge::contract::fail("E477"_f);
#endif
			// The kit cannot hold it, and its caller has let go of it: it goes, unbound and never rendered
			if (song != nullptr && newDrum->doc() != nullptr) {
				song->removeDocDrum(newDrum);
				newDrum->unbindModel();
			}
			newDrum->kit = nullptr;
			void* toDealloc = dynamic_cast<void*>(newDrum);
			newDrum->~Drum();
			delugeDealloc(toDealloc);
			return;
		}
		own_rows_.rows.push_back(deluge::project::KitRow{.id = deluge::project::KitRowId{*newDrum->id()}});
	}
}

void Kit::rederive_arp() {
	ArpeggiatorSettings* settings = getArpSettings();
	auto* clip = static_cast<InstrumentClip*>(activeClip);
	if (clip == nullptr || settings == nullptr) {
		return;
	}
	if (clip->player().plays_published()) {
		// The rows as the render plays them: a code is its row's slot in the clip's player
		deluge::players::ClipPlayer& player = clip->player();
		const auto slot_lane = [&player](int32_t code) -> std::optional<deluge::project::KitRowId> {
			const deluge::players::RowPlayer* row = player.slot_player(code);
			return row != nullptr && row->drum != nullptr ? row->drum->lane() : std::nullopt;
		};
		// A lane no row player plays yet (a row made since the taken table, or a drum new since its track table) is
		// unplaced, not gone: the interaction tier, which knows the clip's rows, ends a note whose row went
		// (rederive_arp_after_rows())
		const auto slot_of_lane = [&player](deluge::project::KitRowId lane) -> int32_t {
			for (const deluge::players::RowPlayer& row : player.row_players()) {
				if (!row.pending && row.record != nullptr && row.drum != nullptr && row.drum->lane() == lane) {
					return player.slot_of(row);
				}
			}
			return ArpeggiatorForKit::kUnplaced;
		};
		(void)arpeggiator.rederive(settings, slot_lane, slot_of_lane);
		return;
	}
	const auto lane_at = [clip](int32_t code) -> std::optional<deluge::project::KitRowId> {
		const NoteRow* row = code >= 0 && code < std::ssize(clip->noteRows) ? &clip->noteRows[code] : nullptr;
		return row != nullptr && row->drum != nullptr ? row->drum->lane() : std::nullopt;
	};
	const auto place_of = [clip](deluge::project::KitRowId lane) -> int32_t {
		for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
			const Drum* drum = clip->noteRows[i].drum;
			if (drum != nullptr && drum->lane() == lane) {
				return i;
			}
		}
		return -1;
	};
	(void)arpeggiator.rederive(settings, lane_at, place_of);
}

void Kit::rederive_arp_after_rows(const InstrumentClip& clip) {
	if (activeClip != &clip || getArpSettings() == nullptr) {
		return;
	}
	const AudioExcludedSection held; // the render steps the arpeggiator
	rederive_arp();
}

void Kit::removeDrum(Drum* drum) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // the kit's records follow a drum leaving it
	// A kit the records hold rows for loses the row; the reconciler detaches the drum, which the caller takes back
	if (currentSong != nullptr && drum->id().has_value() && deluge::model::kit_record(*currentSong, *this) != nullptr) {
		const deluge::project::KitRowId row{*drum->id()};
		{
			deluge::model::RecordOperation operation{currentSong};
			deluge::project::Kit& rows = *deluge::model::kit_record(*currentSong, *this);
			std::erase_if(rows.rows, [&](const deluge::project::KitRow& r) { return r.id == row; });
		}
		deluge::model::reconcile_kit(*currentSong, *this);
		if (activeClip != nullptr) {
			rederive_arp_after_rows(*static_cast<InstrumentClip*>(activeClip)); // a held note of the drum's ends
		}
		(void)currentSong->live.drum_hibernation.take(row);
		drumRemoved(drum);
		return;
	}
	remove_from_pool(drum);
	drumRemoved(drum);
}

void Kit::remove_from_pool(Drum* drum) {
	if (!holds(drum)) {
		return;
	}
	Drum* posted = drum;
	(void)midi_selection_.compare_exchange_strong(posted, nullptr, std::memory_order_acq_rel);
	const deluge::project::KitRowId row{*drum->id()};
	AudioExcludedSection section; // the render reaches this kit's drums: see noteDrumListEdit()
	noteDrumListEdit(nullptr);
	(void)pool_.take(row);
	std::erase_if(own_rows_.rows, [&](const deluge::project::KitRow& r) { return r.id == row; });
}

void Kit::drumRemoved(Drum* drum) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // the kit's records follow a drum leaving it
	Drum* posted = drum;
	(void)midi_selection_.compare_exchange_strong(posted, nullptr, std::memory_order_acq_rel);
	// Drop the drum's DOM structural record on genuine removal. Guarded on currentSong && doc() so
	// whole-song teardown (currentSong nulled first, the project destroyed wholesale) does no per-drum removal.
	if (currentSong != nullptr && drum->doc() != nullptr) {
		currentSong->removeDocDrum(drum);
		drum->unbindModel();
	}

	// The runtime lets go of the drum; the record's selection is the model's, which a rebuilt drum takes back
	if (selected_drum_ == drum) {
		selected_drum_ = nullptr;
	}

	// The Drum is usually about to be deallocated, so it must not stay in the render list, or
	// renderContent() would use it after it's freed. Remove it in all builds.
	if (drum->type == DrumType::SOUND && renderingDrums.contains(static_cast<SoundDrum*>(drum))) {
		if constexpr (ALPHA_OR_BETA_VERSION) {
			deluge::contract::fail("E321"_f);
		}
		renderingDrums.remove(static_cast<SoundDrum*>(drum));
	}
}

Drum* Kit::getFirstUnassignedDrum(InstrumentClip* clip) {
	for (Drum* thisDrum : drums()) {
		if (!clip->getNoteRowForDrum(thisDrum)) {
			return thisDrum;
		}
	}

	return nullptr;
}

Drum* Kit::drumWithId(uint32_t id) const {
	return pool_.find(deluge::project::KitRowId{id});
}

Drum* Kit::getDrumFromName(std::string_view name, bool onlyIfNoNoteRow) {
	for (Drum* thisDrum : drums()) {

		if (onlyIfNoNoteRow && thisDrum->noteRowAssignedTemp) {
			continue;
		}

		if (deluge::base::text::caseless_equal(name, thisDrum->name())) {
			return thisDrum;
		}
	}

	return nullptr;
}

void Kit::cutAllSound() {
	for (Drum* thisDrum : drums()) {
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
	// The render plays the active clip's rows as published (its row players, each naming its row's params box) once
	// it no longer walks the clip's rows
	auto* const clip = static_cast<InstrumentClip*>(activeClip);
	const bool published = clip != nullptr && clip->player().plays_published();
	// Render Drums. The walk copes with a drum that stops rendering (leaves the list) as it renders, and with one whose
	// render removes the next (see RenderingDrums::walk).
	renderingDrums.walk([&](SoundDrum* soundDrum) {
		Drum* thisDrum = soundDrum;

		// Only SoundDrums may be in this list - don't render anything else as one
		if (thisDrum->type != DrumType::SOUND) {
			if constexpr (ALPHA_OR_BETA_VERSION) {
				deluge::contract::fail("E253"_f);
			}
			return;
		}

		if constexpr (ALPHA_OR_BETA_VERSION) {
			deluge::contract::check(!soundDrum->skippingRendering, "E254"_f);
		}

		ParamManager* drumParamManager;
		NoteRow* thisNoteRow = nullptr;
		int32_t noteRowIndex = 0;

		if (published) {
			deluge::players::RowPlayer* player = clip->player().row_player_of(*thisDrum);
			// A drum still sounding that the clip's taken table has no row of (a new clip launched, or the row gone)
			if (player == nullptr || player->params == nullptr) {
				soundDrum->killAllVoices();
				return;
			}
			noteRowIndex = clip->player().slot_of(*player);
			drumParamManager = &player->params->manager;
		}
		else if (activeClip) {
			thisNoteRow = ((InstrumentClip*)activeClip)->getNoteRowForDrum(thisDrum, &noteRowIndex);

			// If a new Clip had just launched on this Kit, but an old Drum was still sounding which isn't present in
			// the new Clip. In a perfect world, maybe we'd instead have it check and cut the voice / Drum on switch.
			// This used to be E255
			if (!thisNoteRow) {
				soundDrum->killAllVoices();
				return;
			}
			drumParamManager = &thisNoteRow->params();
		}

		else {
			drumParamManager = soundDrum->clipless_params(); // the drum's own: no backup lookup on the render
		}

		auto* const rowStack =
		    published ? modelStack->addKitSlot(noteRowIndex) : modelStack->addNoteRow(noteRowIndex, thisNoteRow);
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    rowStack->addOtherTwoThings(soundDrum, drumParamManager);

		// According to our volume, we tell Drums to send less reverb
		soundDrum->render(modelStackWithThreeMainThings, buffer, reverbBuffer, sideChainHitPending,
		                  adjustments.reverbAmount(), shouldLimitDelayFeedback, adjustments.pitch(), nullptr);
		rendered = true;
	});

	// Tick ParamManagers
	if (playbackHandler.isEitherClockActive() && !playbackHandler.ticksLeftInCountIn && isClipActive) {

		// The sound-drum rows' expression: the kit's expression player ticks it
		active_sets().tick_samples(static_cast<int32_t>(buffer.size()));

		if (published) {
			for (const deluge::players::RowPlayer& row : clip->player().row_players()) {
				if (row.drum != nullptr && row.drum->type == DrumType::SOUND && !row.pending) {
					static_cast<SoundDrum*>(row.drum)->player().tick_samples(static_cast<int32_t>(buffer.size()));
				}
			}
			return rendered;
		}
		NoteRowVector* noteRows = &((InstrumentClip*)activeClip)->noteRows;
		for (int32_t i = 0; i < std::ssize(*noteRows); i++) {
			NoteRow* thisNoteRow = &(*noteRows)[i];

			// Just don't bother ticking other ones for now - their MPE doesn't need to interpolate.
			if (thisNoteRow->drum && thisNoteRow->drum->type == DrumType::SOUND) {
				static_cast<SoundDrum*>(thisNoteRow->drum)->player().tick_samples(static_cast<int32_t>(buffer.size()));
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
		const deluge::players::ManagerReads kitReads{*paramManager};
		deluge::model::RenderAdjustments adjustments =
		    channel_.bypassAdjustments(track_reads(kitReads), reverbAmountAdjust);
		channel_.rendered_last_time =
		    renderContent(modelStackWithTimelineCounter, output, nullptr, reverbBuffer, adjustments,
			              sideChainHitPending, shouldLimitDelayFeedback, isClipActive, 134217728, 134217728);
	}
	// render kit row with kit affect entire FX
	else {
		const deluge::players::ManagerReads kitReads{*paramManager};
		channel_.render(modelStackWithTimelineCounter, track_reads(kitReads), *paramManager, output,
		                {.reverb_buffer = reverbBuffer,
		                 .reverb_amount_adjust = reverbAmountAdjust,
		                 .side_chain_hit_pending = sideChainHitPending,
		                 .should_limit_delay_feedback = shouldLimitDelayFeedback,
		                 .is_clip_active = isClipActive,
		                 .output_type = OutputType::KIT,
		                 .recorder = recorder},
		                [&](const deluge::model::ContentBlock& c) {
			                return renderContent(modelStackWithTimelineCounter, c.buffer, nullptr, c.reverb_buffer,
							                     *c.adjustments, c.side_chain_hit_pending,
							                     c.should_limit_delay_feedback, c.is_clip_active, 134217728, 134217728);
		                });
		if (playbackHandler.isEitherClockActive() && !playbackHandler.ticksLeftInCountIn && isClipActive) {
			track_player().tick_samples(static_cast<int32_t>(output.size()));
		}
	}

	// For Midi and Gate rows, we need to call the render method of the arpeggiator post-output
	renderNonAudioArpPostOutput(output);
}

namespace {
/// @brief Give the kit's own arp its arp set's values for this block, less those the kit's arp does not play (so a
///        followed CC cannot move them).
void playKitArpValues(ArpeggiatorBase& arp, const deluge::players::ParamReads& reads) {
	deluge::note_devices::arp::params::Values values = reads.arp_values(); // every kit's sets hold its arp's set
	constexpr int32_t kOff = std::numeric_limits<int32_t>::min();          // an unsigned field's 0
	values.set(deluge::note_devices::arp::params::kChordPolyphony, kOff);
	values.set(deluge::note_devices::arp::params::kChordProbability, kOff);
	values.set(deluge::note_devices::arp::params::kSpreadOctave, kOff);
	arp.play_by(values);
}

/// @return @p stack naming the kit row the arp's code @p code plays: its model row @p row where the tier walks the
///         rows, else its slot alone, the render playing it as published.
auto* kit_row_stack(auto& stack, int32_t code, NoteRow* row) {
	return row != nullptr ? stack.addNoteRow(code, row) : stack.addKitSlot(code);
}
} // namespace

void Kit::setupAndRenderArpPreOutput(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                     ParamManager* paramManager, std::span<StereoSample> output) {
	ArpeggiatorSettings* arpSettings = getArpSettings();
	if (arpSettings == nullptr) {
		return;
	}
	rederive_arp();
	const deluge::players::ManagerReads kitReads{*paramManager};
	const deluge::players::ParamReads& reads = track_reads(kitReads);
	playKitArpValues(arpeggiator, reads);

	if (arpSettings->mode != ArpMode::OFF) {
		uint32_t gateThreshold = arpeggiator.values().unsigned_word(deluge::note_devices::arp::params::kGate);
		// The kit's arp set holds the rate as the knob, Q31 (playKitArpValues copied the same word).
		uint32_t phaseIncrement = arpSettings->getPhaseIncrement(
		    ArpeggiatorSettings::rate_from_knob(reads.arp_knob(deluge::note_devices::arp::params::kRate)));

		ArpReturnInstruction kitInstruction;
		arpeggiator.render(arpSettings, &kitInstruction, output.size(), gateThreshold, phaseIncrement);

		if (kitInstruction.glideNoteCodeOffPostArp[0] != ARP_NOTE_NONE) {
			// Glide note off
			if (const std::optional<ArpRow> arpRow = arp_row_at(kitInstruction.glideNoteCodeOffPostArp[0])) {
				if (Drum* const drum = arpRow->drum; drum != nullptr) {
					// Reset invertReverse for drum arpeggiator (done for every noteOff)
					drum->arpeggiator.invertReversedFromKitArp = false;
					// Do row note off
					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    kit_row_stack(*modelStackWithTimelineCounter, kitInstruction.glideNoteCodeOffPostArp[0],
						              arpRow->row)
					        ->addOtherTwoThings(deluge::model::owner_of(*drum), arpRow->params);
					drum->noteOff(modelStackWithThreeMainThings);
				}
			}
		}
		if (kitInstruction.noteCodeOffPostArp[0] != ARP_NOTE_NONE) {
			// Normal note off
			if (const std::optional<ArpRow> arpRow = arp_row_at(kitInstruction.noteCodeOffPostArp[0])) {
				if (Drum* const drum = arpRow->drum; drum != nullptr) {
					// Reset invertReverse for drum arpeggiator (done for every noteOff)
					drum->arpeggiator.invertReversedFromKitArp = false;
					// Do row note off
					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    kit_row_stack(*modelStackWithTimelineCounter, kitInstruction.noteCodeOffPostArp[0], arpRow->row)
					        ->addOtherTwoThings(deluge::model::owner_of(*drum), arpRow->params);
					drum->noteOff(modelStackWithThreeMainThings);
				}
			}
		}
		if (kitInstruction.arpNoteOn != nullptr && kitInstruction.arpNoteOn->noteCodeOnPostArp[0] != ARP_NOTE_NONE) {
			// Note on
			if (const std::optional<ArpRow> arpRow = arp_row_at(kitInstruction.arpNoteOn->noteCodeOnPostArp[0])) {
				if (Drum* const drum = arpRow->drum; drum != nullptr) {
					// Set the invertReverse flag for the drum arpeggiator
					drum->arpeggiator.invertReversedFromKitArp = kitInstruction.invertReversed;
					// Do row note on
					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    kit_row_stack(*modelStackWithTimelineCounter, kitInstruction.arpNoteOn->noteCodeOnPostArp[0],
						              arpRow->row)
					        ->addOtherTwoThings(deluge::model::owner_of(*drum), arpRow->params);
					drum->noteOn(modelStackWithThreeMainThings, kitInstruction.arpNoteOn->velocity,
					             kitInstruction.arpNoteOn->mpeValues, 0, kitInstruction.sampleSyncLengthOn, 0, 0);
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
	auto* const clip = static_cast<InstrumentClip*>(activeClip);
	// For MIDI and gate rows, the arpeggiator renders here; each plays its own set's values, the kit's clip player's
	// where it plays them
	const auto render_row = [&](NonAudioDrum* nonAudioDrum,
	                            std::optional<deluge::note_devices::arp::params::Values> played) {
		if (played) {
			nonAudioDrum->arpeggiator.play_by(*played);
		}

		if (nonAudioDrum->arpSettings.mode != ArpMode::OFF) {
			const deluge::note_devices::arp::params::Values& values = nonAudioDrum->arpeggiator.values();
			uint32_t gateThreshold = values.unsigned_word(deluge::note_devices::arp::params::kGate);
			// The arp's stored rate word is the knob, Q31.
			uint32_t phaseIncrement = nonAudioDrum->arpSettings.getPhaseIncrement(ArpeggiatorSettings::rate_from_knob(
			    deluge::dsp::Q<31>::from_raw(values[deluge::note_devices::arp::params::kRate])));

			ArpReturnInstruction instruction;
			nonAudioDrum->arpeggiator.render(&nonAudioDrum->arpSettings, &instruction, output.size(), gateThreshold,
			                                 phaseIncrement);
			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				if (instruction.glideNoteCodeOffPostArp[n] == ARP_NOTE_NONE) {
					break;
				}
				nonAudioDrum->noteOffPostArp(instruction.glideNoteCodeOffPostArp[n],
				                             instruction.glideOutputMIDIChannelOff[n]);
			}
			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				if (instruction.noteCodeOffPostArp[n] == ARP_NOTE_NONE) {
					break;
				}
				nonAudioDrum->noteOffPostArp(instruction.noteCodeOffPostArp[n], instruction.outputMIDIChannelOff[n]);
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
	};
	const auto non_audio = [](Drum* drum) {
		return drum != nullptr && (drum->type == DrumType::MIDI || drum->type == DrumType::GATE)
		           ? static_cast<NonAudioDrum*>(drum)
				   : nullptr;
	};
	if (clip->player().plays_published()) {
		for (const deluge::players::RowPlayer& row : clip->player().row_players()) {
			if (NonAudioDrum* drum = non_audio(row.drum); drum != nullptr && !row.pending && row.record != nullptr) {
				render_row(drum, active_sets().row_arp_values(row.id));
			}
		}
		return;
	}
	for (const NoteRow& row : clip->noteRows) {
		if (NonAudioDrum* drum = non_audio(row.drum)) {
			render_row(drum, active_sets().row_arp_values(row));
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
	for (Drum* thisDrum : drums()) {
		thisDrum->choke(nullptr);
	}
}

void Kit::resyncLFOs(bool reset_state) {
	for (Drum* thisDrum : drums()) {
		if (thisDrum && thisDrum->type == DrumType::SOUND) {
			((SoundDrum*)thisDrum)
			    ->request_lfo_resync(reset_state ? deluge::instruments::classic::types::LfoResync::ResetState
				                                 : deluge::instruments::classic::types::LfoResync::KeepState);
		}
	}
}

// newName must be allowed to be edited by this function
Error Kit::makeDrumNameUnique(std::string* name, int32_t startAtNumber) {

	model_log::debug("making unique newName:"_f);

	int32_t originalLength = name->size();

	do {
		char numberString[12];
		(void)deluge::base::text::format_int(numberString, startAtNumber);
		(*name).resize(originalLength);
		(*name).append(numberString);
		startAtNumber++;
	} while (getDrumFromName(name->c_str()));

	return Error::NONE;
}

void Kit::setupWithoutActiveClip(ModelStack* modelStack) {

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(nullptr);

	setupPatching(modelStackWithTimelineCounter);

	for (Drum* thisDrum : drums()) {
		if (thisDrum->type == DrumType::SOUND) {

			SoundDrum* soundDrum = (SoundDrum*)thisDrum;

			ParamManager* paramManager = deluge::bridge::held_params(soundDrum, nullptr);
			deluge::contract::check(paramManager, "E174"_f);
		}
	}
	bindPlayer();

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
				    modelStack->addNoteRow(i, thisNoteRow)->addOtherTwoThings(soundDrum, &thisNoteRow->params());

				soundDrum->ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(modelStackWithThreeMainThings);

				ModelStackWithParamCollection* modelStackWithParamCollection =
				    modelStackWithThreeMainThings->addParamCollectionSummary(
				        thisNoteRow->params().getPatchCableSetSummary());
				((PatchCableSet*)modelStackWithParamCollection->paramCollection)
				    ->setupPatching(deluge::model::sound_of(modelStackWithParamCollection->owner),
					                *modelStackWithParamCollection->paramManager);
			}
		}
	}

	else {
		for (Drum* thisDrum : drums()) {
			if (thisDrum->type == DrumType::SOUND) {

				SoundDrum* soundDrum = (SoundDrum*)thisDrum;

				ParamManager* paramManager = deluge::bridge::held_params(soundDrum, nullptr);
				deluge::contract::check(paramManager, "E172"_f);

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
	if (clipChanged && modelStack == nullptr) {
		bindPlayer(); // no clip: the players leave the old clip's sets
	}

	if (clipChanged) {

		resetDrumTempValues();
		auto* const clip =
		    modelStack != nullptr ? static_cast<InstrumentClip*>(modelStack->getTimelineCounter()) : nullptr;
		if (clip != nullptr && clip->player().plays_published()) {
			for (const deluge::players::RowPlayer& row : clip->player().row_players()) {
				if (row.drum != nullptr && !row.pending) {
					row.drum->noteRowAssignedTemp = true;
					row.drum->earlyNoteVelocity = 0;
				}
			}
		}
		else if (modelStack) {
			NoteRowVector* noteRows = &((InstrumentClip*)modelStack->getTimelineCounter())->noteRows;
			for (int32_t i = 0; i < std::ssize(*noteRows); i++) {
				NoteRow* thisNoteRow = &(*noteRows)[i];

				if (thisNoteRow->drum) { // In a perfect world we'd do this for every Drum, even any without NoteRows in
				                         // new Clip, but meh this'll be fine

					thisNoteRow->drum->noteRowAssignedTemp = true;
					thisNoteRow->drum->earlyNoteVelocity = 0;
				}
			}
		}
		bindPlayer();
		for (Drum* thisDrum : drums()) {
			if (!thisDrum->noteRowAssignedTemp) {
				thisDrum->drumWontBeRenderedForAWhile();
			}
		}

		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	}
	return clipChanged;
}

void Kit::bindPlayer() {
	bindTrack();
	for (Drum* drum : drums()) {
		if (drum->type == DrumType::SOUND) {
			bindDrum(*static_cast<SoundDrum*>(drum));
		}
	}
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
}

void Kit::bindTrack() {
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	auto* sets = activeClip != nullptr
	                 ? &activeClip->paramManager
	                 : static_cast<ParamManagerForTimeline*>(deluge::bridge::held_params(*this, nullptr));
	deluge::players::bindTo(track_player(), sets, activeClip != nullptr,
	                        deluge::players::positionOf(activeClip, nullptr), deluge::players::ownerKeyOf(*this));
}

deluge::players::OwnerPlayers Kit::playersFor(Clip& clip) {
	deluge::players::OwnerPlayers players = Instrument::playersFor(clip);
	players.instance = track_player_.plays(clip.paramManager) ? &track_player_ : nullptr;
	return players;
}

deluge::players::OwnerPlayers Kit::playersFor(InstrumentClip& clip, NoteRow& row) {
	deluge::players::OwnerPlayers players = Instrument::playersFor(clip, row);
	if (row.drum != nullptr && row.drum->type == DrumType::SOUND) {
		deluge::players::SoundPlayer& drum = static_cast<SoundDrum*>(row.drum)->player();
		players.instance = drum.plays(row.params()) ? &drum : nullptr;
	}
	return players;
}

ParamManagerForTimeline* Kit::played_params(Drum& drum) noexcept {
	auto* clip = static_cast<InstrumentClip*>(activeClip);
	if (clip == nullptr) {
		return drum.type == DrumType::SOUND ? static_cast<SoundDrum&>(drum).clipless_params() : nullptr;
	}
	if (clip->player().plays_published()) {
		const deluge::players::RowPlayer* player = clip->player().row_player_of(drum);
		return player != nullptr && player->params != nullptr ? &player->params->manager : nullptr;
	}
	NoteRow* row = clip->getNoteRowForDrum(&drum);
	return row != nullptr ? &row->params() : nullptr;
}

deluge::players::Binding* Kit::drum_player_of(const deluge::players::RowPlayer& row) {
	if (row.drum == nullptr || row.drum->type != DrumType::SOUND || row.params == nullptr) {
		return nullptr;
	}
	deluge::players::SoundPlayer& drum = static_cast<SoundDrum*>(row.drum)->player();
	return drum.plays(row.params->manager) ? &drum : nullptr;
}

void Kit::bindDrum(SoundDrum& drum) {
	auto* clip = static_cast<InstrumentClip*>(activeClip);
	// Where the drum's row stands: its row player's, on the render where it plays the clip's rows as published
	bool in_clip = false;
	deluge::players::Position at{};
	if (clip != nullptr && clip->player().plays_published()) {
		const deluge::players::RowPlayer* player = clip->player().row_player_of(drum);
		in_clip = player != nullptr && player->params != nullptr;
		at = deluge::players::positionOf(*clip, in_clip ? clip->player().slot_of(*player) : -1);
	}
	else {
		NoteRow* row = clip != nullptr ? clip->getNoteRowForDrum(&drum) : nullptr;
		in_clip = row != nullptr;
		at = deluge::players::positionOf(activeClip, row);
	}
	const std::optional<deluge::project::OwnerKey> owner =
	    drum.id() ? std::optional{deluge::project::OwnerKey{.owner = deluge::project::OwnerId::drum(*drum.id()),
		                                                    .clip_id = in_clip ? std::optional{activeClip->id()}
		                                                                       : std::nullopt}}
		          : std::nullopt;
	deluge::players::bindTo(drum.player(), played_params(drum), in_clip, at, owner);
	if (drum.player().bound()) {
		drum.performInitialPatching(drum.matrixBlock(drum.player(), Sound::PresetGather::ALL));
	}
}

void Kit::prepareForHibernationOrDeletion() {
	deluge::model::chainWontRender(*effectsOwner());

	for (Drum* thisDrum : drums()) {
		thisDrum->prepareForHibernation();
	}
}

void Kit::deleteBackedUpParamManagers(Song* song) {
	deluge::bridge::drop_held_params(this);
	// Retire the kit's clip-level-FX tree stores (keyed by Output::id) and, below, each
	// SoundDrum's per-drum stores (keyed by Drum::id), mirroring the held sets dropped above. See
	// SoundInstrument::deleteBackedUpParamManagers for the safety rationale. No-op when never saved (no id).
	if (std::optional<uint32_t> ownId = id()) {
		deluge::bridge::release_owner_lanes(*song, deluge::project::OwnerId::instrument(*ownId));
	}

	for (Drum* thisDrum : drums()) {
		if (thisDrum->type == DrumType::SOUND) {
			deluge::bridge::drop_held_params(*thisDrum);
			if (std::optional<uint32_t> drumId = thisDrum->id()) {
				deluge::bridge::release_owner_lanes(*song, deluge::project::OwnerId::drum(*drumId));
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

	rederive_arp();
	const deluge::players::ManagerReads kitReads{*paramManager};
	playKitArpValues(arpeggiator, track_reads(kitReads));

	ArpReturnInstruction kitInstruction;
	int32_t ticksTilNextKitArpEvent =
	    arpeggiator.doTickForward(arpSettings, &kitInstruction, currentPos, activeClip->currentlyPlayingReversed);

	if (kitInstruction.glideNoteCodeOffPostArp[0] != ARP_NOTE_NONE) {
		// Glide note off
		if (const std::optional<ArpRow> arpRow = arp_row_at(kitInstruction.glideNoteCodeOffPostArp[0])) {
			if (Drum* const drum = arpRow->drum; drum != nullptr) {
				// reset invertReverse for drum arpeggiator (done for every noteOff)
				drum->arpeggiator.invertReversedFromKitArp = false;
				// Do row note off
				ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
				    kit_row_stack(*modelStackWithTimelineCounter, kitInstruction.glideNoteCodeOffPostArp[0],
					              arpRow->row)
				        ->addOtherTwoThings(deluge::model::owner_of(*drum), arpRow->params);
				drum->noteOff(modelStackWithThreeMainThings);
			}
		}
	}
	if (kitInstruction.noteCodeOffPostArp[0] != ARP_NOTE_NONE) {
		// Normal note off
		if (const std::optional<ArpRow> arpRow = arp_row_at(kitInstruction.noteCodeOffPostArp[0])) {
			if (Drum* const drum = arpRow->drum; drum != nullptr) {
				// reset invertReverse for drum arpeggiator (done for every noteOff)
				drum->arpeggiator.invertReversedFromKitArp = false;
				// Do row note off
				ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
				    kit_row_stack(*modelStackWithTimelineCounter, kitInstruction.noteCodeOffPostArp[0], arpRow->row)
				        ->addOtherTwoThings(deluge::model::owner_of(*drum), arpRow->params);
				drum->noteOff(modelStackWithThreeMainThings);
			}
		}
	}
	if (kitInstruction.arpNoteOn != nullptr && kitInstruction.arpNoteOn->noteStatus[0] == ArpNoteStatus::PENDING
	    && kitInstruction.arpNoteOn->noteCodeOnPostArp[0] != ARP_NOTE_NONE) {
		// Note on
		if (const std::optional<ArpRow> arpRow = arp_row_at(kitInstruction.arpNoteOn->noteCodeOnPostArp[0])) {
			if (Drum* const drum = arpRow->drum; drum != nullptr) {
				// Set the invertReverse flag for the drum arpeggiator
				drum->arpeggiator.invertReversedFromKitArp = kitInstruction.invertReversed;
				// Do row note on
				ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
				    kit_row_stack(*modelStackWithTimelineCounter, kitInstruction.arpNoteOn->noteCodeOnPostArp[0],
					              arpRow->row)
				        ->addOtherTwoThings(deluge::model::owner_of(*drum), arpRow->params);
				drum->noteOn(modelStackWithThreeMainThings, kitInstruction.arpNoteOn->velocity,
				             kitInstruction.arpNoteOn->mpeValues, 0, kitInstruction.sampleSyncLengthOn, 0, 0);
				// no check needed - will be held by the drum's own arp if it can't start immediately
				kitInstruction.arpNoteOn->noteStatus[0] = ArpNoteStatus::PLAYING;
			}
		}
	}

	ticksTilNextArpEvent = std::min(ticksTilNextArpEvent, ticksTilNextKitArpEvent);

	auto* const clip = static_cast<InstrumentClip*>(activeClip);
	// Each row's own arp: its code is its row's place as the tier plays the rows (arp_row_at())
	const auto tick_row = [&](int32_t code, Drum* drum, ParamManagerForTimeline& params, NoteRow* row) {
		ArpReturnInstruction instruction;

		ModelStackWithNoteRow* modelStackWithNoteRow = kit_row_stack(*modelStackWithTimelineCounter, code, row);

		int32_t currentPosThisRow = currentPos;
		if (clipIsActive && row != nullptr && row->hasIndependentPlayPos()) {
			currentPosThisRow = deluge::players::row_play_view(*clip, *row).pos;
		}
		else if (clipIsActive && row == nullptr) {
			if (const std::optional<deluge::players::SlotPlay> at = clip->player().slot_play(code);
			    at && at->independent) {
				currentPosThisRow = at->pos;
			}
		}

		bool reversed = (clipIsActive && modelStackWithNoteRow->isCurrentlyPlayingReversed());

		int32_t ticksTilNextArpEventThisDrum =
		    drum->arpeggiator.doTickForward(&drum->arpSettings, &instruction, currentPosThisRow, reversed);

		if (drum->type == DrumType::SOUND) {
			SoundDrum* soundDrum = (SoundDrum*)drum;

			ModelStackWithSoundFlags* modelStackWithSoundFlags =
			    modelStackWithNoteRow->addOtherTwoThings(soundDrum, &params)->addSoundFlags();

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
		else if (drum->type == DrumType::MIDI || drum->type == DrumType::GATE) {
			NonAudioDrum* nonAudioDrum = (NonAudioDrum*)drum;

			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				if (instruction.glideNoteCodeOffPostArp[n] == ARP_NOTE_NONE) {
					break;
				}
				nonAudioDrum->noteOffPostArp(instruction.glideNoteCodeOffPostArp[n],
				                             instruction.glideOutputMIDIChannelOff[n]);
			}
			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				if (instruction.noteCodeOffPostArp[n] == ARP_NOTE_NONE) {
					break;
				}
				nonAudioDrum->noteOffPostArp(instruction.noteCodeOffPostArp[n], instruction.outputMIDIChannelOff[n]);
			}
			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				if (instruction.arpNoteOn == nullptr || instruction.arpNoteOn->noteCodeOnPostArp[n] == ARP_NOTE_NONE) {
					break;
				}
				nonAudioDrum->noteOnPostArp(instruction.arpNoteOn->noteCodeOnPostArp[n], instruction.arpNoteOn, n);
				instruction.arpNoteOn->noteStatus[n] = ArpNoteStatus::PLAYING;
			}
		}

		ticksTilNextArpEvent = std::min(ticksTilNextArpEvent, ticksTilNextArpEventThisDrum);
	};
	if (clip->player().plays_published()) {
		for (deluge::players::RowPlayer& row : clip->player().row_players()) {
			if (!row.pending && row.record != nullptr && row.drum != nullptr && row.params != nullptr) {
				tick_row(clip->player().slot_of(row), row.drum, row.params->manager, nullptr);
			}
		}
	}
	else {
		for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
			NoteRow& row = clip->noteRows[i];
			if (row.drum != nullptr) {
				tick_row(i, row.drum, row.params(), &row);
			}
		}
	}

	return ticksTilNextArpEvent;
}

int32_t Kit::arp_code_of(const Drum& drum, const ModelStackWithNoteRow* hint) {
	auto* clip = static_cast<InstrumentClip*>(activeClip);
	if (clip == nullptr) {
		return -1;
	}
	if (clip->player().plays_published()) {
		const deluge::players::RowPlayer* player = clip->player().row_player_of(drum);
		return player != nullptr && !player->pending ? clip->player().slot_of(*player) : -1;
	}
	// The hint's row, when it is the clip's row for the drum: its place in the clip's rows, whatever id the stack
	// carries. The sequencer and auditioning pass it, so no note searches every row (O(rows^2) per step).
	const NoteRow* noteRow = hint != nullptr ? hint->getNoteRowAllowNull() : nullptr;
	if (noteRow != nullptr && noteRow->drum == &drum && hint->getTimelineCounterAllowNull() == clip) {
		const std::ptrdiff_t at = noteRow - clip->noteRows.data();
		if (at >= 0 && at < std::ssize(clip->noteRows)) {
			return static_cast<int32_t>(at);
		}
	}
	int32_t index = -1;
	return clip->getNoteRowForDrum(const_cast<Drum*>(&drum), &index) != nullptr ? index : -1;
}

std::optional<Kit::ArpRow> Kit::arp_row_at(int32_t code) {
	auto* clip = static_cast<InstrumentClip*>(activeClip);
	if (clip == nullptr || code < 0) {
		return std::nullopt;
	}
	if (clip->player().plays_published()) {
		deluge::players::RowPlayer* player = clip->player().slot_player(code);
		if (player == nullptr || player->params == nullptr) {
			return std::nullopt;
		}
		return ArpRow{.drum = player->drum, .params = &player->params->manager, .row = nullptr};
	}
	if (code >= std::ssize(clip->noteRows)) {
		return std::nullopt;
	}
	NoteRow& row = clip->noteRows[code];
	return ArpRow{.drum = row.drum, .params = &row.params(), .row = &row};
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
	rederive_arp();
	drumIndex = arp_code_of(*drum, modelStack);
	if (drumIndex != -1) {
		// Check if kit arp is bypassed
		if (!drum->arpSettings.includeInKitArp) {
			drum->noteOn(modelStack, velocity, mpeValues, fromMIDIChannel, sampleSyncLength, ticksLate, samplesLate);
			return;
		}
		else if (drum->type == DrumType::SOUND) {
			ModelStackWithSoundFlags* modelStackWithSoundFlags = modelStack->addSoundFlags();
			if (!((SoundDrum*)drum)->allowNoteTails(modelStackWithSoundFlags, true)) {
				// If sound doesn't allow note tails, it cannot be included in the kit arp, as it doesn't produce note
				// offs and will get us stuck notes
				drum->noteOn(modelStack, velocity, mpeValues, fromMIDIChannel, sampleSyncLength, ticksLate,
				             samplesLate);
				return;
			}
		}

		// If kit arp not bypassed, execute instruction
		kitInstruction.sampleSyncLengthOn = sampleSyncLength;
		arpeggiator.noteOn(arpSettings, drumIndex, velocity, &kitInstruction, fromMIDIChannel, mpeValues);
		if (const std::optional<deluge::project::KitRowId> lane = drum->lane()) {
			arpeggiator.hold_lane(drumIndex, *lane);
		}
		if (kitInstruction.arpNoteOn != nullptr && kitInstruction.arpNoteOn->noteCodeOnPostArp[0] != ARP_NOTE_NONE) {
			// Set the invertReverse flag for the drum arpeggiator
			drum->arpeggiator.invertReversedFromKitArp = kitInstruction.invertReversed;
			// Do row note on
			drum->noteOn(modelStack, kitInstruction.arpNoteOn->velocity, kitInstruction.arpNoteOn->mpeValues, 0,
			             sampleSyncLength, ticksLate, samplesLate);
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
	rederive_arp();
	drumIndex = arp_code_of(*drum, modelStack);
	if (drumIndex != -1) {
		// Check if kit arp is bypassed
		if (!drum->arpSettings.includeInKitArp) {
			// Forced to be excluded from kit arp
			// reset invertReverse for drum arpeggiator (done for every noteOff)
			drum->arpeggiator.invertReversedFromKitArp = false;
			// Do row note off
			drum->noteOff(modelStack, velocity);
			return;
		}
		else if (drum->type == DrumType::SOUND) {
			ModelStackWithSoundFlags* modelStackWithSoundFlags = modelStack->addSoundFlags();
			if (!((SoundDrum*)drum)->allowNoteTails(modelStackWithSoundFlags, true)) {
				// If sound doesn't allow note tails, it cannot be included in the kit arp, as it doesn't produce note
				// offs and will get us stuck notes
				// Just send the note directly to the drum
				// reset invertReverse for drum arpeggiator (done for every noteOff)
				drum->arpeggiator.invertReversedFromKitArp = false;
				// Do row note off
				drum->noteOff(modelStack, velocity);
				return;
			}
		}

		// If kit arp not bypassed, execute instruction
		arpeggiator.noteOff(arpSettings, drumIndex, &kitInstruction);
		if (kitInstruction.noteCodeOffPostArp[0] != ARP_NOTE_NONE) {
			// reset invertReverse for drum arpeggiator (done for every noteOff)
			drum->arpeggiator.invertReversedFromKitArp = false;
			// Do row note off
			drum->noteOff(modelStack, velocity);
		}
	}
}

GateDrum* Kit::getGateDrumForChannel(int32_t gateChannel) {
	std::vector<Drum*> scratch;
	if (currentSong == nullptr) {
		for (Drum* drum : drums()) {
			scratch.push_back(drum);
		}
	}
	const std::span<Drum* const> rows = currentSong != nullptr
	                                        ? deluge::model::kit_rows_of(*currentSong, *this, scratch)
	                                        : std::span<Drum* const>{scratch};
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
	for (Drum* thisDrum : drums()) {
		thisDrum->noteRowAssignedTemp = 0;
	}
}

deluge::model::ReverbCandidate Kit::reverbCandidate(deluge::model::ReverbCandidate best) {
	if (!activeClip) {
		return best;
	}
	// The kit's own send first, then its drums', in note-row order.
	const deluge::players::ManagerReads kitReads{activeClip->paramManager};
	best = channel_.reverbCandidate(best, track_reads(kitReads));
	auto* clip = static_cast<InstrumentClip*>(activeClip);
	if (clip->player().plays_published()) {
		for (const deluge::players::RowPlayer& row : clip->player().row_players()) {
			if (!row.pending && row.params != nullptr && row.drum != nullptr && row.drum->type == DrumType::SOUND) {
				best = static_cast<SoundDrum*>(row.drum)->reverbCandidate(best, row.params->manager);
			}
		}
		return best;
	}
	for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
		NoteRow* thisNoteRow = &clip->noteRows[i];
		if (!thisNoteRow->drum || thisNoteRow->drum->type != DrumType::SOUND) {
			continue;
		}
		best = static_cast<SoundDrum*>(thisNoteRow->drum)->reverbCandidate(best, thisNoteRow->params());
	}
	return best;
}

void Kit::receivedNoteForDrum(ModelStackWithTimelineCounter* modelStack, deluge::midi::GroupRef from, bool on,
                              int32_t channel, int32_t note, int32_t velocity, bool shouldRecordNotes,
                              bool* doingMidiThru, Drum* thisDrum) {
	// do we need to update the selected drum?
	if (midiEngine.midiSelectKitRow) {
		post_midi_selection(thisDrum);
	}

	// If MIDIDrum, outputting same note, then don't additionally do thru
	if (doingMidiThru && thisDrum->type == DrumType::MIDI && ((MIDIDrum*)thisDrum)->channel() == channel
	    && ((MIDIDrum*)thisDrum)->note() == note) {
		*doingMidiThru = false;
	}

	// The row the note-editing MPE reports go to: the clip's row for the drum (none, and nothing reported, when the
	// clip has no row for it), or no row with no clip.
	auto noteRowFor = [&]() -> ModelStackWithNoteRow* {
		auto* clip = static_cast<InstrumentClip*>(modelStack->getTimelineCounterAllowNull());
		if (clip == nullptr) {
			return modelStack->addNoteRow(0, nullptr);
		}
		const std::optional<deluge::project::KitRowId> lane = thisDrum->lane();
		ModelStackWithNoteRow* withRow =
		    lane ? deluge::bridge::drum_stack_on(*modelStack, *this, clip, *lane) : nullptr;
		return withRow != nullptr && withRow->getNoteRowAllowNull() != nullptr ? withRow : nullptr;
	};

	// Note-on
	if (on) {
		const bool mpeInput = from.group().zones(deluge::midi::Direction::In).is_member(static_cast<uint8_t>(channel));
		// If input is MPE, we need to give the Drum the most recent MPE expression values received on the channel on
		// the Device. It doesn't keep track of these when a note isn't on, and even if it did this new note might be on
		// a different channel (just same notecode). And if non-MPE input, just set those finger-level MPE values to 0.
		// If an MPE instrument had been used just before, it could have left them set to something.
		for (int32_t i = 0; i < kNumExpressionDimensions; i++) {
			thisDrum->lastExpressionInputsReceived[BEND_RANGE_FINGER_LEVEL][i] =
			    mpeInput ? from.group().expression_values(static_cast<uint8_t>(channel))[i] >> 8 : 0;
		}

		deluge::model::live_note::NoteOn noteOn{.velocity = velocity,
		                                        .record_mpe = mpeInput,
		                                        .midi_channel = channel,
		                                        .in_count_in = playbackHandler.count_in_active()};
		thisDrum->getCombinedExpressionInputs(noteOn.mpe.data());
		(void)deluge::model::live_note::drum_on(*modelStack, *this, *thisDrum, noteOn, shouldRecordNotes);

		// MPE stuff - if editing note, we need to take note of the initial values which might have been sent before
		// this note-on (on the row it played: the arrangement's clone's, if recording cloned the clip).
		if (ModelStackWithNoteRow* withRow = noteRowFor(); withRow != nullptr) {
			if (const std::optional<deluge::project::NoteRowAddress> row = deluge::edits::noteRowAddressFor(*withRow)) {
				deluge::model::mpe_note_on(*row, noteOn.mpe);
			}
		}
	}

	// Note-off
	else {
		if (ModelStackWithNoteRow* withRow = noteRowFor(); withRow != nullptr) {
			if (const std::optional<deluge::project::NoteRowAddress> row = deluge::edits::noteRowAddressFor(*withRow)) {
				deluge::model::mpe_note_off(*row);
			}
		}
		deluge::model::live_note::drum_off(*modelStack, *this, *thisDrum, velocity, shouldRecordNotes);
	}
}

void Kit::post_midi_selection(Drum* drum) {
	midi_selection_.store(drum, std::memory_order_release);
	deluge::base::notify::raise(deluge::base::notify::Dirty::SelectedDrum);
}

void Kit::offerReceivedNote(ModelStackWithTimelineCounter* modelStack, deluge::midi::GroupRef from, bool on,
                            int32_t channel, int32_t note, int32_t velocity, bool shouldRecordNotes,
                            bool* doingMidiThru) {
	InstrumentClip* instrumentClip = (InstrumentClip*)modelStack->getTimelineCounterAllowNull(); // Yup it might be NULL
	MIDIMatchType match = midiInput.checkMatch(from, channel);
	if (match != MIDIMatchType::NO_MATCH) {
		auto rootNote = midiInput.noteOrCC == 255 ? 0 : midiInput.noteOrCC;
		receivedNoteForKit(modelStack, from, on, channel, note - rootNote, velocity, shouldRecordNotes, doingMidiThru,
		                   instrumentClip);
		return;
	}

	if (!id()) {
		return;
	}
	// Each row whose input the note sounds (any kind of MPE match sounds it) or, failing that, whose mute it matches.
	// The hits are collected before any is acted on.
	deluge::midi::IndexedHits hits;
	deluge::midi::mappingIndex().forEachLaneMatch(*id(), from, channel, note,
	                                              [&](const deluge::midi::IndexedEntry& hit) { hits.push_back(hit); });
	for (const deluge::midi::IndexedEntry& hit : hits) {
		const auto* input = std::get_if<deluge::project::LaneInputTarget>(&hit.target);
		const auto* mute = std::get_if<deluge::project::DrumMuteTarget>(&hit.target);
		Drum* thisDrum = drumWithId(input != nullptr ? input->drum_id : mute->drum_id);
		if (thisDrum == nullptr) {
			continue;
		}

		if (input != nullptr) {
			receivedNoteForDrum(modelStack, from, on, channel, note, velocity, shouldRecordNotes, doingMidiThru,
			                    thisDrum);
		}
		// Or if this is the Drum's mute command. A row the note sounds is never muted by it, so learning one note to
		// both does not confuse the two.
		else if (instrumentClip && on) {

			ModelStackWithNoteRow* modelStackWithNoteRow =
			    thisDrum->lane() ? deluge::bridge::drum_stack_on(*modelStack, *this, instrumentClip, *thisDrum->lane())
				                 : nullptr;

			NoteRow* thisNoteRow =
			    modelStackWithNoteRow != nullptr ? modelStackWithNoteRow->getNoteRowAllowNull() : nullptr;

			if (thisNoteRow) {
				deluge::edits::toggle_row_mute(*instrumentClip, *thisNoteRow, *modelStack->song);

				deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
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

void Kit::offerReceivedPitchBend(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                 deluge::midi::GroupRef from, uint8_t channel, uint8_t data1, uint8_t data2,
                                 bool* doingMidiThru) {
	InstrumentClip* instrumentClip =
	    (InstrumentClip*)modelStackWithTimelineCounter->getTimelineCounterAllowNull(); // Yup it might be NULL
	MIDIMatchType match = midiInput.checkMatch(from, channel);
	if (match != MIDIMatchType::NO_MATCH) {
		receivedPitchBendForKit(modelStackWithTimelineCounter, from, match, channel, data1, data2, doingMidiThru);
		return;
	}

	for (Drum* thisDrum : drums()) {
		MIDIMatchType match = thisDrum->midiInput.checkMatch(from, channel);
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
void Kit::offerReceivedCC(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, deluge::midi::GroupRef from,
                          uint8_t channel, uint8_t ccNumber, uint8_t value, bool* doingMidiThru) {
	InstrumentClip* instrumentClip =
	    (InstrumentClip*)modelStackWithTimelineCounter->getTimelineCounterAllowNull(); // Yup it might be NULL
	MIDIMatchType match = midiInput.checkMatch(from, channel);
	if (match != MIDIMatchType::NO_MATCH) {
		receivedCCForKit(modelStackWithTimelineCounter, from, match, channel, ccNumber, value, doingMidiThru,
		                 instrumentClip);
		return;
	}
	if (ccNumber != 74) {
		return;
	}
	if (!from.group().zones(deluge::midi::Direction::In).is_member(static_cast<uint8_t>(channel))) {
		return;
	}

	for (Drum* thisDrum : drums()) {
		MIDIMatchType match = thisDrum->midiInput.checkMatch(from, channel);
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
void Kit::receivedPitchBendForKit(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                  deluge::midi::GroupRef from, MIDIMatchType match, uint8_t channel, uint8_t data1,
                                  uint8_t data2, bool* doingMidiThru) {

	std::vector<Drum*> scratch;
	for (Drum* thisDrum : deluge::model::kit_rows_of(*modelStackWithTimelineCounter->song, *this, scratch)) {
		receivedPitchBendForDrum(modelStackWithTimelineCounter, thisDrum, data1, data2, match, channel, doingMidiThru);
	}
}

/// maps a note received on kit input channel to a drum. Note is zero indexed to first drum
void Kit::receivedNoteForKit(ModelStackWithTimelineCounter* modelStack, deluge::midi::GroupRef from, bool on,
                             int32_t channel, int32_t note, int32_t velocity, bool shouldRecordNotes,
                             bool* doingMidiThru, InstrumentClip* clip) {
	Drum* thisDrum = getDrumFromNoteCode(clip, note); // clip can be null; this Kit is its output anyway

	if (thisDrum) {
		receivedNoteForDrum(modelStack, from, on, channel, note, velocity, shouldRecordNotes, doingMidiThru, thisDrum);
	}
}

/// for learning a whole kit to a single channel, offer cc to all drums
void Kit::receivedCCForKit(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, deluge::midi::GroupRef from,
                           MIDIMatchType match, uint8_t channel, uint8_t ccNumber, uint8_t value, bool* doingMidiThru,
                           Clip* clip) {
	if (match != MIDIMatchType::MPE_MASTER && match != MIDIMatchType::MPE_MEMBER) {
		return;
	}
	if (ccNumber != 74) {
		return;
	}
	if (!from.group().zones(deluge::midi::Direction::In).is_member(static_cast<uint8_t>(channel))) {
		return;
	}

	// clip can be null (no active Clip); this Kit is its output anyway
	for (Drum* thisDrum : drums()) {
		receivedMPEYForDrum(modelStackWithTimelineCounter, thisDrum, match, channel, value);
	}
}

void Kit::receivedAftertouchForKit(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                   deluge::midi::GroupRef from, MIDIMatchType match, int32_t channel, int32_t value,
                                   int32_t noteCode, bool* doingMidiThru) {
	// Channel pressure message...
	if (noteCode == -1) {
		for (Drum* thisDrum : drums()) {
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
void Kit::offerReceivedAftertouch(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                  deluge::midi::GroupRef from, int32_t channel, int32_t value, int32_t noteCode,
                                  bool* doingMidiThru) {

	InstrumentClip* instrumentClip =
	    (InstrumentClip*)modelStackWithTimelineCounter->getTimelineCounterAllowNull(); // Yup it might be NULL
	MIDIMatchType match = midiInput.checkMatch(from, channel);
	if (match != MIDIMatchType::NO_MATCH) {
		receivedAftertouchForKit(modelStackWithTimelineCounter, from, match, channel, value, noteCode, doingMidiThru);
		return;
	}

	for (Drum* thisDrum : drums()) {
		int32_t level = BEND_RANGE_FINGER_LEVEL;
		if (noteCode == -1) { // Channel pressure message...
			MIDIMatchType match = thisDrum->midiInput.checkMatch(from, channel);
			if (match != MIDIMatchType::NO_MATCH) {
				receivedAftertouchForDrum(modelStackWithTimelineCounter, thisDrum, match, channel, value);
			}
		}

		// Or a polyphonic aftertouch message - these aren't allowed for MPE except on the "master" channel.
		else {
			if (thisDrum->midiInput.equalsNoteOrCCAllowMPEMasterChannels(from, channel, noteCode)
			    && channel == thisDrum->lastMIDIChannelAuditioned) {
				receivedAftertouchForDrum(modelStackWithTimelineCounter, thisDrum, MIDIMatchType::CHANNEL, channel,
				                          value);
			}
		}
	}
}

void Kit::offerBendRangeUpdate(ModelStack* modelStack, deluge::midi::GroupRef from, int32_t channelOrZone,
                               int32_t whichBendRange, int32_t bendSemitones) {

	if (whichBendRange == BEND_RANGE_MAIN) {
		return; // This is not used in Kits for Drums. Drums use their BEND_RANGE_FINGER_LEVEL for both kinds of bend.
	}
	// TODO: Hmm, for non-MPE instruments we'd want to use this kind of bend range update and just paste it into
	// BEND_RANGE_FINGER_LEVEL though...

	for (Drum* thisDrum : drums()) {
		if (thisDrum->midiInput.equalsChannelOrZone(&from.device(), channelOrZone)) {

			if (activeClip) {
				NoteRow* noteRow = ((InstrumentClip*)activeClip)->getNoteRowForDrum(thisDrum);
				if (noteRow) {
					ExpressionParamSet* expressionParams = noteRow->params().getOrCreateExpressionParamSet();
					if (expressionParams) {
						if (!deluge::bridge::bend_automated_in(*modelStack->song, *activeClip,
						                                       deluge::model::owner_of(*thisDrum), noteRow)) {
							deluge::edits::bendRangeFor(*this, static_cast<InstrumentClip*>(activeClip), noteRow,
							                            whichBendRange, bendSemitones);
						}
					}
				}
			}
			else {
				// ParamManager* paramManager = deluge::bridge::held_params(thisDrum,
				// NULL); // TODO...
			}
		}
	}
}

bool Kit::isNoteRowStillAuditioningAsLinearRecordingEnded(NoteRow* noteRow) {
	return (noteRow->drum && noteRow->drum->auditioned && !noteRow->drum->earlyNoteVelocity);
}

void Kit::stopAnyAuditioning(ModelStack* modelStack) {

	for (Drum* thisDrum : drums()) {
		if (thisDrum->auditioned && thisDrum->lane()) {
			audition_off(*modelStack->song, static_cast<InstrumentClip*>(activeClip), *thisDrum->lane());
		}
	}
}

bool Kit::isAnyAuditioningHappening() {
	for (Drum* thisDrum : drums()) {
		if (thisDrum->auditioned) {
			return true;
		}
	}
	return false;
}

void Kit::audition_on(Song& song, InstrumentClip* clip, deluge::project::KitRowId lane, int32_t velocity,
                      const int16_t* mpe, int32_t from_channel) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* stack = deluge::bridge::drum_stack_at(memory, song, *this, clip, lane);
	if (stack == nullptr) {
		return;
	}
	Drum* drum = this->drum(lane);
	NoteRow* noteRow = stack->getNoteRowAllowNull();

	// don't audition this note row if there is a drone note that is currently sounding
	if (noteRow != nullptr) {
		if (noteRow->isDroning(stack->getLoopLength())
		    && deluge::players::row_sounding(*static_cast<InstrumentClip*>(stack->getTimelineCounter()), *noteRow)) {
			return;
		}
		deluge::contract::check(
		    !(!noteRow->params().containsAnyMainParamCollections() && drum->type == DrumType::SOUND), "E313"_f);
	}
	else if (drum->type == DrumType::SOUND && stack->paramManager == nullptr) {
		// Ron got this, June 2020, while "dragging" a row vertically in arranger
		deluge::contract::fail("E314"_f);
	}

	noteOnPreKitArp(stack, drum, velocity, mpe, from_channel);

	if (!activeClip || ((InstrumentClip*)activeClip)->allowNoteTails(stack)) {
		drum->auditioned = true;
	}

	drum->lastMIDIChannelAuditioned = from_channel;
}

void Kit::audition_off(Song& song, InstrumentClip* clip, deluge::project::KitRowId lane) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* stack = deluge::bridge::drum_stack_at(memory, song, *this, clip, lane);
	if (stack == nullptr) {
		return;
	}
	Drum* drum = this->drum(lane);
	NoteRow* noteRow = stack->getNoteRowAllowNull();

	drum->auditioned = false;
	drum->lastMIDIChannelAuditioned = MIDI_CHANNEL_NONE; // So it won't record any more MPE
	drum->earlyNoteStillActive = false;

	// here we check if this note row has a drone note that is currently sounding
	// in which case we don't want to stop it from sounding
	if (noteRow != nullptr && noteRow->isDroning(stack->getLoopLength())
	    && deluge::players::row_sounding(*static_cast<InstrumentClip*>(stack->getTimelineCounter()), *noteRow)) {
		return;
	}

	// Should make ALPHA_OR_BETA_VERSION after V3.0.0 release
	deluge::contract::check(!(drum->type == DrumType::SOUND && noteRow == nullptr && stack->paramManager == nullptr),
	                        "E312"_f);

	noteOffPreKitArp(stack, drum);

	if (activeClip) {
		activeClip->expectEvent(); // Because the absence of auditioning here means sequenced notes may play
	}
}

void Kit::note_on_pre_arp(Song& song, InstrumentClip& clip, deluge::project::KitRowId lane, int32_t velocity,
                          const int16_t* mpe, int32_t from_channel, uint32_t sample_sync_length, int32_t ticks_late,
                          uint32_t samples_late) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	if (ModelStackWithThreeMainThings* stack = deluge::bridge::drum_stack_at(memory, song, *this, &clip, lane)) {
		noteOnPreKitArp(stack, drum(lane), velocity, mpe, from_channel, sample_sync_length, ticks_late, samples_late);
	}
}

void Kit::note_off_pre_arp(Song& song, InstrumentClip& clip, deluge::project::KitRowId lane, int32_t velocity) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	if (ModelStackWithThreeMainThings* stack = deluge::bridge::drum_stack_at(memory, song, *this, &clip, lane)) {
		noteOffPreKitArp(stack, drum(lane), velocity);
	}
}
