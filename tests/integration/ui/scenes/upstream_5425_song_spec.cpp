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

/// @file
/// @brief A song #5425's firmware saved loads into the model's three layers: each track's baselines from its `preset*`
/// tables (a param a table does not name from the first set bound), each clip's `layered*Params` as offsets from them,
/// a legacy clipless set rebased over them, a kit's rows over their own; a string that is not version 1 leaves its
/// param as it was, and a curve memory cannot hold fails the load.

#include "definitions_cxx.hpp"
#include "host/chains/params.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/naming.h"
#include "integration/scenarios/drivers/driver.h"
#include "integration/scenarios/drivers/tree_load.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/write_recorder.h"
#include "model/fx/chain_params.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/project_bridge/param_reads.h"
#include "model/project_bridge/song_serialization.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "plugin/types/param.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound_instrument.h"
#include "project/automation_codec.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_codec.h"
#include "project/param_edit.h"
#include "project/param_node.h"
#include "serialization/parse_xml.h"
#include "storage/document_format.h"
#include "storage/storage_manager.h"

#include "storage/value_tree_deserializer.h"
#include "support/song_load.h"

#include "support/current_song.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "support/test_paths.h"

#include "cppspec.hpp"

import deluge.instruments.classic.params;
import deluge.note_devices.arp.params;

namespace spec = deluge::ui::scenes::spec;
namespace project = deluge::project;
namespace plugin = deluge::plugin;
namespace classic = deluge::instruments::classic;
namespace params = deluge::modulation::params;

namespace {

constexpr int32_t kLength = 1536;

/// A #5425 fixture's text.
std::string fixture(std::string_view name) {
	const std::filesystem::path path = deluge::test::repo_root() / "tests/fixtures/upstream_5425" / name;
	std::ifstream file{path};
	std::stringstream text;
	text << file.rdbuf();
	return text.str();
}

/// Where the first `<tag` element at or after @p from starts in @p xml, or npos.
std::size_t find_element(std::string_view xml, std::string_view tag, std::size_t from = 0) {
	const std::string open = "<" + std::string{tag};
	for (std::size_t at = xml.find(open, from); at != std::string_view::npos; at = xml.find(open, at + 1)) {
		const std::size_t next = at + open.size();
		if (next < xml.size()
		    && (xml[next] == ' ' || xml[next] == '\t' || xml[next] == '\n' || xml[next] == '>' || xml[next] == '/'
		        || xml[next] == '\r')) {
			return at;
		}
	}
	return std::string_view::npos;
}

/// Where the @p n th `<tag` element of @p xml starts (from 0), or npos.
std::size_t nth_element(std::string_view xml, std::string_view tag, int n) {
	std::size_t at = find_element(xml, tag);
	for (int i = 0; i < n && at != std::string_view::npos; i++) {
		at = find_element(xml, tag, at + 1);
	}
	return at;
}

using Attributes = std::vector<std::pair<std::string, std::string>>;

/// The attributes of the first `<tag` element at or after @p from in @p xml.
Attributes attributes_of(std::string_view xml, std::string_view tag, std::size_t from) {
	Attributes out;
	const std::size_t start = find_element(xml, tag, from);
	if (start == std::string_view::npos) {
		return out;
	}
	const std::size_t end = xml.find('>', start);
	const std::string_view body = xml.substr(start, end - start);
	std::size_t pos = 0;
	for (std::size_t eq = body.find("=\"", pos); eq != std::string_view::npos; eq = body.find("=\"", pos)) {
		std::size_t name_start = eq;
		while (name_start > 0 && body[name_start - 1] != ' ' && body[name_start - 1] != '\t'
		       && body[name_start - 1] != '\n') {
			name_start--;
		}
		const std::size_t close = body.find('"', eq + 2);
		out.emplace_back(std::string{body.substr(name_start, eq - name_start)},
		                 std::string{body.substr(eq + 2, close - eq - 2)});
		pos = close + 1;
	}
	return out;
}

/// @p xml with the first @p from after @p at replaced by @p to.
std::string replaced(std::string xml, std::size_t at, std::string_view from, std::string_view to) {
	const std::size_t found = xml.find(from, at);
	if (found != std::string::npos) {
		xml.replace(found, from.size(), to);
	}
	return xml;
}

/// @p xml as deluge-upgrade's drum-id pass leaves it: a kit's drums, which #5425 names by position, take ids 1 up in
/// document order, and each row's `drumIndex` becomes the id of the drum at that position. Our reader refuses the
/// position form (the upgrader's to convert); the params this spec reads are untouched.
std::string with_drum_ids(std::string xml) {
	const std::size_t sources = xml.find("<soundSources>");
	const std::size_t sources_end = xml.find("</soundSources>", sources);
	int id = 1;
	for (std::size_t at = find_element(xml, "sound", sources); at != std::string::npos && at < sources_end;
	     at = find_element(xml, "sound", at + 1)) {
		const std::string attribute = " id=\"" + std::to_string(id++) + "\"";
		xml.insert(at + 6, attribute);
	}
	for (std::size_t at = xml.find("drumIndex=\""); at != std::string::npos; at = xml.find("drumIndex=\"", at)) {
		const std::size_t value = at + 11;
		const std::size_t value_end = xml.find('"', value);
		const int index = std::stoi(xml.substr(value, value_end - value));
		xml.replace(at, value_end + 1 - at, "drumId=\"" + std::to_string(index + 1) + "\"");
	}
	return xml;
}

/// A lane's nodes as (position, interpolated, offset).
std::vector<std::tuple<int32_t, bool, int64_t>> nodes_of(const project::ParamNodeVector& nodes) {
	std::vector<std::tuple<int32_t, bool, int64_t>> out;
	for (const project::RelativeParamNode& node : nodes) {
		out.emplace_back(node.pos, node.interpolated(), node.offset());
	}
	return out;
}

/// The arp's row named @p name, or null.
const plugin::ParamInfo* arp_param(std::string_view name) {
	for (const deluge::note_devices::arp::params::Param& row : deluge::note_devices::arp::params::kParams) {
		if (row.info.file_name == name) {
			return &row.info;
		}
	}
	return nullptr;
}

/// What one check of a layered map found.
struct Checked {
	int params = 0;       ///< the params checked
	std::string mismatch; ///< the names of those whose lane is not the file's, space-separated
};

/// Check each param of @p map, a clip's `layered*Params` (read up to @p length), against the lane @p owner holds in
/// clip @p clip_id: its clip value over the owner's baseline (an arp param's over 0, the arp holds no baselines) and
/// its nodes, as the file gives them. A param @p table and the arp do not name is passed over.
void check_map(Song& song, const project::OwnerId& owner, std::optional<uint32_t> clip_id, const Attributes& map,
               std::span<const plugin::ParamInfo> table, int32_t length, Checked& checked) {
	const project::DocParamManager* store = song.project.backed_params.find(owner, clip_id);
	if (store == nullptr) {
		checked.mismatch += "<no store> ";
		return;
	}
	for (const auto& [name, text] : map) {
		const auto decoded = project::decode_layered_string(text, length);
		if (!decoded) {
			continue;
		}
		const project::DocAutoParam* lane = nullptr;
		int64_t baseline = 0;
		if (const plugin::ParamInfo* info = plugin::find_param(table, name)) {
			lane = store->findEngineParam(info->id);
			baseline = song.project.baselines.param(owner, info->id);
		}
		else if (const plugin::ParamInfo* arp = arp_param(name)) {
			lane = store->arp ? store->arp->find(arp->id) : nullptr;
		}
		else {
			continue;
		}
		checked.params++;
		if (lane == nullptr || lane->clip_offset != decoded->clip_value - baseline
		    || nodes_of(lane->nodes()) != nodes_of(decoded->nodes)) {
			checked.mismatch += name + " ";
		}
	}
}

/// Check each baseline of @p table_values, an owner's `preset*Params` table, against @p owner's: the names of those
/// that differ, space-separated. A param @p table does not name is passed over (the arp holds no baselines).
std::string baseline_mismatches(Song& song, const project::OwnerId& owner, const Attributes& table_values,
                                std::span<const plugin::ParamInfo> table) {
	std::string out;
	for (const auto& [name, text] : table_values) {
		if (const plugin::ParamInfo* info = plugin::find_param(table, name)) {
			if (song.project.baselines.param(owner, info->id) != static_cast<int32_t>(std::stoll(text))) {
				out += name + " ";
			}
		}
	}
	return out;
}

/// @p song's session clips of @p output, in session order.
std::vector<Clip*> clips_of(Song& song, const Output* output) {
	std::vector<Clip*> out;
	for (Clip* clip : song.live.clips.session_clips) {
		if (clip->output == output) {
			out.push_back(clip);
		}
	}
	return out;
}

/// The owner of @p output's baselines.
project::OwnerId owner_of(const Output& output) {
	return project::OwnerId::instrument(output.id().value_or(0));
}

/// What @p clip's synth plays of @p param at @p pos.
int32_t played_at(Clip* clip, params::Local param, int32_t pos) {
	ParamSet& set = *clip->paramManager.getPatchedParamSet();
	set.notePositioned(pos, kLength, false);
	return deluge::players::shownValue(set, param);
}

/// The value @p clip's synth's lane of @p param plays at @p pos: its played lane, over the baseline it is played with.
int32_t lane_at(Clip* clip, params::Local param, int32_t pos) {
	ParamSet& set = *clip->paramManager.getPatchedParamSet();
	return project::getValueAtPos(set.playedLane(param), static_cast<uint32_t>(pos), kLength, false);
}

/// The lane of the synth's param @p id in @p clip_id's set (its clipless set's for none).
const project::DocAutoParam* lane_of(Song& song, const project::OwnerId& owner, std::optional<uint32_t> clip_id,
                                     plugin::ParamId id) {
	const project::DocParamManager* store = song.project.backed_params.find(owner, clip_id);
	return store != nullptr ? store->findEngineParam(id) : nullptr;
}

/// @p owner's route baselines as (amount, polarity), sorted.
std::vector<std::pair<int32_t, uint8_t>> routes_of(Song& song, const project::OwnerId& owner) {
	std::vector<std::pair<int32_t, uint8_t>> out;
	const deluge::project::LaneWriteScope seed1{deluge::project::LaneWrite::Fresh}; // the spec's seed
	for (const auto& [depth, route] : (*song.project.baselines.by_owner.write(
	                                       owner, deluge::edits::sink<deluge::project::BaselineRecords>(song.project)))
	                                      .routes) {
		out.emplace_back(route.amount, route.polarity);
	}
	std::ranges::sort(out);
	return out;
}

/// The value each cable depth lane of @p clip_id's set holds (its route's baseline plus its offset), sorted.
std::vector<int64_t> depths_of(Song& song, const project::OwnerId& owner, uint32_t clip_id) {
	std::vector<int64_t> out;
	const project::DocParamManager* store = song.project.backed_params.find(owner, clip_id);
	if (store == nullptr) {
		return out;
	}
	for (const project::DocCableDepth& lane : store->cable_depths) {
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			out.push_back((*song.project.baselines.by_owner.write(
			                   owner, deluge::edits::sink<deluge::project::BaselineRecords>(song.project)))
			                  .routes[lane.depth]
			                  .amount
			              + lane.amount.clip_offset);
		}
	}
	std::ranges::sort(out);
	return out;
}

/// @p xml with the line holding @p text after @p from removed.
std::string without_line(std::string xml, std::size_t from, std::string_view text) {
	const std::size_t at = xml.find(text, from);
	if (at != std::string::npos) {
		const std::size_t start = xml.rfind('\n', at) + 1;
		xml.erase(start, xml.find('\n', at) + 1 - start);
	}
	return xml;
}

constexpr uint8_t kBipolar = static_cast<uint8_t>(classic::Polarity::Bipolar);
constexpr uint8_t kUnipolar = static_cast<uint8_t>(classic::Polarity::Unipolar);

/// A loaded synth fixture's parts: the song, its synth, the synth's clips and its owner.
struct LoadedSynth {
	Song* song = nullptr;
	SoundInstrument* synth = nullptr;
	std::vector<Clip*> clips;
	project::OwnerId owner{};
};

LoadedSynth load_synth(std::string_view xml) {
	LoadedSynth out;
	out.song = spec::load_song(xml);
	if (out.song == nullptr) {
		return out;
	}
	out.synth = spec::first_synth(*out.song);
	if (out.synth != nullptr) {
		out.clips = clips_of(*out.song, out.synth);
		out.owner = owner_of(*out.synth);
	}
	return out;
}

/// The error a load of @p xml returns, with the next allocation of @p fail_bytes failing where given.
Error load_error(std::string_view xml, std::optional<std::size_t> fail_bytes = std::nullopt) {
	void* memory = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* song = new (memory) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);
	std::optional<deluge::serialization::Value> tree = parseDocument(xml, deluge::storage::DocumentFormat::XML);
	if (!tree) {
		return Error::FILE_CORRUPTED;
	}
	deluge::storage::ValueTreeDeserializer adapter(*tree, sourceFormatOf(deluge::storage::DocumentFormat::XML));
	Error error = openTreeFile(adapter, "song", deluge::storage::DocumentFormat::XML);
	if (error == Error::NONE) {
		if (fail_bytes) {
			deluge::memory::failNextAllocationOfSize(*fail_bytes);
		}
		error = deluge::bridge::loadSong(*song, adapter);
	}
	return error;
}

} // namespace

// clang-format off
describe upstream_5425_song("a song #5425's firmware saved", ${
	it("loads a #5425 synth song with every value", _ {
		const std::string xml = fixture("SYNTH_LAYERED.XML");
		const LoadedSynth loaded = load_synth(xml);
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		const std::size_t sound = find_element(xml, "sound");
		expect(baseline_mismatches(song, loaded.owner, attributes_of(xml, "presetPatchedParams", sound), classic::params::kParams))
		    .to_equal(std::string{});
		expect(baseline_mismatches(song, loaded.owner, attributes_of(xml, "presetUnpatchedParams", sound),
		                           classic::params::kParams))
		    .to_equal(std::string{});
		Checked checked;
		for (int c = 0; c < 2; c++) {
			const std::size_t clip = nth_element(xml, "instrumentClip", c);
			for (std::string_view tag : {"layeredPatchedParams", "layeredUnpatchedParams"}) {
				check_map(song, loaded.owner, loaded.clips[c]->id(), attributes_of(xml, tag, clip), classic::params::kParams,
				          kLength, checked);
			}
		}
		expect(checked.mismatch).to_equal(std::string{});
		expect(checked.params).to_be_greater_than(150);
		// The wide clip value is held as the file gives it, and plays at the top of the range
		const project::DocAutoParam* resonance =
		    lane_of(song, loaded.owner, loaded.clips[1]->id(), classic::params::kLpfResonance);
		expect(resonance).not_().to_be_null();
		if (resonance != nullptr) {
			expect(resonance->clip_offset + song.project.baselines.param(loaded.owner, classic::params::kLpfResonance))
			    .to_equal(int64_t{0x17FFFFFFF});
		}
		expect(played_at(loaded.clips[1], params::LOCAL_LPF_RESONANCE, 0))
		    .to_equal(std::numeric_limits<int32_t>::max());
		// A curve plays its clip value plus each node's offset, over the baseline
		expect(lane_at(loaded.clips[0], params::LOCAL_LPF_FREQ, 0)).to_equal(0x40000000);
		expect(lane_at(loaded.clips[0], params::LOCAL_LPF_FREQ, 0x180)).to_equal(0x40000000 - 0x30000000);
	});

	it("takes a baseline the song does not name from the first clip bound", _ {
		std::string xml = fixture("SYNTH_LAYERED.XML");
		const std::size_t table = find_element(xml, "presetPatchedParams");
		const std::size_t named = xml.find("lpfFrequency=", table);
		const std::size_t line_end = xml.find('\n', named);
		xml.erase(named, line_end + 1 - named);
		const std::size_t first_clip = nth_element(xml, "instrumentClip", 0);
		const std::size_t frequency = xml.find("lpfFrequency=\"1:", first_clip);
		const std::size_t value_end = xml.find('"', frequency + 14);
		xml.replace(frequency, value_end + 1 - frequency, R"(lpfFrequency="1:12345678")");
		const LoadedSynth loaded = load_synth(xml);
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		expect(loaded.song->project.baselines.param(loaded.owner, classic::params::kLpfFrequency)).to_equal(0x12345678);
		const project::DocAutoParam* first =
		    lane_of(*loaded.song, loaded.owner, loaded.clips[0]->id(), classic::params::kLpfFrequency);
		expect(first).not_().to_be_null();
		if (first != nullptr) {
			expect(first->clip_offset).to_equal(int64_t{0});
		}
		const std::size_t second_clip = nth_element(xml, "instrumentClip", 1);
		const Attributes second = attributes_of(xml, "layeredPatchedParams", second_clip);
		for (const auto& [name, text] : second) {
			if (name == "lpfFrequency") {
				const auto decoded = project::decode_layered_string(text, kLength);
				const project::DocAutoParam* lane =
				    lane_of(*loaded.song, loaded.owner, loaded.clips[1]->id(), classic::params::kLpfFrequency);
				expect(lane).not_().to_be_null();
				if (decoded && lane != nullptr) {
					expect(lane->clip_offset).to_equal(decoded->clip_value - 0x12345678);
				}
			}
		}
	});

	it("rebases a legacy clipless set over the song's baselines", _ {
		std::string xml = fixture("SYNTH_LAYERED.XML");
		const std::size_t table = find_element(xml, "presetPatchedParams");
		xml.insert(table, "<defaultParams lpfFrequency=\"0x30000000\" />\n\t\t\t");
		const LoadedSynth loaded = load_synth(xml);
		if (loaded.song == nullptr) {
			expect(loaded.song).not_().to_be_null();
			return;
		}
		const int32_t baseline = loaded.song->project.baselines.param(loaded.owner, classic::params::kLpfFrequency);
		const project::DocAutoParam* clipless =
		    lane_of(*loaded.song, loaded.owner, std::nullopt, classic::params::kLpfFrequency);
		expect(clipless).not_().to_be_null();
		if (clipless != nullptr) {
			expect(clipless->clip_offset).to_equal(int64_t{0x30000000} - baseline);
		}
	});

	it("reads a kit's and its rows' params", _ {
		std::string xml = with_drum_ids(fixture("KIT_LAYERED.XML"));
		// A clipless kit set with a curve: an output's defaultParams are read as far as a sequence goes
		const std::size_t kit_table = find_element(xml, "presetUnpatchedParams", find_element(xml, "kit"));
		xml.insert(kit_table, "<defaultParams><layeredUnpatchedParams lpfFrequency=\"1:200000008000010010000000\" "
		                      "/></defaultParams>\n\t\t\t");
		Song* song = spec::load_song(xml);
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		Kit* kit = nullptr;
		for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
			if (output->type == OutputType::KIT) {
				kit = static_cast<Kit*>(output);
			}
		}
		expect(kit).not_().to_be_null();
		if (kit == nullptr) {
			return;
		}
		const std::vector<Clip*> clips = clips_of(*song, kit);
		expect(clips.size()).to_equal(std::size_t{1});
		if (clips.size() != 1) {
			return;
		}
		const std::size_t kit_element = find_element(xml, "kit");
		const std::size_t kit_clip = nth_element(xml, "instrumentClip", 2);
		expect(baseline_mismatches(*song, owner_of(*kit), attributes_of(xml, "presetUnpatchedParams", kit_element),
		                           deluge::host::chains::kParams))
		    .to_equal(std::string{});
		Checked checked;
		check_map(*song, owner_of(*kit), clips[0]->id(),
		          attributes_of(xml, "layeredUnpatchedParams", find_element(xml, "kitParams", kit_clip)),
		          deluge::host::chains::kParams, kLength, checked);
		const std::vector<Drum*> drums{kit->drums().begin(), kit->drums().end()};
		std::size_t row = find_element(xml, "noteRow", kit_clip);
		for (std::size_t r = 0; r < drums.size() && row != std::string::npos; r++) {
			const project::OwnerId drum_owner = project::OwnerId::drum(drums[r]->id().value_or(0));
			const std::size_t drum_sound = nth_element(xml, "sound", static_cast<int>(2 + r));
			expect(baseline_mismatches(*song, drum_owner, attributes_of(xml, "presetPatchedParams", drum_sound),
			                           classic::params::kParams))
			    .to_equal(std::string{});
			for (std::string_view tag : {"layeredPatchedParams", "layeredUnpatchedParams"}) {
				check_map(*song, drum_owner, clips[0]->id(), attributes_of(xml, tag, row), classic::params::kParams, kLength,
				          checked);
			}
			row = find_element(xml, "noteRow", row + 1);
		}
		expect(checked.mismatch).to_equal(std::string{});
		expect(checked.params).to_be_greater_than(100);
		const project::DocAutoParam* clipless =
		    lane_of(*song, owner_of(*kit), std::nullopt, deluge::host::chains::param::kLpfFrequency);
		expect(clipless).not_().to_be_null();
		if (clipless != nullptr) {
			expect(clipless->clip_offset + song->project.baselines.param(owner_of(*kit),
			                                                             deluge::host::chains::param::kLpfFrequency))
			    .to_equal(int64_t{0x20000000});
			expect(clipless->nodes().size()).to_equal(std::size_t{1});
		}
	});

	it("leaves a param an unreadable string names as it was", _ {
		std::string xml = fixture("SYNTH_LAYERED.XML");
		const std::size_t first_clip = nth_element(xml, "instrumentClip", 0);
		const std::size_t map = find_element(xml, "layeredPatchedParams", first_clip);
		const std::size_t frequency = xml.find("lpfFrequency=\"1:", map);
		const std::size_t value_end = xml.find('"', frequency + 14);
		std::string without = xml;
		without.erase(frequency, value_end + 1 - frequency);
		std::string unreadable = xml;
		unreadable.replace(frequency, value_end + 1 - frequency, R"(lpfFrequency="2:40000000")");
		const LoadedSynth absent = load_synth(without);
		const LoadedSynth loaded = load_synth(unreadable);
		if (absent.clips.size() != 2 || loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		const auto value_of = [](const LoadedSynth& from, plugin::ParamId id) {
			const project::DocAutoParam* lane = lane_of(*from.song, from.owner, from.clips[0]->id(), id);
			return lane != nullptr ? lane->clip_offset + from.song->project.baselines.param(from.owner, id) : -1;
		};
		expect(value_of(loaded, classic::params::kLpfFrequency)).to_equal(value_of(absent, classic::params::kLpfFrequency));
		// The params after it in the map are read: its next one plays the file's value
		const Attributes params = attributes_of(xml, "layeredPatchedParams", first_clip);
		for (std::size_t i = 0; i + 1 < params.size(); i++) {
			if (params[i].first == "lpfFrequency") {
				const plugin::ParamInfo* next = plugin::find_param(classic::params::kParams, params[i + 1].first);
				const auto decoded = project::decode_layered_string(params[i + 1].second, kLength);
				expect(next).not_().to_be_null();
				if (next != nullptr && decoded) {
					expect(value_of(loaded, next->id)).to_equal(decoded->clip_value);
				}
			}
		}
	});

	it("reads a note row's layered expression", _ {
		std::string xml = fixture("SYNTH_LAYERED.XML");
		const std::size_t row = find_element(xml, "noteRow", nth_element(xml, "instrumentClip", 0));
		const std::size_t row_end = xml.find("/>", row);
		xml.replace(row_end, 2,
		            ">\n<expressionData pressureLayered=\"1:2000000080000000000000008000030010000000\" />\n</noteRow>");
		const LoadedSynth loaded = load_synth(xml);
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		auto& clip = *static_cast<InstrumentClip*>(loaded.clips[0]);
		expect(clip.noteRows.size()).to_be_greater_than(std::size_t{0});
		if (clip.noteRows.empty()) {
			return;
		}
		NoteRow& note_row = *clip.noteRows.begin();
		ExpressionParamSet* expression = note_row.paramManager.getExpressionParamSet();
		expect(expression).not_().to_be_null();
		if (expression == nullptr) {
			return;
		}
		const project::DocAutoParam& pressure = *expression->docForParam(2);
		expect(pressure.clip_offset).to_equal(int64_t{0x20000000});
		const std::vector<std::tuple<int32_t, bool, int64_t>> nodes{{0, true, 0}, {0x300, true, 0x10000000}};
		expect(nodes_of(pressure.nodes())).to_equal(nodes);
		// and its automation plays
		ParamCollectionSummary* summary = note_row.paramManager.getExpressionParamSetSummary();
		expect(summary).not_().to_be_null();
		if (summary != nullptr) {
			expect(summary->whichParamsAreAutomated[0] & 4U).to_equal(4U);
		}
	});

	it("reads past each unreadable layered expression string", _ {
		// upstream's UnreadableXmlStringsLeaveFollowingParametersReadable: version 2 is not read, and a node offset
		// past what a node holds ends the curve there
		std::string xml = fixture("SYNTH_LAYERED.XML");
		const std::size_t row = find_element(xml, "noteRow", nth_element(xml, "instrumentClip", 0));
		xml.replace(xml.find("/>", row), 2,
		            ">\n<expressionData pitchBendLayered=\"2:00000010\" "
		            "yExpressionLayered=\"1:0000000500000004w7FFFFFFFFFFFFFFF0000000800000001\" "
		            "pressureLayered=\"1:0000004D\" />\n</noteRow>");
		const LoadedSynth loaded = load_synth(xml);
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		auto& clip = *static_cast<InstrumentClip*>(loaded.clips[0]);
		ExpressionParamSet* expression =
		    clip.noteRows.empty() ? nullptr : clip.noteRows.begin()->paramManager.getExpressionParamSet();
		expect(expression).not_().to_be_null();
		if (expression == nullptr) {
			return;
		}
		std::vector<std::pair<int64_t, std::size_t>> lanes;
		for (int32_t dimension = 0; dimension < 3; ++dimension) {
			const project::DocAutoParam& lane = *expression->docForParam(dimension);
			lanes.emplace_back(lane.clip_offset, lane.nodes().size());
		}
		const std::vector<std::pair<int64_t, std::size_t>> expected{{0, 0}, {5, 0}, {77, 0}};
		expect(lanes).to_equal(expected);
	});

	it("reads each fixture clip's lanes in the codec as the engine does", _ {
		// The codec (decode_params) holds a lane over no baseline; the engine's is over its owner's
		for (const char* name : {"SYNTH_LAYERED.XML", "CABLES_LAYERED.XML"}) {
			const std::string xml = fixture(name);
			const LoadedSynth loaded = load_synth(xml);
			if (loaded.clips.size() != 2) {
				expect(loaded.clips.size()).to_equal(std::size_t{2});
				continue;
			}
			std::vector<std::string> mismatches;
			for (int c = 0; c < 2; ++c) {
				const std::size_t start = xml.find("<soundParams>", nth_element(xml, "instrumentClip", c));
				const std::size_t end = xml.find("</soundParams>", start) + std::string_view{"</soundParams>"}.size();
				const auto tree = deluge::serialization::parse_xml(xml.substr(start, end - start));
				const project::ParamRead read{.naming = &classic::kNaming, .arp = std::nullopt, .up_to = kLength,
				                              .plugins = nullptr};
				project::DocParamManager store = project::new_store(read);
				expect(tree.has_value()).to_equal(true);
				const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Load}; // a file being read
				if (!tree || !project::decode_params(*tree->find("soundParams"), read, store)) {
					mismatches.emplace_back(std::string{name} + ": not decoded");
					continue;
				}
				for (const plugin::ParamInfo& info : classic::params::kParams) {
					const project::DocAutoParam* engine = lane_of(*loaded.song, loaded.owner, loaded.clips[c]->id(), info.id);
					const project::DocAutoParam* codec = store.findEngineParam(info.id);
					if (engine == nullptr || codec == nullptr) {
						continue;
					}
					const int32_t baseline = loaded.song->project.baselines.param(loaded.owner, info.id);
					std::vector<std::pair<int32_t, int64_t>> engine_nodes;
					for (const project::RelativeParamNode& node : engine->nodes()) {
						engine_nodes.emplace_back(node.pos, project::node_value(baseline, *engine, node));
					}
					std::vector<std::pair<int32_t, int64_t>> codec_nodes;
					for (const project::RelativeParamNode& node : codec->nodes()) {
						codec_nodes.emplace_back(node.pos, project::node_value(0, *codec, node));
					}
					if (project::clip_value(baseline, *engine) != project::clip_value(0, *codec)
					    || engine_nodes != codec_nodes) {
						mismatches.emplace_back(std::string{name} + " clip " + std::to_string(c) + ": "
						                        + std::string{info.file_name});
					}
				}
			}
			expect(mismatches).to_equal(std::vector<std::string>{});
		}
	});

	it("takes the song's own params as its baselines at a load, each lane at offset 0", _ {
		Song* song = spec::load_song(fixture("TEMPO_LAYERED.XML"));
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		const project::OwnerId owner = project::OwnerId::song();
		const deluge::plugin::ParamId rate = deluge::host::chains::param::kModFXRate;
		expect(song->project.baselines.param(owner, rate)).to_equal(static_cast<int32_t>(0xE0000000));
		const std::optional<project::DocParamSet>& store = deluge::bridge::globalEffectableStoreOf(song->project.master_params);
		expect(store.has_value()).to_equal(true);
		if (store) {
			const project::DocAutoParam* lane = store->find(rate);
			expect(lane).not_().to_be_null();
			if (lane != nullptr) {
				expect(lane->clip_offset).to_equal(int64_t{0});
			}
		}
	});

	it("saves the song's own params as their values, and reads the same baselines back", _ {
		Song* song = spec::load_song(fixture("TEMPO_LAYERED.XML"));
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		const deluge::project::LaneWriteScope seed2{deluge::project::LaneWrite::Fresh}; // the spec's seed
		const project::DocBaselines before = (*song->project.baselines.by_owner.write(project::OwnerId::song(), deluge::edits::sink<deluge::project::BaselineRecords>(song->project)));
		Song* again = spec::load_song(spec::saved_json(*song), deluge::storage::DocumentFormat::JSON);
		expect(again).not_().to_be_null();
		if (again == nullptr) {
			return;
		}
		const deluge::project::LaneWriteScope seed3{deluge::project::LaneWrite::Fresh}; // the spec's seed
		const project::DocBaselines after = (*again->project.baselines.by_owner.write(project::OwnerId::song(), deluge::edits::sink<deluge::project::BaselineRecords>(again->project)));
		expect(after.params.size()).to_equal(before.params.size());
		for (const auto& [id, value] : before.params) {
			expect(std::pair{id.value, again->project.baselines.param(project::OwnerId::song(), id)})
			    .to_equal(std::pair{id.value, value});
		}
	});

	it("keeps a #5425 song's saved tempo while it plays at the root's", _ {
		const std::string xml = fixture("TEMPO_LAYERED.XML");
		const std::size_t song_params = find_element(xml, "songParams");
		std::string text;
		for (const auto& [name, value] : attributes_of(xml, "layeredUnpatchedParams", song_params)) {
			if (name == "tempo") {
				text = value;
			}
		}
		const auto decoded = project::decode_layered_string(text, std::numeric_limits<int32_t>::max());
		expect(text).not_().to_equal(std::string{});
		std::string without = xml;
		const std::size_t tempo = without.find("tempo=\"1:", song_params);
		without.erase(tempo, without.find('"', tempo + 7) + 1 - tempo);
		Song* song = spec::load_song(xml);
		Song* root_only = spec::load_song(without);
		expect(song).not_().to_be_null();
		expect(root_only).not_().to_be_null();
		if (song == nullptr || root_only == nullptr || !decoded) {
			return;
		}
		std::optional<project::DocParamSet>& store = deluge::bridge::globalEffectableStoreOf(song->project.master_params);
		const project::DocAutoParam* lane = store ? store->find(deluge::host::chains::param::kTempo) : nullptr;
		expect(lane).not_().to_be_null();
		if (lane == nullptr) {
			return;
		}
		// The song's value is its baseline, taken at the load, and the lane's offset
		const int32_t tempo_baseline =
		    song->project.baselines.param(project::OwnerId::song(), deluge::host::chains::param::kTempo);
		expect(project::clip_value(tempo_baseline, *lane)).to_equal(decoded->clip_value);
		std::vector<std::pair<int32_t, int64_t>> held;
		std::vector<std::pair<int32_t, int64_t>> saved;
		for (const project::RelativeParamNode& node : lane->nodes()) {
			held.emplace_back(node.pos, project::node_value(0, *lane, node));
		}
		for (const project::RelativeParamNode& node : decoded->nodes) {
			saved.emplace_back(node.pos, decoded->clip_value + node.offset());
		}
		expect(held).to_equal(saved);
		expect(song->calculateBPM()).to_equal(root_only->calculateBPM());
	});

	it("keeps an automated tempo lane through our own save and load", _ {
		// A load's tempo fix-up (setBPM from the root's tempo) must not rewrite a lane its automation plays
		const auto tempo_lane = [](Song& song) {
			std::vector<std::pair<int64_t, int64_t>> out;
			std::optional<project::DocParamSet>& store = deluge::bridge::globalEffectableStoreOf(song.project.master_params);
			const project::DocAutoParam* lane = store ? store->find(deluge::host::chains::param::kTempo) : nullptr;
			if (lane != nullptr) {
				out.emplace_back(-1, lane->clip_offset);
				for (const project::RelativeParamNode& node : lane->nodes()) {
					out.emplace_back(node.pos, project::node_value(0, *lane, node));
				}
			}
			return out;
		};
		Song* song = spec::load_song(fixture("TEMPO_LAYERED.XML"));
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		deluge::test::make_current(song);
		std::vector<char> buffer(1 << 20);
		const long length = deluge::scenarios::driver::saveSongCapture(*song, buffer.data(), buffer.size());
		expect(length).to_be_greater_than(0L);
		Song* again = spec::load_song(std::string_view{buffer.data(), length > 0 ? static_cast<std::size_t>(length) : 0},
		                              deluge::storage::DocumentFormat::JSON);
		expect(again).not_().to_be_null();
		if (again == nullptr) {
			return;
		}
		deluge::test::make_current(again);
		expect(tempo_lane(*again)).to_equal(tempo_lane(*song));
		expect(again->calculateBPM()).to_equal(song->calculateBPM());
	});

	it("reads each route's layered amount and polarity", _ {
		const LoadedSynth loaded = load_synth(fixture("CABLES_LAYERED.XML"));
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		const std::vector<std::pair<int32_t, uint8_t>> routes{
		    {268435456, kUnipolar}, {536870912, kBipolar}, {805306368, kUnipolar}, {1073741800, kBipolar}};
		expect(routes_of(*loaded.song, loaded.owner)).to_equal(routes);
		const std::vector<int64_t> depths{268435456, 536870912, 805306368, 1073741800};
		expect(depths_of(*loaded.song, loaded.owner, loaded.clips[0]->id())).to_equal(depths);
		expect(loaded.clips[0]->paramManager.getPatchCableSet()->numPatchCables).to_equal(4);
	});

	it("keeps an absent route's depth curves", _ {
		const LoadedSynth loaded = load_synth(fixture("CABLES_LAYERED.XML"));
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		// The second clip has no cable from envelope 2 to the filter, but the aftertouch cable on its depth is held; it
		// plays without the route, as #5425 plays it: the route is pinned in it at 0
		const std::vector<int64_t> depths{0, 268435456, 805306368, 1073741800};
		expect(depths_of(*loaded.song, loaded.owner, loaded.clips[1]->id())).to_equal(depths);
		expect(loaded.clips[1]->paramManager.getPatchCableSet()->numPatchCables).to_equal(4);
	});

	it("takes a route's polarity from its cable in a song saved before layers", _ {
		// The cables song as a firmware before layers saves it: plain amounts, no layered stamp (its tables and
		// layered groups are passed over)
		std::string xml = fixture("CABLES_LAYERED.XML");
		xml = replaced(xml, 0, R"(earliestCompatibleFirmware="c1.4.0")", R"(earliestCompatibleFirmware="4.1.0-alpha")");
		for (std::size_t at = xml.find(R"(amountLayered="1:)"); at != std::string::npos;
		     at = xml.find(R"(amountLayered="1:)", at)) {
			xml.replace(at, std::string_view{R"(amountLayered="1:)"}.size(), R"(amount="0x)");
		}
		const LoadedSynth loaded = load_synth(xml);
		expect(loaded.song).not_().to_be_null();
		if (loaded.song == nullptr) {
			return;
		}
		const std::vector<std::pair<int32_t, uint8_t>> routes{
		    {268435456, kUnipolar}, {536870912, kBipolar}, {805306368, kUnipolar}, {1073741800, kBipolar}};
		expect(routes_of(*loaded.song, loaded.owner)).to_equal(routes);
	});

	it("keeps an absent route's depth curves through our own save and load", _ {
		const LoadedSynth loaded = load_synth(fixture("CABLES_LAYERED.XML"));
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		Song* again = spec::load_song(spec::saved_json(*loaded.song), deluge::storage::DocumentFormat::JSON);
		expect(again).not_().to_be_null();
		if (again == nullptr) {
			return;
		}
		const std::vector<Clip*> clips = clips_of(*again, spec::first_synth(*again));
		expect(clips.size()).to_equal(std::size_t{2});
		if (clips.size() != 2) {
			return;
		}
		const project::OwnerId owner = owner_of(*spec::first_synth(*again));
		const std::vector<int64_t> depths{0, 268435456, 805306368, 1073741800};
		expect(depths_of(*again, owner, clips[1]->id())).to_equal(depths);
		expect(clips[1]->paramManager.getPatchCableSet()->numPatchCables).to_equal(4);
	});

	it("takes the first clip's routes when the song names none", _ {
		std::string xml = fixture("CABLES_LAYERED.XML");
		const std::size_t table = find_element(xml, "presetPatchCables");
		xml.erase(table, xml.find("/>", table) + 2 - table);
		const std::size_t first_clip = nth_element(xml, "instrumentClip", 0);
		xml = replaced(xml, first_clip, R"(amountLayered="1:10000000")", R"(amountLayered="1:12340000")");
		const LoadedSynth loaded = load_synth(xml);
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		const std::vector<std::pair<int32_t, uint8_t>> routes{
		    {0x12340000, kUnipolar}, {536870912, kBipolar}, {805306368, kUnipolar}, {1073741800, kBipolar}};
		expect(routes_of(*loaded.song, loaded.owner)).to_equal(routes);
		const std::vector<int64_t> depths{0, 268435456, 805306368, 1073741800};
		expect(depths_of(*loaded.song, loaded.owner, loaded.clips[1]->id())).to_equal(depths);
	});

	it("takes the first clip's polarities over a polarity table when the song names no routes", _ {
		// #5425's bindPatchCablePresets: with no cable table the first bound clip's cables replace the route table,
		// polarities included, and a route the polarity table alone names is none
		std::string xml = fixture("CABLES_LAYERED.XML");
		const std::size_t table = find_element(xml, "presetPatchCables");
		xml.erase(table, xml.find("/>", table) + 2 - table);
		const std::size_t polarities = find_element(xml, "presetPatchCablePolarities");
		xml = replaced(xml, polarities, R"(pitch.lfo1="unipolar")", R"(pitch.lfo1="bipolar" pan.lfo1="unipolar")");
		const LoadedSynth loaded = load_synth(xml);
		expect(loaded.song).not_().to_be_null();
		if (loaded.song == nullptr) {
			return;
		}
		const std::vector<std::pair<int32_t, uint8_t>> routes{
		    {268435456, kUnipolar}, {536870912, kBipolar}, {805306368, kUnipolar}, {1073741800, kBipolar}};
		expect(routes_of(*loaded.song, loaded.owner)).to_equal(routes);
	});

	it("makes a route a table leaves out 0, with the first clip's polarity", _ {
		std::string xml = fixture("CABLES_LAYERED.XML");
		xml = without_line(xml, find_element(xml, "presetPatchCables"), "pitch.lfo1=");
		xml = without_line(xml, find_element(xml, "presetPatchCablePolarities"), "pitch.lfo1=");
		const LoadedSynth loaded = load_synth(xml);
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		const std::vector<std::pair<int32_t, uint8_t>> routes{
		    {0, kUnipolar}, {536870912, kBipolar}, {805306368, kUnipolar}, {1073741800, kBipolar}};
		expect(routes_of(*loaded.song, loaded.owner)).to_equal(routes);
		const std::vector<int64_t> depths{268435456, 536870912, 805306368, 1073741800};
		expect(depths_of(*loaded.song, loaded.owner, loaded.clips[0]->id())).to_equal(depths);
	});

	// LayeredStringSurvivesCableLoadAndClone, its cable: a clip value past 32 bits and a node, held through a load and a
	// copy of the clip's set
	it("loads no route a cable key does not name in full", _ {
		// upstream's OnlyCanonicalRouteIdsAreValid: a key is a destination and one or two sources, each one we know
		std::string xml = fixture("CABLES_LAYERED.XML");
		xml = replaced(xml, find_element(xml, "presetPatchCables"), "<presetPatchCables",
		               R"(<presetPatchCables nosuch.envelope2="5" lpfFrequency.nosuch="6" lpfFrequency="7" )"
		               R"(pitch.lfo1.nosuch="8" pitch.lfo1.velocity.note="9")");
		const LoadedSynth loaded = load_synth(xml);
		expect(loaded.song).not_().to_be_null();
		if (loaded.song == nullptr) {
			return;
		}
		const std::vector<std::pair<int32_t, uint8_t>> routes{
		    {268435456, kUnipolar}, {536870912, kBipolar}, {805306368, kUnipolar}, {1073741800, kBipolar}};
		expect(routes_of(*loaded.song, loaded.owner)).to_equal(routes);
	});

	it("reads a route's polarity whichever table comes first", _ {
		// upstream's ReorderedBaselineFieldsKeepRoutePolarities
		std::string xml = fixture("CABLES_LAYERED.XML");
		const std::size_t cables = find_element(xml, "presetPatchCables");
		const std::size_t polarities = find_element(xml, "presetPatchCablePolarities");
		const std::size_t polarities_end = xml.find("/>", polarities) + 2;
		const std::string moved = xml.substr(polarities, polarities_end - polarities);
		xml.erase(polarities, polarities_end - polarities);
		xml.insert(cables, moved + "\n");
		const LoadedSynth loaded = load_synth(xml);
		expect(loaded.song).not_().to_be_null();
		if (loaded.song == nullptr) {
			return;
		}
		expect(find_element(xml, "presetPatchCablePolarities")).to_be_less_than(find_element(xml, "presetPatchCables"));
		const std::vector<std::pair<int32_t, uint8_t>> routes{
		    {268435456, kUnipolar}, {536870912, kBipolar}, {805306368, kUnipolar}, {1073741800, kBipolar}};
		expect(routes_of(*loaded.song, loaded.owner)).to_equal(routes);
	});

	it("reads a route's amount only from a whole number", _ {
		// upstream's ASongsJsonRouteBaselineOfAnotherTypeIsSkippedWhole. Upstream drops a route whose amount it passes
		// over; ours keeps its polarity at amount 0, because our save leaves an amount of 0 out and writes the
		// polarity alone
		const LoadedSynth loaded = load_synth(fixture("CABLES_LAYERED.XML"));
		expect(loaded.song).not_().to_be_null();
		if (loaded.song == nullptr) {
			return;
		}
		std::string json = spec::with_member(spec::saved_json(*loaded.song), "presetPatchCables",
		                                     R"({"pan.lfo1":"strong","lpfFrequency.lfo3":1000})");
		json = spec::with_member(json, "presetPatchCablePolarities", R"({"pan.lfo1":"unipolar","lpfFrequency.lfo3":"unipolar"})");
		expect(json.empty()).to_equal(false);
		Song* again = spec::load_song(json, deluge::storage::DocumentFormat::JSON);
		expect(again).not_().to_be_null();
		if (again == nullptr) {
			return;
		}
		const std::vector<std::pair<int32_t, uint8_t>> routes{{0, kUnipolar}, {1000, kUnipolar}};
		expect(routes_of(*again, owner_of(*spec::first_synth(*again)))).to_equal(routes);
	});

	it("reads a baseline only from a whole number, XML or JSON", _ {
		// upstream's ASongsJsonBaselineOfAnotherTypeIsSkippedWhole and ANestedJsonNamedParameterValueIsSkippedWhole
		std::string xml = fixture("SYNTH_LAYERED.XML");
		const std::size_t table = find_element(xml, "presetPatchedParams");
		const LoadedSynth loud = load_synth(replaced(xml, table, R"(volume="0")", R"(volume="loud")"));
		const LoadedSynth unnamed = load_synth(without_line(xml, table, R"(volume="0")"));
		expect(loud.song).not_().to_be_null();
		expect(unnamed.song).not_().to_be_null();
		if (loud.song == nullptr || unnamed.song == nullptr) {
			return;
		}
		// In a #5425 song a value passed over leaves the param unnamed: its baseline is the first clip's
		expect(loud.song->project.baselines.param(loud.owner, classic::params::kVolume))
		    .to_equal(unnamed.song->project.baselines.param(unnamed.owner, classic::params::kVolume));
		const std::string json =
		    spec::with_member(spec::saved_json(*loud.song), "presetPatchedParams",
		                      R"({"volume":"loud","pan":true,"lpfResonance":{"future":3},"oscBVolume":[1],"oscAVolume":123})");
		expect(json.empty()).to_equal(false);
		Song* again = spec::load_song(json, deluge::storage::DocumentFormat::JSON);
		expect(again).not_().to_be_null();
		if (again == nullptr) {
			return;
		}
		const project::OwnerId owner = owner_of(*spec::first_synth(*again));
		const std::vector<int32_t> values{again->project.baselines.param(owner, classic::params::kOscAVolume),
		                                  again->project.baselines.param(owner, classic::params::kVolume),
		                                  again->project.baselines.param(owner, classic::params::kPan),
		                                  again->project.baselines.param(owner, classic::params::kLpfResonance),
		                                  again->project.baselines.param(owner, classic::params::kOscBVolume)};
		expect(values).to_equal(std::vector<int32_t>{123, 0, 0, 0, 0});
	});

	it("keeps an absent route's depth curve in a clip whose every other cable slot is used", _ {
		// upstream's ASongKeepsADepthRouteWhosePrimaryRouteIsMissing, with velocity cables filling the set
		constexpr std::array<std::string_view, 29> kFilled{
		    "oscAVolume",        "oscBVolume",        "noiseVolume",       "modulator1Volume", "modulator2Volume",
		    "waveFold",          "modulator1Feedback", "modulator2Feedback", "carrier1Feedback", "carrier2Feedback",
		    "lpfResonance",      "hpfResonance",      "env1Sustain",       "env2Sustain",      "env3Sustain",
		    "env4Sustain",       "lpfMorph",          "hpfMorph",          "oscAPhaseWidth",   "oscBPhaseWidth",
		    "oscAWavetablePosition", "oscBWavetablePosition", "pan",       "lpfFrequency",     "pitch",
		    "oscAPitch",         "oscBPitch",         "modulator1Pitch",   "modulator2Pitch"};
		static_assert(kFilled.size() + 3 == kMaxNumPatchCables);
		std::string cables;
		for (std::string_view destination : kFilled) {
			cables += R"(<patchCable source="velocity" destination=")" + std::string{destination}
			          + R"(" polarity="bipolar" amountLayered="1:04000000" />)" + "\n";
		}
		std::string xml = fixture("CABLES_LAYERED.XML");
		const std::size_t second_clip = nth_element(xml, "instrumentClip", 1);
		const std::size_t set = xml.find("<patchCables>", second_clip) + std::string_view{"<patchCables>"}.size();
		xml.insert(set, "\n" + cables);
		const LoadedSynth loaded = load_synth(xml);
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		expect(loaded.clips[1]->paramManager.getPatchCableSet()->numPatchCables).to_equal(kMaxNumPatchCables);
		std::vector<int64_t> depths(kFilled.size(), int64_t{1} << 26);
		depths.insert(depths.end(), {268435456, 805306368, 1073741800});
		expect(depths_of(*loaded.song, loaded.owner, loaded.clips[1]->id())).to_equal(depths);
	});

	it("keeps a cable's wide clip value and its node through a load and a copy", _ {
		std::string xml = fixture("CABLES_LAYERED.XML");
		const std::size_t first_clip = nth_element(xml, "instrumentClip", 0);
		xml = replaced(xml, first_clip, R"(amountLayered="1:3FFFFFE8")",
		               R"(amountLayered="1:w000000017FFFFFFF0000006010000000")");
		const LoadedSynth loaded = load_synth(xml);
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		const project::DocParamManager* store = loaded.song->project.backed_params.find(loaded.owner, loaded.clips[0]->id());
		expect(store).not_().to_be_null();
		if (store == nullptr) {
			return;
		}
		const project::DocParamManager copy = *store;
		for (const project::DocParamManager* set : {static_cast<const project::DocParamManager*>(store), &copy}) {
			int held = 0;
			for (const project::DocCableDepth& lane : set->cable_depths) {
				if (lane.amount.nodes().empty()) {
					continue;
				}
				held++;
				const deluge::project::LaneWriteScope seed4{deluge::project::LaneWrite::Fresh}; // the spec's seed
				const int64_t baseline = (*loaded.song->project.baselines.by_owner.write(loaded.owner, deluge::edits::sink<deluge::project::BaselineRecords>(loaded.song->project))).routes[lane.depth].amount;
				expect(baseline + lane.amount.clip_offset).to_equal(int64_t{0x17FFFFFFF});
				const std::vector<std::tuple<int32_t, bool, int64_t>> nodes{{0x60, false, 0x10000000}};
				expect(nodes_of(lane.amount.nodes())).to_equal(nodes);
			}
			expect(held).to_equal(1);
		}
	});

	it("fails the load when a curve cannot be held", _ {
		constexpr int kNodes = 37;
		std::string curve = "1:12345678";
		char node[17];
		for (int i = 0; i < kNodes; i++) {
			std::snprintf(node, sizeof(node), "%08X%08X", (i + 1) * 8, i * 16);
			curve += node;
		}
		std::string xml = fixture("SYNTH_LAYERED.XML");
		const std::size_t first_clip = nth_element(xml, "instrumentClip", 0);
		const std::size_t frequency = xml.find("lpfFrequency=\"1:", first_clip);
		const std::size_t value_end = xml.find('"', frequency + 14);
		xml.replace(frequency, value_end + 1 - frequency, "lpfFrequency=\"" + curve + "\"");
		expect(load_error(xml, kNodes * sizeof(project::RelativeParamNode))).to_equal(Error::INSUFFICIENT_RAM);
		expect(deluge::memory::allocationFailurePending()).to_equal(false);
	});
});
// clang-format on

CPPSPEC_SPEC(upstream_5425_song)
