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

#include "host/chains/naming.h"
#include "host/chains/params.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/naming.h"
#include "plugin/types/param.h"
#include "plugin/types/param_naming.h"
#include "project/controller_mapping.h"
#include "project/mapping_codec.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/midi_device_ref.h"
#include "project/param_address.h"
#include "project/song.h"
#include "project/unrecorded.h"
#include "serialization/parse_json.h"
#include "support/printers/mapping_printer.h"
#include "support/printers/param_target_printer.h"
#include "support/printers/value_printer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>

#include <cppspec.hpp>

import deluge.instruments.classic.params;
import deluge.serialization.value;

using namespace deluge::project;

namespace {
MidiCommand cc(uint8_t channel, uint8_t number) {
	return MidiCommand{.channel_or_zone = channel, .note_or_cc = number};
}
OwnerParamTarget out_param(uint32_t output, uint32_t param) {
	return OwnerParamTarget{{ControlsAddress::Kind::OUTPUT, output}, deluge::project::engine_target(param)};
}
Mapping knob(MidiCommand source, OwnerParamTarget target) {
	return Mapping{.source = source, .target = target};
}
deluge::serialization::Value json(std::string_view text) {
	return *deluge::serialization::parse_json(text);
}
/// What an owner's element decodes into, and whether that encodes back to the same element.
struct Trip {
	size_t count{0};
	bool same{false};
	Mapping first;
};
Trip round_trip(std::string_view text, MappingOwner owner, const deluge::plugin::ParamNaming* naming = nullptr) {
	const deluge::serialization::Value element = json(text);
	MappingTable table;
	decode_mappings(element, owner, table, naming);
	auto again = deluge::serialization::Value::make_map();
	encode_mappings(table, owner, again, naming);
	return {.count = table.entries().size(),
	        .same = again == element,
	        .first = table.entries().empty() ? Mapping{} : table.entries()[0]};
}
} // namespace

// clang-format off
describe mapping_table("the song's mapping table", ${
	it("a copied table shares its entries until one is written", _ {
		MappingTable table;
		table.learn(knob(cc(1, 5), out_param(1, 2)), deluge::project::kUnrecorded);
		const MappingTable copy = table;
		expect(copy.entries().data()).to_equal(table.entries().data());
		table.learn(knob(cc(1, 6), out_param(1, 3)), deluge::project::kUnrecorded);
		expect(std::pair{copy.entries().size(), table.entries().size()}).to_equal(std::pair{size_t{1}, size_t{2}});
	});

	it("a table moved from still holds a list, empty", _ {
		MappingTable table;
		table.learn(knob(cc(1, 5), out_param(1, 2)), deluge::project::kUnrecorded);
		MappingTable moved = std::move(table);
		expect(table.entries().size()).to_equal(size_t{0}); // NOLINT(bugprone-use-after-move): the moved-from state
		expect(table.find(out_param(1, 2))).to_be_null(); // NOLINT(bugprone-use-after-move)
		expect(moved.entries().size()).to_equal(size_t{1});
	});

	it("a move of an output's params to itself leaves a held table's version", _ {
		MappingTable table;
		table.learn(knob(cc(1, 5), out_param(1, 2)), deluge::project::kUnrecorded);
		const auto held = table.version();
		table.copy_params(1, 1, deluge::project::kUnrecorded);
		table.retarget_output(1, 1, deluge::project::kUnrecorded);
		expect(table.version().get()).to_equal(held.get());
	});

	it("replaces a knob learned again on the same source and param", _ {
		MappingTable table;
		table.learn(knob(cc(1, 5), out_param(1, 2)), deluge::project::kUnrecorded);
		table.learn(knob(cc(1, 5), out_param(1, 2)), deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{1});
	});

	it("keeps a learned knob's param space", _ {
		MappingTable table;
		const OwnerParamTarget expression{{ControlsAddress::Kind::OUTPUT, 1},
		                                  {deluge::project::ParamSpace::EXPRESSION, deluge::plugin::ParamId{2}}};
		const Mapping& learned = table.learn(knob(cc(1, 5), expression), deluge::project::kUnrecorded);
		expect(std::get<OwnerParamTarget>(learned.target).param.space).to_equal(deluge::project::ParamSpace::EXPRESSION);
		expect(table.find(expression)->source).to_equal(cc(1, 5));
	});

	it("tells two targets with one id in different spaces apart", _ {
		MappingTable table;
		const OwnerParamTarget engine = out_param(1, 2);
		const OwnerParamTarget midi_cc{{ControlsAddress::Kind::OUTPUT, 1},
		                               {deluge::project::ParamSpace::MIDI_CC, deluge::plugin::ParamId{2}}};
		table.learn(knob(cc(1, 5), engine), deluge::project::kUnrecorded);
		table.learn(knob(cc(1, 5), midi_cc), deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{2});
		expect(table.unlearn(midi_cc, deluge::project::kUnrecorded)).to_equal(size_t{1});
		expect(table.find(engine)->source).to_equal(cc(1, 5));
		expect(table.find(midi_cc)).to_equal(static_cast<const Mapping*>(nullptr));
	});

	it("writes no knob for a target outside the engine's params, and the engine's knob as before", _ {
		const ControlsAddress owner{ControlsAddress::Kind::OUTPUT, 5};
		MappingTable table;
		table.learn(knob(cc(1, 5), OwnerParamTarget{owner,
		                                            {deluge::project::ParamSpace::MIDI_CC, deluge::plugin::ParamId{2}}}), deluge::project::kUnrecorded);
		auto element = deluge::serialization::Value::make_map();
		encode_mappings(table, owner, element, &deluge::host::chains::kNaming);
		expect(element.find("midiKnobs")).to_be_null();
		table.learn(knob(cc(1, 6), OwnerParamTarget{owner, deluge::project::engine_target(
		                                                       deluge::host::chains::param::kLpfFrequency.value)}), deluge::project::kUnrecorded);
		auto both = deluge::serialization::Value::make_map();
		encode_mappings(table, owner, both, &deluge::host::chains::kNaming);
		expect(both.find("midiKnobs")->items().size()).to_equal(size_t{1});
	});

	it("keeps two sources on one param until the param is unlearned", _ {
		MappingTable table;
		table.learn(knob(cc(1, 5), out_param(1, 2)), deluge::project::kUnrecorded);
		table.learn(knob(cc(1, 6), out_param(1, 2)), deluge::project::kUnrecorded);
		table.learn(knob(cc(1, 5), out_param(1, 3)), deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{3});
		expect(table.find(out_param(1, 2))->source).to_equal(cc(1, 5));
		expect(table.unlearn(out_param(1, 2), deluge::project::kUnrecorded)).to_equal(size_t{2});
		expect(table.entries().size()).to_equal(size_t{1});
		expect(table.find(out_param(1, 2))).to_equal(static_cast<const Mapping*>(nullptr));
	});

	it("compares a learned knob's device exactly, leaving how MIDI is heard to relearn's caller", _ {
		MappingTable table;
		MidiCommand other = cc(1, 5);
		other.device = MidiDeviceRef{deluge::project::MidiUsbUpstream{.port = 1}};
		table.learn(knob(cc(1, 5), out_param(1, 2)), deluge::project::kUnrecorded);
		table.learn(knob(other, out_param(1, 2)), deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{2});
	});

	it("relearns a knob from another device in its place", _ {
		MappingTable table;
		MidiCommand din = cc(1, 5);
		din.device = MidiDeviceRef{deluge::project::MidiDin{}};
		MidiCommand usb = cc(1, 5);
		usb.device = MidiDeviceRef{deluge::project::MidiUsbUpstream{.port = 1}};
		table.learn(knob(din, out_param(1, 2)), deluge::project::kUnrecorded);
		table.learn(knob(cc(1, 6), out_param(1, 3)), deluge::project::kUnrecorded);
		expect(table.relearn(din, knob(usb, out_param(1, 2)), deluge::project::kUnrecorded).relative).to_be_true();
		expect(table.entries().size()).to_equal(size_t{2});
		expect(table.entries()[0].source).to_equal(usb);
		expect(table.entries()[1].source).to_equal(cc(1, 6));
	});

	it("drops a later knob a relearn makes equal to the relearned one, keeping the earlier place", _ {
		MappingTable table;
		MidiCommand din = cc(1, 5);
		din.device = MidiDeviceRef{deluge::project::MidiDin{}};
		table.learn(knob(cc(1, 5), out_param(1, 2)), deluge::project::kUnrecorded);
		table.learn(knob(cc(1, 6), out_param(1, 3)), deluge::project::kUnrecorded);
		table.learn(knob(din, out_param(1, 2)), deluge::project::kUnrecorded);
		expect(table.relearn(cc(1, 5), knob(din, out_param(1, 2)), deluge::project::kUnrecorded).source).to_equal(din);
		expect(table.entries().size()).to_equal(size_t{2});
		expect(table.entries()[0].source).to_equal(din);
		expect(table.entries()[1].source).to_equal(cc(1, 6));
	});

	it("drops a relearned knob made equal to an earlier one, keeping the earlier place", _ {
		MappingTable table;
		MidiCommand din = cc(1, 5);
		din.device = MidiDeviceRef{deluge::project::MidiDin{}};
		Mapping earlier = knob(din, out_param(1, 2));
		table.learn(earlier, deluge::project::kUnrecorded);
		table.set_relative(0, false, deluge::project::kUnrecorded); // an absolute controller's, as a CC showed it to be
		table.learn(knob(cc(1, 6), out_param(1, 3)), deluge::project::kUnrecorded);
		table.learn(knob(cc(1, 5), out_param(1, 2)), deluge::project::kUnrecorded);
		expect(table.relearn(cc(1, 5), knob(din, out_param(1, 2)), deluge::project::kUnrecorded).relative).to_be_true();
		expect(table.entries().size()).to_equal(size_t{2});
		expect(table.entries()[0].source).to_equal(din);
		expect(table.entries()[0].relative).to_be_true();
		expect(table.entries()[1].source).to_equal(cc(1, 6));
	});

	it("learns a relearned knob whose old source it does not hold", _ {
		MappingTable table;
		table.learn(knob(cc(1, 5), out_param(1, 2)), deluge::project::kUnrecorded);
		table.relearn(cc(1, 5), knob(cc(1, 7), out_param(1, 3)), deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{2});
		expect(table.find(out_param(1, 3))->source).to_equal(cc(1, 7));
	});

	it("offers its entries read-only, so a caller cannot give a target a second source", _ {
		using Entry = decltype(std::declval<MappingTable&>().entries()[0]);
		expect(std::is_const_v<std::remove_reference_t<Entry>>).to_be_true();
	});

	it("sets one knob's relative flag in place, and leaves a command's and a place past the end alone", _ {
		MappingTable table;
		table.learn(knob(cc(1, 5), out_param(1, 2)), deluge::project::kUnrecorded);
		table.learn(knob(cc(1, 6), out_param(1, 3)), deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(1, 7), .target = ClipMuteTarget{4}, .relative = true}, deluge::project::kUnrecorded);
		table.set_relative(1, false, deluge::project::kUnrecorded);
		table.set_relative(2, false, deluge::project::kUnrecorded);
		table.set_relative(3, false, deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{3});
		expect(table.entries()[0].relative).to_be_true();
		expect(table.entries()[1].relative).to_be_false();
		expect(table.entries()[1].source).to_equal(cc(1, 6));
		expect(table.entries()[2].relative).to_be_true();
	});

	it("holds one source per clip mute, the latest", _ {
		MappingTable table;
		table.learn(Mapping{.source = cc(1, 5), .target = ClipMuteTarget{7}}, deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(2, 9), .target = ClipMuteTarget{7}}, deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{1});
		expect(table.find(ClipMuteTarget{7})->source).to_equal(cc(2, 9));
		expect(table.find(ClipMuteTarget{8})).to_equal(static_cast<const Mapping*>(nullptr));
	});

	it("calls a CC knob relative and a pitch bend not", _ {
		MappingTable table;
		expect(table.learn(knob(cc(0, 5), out_param(1, 2)), deluge::project::kUnrecorded).relative).to_be_true();
		expect(table.learn(knob(cc(0, 128), out_param(1, 3)), deluge::project::kUnrecorded).relative).to_be_false();
	});

	it("moves an output's params and input, dropping the target's own", _ {
		MappingTable table;
		table.learn(knob(cc(0, 1), out_param(1, 2)), deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(0, 2), .target = TrackInputTarget{1}}, deluge::project::kUnrecorded);
		table.learn(knob(cc(0, 3), out_param(2, 9)), deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(0, 4), .target = TrackInputTarget{2}}, deluge::project::kUnrecorded);
		table.learn(knob(cc(0, 5), out_param(3, 9)), deluge::project::kUnrecorded);
		table.retarget_output(1, 2, deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{3});
		expect(table.find(out_param(2, 2))->source).to_equal(cc(0, 1));
		expect(table.find(TrackInputTarget{2})->source).to_equal(cc(0, 2));
		expect(table.find(out_param(2, 9))).to_equal(static_cast<const Mapping*>(nullptr));
		expect(table.find(out_param(3, 9))->source).to_equal(cc(0, 5));
		expect(table.find(out_param(1, 2))).to_equal(static_cast<const Mapping*>(nullptr));
	});

	it("copies an output's params and a clip's mute", _ {
		MappingTable table;
		table.learn(knob(cc(0, 1), out_param(1, 2)), deluge::project::kUnrecorded);
		table.learn(knob(cc(0, 2), out_param(1, 3)), deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(0, 3), .target = TrackInputTarget{1}}, deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(0, 4), .target = ClipMuteTarget{5}}, deluge::project::kUnrecorded);
		table.copy_params(1, 4, deluge::project::kUnrecorded);
		table.copy_clip_mute(5, 6, deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{7});
		expect(table.find(out_param(4, 3))->source).to_equal(cc(0, 2));
		expect(table.find(TrackInputTarget{4})).to_equal(static_cast<const Mapping*>(nullptr));
		expect(table.find(ClipMuteTarget{6})->source).to_equal(cc(0, 4));
		expect(table.find(ClipMuteTarget{5})->source).to_equal(cc(0, 4));
	});

	it("replaces the copy target's own params, and copies nothing onto itself", _ {
		MappingTable table;
		table.learn(knob(cc(0, 1), out_param(1, 2)), deluge::project::kUnrecorded);
		table.learn(knob(cc(0, 2), out_param(4, 2)), deluge::project::kUnrecorded);
		table.learn(knob(cc(0, 3), out_param(4, 7)), deluge::project::kUnrecorded);
		table.copy_params(1, 4, deluge::project::kUnrecorded);
		table.copy_params(1, 1, deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{2});
		expect(table.find(out_param(4, 2))->source).to_equal(cc(0, 1));
		expect(table.find(out_param(4, 7))).to_equal(static_cast<const Mapping*>(nullptr));
	});

	it("copies a clip's absent mute as none", _ {
		MappingTable table;
		table.learn(Mapping{.source = cc(0, 4), .target = ClipMuteTarget{6}}, deluge::project::kUnrecorded);
		table.copy_clip_mute(5, 6, deluge::project::kUnrecorded);
		expect(table.find(ClipMuteTarget{6})).to_equal(static_cast<const Mapping*>(nullptr));
	});

	it("replaces the destination clip's own mute with a copy of the source's", _ {
		MappingTable table;
		table.learn(Mapping{.source = cc(0, 4), .target = ClipMuteTarget{5}}, deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(0, 9), .target = ClipMuteTarget{6}}, deluge::project::kUnrecorded);
		table.copy_clip_mute(5, 6, deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{2});
		expect(table.find(ClipMuteTarget{6})->source).to_equal(cc(0, 4));
		expect(table.find(ClipMuteTarget{5})->source).to_equal(cc(0, 4));
	});

	it("clears the destination clip's mute when the source has none, and leaves other clips alone", _ {
		MappingTable table;
		table.learn(Mapping{.source = cc(0, 9), .target = ClipMuteTarget{6}}, deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(0, 8), .target = ClipMuteTarget{7}}, deluge::project::kUnrecorded);
		table.copy_clip_mute(5, 6, deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{1});
		expect(table.find(ClipMuteTarget{7})->source).to_equal(cc(0, 8));
	});

	it("recomputes a relearned knob's relative flag from its new source", _ {
		MappingTable table;
		table.learn(knob(cc(0, 5), out_param(1, 2)), deluge::project::kUnrecorded);
		expect(table.relearn(cc(0, 5), knob(cc(0, 128), out_param(1, 2)), deluge::project::kUnrecorded).relative).to_be_false();
		expect(table.relearn(cc(0, 128), knob(cc(0, 6), out_param(1, 2)), deluge::project::kUnrecorded).relative).to_be_true();
		expect(table.entries().size()).to_equal(size_t{1});
	});

	it("forgets only the entries of what was deleted", _ {
		MappingTable table;
		table.learn(Mapping{.source = cc(0, 1), .target = ClipMuteTarget{1}}, deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(0, 2), .target = DrumMuteTarget{1}}, deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(0, 3), .target = LaneInputTarget{1}}, deluge::project::kUnrecorded);
		table.learn(knob(cc(0, 4), OwnerParamTarget{{ControlsAddress::Kind::DRUM, 1}, deluge::project::engine_target(1)}), deluge::project::kUnrecorded);
		table.learn(knob(cc(0, 5), out_param(1, 1)), deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(0, 6), .target = TrackInputTarget{1}}, deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(0, 7), .target = SectionLaunchTarget{1}}, deluge::project::kUnrecorded);
		table.forget_clip(1, deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{6});
		table.forget_drum(1, deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{3});
		table.forget_output(1, deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{1});
		expect(table.find(SectionLaunchTarget{1})->source).to_equal(cc(0, 7));
	});

	it("compares equal by entries, and lives on the song", _ {
		MappingTable a;
		MappingTable b;
		expect(a).to_equal(b);
		a.learn(knob(cc(0, 1), out_param(1, 2)), deluge::project::kUnrecorded);
		expect(a).not_().to_equal(b);
		b.learn(knob(cc(0, 1), out_param(1, 2)), deluge::project::kUnrecorded);
		expect(a).to_equal(b);
		Song song;
		song.mappings = a;
		expect(song.mappings).to_equal(b);
	});

	it("replaces an owner's knobs where they stand, and lists them", _ {
		MappingTable table;
		table.learn(knob(cc(0, 1), out_param(1, 2)), deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(0, 2), .target = ClipMuteTarget{1}}, deluge::project::kUnrecorded);
		table.learn(knob(cc(0, 3), out_param(1, 4)), deluge::project::kUnrecorded);
		table.learn(knob(cc(0, 4), out_param(2, 4)), deluge::project::kUnrecorded);
		const std::array<Mapping, 2> knobs{Mapping{cc(0, 9), out_param(1, 7), true}, Mapping{cc(0, 8), out_param(1, 6)}};
		table.set_params({ControlsAddress::Kind::OUTPUT, 1}, knobs, deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{4});
		expect(table.entries()[0]).to_equal(knobs[0]);
		expect(table.entries()[1]).to_equal(knobs[1]);
		expect(table.entries()[2].target).to_equal(MappingTarget{ClipMuteTarget{1}});
		expect(table.params_of({ControlsAddress::Kind::OUTPUT, 1}).size()).to_equal(size_t{2});
		table.set_params({ControlsAddress::Kind::OUTPUT, 1}, {}, deluge::project::kUnrecorded);
		expect(table.params_of({ControlsAddress::Kind::OUTPUT, 1}).empty()).to_be_true();
		expect(table.entries().size()).to_equal(size_t{2});
		const std::array<Mapping, 1> drum{
		    Mapping{cc(0, 5), OwnerParamTarget{{ControlsAddress::Kind::DRUM, 5}, deluge::project::engine_target(1)}}};
		table.set_params({ControlsAddress::Kind::DRUM, 5}, drum, deluge::project::kUnrecorded);
		expect(table.entries().size()).to_equal(size_t{3});
		expect(table.entries()[2]).to_equal(drum[0]);
	});

	context("a binding as its owner's element holds it", _ {
	it("reads and writes a sound's knob learned on an MPE zone, on a cable's depth", _ {
		const Trip trip = round_trip(
		    R"({"midiKnobs": [{"midiKnob": {"mpeZone": "lower", "ccNumber": 74, "relative": 1, "controlsParam": "pitch", "patchAmountFromSource": "lfo1"}}]})",
		    ControlsAddress{ControlsAddress::Kind::DRUM, 3}, &deluge::instruments::classic::kNaming);
		expect(trip.count).to_equal(size_t{1});
		expect(trip.same).to_be_true();
		const Mapping& m = trip.first;
		expect(static_cast<int>(m.source.channel_or_zone)).to_equal(16);
		expect(static_cast<int>(m.source.note_or_cc)).to_equal(74);
		expect(m.relative).to_be_true();
		expect(m.target).to_equal(MappingTarget{OwnerParamTarget{
		    {ControlsAddress::Kind::DRUM, 3},
		    deluge::project::engine_target(
		        deluge::instruments::classic::cable_depth_id(deluge::instruments::classic::PatchSource::LfoGlobal1,
		                                           deluge::instruments::classic::params::kPitch)
		            ->value)}});
	});

	it("reads and writes a kit's knob from a port", _ {
		const Trip trip = round_trip(
		    R"({"midiKnobs": [{"midiKnob": {"channel": 2, "ccNumber": 7, "relative": 0, "controlsParam": "lpfFrequency", "device": {"port": "din"}}}]})",
		    ControlsAddress{ControlsAddress::Kind::OUTPUT, 5}, &deluge::host::chains::kNaming);
		expect(trip.count).to_equal(size_t{1});
		expect(trip.same).to_be_true();
		const Mapping& m = trip.first;
		expect(*m.source.device).to_equal(MidiDeviceRef{deluge::project::MidiDin{}});
		expect(m.relative).to_be_false();
		expect(m.target).to_equal(MappingTarget{
		    OwnerParamTarget{{ControlsAddress::Kind::OUTPUT, 5},
		                     deluge::project::engine_target(deluge::host::chains::param::kLpfFrequency.value)}});
	});

	it("reads and writes the song's knob", _ {
		const Trip trip = round_trip(
		    R"({"midiKnobs": [{"midiKnob": {"channel": 0, "ccNumber": 1, "relative": 0, "controlsParam": "volume"}}]})",
		    ControlsAddress{ControlsAddress::Kind::SONG, 0}, &deluge::host::chains::kNaming);
		expect(trip.count).to_equal(size_t{1});
		expect(trip.same).to_be_true();
		const Mapping& m = trip.first;
		expect(std::get<OwnerParamTarget>(m.target).owner.kind).to_equal(ControlsAddress::Kind::SONG);
	});

	it("reads and writes a clip's mute command", _ {
		const Trip trip = round_trip(R"({"muteMidiCommand": {"channel": 3, "note": 40}})", ClipOwner{7});
		expect(trip.count).to_equal(size_t{1});
		expect(trip.same).to_be_true();
		const Mapping& m = trip.first;
		expect(m.source).to_equal(cc(3, 40));
		expect(m.target).to_equal(MappingTarget{ClipMuteTarget{7}});
	});

	it("reads and writes a kit row's mute command on an MPE zone", _ {
		const Trip trip = round_trip(R"({"midiMuteCommand": {"mpeZone": "upper", "note": 37}})", DrumOwner{9});
		expect(trip.count).to_equal(size_t{1});
		expect(trip.same).to_be_true();
		const Mapping& m = trip.first;
		expect(m.source).to_equal(cc(17, 37));
		expect(m.target).to_equal(MappingTarget{DrumMuteTarget{9}});
	});

	it("reads and writes a kit row's input from a port", _ {
		const Trip trip =
		    round_trip(R"({"midiInput": {"channel": 1, "note": 36, "device": {"port": "upstreamUSB"}}})", DrumOwner{9});
		expect(trip.count).to_equal(size_t{1});
		expect(trip.same).to_be_true();
		const Mapping& m = trip.first;
		expect(*m.source.device).to_equal(MidiDeviceRef{deluge::project::MidiUsbUpstream{.port = 1}});
		expect(m.target).to_equal(MappingTarget{LaneInputTarget{9}});
	});

	it("reads and writes a track's input from a hosted device", _ {
		const Trip trip = round_trip(
		    R"({"inputMidiChannel": 4, "inputMidiDevice": {"name": "Keys", "vendorId": "0x1234", "productId": "0x0001"}})",
		    TrackOwner{2, false});
		expect(trip.count).to_equal(size_t{1});
		expect(trip.same).to_be_true();
		const Mapping& m = trip.first;
		expect(static_cast<int>(m.source.channel_or_zone)).to_equal(4);
		expect(m.source.note_or_cc).to_equal(MidiCommand::kNone);
		expect(*m.source.device)
		    .to_equal(MidiDeviceRef{deluge::project::MidiUsbDownstream{.name = "Keys", .vendor_id = 0x1234, .product_id = 1}});
		expect(m.target).to_equal(MappingTarget{TrackInputTarget{2}});
	});

	it("reads and writes a track's input on an MPE zone", _ {
		const Trip trip = round_trip(R"({"inputMPEZone": "lower"})", TrackOwner{2, false});
		expect(trip.count).to_equal(size_t{1});
		expect(trip.same).to_be_true();
		const Mapping& m = trip.first;
		expect(static_cast<int>(m.source.channel_or_zone)).to_equal(16);
	});

	it("reads and writes a kit's input with its root note", _ {
		const Trip trip = round_trip(R"({"MIDIInput": {"channel": 9, "note": 36}})", TrackOwner{4, true});
		expect(trip.count).to_equal(size_t{1});
		expect(trip.same).to_be_true();
		const Mapping& m = trip.first;
		expect(m.source).to_equal(cc(9, 36));
		expect(m.target).to_equal(MappingTarget{TrackInputTarget{4}});
	});

	it("writes only its owner's entries, and reads nothing an owner does not hold", _ {
		MappingTable table;
		table.learn(Mapping{.source = cc(0, 1), .target = ClipMuteTarget{1}}, deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(0, 2), .target = ClipMuteTarget{2}}, deluge::project::kUnrecorded);
		table.learn(Mapping{.source = cc(0, 3), .target = DrumMuteTarget{1}}, deluge::project::kUnrecorded);
		auto clip = deluge::serialization::Value::make_map();
		encode_mappings(table, ClipOwner{2}, clip);
		expect(clip).to_equal(json(R"({"muteMidiCommand": {"channel": 0, "note": 2}})"));
		MappingTable read;
		decode_mappings(json(R"({"muteMidiCommand": {"note": 2}, "midiInput": {"channel": 1, "note": 3}})"), ClipOwner{1},
		                read);
		expect(read.entries().empty()).to_be_true();
	});
	});
});

CPPSPEC_SPEC(mapping_table)
