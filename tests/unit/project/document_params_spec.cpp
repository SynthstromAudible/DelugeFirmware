// A decoded song's and preset's param state: each set under the key the live song holds it by, and the layers a load
// takes (each owner's baselines, each lane its offset from them).
#include "controls_test_plugins.h"
#include "equality/equality.h"
#include "instruments/classic/cables.h"
#include "plugin/types/param.h"
#include "project/backed_params.h"
#include "project/document.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/preset_document.h"
#include "project/song_codec.h"
#include "serialization/parse_json.h"
#include "serialization/parse_xml.h"
#include "serialization/write_json.h"
#include "support/printers/optional_printer.h"
#include "support/printers/param_state_printer.h"

#include <algorithm>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/test_paths.h"

#include <cppspec.hpp>

import deluge.instruments.classic.params;
import deluge.serialization.value;

using namespace deluge::project;
namespace classic = deluge::instruments::classic;
using deluge::plugin::ParamId;
using deluge::serialization::parse_json;
using deluge::serialization::parse_xml;
using deluge::serialization::Value;
using deluge::serialization::write_json;

namespace {

/// @brief @p xml read as a song, as the firmware's reader takes it, inside no write scope (the decode opens its own).
SongDocument decoded(const std::string& xml) {
	auto root = parse_xml(xml);
	return *decode_song(*root, SongSource::MainXml, test::test_plugins());
}

/// @brief The lane of @p id in the set under @p key, or nullptr.
const DocAutoParam* lane_of(const SongDocument& song, const BackedParamKey& key, ParamId id) {
	const DocParamManager* const found = song.backed_params.by_owner.find(key);
	return found != nullptr ? found->findEngineParam(id) : nullptr;
}

/// @brief The clip offset of @p id in the set under @p key, or nullopt where it holds none.
std::optional<int64_t> offset_of(const SongDocument& song, const BackedParamKey& key, ParamId id) {
	const DocAutoParam* lane = lane_of(song, key, id);
	return lane != nullptr ? std::optional{lane->clip_offset} : std::nullopt;
}

/// @brief The keys of every backed set @p song holds.
std::vector<BackedParamKey> backed_keys(const SongDocument& song) {
	std::vector<BackedParamKey> keys;
	for (const auto& [key, set] : song.backed_params.by_owner) {
		keys.push_back(key);
	}
	return keys;
}

/// @brief A fixture of #5425's, as its firmware saved it.
std::string upstream_fixture(const char* name) {
	std::ifstream in{deluge::test::fixtures_root() / "upstream_5425" / name};
	return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

/// @brief A song as the firmware saves it with param layers (tests/fixtures/layered_saves).
std::string layered_save(std::string_view name) {
	std::ifstream in{deluge::test::fixtures_root() / "layered_saves" / name};
	return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

constexpr std::array<std::string_view, 5> kLayeredSaves{
    "SYNTH_LAYERED.json", "CABLES_LAYERED.json", "MIDI_LAYERED.json", "AUDIO_LAYERED.json", "TEMPO_LAYERED.json"};

/// @brief The param members (param_members) the document @p name decodes to writes.
Value written_members(std::string_view name) {
	const auto root = parse_json(layered_save(name));
	const auto song = decode_song(*root, SongSource::NextJson, test::test_plugins());
	return param_members(*parse_json(write_json(encode_song(*song, "c2.0.0", test::test_plugins()))));
}

constexpr ParamId kVolume = classic::params::kVolumePostFX;
constexpr ParamId kLpf = classic::params::kLpfFrequency;
const ParamId kLfoToPitch = classic::cable_depth_id(classic::PatchSource::LfoGlobal1, classic::params::kPitch).value();
const ParamId kEnvToLpf =
    classic::cable_depth_id(classic::PatchSource::Envelope1, classic::params::kLpfFrequency).value();

BackedParamKey key(OwnerId owner, std::optional<uint32_t> clip) {
	return {.owner = owner, .clip_id = clip};
}

/// A song saved before layers: a synth with a clipless set and a clip, a kit with a sound row, an audio track and a
/// MIDI track, each with a clip holding its own set.
constexpr const char* kValuesSong =
    R"(<song firmwareVersion="4.1.0"><instruments>)"
    R"(<sound id="1" presetName="A"><defaultParams volume="0x30000000"><patchCables>)"
    R"(<patchCable source="envelope2" destination="lpfFrequency" amount="0x10000000"/></patchCables></defaultParams></sound>)"
    R"(<kit id="2" presetName="K"><soundSources><sound name="S" id="5"><defaultParams lpfFrequency="3"/></sound></soundSources></kit>)"
    R"(<audioTrack id="3" name="AUD"/>)"
    R"(<midi id="4" channel="9"/>)"
    R"(</instruments><songParams reverbAmount="11"/><sessionClips>)"
    R"(<instrumentClip id="10" length="96" instrumentPresetName="A"><soundParams volume="0x40000000" lpfFrequency="5">)"
    R"(<patchCables><patchCable source="lfo1" destination="pitch" amount="0x20000000"/></patchCables></soundParams></instrumentClip>)"
    R"(<instrumentClip id="11" length="96" instrumentPresetName="K"><kitParams/>)"
    R"(<noteRows><noteRow drumId="5" length="0"><soundParams lpfFrequency="9"/></noteRow></noteRows></instrumentClip>)"
    R"(<audioClip id="12" length="96" trackName="AUD"><params/></audioClip>)"
    R"(<instrumentClip id="13" length="96" midiChannel="9"><midiParams><param><cc>74</cc><value>20</value></param></midiParams></instrumentClip>)"
    R"(</sessionClips></song>)";

/// A song saving layers (paramLayers @p stamp): the synth's tables and its clip's offset.
std::string layered_song(const char* stamp) {
	return std::string{R"(<song firmwareVersion="c1.5.0" paramLayers=")"} + stamp
	       + R"("><instruments><sound id="1" presetName="A"><presetPatchedParams volumePostFX="100"/>)"
	         R"(<defaultParams><patchCables><patchCable source="envelope2" destination="lpfFrequency"><amount clipOffset="0"/>)"
	         R"(</patchCable></patchCables></defaultParams><presetPatchCables lpfFrequency.envelope2="400"/></sound></instruments>)"
	         R"(<sessionClips><instrumentClip id="10" length="96" instrumentPresetName="A"><soundParams><volume clipOffset="5"/>)"
	         R"(</soundParams></instrumentClip></sessionClips></song>)";
}

/// A ramp in a file's automation text: a base, then two nodes, at 0 and 384.
constexpr const char* kRamp = "0x"
                              "20000000"
                              "10000000"
                              "80000000"
                              "60000000"
                              "80000180";

/// A song of a synth whose clipless set holds @p clipless and whose one clip holds @p clip, and a kit whose sound
/// drum's row (of length @p row_length) holds @p row; each clip of length 1536.
std::string quirks_song(std::string_view clipless, std::string_view clip, std::string_view row_length,
                        std::string_view row) {
	return std::string{R"(<song firmwareVersion="c1.3.0"><instruments><sound id="1" presetName="A"><defaultParams )"}
	       + std::string{clipless}
	       + R"(/></sound><kit id="2" presetName="K"><soundSources><sound name="S" id="5"/></soundSources></kit>)"
	         R"(</instruments><sessionClips><instrumentClip id="10" length="1536" instrumentPresetName="A"><soundParams )"
	       + std::string{clip}
	       + R"(/></instrumentClip><instrumentClip id="11" length="1536" instrumentPresetName="K"><kitParams/>)"
	         R"(<noteRows><noteRow drumId="5" length=")"
	       + std::string{row_length} + R"("><soundParams )" + std::string{row}
	       + R"(/></noteRow></noteRows></instrumentClip></sessionClips></song>)";
}

} // namespace

// clang-format off
describe document_params("a decoded song's and preset's param state", ${
	it("holds each set of a song saved before layers under the key the live song holds it by", _ {
		const SongDocument song = decoded(kValuesSong);
		expect(backed_keys(song)).to_equal(std::vector<BackedParamKey>{
		    key(OwnerId::instrument(1), std::nullopt), key(OwnerId::instrument(1), 10),
		    key(OwnerId::instrument(2), 11), key(OwnerId::instrument(3), std::nullopt),
		    key(OwnerId::drum(5), std::nullopt), key(OwnerId::drum(5), 11)});
		expect(song.clip_params.by_id.contains(12)).to_be_true();
		expect(song.clip_params.by_id.contains(13)).to_be_true();
	});

	it("takes each owner's baselines from its first set, each lane its offset from them", _ {
		const SongDocument song = decoded(kValuesSong);
		expect(song.baselines.param(OwnerId::instrument(1), kVolume)).to_equal(0x30000000);
		expect(offset_of(song, key(OwnerId::instrument(1), 10), kVolume)).to_equal(std::optional<int64_t>{0x10000000});
		expect(offset_of(song, key(OwnerId::instrument(1), std::nullopt), kVolume)).to_equal(std::optional<int64_t>{0});
		expect(song.baselines.param(OwnerId::drum(5), kLpf)).to_equal(3);
		expect(offset_of(song, key(OwnerId::drum(5), 11), kLpf)).to_equal(std::optional<int64_t>{6});
		expect(song.baselines.route(OwnerId::instrument(1), kLfoToPitch).amount).to_equal(0x20000000);
		const DocParamManager& midi = *song.clip_params.by_id.find(13);
		expect(midi.midi_params.size()).to_equal(std::size_t{1});
		expect(midi.midi_params.front().param.clip_offset + song.baselines.cc(OwnerId::instrument(4), 74)).to_equal(int64_t{20});
	});

	it("takes the song's baselines from its own set", _ {
		const SongDocument song = decoded(kValuesSong);
		for (const std::optional<DocParamSet>& block : song.master_params.engine_params) {
			if (block) {
				for (const DocAutoParam& lane : block->params) {
					expect(lane.clip_offset).to_equal(int64_t{0});
				}
			}
		}
		expect(song.baselines.of(OwnerId::song())).not_().to_be_null();
	});

	it("pins a route a clip of a song saved before layers lacks, at its baseline less", _ {
		const SongDocument song = decoded(kValuesSong);
		const DocParamManager& clip = *song.backed_params.by_owner.find(key(OwnerId::instrument(1), 10));
		expect(std::ranges::contains(clip.cables, kEnvToLpf, &DocCable::depth)).to_be_true();
		const auto depth = std::ranges::find(clip.cable_depths, kEnvToLpf, &DocCableDepth::depth);
		expect(depth).not_().to_equal(clip.cable_depths.end());
		if (depth != clip.cable_depths.end()) {
			expect(depth->amount.clip_offset).to_equal(int64_t{-0x10000000});
		}
	});

	it("reads a song saving layers' baselines and offsets as saved, a lane it leaves out at 0", _ {
		const SongDocument song = decoded(layered_song("2"));
		expect(song.baselines.param(OwnerId::instrument(1), kVolume)).to_equal(100);
		expect(offset_of(song, key(OwnerId::instrument(1), 10), kVolume)).to_equal(std::optional<int64_t>{5});
		expect(offset_of(song, key(OwnerId::instrument(1), 10), kLpf)).to_equal(std::optional<int64_t>{0});
		expect(song.baselines.route(OwnerId::instrument(1), kEnvToLpf).amount).to_equal(400);
		const DocParamManager& clip = *song.backed_params.by_owner.find(key(OwnerId::instrument(1), 10));
		expect(clip.cables.empty()).to_be_true(); // from paramLayers 2 a clip plays a route it lacks at its baseline
	});

	it("pins the routes a clip lacks in a song saving layers before paramLayers 2", _ {
		const SongDocument song = decoded(layered_song("1"));
		const DocParamManager& clip = *song.backed_params.by_owner.find(key(OwnerId::instrument(1), 10));
		expect(std::ranges::contains(clip.cables, kEnvToLpf, &DocCable::depth)).to_be_true();
	});

	it("leaves a lane whose offset is beyond what a load holds at its start", _ {
		std::string xml = layered_song("2");
		xml.replace(xml.find(R"(clipOffset="5")"), 14, R"(clipOffset="9007199254740993")");
		const SongDocument song = decoded(xml);
		expect(offset_of(song, key(OwnerId::instrument(1), 10), kVolume)).to_equal(std::optional<int64_t>{0});
	});

	it("reads #5425's song with its tables as its owners' baselines", _ {
		const std::string xml = upstream_fixture("SYNTH_LAYERED.XML");
		expect(xml.empty()).to_be_false();
		const SongDocument song = decoded(xml);
		const auto synth = std::ranges::find(song.output_order, std::string{"sound"}, &SongDocument::OutputEntry::element);
		expect(synth).not_().to_equal(song.output_order.end());
		if (synth == song.output_order.end()) {
			return;
		}
		const OwnerId owner = OwnerId::instrument(synth->id);
		expect(song.baselines.param(owner, classic::params::kOscAVolume)).to_equal(2147483647);
		const ParamId velocity_to_volume =
		    classic::cable_depth_id(classic::PatchSource::Velocity, classic::params::kVolume).value();
		expect(song.baselines.route(owner, velocity_to_volume).amount).to_equal(1073741800);
	});

	it("writes nothing outside a load's scope", _ {
		reset_unscoped_record_writes();
		reset_unscoped_lane_writes();
		(void)decoded(kValuesSong);
		(void)decoded(layered_song("1"));
		(void)decoded(upstream_fixture("SYNTH_LAYERED.XML"));
		expect(unscoped_record_writes()).to_equal(0U);
		expect(unscoped_lane_writes()).to_equal(0U);
	});

	it("holds a kit preset's drums' sets under each drum, over no baseline", _ {
		auto root = parse_xml(R"(<kit><soundSources><sound name="A"><defaultParams lpfFrequency="7"/></sound>)"
		                     R"(<sound name="B"><defaultParams lpfFrequency="8"/></sound></soundSources></kit>)");
		const auto preset = decode_preset(*root, test::test_plugins(), 1);
		expect(preset.has_value()).to_be_true();
		if (!preset) {
			return;
		}
		const auto offset = [&](uint32_t drum) {
			const DocParamManager* const found = preset->backed_params.by_owner.find(key(OwnerId::drum(drum), std::nullopt));
			return found != nullptr && found->findEngineParam(kLpf) != nullptr
			           ? std::optional{found->findEngineParam(kLpf)->clip_offset}
			           : std::nullopt;
		};
		expect(offset(1)).to_equal(std::optional<int64_t>{7});
		expect(offset(2)).to_equal(std::optional<int64_t>{8});
		expect(preset->baselines.by_owner.size()).to_equal(std::size_t{0});
	});

	it("holds a MIDI preset's CC values as its clipless set's lanes, a channel-mode number none", _ {
		auto root = parse_xml(R"(<midi channel="1"><presetMidiValues p74="30" p1="-5" p120="9"/></midi>)");
		const auto preset = decode_preset(*root, test::test_plugins(), 1);
		expect(preset.has_value()).to_be_true();
		if (!preset || preset->output_order.empty()) {
			return;
		}
		const DocParamManager& set =
		    *preset->backed_params.by_owner.find(key(OwnerId::instrument(preset->output_order.front().id), std::nullopt));
		std::vector<std::pair<int, int64_t>> lanes;
		for (const DocMidiParam& cc : set.midi_params) {
			lanes.emplace_back(cc.cc, cc.param.clip_offset);
		}
		expect(lanes).to_equal(std::vector<std::pair<int, int64_t>>{{1, -5}, {74, 30}});
	});
	it("reads the automation a track's clipless set holds", _ {
		const SongDocument song = decoded(quirks_song(std::string{"lpfFrequency=\""} + kRamp + "\"", "", "0", ""));
		const DocAutoParam* clipless = lane_of(song, key(OwnerId::instrument(1), std::nullopt), kLpf);
		expect(clipless).not_().to_be_null();
		if (clipless != nullptr) {
			expect(clipless->nodes().size()).to_equal(std::size_t{2});
		}
	});

	it("starts a sound's compressor shape at one value, in its clipless set and its clips", _ {
		const SongDocument song = decoded(quirks_song(R"(lpfFrequency="5")", R"(lpfFrequency="5")", "0", ""));
		expect(song.baselines.param(OwnerId::instrument(1), classic::params::kCompressorShape)).to_equal(-601295438);
		expect(offset_of(song, key(OwnerId::instrument(1), 10), classic::params::kCompressorShape))
		    .to_equal(std::optional<int64_t>{0});
	});

	it("writes paramLayers 2 and each owner's baseline tags, as the firmware saves them", _ {
		const Value members = written_members("SYNTH_LAYERED.json");
		const Value saved = param_members(*parse_json(layered_save("SYNTH_LAYERED.json")));
		const Value* layers = members.find("paramLayers");
		expect(layers != nullptr && layers->is_scalar() ? layers->str() : std::string{"none"}).to_equal(std::string{"2"});
		for (const char* tag : {"instruments[0].sound.presetPatchedParams", "instruments[0].sound.presetUnpatchedParams"}) {
			expect(members.find(tag) != nullptr ? write_json(*members.find(tag)) : std::string{"none"})
			    .to_equal(write_json(*saved.find(tag)));
		}
	});

	it("writes each held lane of a layered save, its cables, CCs and song params, as the firmware saved them, and reads back the same song", _ {
		for (const std::string_view name : kLayeredSaves) {
			const std::expected<void, std::string> checked = check_equality(layered_save(name), true);
			expect(checked.has_value() ? std::string{name} : std::string{name} + ": " + checked.error())
			    .to_equal(std::string{name});
		}
	});

	it("bounds a kit row of length 0 by its clip", _ {
		const SongDocument song = decoded(quirks_song("", "", "0", std::string{"lpfFrequency=\""} + kRamp + "\""));
		const DocAutoParam* row = lane_of(song, key(OwnerId::drum(5), 11), kLpf);
		expect(row).not_().to_be_null();
		if (row != nullptr) {
			expect(row->nodes().size()).to_equal(std::size_t{2});
		}
	});
});
// clang-format on

CPPSPEC_SPEC(document_params)
