#include "instruments/classic/cables.h"
#include "instruments/classic/naming.h"
#include "plugin/types/param.h"
#include "project/controller_mapping.h"
#include "project/controls_codec.h"
#include "project/param_address.h"
#include "serialization/parse_xml.h"

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

#include "support/printers/param_target_printer.h"

#include <cppspec.hpp>

import deluge.instruments.classic.params;
import deluge.serialization.value;
import deluge.note_devices.arp.params;

using namespace deluge::project;
using deluge::plugin::ParamId;
using deluge::serialization::Value;
namespace ip = deluge::instruments::classic::params;

namespace {
Value element(std::string_view xml, std::string_view name) {
	return *deluge::serialization::parse_xml(xml)->find(name);
}

/// The target of mod button @p button's knob @p knob in @p controls; none when it has no entry.
std::optional<ParamTarget> target_at(const std::vector<ControllerMapping>& controls, int button, int knob) {
	for (const ControllerMapping& mapping : controls) {
		if (mapping.control.button == button && mapping.control.knob == knob) {
			return mapping.target;
		}
	}
	return std::nullopt;
}

/// A classic sound's knob on @p id.
ParamTarget engine(ParamId id) {
	return engine_target(id.value);
}
} // namespace

// clang-format off
describe controls("a sound's mod knobs as model records", ${
	it("reads mod knobs by button and knob over a new sound's pages, a cable's depth included", _ {
		Value sound = element(R"(<sound><modKnobs>
			<modKnob controlsParam="pan" /><modKnob controlsParam="volumePostFX" />
			<modKnob controlsParam="pitch" patchAmountFromSource="lfo1" /><modKnob controlsParam="nosuchparam" />
			<modKnob controlsParam="lfo1Rate" /></modKnobs></sound>)", "sound");
		auto controls = decode_controls(sound, deluge::instruments::classic::kNaming);
		// every knob a sound has: the file's five places over the device pages' sixteen
		expect(controls.size()).to_equal(size_t{16});
		expect(target_at(controls, 1, 0))
		    .to_equal(std::optional{engine(*deluge::instruments::classic::cable_depth_id(deluge::instruments::classic::PatchSource::LfoGlobal1, ip::kPitch))});
		// the unnamed fourth knob, (1, 1), stays on its page's; lfo1Rate is button 2, knob 0
		expect(target_at(controls, 1, 1)).to_equal(std::optional{engine(ip::kLpfFrequency)});
		expect(target_at(controls, 2, 0)).to_equal(std::optional{engine(ip::kLfo1Rate)});
		// a knob past the file's keeps its page's
		expect(target_at(controls, 7, 0)).to_equal(std::optional{engine(ip::kBitcrushAmount)});
	});

	it("keeps a pre-3.2 cable range knob on its page, as the firmware reads it", _ {
		Value sound = element(R"(<sound><modKnobs><modKnob controlsParam="range" patchAmountFromSource="lfo2" />
			</modKnobs></sound>)", "sound");
		expect(target_at(decode_controls(sound, deluge::instruments::classic::kNaming), 0, 0))
		    .to_equal(std::optional{engine(ip::kPan)});
	});

	it("points a mod knob's volume target where the runtime does", _ {
		Value sound = element(R"(<sound><modKnobs><modKnob controlsParam="volume" /></modKnobs></sound>)", "sound");
		expect(target_at(decode_controls(sound, deluge::instruments::classic::kNaming), 0, 0))
		    .to_equal(std::optional{engine(ip::kVolumePostFX)});
	});

	it("reads a plain arp name as the arp's param, and arpRate with a source as the cable to its row", _ {
		Value sound = element(R"(<sound><modKnobs>
			<modKnob controlsParam="arpGate" /><modKnob controlsParam="arpRate" />
			<modKnob controlsParam="arpRate" patchAmountFromSource="lfo1" /></modKnobs></sound>)", "sound");
		const auto controls = decode_controls(sound, deluge::instruments::classic::kNaming);
		expect(target_at(controls, 0, 0)).to_equal(std::optional{ParamTarget{.space = ParamSpace::ARP, .id = deluge::note_devices::arp::params::kGate}});
		expect(target_at(controls, 0, 1)).to_equal(std::optional{ParamTarget{.space = ParamSpace::ARP, .id = deluge::note_devices::arp::params::kRate}});
		expect(target_at(controls, 1, 0))
		    .to_equal(std::optional{engine(*deluge::instruments::classic::cable_depth_id(
		        deluge::instruments::classic::PatchSource::LfoGlobal1, ip::kArpRate))});

		Value again = Value::make_map();
		encode_controls(controls, deluge::instruments::classic::kNaming, again);
		const auto reread = decode_controls(again, deluge::instruments::classic::kNaming);
		expect(reread.size()).to_equal(controls.size());
		for (size_t i = 0; i < controls.size() && i < reread.size(); ++i) {
			expect(reread[i].target).to_equal(controls[i].target);
		}
	});

	it("round-trips a sound's knobs through its element", _ {
		Value sound = element(R"(<sound><modKnobs><modKnob controlsParam="pan" />
			<modKnob controlsParam="pitch" patchAmountFromSource="lfo1" patchAmountFromSecondSource="envelope2" />
			</modKnobs></sound>)", "sound");
		auto controls = decode_controls(sound, deluge::instruments::classic::kNaming);
		Value again = Value::make_map();
		encode_controls(controls, deluge::instruments::classic::kNaming, again);
		const auto reread = decode_controls(again, deluge::instruments::classic::kNaming);
		expect(reread.size()).to_equal(controls.size());
		for (size_t i = 0; i < controls.size(); ++i) {
			expect(reread[i].target).to_equal(controls[i].target);
			const auto& was = controls[i].control;
			const auto& is = reread[i].control;
			expect(static_cast<int>(is.button)).to_equal(static_cast<int>(was.button));
			expect(static_cast<int>(is.knob)).to_equal(static_cast<int>(was.knob));
		}
	});
});

CPPSPEC_SPEC(controls)
