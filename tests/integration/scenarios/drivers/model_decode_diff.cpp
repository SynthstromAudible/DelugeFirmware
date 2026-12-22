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

// The model decodes a song as the engine loader reads it: load a song, save it (the save gives every clip, output and
// drum an id), load the saved bytes with the engine (E) and decode the same bytes with the model alone (D), and
// require D's records to equal the model records E's load left behind.
//
//   model_decode_diff <song.XML>
//   model_decode_diff --preset <preset.XML> <SYNTH|KIT> [song tick magnitude, default 1]
//
// A preset is loaded into a fresh song of that tick magnitude as the app loads one and compared with the model's
// decode of the same bytes; the defaults a new sound, chain and arp take follow the song's magnitude.
//
// Exit: 0 = equal; 1 = load error; 2 = usage/IO; 3 = a record differs (printed).

#include "definitions_cxx.hpp"
#include "instruments/classic/deluge_synth.h"
#include "memory/general_memory_allocator.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/fx/chain_params.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/project_bridge/song_serialization.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "plugin/plugin.h"
#include "plugin/types/param.h"
#include "plugin/types/param_naming.h"
#include "plugin/types/plugin_id.h"
#include "project/arp_codec.h"
#include "project/arp_record.h"
#include "project/backed_params.h"
#include "project/baseline_names.h"
#include "project/baselines.h"
#include "project/codec.h"
#include "project/doc_clip.h"
#include "project/doc_output.h"
#include "project/document.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"
#include "project/mapping_table.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/preset_document.h"
#include "project/record_store.h"
#include "project/scale_settings.h"
#include "project/song_codec.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "scenarios/drivers/tree_load.h"
#include "serialization/tree.h"
#include "storage/document_format.h"
#include "storage/storage_manager.h"
#include "storage/tree_document.h"
#include "storage/value_tree_deserializer.h"
#include "support/printers/doc_note_printer.h"
#include "support/printers/param_state_printer.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <format>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "model/project_bridge/controls_bridge.h"
#include "scenarios/drivers/driver.h"
#include "support/current_song.h"

namespace {

/// What the param comparison compared, printed when it passes.
struct ParamCounts {
	size_t owners = 0;
	size_t sets = 0;
	size_t lanes = 0;
};

using deluge::project::SongDocument;
using deluge::scenarios::driver::Io;

Io io;

Song* load_song(char* xml, size_t xmlLen, deluge::storage::DocumentFormat format, Error* loadErr) {
	void* mem = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* song = new (mem) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);
	std::optional<deluge::serialization::Value> tree = parseDocument(std::string_view(xml, xmlLen), format);
	Error e = Error::FILE_CORRUPTED;
	if (tree) {
		deluge::storage::ValueTreeDeserializer adapter(*tree, sourceFormatOf(format));
		e = openTreeFile(adapter, "song", format);
		if (e == Error::NONE) {
			e = deluge::bridge::loadSong(*song, adapter);
		}
	}
	*loadErr = e;
	if (e != Error::NONE) {
		return nullptr;
	}
	deluge::test::make_current(song);
	song->setCurrentClip(nullptr);
	return song;
}

int differs(const char* what) {
	std::fprintf(io.err, "DECODE DIFF: %s\n", what);
	return 3;
}

/// What differs between two records, for the report: the clip fields and note rows field by field; other records whole.
template <class Record>
std::string what_differs(const Record&, const Record&) {
	return "";
}

/// Where two arp records differ, for the report: the first attribute of their elements, or which is missing.
std::string arp_differs(const std::optional<deluge::project::ArpRecord>& e,
                        const std::optional<deluge::project::ArpRecord>& d) {
	if (e == d) {
		return "";
	}
	if (!e || !d) {
		return std::string(" arp engine=") + (e ? "a record" : "none") + " decoded=" + (d ? "a record" : "none");
	}
	return " arp at "
	       + deluge::serialization::first_difference(deluge::project::encode(*d, std::nullopt),
	                                                 deluge::project::encode(*e, std::nullopt));
}

std::string what_differs(const deluge::project::DocDrum& e, const deluge::project::DocDrum& d) {
	return arp_differs(e.arp.value(), d.arp.value());
}

std::string what_differs(const deluge::project::DocClip& e, const deluge::project::DocClip& d) {
	std::string out;
	const auto field = [&](const char* name, long engine, long decoded) {
		if (engine != decoded) {
			out +=
			    std::string(" ") + name + " engine=" + std::to_string(engine) + " decoded=" + std::to_string(decoded);
		}
	};
	field("loop_length", e.loop_length, d.loop_length);
	field("colour_offset", e.colour_offset, d.colour_offset);
	field("launch_style", static_cast<long>(e.launch_style), static_cast<long>(d.launch_style));
	field("section", e.section, d.section);
	if (e.name != d.name) {
		out += " name engine='" + e.name + "' decoded='" + d.name + "'";
	}
	field("sequence_direction", static_cast<long>(e.sequence_direction), static_cast<long>(d.sequence_direction));
	if (!(e.values == d.values)) {
		out += " values" + arp_differs(e.values.arp, d.values.arp);
	}
	field("note_rows", static_cast<long>(e.note_rows.size()), static_cast<long>(d.note_rows.size()));
	auto er = e.note_rows.begin();
	auto dr = d.note_rows.begin();
	for (int i = 0; er != e.note_rows.end() && dr != d.note_rows.end(); ++er, ++dr, ++i) {
		if (!(*er == *dr)) {
			const std::string row = "row" + std::to_string(i) + ".";
			field((row + "y").c_str(), er->y, dr->y);
			field((row + "length").c_str(), er->loop_length_if_independent, dr->loop_length_if_independent);
			field((row + "colour").c_str(), er->colour_offset, dr->colour_offset);
			field((row + "direction").c_str(), static_cast<long>(er->sequence_direction),
			      static_cast<long>(dr->sequence_direction));
			field((row + "muted").c_str(), er->muted, dr->muted);
			break;
		}
	}
	return out;
}

/// Whether @p a and @p b hold the same chain: its order, its view, and its effects as they encode (a decode starts
/// from the default effects, a song's owner from its own seed, which no file holds).
bool sameChain(const deluge::project::FxChain& a, const deluge::project::FxChain& b) {
	const deluge::plugin::CodecContext context{.input_tick_magnitude = 1};
	return a.slots == b.slots && a.reverb_return == b.reverb_return && a.mod_fx_param == b.mod_fx_param
	       && a.filter_type == b.filter_type && a.effects.encode(context) == b.effects.encode(context);
}

std::string what_differs(const deluge::project::DocOutput& e, const deluge::project::DocOutput& d) {
	std::string out;
	const auto num = [&](const char* name, long engine, long decoded) {
		if (engine != decoded) {
			out +=
			    std::string(" ") + name + " engine=" + std::to_string(engine) + " decoded=" + std::to_string(decoded);
		}
	};
	const auto text = [&](const char* name, const std::string& engine, const std::string& decoded) {
		if (engine != decoded) {
			out += std::string(" ") + name + " engine='" + engine + "' decoded='" + decoded + "'";
		}
	};
	text("name", e.identity->name, d.identity->name);
	num("colour", e.identity->colour, d.identity->colour);
	num("mod_knob_mode", e.mod_knob_mode, d.mod_knob_mode);
	num("muted", e.arrangement->muted_in_arrangement, d.arrangement->muted_in_arrangement);
	num("soloing", e.arrangement->soloing_in_arrangement, d.arrangement->soloing_in_arrangement);
	num("armed", e.arrangement->armed_for_recording, d.arrangement->armed_for_recording);
	text("dir_path", e.identity->dir_path, d.identity->dir_path);
	num("default_velocity", e.identity->default_velocity, d.identity->default_velocity);
	num("channel", e.device->channel, d.device->channel);
	num("channel_suffix", e.device->channel_suffix, d.device->channel_suffix);
	text("device_definition", e.device->device_definition_file_name, d.device->device_definition_file_name);
	num("collapse_aftertouch", e.device->collapse_aftertouch, d.device->collapse_aftertouch);
	num("collapse_mpe", e.device->collapse_mpe, d.device->collapse_mpe);
	num("output_mpe_y", e.device->output_mpe_y, d.device->output_mpe_y);
	num("cv2_source", static_cast<long>(e.device->cv2_source), static_cast<long>(d.device->cv2_source));
	num("hide_unlabeled_cc", e.device->hide_unlabeled_cc, d.device->hide_unlabeled_cc);
	num("cc_labels", static_cast<long>(e.device->cc_labels.size()), static_cast<long>(d.device->cc_labels.size()));
	num("input_channel", e.audio->input_channel, d.audio->input_channel);
	num("audio_mode", e.audio->audio_mode, d.audio->audio_mode);
	num("recording_from", e.audio->recording_from_output_id ? long(*e.audio->recording_from_output_id) : -1,
	    d.audio->recording_from_output_id ? long(*d.audio->recording_from_output_id) : -1);
	num("selected_drum", e.selected_drum ? long(*e.selected_drum) : -1, d.selected_drum ? long(*d.selected_drum) : -1);
	if (!(e.arp == d.arp)) {
		out += std::string(" arp (engine ") + (e.arp ? (e.arp->generated ? "generated" : "settings") : "none")
		       + ", decoded " + (d.arp ? (d.arp->generated ? "generated" : "settings") : "none") + ")";
	}
	if (!(e.controls == d.controls)) {
		out += " controls (engine " + std::to_string(e.controls.size()) + ", decoded "
		       + std::to_string(d.controls.size()) + ")";
	}
	if (e.effects.has_value() != d.effects.has_value() || (e.effects && !sameChain(*e.effects, *d.effects))) {
		out += std::string(" effects (engine ") + (e.effects ? "a chain" : "none") + ", decoded "
		       + (d.effects ? "a chain" : "none") + ")";
	}
	return out;
}

/// One binding, for the report: what it controls and the command that does.
std::string describe(const deluge::project::Mapping& mapping) {
	using namespace deluge::project;
	std::string what = std::visit(
	    [](const auto& target) -> std::string {
		    using T = std::decay_t<decltype(target)>;
		    if constexpr (std::is_same_v<T, OwnerParamTarget>) {
			    static constexpr const char* kKinds[] = {"output", "drum", "song"};
			    return std::string("knob of ") + kKinds[static_cast<int>(target.owner.kind)] + " "
			           + std::to_string(target.owner.id) + " on param " + std::to_string(target.param.id.value);
		    }
		    else if constexpr (std::is_same_v<T, ClipMuteTarget>) {
			    return "mute of clip " + std::to_string(target.clip_id);
		    }
		    else if constexpr (std::is_same_v<T, DrumMuteTarget>) {
			    return "mute of drum " + std::to_string(target.drum_id);
		    }
		    else if constexpr (std::is_same_v<T, SectionLaunchTarget>) {
			    return "launch of section " + std::to_string(target.section);
		    }
		    else if constexpr (std::is_same_v<T, TrackInputTarget>) {
			    return "input of output " + std::to_string(target.output_id);
		    }
		    else {
			    return "input of drum " + std::to_string(target.drum_id);
		    }
	    },
	    mapping.target);
	return what + " from channel " + std::to_string(mapping.source.channel_or_zone) + " note/CC "
	       + std::to_string(mapping.source.note_or_cc) + (mapping.source.device ? " on a device" : "")
	       + (mapping.relative ? " relative" : "");
}

/// 0 when @p a and @p b hold the same bindings in the same order, else 3 after printing @p what and the first that
/// differs.
int compare_mappings(const char* what, const deluge::project::MappingTable& a, const char* aName,
                     const deluge::project::MappingTable& b, const char* bName) {
	if (a == b) {
		return 0;
	}
	const auto as = a.entries();
	const auto bs = b.entries();
	size_t at = 0;
	while (at < as.size() && at < bs.size() && as[at] == bs[at]) {
		at++;
	}
	std::fprintf(io.err, "DECODE DIFF: %s (%s %zu, %s %zu) at entry %zu: %s %s, %s %s\n", what, aName, as.size(), bName,
	             bs.size(), at, aName, at < as.size() ? describe(as[at]).c_str() : "none", bName,
	             at < bs.size() ? describe(bs[at]).c_str() : "none");
	return 3;
}

/// 0 when the knobs and bindings the app holds after loading a file (the song's table, and each output's and drum's
/// mod knobs the file names by id) are those the file holds, else 3 after printing which differ.
int compare_loaded_controls(const deluge::project::Song& loaded, const SongDocument& file) {
	if (int r = compare_mappings("the song's mappings after loading are not the file's", loaded.mappings, "loaded",
	                             file.mappings, "file")) {
		return r;
	}
	for (const auto& [id, output] : file.outputs) {
		const deluge::project::DocOutput* record = loaded.output_structure.find(id);
		if (record != nullptr && !(record->controls == output.controls)) {
			std::fprintf(io.err, "DECODE DIFF: output %u's knobs after loading are not the file's\n", id);
			return 3;
		}
	}
	for (const auto& [id, drum] : file.drums) {
		const deluge::project::DocDrum* record = loaded.drum_structure.find(id);
		if (record != nullptr && !(record->controls == drum.controls)) {
			std::fprintf(io.err, "DECODE DIFF: drum %u's knobs after loading are not the file's\n", id);
			return 3;
		}
	}
	return 0;
}

/// Every note row's notes, the engine's against the decoded document's, clip by clip and row by row: every instrument
/// clip and row of the one must pair with the other's. The engine's are projected into its records first, as a save
/// projects them. The engine reads notes through the model's decoder, so this guards the wiring of that read: which
/// rows reach it, with which firmware.
int compare_notes(Song& engineSong, const SongDocument& decoded) {
	for (Clip* clip : AllClips::everywhere(&engineSong)) {
		if (clip->type != ClipType::INSTRUMENT) {
			continue;
		}
		auto* instrumentClip = static_cast<InstrumentClip*>(clip);
		for (int32_t i = 0; i < std::ssize(instrumentClip->noteRows); ++i) {
			instrumentClip->noteRows[i].rebuildDocNotes();
		}
	}
	const deluge::project::Song& engine = engineSong.project;
	for (const auto& [id, clip] : decoded.clips) {
		if (clip.note_rows.empty()) {
			continue;
		}
		const auto engineClip = engine.clip_structure.by_id.find(id);
		if (engineClip == engine.clip_structure.by_id.end()) {
			std::fprintf(io.err, "DECODE DIFF: clip %u's note rows are not in the engine\n", id);
			return 3;
		}
		const auto& engineRows = engineClip->second.note_rows;
		if (engineRows.size() != clip.note_rows.size()) {
			std::fprintf(io.err, "DECODE DIFF: clip %u: engine %zu note rows, decoded %zu\n", id, engineRows.size(),
			             clip.note_rows.size());
			return 3;
		}
		std::size_t row = 0;
		for (auto engineRow = engineRows.begin(); const auto& decodedRow : clip.note_rows) {
			const auto& e = (engineRow++)->notes;
			const auto& d = decodedRow.notes;
			if (e == d) {
				++row;
				continue;
			}
			const auto at = static_cast<std::size_t>(std::ranges::mismatch(e, d).in1 - e.begin());
			std::ostringstream first;
			first << "note " << at << ": engine ";
			at < e.size() ? first << e[at] : first << "none";
			first << ", decoded ";
			at < d.size() ? first << d[at] : first << "none";
			std::fprintf(io.err, "DECODE DIFF: clip %u row %zu (engine %zu notes, decoded %zu), %s\n", id, row,
			             e.size(), d.size(), first.str().c_str());
			return 3;
		}
	}
	return 0;
}

template <typename Store, typename Map>
int compare_store(const char* what, const Store& engine, const Map& decoded) {
	for (const auto& [id, record] : engine) {
		auto it = decoded.find(id);
		if (it == decoded.end()) {
			std::fprintf(io.err, "DECODE DIFF: %s %u is not in the decoded song\n", what, id);
			return 3;
		}
		// The slots are compared on their own, after the identity records (compare_slots); a chain by sameChain.
		auto withoutSlot = [](auto r) {
			const auto clear = [](auto& member) {
				if constexpr (requires { member.write().reset(); }) {
					member.write().reset(); // a shared part
				}
				else {
					member.reset();
				}
			};
			if constexpr (requires { r.instrument; }) {
				clear(r.instrument);
			}
			if constexpr (requires { r.effects; }) {
				clear(r.effects);
			}
			return r;
		};
		bool chainsDiffer = false;
		if constexpr (requires { record.effects.has_value(); }) {
			chainsDiffer = record.effects.has_value() != it->second.effects.has_value()
			               || (record.effects && !sameChain(*record.effects, *it->second.effects));
		}
		if (chainsDiffer || !(withoutSlot(it->second) == withoutSlot(record))) {
			std::fprintf(io.err, "DECODE DIFF: %s %u differs:%s\n", what, id, what_differs(record, it->second).c_str());
			return 3;
		}
	}
	if (decoded.size() != engine.size()) {
		std::fprintf(io.err, "DECODE DIFF: the decoded song has %zu %ss, the engine %zu\n", decoded.size(), what,
		             engine.size());
		return 3;
	}
	return 0;
}

/// @return The record under @p id in a plain map of records, or nullptr.
template <typename T>
const T* entry(const std::map<uint32_t, T>& records, uint32_t id) {
	const auto it = records.find(id);
	return it == records.end() ? nullptr : &it->second;
}
/// @return The record under @p id in a record store, or nullptr.
template <typename T>
const T* entry(const deluge::project::RecordStore<uint32_t, T>& records, uint32_t id) {
	return records.find(id);
}

/// 0 when every synth track's and sound kit row's slot in the engine's records equals the one decoded from the file,
/// else 3 after printing which and where. With @p withRecall, each sound's recall (the settings it keeps for its other
/// synth modes, which no save writes) must be equal too: for records read from the same bytes as the decode.
template <typename Outputs, typename Drums, typename Document>
int compare_slots(const char* label, const Outputs& engineOutputs, const Drums& engineDrums, const Document& d,
                  bool withRecall) {
	// Compared by what each writes: the file's decode starts from a new sound, so a field no file holds (an FM sound's
	// oscillator types) may differ from the loaded sound's without the slots saying anything different.
	const auto encoded = [](const deluge::project::InstrumentSlot& slot) {
		return slot.state.encode({.input_tick_magnitude = slot.tick_magnitude});
	};
	auto check = [&](const char* what, uint32_t id, const auto* record, const auto& decoded) -> int {
		const bool present = record != nullptr && record->instrument.has_value() == decoded.instrument.has_value();
		const bool same = present
		                  && (!decoded.instrument
		                      || (record->instrument->plugin == decoded.instrument->plugin
		                          && record->instrument->tick_magnitude == decoded.instrument->tick_magnitude
		                          && encoded(*record->instrument) == encoded(*decoded.instrument)));
		const auto recall = [](const deluge::project::InstrumentSlot& slot) {
			const auto* sound = slot.state.as<deluge::instruments::classic::DelugeSynth>();
			return sound != nullptr ? std::optional{sound->recall} : std::nullopt;
		};
		if (same
		    && (!withRecall || !decoded.instrument || recall(*record->instrument) == recall(*decoded.instrument))) {
			return 0;
		}
		if (same) {
			std::fprintf(io.err, "DECODE DIFF: %s slot of %s %u keeps another recall\n", label, what, id);
			return 3;
		}
		std::string where = "a slot is missing";
		if (record != nullptr && record->instrument && decoded.instrument) {
			where =
			    "at "
			    + deluge::serialization::first_difference(encoded(*decoded.instrument), encoded(*record->instrument));
		}
		std::fprintf(io.err, "DECODE DIFF: %s slot of %s %u differs (%s)\n", label, what, id, where.c_str());
		return 3;
	};
	for (const auto& [id, decoded] : d.outputs) {
		if (int r = check("output", id, entry(engineOutputs, id), decoded)) {
			return r;
		}
	}
	for (const auto& [id, decoded] : d.drums) {
		if (int r = check("drum", id, entry(engineDrums, id), decoded)) {
			return r;
		}
	}
	return 0;
}

int compare_slots(const char* label, const deluge::project::Song& project, const SongDocument& d, bool withRecall) {
	return compare_slots(label, project.output_structure.by_id, project.drum_structure.by_id, d, withRecall);
}

/// Every synth track's arp @p file holds is the one @p project's record holds: what loading kept, or what a save and
/// reload kept.
/// 0 when the loaded topology's order is the saved file's: its outputs (the tracks), each kit's drums (its rows), and
/// the session and arrangement-only clips; else 5 after printing the first difference.
int compare_topology_order(const deluge::project::Topology& topology, const SongDocument& file) {
	auto differ = [](const std::string& what) {
		std::fprintf(io.err, "FAIL topology order: %s\n", what.c_str());
		return 5;
	};
	if (file.output_order.size() != topology.track_count()) {
		return differ(std::to_string(file.output_order.size()) + " outputs saved, "
		              + std::to_string(topology.track_count()) + " tracks recorded");
	}
	for (size_t i = 0; i < topology.track_count(); ++i) {
		const SongDocument::OutputEntry& entry = file.output_order[i];
		const deluge::project::Track& track = topology.tracks()[i];
		if (deluge::project::TrackId{entry.id} != track.id) {
			return differ("track " + std::to_string(i));
		}
		const size_t rows = track.device.kit ? track.device.kit->rows.size() : 0;
		if (entry.drums.size() != rows) {
			return differ("track " + std::to_string(i) + "'s row count");
		}
		for (size_t j = 0; j < rows; ++j) {
			if (deluge::project::KitRowId{entry.drums[j].id} != track.device.kit->rows[j].id) {
				return differ("track " + std::to_string(i) + "'s row " + std::to_string(j));
			}
		}
	}
	std::vector<deluge::project::ClipId> session;
	std::vector<deluge::project::ClipId> arrangement_only;
	for (const SongDocument::ClipEntry& clip : file.clip_order) {
		(clip.arrangement_only ? arrangement_only : session).push_back(deluge::project::ClipId{clip.id});
	}
	if (!std::ranges::equal(session, topology.session_clips)) {
		return differ("the session clips");
	}
	if (!std::ranges::equal(arrangement_only, topology.arrangement_only_clips)) {
		return differ("the arrangement-only clips");
	}
	for (const SongDocument::ClipEntry& clip : file.clip_order) {
		const deluge::project::ClipId id{clip.id};
		if (topology.track_of(id) != file.track_of(id)) {
			return differ("clip " + std::to_string(clip.id) + "'s track");
		}
	}
	return 0;
}

int compare_synth_arps(const char* when, const deluge::project::Song& project, const SongDocument& file) {
	for (const auto& [id, output] : file.outputs) {
		if (!output.arp) {
			continue;
		}
		const deluge::project::DocOutput* record = project.output_structure.find(id);
		// A file that held nothing the arp generated gets the arp's own on its first save, as it always did
		std::optional<deluge::project::ArpRecord> held =
		    record != nullptr ? record->arp.value() : std::optional<deluge::project::ArpRecord>{};
		if (held && !output.arp->generated) {
			held->generated.reset();
		}
		if (!held || !(*held == *output.arp)) {
			const bool engineGenerated = held && held->generated;
			std::fprintf(io.err, "FAIL %s: output %u's arpeggiator is not the file's (generated: engine %d, file %d)\n",
			             when, static_cast<unsigned>(id), engineGenerated ? 1 : 0, output.arp->generated ? 1 : 0);
			return 4;
		}
	}
	return 0;
}

template <class... Fs>
struct Overloaded : Fs... {
	using Fs::operator()...;
};

/// The engine's ids for a preset's output and drums, mapped to the ids its decode gave them: the engine mints its own
/// when a preset joins a song, the decode mints from 1, and the two pair up by place.
struct IdPairs {
	std::map<uint32_t, uint32_t> outputs;
	std::map<uint32_t, uint32_t> drums;
};

/// @p mapping with its ids the decode's, when its target is the preset's output or one of its drums; nullopt for a
/// target of anything else in the song.
std::optional<deluge::project::Mapping> as_decoded(deluge::project::Mapping mapping, const IdPairs& ids) {
	using namespace deluge::project;
	const auto swap = [](const std::map<uint32_t, uint32_t>& pairs, uint32_t& id) {
		const auto it = pairs.find(id);
		if (it == pairs.end()) {
			return false;
		}
		id = it->second;
		return true;
	};
	const bool own = std::visit(
	    Overloaded{
	        [&](OwnerParamTarget& target) {
		        return (target.owner.kind == ControlsAddress::Kind::OUTPUT && swap(ids.outputs, target.owner.id))
		               || (target.owner.kind == ControlsAddress::Kind::DRUM && swap(ids.drums, target.owner.id));
	        },
	        [](ClipMuteTarget& /*target*/) { return false; },
	        [&](DrumMuteTarget& target) { return swap(ids.drums, target.drum_id); },
	        [](SectionLaunchTarget& /*target*/) { return false; },
	        [&](TrackInputTarget& target) { return swap(ids.outputs, target.output_id); },
	        [&](LaneInputTarget& target) { return swap(ids.drums, target.drum_id); },
	    },
	    mapping.target);
	return own ? std::optional{std::move(mapping)} : std::nullopt;
}

/// A preset file loaded into a fresh song as the app loads one (parsed, then added to the song), against the model's
/// decode of the same bytes: the output's record and slot, each drum's, and the bindings aimed at them.
// The param state: each owner's baselines and every held lane of every set, the engine's (dense, read through
// held()) against the decode's.

/// What names a set's lanes: the naming of its engine params (the decoded set's plugin) and the codecs' keys.
struct LaneNames {
	const deluge::plugin::ParamNaming* naming = nullptr;
};

/// @p id's clean name: its file name in @p naming, a route's key, or the space and number.
std::string lane_name(std::string_view space, uint32_t id, const LaneNames& names) {
	if (space == "param" && names.naming != nullptr) {
		for (const deluge::plugin::ParamInfo& info : names.naming->params) {
			if (info.id.value == id) {
				return std::string{info.file_name};
			}
		}
	}
	if (space == "route" && deluge::bridge::codecPlugins().instruments.route_key != nullptr) {
		return deluge::bridge::codecPlugins().instruments.route_key(deluge::plugin::ParamId{id});
	}
	if (space == "cc") {
		return deluge::project::cc_key(static_cast<uint8_t>(id));
	}
	return std::format("{} {}", space, id);
}

/// A set's held lanes by (space, id).
using HeldLanes = std::map<std::pair<std::string, uint32_t>, const deluge::project::DocAutoParam*>;

void hold_block(const std::optional<deluge::project::DocParamSet>& block, const char* space, HeldLanes& out) {
	if (!block) {
		return;
	}
	for (size_t i = 0; i < block->params.size(); ++i) {
		if (deluge::project::held(block->params[i])) {
			out[{space, block->first.value + static_cast<uint32_t>(i)}] = &block->params[i];
		}
	}
}

HeldLanes held_lanes(const deluge::project::DocParamManager& set) {
	HeldLanes out;
	for (const std::optional<deluge::project::DocParamSet>& block : set.engine_params) {
		hold_block(block, "param", out);
	}
	hold_block(set.expression, "expression", out);
	hold_block(set.arp, "arp", out);
	for (const deluge::project::DocCableDepth& depth : set.cable_depths) {
		if (deluge::project::held(depth.amount)) {
			out[{"route", depth.depth.value}] = &depth.amount;
		}
	}
	for (const deluge::project::DocMidiParam& cc : set.midi_params) {
		if (deluge::project::held(cc.param)) {
			out[{"cc", cc.cc}] = &cc.param;
		}
	}
	return out;
}

/// What differs between two lanes: their clip offsets, or their first differing node; empty where they agree.
std::string lane_differs(const deluge::project::DocAutoParam& e, const deluge::project::DocAutoParam& d) {
	if (e.clip_offset != d.clip_offset) {
		return std::format("clip offset {} against {}", e.clip_offset, d.clip_offset);
	}
	const auto& en = e.nodes();
	const auto& dn = d.nodes();
	for (size_t i = 0; i < std::max(en.size(), dn.size()); ++i) {
		if (i >= en.size() || i >= dn.size()) {
			return std::format("{} nodes against {}", en.size(), dn.size());
		}
		const auto& a = en[i];
		const auto& b = dn[i];
		if (a.pos != b.pos || a.interpolated() != b.interpolated() || a.offset() != b.offset()) {
			return std::format("node {}: ({}, {}, {}) against ({}, {}, {})", i, a.pos, a.interpolated(), a.offset(),
			                   b.pos, b.interpolated(), b.offset());
		}
	}
	return {};
}

/// Compare the set @p e the engine holds under @p key with the decoded @p d, in both directions.
int compare_set(const std::string& key, const deluge::project::DocParamManager& e,
                const deluge::project::DocParamManager& d, ParamCounts& counts) {
	const LaneNames names{.naming = deluge::plugin::naming_for(deluge::bridge::codecPlugins().namings, d.plugin)};
	const HeldLanes engine = held_lanes(e);
	const HeldLanes decoded = held_lanes(d);
	counts.sets++;
	for (const auto& [lane, param] : engine) {
		const std::string name = lane_name(lane.first, lane.second, names);
		const auto other = decoded.find(lane);
		if (other == decoded.end()) {
			std::fprintf(io.err, "DECODE DIFF: %s holds %s in the engine only\n", key.c_str(), name.c_str());
			return 3;
		}
		if (const std::string what = lane_differs(*param, *other->second); !what.empty()) {
			std::fprintf(io.err, "DECODE DIFF: %s %s: %s\n", key.c_str(), name.c_str(), what.c_str());
			return 3;
		}
		counts.lanes++;
	}
	for (const auto& [lane, param] : decoded) {
		if (!engine.contains(lane)) {
			std::fprintf(io.err, "DECODE DIFF: %s holds %s in the decode only\n", key.c_str(),
			             lane_name(lane.first, lane.second, names).c_str());
			return 3;
		}
	}
	const auto cables = [](const deluge::project::DocParamManager& set) {
		std::string out;
		for (const deluge::project::DocCable& cable : set.cables) {
			out += std::format(" {}/{}", lane_name("route", cable.depth.value, {}), cable.polarity);
		}
		return out;
	};
	if (e.cables != d.cables) {
		std::fprintf(io.err, "DECODE DIFF: %s's cables:%s against%s\n", key.c_str(), cables(e).c_str(),
		             cables(d).c_str());
		return 3;
	}
	const auto ccs = [](const deluge::project::DocParamManager& set) {
		std::string out;
		for (const deluge::project::DocMidiParam& cc : set.midi_params) {
			out += std::format(" {}", cc.cc);
		}
		return out;
	};
	if (ccs(e) != ccs(d)) {
		std::fprintf(io.err, "DECODE DIFF: %s's CCs:%s against%s\n", key.c_str(), ccs(e).c_str(), ccs(d).c_str());
		return 3;
	}
	return 0;
}

template <typename Key>
std::string key_text(const Key& key) {
	std::ostringstream os;
	os << key;
	return os.str();
}

std::string value_text(int32_t value) {
	return std::to_string(value);
}

std::string value_text(const deluge::project::RouteBaseline& route) {
	return std::format("{} ({})", route.amount, deluge::project::polarity_word(route.polarity));
}

/// Compare two maps of one value per key, a key on one side only a difference.
template <typename Map, typename Equal>
int compare_entries(const std::string& owner, const char* what, const Map& e, const Map& d, Equal describe) {
	for (const auto& [key, value] : e) {
		const auto other = d.find(key);
		if (other == d.end() || !(other->second == value)) {
			std::fprintf(io.err, "DECODE DIFF: %s's %s %s: %s against %s\n", owner.c_str(), what, describe(key).c_str(),
			             value_text(value).c_str(), other == d.end() ? "none" : value_text(other->second).c_str());
			return 3;
		}
	}
	for (const auto& [key, value] : d) {
		if (!e.contains(key)) {
			std::fprintf(io.err, "DECODE DIFF: %s's %s %s is the decode's only\n", owner.c_str(), what,
			             describe(key).c_str());
			return 3;
		}
	}
	return 0;
}

/// Compare each owner's baselines: each param, route (amount and polarity) and CC, in both directions.
template <typename OwnerOf>
int compare_baselines(const deluge::project::Baselines& e, const deluge::project::Baselines& d, OwnerOf decoded_owner,
                      ParamCounts& counts) {
	std::map<deluge::project::OwnerId, const deluge::project::DocBaselines*> engine;
	for (const auto& [owner, table] : e.by_owner) {
		if (const std::optional<deluge::project::OwnerId> mine = decoded_owner(owner)) {
			engine.emplace(*mine, &table);
		}
	}
	std::map<deluge::project::OwnerId, const deluge::project::DocBaselines*> decoded;
	for (const auto& [owner, table] : d.by_owner) {
		decoded.emplace(owner, &table);
	}
	const LaneNames classic{.naming = deluge::plugin::naming_for(deluge::bridge::codecPlugins().namings,
	                                                             deluge::plugin::kDelugeInstrument)};
	const LaneNames host{.naming = deluge::plugin::naming_for(deluge::bridge::codecPlugins().namings,
	                                                          deluge::plugin::kGlobalEffectable)};
	for (const auto& [owner, table] : engine) {
		const auto other = decoded.find(owner);
		const std::string name = key_text(owner);
		if (other == decoded.end()) {
			std::fprintf(io.err, "DECODE DIFF: %s has baselines in the engine only\n", name.c_str());
			return 3;
		}
		const LaneNames& names = owner.kind == deluge::project::OwnerId::Kind::INSTRUMENT
		                                 || owner.kind == deluge::project::OwnerId::Kind::DRUM
		                             ? classic
		                             : host;
		// A kit's or an audio track's params are its chain's, which the classic table leaves unnamed
		const auto param_name = [&](deluge::plugin::ParamId id) {
			const std::string named = lane_name("param", id.value, names);
			return named.starts_with("param ") ? lane_name("param", id.value, host) : named;
		};
		if (int r = compare_entries(name, "param", table->params, other->second->params, param_name)) {
			return r;
		}
		const auto route_name = [](deluge::plugin::ParamId id) { return lane_name("route", id.value, {}); };
		if (int r = compare_entries(name, "route", table->routes, other->second->routes, route_name)) {
			return r;
		}
		const auto cc_name = [](uint8_t cc) { return lane_name("cc", cc, {}); };
		if (int r = compare_entries(name, "CC", table->ccs, other->second->ccs, cc_name)) {
			return r;
		}
		counts.owners++;
	}
	for (const auto& [owner, table] : decoded) {
		if (!engine.contains(owner)) {
			std::fprintf(io.err, "DECODE DIFF: %s has baselines in the decode only\n", key_text(owner).c_str());
			return 3;
		}
	}
	return 0;
}

/// Compare a song's param state: its baselines, its own set, each clip's set and each backed set.
int compare_params(const deluge::project::Song& m, const SongDocument& d, ParamCounts& counts) {
	if (int r = compare_baselines(
	        m.baselines, d.baselines, [](const deluge::project::OwnerId& owner) { return std::optional{owner}; },
	        counts)) {
		return r;
	}
	if (int r = compare_set("the song's set", m.master_params, d.master_params, counts)) {
		return r;
	}
	for (const auto& [id, set] : m.clip_params.by_id) {
		const auto* const other = d.clip_params.by_id.find(id);
		if (other == nullptr) {
			std::fprintf(io.err, "DECODE DIFF: clip %u has a set in the engine only\n", id);
			return 3;
		}
		if (int r = compare_set(std::format("clip {}", id), set, *other, counts)) {
			return r;
		}
	}
	for (const auto& [id, set] : d.clip_params.by_id) {
		if (!m.clip_params.by_id.contains(id)) {
			std::fprintf(io.err, "DECODE DIFF: clip %u has a set in the decode only\n", id);
			return 3;
		}
	}
	for (const auto& [key, set] : m.backed_params.by_owner) {
		const auto* const other = d.backed_params.by_owner.find(key);
		if (other == nullptr) {
			std::fprintf(io.err, "DECODE DIFF: %s is a set in the engine only\n", key_text(key).c_str());
			return 3;
		}
		if (int r = compare_set(key_text(key), set, *other, counts)) {
			return r;
		}
	}
	for (const auto& [key, set] : d.backed_params.by_owner) {
		if (!m.backed_params.by_owner.contains(key)) {
			std::fprintf(io.err, "DECODE DIFF: %s is a set in the decode only\n", key_text(key).c_str());
			return 3;
		}
	}
	return 0;
}

int preset_diff(const char* path, OutputType type, int32_t songMagnitude) {
	std::string bytes;
	if (FILE* f = std::fopen(path, "rb")) {
		char buffer[4096];
		for (size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) {
			bytes.append(buffer, n);
		}
		std::fclose(f);
	}
	else {
		std::fprintf(io.err, "cannot open %s\n", path);
		return 2;
	}
	const deluge::storage::DocumentFormat format = deluge::storage::formatOfPath(path);

	void* memory = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* song = new (memory) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);
	{
		const deluge::project::DefaultWriteScope seed{
		    deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
		deluge::project::SongSettings written = song->settings();
		written.clock_scale = songMagnitude;
		song->writeSettings(written);
	}
	{
		const deluge::project::DefaultWriteScope seed{
		    deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
		deluge::project::SongSettings written = song->settings();
		written.sync_scaling.offset_from_bpm = 0;
		song->writeSettings(written);
	}
	deluge::test::make_current(song);
	const int32_t magnitude = song->settings().input_tick_magnitude();

	char const* firstTag = nullptr;
	char const* altTag = nullptr;
	StorageManager::instrumentDocumentTags(type, &firstTag, &altTag);
	deluge::storage::TreeDocument document;
	Error e = document.open(std::span{reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()},
	                        format == deluge::storage::DocumentFormat::JSON, firstTag, altTag);
	Instrument* instrument = nullptr;
	const std::string name = "PRESET";
	const std::string dir = type == OutputType::SYNTH ? "SYNTHS" : "KITS";
	if (e == Error::NONE) {
		std::string loadName = name;
		std::string loadDir = dir;
		e = StorageManager::parseInstrumentDocument(document, song, nullptr, type, false, &instrument, &loadName,
		                                            &loadDir);
	}
	document.release();
	if (e != Error::NONE || instrument == nullptr) {
		std::fprintf(io.err, "LOADFAIL -> Error %d\n", static_cast<int>(e));
		return 1;
	}
	song->addOutput(instrument); // as the app's preset load adds it, so its records join the song's model

	const std::optional<deluge::serialization::Value> tree = parseDocument(bytes, format);
	const auto decoded = tree ? deluge::project::decode_preset(*tree, deluge::bridge::codecPlugins(), magnitude)
	                          : std::unexpected(deluge::project::LoadError::NOT_A_MAP);
	if (!decoded) {
		return differs("the preset does not decode");
	}
	// A preset's name and folder are not in its file: the app's load gives them, from the path it loads.
	deluge::project::PresetDocument d = *std::move(decoded);
	const SongDocument::OutputEntry& entry = d.output_order.front();
	d.outputs.at(entry.id).identity.write().name = name;
	d.outputs.at(entry.id).identity.write().dir_path = dir;

	IdPairs ids;
	ids.outputs.emplace(*instrument->id(), entry.id);
	std::vector<uint32_t> engineDrums;
	if (type == OutputType::KIT) {
		for (Drum* drum : static_cast<Kit*>(instrument)->drums()) {
			engineDrums.push_back(*drum->id());
		}
	}
	if (engineDrums.size() != entry.drums.size()) {
		std::fprintf(io.err, "DECODE DIFF: the engine's kit has %zu drums, the decoded %zu\n", engineDrums.size(),
		             entry.drums.size());
		return 3;
	}
	for (size_t i = 0; i < engineDrums.size(); ++i) {
		ids.drums.emplace(engineDrums[i], entry.drums[i].id);
	}

	const deluge::project::Song& m = song->project;
	std::map<uint32_t, deluge::project::DocOutput> outputs;
	for (const auto& [engineId, decodedId] : ids.outputs) {
		outputs.emplace(decodedId, *m.output_structure.find(engineId));
	}
	std::map<uint32_t, deluge::project::DocDrum> drums;
	for (const auto& [engineId, decodedId] : ids.drums) {
		drums.emplace(decodedId, *m.drum_structure.find(engineId));
	}
	if (int r = compare_store("output", outputs, d.outputs)) {
		return r;
	}
	if (int r = compare_store("drum", drums, d.drums)) {
		return r;
	}
	if (int r = compare_slots("loaded", outputs, drums, d, true)) {
		return r;
	}
	deluge::project::MappingTable own;
	for (const deluge::project::Mapping& mapping : m.mappings.entries()) {
		if (auto mine = as_decoded(mapping, ids)) {
			own.restore(std::move(*mine));
		}
	}
	if (int r = compare_mappings("the preset's mappings differ", own, "engine", d.mappings, "decoded")) {
		return r;
	}
	// The preset's param state: its owners' sets and baselines, under the decode's ids
	const auto decoded_owner = [&](const deluge::project::OwnerId& owner) -> std::optional<deluge::project::OwnerId> {
		using Kind = deluge::project::OwnerId::Kind;
		if (owner.kind == Kind::INSTRUMENT && ids.outputs.contains(owner.id)) {
			return deluge::project::OwnerId::instrument(ids.outputs.at(owner.id));
		}
		if (owner.kind == Kind::DRUM && ids.drums.contains(owner.id)) {
			return deluge::project::OwnerId::drum(ids.drums.at(owner.id));
		}
		return std::nullopt;
	};
	ParamCounts counts;
	if (int r = compare_baselines(m.baselines, d.baselines, decoded_owner, counts)) {
		return r;
	}
	std::map<deluge::project::BackedParamKey, const deluge::project::DocParamManager*> engine;
	for (const auto& [key, set] : m.backed_params.by_owner) {
		if (const std::optional<deluge::project::OwnerId> mine = decoded_owner(key.owner)) {
			engine.emplace(deluge::project::BackedParamKey{.owner = *mine, .clip_id = key.clip_id}, &set);
		}
	}
	for (const auto& [key, set] : engine) {
		const auto* const other = d.backed_params.by_owner.find(key);
		if (other == nullptr) {
			std::fprintf(io.err, "DECODE DIFF: %s is a set in the engine only\n", key_text(key).c_str());
			return 3;
		}
		if (int r = compare_set(key_text(key), *set, *other, counts)) {
			return r;
		}
	}
	for (const auto& [key, set] : d.backed_params.by_owner) {
		if (!engine.contains(key)) {
			std::fprintf(io.err, "DECODE DIFF: %s is a set in the decode only\n", key_text(key).c_str());
			return 3;
		}
	}
	std::fprintf(io.out, "PARAMS owners=%zu sets=%zu lanes=%zu\n", counts.owners, counts.sets, counts.lanes);
	return 0;
}

int model_decode_diff_main(int argc, char** argv, Io driverIo) {
	io = driverIo;
	if (argc >= 4 && std::string_view{argv[1]} == "--preset") {
		const int32_t magnitude = argc >= 5 ? static_cast<int32_t>(std::strtol(argv[4], nullptr, 10)) : 1;
		return preset_diff(argv[2], std::string_view{argv[3]} == "KIT" ? OutputType::KIT : OutputType::SYNTH,
		                   magnitude);
	}
	if (argc < 2) {
		std::fprintf(io.err, "usage: %s <song.XML> | --preset <preset.XML> <SYNTH|KIT> [song tick magnitude]\n",
		             argv[0]);
		return 2;
	}
	FILE* f = std::fopen(argv[1], "rb");
	if (!f) {
		std::fprintf(io.err, "cannot open %s\n", argv[1]);
		return 2;
	}
	std::fseek(f, 0, SEEK_END);
	long fileLen = std::ftell(f);
	std::fseek(f, 0, SEEK_SET);
	const uint32_t kCap = 16u * 1024 * 1024;
	char* orig = static_cast<char*>(std::malloc(fileLen + 1));
	char* gen1 = static_cast<char*>(std::malloc(kCap));
	char* gen1copy = static_cast<char*>(std::malloc(kCap));
	fileLen = static_cast<long>(std::fread(orig, 1, fileLen, f));
	orig[fileLen] = 0;
	std::fclose(f);

	// The file as written, decoded before the app reads it: the knobs the app holds after loading it must be these.
	std::optional<deluge::serialization::Value> originalTree =
	    parseDocument(std::string_view(orig, static_cast<size_t>(fileLen)), deluge::storage::formatOfPath(argv[1]));
	std::optional<SongDocument> original;
	if (originalTree) {
		if (auto decodedOriginal = deluge::project::decode_song(*originalTree,
		                                                        deluge::storage::formatOfPath(argv[1])
		                                                                == deluge::storage::DocumentFormat::XML
		                                                            ? deluge::project::SongSource::MainXml
		                                                            : deluge::project::SongSource::NextJson,
		                                                        deluge::bridge::codecPlugins())) {
			original = std::move(*decodedOriginal);
		}
	}

	Error e;
	Song* song = load_song(orig, fileLen, deluge::storage::formatOfPath(argv[1]), &e);
	if (!song) {
		std::fprintf(io.err, "LOADFAIL -> Error %d\n", static_cast<int>(e));
		return 1;
	}
	if (original) {
		// The original file's notes, in whatever form it holds them, as the engine read them.
		if (int r = compare_notes(*song, *original)) {
			return r;
		}
		if (int r = compare_loaded_controls(song->project, *original)) {
			return r;
		}
		if (int r = compare_synth_arps("loaded", song->project, *original)) {
			return r;
		}
		// The file's param state as read: a song saved before layers takes its baselines at the load, one saving them
		// installs its own
		ParamCounts read;
		if (int r = compare_params(song->project, *original, read)) {
			std::fprintf(io.err, "(the file as read)\n");
			return r;
		}
	}
	const long n1 = deluge::scenarios::driver::saveSongCapture(*song, gen1, kCap);

	std::optional<deluge::serialization::Value> tree =
	    parseDocument(std::string_view(gen1, static_cast<size_t>(n1)), deluge::storage::kSongSaveFormat);
	std::memcpy(gen1copy, gen1, n1);
	Song* engine = load_song(gen1copy, n1, deluge::storage::kSongSaveFormat, &e);
	if (!engine || !tree) {
		std::fprintf(io.err, "LOADFAIL gen1 -> Error %d\n", static_cast<int>(e));
		return 3;
	}
	auto decoded =
	    deluge::project::decode_song(*tree, deluge::project::SongSource::NextJson, deluge::bridge::codecPlugins());
	if (!decoded) {
		return differs("the saved song does not decode");
	}
	const SongDocument& d = *decoded;
	const deluge::project::Song& m = engine->project;
	if (original) {
		if (int r = compare_synth_arps("saved and reloaded", m, *original)) {
			return r;
		}
	}
	if (int r = compare_topology_order(m.topology, d)) {
		return r;
	}

	const deluge::project::SongSettings& settings = *m.settings.get();
	if (!(d.transport == deluge::project::transport_of(settings))) {
		return differs("transport");
	}
	if (!(d.groove == settings.groove)) {
		return differs("groove");
	}
	deluge::project::ScaleSettings scale = m.scale; // the disabled presets are the settings'
	scale.disabled_scales = settings.disabled_scales;
	if (!(d.scale == scale)) {
		return differs("scale");
	}
	if (!(d.reverb == settings.reverb)) {
		return differs("reverb");
	}
	if (!(d.arrangement.sections == m.arrangement.sections)) {
		return differs("sections");
	}
	if (!(d.arrangement.session_macros == m.arrangement.session_macros)) {
		return differs("session macros");
	}
	// A melodic clip's note-row colour is not saved (the engine picks one when it makes the row), so it is compared
	// only in kits, whose rows save theirs.
	std::map<uint32_t, deluge::project::DocClip> clips = d.clips;
	for (auto& [id, clip] : clips) {
		const SongDocument::ClipEntry* entry = d.clip_entry(id);
		auto engineIt = m.clip_structure.by_id.find(id);
		const deluge::project::DocClip* engineClip =
		    engineIt != m.clip_structure.by_id.end() ? &engineIt->second : nullptr;
		if (entry == nullptr || entry->in_kit || engineClip == nullptr) {
			continue;
		}
		auto engineRow = engineClip->note_rows.begin();
		for (auto& row : clip.note_rows) {
			if (engineRow == engineClip->note_rows.end()) {
				break;
			}
			row.colour_offset = engineRow->colour_offset;
			++engineRow;
		}
	}
	if (int r = compare_store("clip", m.clip_structure.by_id, clips)) {
		return r;
	}
	if (int r = compare_notes(*engine, d)) {
		return r;
	}
	if (int r = compare_store("audio clip", m.audio_clip_structure.by_id, d.audio_clips)) {
		return r;
	}
	if (int r = compare_store("output", m.output_structure.by_id, d.outputs)) {
		return r;
	}
	if (int r = compare_store("drum", m.drum_structure.by_id, d.drums)) {
		return r;
	}
	if (int r = compare_mappings("the song's mappings differ", m.mappings, "engine", d.mappings, "decoded")) {
		return r;
	}
	if (!sameChain(*m.master_effects.get(), d.master_effects)) {
		std::fprintf(io.err, "DECODE DIFF: the master's effects differ (engine %zu slots, decoded %zu)\n",
		             m.master_effects.get()->slots.size(), d.master_effects.slots.size());
		return 3;
	}
	// The slots: each sound plays its slot's state, so the song that wrote the file holds what it wrote and the song
	// read from it holds what it read; both encode to the file's elements without the model's keys.
	// The song read from the saved bytes also holds the recall their decode holds; the song that wrote them holds the
	// original file's, which the save does not write.
	if (int r = compare_slots("saved", song->project, d, false)) {
		return r;
	}
	if (int r = compare_slots("loaded", engine->project, d, true)) {
		return r;
	}
	ParamCounts counts;
	if (int r = compare_params(m, d, counts)) {
		return r;
	}
	std::fprintf(io.out, "PARAMS owners=%zu sets=%zu lanes=%zu\n", counts.owners, counts.sets, counts.lanes);
	return 0;
}

} // namespace

DELUGE_DRIVER_SCENARIO(model_decode_diff, model_decode_diff_main)
