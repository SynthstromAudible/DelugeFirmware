#include "controls_test_plugins.h"
#include "host/chains/naming.h"
#include "host/chains/params.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/naming.h"
#include "instruments/classic/params.h"
#include "project/param_codec.h"
#include "project/param_edit.h"
#include "project/timeline_limits.h"
#include "serialization/parse_xml.h"

#include <cppspec.hpp>

#include <cstdint>
#include <cstdlib>

using namespace deluge::project;
using deluge::serialization::Value;
namespace ip = deluge::instruments::classic::param;
namespace gp = deluge::host::chains::param;

namespace {

Value element_of(const char* xml, const char* name) {
	return *deluge::serialization::parseXml(xml)->find(name);
}

/// A sound's store read from @p xml's @p name element, with an arp when @p with_arp.
DocParamManager sound_store(const char* xml, const char* name, bool with_arp,
                            int32_t up_to = deluge::project::kMaxSequenceLength) {
	static const CodecPlugins plugins = test::test_plugins();
	const ParamRead read{.naming = &deluge::instruments::classic::kNaming,
	                     .arp = with_arp ? std::optional{deluge::arp::Owner::SOUND} : std::nullopt,
	                     .up_to = up_to,
	                     .plugins = &plugins};
	DocParamManager store = new_store(read);
	(void)decode_params(element_of(xml, name), read, store).value();
	return store;
}

int32_t base_of(DocParamManager& store, deluge::plugin::ParamId id) {
	return store.findEngineParam(id)->current_value;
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
		    deluge::plugin::find_param(deluge::instruments::classic::kParams, ip::kPan);
		expect(base_of(store, ip::kPan)).to_equal(pan->default_value);
	});

	it("reads the arp's attributes into the arp where the owner has one, and drops them where not", _ {
		DocParamManager with = sound_store(R"(<soundParams arpeggiatorGate="9"/>)", "soundParams", true);
		expect(with.arp->find(deluge::arp::param::kGate)->current_value).to_equal(9);
		DocParamManager without = sound_store(R"(<soundParams arpeggiatorGate="9"/>)", "soundParams", false);
		expect(without.arp.has_value()).to_be_false();
	});

	it("reads a sound's cables as their depths' lanes", _ {
		DocParamManager store = sound_store(R"(<soundParams><patchCables>
		    <patchCable source="lfo1" destination="pitch" amount="0x20000000"/></patchCables></soundParams>)",
		    "soundParams", false);
		expect(store.cable_depths.size()).to_equal(std::size_t{1});
		expect(store.cable_depths[0].depth)
		    .to_equal(*deluge::instruments::classic::cable_depth_id(deluge::instruments::classic::PatchSource::LFO_GLOBAL_1,
		                                                            ip::kPitch));
		expect(store.cable_depths[0].amount.current_value).to_equal(0x20000000);
	});

	it("reads a host chain's groups with its own names, and a kit's arp rate", _ {
		const ParamRead read{.naming = &deluge::host::chains::kNaming, .arp = deluge::arp::Owner::KIT,
		                     .up_to = deluge::project::kMaxSequenceLength, .plugins = nullptr};
		DocParamManager store = new_store(read);
		(void)decode_params(element_of(R"(<kitParams arpeggiatorRate="3"><delay rate="11"/><lpf frequency="12"/></kitParams>)",
		                         "kitParams"),
		              read, store).value();
		expect(store.plugin).to_equal(deluge::plugin::kGlobalEffectable);
		expect(base_of(store, gp::kDelayRate)).to_equal(11);
		expect(base_of(store, gp::kLpfFrequency)).to_equal(12);
		expect(store.arp->find(deluge::arp::param::kRate)->current_value).to_equal(3);
	});

	it("reads automation only up to its bound", _ {
		DocParamManager store = sound_store(
		    R"(<soundParams volume="0x)" "00000000" "00000005" "00000010" "00000006" "00000200" R"("/>)", "soundParams",
		    false, 0x100);
		expect(store.findEngineParam(ip::kVolumePostFX)->nodes.size()).to_equal(std::size_t{1});
	});

	it("reads a clip's expression data, and its older flat names", _ {
		DocParamManager store;
		(void)decode_expression(element_of(R"(<instrumentClip channelPressure="4"><expressionData pitchBend="3"/></instrumentClip>)",
		                             "instrumentClip"),
		                  deluge::project::kMaxSequenceLength, true, store).value();
		expect(store.expression->find(deluge::plugin::ParamId{0})->current_value).to_equal(3);
		expect(store.expression->find(deluge::plugin::ParamId{2})->current_value).to_equal(4);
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
		(void)decode_midi_params(midi, FirmwareVersion::parse("c1.3.0"), 384, 384, store).value();
		expect(store.midi_params.size()).to_equal(std::size_t{3});
		expect(int{store.midi_params[0].cc}).to_equal(7);
		expect(int{store.midi_params[1].cc}).to_equal(20);
		expect(store.midi_params[1].param.current_value).to_equal(0); // its value came before its cc
		expect(int{store.midi_params[2].cc}).to_equal(74);
		expect(store.midi_params[2].param.current_value).to_equal(0x10000000);
	});

	it("reads an older file's bend, aftertouch and mod wheel as expression", _ {
		const Value midi = element_of(R"(<midiParams>
		    <param><cc>bend</cc><value>5</value></param>
		    <param><cc>aftertouch</cc><value>0x40000000</value></param>
		    <param><cc>1</cc><value>6</value></param></midiParams>)", "midiParams");
		DocParamManager old;
		(void)decode_midi_params(midi, FirmwareVersion::community({.major = 1, .minor = 0, .patch = 0}), 384, 384, old)
		    .value();
		expect(old.midi_params.size()).to_equal(std::size_t{0});
		expect(old.expression->find(deluge::plugin::ParamId{0})->current_value).to_equal(5);
		expect(old.expression->find(deluge::plugin::ParamId{1})->current_value).to_equal(6); // not transposed
		DocAutoParam pressure = decode_automation("0x40000000", 384).value();
		transposeCCValuesToChannelPressure(pressure);
		expect(old.expression->find(deluge::plugin::ParamId{2})->current_value).to_equal(pressure.current_value);
		DocParamManager newer;
		(void)decode_midi_params(midi, FirmwareVersion::community({.major = 1, .minor = 1, .patch = 0}), 384, 384, newer)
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
		expect(store.expression->find(deluge::plugin::ParamId{0})->current_value).to_equal(3);
		DocParamManager flat;
		(void)decode_expression(element_of(R"(<instrumentClip pressure="4"/>)", "instrumentClip"),
		                        deluge::project::kMaxSequenceLength, true, flat)
		    .value();
		expect(flat.expression.has_value()).to_be_false(); // no older clip wrote a flat pressure
	});
});
// clang-format on

int param_codec_spec(int argc, char** const argv) {
	return CppSpec::parse(argc, argv).add_specs(param_codec).exec().is_success() ? EXIT_SUCCESS : EXIT_FAILURE;
}
