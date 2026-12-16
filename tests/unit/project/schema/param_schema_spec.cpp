#include "controls_test_plugins.h"
#include "plugin/types/param.h"
#include "plugin/types/param_naming.h"
#include "plugin/types/plugin_id.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/clean_codec.h"
#include "project/document.h"
#include "project/lane_write_scope.h"
#include "project/main_keys.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/schema/param_schema.h"
#include "serialization/parse_json.h"
#include "serialization/parse_xml.h"
#include "serialization/schema/report.h"
#include "serialization/write_json.h"
#include "support/printers/preset_document_printer.h"
#include "support/printers/schema_report_printer.h"
#include "support/printers/song_document_printer.h"

#include <cppspec.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace deluge::project;
using deluge::serialization::parseJson;
using deluge::serialization::Value;
using deluge::serialization::write_json;
namespace sch = deluge::serialization::schema;
namespace plugin = deluge::plugin;

namespace {
const CodecPlugins& plugins() {
	static const CodecPlugins held = test::test_plugins();
	return held;
}
constexpr std::string_view kFirmware = "c2.0.0-dev";

const plugin::ParamNaming& instrument_naming() {
	return *plugin::naming_for(plugins().namings, plugin::kDelugeInstrument);
}

plugin::ParamId param(std::string_view name) {
	return std::ranges::find(instrument_naming().params, name, &plugin::ParamInfo::file_name)->id;
}

plugin::ParamId route(std::string_view key) {
	return *plugins().instruments.route_of_key(key);
}

SongDocument legacy_song() {
	return *decode_song(*deluge::serialization::parseXml(R"(<song inputTickMagnitude="2">
	    <instruments>
	        <sound id="1" presetName="LEAD"><osc1 type="square"/><defaultParams/></sound>
	        <kit id="2" presetName="KIT"><soundSources><sound id="5" name="KICK"><osc1 type="sample"/><defaultParams/></sound></soundSources><defaultParams/></kit>
	    </instruments>
	    <sessionClips>
	        <instrumentClip id="10" name="A"><noteRows><noteRow y="60"/></noteRows></instrumentClip>
	    </sessionClips>
	</song>)"),
	                    SongSource::MainXml, plugins());
}

void add_node(DocAutoParam& lane, int32_t pos, bool interpolated, int64_t offset) {
	ParamNodeVector& nodes = lane.write_nodes();
	RelativeParamNode& node = *nodes.tryGet(*nodes.insertSorted(pos, true));
	node.set_offset(offset);
	node.set_interpolated(interpolated);
}

/// The song with the records the clean format's param state is described by: the sound's clipless set holding a
/// lane with automation, a cable and its depth, expression, an arp lane and CCs; its baselines a param, a unipolar
/// route and a CC.
SongDocument layered_song() {
	const DefaultWriteScope scope{LaneWrite::Load};
	SongDocument song = legacy_song();
	DocParamManager& set = *song.backed_params.find(OwnerId::instrument(1), std::nullopt);
	DocAutoParam& lpf = *set.findEngineParam(param("lpfFrequency"));
	lpf.clip_offset = 100123;
	add_node(lpf, 96, true, -536870912);
	set.cables = {{.depth = route("pitch.lfo1"), .polarity = 1}};
	set.cable_depths = {{.depth = route("pitch.lfo1"), .amount = {}}};
	set.cable_depths.front().amount.clip_offset = 7;
	set.expression = DocParamSet{.first = plugin::ParamId{0}, .params = std::vector<DocAutoParam>(3)};
	add_node(set.expression->params[0], 0, false, 3);
	if (!set.arp) {
		set.arp = DocParamSet{.first = plugin::ParamId{0}, .params = std::vector<DocAutoParam>(16)};
	}
	set.arp->params[0].clip_offset = 2;
	set.midi_params = {{.cc = 74, .param = {}}, {.cc = 1, .param = {}}};
	set.midi_params.front().param.clip_offset = 4;
	const auto table = song.baselines.by_owner.write(OwnerId::instrument(1));
	table->params[param("lpfFrequency")] = 123;
	table->routes[route("pitch.lfo1")] = {.amount = 5, .polarity = 0};
	table->ccs[74] = 9;
	return song;
}

std::string written(const SongDocument& song) {
	return write_json(encode_clean(song, kFirmware, plugins()));
}

const Value& sound_output(const Value& root) {
	return root.find("song")->find("outputs")->items().front();
}

/// @p text with @p replacement in place of @p from's first occurrence.
std::string replaced(std::string text, std::string_view from, std::string_view replacement) {
	text.replace(text.find(from), from.size(), replacement);
	return text;
}

/// A random set over the sound's clipless set: its lanes, cables and their depths, expression, arp and CCs.
DocParamManager generated_set(const DocParamManager& start, uint32_t seed) {
	const DefaultWriteScope scope{LaneWrite::Load};
	std::mt19937 random{seed};
	const auto chance = [&](int in) { return std::uniform_int_distribution<int>{0, in - 1}(random) == 0; };
	const auto value = [&] {
		return std::uniform_int_distribution<int64_t>{-(int64_t{1} << 40), int64_t{1} << 40}(random);
	};
	const auto fill = [&](DocAutoParam& lane) {
		if (chance(3)) {
			lane.clip_offset = value();
		}
		if (chance(4)) {
			int32_t pos = 0;
			for (int i = std::uniform_int_distribution<int>{1, 5}(random); i > 0; --i) {
				pos += std::uniform_int_distribution<int32_t>{1, 500}(random);
				add_node(lane, pos, chance(2), value());
			}
		}
	};
	DocParamManager set = start;
	for (std::optional<DocParamSet>& block : set.engine_params) {
		if (block) {
			for (DocAutoParam& lane : block->params) {
				DocAutoParam fresh;
				fresh.absolute_nodes = lane.absolute_nodes;
				lane = fresh;
				fill(lane);
			}
		}
	}
	set.cables.clear();
	set.cable_depths.clear();
	for (std::string_view key : {"pitch.lfo1", "lpfFrequency.envelope2", "volume.velocity"}) {
		if (chance(2)) {
			set.cables.push_back({.depth = route(key), .polarity = static_cast<uint8_t>(chance(2) ? 0 : 1)});
			fill(set.cable_depths.emplace_back(DocCableDepth{.depth = route(key), .amount = {}}).amount);
		}
	}
	set.expression.reset();
	if (chance(2)) {
		set.expression = DocParamSet{.first = plugin::ParamId{0}, .params = std::vector<DocAutoParam>(3)};
		std::ranges::for_each(set.expression->params, fill);
	}
	if (set.arp) {
		std::ranges::for_each(set.arp->params, [&](DocAutoParam& lane) {
			lane = {};
			fill(lane);
		});
	}
	set.midi_params.clear();
	for (uint8_t cc = 0; cc < 128; cc += 37) {
		fill(set.midi_params.emplace_back(DocMidiParam{.cc = cc, .param = {}}).param);
	}
	return set;
}

std::string fixture(std::string_view name) {
	std::ifstream in{std::string{DELUGE_LAYERED_SAVES} + "/" + std::string{name}};
	std::stringstream text;
	text << in.rdbuf();
	return text.str();
}
} // namespace

// clang-format off
describe param_schema("the param state in the clean format", ${
	it("writes each owner's baselines and its set on the record that owns them, and reads them back", _ {
		const SongDocument song = layered_song();
		const Value root = *parseJson(written(song));
		const Value& output = sound_output(root);
		const Value& lpf = *output.find("ownParams")->find("lanes")->find("lpfFrequency");
		expect(lpf.find("clipOffset")->str()).to_equal(std::string{"100123"});
		expect(write_json(*lpf.find("nodes"))).to_equal(write_json(*parseJson("[[96, 1, -536870912]]")));
		const Value& set = *output.find("ownParams");
		expect(write_json(*set.find("cables"))).to_equal(write_json(*parseJson(R"([{"route": "pitch.lfo1", "polarity": "bipolar"}])")));
		expect(set.find("cableDepths")->find("pitch.lfo1")->find("clipOffset")->str()).to_equal(std::string{"7"});
		expect(write_json(*set.find("expression"))).to_equal(write_json(*parseJson(R"({"pitchBend": {"nodes": [[0, 0, 3]]}})")));
		expect(set.find("arp")->find("arpeggiatorGate")->find("clipOffset")->str()).to_equal(std::string{"2"});
		expect(write_json(*set.find("midi"))).to_equal(write_json(*parseJson(R"([{"cc": 74, "lane": {"clipOffset": 4}}, {"cc": 1}])")));
		const Value& baselines = *output.find("baselines");
		expect(baselines.find("params")->find("lpfFrequency")->str()).to_equal(std::string{"123"});
		expect(write_json(*baselines.find("routes"))).to_equal(write_json(*parseJson(R"({"pitch.lfo1": {"amount": 5, "polarity": "unipolar"}})")));
		expect(write_json(*baselines.find("ccs"))).to_equal(write_json(*parseJson(R"([{"cc": 74, "value": 9}])")));

		const auto back = decode_clean(root, plugins());
		expect(back).to_have_value();
		expect(back->value).to_equal(song);
		expect(back->report.notes).to_equal(std::vector<sch::LoadNote>{});
		expect(written(back->value)).to_equal(written(song));
	});

	it("round-trips the firmware's layered saves", _ {
		for (std::string_view name : {"SYNTH_LAYERED.json", "CABLES_LAYERED.json", "MIDI_LAYERED.json", "AUDIO_LAYERED.json", "TEMPO_LAYERED.json"}) {
			const SongDocument song = *decode_song(*parseJson(fixture(name)), SongSource::NextJson, plugins());
			const auto back = decode_clean(*parseJson(written(song)), plugins());
			expect(back).to_have_value();
			expect(back->value).to_equal(song);
			// The songs' other unknown keys (a section's colour) are no param state's
			expect(std::ranges::none_of(back->report.notes, [](const sch::LoadNote& note) {
				return note.path.find("arams") != std::string::npos || note.path.find("baselines") != std::string::npos;
			})).to_equal(true);
		}
	});

	it("keeps a clip's set and the main keys its record keeps apart", _ {
		SongDocument song = legacy_song();
		Value kept = Value::makeMap();
		kept.set("saturation", Value::makeNumber(5));
		song.clips.at(10).extras.keep(std::string{kClipParamsKey}, std::move(kept));
		DocParamManager& set = song.clip_params.getOrCreate(10);
		set.midi_params = {{.cc = 74, .param = {}}};
		set.midi_params.front().param.clip_offset = 4;
		const auto back = decode_clean(*parseJson(written(song)), plugins());
		expect(back).to_have_value();
		expect(back->value).to_equal(song);
	});

	it("keeps a lane name the plugin does not know in the set, and writes it back", _ {
		const std::string text = written(layered_song());
		const std::size_t lanes = text.find("\"lanes\"", text.find("\"ownParams\""));
		const std::string planted =
		    std::string{text}.insert(text.find('{', lanes) + 1, R"("futureParam": {"clipOffset": 3}, )");
		const auto back = decode_clean(*parseJson(planted), plugins());
		expect(back).to_have_value();
		const DocParamManager& set = *back->value.backed_params.find(OwnerId::instrument(1), std::nullopt);
		expect(set.extras.holds("lanes")).to_equal(true);
		expect(back->report.notes.size()).to_equal(std::size_t{1});
		expect(back->report.notes.front().kind).to_equal(sch::LoadNote::Kind::UnknownKeyKept);
		const Value again = *parseJson(written(back->value));
		expect(sound_output(again).find("ownParams")->find("lanes")->find("futureParam")->find("clipOffset")->str())
		    .to_equal(std::string{"3"});
	});

	it("fails a clip offset that is not a whole number at its path", _ {
		const std::string text = replaced(written(layered_song()), "100123", "1.5");
		const auto back = decode_clean(*parseJson(text), plugins());
		expect(back.has_value()).to_equal(false);
		expect(back.error().path).to_equal(std::string{"song/outputs/0/ownParams/lanes/lpfFrequency/clipOffset"});
	});

	it("leaves a lane holding a value past 2^52 unheld, and reports it", _ {
		const std::string text = replaced(written(layered_song()), "100123", "4503599627370497");
		const auto back = decode_clean(*parseJson(text), plugins());
		expect(back).to_have_value();
		const DocParamManager& set = *back->value.backed_params.find(OwnerId::instrument(1), std::nullopt);
		expect(held(*set.findEngineParam(param("lpfFrequency")))).to_equal(false);
		expect(back->report.notes).to_equal(std::vector<sch::LoadNote>{
		    {.kind = sch::LoadNote::Kind::ValueDropped, .path = "song/outputs/0/ownParams/lanes/lpfFrequency/clipOffset"}});
	});

	it("round-trips generated sets", _ {
		const SongDocument start = legacy_song();
		for (uint32_t seed = 1; seed <= 40; ++seed) {
			SongDocument song = start;
			DocParamManager& set = *song.backed_params.find(OwnerId::instrument(1), std::nullopt);
			set = generated_set(set, seed);
			const auto back = decode_clean(*parseJson(written(song)), plugins());
			expect(back).to_have_value();
			expect(back->value).to_equal(song);
		}
	});

	it("carries an output's and its drums' baselines and clipless sets into a preset", _ {
		SongDocument song = layered_song();
		{
			const DefaultWriteScope scope{LaneWrite::Load};
			song.baselines.by_owner.write(OwnerId::drum(5))->params[param("lpfFrequency")] = 77;
			song.backed_params.find(OwnerId::drum(5), std::nullopt)->findEngineParam(param("lpfResonance"))->clip_offset = 8;
		}
		const PresetDocument preset = extract_preset(song, 2);
		expect(preset.baselines.param(OwnerId::drum(5), param("lpfFrequency"))).to_equal(77);
		const DocParamManager* drum_set = preset.backed_params.find(OwnerId::drum(5), std::nullopt);
		expect(drum_set).not_().to_be_null();
		if (drum_set != nullptr) {
			expect(*drum_set).to_equal(*song.backed_params.find(OwnerId::drum(5), std::nullopt));
		}
		expect(preset.backed_params.find(OwnerId::instrument(2), std::nullopt) != nullptr)
		    .to_equal(song.backed_params.find(OwnerId::instrument(2), std::nullopt) != nullptr);
		const auto back = decode_preset_clean(*parseJson(write_json(encode_preset_clean(preset, 2, kFirmware, plugins()))), plugins());
		expect(back).to_have_value();
		expect(back->value).to_equal(preset);
	});
});
// clang-format on

int param_schema_spec(int argc, char** const argv) {
	return CppSpec::parse(argc, argv).add_specs(param_schema).exec().is_success() ? EXIT_SUCCESS : EXIT_FAILURE;
}
