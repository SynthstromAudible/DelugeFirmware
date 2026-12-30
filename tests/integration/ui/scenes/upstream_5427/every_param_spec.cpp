/// @file
/// @brief #5427's `EveryParameterLoadsBackAsSaved` (`main`'s SongRoundTripTests at 2516a216c), on next's model: a song
///        with a synth, a kit with a sound drum, an audio track and a MIDI clip, every param each owner holds set apart
///        from every other, routes on the synth and the drum, CCs on the MIDI clip, automation in each clip, saves and
///        loads back with each value, route and node as it was.
///
/// `main` sets the engine's param collections; next's values live in the project's stores, so the spec sets each
/// owner's baselines and every lane a clip plays as the controls resolve it (`Song::resolveParam`), and compares what
/// each lane plays (its clip value and its nodes over its owner's baseline), as `main` compares the engine's values. It
/// is the whole save and load, not the pure codec: the values are the bridge's to write. What it leaves out, each where
/// `main` or next saves no value: see sound_saves(), and a MIDI clip's arp (its settings).

#include "definitions_cxx.hpp"
#include "host/chains/params.h"
#include "instruments/classic/engine_params.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/write_recorder.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "storage/document_format.h"
#include "support/song_load.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.instruments.classic.params;
import deluge.note_devices.arp.params;

namespace project = deluge::project;
namespace spec = deluge::ui::scenes::spec;

namespace {

/// A song with each kind of owner: a synth with three routes, a kit whose sound drum has one, an audio track, and a
/// MIDI instrument, each with a clip; the MIDI clip has four CCs, and the synth's and the MIDI clip and the drum's row
/// have expression, which a load makes for each that the file gives it.
constexpr const char* kSong = R"(<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0-alpha" timePerTimerTick="229" timerTickFraction="-1342177280" inputTickMagnitude="2">
	<instruments>
		<sound id="1" presetName="RT SYNTH" presetFolder="SYNTHS" polyphonic="poly" voicePriority="1" mode="subtractive" lpfMode="24dB" modFXType="none">
			<osc1 type="saw" transpose="0" cents="0" retrigPhase="-1" />
			<osc2 type="square" transpose="0" cents="0" retrigPhase="-1" />
			<defaultParams>
				<patchCables>
					<patchCable source="lfo1" destination="pitch" amount="0x10000000" />
					<patchCable source="envelope1" destination="lpfFrequency" amount="0x10000000" />
					<patchCable source="velocity" destination="volumePostFX" amount="0x10000000" />
				</patchCables>
			</defaultParams>
		</sound>
		<kit id="2" presetName="RT KIT" presetFolder="KITS" defaultVelocity="100">
			<soundSources>
				<sound name="D1" id="3" polyphonic="poly" voicePriority="1" mode="subtractive" lpfMode="24dB" modFXType="none">
					<osc1 type="square" transpose="0" cents="0" retrigPhase="-1" />
					<osc2 type="square" transpose="0" cents="0" retrigPhase="-1" />
					<defaultParams>
						<patchCables>
							<patchCable source="random" destination="pan" amount="0x10000000" />
						</patchCables>
					</defaultParams>
				</sound>
			</soundSources>
		</kit>
		<audioTrack id="4" name="RT AUDIO" />
		<midi id="5" channel="2" suffix="-1" presetName="RT MIDI" defaultVelocity="64" />
	</instruments>
	<sessionClips>
		<instrumentClip instrumentPresetName="RT SYNTH" instrumentPresetFolder="SYNTHS" isPlaying="1" length="384" section="0">
			<soundParams />
			<expressionData pitchBend="0x00000001" />
		</instrumentClip>
		<instrumentClip instrumentPresetName="RT KIT" instrumentPresetFolder="KITS" isPlaying="1" length="384" section="0">
			<kitParams />
			<noteRows>
				<noteRow drumId="3">
					<soundParams />
					<expressionData pitchBend="0x00000001" />
				</noteRow>
			</noteRows>
		</instrumentClip>
		<audioClip trackName="RT AUDIO" isPlaying="1" length="384" section="0">
			<params />
		</audioClip>
		<instrumentClip midiChannel="2" isPlaying="1" length="384" section="0">
			<midiParams>
				<param><cc>1</cc><value>0x00000000</value></param>
				<param><cc>7</cc><value>0x00000000</value></param>
				<param><cc>74</cc><value>0x00000000</value></param>
				<param><cc>119</cc><value>0x00000000</value></param>
			</midiParams>
			<expressionData pitchBend="0x00000001" />
		</instrumentClip>
	</sessionClips>
</song>
)";

/// @brief A value for each param, unlike any other in the song and unlike any default: the count wraps, in unsigned
///        arithmetic, and each value is its bits as a signed one (`main`'s `distinct`).
int32_t distinct(uint32_t& next) {
	next += 0x00A5A5A5U;
	return static_cast<int32_t>(next);
}

/// @brief @p owner, as a line names it.
std::string text_of(const project::OwnerId& owner) {
	return std::format("owner {}:{}:{}", static_cast<int32_t>(owner.kind), owner.id, owner.row);
}

/// @brief Whether @p owner is a sound (a synth or a kit's sound drum), whose params the Deluge instrument's table
/// names;
///        else the host chain's table names them.
bool is_sound(Song& song, const project::OwnerId& owner) {
	if (owner.kind == project::OwnerId::Kind::DRUM) {
		return true;
	}
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (owner.kind == project::OwnerId::Kind::INSTRUMENT && output->id() == owner.id) {
			return output->type == OutputType::SYNTH;
		}
	}
	return false;
}

/// @brief Whether a sound saves param @p info: what `main`'s round trip leaves out, and what next saves of a sound
/// alone.
///        Its volumes which only routes reach (velocity's and the sidechain's) are fixed at 0 and are not saved
///        (`main`'s `isFixed`); a destination alone (the arp's rate, whose value is the arp's own param) holds no
///        value; and a clip saves its sound's playing engine's params only (`param_is_live`; both sounds here play the
///        subtractive engine, so the DX7's are not saved, nor reachable).
bool sound_saves(const deluge::plugin::ParamInfo& info) {
	namespace classic = deluge::instruments::classic;
	return info.id != classic::params::kVolume && info.id != classic::params::kVolumePostReverbSend
	       && !info.flags.has(deluge::plugin::ParamFlag::DestinationOnly)
	       && classic::param_is_live(SynthMode::Subtractive, info.id);
}

/// @brief The ENGINE ids of @p owner's table that a save holds.
std::vector<deluge::plugin::ParamId> engine_ids(Song& song, const project::OwnerId& owner) {
	std::vector<deluge::plugin::ParamId> ids;
	if (is_sound(song, owner)) {
		for (const deluge::plugin::ParamInfo& info : deluge::instruments::classic::params::kParams) {
			if (sound_saves(info)) {
				ids.push_back(info.id);
			}
		}
	}
	else {
		for (const deluge::plugin::ParamInfo& info : deluge::host::chains::kParams) {
			ids.push_back(info.id);
		}
	}
	return ids;
}

/// @brief Whether @p owner has param @p id: a sound's set of unpatched params has room for an output's, which are not
///        a sound's (`main`'s `usedParams`).
bool has_param(Song& song, const project::OwnerId& owner, deluge::plugin::ParamId id) {
	return std::ranges::contains(engine_ids(song, owner), id);
}

std::string_view space_name(project::ParamSpace space) {
	switch (space) {
	case project::ParamSpace::ENGINE:
		return "params";
	case project::ParamSpace::EXPRESSION:
		return "expression";
	case project::ParamSpace::MIDI_CC:
		return "CCs";
	case project::ParamSpace::ARP:
		return "arp";
	}
	return "?";
}

/// @brief One lane a clip plays, named by its owner's place in the song (not by ids a load may renumber).
struct NamedLane {
	std::string name;
	project::ParamAddress address;
	project::DocAutoParam* lane;
};

/// @brief Every lane @p song's clips play and the song's own, as the controls resolve them (`Song::resolveParam`): each
///        owner's table's params, its routes' depths, its expression, its arp and a MIDI clip's CCs. A lane two
///        addresses reach is listed once.
std::vector<NamedLane> lanes_of(Song& song) {
	std::vector<NamedLane> lanes;
	const auto add_owner = [&](const std::string& where, project::OwnerId owner, std::optional<uint32_t> clip,
	                           bool arp_params = true) {
		const auto at = [&](project::ParamSpace space, deluge::plugin::ParamId id) {
			const project::ParamAddress address{.owner = owner, .space = space, .id = id, .clip_id = clip};
			project::DocAutoParam* const lane = song.project.resolve_param(address, deluge::edits::recorder());
			if (lane != nullptr && std::ranges::none_of(lanes, [&](const NamedLane& l) { return l.lane == lane; })) {
				lanes.push_back({std::format("{} {} param {:x}", where, space_name(space), id.value), address, lane});
			}
		};
		for (const deluge::plugin::ParamId id : engine_ids(song, owner)) {
			at(project::ParamSpace::ENGINE, id);
		}
		if (const project::DocBaselines* table = song.project.baselines.of(owner); table != nullptr) {
			for (const auto& [depth, route] : table->routes) {
				at(project::ParamSpace::ENGINE, depth);
			}
		}
		for (uint32_t dimension = 0; dimension < 3; ++dimension) {
			at(project::ParamSpace::EXPRESSION, deluge::plugin::ParamId{dimension});
		}
		for (uint32_t row = 0; arp_params && row < deluge::note_devices::arp::params::kParamCount; ++row) {
			at(project::ParamSpace::ARP, deluge::plugin::ParamId{row});
		}
		for (const uint32_t cc : {1U, 7U, 74U, 119U}) {
			at(project::ParamSpace::MIDI_CC, deluge::plugin::ParamId{cc});
		}
	};
	add_owner("song", project::OwnerId::song(), std::nullopt);
	for (int32_t c = 0; c < std::ssize(song.live.clips.session_clips); ++c) {
		Clip* const clip = song.live.clips.session_clips[c];
		const std::string where = std::format("clip {} output {}", c, clip->output->id().value_or(0));
		// An audio clip's, a MIDI clip's and a CV clip's lanes are the clip's own; a synth's and a kit's are their
		// output's, in the clip. A MIDI or CV clip's arp values are settings, which its arp record holds, not lanes
		// (arp_bridge.h), as `main`'s are its arpeggiator's.
		add_owner(where, project::OwnerId::clip(clip->id()), std::nullopt, clip->type == ClipType::AUDIO);
		if (clip->type == ClipType::AUDIO) {
			continue;
		}
		add_owner(where, project::OwnerId::instrument(clip->output->id().value_or(0)), clip->id());
		for (const NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
			if (row.drum != nullptr && row.drum->id()) {
				add_owner(std::format("{} drum {}", where, *row.drum->id()), project::OwnerId::drum(*row.drum->id()),
				          clip->id());
			}
		}
	}
	return lanes;
}

/// @brief Sets each param of @p song apart: each owner's baselines, routes and CCs, and each lane's clip value with a
///        node in it (`main`'s `setAll` and `automate`).
void set_all(Song& song) {
	uint32_t next = 0;
	std::vector<project::OwnerId> owners;
	for (const auto& [owner, table] : song.project.baselines.by_owner) {
		owners.push_back(owner);
	}
	for (const project::OwnerId& owner : owners) {
		const deluge::project::LaneWriteScope seed1{deluge::project::LaneWrite::Fresh}; // the spec's seed
		const project::RecordWriter<project::DocBaselines> baselines = song.project.baselines.by_owner.write(
		    owner, deluge::edits::sink<deluge::project::BaselineRecords>(song.project));
		for (auto& [id, value] : baselines->params) {
			if (has_param(song, owner, id)) {
				value = distinct(next);
			}
		}
		for (auto& [id, route] : baselines->routes) {
			// A route's strength is within +-2^30.
			route.amount = distinct(next) >> 2;
		}
		for (auto& [cc, value] : baselines->ccs) {
			value = distinct(next);
		}
	}
	int32_t pos = 0;
	const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
	for (const NamedLane& named : lanes_of(song)) {
		named.lane->clip_offset = distinct(next);
		pos = (pos + 12) % 384;
		const int32_t i = named.lane->write_nodes().insertSorted(pos).value_or(-1);
		if (i >= 0) {
			named.lane->write_nodes()[i].set_offset(distinct(next));
		}
	}
}

/// @brief Everything @p song's clips and the song play, a line for each lane: the value it plays where it has no
///        automation and each node's value, over its owner's baseline (a load may hold a value in the baseline or the
///        lane, as `main`'s engine holds it in one); and each route's polarity, sorted.
std::vector<std::string> contents(Song& song) {
	std::vector<std::string> lines;
	for (const auto& [owner, baselines] : song.project.baselines.by_owner) {
		for (const auto& [id, route] : baselines.routes) {
			lines.push_back(std::format("{} route {:x} polarity {}", text_of(owner), id.value, route.polarity));
		}
	}
	for (const NamedLane& named : lanes_of(song)) {
		const int32_t baseline = project::baseline_for(song.project, named.address);
		std::string nodes;
		for (const project::RelativeParamNode& node : named.lane->nodes()) {
			nodes += std::format(" {}:{}{}", node.pos, project::node_value(baseline, *named.lane, node),
			                     node.interpolated() ? "~" : "");
		}
		lines.push_back(std::format("{} {}{}", named.name, project::clip_value(baseline, *named.lane), nodes));
	}
	std::ranges::sort(lines);
	return lines;
}

/// @brief Which owners and spaces @p lines' lanes cover, in @p lines' (sorted) order.
std::string covered(const std::vector<std::string>& lines) {
	std::vector<std::string> kinds;
	for (const std::string& line : lines) {
		const size_t param = line.find(" param ");
		if (param == std::string::npos) {
			continue;
		}
		const std::string kind = line.substr(0, param);
		if (!std::ranges::contains(kinds, kind)) {
			kinds.push_back(kind);
		}
	}
	std::string out;
	for (const std::string& kind : kinds) {
		out += (out.empty() ? "" : "; ") + kind;
	}
	return out;
}

} // namespace

// clang-format off
describe upstream_5427_every_param("#5427's song round trip, on the model's stores", ${
	it("EveryParameterLoadsBackAsSaved", _ {
		Song* const song = spec::load_song(kSong);
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		set_all(*song);
		const std::vector<std::string> saved = contents(*song);
		const std::string json = spec::saved_json(*song);
		Song* const loaded = spec::load_song(json, deluge::storage::DocumentFormat::JSON);
		expect(loaded).not_().to_be_null();
		if (loaded == nullptr) {
			return;
		}
		const std::vector<std::string> read = contents(*loaded);

		std::vector<std::string> lost;
		std::ranges::set_difference(saved, read, std::back_inserter(lost));
		std::vector<std::string> gained;
		std::ranges::set_difference(read, saved, std::back_inserter(gained));
		std::string differences;
		for (const std::string& line : lost) {
			differences += "saved " + line + "\n";
		}
		for (const std::string& line : gained) {
			differences += " read " + line + "\n";
		}
		// Each owner's params, the synth's, the drum's and the MIDI clip's expression, the MIDI clip's CCs, and each
		// sound's and the kit's arp: no part of the song is left out of the comparison.
		expect(covered(saved)).to_equal(std::string{
		    "clip 0 output 1 arp; clip 0 output 1 expression; clip 0 output 1 params; clip 1 output 2 arp; "
		    "clip 1 output 2 drum 3 arp; clip 1 output 2 drum 3 expression; clip 1 output 2 drum 3 params; "
		    "clip 1 output 2 params; clip 2 output 4 params; clip 3 output 5 CCs; clip 3 output 5 expression; "
		    "song params"});
		expect(differences).to_equal(std::string{});
	});
});
// clang-format on

DELUGE_SPEC(upstream_5427_every_param_spec, upstream_5427_every_param)
