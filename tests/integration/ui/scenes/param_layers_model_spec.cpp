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
/// @brief The model's three layers from a loaded song: each owner's baseline, taken from its clipless set or else its
/// first clip, and each clip's values as offsets from it; a kit row and an audio clip resolve against their own
/// owners; a deleted last clip's values stay in the clipless set; what plays is what the file says; a baseline change
/// publishes no lane again; and a save writes each track's baselines and each held lane's offset, which a load reads
/// back as they were.

#include "definitions_cxx.hpp"
#include "host/chains/params.h"
#include "integration/scenarios/drivers/driver.h"
#include "integration/scenarios/drivers/tree_load.h"
#include "model/baselines.h"
#include "model/edits/edit.h"
#include "model/edits/reset_param_values.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "modulation/params/structure_follow.h"
#include "modulation/patch/patch_cable_set.h"
#include "plugin/types/param.h"
#include "processing/audio_output.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/automation_codec.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "serialization/release_version.h"
#include "storage/document_format.h"
#include "storage/storage_manager.h"

#include "support/song_fixture.h"
#include "support/song_load.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "cppspec.hpp"

import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;
import deluge.serialization.value;

namespace spec = deluge::ui::scenes::spec;
namespace project = deluge::project;
namespace ip = deluge::instruments::classic::params;
namespace params = deluge::modulation::params;

namespace {

constexpr int32_t kLength = 1536;

/// @brief A song of one synth "LYR" with a session clip per entry of @p clips (each its `soundParams` attributes), and,
/// when @p clipless is given, the synth's own `defaultParams` (its clipless set); a second synth "OTHER" with one clip
/// keeps a clip in the song when the first's are removed.
std::string song_xml(std::string_view clipless, const std::vector<std::string>& clips) {
	std::string xml = R"(<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0-alpha" timePerTimerTick="229" timerTickFraction="-1342177280" inputTickMagnitude="2">
	<instruments>
		<sound presetName="LYR" presetFolder="SYNTHS" polyphonic="poly" voicePriority="1" mode="subtractive" lpfMode="24dB" modFXType="none">
			<osc1 type="saw" transpose="0" cents="0" retrigPhase="-1" />
			<osc2 type="square" transpose="0" cents="0" retrigPhase="-1" />
)";
	if (!clipless.empty()) {
		xml += "\t\t\t<defaultParams " + std::string{clipless} + " />\n";
	}
	xml += R"(		</sound>
		<sound presetName="OTHER" presetFolder="SYNTHS" polyphonic="poly" voicePriority="1" mode="subtractive" lpfMode="24dB" modFXType="none">
			<osc1 type="saw" transpose="0" cents="0" retrigPhase="-1" />
			<osc2 type="square" transpose="0" cents="0" retrigPhase="-1" />
		</sound>
	</instruments>
	<sessionClips>
)";
	for (const std::string& params : clips) {
		// An entry with child elements carries them after its attributes' closing '>'
		const bool children = params.find('>') != std::string::npos;
		xml +=
		    R"(		<instrumentClip instrumentPresetName="LYR" instrumentPresetFolder="SYNTHS" length="1536" section="0">
			<soundParams )"
		    + params + (children ? "</soundParams>" : " />") + R"(
		</instrumentClip>
)";
	}
	xml +=
	    R"(		<instrumentClip instrumentPresetName="OTHER" instrumentPresetFolder="SYNTHS" length="1536" section="0">
			<soundParams />
		</instrumentClip>
	</sessionClips>
</song>
)";
	return xml;
}

std::string lpf(std::string_view frequency) {
	return R"(lpfFrequency=")" + std::string{frequency} + R"(")";
}

/// @brief A clip's `soundParams` attributes @p attributes, with LFO 1 patched to the filter frequency at @p amount.
std::string with_lfo_cable(std::string_view attributes, std::string_view amount) {
	return std::string{attributes}
	       + R"(><patchCables><patchCable><source>lfo1</source><destination>lpfFrequency</destination><amount>)"
	       + std::string{amount} + "</amount></patchCable></patchCables>";
}

/// The loaded song's synth "LYR", its clips in session order, and its owner.
struct Loaded {
	Song* song = nullptr;
	SoundInstrument* synth = nullptr;
	std::vector<Clip*> clips;
	project::OwnerId owner{};
};

/// @p song's parts as Loaded names them.
Loaded loaded_of(Song* song) {
	Loaded out;
	out.song = song;
	if (out.song == nullptr) {
		return out;
	}
	out.synth = spec::first_synth(*out.song);
	for (Clip* clip : out.song->live.clips.session_clips) {
		if (clip->output == out.synth) {
			out.clips.push_back(clip);
		}
	}
	if (out.synth != nullptr && out.synth->id()) {
		out.owner = project::OwnerId::instrument(*out.synth->id());
	}
	return out;
}

Loaded load(std::string_view clipless, const std::vector<std::string>& clips) {
	return loaded_of(spec::load_song(song_xml(clipless, clips)));
}

/// @p song as a save writes it (our JSON).
std::string saved(Song& song) {
	static std::array<char, 1 << 20> buffer{};
	const long length = deluge::scenarios::driver::saveSongCapture(song, buffer.data(), buffer.size());
	return length > 0 ? std::string{buffer.data(), static_cast<std::size_t>(length)} : std::string{};
}

/// @p song as a save wrote it before layers: the song's own writer, with no layers asked for.
std::string saved_before_layers(Song& song) {
	static std::array<char, 1 << 20> buffer{};
	FileWriter& writer = fileWriterFor(deluge::storage::DocumentFormat::JSON);
	writer.setMemoryBased();
	{
		Serializer& out = serializerFor(deluge::storage::DocumentFormat::JSON);
		ActiveWriterScope scope(out);
		song.writeToFile(out);
	}
	const int32_t length = writer.bytesWritten();
	std::string text{writer.getBufferPtr(), static_cast<std::size_t>(std::max<int32_t>(length, 0))};
	writer.clearMemoryBased();
	return text;
}

/// @p json loaded as a song file of our JSON.
Loaded load_json(std::string_view json) {
	return loaded_of(spec::load_song(json, deluge::storage::DocumentFormat::JSON));
}

/// Every map named @p key in @p value, in document order.
void maps_named(const deluge::serialization::Value& value, std::string_view key,
                std::vector<const deluge::serialization::Value*>& out) {
	if (value.is_map()) {
		for (const auto& [name, member] : value.entries()) {
			if (name == key && member.is_map()) {
				out.push_back(&member);
			}
			maps_named(member, key, out);
		}
	}
	else if (value.is_array()) {
		for (const deluge::serialization::Value& item : value.items()) {
			maps_named(item, key, out);
		}
	}
}

/// The clips' `soundParams` maps of the saved @p json, in session order.
std::vector<const deluge::serialization::Value*> clip_params_of(const deluge::serialization::Value& tree) {
	std::vector<const deluge::serialization::Value*> out;
	maps_named(tree, "soundParams", out);
	return out;
}

/// A lane's nodes as (position, interpolated, offset), to compare two loads.
std::vector<std::tuple<int32_t, bool, int64_t>> nodes_of(const project::DocAutoParam& lane) {
	std::vector<std::tuple<int32_t, bool, int64_t>> out;
	for (const project::RelativeParamNode& node : lane.nodes()) {
		out.emplace_back(node.pos, node.interpolated(), node.offset());
	}
	return out;
}

/// The depth id of the cable from LFO 1 to the filter frequency.
deluge::plugin::ParamId lfo_depth_id() {
	return deluge::bridge::cable_depth(PatchSource::LfoGlobal1,
	                                   deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_FREQ));
}

/// The LFO cable's depth lane in @p clip's store, or null where it holds none.
const project::DocAutoParam* lfo_lane(const Loaded& loaded, const Clip* clip) {
	const project::DocParamManager* store = loaded.song->project.backed_params.find(loaded.owner, clip->id());
	return store != nullptr ? store->findEngineParam(lfo_depth_id()) : nullptr;
}

/// The model's lane of the synth's filter frequency in @p clip's store, or its clipless set's when @p clip is null.
const project::DocAutoParam* lpf_lane(const Loaded& loaded, const Clip* clip) {
	const std::optional<uint32_t> clip_id = clip != nullptr ? std::optional{clip->id()} : std::nullopt;
	const project::DocParamManager* store = loaded.song->project.backed_params.find(loaded.owner, clip_id);
	return store != nullptr ? store->findEngineParam(ip::kLpfFrequency) : nullptr;
}

/// What the players show of @p clip's filter frequency (its value, where the lane has no nodes).
int32_t played_at(Clip* clip, int32_t pos) {
	ParamSet& set = *clip->paramManager.getPatchedParamSet();
	set.notePositioned(pos, kLength, false);
	return deluge::players::shownValue(set, params::LOCAL_LPF_FREQ);
}

/// The value @p clip's filter frequency lane plays at @p pos: its played lane, over the baseline it is played with.
int32_t lane_at(Clip* clip, int32_t pos) {
	ParamSet& set = *clip->paramManager.getPatchedParamSet();
	return project::getValueAtPos(set.playedLane(params::LOCAL_LPF_FREQ), static_cast<uint32_t>(pos), kLength, false);
}

/// Ramps in a file's automation text: a base, then each node's value and position (the top bit: interpolated).
constexpr std::string_view kRampA = "0x"
                                    "20000000"
                                    "10000000"
                                    "80000000"
                                    "60000000"
                                    "80000180";
constexpr std::string_view kRampB = "0x"
                                    "30000000"
                                    "40000000"
                                    "80000000"
                                    "20000000"
                                    "000002A0";

/// A song of one MIDI track on channel 2, saved by @p firmware, whose clip's `midiParams` holds @p params.
std::string midi_song_xml(std::string_view firmware, std::string_view params) {
	return std::string{R"(<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion=")"}
	       + std::string{firmware}
	       + R"(" earliestCompatibleFirmware="4.1.0-alpha" timePerTimerTick="229" inputTickMagnitude="2">
	<instruments><midi channel="2" presetName="M" /></instruments>
	<sessionClips>
		<instrumentClip midiChannel="2" length="1536" section="0"><midiParams>)"
	       + std::string{params} + R"(</midiParams></instrumentClip>
	</sessionClips>
</song>
)";
}

/// A song of one kit "K" whose one sound drum (id 5) has a row of length @p row_length in a clip, the row's
/// `soundParams` attributes @p row_params.
std::string kit_song_xml(std::string_view row_length, std::string_view row_params) {
	return std::string{R"(<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0-alpha" timePerTimerTick="229" inputTickMagnitude="2">
	<instruments>
		<kit presetName="K" presetFolder="KITS"><soundSources>
			<sound name="S" id="5" mode="subtractive"><osc1 type="saw" /><osc2 type="square" /></sound>
		</soundSources></kit>
	</instruments>
	<sessionClips>
		<instrumentClip instrumentPresetName="K" instrumentPresetFolder="KITS" length="1536" section="0"><kitParams />
			<noteRows><noteRow drumId="5" length=")"}
	       + std::string{row_length} + R"("><soundParams )" + std::string{row_params} + R"( /></noteRow></noteRows>
		</instrumentClip>
	</sessionClips>
</song>
)";
}

/// The first clip of @p song's first output of @p type.
Clip* first_clip_of(Song& song, OutputType type) {
	for (Clip* clip : song.live.clips.session_clips) {
		if (clip->output != nullptr && clip->output->type == type) {
			return clip;
		}
	}
	return nullptr;
}

} // namespace

// clang-format off
describe param_layers_model("the model's three layers from a loaded song", ${
	it("takes a synth's baselines from its clipless set and makes each clip an offset", _ {
		const Loaded loaded = load(lpf("0x000000C8"), {lpf("0x00000064"), lpf("0x0000012C")});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		expect(loaded.song->project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(200);
		expect(lpf_lane(loaded, loaded.clips[0])->clip_offset).to_equal(int64_t{-100});
		expect(lpf_lane(loaded, loaded.clips[1])->clip_offset).to_equal(int64_t{100});
		expect(lpf_lane(loaded, nullptr)->clip_offset).to_equal(int64_t{0});
		expect(played_at(loaded.clips[0], 0)).to_equal(100);
		expect(played_at(loaded.clips[1], 0)).to_equal(300);
	});

	it("takes them from the first clip when the track has no clipless set", _ {
		const Loaded loaded = load("", {lpf("0x00000064"), lpf("0x0000012C")});
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		expect(loaded.song->project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(100);
		expect(lpf_lane(loaded, loaded.clips[0])->clip_offset).to_equal(int64_t{0});
		expect(lpf_lane(loaded, loaded.clips[1])->clip_offset).to_equal(int64_t{200});
		expect(played_at(loaded.clips[1], 0)).to_equal(300);
	});

	it("resolves a kit row and an audio clip against their own owners", _ {
		spec::SongFixture kit = spec::make_kit_song();
		auto* drum = spec::add_drum<SoundDrum>(kit);
		deluge::bridge::refresh_topology(*kit.song);
		const project::OwnerId drum_owner = project::OwnerId::drum(*drum->id());
		const project::OwnerId kit_owner = project::OwnerId::instrument(*kit.instrument->id());
		const project::OwnerKey row{.owner = drum_owner, .clip_id = kit.clip->id()};
		expect(project::baseline_owner_of(kit.song->project, row)).to_equal(std::optional{drum_owner});
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			(*kit.song->project.baselines.by_owner.write(kit_owner, deluge::edits::sink<deluge::project::BaselineRecords>(kit.song->project))).params[ip::kLpfFrequency] = 111;
			(*kit.song->project.baselines.by_owner.write(drum_owner, deluge::edits::sink<deluge::project::BaselineRecords>(kit.song->project))).params[ip::kLpfFrequency] = 222;
		}
		const project::ParamAddress row_lpf{.owner = drum_owner,
		                                    .space = project::ParamSpace::ENGINE,
		                                    .id = ip::kLpfFrequency,
		                                    .clip_id = kit.clip->id()};
		expect(project::baseline_for(kit.song->project, row_lpf)).to_equal(222);

		spec::AudioSongFixture audio = spec::make_audio_clip_song();
		deluge::bridge::refresh_topology(*audio.song);
		const project::OwnerId track = project::OwnerId::instrument(*audio.output->id());
		const project::OwnerKey clip_key{.owner = project::OwnerId::clip(audio.clip->id()), .clip_id = std::nullopt};
		expect(project::baseline_owner_of(audio.song->project, clip_key)).to_equal(std::optional{track});
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			(*audio.song->project.baselines.by_owner.write(track, deluge::edits::sink<deluge::project::BaselineRecords>(audio.song->project))).params[ip::kLpfFrequency] = 333;
		}
		const project::ParamAddress clip_lpf{.owner = project::OwnerId::clip(audio.clip->id()),
		                                     .space = project::ParamSpace::ENGINE,
		                                     .id = ip::kLpfFrequency,
		                                     .clip_id = std::nullopt};
		expect(project::baseline_for(audio.song->project, clip_lpf)).to_equal(333);
	});

	it("plays a kit row and an audio clip over their own owners' baselines", _ {
		spec::SongFixture kit = spec::make_kit_song();
		auto* drum = spec::add_drum<SoundDrum>(kit);
		deluge::bridge::refresh_topology(*kit.song);
		Song* const previous = currentSong;
		spec::make_current(kit.song);
		const project::OwnerId drum_owner = project::OwnerId::drum(*drum->id());
		const project::OwnerId kit_owner = project::OwnerId::instrument(*kit.instrument->id());
		NoteRow* row = kit.clip->getNoteRowForDrum(drum);
		expect(row).not_().to_be_null();
		if (row == nullptr) {
			spec::make_current(previous);
			return;
		}
		const ParamCollection& row_set = *row->paramManager.getPatchedParamSet();
		// A drum's filter starts open, at the top: lowered first, so a move up shows
		const int32_t drum_low = kit.song->project.baselines.param(drum_owner, ip::kLpfFrequency) - (1 << 24);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::set_baseline(*kit.song, drum_owner, ip::kLpfFrequency, drum_low);
		}
		deluge::modulation::publishDirtyLanes(true);
		const int32_t row_before = deluge::players::shownValue(row_set, params::LOCAL_LPF_FREQ);
		// The kit's own baseline is not the row's: moving it leaves the row where it was
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::set_baseline(*kit.song, kit_owner, ip::kLpfFrequency,
			                            kit.song->project.baselines.param(kit_owner, ip::kLpfFrequency) + 5000);
		}
		deluge::modulation::publishDirtyLanes(true);
		expect(deluge::players::shownValue(row_set, params::LOCAL_LPF_FREQ)).to_equal(row_before);
		// The drum's is: the row moves with it
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::set_baseline(*kit.song, drum_owner, ip::kLpfFrequency, drum_low + 1000);
		}
		deluge::modulation::publishDirtyLanes(true);
		expect(deluge::players::shownValue(row_set, params::LOCAL_LPF_FREQ)).to_equal(row_before + 1000);
		spec::make_current(previous);

		spec::AudioSongFixture audio = spec::make_audio_clip_song();
		deluge::bridge::refresh_topology(*audio.song);
		spec::make_current(audio.song);
		const project::OwnerId track = project::OwnerId::instrument(*audio.output->id());
		const ParamCollection& clip_set = *audio.clip->paramManager.getUnpatchedParamSet();
		const deluge::plugin::ParamId track_lpf = deluge::host::chains::param::kLpfFrequency;
		const int32_t track_low = audio.song->project.baselines.param(track, track_lpf) - (1 << 24);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::set_baseline(*audio.song, track, track_lpf, track_low);
		}
		deluge::modulation::publishDirtyLanes(true);
		const int32_t clip_before = deluge::players::shownValue(clip_set, params::UNPATCHED_LPF_FREQ);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::set_baseline(*audio.song, track, track_lpf, track_low + 3000);
		}
		deluge::modulation::publishDirtyLanes(true);
		expect(deluge::players::shownValue(clip_set, params::UNPATCHED_LPF_FREQ)).to_equal(clip_before + 3000);
		spec::make_current(previous);
	});

	it("resets one clip's values to its track's baselines, not the track's other clips", _ {
		const Loaded loaded = load(lpf("0x000000C8"), {lpf("0x00000064"), lpf("0x0000012C")});
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		deluge::edits::Context ctx{*loaded.song, loaded.song->project};
		const project::OwnerKey first{.owner = loaded.owner, .clip_id = loaded.clips[0]->id()};
		expect(deluge::edits::reset_param_values(ctx, first)).to_equal(Error::NONE);
		expect(lpf_lane(loaded, loaded.clips[0])->clip_offset).to_equal(int64_t{0});
		expect(lpf_lane(loaded, loaded.clips[1])->clip_offset).to_equal(int64_t{100});
	});

	it("moves every clip with its owner's baselines, keeping offsets, and patches a route each lacks", _ {
		const Loaded loaded = load(lpf("0x000000C8"), {lpf("0x0000012C"), lpf("0x00000190")});
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		Song* const previous = currentSong;
		spec::make_current(loaded.song);
		std::vector<int64_t> offsets;
		std::vector<int64_t> values;
		const int32_t baseline = loaded.song->project.baselines.param(loaded.owner, ip::kLpfFrequency);
		for (Clip* clip : loaded.clips) {
			offsets.push_back(lpf_lane(loaded, clip)->clip_offset);
			values.push_back(project::clip_value(baseline, *lpf_lane(loaded, clip)));
		}
		// Only the playing clip's value reaches the engine at once; the others resolve when they next play
		Clip* const active = loaded.synth->getActiveClip();
		deluge::modulation::publishDirtyLanes(true);
		const int32_t played = active != nullptr ? lane_at(active, 0) : 0;
		const deluge::plugin::ParamId route =
		    deluge::bridge::cable_depth(PatchSource::Envelope1, deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_RESONANCE));
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::set_baseline(*loaded.song, loaded.owner, ip::kLpfFrequency, baseline + 0x1000);
			deluge::model::set_route_baseline(*loaded.song, loaded.owner, route,
			                                  project::RouteBaseline{.amount = 0x08000000, .polarity = 1});
		}
		deluge::modulation::followPendingStructure(*loaded.song).finish();
		deluge::modulation::publishDirtyLanes(true);
		for (std::size_t c = 0; c < loaded.clips.size(); c++) {
			Clip& clip = *loaded.clips[c];
			expect(lpf_lane(loaded, &clip)->clip_offset).to_equal(offsets[c]);
			expect(project::clip_value(baseline + 0x1000, *lpf_lane(loaded, &clip))).to_equal(values[c] + 0x1000);
			expect(clip.paramManager.getPatchCableSet()->getPatchCableIndex(
			           PatchSource::Envelope1, deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_RESONANCE)))
			    .not_().to_equal(uint8_t{255});
		}
		expect(active).not_().to_be_null();
		if (active != nullptr) {
			expect(lane_at(active, 0)).to_equal(played + 0x1000);
		}
		spec::make_current(previous);
	});

	it("keeps a deleted last clip's values in the clipless set", _ {
		const Loaded loaded = load(lpf("0x000000C8"), {lpf("0x0000012C")});
		if (loaded.clips.size() != 1) {
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			return;
		}
		Song* const previous = currentSong;
		spec::make_current(loaded.song);
		// A session delete of a track's last clip takes the track with it; where the track stays (its clip in the
		// arrangement), the clip's lanes become its clipless set
		deluge::bridge::clip_destroyed(*loaded.song, *loaded.clips[0]);
		const project::DocAutoParam* clipless = lpf_lane(loaded, nullptr);
		expect(clipless).not_().to_be_null();
		if (clipless != nullptr) {
			expect(loaded.song->project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(200);
			expect(project::clip_value(200, *clipless)).to_equal(int64_t{300});
		}
		spec::make_current(previous);
	});

	it("plays every corpus-shaped lane as before", _ {
		const Loaded loaded = load(lpf("0x08000000"), {lpf(kRampA), lpf(kRampB)});
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		const std::array<std::string_view, 2> files{kRampA, kRampB};
		for (std::size_t c = 0; c < files.size(); c++) {
			const project::DocAutoParam file = project::decode_automation(files[c], kLength).value();
			for (int32_t step = 0; step < 16; step++) {
				const int32_t pos = step * kLength / 16;
				expect(lane_at(loaded.clips[c], pos))
				    .to_equal(project::getValueAtPos(project::LaneFrame{}, file, static_cast<uint32_t>(pos), kLength));
			}
		}
	});

	it("republishes no lane when an owner's baseline changes", _ {
		const Loaded loaded = load(lpf("0x08000000"), {lpf(kRampA)});
		if (loaded.clips.size() != 1) {
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			return;
		}
		Song* const previous = currentSong;
		spec::make_current(loaded.song);
		ParamCollection& set = *loaded.clips[0]->paramManager.getPatchedParamSet();
		deluge::modulation::publishDirtyLanes(true);
		const deluge::modulation::LaneSnapshot* before = set.published();
		const deluge::modulation::PublishedLane* lane = before != nullptr ? before->find(params::LOCAL_LPF_FREQ) : nullptr;
		expect(lane).not_().to_be_null();
		const int32_t played = lane_at(loaded.clips[0], 0);
		const uint32_t built = deluge::modulation::publishedLaneCopies();

		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::set_baseline(*loaded.song, loaded.owner, ip::kLpfFrequency,
			                            loaded.song->project.baselines.param(loaded.owner, ip::kLpfFrequency) + 4096);
		}
		deluge::modulation::publishDirtyLanes(true);

		const deluge::modulation::LaneSnapshot* after = set.published();
		expect(after).not_().to_be_null();
		if (after != nullptr) {
			expect(after->find(params::LOCAL_LPF_FREQ)).to_equal(lane);
		}
		expect(deluge::modulation::publishedLaneCopies()).to_equal(built);
		expect(lane_at(loaded.clips[0], 0)).to_equal(played + 4096);
		spec::make_current(previous);
	});

	it("saves a track's baselines and each held lane's offset, and reads them back equal", _ {
		const Loaded first = load(lpf("0x000000C8"), {with_lfo_cable(lpf("0x00000064"), "0x10000000"),
		                                              with_lfo_cable(lpf(kRampA), "0x20000000")});
		if (first.clips.size() != 2) {
			expect(first.clips.size()).to_equal(std::size_t{2});
			return;
		}
		const std::string json = saved(*first.song);
		const Loaded again = load_json(json);
		if (again.clips.size() != 2) {
			expect(again.clips.size()).to_equal(std::size_t{2});
			return;
		}
		const project::DocBaselines* found = first.song->project.baselines.of(first.owner);
		expect(found).not_().to_be_null();
		if (found == nullptr) {
			return;
		}
		const project::DocBaselines before = *found;
		// A baseline of 0 is no entry; every param reads the baseline it had
		for (const auto& [id, value] : before.params) {
			expect(again.song->project.baselines.param(again.owner, id)).to_equal(value);
		}
		expect(again.song->project.baselines.param(again.owner, ip::kLpfFrequency)).to_equal(200);
		expect(again.song->project.baselines.route(again.owner, lfo_depth_id()).amount)
		    .to_equal(first.song->project.baselines.route(first.owner, lfo_depth_id()).amount);
		for (std::size_t c = 0; c < 2; c++) {
			const project::DocAutoParam* was = lpf_lane(first, first.clips[c]);
			const project::DocAutoParam* is = lpf_lane(again, again.clips[c]);
			expect(is).not_().to_be_null();
			if (was == nullptr || is == nullptr) {
				continue;
			}
			expect(is->clip_offset).to_equal(was->clip_offset);
			expect(nodes_of(*is)).to_equal(nodes_of(*was));
			const project::DocAutoParam* depth_was = lfo_lane(first, first.clips[c]);
			const project::DocAutoParam* depth_is = lfo_lane(again, again.clips[c]);
			expect(depth_is != nullptr ? depth_is->clip_offset : 0)
			    .to_equal(depth_was != nullptr ? depth_was->clip_offset : 0);
			for (int32_t step = 0; step < 16; step++) {
				expect(lane_at(again.clips[c], step * kLength / 16)).to_equal(lane_at(first.clips[c], step * kLength / 16));
			}
		}
		expect(json.find("presetPatchedParams")).not_().to_equal(std::string::npos);
	});

	it("saves and reads back the baseline of a cable whose depth another cable controls", _ {
		const std::string clip =
		    lpf("0x00000064")
		    + R"(><patchCables><patchCable source="lfo1" destination="lpfFrequency" amount="0x20000000">)"
		      R"(<depthControlledBy><patchCable source="velocity" amount="0x10000000" polarity="unipolar" />)"
		      R"(</depthControlledBy></patchCable></patchCables>)";
		const Loaded first = load("", {clip});
		if (first.clips.size() != 1) {
			expect(first.clips.size()).to_equal(std::size_t{1});
			return;
		}
		const project::DocBaselines* found = first.song->project.baselines.of(first.owner);
		expect(found).not_().to_be_null();
		if (found == nullptr) {
			return;
		}
		const project::DocBaselines before = *found;
		expect(before.routes.size()).to_equal(std::size_t{2});
		const Loaded again = load_json(saved(*first.song));
		if (again.clips.size() != 1) {
			expect(again.clips.size()).to_equal(std::size_t{1});
			return;
		}
		for (const auto& [depth, route] : before.routes) {
			expect(again.song->project.baselines.route(again.owner, depth).amount).to_equal(route.amount);
			expect(again.song->project.baselines.route(again.owner, depth).polarity).to_equal(route.polarity);
		}
	});

	it("saves and reads back the baseline of a cable to no param", _ {
		// A cable whose destination is "none" plays nothing, but the song keeps it and its amount
		const std::string clip =
		    lpf("0x00000064")
		    + R"(><patchCables><patchCable source="envelope2" destination="none" amount="0x39999984" />)"
		      R"(</patchCables>)";
		const Loaded first = load("", {clip});
		if (first.clips.size() != 1) {
			expect(first.clips.size()).to_equal(std::size_t{1});
			return;
		}
		const project::DocBaselines* found = first.song->project.baselines.of(first.owner);
		expect(found).not_().to_be_null();
		if (found == nullptr) {
			return;
		}
		const project::DocBaselines before = *found;
		expect(before.routes.size()).to_equal(std::size_t{1});
		const Loaded again = load_json(saved(*first.song));
		if (again.clips.size() != 1) {
			expect(again.clips.size()).to_equal(std::size_t{1});
			return;
		}
		for (const auto& [depth, route] : before.routes) {
			expect(route.amount).to_equal(0x39999984);
			expect(again.song->project.baselines.route(again.owner, depth).amount).to_equal(route.amount);
		}
	});

	it("saves a clipless audio track's params the same way again after reading them back", _ {
		// A track with no clip holds its params in its own set; a param at its default other than the set's init value
		// (the LPF morph off) is a baseline with no offset, and a second save must not turn the default into one
		constexpr std::string_view kAudioTrackNoClips =
		    R"(<?xml version="1.0" encoding="UTF-8"?>)"
		    R"(<song firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0-alpha" timePerTimerTick="229")"
		    R"( timerTickFraction="-1342177280" inputTickMagnitude="2"><instruments><audioTrack name="AUDA">)"
		    R"(<defaultParams volume="0x30000000" lpfMorph="0x80000000" lpfFrequency="0x7FFFFFFF")"
		    R"( reverbAmount="0x80000000" modFXRate="0xE0000000" /></audioTrack></instruments>)"
		    R"(<sessionClips></sessionClips></song>)";
		Song* first = spec::load_song(kAudioTrackNoClips);
		if (first == nullptr) {
			expect(std::string{"no song"}).to_equal(std::string{"a song"});
			return;
		}
		const std::string once = saved(*first);
		Song* again = spec::load_song(once, deluge::storage::DocumentFormat::JSON);
		if (again == nullptr) {
			expect(std::string{"no song"}).to_equal(std::string{"a song"});
			return;
		}
		// The tracks alone: a song's view scroll moves on a load, which is not the param layers'
		const auto instruments = [](const std::string& json) {
			const std::size_t from = json.find("\"instruments\"");
			return from == std::string::npos ? std::string{} : json.substr(from, json.find("\"sessionClips\"") - from);
		};
		expect(instruments(once)).to_contain(std::string{"lpfMorph"});
		expect(instruments(saved(*again))).to_equal(instruments(once));
	});

	it("names this build as the earliest firmware that reads a layered save, so an older one refuses it", _ {
		const Loaded loaded = load("", {lpf("0x000000C8")});
		// The value a save gives earliestCompatibleFirmware: the quoted string after its key
		const auto earliest = [](const std::string& json) {
			const std::size_t key = json.find("\"earliestCompatibleFirmware\"");
			const std::size_t open = json.find('"', json.find(':', key) + 1);
			return key == std::string::npos ? std::string{}
			                                : json.substr(open + 1, json.find('"', open + 1) - open - 1);
		};
		expect(earliest(saved(*loaded.song))).to_equal(std::string{deluge::serialization::kReleaseShortString});
		// A save without layers is read as it always was
		expect(earliest(saved_before_layers(*loaded.song))).to_equal(std::string{"4.1.0-alpha"});
	});

	it("writes no unheld lane", _ {
		const Loaded loaded = load("", {lpf("0x000000C8"), lpf("0x0000012C")});
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		const std::optional<deluge::serialization::Value> tree =
		    parseDocument(saved(*loaded.song), deluge::storage::DocumentFormat::JSON);
		expect(tree.has_value()).to_equal(true);
		if (!tree) {
			return;
		}
		const std::vector<const deluge::serialization::Value*> clips = clip_params_of(*tree);
		expect(clips.size()).to_equal(std::size_t{3});
		if (clips.size() != 3) {
			return;
		}
		expect(clips[0]->find("lpfFrequency")).to_be_null();
		const deluge::serialization::Value* held = clips[1]->find("lpfFrequency");
		expect(held).not_().to_be_null();
		if (held != nullptr) {
			expect(held->is_map()).to_be_true();
		}
		if (held != nullptr && held->is_map()) {
			const deluge::serialization::Value* offset = held->find("clipOffset");
			expect(offset).not_().to_be_null();
			if (offset != nullptr) {
				expect(offset->str()).to_equal(std::string{"100"});
			}
		}
	});

	it("keeps an overshooting clip value through a save", _ {
		const Loaded loaded = load("", {lpf("0x7FFFFFF0")});
		if (loaded.clips.size() != 1) {
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			return;
		}
		project::DocParamManager* store = loaded.song->project.backed_params.writable(loaded.owner, loaded.clips[0]->id(), deluge::edits::sink<deluge::project::BackedParamRecords>(loaded.song->project));
		project::DocAutoParam* lane = store != nullptr ? store->findEngineParam(ip::kLpfFrequency) : nullptr;
		expect(lane).not_().to_be_null();
		if (lane == nullptr) {
			return;
		}
		constexpr int64_t kOver = int64_t{std::numeric_limits<int32_t>::max()} + 5;
		{
			const project::EditGuard guard{project::ModelEdit::ParamStore};
			lane->clip_offset = kOver - 0x7FFFFFF0;
		}
		const Loaded again = load_json(saved(*loaded.song));
		if (again.clips.size() != 1) {
			expect(again.clips.size()).to_equal(std::size_t{1});
			return;
		}
		const project::DocAutoParam* read = lpf_lane(again, again.clips[0]);
		expect(read).not_().to_be_null();
		if (read != nullptr) {
			expect(project::clip_value(again.song->project.baselines.param(again.owner, ip::kLpfFrequency), *read))
			    .to_equal(kOver);
		}
	});

	it("plays a cable's depth within the knob's ends, however far its clip value goes past them", _ {
		const Loaded loaded = load("", {with_lfo_cable(lpf("0x00000064"), "0x3FFFFF00")});
		if (loaded.clips.size() != 1) {
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			return;
		}
		Song* const previous = currentSong;
		spec::make_current(loaded.song);
		auto* lane = const_cast<project::DocAutoParam*>(lfo_lane(loaded, loaded.clips[0]));
		expect(lane).not_().to_be_null();
		ParamCollection* cables = loaded.clips[0]->paramManager.getPatchCableSet();
		expect(cables).not_().to_be_null();
		if (lane == nullptr || cables == nullptr) {
			spec::make_current(previous);
			return;
		}
		{
			const project::EditGuard guard{project::ModelEdit::ParamStore};
			lane->clip_offset = project::add_saturating(lane->clip_offset, int64_t{1} << 31);
		}
		deluge::modulation::markLanesChanged(*cables);
		deluge::modulation::publishDirtyLanes(true);
		const deluge::modulation::LaneSnapshot* published = cables->published();
		expect(published).not_().to_be_null();
		if (published != nullptr) {
			expect(published->bases().size()).to_equal(std::size_t{1});
			for (const deluge::modulation::LaneSnapshot::Base& base : published->bases()) {
				expect(published->base_value(base.key)).to_equal(std::optional<int32_t>{1 << 30});
			}
		}
		spec::make_current(previous);
	});

	it("rejects a saved value beyond 2^52 and leaves the param as it was", _ {
		const Loaded loaded = load("", {lpf("0x000000C8"), lpf("0x0000012C")});
		if (loaded.clips.size() != 2) {
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			return;
		}
		std::string json = saved(*loaded.song);
		const std::string held = R"("clipOffset": 100)";
		const std::size_t at = json.find(held);
		expect(at).not_().to_equal(std::string::npos);
		if (at == std::string::npos) {
			return;
		}
		json.replace(at, held.size(), R"("clipOffset": 9007199254740993)");
		const Loaded again = load_json(json);
		if (again.clips.size() != 2) {
			expect(again.clips.size()).to_equal(std::size_t{2});
			return;
		}
		const project::DocAutoParam* read = lpf_lane(again, again.clips[1]);
		expect(read).not_().to_be_null();
		if (read != nullptr) {
			expect(read->clip_offset).to_equal(int64_t{0});
		}
	});

	it("loads a song saved before layers into the same model as before", _ {
		// A song's save writes no clipless set for a synth with clips: its baselines come from its first clip
		const Loaded first = load("", {lpf("0x00000064"), lpf(kRampA)});
		if (first.clips.size() != 2) {
			expect(first.clips.size()).to_equal(std::size_t{2});
			return;
		}
		const std::string json = saved_before_layers(*first.song);
		expect(json.find("presetPatchedParams")).to_equal(std::string::npos);
		const Loaded again = load_json(json);
		if (again.clips.size() != 2) {
			expect(again.clips.size()).to_equal(std::size_t{2});
			return;
		}
		expect(again.song->project.baselines.param(again.owner, ip::kLpfFrequency)).to_equal(100);
		for (std::size_t c = 0; c < 2; c++) {
			const project::DocAutoParam* was = lpf_lane(first, first.clips[c]);
			const project::DocAutoParam* is = lpf_lane(again, again.clips[c]);
			if (was == nullptr || is == nullptr) {
				expect(is).not_().to_be_null();
				continue;
			}
			expect(is->clip_offset).to_equal(was->clip_offset);
			expect(nodes_of(*is)).to_equal(nodes_of(*was));
		}
	});
	it("reads the automation a track's clipless set holds", _ {
		const Loaded loaded = load(lpf(kRampA), {lpf("0x00000064")});
		const project::DocAutoParam* clipless = lpf_lane(loaded, nullptr);
		expect(clipless).not_().to_be_null();
		if (clipless != nullptr) {
			expect(clipless->nodes().size()).to_equal(std::size_t{2});
		}
	});

	it("starts a sound's compressor shape at one value, in its clipless set and its clips", _ {
		const Loaded loaded = load(lpf("0x00000064"), {lpf("0x00000064")});
		if (loaded.clips.size() != 1) {
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			return;
		}
		expect(loaded.song->project.baselines.param(loaded.owner, ip::kCompressorShape)).to_equal(-601295438);
		const project::DocParamManager* clip = loaded.song->project.backed_params.find(loaded.owner, loaded.clips[0]->id());
		expect(clip).not_().to_be_null();
		if (clip != nullptr) {
			expect(clip->findEngineParam(ip::kCompressorShape)->clip_offset).to_equal(int64_t{0});
		}
	});

	it("keeps an older file's mod wheel moved to expression as saved, transposing only aftertouch", _ {
		Song* song = spec::load_song(midi_song_xml("c1.0.0", "<param><cc>1</cc><value>0x10000000</value></param>"));
		Clip* clip = song != nullptr ? first_clip_of(*song, OutputType::MIDI_OUT) : nullptr;
		const project::DocParamManager* set = clip != nullptr ? song->project.clip_params.find(clip->id()) : nullptr;
		expect(set).not_().to_be_null();
		if (set != nullptr) {
			expect(set->expression.has_value()).to_be_true();
		}
		if (set == nullptr || !set->expression) {
			return;
		}
		const project::DocAutoParam* timbre = set->expression->find(deluge::plugin::ParamId{1});
		expect(timbre).not_().to_be_null();
		if (timbre != nullptr) {
			expect(project::base_value(0, *timbre)).to_equal(0x10000000);
		}
	});

	it("makes no lane for a CC number outside 0 to 119", _ {
		Song* song = spec::load_song(midi_song_xml(
		    "c1.3.0", "<param><cc>-5</cc><value>0x10000000</value></param><param><cc>7</cc><value>9</value></param>"));
		Clip* clip = song != nullptr ? first_clip_of(*song, OutputType::MIDI_OUT) : nullptr;
		const project::DocParamManager* set = clip != nullptr ? song->project.clip_params.find(clip->id()) : nullptr;
		expect(set).not_().to_be_null();
		if (set == nullptr) {
			return;
		}
		std::vector<int> ccs;
		for (const project::DocMidiParam& cc : set->midi_params) {
			ccs.push_back(cc.cc);
		}
		expect(ccs).to_equal(std::vector<int>{7});
	});

	it("bounds a kit row of length 0 by its clip", _ {
		Song* song = spec::load_song(kit_song_xml("0", lpf(kRampA)));
		Clip* clip = song != nullptr ? first_clip_of(*song, OutputType::KIT) : nullptr;
		const project::DocParamManager* row =
		    clip != nullptr ? song->project.backed_params.find(project::OwnerId::drum(5), clip->id()) : nullptr;
		expect(row).not_().to_be_null();
		if (row != nullptr) {
			expect(row->findEngineParam(ip::kLpfFrequency)->nodes().size()).to_equal(std::size_t{2});
		}
	});
});
// clang-format on

CPPSPEC_SPEC(param_layers_model)
