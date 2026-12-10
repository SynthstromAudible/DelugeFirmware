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
/// owners; a deleted last clip's values stay in the clipless set; what plays is what the file says; and a baseline
/// change publishes no lane again.

#include "instruments/classic/params.h"
#include "model/baselines.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "processing/audio_output.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/automation_codec.h"
#include "project/baselines.h"
#include "project/owner_key.h"
#include "project/param_edit.h"

#include "support/song_fixture.h"
#include "support/song_load.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace spec = deluge::ui::scenes::spec;
namespace project = deluge::project;
namespace ip = deluge::instruments::classic::param;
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
		xml +=
		    R"(		<instrumentClip instrumentPresetName="LYR" instrumentPresetFolder="SYNTHS" length="1536" section="0">
			<soundParams )"
		    + params + R"( />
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

/// The loaded song's synth "LYR", its clips in session order, and its owner.
struct Loaded {
	Song* song = nullptr;
	SoundInstrument* synth = nullptr;
	std::vector<Clip*> clips;
	project::OwnerId owner{};
};

Loaded load(std::string_view clipless, const std::vector<std::string>& clips) {
	Loaded out;
	out.song = spec::load_song(song_xml(clipless, clips));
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

/// The model's lane of the synth's filter frequency in @p clip's store, or its clipless set's when @p clip is null.
const project::DocAutoParam* lpf_lane(const Loaded& loaded, const Clip* clip) {
	const std::optional<uint32_t> clip_id = clip != nullptr ? std::optional{clip->id()} : std::nullopt;
	project::DocParamManager* store = loaded.song->project.backed_params.find(loaded.owner, clip_id);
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
		kit.song->project.baselines.by_owner[kit_owner].params[ip::kLpfFrequency] = 111;
		kit.song->project.baselines.by_owner[drum_owner].params[ip::kLpfFrequency] = 222;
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
		audio.song->project.baselines.by_owner[track].params[ip::kLpfFrequency] = 333;
		const project::ParamAddress clip_lpf{.owner = project::OwnerId::clip(audio.clip->id()),
		                                     .space = project::ParamSpace::ENGINE,
		                                     .id = ip::kLpfFrequency,
		                                     .clip_id = std::nullopt};
		expect(project::baseline_for(audio.song->project, clip_lpf)).to_equal(333);
	});

	it("keeps a deleted last clip's values in the clipless set", _ {
		const Loaded loaded = load(lpf("0x000000C8"), {lpf("0x0000012C")});
		if (loaded.clips.size() != 1) {
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			return;
		}
		Song* const saved = currentSong;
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
		spec::make_current(saved);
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
		Song* const saved = currentSong;
		spec::make_current(loaded.song);
		ParamCollection& set = *loaded.clips[0]->paramManager.getPatchedParamSet();
		deluge::modulation::publishDirtyLanes(true);
		const deluge::modulation::LaneSnapshot* before = set.published();
		const deluge::modulation::PublishedLane* lane = before != nullptr ? before->find(params::LOCAL_LPF_FREQ) : nullptr;
		expect(lane).not_().to_be_null();
		const int32_t played = lane_at(loaded.clips[0], 0);
		const uint32_t built = deluge::modulation::publishedLaneCopies();

		deluge::model::set_baseline(*loaded.song, loaded.owner, ip::kLpfFrequency,
		                            loaded.song->project.baselines.param(loaded.owner, ip::kLpfFrequency) + 4096);
		deluge::modulation::publishDirtyLanes(true);

		const deluge::modulation::LaneSnapshot* after = set.published();
		expect(after).not_().to_be_null();
		if (after != nullptr) {
			expect(after->find(params::LOCAL_LPF_FREQ)).to_equal(lane);
		}
		expect(deluge::modulation::publishedLaneCopies()).to_equal(built);
		expect(lane_at(loaded.clips[0], 0)).to_equal(played + 4096);
		spec::make_current(saved);
	});
});
// clang-format on

CPPSPEC_SPEC(param_layers_model)
