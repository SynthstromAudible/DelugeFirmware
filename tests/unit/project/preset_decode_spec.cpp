#include "controls_test_plugins.h"
#include "effects/words.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/state_access.h"
#include "project/arp_codec.h"
#include "project/codec.h"
#include "project/controller_mapping.h"
#include "project/doc_output.h"
#include "project/drum_type.h"
#include "project/mapping_table.h"
#include "project/preset_document.h"
#include "serialization/parse_json.h"
#include "serialization/parse_xml.h"
#include "support/printers/arp_record_printer.h"
#include "support/printers/song_document_printer.h"

#include <cstdint>
#include <cstdlib>
#include <expected>
#include <string>
#include <variant>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::project;
using deluge::serialization::parse_json;
using deluge::serialization::parse_xml;

namespace {

constexpr int32_t kMagnitude = 1;

std::expected<PresetDocument, LoadError> preset_of_xml(const char* xml) {
	return decode_preset(*parse_xml(xml), test::test_plugins(), kMagnitude);
}

constexpr const char* kSynth = R"(<sound presetName="LEAD"><osc1 type="square"/><arpeggiator arpMode="arp"/>
<midiKnobs><midiKnob channel="1" ccNumber="74" relative="0" controlsParam="lpfFrequency"/></midiKnobs></sound>)";

} // namespace

// clang-format off
describe preset_decode("a legacy preset read into the model", ${
	it("reads a synth preset as one sound output, its instrument and arp", _ {
		const auto preset = preset_of_xml(kSynth);
		expect(preset).to_have_value();
		expect(preset->output_order.size()).to_equal(std::size_t{1});
		expect(preset->output_order[0].element).to_equal(std::string{"sound"});
		const DocOutput& output = preset->outputs.at(preset->output_order[0].id);
		expect(output.instrument.has_value()).to_equal(true);
		expect(output.instrument->state.has_value()).to_equal(true);
		expect(int{output.arp->mode}).to_equal(1);
	});

	it("reads an old synth root as a sound", _ {
		std::string old = kSynth;
		old.replace(old.find("<sound"), 6, "<synth");
		old.replace(old.rfind("</sound>"), 8, "</synth>");
		const auto preset = preset_of_xml(old.c_str());
		expect(preset).to_have_value();
		expect(preset->output_order[0].element).to_equal(std::string{"sound"});
		expect(*preset).to_equal(*preset_of_xml(kSynth));
	});

	it("reads a kit's drums with ids minted from 1", _ {
		const auto preset = preset_of_xml(
		    R"(<kit presetName="BEAT"><soundSources><sound name="KICK"/><midiOutput channel="2" note="40"/></soundSources></kit>)");
		expect(preset).to_have_value();
		const auto& entry = preset->output_order[0];
		expect(entry.element).to_equal(std::string{"kit"});
		expect(entry.drums.size()).to_equal(std::size_t{2});
		expect(entry.drums[0].id).to_equal(1u);
		expect(entry.drums[0].element).to_equal(std::string{"sound"});
		expect(entry.drums[1].id).to_equal(2u);
		expect(entry.drums[1].element).to_equal(std::string{"midiOutput"});
		expect(preset->drums.at(2).identity->drum_type).to_equal(DrumType::MIDI);
	});

	it("reads a MIDI preset's channel", _ {
		const auto preset = preset_of_xml(R"(<midi channel="3"/>)");
		expect(preset).to_have_value();
		expect(preset->output_order[0].element).to_equal(std::string{"midi"});
		expect(preset->outputs.at(preset->output_order[0].id).device->channel).to_equal(3);
	});

	it("holds a knob learned on the sound, aimed at the output's own param", _ {
		const auto preset = preset_of_xml(kSynth);
		expect(preset->mappings.entries().size()).to_equal(std::size_t{1});
		const auto* knob = std::get_if<OwnerParamTarget>(&preset->mappings.entries()[0].target);
		expect(knob != nullptr).to_equal(true);
		expect(knob->owner).to_equal(ControlsAddress{ControlsAddress::Kind::OUTPUT, preset->output_order[0].id});
	});

	it("reads an FM preset by its own stamp: before community 1.2 its filters are off", _ {
		const auto lpf_of = [](const char* xml) {
			const auto preset = preset_of_xml(xml);
			const DocOutput& output = preset->outputs.at(preset->output_order[0].id);
			const auto* state = output.instrument->state.as<deluge::instruments::classic::DelugeSynth>();
			return deluge::instruments::classic::sound_effects(*state).filter.lpf_mode;
		};
		expect(lpf_of(R"(<sound firmwareVersion="c1.1.0" mode="fm" lpfMode="24dB"/>)"))
		    .to_equal(deluge::effects::LpfMode::Off);
		expect(lpf_of(R"(<sound firmwareVersion="c1.2.0" mode="fm" lpfMode="24dB"/>)"))
		    .to_equal(deluge::effects::LpfMode::Transistor24dB);
	});

	it("gives a kit row without an arp a new row's, synced to the song it loads into", _ {
		const auto preset = decode_preset(*parse_xml(R"(<kit><soundSources><sound name="K"/></soundSources></kit>)"),
		                                  test::test_plugins(), 2);
		expect(int{preset->drums.at(1).arp->sync_level}).to_equal(6);
		expect(new_arp_record(2)).to_equal(*preset->drums.at(1).arp);
	});

	it("decodes a gate row with no arp element as one octave", _ {
		const auto preset = decode_preset(
		    *parse_xml(R"(<kit><soundSources><gateOutput channel="1"/><midiOutput channel="1" note="60"/><sound name="K"/></soundSources></kit>)"),
		    test::test_plugins(), 2);
		expect(std::tuple{int{new_arp_record(DrumType::GATE, 2).num_octaves}, int{new_arp_record(DrumType::MIDI, 2).num_octaves},
		                  int{new_arp_record(DrumType::SOUND, 2).num_octaves}})
		    .to_equal(std::tuple{int{kGateRowArpOctaves}, 2, 2});
		expect(std::tuple{int{preset->drums.at(1).arp->num_octaves}, int{preset->drums.at(2).arp->num_octaves},
		                  int{preset->drums.at(3).arp->num_octaves}})
		    .to_equal(std::tuple{int{kGateRowArpOctaves}, 2, 2});
	});

	it("refuses a document that holds no preset", _ {
		const auto preset = preset_of_xml(R"(<song/>)");
		expect(preset.has_value()).to_equal(false);
		expect(preset.error()).to_equal(LoadError::MISSING_PRESET);
	});

	it("reads a JSON synth as the XML one", _ {
		const auto json = decode_preset(*parse_json(R"({"sound": {"presetName": "LEAD", "osc1": {"type": "square"},
		    "arpeggiator": {"arpMode": "arp"}, "midiKnobs": [{"midiKnob": {"channel": 1, "ccNumber": 74, "relative": 0,
		    "controlsParam": "lpfFrequency"}}]}})"), test::test_plugins(), kMagnitude);
		expect(json).to_have_value();
		expect(*json).to_equal(*preset_of_xml(kSynth));
	});
});
// clang-format on

DELUGE_SPEC(preset_decode_spec, preset_decode)
