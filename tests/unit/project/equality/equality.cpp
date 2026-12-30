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

#include "equality/equality.h"
#include "controls_test_plugins.h"
#include "support/tree_of.h"

#include "instruments/classic/cable_codec.h"
#include "instruments/classic/cables.h"
#include "plugin/types/param_naming.h"
#include "plugin/types/plugin_id.h"
#include "project/backed_params.h"
#include "project/baseline_names.h"
#include "project/baselines.h"
#include "project/controller_mapping.h"
#include "project/document.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_codec.h"
#include "project/song_codec.h"
#include "project/timeline_limits.h"
#include "project/unrecorded.h"
#include "serialization/parse_json.h"
#include "serialization/tree.h"
#include "serialization/write_json.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <format>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
import deluge.base.contract;
import deluge.serialization.value;

namespace deluge::project {

namespace {

/// The round trip writes as the firmware whose saves these are: sync values relative to the tick magnitude, a CC 1
/// a CC (not the MPE timbre a save before c1.1.0 meant by it).
constexpr std::string_view kWriter = "c2.0.0";

template <class Map>
std::string first_differing_id(const Map& a, const Map& b) {
	for (const auto& [id, record] : a) {
		const auto* other = [&] {
			if constexpr (std::is_pointer_v<decltype(b.find(id))>) {
				return b.find(id); // a record store: the payload, or nullptr
			}
			else {
				const auto it = b.find(id);
				return it == b.end() ? nullptr : &it->second;
			}
		}();
		if (other == nullptr) {
			return std::format("{} missing after the round trip", id);
		}
		if (!(*other == record)) {
			return std::format("{} differs", id);
		}
	}
	return "an extra record after the round trip";
}

/// What differs between the lanes of @p a and @p b, named by @p part.
std::string lanes_difference(std::string_view part, const std::optional<DocParamSet>& a,
                             const std::optional<DocParamSet>& b) {
	if (a.has_value() != b.has_value()) {
		return std::format("{} {}", part, a ? "dropped" : "added");
	}
	if (!a || *a == *b) {
		return {};
	}
	if (a->first != b->first || a->params.size() != b->params.size()) {
		return std::format("{} reshaped", part);
	}
	for (std::size_t i = 0; i < a->params.size(); ++i) {
		if (!(a->params[i] == b->params[i])) {
			return std::format("{} lane {} (offset {} became {}, {} nodes became {})", part, a->first.value + i,
			                   a->params[i].clip_offset, b->params[i].clip_offset, a->params[i].nodes().size(),
			                   b->params[i].nodes().size());
		}
	}
	return std::format("{} differs", part);
}

/// What differs between two sets: the first part, and in a part of lanes the first lane.
std::string set_difference(const DocParamManager& a, const DocParamManager& b) {
	if (a.plugin != b.plugin) {
		return "plugin";
	}
	for (std::size_t block = 0; block < a.engine_params.size(); ++block) {
		if (std::string d =
		        lanes_difference(std::format("block {}", block), a.engine_params[block], b.engine_params[block]);
		    !d.empty()) {
			return d;
		}
	}
	if (std::string d = lanes_difference("expression", a.expression, b.expression); !d.empty()) {
		return d;
	}
	if (std::string d = lanes_difference("arp", a.arp, b.arp); !d.empty()) {
		return d;
	}
	if (!(a.cables == b.cables)) {
		std::string text = "cables";
		for (const auto* list : {&a.cables, &b.cables}) {
			text += list == &a.cables ? " [" : " became [";
			for (const DocCable& cable : *list) {
				text += std::format(" {:x}/{}", cable.depth.value, cable.polarity);
			}
			text += " ]";
		}
		return text;
	}
	if (!(a.cable_depths == b.cable_depths)) {
		return std::format("cable depths ({} became {})", a.cable_depths.size(), b.cable_depths.size());
	}
	if (!(a.midi_params == b.midi_params)) {
		return std::format("CCs ({} became {})", a.midi_params.size(), b.midi_params.size());
	}
	return "kept entries";
}

/// The name of @p owner in a difference.
std::string owner_name(const OwnerId& owner) {
	return std::format("owner {}:{}", std::to_underlying(owner.kind), owner.id);
}

/// The first backed set that differs between @p a and @p b (@p song's), named by its owner and clip.
std::string differing_backed_set(const SongDocument& song, const BackedParams& a, const BackedParams& b) {
	const auto name = [](const BackedParamKey& key) {
		return std::format("{} clip {}", owner_name(key.owner),
		                   key.clip_id ? std::to_string(*key.clip_id) : std::string{"none"});
	};
	for (const auto& [key, set] : a.by_owner) {
		const DocParamManager* const found = b.by_owner.find(key);
		if (found == nullptr) {
			return name(key) + " missing after the round trip";
		}
		if (!(*found == set)) {
			return name(key) + ": " + set_difference(set, *found);
		}
	}
	for (const auto& [key, set] : b.by_owner) {
		if (!a.by_owner.contains(key)) {
			const auto output = std::ranges::find(song.output_order, key.owner.id, &SongDocument::OutputEntry::id);
			const bool audio = key.owner.kind == OwnerId::Kind::INSTRUMENT && !key.clip_id
			                   && output != song.output_order.end() && output->element == "audioTrack";
			// The document keeps no arranger instances: an audio track whose clips are all instances reads back as one
			// with nothing to play, which starts its own set
			return name(key) + " added in the round trip"
			       + (audio ? std::string{" (the audio track's clipInstances, which the document does not keep)"}
			                : std::string{});
		}
	}
	return "a set";
}

/// The first owner whose baselines differ between @p a and @p b, and what differs.
std::string differing_baselines(const Baselines& a, const Baselines& b) {
	for (const auto [owner, table] : a.by_owner) {
		const DocBaselines none;
		const DocBaselines* other = b.of(owner) != nullptr ? b.of(owner) : &none;
		for (const auto& [id, value] : table.params) {
			const auto found = other->params.find(id);
			if (value != 0 && (found == other->params.end() || found->second != value)) {
				return std::format("{} param {}: {} became {}", owner_name(owner), id.value, value,
				                   found == other->params.end() ? std::string{"none"} : std::to_string(found->second));
			}
		}
		if (!(*other == table)) {
			return owner_name(owner) + " differs";
		}
	}
	return "an owner after the round trip";
}

/// The first record that differs between @p a and @p b.
std::string difference(const SongDocument& a, const SongDocument& b) {
	if (!(a.transport == b.transport)) {
		return "transport";
	}
	if (!(a.groove == b.groove)) {
		return "groove";
	}
	if (!(a.scale == b.scale)) {
		return "scale";
	}
	if (a.mod_knob_mode != b.mod_knob_mode) {
		return "mod_knob_mode";
	}
	if (!(a.reverb == b.reverb)) {
		return "reverb";
	}
	if (!(a.arrangement.sections == b.arrangement.sections)) {
		return "sections";
	}
	if (!(a.arrangement.session_macros == b.arrangement.session_macros)) {
		return "session macros";
	}
	if (!(a.mappings == b.mappings)) {
		return "mappings";
	}
	if (!(a.clip_order == b.clip_order)) {
		return "clip order";
	}
	if (!(a.output_order == b.output_order)) {
		return "output order";
	}
	if (!(a.clips == b.clips)) {
		return "clip " + first_differing_id(a.clips, b.clips);
	}
	if (!(a.audio_clips == b.audio_clips)) {
		return "audio clip " + first_differing_id(a.audio_clips, b.audio_clips);
	}
	if (!(a.master_effects == b.master_effects)) {
		return "master effects";
	}
	for (const auto& [id, output] : a.outputs) {
		if (auto it = b.outputs.find(id); it != b.outputs.end() && !(it->second.effects == output.effects)) {
			return std::format("output {} effects", id);
		}
	}
	if (!(a.outputs == b.outputs)) {
		return "output " + first_differing_id(a.outputs, b.outputs);
	}
	if (!(a.drums == b.drums)) {
		return "drum " + first_differing_id(a.drums, b.drums);
	}
	if (!(a.master_params == b.master_params)) {
		return "song's params";
	}
	if (!(a.clip_params == b.clip_params)) {
		for (const auto& [id, set] : a.clip_params.by_id) {
			const auto* const found = b.clip_params.by_id.find(id);
			if (found != nullptr && !(*found == set)) {
				return std::format("params of clip {}: {}", id, set_difference(set, *found));
			}
		}
		return "params of clip " + first_differing_id(a.clip_params.by_id, b.clip_params.by_id);
	}
	if (!(a.backed_params == b.backed_params)) {
		return "params of " + differing_backed_set(a, a.backed_params, b.backed_params);
	}
	if (!(a.baselines == b.baselines)) {
		return "baselines of " + differing_baselines(a.baselines, b.baselines);
	}
	return "extras";
}

/// Whether @p key is a member a layered save holds param state in.
bool is_param_member(std::string_view key) {
	static constexpr std::array<std::string_view, 6> kSets{"defaultParams", "soundParams", "kitParams",
	                                                       "params",        "midiParams",  "expressionData"};
	if (std::ranges::contains(kSets, key)) {
		return true;
	}
	for (const BaselineHolder holder :
	     {BaselineHolder::Sound, BaselineHolder::Kit, BaselineHolder::AudioTrack, BaselineHolder::Midi}) {
		if (std::ranges::contains(baseline_tags(holder), key)) {
			return true;
		}
	}
	return false;
}

/// Add @p element's param members to @p out, each under @p at and its key, but @p skip.
void collect_members(const serialization::Value& element, const std::string& at, serialization::Value& out,
                     std::string_view skip = {}) {
	if (!element.is_map()) {
		return;
	}
	for (const auto& [key, value] : element.entries()) {
		if (is_param_member(key) && key != skip) {
			out.set(at + "." + key, value);
		}
	}
}

/// Call @p visit with each boxed item of @p list: its place, its element name and its element.
void each_item(const serialization::Value* list, const auto& visit) {
	if (list == nullptr || !list->is_array()) {
		return;
	}
	for (size_t i = 0; i < list->items().size(); ++i) {
		const serialization::Value& item = list->items()[i];
		if (item.is_map() && item.entries().size() == 1) {
			visit(i, item.entries().front().first, item.entries().front().second);
		}
	}
}

/// The first member @p saved and @p written hold differently, or empty when they hold the same.
std::string first_differing_member(const serialization::Value& saved, const serialization::Value& written) {
	for (const auto& [key, value] : saved.entries()) {
		const serialization::Value* other = written.find(key);
		if (other == nullptr) {
			return key + " is not written";
		}
		if (!(*other == value)) {
			return key + " is written as " + serialization::write_json(*other) + ", saved as "
			       + serialization::write_json(value);
		}
	}
	for (const auto& [key, value] : written.entries()) {
		if (saved.find(key) == nullptr) {
			return key + " is written but was not saved";
		}
	}
	return {};
}

/// @p cables in the order a save writes them: each cable, then the cables controlling its depth (classic's
/// encode_cables); a cable it would not write keeps its place after them.
void in_save_order(std::vector<DocCable>& cables) {
	namespace classic = instruments::classic;
	std::vector<classic::CableState> states;
	states.reserve(cables.size());
	for (const DocCable& cable : cables) {
		const std::optional<classic::CableRoute> route = classic::cable_route(cable.depth);
		states.push_back({.source = route ? route->source : classic::PatchSource::None,
		                  .destination = route ? route->destination : plugin::ParamId{},
		                  .polarity = static_cast<classic::Polarity>(cable.polarity),
		                  .amount = nullptr});
	}
	std::vector<DocCable> ordered;
	std::vector<bool> taken(cables.size(), false);
	const auto take = [&](std::size_t record) {
		if (!taken[record]) {
			taken[record] = true;
			ordered.push_back(cables[record]);
		}
	};
	for (const classic::EncodedCable& encoded : classic::encode_cables(states)) {
		if (!encoded.absent) {
			take(encoded.record);
		}
		for (const classic::EncodedCable::Controller& controller : encoded.depth_controllers) {
			take(controller.record);
		}
	}
	for (std::size_t record = 0; record < cables.size(); ++record) {
		take(record);
	}
	cables = std::move(ordered);
}

/// @p set as a save keeps it: its cables and their depth lanes in save order, and an expression set that holds nothing
/// (a save writes no element for it) as none.
void as_saved(DocParamManager& set) {
	in_save_order(set.cables);
	// The depth lanes follow their cables; a lane no cable names keeps its place after them
	const auto place = [&](const DocCableDepth& lane) {
		const auto cable = std::ranges::find(set.cables, lane.depth, &DocCable::depth);
		return std::ranges::distance(set.cables.begin(), cable);
	};
	std::ranges::stable_sort(set.cable_depths, {}, place);
	if (set.expression
	    && std::ranges::none_of(set.expression->params, [](const DocAutoParam& lane) { return held(lane); })) {
		set.expression.reset();
	}
}

/// Whether @p key's set in @p song is an audio track's clipless set holding every param at its start: what a read of
/// none makes for a track with no instances, and what a save leaves out.
bool audio_track_at_starts(const SongDocument& song, const BackedParamKey& key, const DocParamManager& set) {
	if (key.owner.kind != OwnerId::Kind::INSTRUMENT || key.clip_id) {
		return false;
	}
	const auto output = std::ranges::find(song.output_order, key.owner.id, &SongDocument::OutputEntry::id);
	if (output == song.output_order.end() || output->element != "audioTrack") {
		return false;
	}
	static const CodecPlugins plugins = test::test_plugins();
	static const DocParamManager starts =
	    new_store(ParamRead{.naming = plugin::naming_for(plugins.namings, plugin::kGlobalEffectable),
		                    .arp = std::nullopt,
		                    .up_to = kMaxSequenceLength,
		                    .plugins = &plugins});
	return set == starts;
}

/// @p song as a save keeps it (as_saved of each set): what the firmware's own save of a file it did not write leaves
/// out, which no write of the document can keep. The document keeps no arranger instances, so an audio track whose
/// clips are all instances reads back as one with nothing to play, with a clipless set at its starts; a save leaves
/// that set out, so it counts as none.
SongDocument as_saved(SongDocument song) {
	std::vector<BackedParamKey> backed;
	for (const auto& [key, set] : song.backed_params.by_owner) {
		backed.push_back(key);
	}
	for (const BackedParamKey& key : backed) {
		if (audio_track_at_starts(song, key, *song.backed_params.by_owner.find(key))) {
			song.backed_params.by_owner.erase(key, deluge::project::kUnrecorded);
		}
		else {
			as_saved(*song.backed_params.by_owner.writable(key, deluge::project::kUnrecorded));
		}
	}
	std::vector<uint32_t> clips;
	for (const auto& [id, set] : song.clip_params.by_id) {
		clips.push_back(id);
	}
	for (const uint32_t id : clips) {
		as_saved(*song.clip_params.writable(id, deluge::project::kUnrecorded));
	}
	return song;
}

} // namespace

serialization::Value param_members(const serialization::Value& root) {
	serialization::Value out = serialization::Value::make_map();
	const serialization::Value* song = root.is_map() ? root.find("song") : nullptr;
	if (song == nullptr || !song->is_map()) {
		return out;
	}
	for (const std::string_view key : {"paramLayers", "songParams"}) {
		if (const serialization::Value* member = song->find(key)) {
			out.set(std::string{key}, *member);
		}
	}
	each_item(song->find("instruments"), [&](size_t i, const std::string& kind, const serialization::Value& output) {
		const std::string at = std::format("instruments[{}].{}", i, kind);
		collect_members(output, at, out);
		each_item(output.find("soundSources"),
		          [&](size_t d, const std::string& drum_kind, const serialization::Value& drum) {
			          collect_members(drum, std::format("{}.soundSources[{}].{}", at, d, drum_kind), out);
		          });
	});
	for (const std::string_view list : {"sessionClips", "arrangementOnlyTracks"}) {
		each_item(song->find(list), [&](size_t i, const std::string& kind, const serialization::Value& clip) {
			const std::string at = std::format("{}[{}].{}", list, i, kind);
			collect_members(clip, at, out);
			each_item(clip.find("noteRows"),
			          [&](size_t r, const std::string& row_kind, const serialization::Value& row) {
				          // A melodic row (one with a y) keeps its MPE expression in its own set, which the document
				          // does not hold
				          collect_members(row, std::format("{}.noteRows[{}].{}", at, r, row_kind), out,
						                  row.is_map() && row.find("y") != nullptr ? "expressionData" : "");
			          });
		});
	}
	return out;
}

std::expected<void, std::string> check_equality(std::string_view songText, bool isJson, const EqualityFaults& faults) {
	auto parsed = deluge::test::tree_of(songText, isJson);
	if (!parsed) {
		return std::unexpected("does not parse");
	}
	auto a = decode_song(*parsed, isJson ? SongSource::NextJson : SongSource::MainXml,
	                     deluge::project::test::test_plugins());
	if (!a) {
		return std::unexpected("has no song");
	}
	// A violation here is the probe's own finding (E466: an element the encode built holds a key twice), reported as
	// the encode's failure.
	std::optional<serialization::Value> encoded;
	try {
		const deluge::contract::ExpectViolation scope;
		encoded.emplace(encode_song(*a, kWriter, deluge::project::test::test_plugins()));
	} catch (const deluge::contract::Violation& violation) {
		return std::unexpected("its encode violated " + violation.text);
	}
	if (faults.on_encoded) {
		faults.on_encoded(*encoded);
	}
	const std::string written = serialization::write_json(*encoded);
	auto reparsed = serialization::parse_json(written);
	if (!reparsed) {
		return std::unexpected("its JSON does not parse");
	}
	if (const serialization::Value* song = parsed->find("song");
	    song != nullptr && song->find("paramLayers") != nullptr) {
		// A layered save is the firmware's: its encode writes the param state as the save holds it
		if (const std::string differs = first_differing_member(param_members(*parsed), param_members(*reparsed));
		    !differs.empty()) {
			return std::unexpected("its param member " + differs);
		}
	}
	auto b = decode_song(*reparsed, SongSource::NextJson, deluge::project::test::test_plugins());
	if (!b) {
		return std::unexpected("its JSON has no song");
	}
	if (faults.on_decoded) {
		faults.on_decoded(*b);
	}
	if (const SongDocument kept = as_saved(*a), back = as_saved(*b); !(back == kept)) {
		return std::unexpected("the " + difference(kept, back) + " changed in the JSON round trip");
	}
	if (serialization::write_json(encode_song(*b, kWriter, deluge::project::test::test_plugins()))
	    != serialization::write_json(encode_song(*a, kWriter, deluge::project::test::test_plugins()))) {
		return std::unexpected("a second write differs");
	}
	return {};
}

std::expected<void, std::string> compare_songs(std::string_view a, bool aIsJson, std::string_view b, bool bIsJson) {
	auto parsedA = deluge::test::tree_of(a, aIsJson);
	auto parsedB = deluge::test::tree_of(b, bIsJson);
	if (!parsedA || !parsedB) {
		return std::unexpected(!parsedA ? "the first does not parse" : "the second does not parse");
	}
	auto songA = decode_song(*parsedA, aIsJson ? SongSource::NextJson : SongSource::MainXml,
	                         deluge::project::test::test_plugins());
	auto songB = decode_song(*parsedB, bIsJson ? SongSource::NextJson : SongSource::MainXml,
	                         deluge::project::test::test_plugins());
	if (!songA || !songB) {
		return std::unexpected(!songA ? "the first has no song" : "the second has no song");
	}
	if (!(*songA == *songB)) {
		return std::unexpected("the " + difference(*songA, *songB) + " differs");
	}
	return {};
}

std::expected<void, std::string> compare_trees(std::string_view a, bool aIsJson, std::string_view b, bool bIsJson) {
	auto treeA = deluge::test::tree_of(a, aIsJson);
	auto treeB = deluge::test::tree_of(b, bIsJson);
	if (!treeA || !treeB) {
		return std::unexpected(!treeA ? "the first does not parse" : "the second does not parse");
	}
	if (std::string d = serialization::first_difference(*treeA, *treeB); !d.empty()) {
		return std::unexpected("they differ at " + d);
	}
	return {};
}

} // namespace deluge::project
