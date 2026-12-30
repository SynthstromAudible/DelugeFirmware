#include "instruments/classic/cable_codec.h"
#include "instruments/classic/cables.h"
#include "plugin/types/param.h"
#include "serialization/parse_xml.h"
#include "serialization/tree.h"
#include "support/printers/cable_route_printer.h"

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "support/test_paths.h"

#include <cppspec.hpp>

import deluge.instruments.classic.params;
import deluge.serialization.value;

using namespace deluge::instruments::classic;
using namespace deluge::instruments::classic::params;
using deluge::plugin::ParamId;
using deluge::serialization::Value;

namespace {
std::vector<CableState> decodeFixture(const std::string& name, Value& doc) {
	std::ifstream in(deluge::test::tests_root() / "unit/instruments/classic/fixtures" / name);
	std::stringstream text;
	text << in.rdbuf();
	doc = *deluge::serialization::parse_xml(text.str());
	return decode_cables(*doc.find("patchCables"),
	                     [](const Value& amount) { return deluge::serialization::hex_of(&amount).value_or(0) != 0; });
}
uint32_t depth(PatchSource source, ParamId destination) {
	return cable_depth_id(source, destination)->value;
}
} // namespace

// clang-format off
describe cable_codec("the Deluge instrument's cable decoder", ${
	it("encodes each cable to a param with the cables controlling its depth beneath it, in order", _ {
		const ParamId cutoff = params::kLpfFrequency;
		const ParamId depth = *cable_depth_id(PatchSource::Envelope0, cutoff);
		const std::vector<CableState> records{
		    {PatchSource::X, depth, Polarity::Bipolar, nullptr},
		    {PatchSource::Envelope0, cutoff, Polarity::Bipolar, nullptr},
		    {PatchSource::Velocity, params::kVolume, Polarity::Unipolar, nullptr},
		    {PatchSource::Y, depth, Polarity::Unipolar, nullptr},
		};
		const std::vector<EncodedCable> encoded = encode_cables(records);
		expect(encoded.size()).to_equal(size_t{2});
		expect(encoded[0].route).to_equal(CableRoute{PatchSource::Envelope0, cutoff});
		expect(encoded[0].record).to_equal(size_t{1});
		expect(encoded[0].depth_controllers.size()).to_equal(size_t{2});
		expect(encoded[0].depth_controllers[0].record).to_equal(size_t{0});
		expect(encoded[0].depth_controllers[1].source).to_equal(PatchSource::Y);
		expect(encoded[0].depth_controllers[1].polarity).to_equal(Polarity::Unipolar);
		expect(encoded[1].polarity).to_equal(Polarity::Unipolar);
		expect(encoded[1].depth_controllers.empty()).to_equal(true);
	});

	it("writes a depth cable whose cable is absent beneath its route, marked absent", _ {
		// #5425's absent route: a clip lost the cable while cables still control its depth
		const ParamId depth = *cable_depth_id(PatchSource::Envelope0, params::kLpfFrequency);
		const std::vector<CableState> records{{PatchSource::Velocity, params::kVolume, Polarity::Unipolar, nullptr},
		                                      {PatchSource::X, depth, Polarity::Bipolar, nullptr},
		                                      {PatchSource::Y, depth, Polarity::Unipolar, nullptr}};
		const std::vector<EncodedCable> encoded = encode_cables(records);
		expect(encoded.size()).to_equal(size_t{2});
		if (encoded.size() == 2) {
			expect(encoded[0].absent).to_equal(false);
			expect(encoded[1].route).to_equal(CableRoute{PatchSource::Envelope0, params::kLpfFrequency});
			expect(encoded[1].absent).to_equal(true);
			expect(encoded[1].depth_controllers.size()).to_equal(size_t{2});
			expect(encoded[1].depth_controllers[1].record).to_equal(size_t{2});
		}
	});

	it("reads cables and the cables controlling their depth, each with its own polarity", _ {
		Value doc = Value::make_map();
		auto cables = decodeFixture("cables_current.XML", doc);
		// the nested envelope2 first (the second envelope2 repeats its source and is dropped), then lfo1
		expect(cables.size()).to_equal(size_t{4});
		expect(to_string(cables[0].source)).to_equal(std::string_view("envelope2"));
		expect(cables[0].destination.value).to_equal(depth(PatchSource::LfoGlobal1, params::kLpfFrequency));
		expect(to_string(cables[0].polarity)).to_equal(std::string_view("unipolar"));
		expect(to_string(cables[1].source)).to_equal(std::string_view("lfo1"));
		expect(cables[1].destination.value).to_equal(params::kLpfFrequency.value);
		expect(cables[1].depth().value).to_equal(depth(PatchSource::LfoGlobal1, params::kLpfFrequency));
		expect(to_string(cables[2].source)).to_equal(std::string_view("aftertouch"));
		expect(to_string(cables[2].polarity)).to_equal(std::string_view("unipolar")); // aftertouch's default
		expect(cables[3].destination.value).to_equal(params::kVolume.value);
		expect(*deluge::serialization::text_of(cables[3].amount)).to_equal(std::string("0x3FFFFFE8"));
	});

	it("reads none of the cable forms no release writes: a pre-3.2 range cable goes nowhere, rangeAdjustable is ignored", _ {
		Value doc = Value::make_map();
		auto cables = decodeFixture("cables_pre32_range.XML", doc);
		expect(cables.size()).to_equal(size_t{3});
		expect(cables[1].destination.value).to_equal(kUnknownDestination.value);
		expect(cables[2].destination.value).to_equal(kUnknownDestination.value);
	});
	it("drops what the runtime drops, and keeps an unknown destination", _ {
		Value doc = Value::make_map();
		auto cables = decodeFixture("cables_dropped.XML", doc);
		// x->pitch, an unknown source, a zero amount and the repeated note->pan go; lfo1->nosuchparam stays
		expect(cables.size()).to_equal(size_t{2});
		expect(cables[0].destination.value).to_equal(kUnknownDestination.value);
		expect(to_string(cables[1].source)).to_equal(std::string_view("note"));
	});

	it("keeps an unknown destination at 89, out of the runtime's patched params", _ {
		expect(kUnknownDestination.value).to_equal(89u);
		expect(cable_word_of(kUnknownDestination) & 0xFFu).to_equal(89u);
	});

	it("gives a decoded cable onto a sound-wide param the runtime's word for it, and reads the word back", _ {
		Value cables = Value::make_array();
		Value cable = Value::make_map();
		cable.set("source", Value::make_text("compressor"));
		cable.set("destination", Value::make_text("volumePostReverbSend"));
		cable.set("amount", Value::make_text("0x10000000"));
		Value box = Value::make_map();
		box.set("patchCable", std::move(cable));
		cables.append(std::move(box));
		const std::vector<CableState> decoded = decode_cables(cables, [](const Value&) { return true; });
		expect(decoded.size()).to_equal(size_t{1});
		expect(decoded[0].destination.value).to_equal(params::kVolumePostReverbSend.value);
		// The runtime keeps the reverb-send volume at 49: the word's low byte, with the sidechain (2) above it
		const uint32_t word = cable_word_of(decoded[0].depth());
		expect(word).to_equal(0xFFFF'0231u);
		expect(cable_depth_of_word(word).value).to_equal(decoded[0].depth().value);
	});

	it("keeps at most 32 cables", _ {
		Value many = Value::make_array();
		for (size_t i = 0; i < 40; ++i) {
			Value cable = Value::make_map();
			cable.set("source", Value::make_text("lfo1"));
			cable.set("destination", Value::make_text(std::string(kParams[i].file_name)));
			cable.set("amount", Value::make_text("0x10000000"));
			Value box = Value::make_map();
			box.set("patchCable", std::move(cable));
			many.append(std::move(box));
		}
		expect(decode_cables(many, [](const Value&) { return true; }).size()).to_equal(kMaxCables);
	});

	it("says whether a node held a cable past the 32 it keeps", _ {
		const auto lfo_cables = [](size_t count) {
			Value cables = Value::make_array();
			for (size_t i = 0; i < count; ++i) {
				Value cable = Value::make_map();
				cable.set("source", Value::make_text("lfo1"));
				cable.set("destination", Value::make_text(std::string(kParams[i].file_name)));
				cable.set("amount", Value::make_text("0x10000000"));
				Value box = Value::make_map();
				box.set("patchCable", std::move(cable));
				cables.append(std::move(box));
			}
			return cables;
		};
		const auto all = [](const Value&) { return true; };
		const DecodedCables over = decode_cable_set(lfo_cables(kMaxCables + 1), all);
		expect(over.cables.size()).to_equal(kMaxCables);
		expect(over.over_limit).to_equal(true);
		const DecodedCables full = decode_cable_set(lfo_cables(kMaxCables), all);
		expect(full.cables.size()).to_equal(kMaxCables);
		expect(full.over_limit).to_equal(false);
	});

	it("says so too when the set fills before the cables controlling a kept cable's depth", _ {
		const auto box_of = [](Value cable) {
			Value box = Value::make_map();
			box.set("patchCable", std::move(cable));
			return box;
		};
		const auto cable_from = [](const char* source, std::string_view destination) {
			Value cable = Value::make_map();
			cable.set("source", Value::make_text(source));
			if (!destination.empty()) {
				cable.set("destination", Value::make_text(std::string(destination)));
			}
			cable.set("amount", Value::make_text("0x10000000"));
			return cable;
		};
		Value cables = Value::make_array();
		for (size_t i = 0; i < kMaxCables - 1; ++i) {
			cables.append(box_of(cable_from("lfo1", kParams[i].file_name)));
		}
		// The 32nd cable takes the last slot; the two controlling its depth find no room
		Value outer = cable_from("lfo1", kParams[kMaxCables - 1].file_name);
		Value controllers = Value::make_array();
		controllers.append(box_of(cable_from("envelope1", "")));
		controllers.append(box_of(cable_from("velocity", "")));
		outer.set("depthControlledBy", std::move(controllers));
		cables.append(box_of(std::move(outer)));
		const DecodedCables decoded = decode_cable_set(cables, [](const Value&) { return true; });
		expect(decoded.cables.size()).to_equal(kMaxCables);
		expect(decoded.over_limit).to_equal(true);
	});

	it("gives a depth lane to each cable whose depth has an id, and none to one whose has none", _ {
		const Value amount = Value::make_text(std::string{"0x10000000"});
		const std::vector<CableState> cables{
		    {.source = PatchSource::LfoGlobal1, .destination = params::kPitch, .amount = &amount},
		    {.source = PatchSource::LfoGlobal1, .destination = ParamId{300}, .amount = &amount}};
		const std::vector<CableDepthLeaf> leaves = depth_leaves(cables);
		expect(leaves.size()).to_equal(std::size_t{1});
		expect(leaves[0].depth).to_equal(*cable_depth_id(PatchSource::LfoGlobal1, params::kPitch));
		expect(leaves[0].amount).to_equal(&amount);
	});
});

CPPSPEC_SPEC(cable_codec)
