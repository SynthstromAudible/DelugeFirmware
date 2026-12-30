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

// The clip's storage half: reading and writing it. Interaction and storage only (no render path reaches it), so it
// runs from SDRAM (sdram_sources.txt).

#include "definitions.h"
#include "definitions_cxx.hpp"
#include "io/midi/midi_device.h"
#include "io/midi/midi_engine.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/channel/instance_copy.h"
#include "model/channel/recording_changes.h"
#include "model/channel/take_repeats.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/keyboard_columns_file.h"
#include "model/clip/note_regrouper.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/edit.h"
#include "model/edits/lane_capture.h"
#include "model/edits/record_note.h"
#include "model/edits/reversible_edit.h"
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
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/staged_repeat.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/active_clip_sets.h"
#include "processing/players/clip_player.h"
#include "processing/players/param_reads.h"
#include "processing/players/player_block.h"
#include "processing/players/row_player.h"
#include "processing/sound/sound_instrument.h"
#include "project/doc_clip_fields.h"
#include "project/iterance.h"
#include "project/keyboard_state.h"
#include "project/lane_write_scope.h"
#include "project/main_keys.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
#include "project/schema/values_schema.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"
#include "util/functions.h"
#include "util/misc.h"
import std.compat;
import deluge.base.text.number_format;
import deluge.base.text.ascii;
#include <strings.h>

#include "model/drum/gate_drum.h" // IWYU pragma: keep — it makes GateDrums and passes them as Drum*; kit.h declares the class opaquely
#include "model/model_log.h"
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

using deluge::model::model_log;

using deluge::ui::gfx::Color;

using deluge::project::Iterance;

namespace params = deluge::modulation::params;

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
								if (song_firmware_version
								    < deluge::serialization::version::FirmwareVersion::community({1, 1, 0})) {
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
