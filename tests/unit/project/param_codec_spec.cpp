#include "controls_test_plugins.h"
#include "host/chains/naming.h"
#include "host/chains/params.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/naming.h"
#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "project/automation_codec.h"
#include "project/controller_mapping.h"
#include "project/param_automation.h"
#include "project/param_codec.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/timeline_limits.h"
#include "serialization/parse_xml.h"

#include <cstdint>
#include <cstdlib>
#include <optional>

#include "support/spec_main.h"
#include <cppspec.hpp>

import deluge.instruments.classic.params;
import deluge.serialization.version;
import deluge.serialization.value;
import deluge.note_devices.arp.params;

using namespace deluge::project;
using deluge::serialization::Value;
namespace ip = deluge::instruments::classic::params;
namespace gp = deluge::host::chains::param;

namespace {

Value element_of(const char* xml, const char* name) {
	return *deluge::serialization::parse_xml(xml)->find(name);
}

/// A sound's store read from @p xml's @p name element, with an arp when @p with_arp.
DocParamManager sound_store(const char* xml, const char* name, bool with_arp,
                            int32_t up_to = deluge::project::kMaxSequenceLength) {
	static const CodecPlugins plugins = test::test_plugins();
	const ParamRead read{.naming = &deluge::instruments::classic::kNaming,
	                     .arp =
	                         with_arp ? std::optional{deluge::note_devices::arp::params::Owner::Sound} : std::nullopt,
	                     .up_to = up_to,
	                     .plugins = &plugins};
	DocParamManager store = new_store(read);
	(void)decode_params(element_of(xml, name), read, store).value();
	return store;
}

int32_t base_of(DocParamManager& store, deluge::plugin::ParamId id) {
	return base_value(0, *store.findEngineParam(id));
}

} // namespace

// clang-format off
describe param_codec("a param element read into a store", ${
	it("reads a sound's flat and group attributes, every other lane at its start", _ {
		DocParamManager store = sound_store(
		    R"(<soundParams volume="0x40000000" lpfFrequency="5" portamento="9"><envelope1 attack="7"/></soundParams>)",
		    "soundParams", false);
		expect(store.plugin).to_equal(deluge::plugin::kDelugeInstrument);
		expect(base_of(store, ip::kVolumePostFX)).to_equal(0x40000000);
		expect(base_of(store, ip::kLpfFrequency)).to_equal(5);
		expect(base_of(store, ip::kEnv1Attack)).to_equal(7);
		expect(base_of(store, ip::kPortamento)).to_equal(9);
		const deluge::plugin::ParamInfo* pan =
		    deluge::plugin::find_param(deluge::instruments::classic::params::kParams, ip::kPan);
		expect(base_of(store, ip::kPan)).to_equal(pan->default_value);
	});

	it("reads the arp's attributes into the arp where the owner has one, and drops them where not", _ {
		DocParamManager with = sound_store(R"(<soundParams arpeggiatorGate="9"/>)", "soundParams", true);
		expect(base_value(0, *with.arp->find(deluge::note_devices::arp::params::kGate))).to_equal(9);
		DocParamManager without = sound_store(R"(<soundParams arpeggiatorGate="9"/>)", "soundParams", false);
		expect(without.arp.has_value()).to_be_false();
	});

	it("reads a sound's cables as their depths' lanes", _ {
		DocParamManager store = sound_store(R"(<soundParams><patchCables>
		    <patchCable source="lfo1" destination="pitch" amount="0x20000000"/></patchCables></soundParams>)",
		    "soundParams", false);
		expect(store.cable_depths.size()).to_equal(std::size_t{1});
		expect(store.cable_depths[0].depth)
		    .to_equal(*deluge::instruments::classic::cable_depth_id(deluge::instruments::classic::PatchSource::LfoGlobal1,
		                                                            ip::kPitch));
		expect(base_value(0, store.cable_depths[0].amount)).to_equal(0x20000000);
	});

	it("reads a host chain's groups with its own names, and a kit's arp rate", _ {
		const ParamRead read{.naming = &deluge::host::chains::kNaming, .arp = deluge::note_devices::arp::params::Owner::Kit,
		                     .up_to = deluge::project::kMaxSequenceLength, .plugins = nullptr};
		DocParamManager store = new_store(read);
		(void)decode_params(element_of(R"(<kitParams arpeggiatorRate="3"><delay rate="11"/><lpf frequency="12"/></kitParams>)",
		                         "kitParams"),
		              read, store).value();
		expect(store.plugin).to_equal(deluge::plugin::kGlobalEffectable);
		expect(base_of(store, gp::kDelayRate)).to_equal(11);
		expect(base_of(store, gp::kLpfFrequency)).to_equal(12);
		expect(base_value(0, *store.arp->find(deluge::note_devices::arp::params::kRate))).to_equal(3);
	});

	it("holds a host chain's tempo automation absolute, in a new store and after a read", _ {
		const ParamRead read{.naming = &deluge::host::chains::kNaming, .arp = std::nullopt,
		                     .up_to = deluge::project::kMaxSequenceLength, .plugins = nullptr};
		DocParamManager store = new_store(read);
		expect(store.findEngineParam(gp::kTempo)->absolute_nodes).to_equal(true);
		expect(store.findEngineParam(gp::kDelayRate)->absolute_nodes).to_equal(false);
		(void)decode_params(element_of(R"(<songParams tempo="0x)" "00000000" "00000005" "00000010" "00000006" R"("/>)",
		                               "songParams"),
		                    read, store)
		    .value();
		const DocAutoParam& tempo = *store.findEngineParam(gp::kTempo);
		expect(tempo.absolute_nodes).to_equal(true);
		expect(tempo.nodes().size()).to_equal(std::size_t{1});
		expect(tempo.nodes()[0].offset()).to_equal(node_value(0, tempo, tempo.nodes()[0]));
	});

	it("reads #5425's layered groups: each param's clip value and its nodes' offsets from it", _ {
		DocParamManager store = sound_store(R"(<soundParams><layeredPatchedParams lpfFrequency="1:w)"
		                                    "00000000" "80000000" "80000010" "0000000A"
		                                    R"("/><layeredUnpatchedParams portamento="1:00000009"/></soundParams>)",
		                                    "soundParams", false);
		const DocAutoParam& lpf = *store.findEngineParam(ip::kLpfFrequency);
		expect(lpf.clip_offset).to_equal(int64_t{1} << 31); // wider than a word: kept whole
		expect(lpf.nodes().size()).to_equal(std::size_t{1});
		if (lpf.nodes().size() == 1) {
			expect(lpf.nodes()[0].pos).to_equal(16);
			expect(lpf.nodes()[0].offset()).to_equal(int64_t{10});
			expect(lpf.nodes()[0].interpolated()).to_equal(true);
		}
		expect(base_of(store, ip::kPortamento)).to_equal(9);
	});

	it("leaves a param an unreadable layered string names at its start, and reads the next", _ {
		DocParamManager store = sound_store(
		    R"(<soundParams><layeredPatchedParams lpfFrequency="2:00000005" volume="1:00000007"/></soundParams>)",
		    "soundParams", false);
		const deluge::plugin::ParamInfo* lpf =
		    deluge::plugin::find_param(deluge::instruments::classic::params::kParams, ip::kLpfFrequency);
		expect(base_of(store, ip::kLpfFrequency)).to_equal(lpf->default_value);
		expect(base_of(store, ip::kVolume)).to_equal(7); // a layered group names params by file name: the patched volume
	});

	it("reads a layered tempo's nodes into its absolute lane", _ {
		const ParamRead read{.naming = &deluge::host::chains::kNaming, .arp = std::nullopt,
		                     .up_to = deluge::project::kMaxSequenceLength, .plugins = nullptr};
		DocParamManager store = new_store(read);
		(void)decode_params(element_of(R"(<songParams><layeredUnpatchedParams tempo="1:00002EE0)" "00000000"
		                               "00000BB8" R"("/></songParams>)",
		                               "songParams"),
		                    read, store)
		    .value();
		const DocAutoParam& tempo = *store.findEngineParam(gp::kTempo);
		expect(tempo.absolute_nodes).to_equal(true);
		expect(clip_value(0, tempo)).to_equal(int64_t{12000});
		expect(tempo.nodes().size()).to_equal(std::size_t{1});
		if (tempo.nodes().size() == 1) {
			expect(node_value(0, tempo, tempo.nodes()[0])).to_equal(int64_t{15000});
		}
	});

	it("passes over a layered patched group outside a sound, as the engine does", _ {
		// Only a sound has patched params: a kit's or audio track's `layeredPatchedParams` is not read
		const ParamRead read{.naming = &deluge::host::chains::kNaming, .arp = std::nullopt,
		                     .up_to = deluge::project::kMaxSequenceLength, .plugins = nullptr};
		DocParamManager store = new_store(read);
		const int32_t start = base_value(0, *store.findEngineParam(gp::kVolume));
		(void)decode_params(element_of(R"(<kitParams><layeredPatchedParams volume="1:00000005"/></kitParams>)", "kitParams"),
		                    read, store)
		    .value();
		expect(base_value(0, *store.findEngineParam(gp::kVolume))).to_equal(start);
		(void)decode_params(
		    element_of(R"(<kitParams><layeredUnpatchedParams volume="1:00000007"/></kitParams>)", "kitParams"), read,
		    store)
		    .value();
		expect(base_value(0, *store.findEngineParam(gp::kVolume))).to_equal(7);
	});

	it("reads a plain attribute holding a layered string, and our JSON's layered lane", _ {
		DocParamManager store = sound_store(R"(<soundParams portamento="1:00000009"/>)", "soundParams", false);
		expect(base_of(store, ip::kPortamento)).to_equal(9);
		DocAutoParam lane = decode_automation("0x00000000" "00000005" "80000010", 384).value();
		lane.clip_offset = int64_t{1} << 40;
		Value element = Value::make_map();
		element.set("lpfFrequency", encode_layered_lane(lane, true));
		static const CodecPlugins plugins = test::test_plugins();
		const ParamRead read{.naming = &deluge::instruments::classic::kNaming, .arp = std::nullopt,
		                     .up_to = deluge::project::kMaxSequenceLength, .plugins = &plugins};
		DocParamManager json = new_store(read);
		(void)decode_params(element, read, json).value();
		const DocAutoParam& lpf = *json.findEngineParam(ip::kLpfFrequency);
		expect(lpf.clip_offset).to_equal(int64_t{1} << 40);
		expect(lpf.nodes().size()).to_equal(std::size_t{1});
		if (lpf.nodes().size() == 1) {
			expect(lpf.nodes()[0].offset()).to_equal(lane.nodes()[0].offset());
		}
	});

	it("reads a #5425 CC's valueLayered and a dimension's layered name", _ {
		DocParamManager store;
		(void)decode_midi_params(element_of(R"(<midiParams><param cc="74" valueLayered="1:10000000"/></midiParams>)",
		                                    "midiParams"),
		                         deluge::serialization::version::FirmwareVersion::parse("c1.4.0"), 384, 384, store)
		    .value();
		expect(store.midi_params.size()).to_equal(std::size_t{1});
		expect(base_value(0, store.midi_params[0].param)).to_equal(0x10000000);
		DocParamManager row;
		(void)decode_expression(element_of(R"(<noteRow><expressionData pitchBendLayered="1:00000003"/></noteRow>)",
		                                   "noteRow"),
		                        deluge::project::kMaxSequenceLength, false, row)
		    .value();
		expect(row.expression.has_value()).to_equal(true);
		if (row.expression) {
			expect(base_value(0, *row.expression->find(deluge::plugin::ParamId{0}))).to_equal(3);
		}
	});

	it("reads automation only up to its bound", _ {
		DocParamManager store = sound_store(
		    R"(<soundParams volume="0x)" "00000000" "00000005" "00000010" "00000006" "00000200" R"("/>)", "soundParams",
		    false, 0x100);
		expect(store.findEngineParam(ip::kVolumePostFX)->nodes().size()).to_equal(std::size_t{1});
	});

	it("reads a clip's expression data, and its older flat names", _ {
		DocParamManager store;
		(void)decode_expression(element_of(R"(<instrumentClip channelPressure="4"><expressionData pitchBend="3"/></instrumentClip>)",
		                             "instrumentClip"),
		                  deluge::project::kMaxSequenceLength, true, store).value();
		expect(base_value(0, *store.expression->find(deluge::plugin::ParamId{0}))).to_equal(3);
		expect(base_value(0, *store.expression->find(deluge::plugin::ParamId{2}))).to_equal(4);
		DocParamManager row;
		(void)decode_expression(element_of(R"(<noteRow pitchBend="3"/>)", "noteRow"), deluge::project::kMaxSequenceLength,
		                        false, row).value();
		expect(row.expression.has_value()).to_be_false();
	});

	it("reads a MIDI clip's CC lanes in CC order, each made when its cc is read", _ {
		const Value midi = element_of(R"(<midiParams>
		    <param><cc>74</cc><value>0x10000000</value></param>
		    <param><cc>7</cc><value>0x00000001</value></param>
		    <param><value>9</value><cc>20</cc></param>
		    <param><cc>none</cc><value>7</value></param>
		    <param><cc>-3</cc><value>8</value></param></midiParams>)", "midiParams");
		DocParamManager store;
		(void)decode_midi_params(midi, deluge::serialization::version::FirmwareVersion::parse("c1.3.0"), 384, 384, store).value();
		expect(store.midi_params.size()).to_equal(std::size_t{3});
		expect(int{store.midi_params[0].cc}).to_equal(7);
		expect(int{store.midi_params[1].cc}).to_equal(20);
		expect(base_value(0, store.midi_params[1].param)).to_equal(0); // its value came before its cc
		expect(int{store.midi_params[2].cc}).to_equal(74);
		expect(base_value(0, store.midi_params[2].param)).to_equal(0x10000000);
	});

	it("reads an older file's bend, aftertouch and mod wheel as expression", _ {
		const Value midi = element_of(R"(<midiParams>
		    <param><cc>bend</cc><value>5</value></param>
		    <param><cc>aftertouch</cc><value>0x40000000</value></param>
		    <param><cc>1</cc><value>6</value></param></midiParams>)", "midiParams");
		DocParamManager old;
		(void)decode_midi_params(midi, deluge::serialization::version::FirmwareVersion::community({.major = 1, .minor = 0, .patch = 0}), 384, 384, old)
		    .value();
		expect(old.midi_params.size()).to_equal(std::size_t{0});
		expect(base_value(0, *old.expression->find(deluge::plugin::ParamId{0}))).to_equal(5);
		expect(base_value(0, *old.expression->find(deluge::plugin::ParamId{1}))).to_equal(6); // not transposed
		DocAutoParam pressure = decode_automation("0x40000000", 384).value();
		transposeCCValuesToChannelPressure(LaneFrame{}, pressure);
		expect(base_value(0, *old.expression->find(deluge::plugin::ParamId{2}))).to_equal(base_value(0, pressure));
		DocParamManager newer;
		(void)decode_midi_params(midi, deluge::serialization::version::FirmwareVersion::community({.major = 1, .minor = 1, .patch = 0}), 384, 384, newer)
		    .value();
		expect(newer.midi_params.size()).to_equal(std::size_t{1});
		expect(int{newer.midi_params[0].cc}).to_equal(1);
	});

	it("reads a clip's expression in its order, a later value replacing an earlier", _ {
		DocParamManager store;
		(void)decode_expression(element_of(R"(<instrumentClip><expressionData pitchBend="3"/></instrumentClip>)",
		                                   "instrumentClip"),
		                        deluge::project::kMaxSequenceLength, true, store)
		    .value();
		expect(base_value(0, *store.expression->find(deluge::plugin::ParamId{0}))).to_equal(3);
		DocParamManager flat;
		(void)decode_expression(element_of(R"(<instrumentClip pressure="4"/>)", "instrumentClip"),
		                        deluge::project::kMaxSequenceLength, true, flat)
		    .value();
		expect(flat.expression.has_value()).to_be_false(); // no older clip wrote a flat pressure
	});
});
// clang-format on

DELUGE_SPEC(param_codec_spec, param_codec)
