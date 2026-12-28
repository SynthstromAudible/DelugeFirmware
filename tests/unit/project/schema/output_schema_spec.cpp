#include "controls_test_plugins.h"
#include "effects/plugin.h"
#include "plugin/types/sync.h"
#include "project/controller_mapping.h"
#include "project/document.h"
#include "project/parts.h"
#include "project/schema/output_schema.h"
#include "project/schema/plugin_nodes.h"
#include "project/song_codec.h"
#include "serialization/parse_json.h"
#include "serialization/parse_xml.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_codec.h"
import deluge.serialization.value;
#include "serialization/write_json.h"
#include "support/printers/schema_report_printer.h"
#include "support/printers/song_document_printer.h"
#include "support/schema/generator.h"
#include "support/schema/round_trip.h"

#include <cstdint>
#include <cstdlib>

#include <array>
#include <string>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::project;
using namespace deluge::project::schema;
using deluge::serialization::parse_json;
using deluge::serialization::Value;
using deluge::serialization::write_json;
namespace sch = deluge::serialization::schema;

namespace {
inline constexpr std::array kOutputsOnlyFields{kOutputsField};
inline constexpr sch::RecordDesc kOutputsOnlyDesc = sch::closed_record<kOutputsOnlyFields>("outputsOnly");
inline constexpr sch::Schema<SongDocument> kOutputsOnly{&kOutputsOnlyDesc};

const CodecPlugins& plugins() {
	static const CodecPlugins held = test::test_plugins();
	return held;
}

/// A song read from @p xml by the legacy decoder: outputs whose instrument and chain states are real.
SongDocument legacy(std::string_view xml) {
	return *decode_song(*deluge::serialization::parse_xml(xml), SongSource::MainXml, plugins());
}

SongDocument through_clean(const SongDocument& song) {
	const CleanContext clean{&plugins(), song.transport.input_tick_magnitude()};
	const Value written = sch::encode(kOutputsOnly, song, clean);
	return sch::decode(kOutputsOnly, *parse_json(write_json(written)), clean)->value;
}

/// The keys of @p map, in order.
std::vector<std::string> keys_of(const Value& map) {
	std::vector<std::string> found;
	for (const auto& [key, value] : map.entries()) {
		found.push_back(key);
	}
	return found;
}

/// A plugin node of @p version holding @p entries, relative to @p tick_magnitude.
Value node_of(int64_t version, int32_t tick_magnitude, const Value& entries) {
	Value node = Value::make_map();
	node.set("version", Value::make_integer(version));
	node.set("tickMagnitude", Value::make_integer(tick_magnitude));
	node.set("entries", entries);
	return node;
}

/// @p written (an outputs-only document of one output) with that output's @p key set to @p value.
Value with_output_entry(const Value& written, std::string_view key, const Value& value) {
	Value output = written.find("outputs")->items()[0];
	output.replace_or_append(key, value);
	Value outputs = Value::make_array();
	outputs.append(output);
	Value root = Value::make_map();
	root.set("outputs", outputs);
	return root;
}

constexpr std::string_view kLead =
    R"(<song><instruments><sound id="1" presetName="LEAD"><osc1 type="square"/></sound></instruments></song>)";
} // namespace

// clang-format off
describe output_schema("the outputs' schema", ${
	it("round-trips one output of every kind, a kit's drums of every kind among them", _ {
		const SongDocument song = legacy(R"(<song inputTickMagnitude="1"><instruments>
		    <sound id="1" presetName="LEAD" colour="3"><osc1 type="square"/><arpeggiator arpMode="arp" numOctaves="3"/></sound>
		    <kit id="2" presetName="KIT"><soundSources>
		        <sound id="5" name="KICK"><osc1 type="sample"/></sound>
		        <midiOutput id="6" name="M" channel="2" note="40"/>
		        <gateOutput id="7" name="G" channel="1"/>
		    </soundSources></kit>
		    <audioTrack id="3" name="VOX" mode="Looper/FX" inputChannel="left"/>
		    <midiChannel id="4" channel="9" suffix="2"/>
		    <cvChannel id="8" channel="1" cv2Source="2"/>
		</instruments></song>)");
		expect(song.output_order.size()).to_equal(std::size_t{5});
		const SongDocument back = through_clean(song);
		expect(back.output_order).to_equal(song.output_order);
		expect(back.outputs).to_equal(song.outputs);
		expect(back.drums).to_equal(song.drums);
	});

	it("writes each output as a record of its kind, an instrument as its plugin node", _ {
		const SongDocument song = legacy(R"(<song><instruments><sound id="1" presetName="LEAD"><osc1 type="square"/></sound></instruments></song>)");
		const CleanContext clean{&plugins(), song.transport.input_tick_magnitude()};
		const Value written = sch::encode(kOutputsOnly, song, clean);
		const Value& sound = written.find("outputs")->items()[0];
		expect(sound.find("kind")->str()).to_equal(std::string{"sound"});
		expect(sound.find("instrument")->find("plugin")->str()).to_equal(std::string{"deluge.instrument"});
		const Value& state = *sound.find("instrument")->find("state");
		expect(state.find("version")->str()).to_equal(std::to_string(kInstrumentStateVersion));
		expect(state.find("entries")->is_map()).to_equal(true);
	});

	it("decodes an instrument whose state comes before its plugin id", _ {
		const SongDocument song = legacy(R"(<song><instruments><sound id="1" presetName="LEAD"><osc1 type="square"/></sound></instruments></song>)");
		const CleanContext clean{&plugins(), song.transport.input_tick_magnitude()};
		const Value written = sch::encode(kOutputsOnly, song, clean);
		const Value& slot = *written.find("outputs")->items()[0].find("instrument");
		Value reordered = Value::make_map();
		for (const auto& [key, value] : slot.entries()) {
			if (key != "plugin") {
				reordered.set(key, value);
			}
		}
		reordered.set("plugin", *slot.find("plugin"));
		Value sound = written.find("outputs")->items()[0];
		sound.replace_or_append("instrument", reordered);
		Value outputs = Value::make_array();
		outputs.append(sound);
		Value root = Value::make_map();
		root.set("outputs", outputs);
		const auto back = sch::decode(kOutputsOnly, *parse_json(write_json(root)), clean);
		expect(back->report.notes.size()).to_equal(std::size_t{0});
		expect(back->value.outputs.at(1).instrument->state.has_value()).to_be_true();
		expect(back->value.outputs.at(1).instrument).to_equal(song.outputs.at(1).instrument);
	});

	it("keeps an instrument no plugin reads, and writes it back", _ {
		const CleanContext clean{&plugins(), 1};
		const auto back = sch::decode(kOutputsOnly, *parse_json(R"({"outputs": [{"kind": "sound", "id": 1,
		    "instrument": {"plugin": "acme.synth", "routing": {"sideChainSend": 0, "midiChannel": null, "midiNote": null},
		                   "state": {"version": 3, "tickMagnitude": 1, "entries": {"wobble": 9}}}}]})"), clean);
		expect(back).to_have_value();
		expect(back->report.notes).to_equal(std::vector<sch::LoadNote>{
		    {sch::LoadNote::Kind::PluginStateKept, "outputs/0/instrument/state"}});
		const Value again = sch::encode(kOutputsOnly, back->value, clean);
		const Value& state = *again.find("outputs")->items()[0].find("instrument")->find("state");
		expect(state.find("entries")->find("wobble")->str()).to_equal(std::string{"9"});
	});

	it("refuses two drums with one id across kits", _ {
		const CleanContext clean{&plugins(), 1};
		const auto back = sch::decode(kOutputsOnly, *parse_json(R"({"outputs": [
		    {"kind": "kit", "id": 1, "drums": [{"kind": "gateOutput", "id": 5}]},
		    {"kind": "kit", "id": 2, "drums": [{"kind": "gateOutput", "id": 5}]}]})"), clean);
		expect(back.error()).to_equal(sch::LoadError{sch::LoadError::Kind::DuplicateId, "outputs/1/drums/0"});
	});

	it("writes an instrument's node by its schema, at version 2", _ {
		const SongDocument song = legacy(kLead);
		const CleanContext clean{&plugins(), song.transport.input_tick_magnitude()};
		const Value written = sch::encode(kOutputsOnly, song, clean);
		const Value& state = *written.find("outputs")->items()[0].find("instrument")->find("state");
		expect(state.find("version")->str()).to_equal(std::string{"2"});
		expect(keys_of(*state.find("entries"))).to_equal(std::vector<std::string>{"plays", "recall"});
	});

	it("round-trips a legacy song whose sync types, voice limit and priority lie outside their sets", _ {
		const SongDocument song = legacy(R"(<song><instruments>
		    <sound id="1" presetName="LEAD" maxVoices="0" voicePriority="5"><osc1 type="square"/><lfo1 syncType="1"/>
		        <delay syncType="3"/><sidechain syncType="4"/><arpeggiator arpMode="arp" syncType="2"/></sound>
		    <audioTrack id="3" name="VOX" mode="Looper/FX" inputChannel="left"><delay syncType="7"/></audioTrack>
		    </instruments></song>)");
		const CleanContext clean{&plugins(), song.transport.input_tick_magnitude()};
		const auto back = sch::decode(kOutputsOnly, *parse_json(write_json(sch::encode(kOutputsOnly, song, clean))), clean);
		expect(back).to_have_value();
		if (!back) {
			return;
		}
		expect(back->report.notes).to_equal(std::vector<sch::LoadNote>{});
		expect(back->value.outputs).to_equal(song.outputs);
	});

	it("keeps a version-1 instrument node whole, noting it, and writes it back unchanged", _ {
		const SongDocument song = legacy(kLead);
		const CleanContext clean{&plugins(), song.transport.input_tick_magnitude()};
		const InstrumentSlot& slot = *song.outputs.at(1).instrument;
		Value entries = Value::make_map();
		plugins().instruments.encode(slot.state, entries, slot.tick_magnitude);
		entries.set("aKeyNoCodecReads", Value::make_integer(7));
		const Value v1 = node_of(1, slot.tick_magnitude, entries);
		const Value written = sch::encode(kOutputsOnly, song, clean);
		Value instrument = *written.find("outputs")->items()[0].find("instrument");
		instrument.replace_or_append("state", v1);
		const auto back = sch::decode(kOutputsOnly, with_output_entry(written, "instrument", instrument), clean);
		expect(back).to_have_value();
		expect(back->report.notes).to_equal(std::vector<sch::LoadNote>{
		    {sch::LoadNote::Kind::PluginVersionDiffers, "outputs/0/instrument/state"}});
		const Value again = sch::encode(kOutputsOnly, back->value, clean);
		expect(*again.find("outputs")->items()[0].find("instrument")->find("state")).to_equal(v1);
	});

	it("keeps a version-1 chain whole, noting it, and writes it back unchanged", _ {
		const SongDocument song = legacy(
		    R"(<song><instruments><audioTrack id="3" name="VOX" mode="Looper/FX" inputChannel="left"/></instruments></song>)");
		const CleanContext clean{&plugins(), song.transport.input_tick_magnitude()};
		const Value written = sch::encode(kOutputsOnly, song, clean);
		const auto& chain = payload_of(song.outputs.at(3).effects);
		expect(chain.has_value()).to_be_true();
		Value entries = Value::make_map();
		plugins().chains.encode(*chain, entries, clean.tick_magnitude);
		const Value v1 = node_of(1, clean.tick_magnitude, entries);
		const auto back = sch::decode(kOutputsOnly, with_output_entry(written, "effects", v1), clean);
		expect(back).to_have_value();
		expect(back->report.notes).to_equal(std::vector<sch::LoadNote>{
		    {sch::LoadNote::Kind::PluginVersionDiffers, "outputs/0/effects"}});
		const Value again = sch::encode(kOutputsOnly, back->value, clean);
		expect(*again.find("outputs")->items()[0].find("effects")).to_equal(v1);
	});

	it("reads a chain node silent on its delay's sync level at the song's default for it", _ {
		const SongDocument song = legacy(R"(<song inputTickMagnitude="1"><instruments>
		    <audioTrack id="3" name="VOX" mode="Looper/FX" inputChannel="left"/></instruments></song>)");
		const CleanContext clean{&plugins(), song.transport.input_tick_magnitude()};
		const Value written = sch::encode(kOutputsOnly, song, clean);
		const auto back = sch::decode(
		    kOutputsOnly, with_output_entry(written, "effects", node_of(2, 1, Value::make_map())), clean);
		expect(back).to_have_value();
		if (!back) {
			return;
		}
		const auto& chain = payload_of(back->value.outputs.at(3).effects);
		const auto* states = chain ? chain->effects.as<deluge::effects::DelugeEffects>() : nullptr;
		expect(states != nullptr ? states->delay.sync_level : deluge::plugin::SyncLevel::None)
		    .to_equal(deluge::plugin::SyncLevel::SixtyFourth); // 8 - tick magnitude, as the firmware's song defaults
	});

	it("keeps the node of an instrument slot another Deluge plugin plays", _ {
		const CleanContext clean{&plugins(), 1};
		const auto back = sch::decode(kOutputsOnly, *parse_json(R"({"outputs": [{"kind": "sound", "id": 1,
		    "instrument": {"plugin": "deluge.float", "routing": {"sideChainSend": 0, "midiChannel": null, "midiNote": null},
		                   "state": {"version": 2, "tickMagnitude": 1, "entries": {"layers": 2}}}}]})"), clean);
		expect(back).to_have_value();
		expect(back->report.notes).to_equal(std::vector<sch::LoadNote>{
		    {sch::LoadNote::Kind::PluginStateKept, "outputs/0/instrument/state"}});
	});

	it("waits for the plugin id of a slot read onto a song that already plays the Deluge instrument there", _ {
		const CleanContext clean{&plugins(), 1};
		const auto back = sch::decode(kOutputsOnly, *parse_json(R"({"outputs": [{"kind": "sound", "id": 1,
		    "instrument": {"state": {"version": 2, "tickMagnitude": 1, "entries": {"layers": 2}}, "plugin": "deluge.float",
		                   "routing": {"sideChainSend": 0, "midiChannel": null, "midiNote": null}}}]})"), clean, legacy(kLead));
		expect(back).to_have_value();
		expect(back->report.notes).to_equal(std::vector<sch::LoadNote>{
		    {sch::LoadNote::Kind::PluginStateKept, "outputs/0/instrument/state"}});
	});

	it("round-trips an FM synth beside a kit", _ {
		const SongDocument song = legacy(R"(<song inputTickMagnitude="2"><instruments>
		    <sound id="1" presetName="FM" mode="fm"><modulator1 transpose="5"/><lfo1 syncLevel="4"/></sound>
		    <kit id="2" presetName="KIT"><soundSources><sound id="5" name="KICK"><osc1 type="sample"/></sound></soundSources></kit>
		</instruments></song>)");
		const SongDocument back = through_clean(song);
		expect(back.outputs).to_equal(song.outputs);
		expect(back.drums).to_equal(song.drums);
	});

	it("round-trips generated outputs", _ {
		const CleanContext clean{&plugins(), 1};
		for (uint32_t seed = 1; seed <= 200; ++seed) {
			const auto checked = sch::test::round_trip(kOutputsOnly, sch::test::Generator{seed}.record(kOutputsOnlyDesc), clean);
			expect(checked.error_or(std::string{})).to_equal(std::string{});
		}
	});
});
// clang-format on

DELUGE_SPEC(output_schema_spec, output_schema)
