#include "instruments/classic/cables.h"
#include "instruments/classic/naming.h"

#include <cstdint>
#include <string_view>

#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include "plugin/types/param_naming.h"
#include "support/printers/param_id_printer.h"

#include <cppspec.hpp>

import deluge.instruments.classic.params;

using namespace deluge::instruments::classic;
using namespace deluge::instruments::classic::params;
using deluge::plugin::ParamId;
using deluge::plugin::ParamRef;

namespace {
uint32_t depth(PatchSource source, ParamId destination) {
	return cable_depth_id(source, destination)->value;
}
} // namespace

// clang-format off
describe naming("the Deluge instrument's names for its params", ${
	it("names a param by its file name", _ {
		expect(kNaming.id_of({"lpfFrequency"})->value).to_equal(params::kLpfFrequency.value);
		expect(kNaming.ref_of(params::kLpfFrequency).param).to_equal(std::string_view("lpfFrequency"));
	});

	it("names a cable's depth by its param and sources, nearest the param first", _ {
		const uint32_t pitchDepth = depth(PatchSource::LfoGlobal1, params::kPitch);
		expect(kNaming.id_of({"pitch", "lfo1"})->value).to_equal(pitchDepth);
		const uint32_t nested = depth(PatchSource::Envelope1, ParamId{pitchDepth});
		expect(kNaming.id_of({"pitch", "lfo1", "envelope2"})->value).to_equal(nested);
		const ParamRef ref = kNaming.ref_of(ParamId{nested});
		expect(ref.param).to_equal(std::string_view("pitch"));
		expect(ref.source).to_equal(std::string_view("lfo1"));
		expect(ref.second_source).to_equal(std::string_view("envelope2"));
	});

	it("names the arp rate's row by a cable to it alone: the plain name is the arp's", _ {
		const deluge::plugin::ParamInfo* row = deluge::plugin::find_param(kParams, params::kArpRate);
		expect(row).not_().to_be_null();
		if (row != nullptr) {
			expect(row->flags.has(deluge::plugin::ParamFlag::DestinationOnly)).to_be_true();
		}
		expect(kNaming.id_of({"arpRate"})).not_().to_have_value();
		expect(kNaming.id_of({"arpRate", "lfo1"})->value).to_equal(depth(PatchSource::LfoGlobal1, params::kArpRate));
		expect(kNaming.ref_of(ParamId{depth(PatchSource::LfoGlobal1, params::kArpRate)}).param)
		    .to_equal(std::string_view("arpRate"));
	});

	it("names nothing for an unknown param or the pre-3.2 range", _ {
		expect(kNaming.id_of({"nosuchparam"})).not_().to_have_value();
		expect(kNaming.id_of({"range"})).not_().to_have_value();
	});

	it("points a mod knob at the volume the runtime uses", _ {
		expect(kNaming.mod_knob_target(params::kVolume).value).to_equal(params::kVolumePostFX.value);
		expect(kNaming.mod_knob_target(params::kVolumePostReverbSend).value).to_equal(params::kVolumePostFX.value);
		expect(kNaming.mod_knob_target(ParamId{depth(PatchSource::Sidechain, params::kVolumePostFX)}).value)
		    .to_equal(depth(PatchSource::Sidechain, params::kVolumePostReverbSend));
		expect(kNaming.mod_knob_target(ParamId{depth(PatchSource::LfoGlobal1, params::kVolumePostFX)}).value)
		    .to_equal(depth(PatchSource::LfoGlobal1, params::kVolume));
		expect(kNaming.mod_knob_target(params::kPan).value).to_equal(params::kPan.value);
	});
});

CPPSPEC_SPEC(naming)
