// A route's key in a song's baseline tables: its destination's file name, then its sources from the param outward.
#include "instruments/classic/cables.h"
#include "instruments/classic/route_key.h"

#include "plugin/types/param.h"
#include "support/printers/optional_printer.h"
#include "support/printers/param_id_printer.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cppspec.hpp>

import deluge.instruments.classic.params;

namespace classic = deluge::instruments::classic;
using classic::kUnknownDestination;
using classic::PatchSource;
namespace param = classic::params;
using deluge::plugin::ParamId;

namespace {

/// @brief The depth of @p source onto @p destination, which the spec knows is a route.
ParamId depth(PatchSource source, ParamId destination) {
	return classic::cable_depth_id(source, destination).value();
}

/// @brief The routes and the keys a song file gives them (#5425's patchRouteKey spellings).
std::vector<std::pair<ParamId, std::string>> named_routes() {
	const ParamId env2_to_lpf = depth(PatchSource::Envelope1, param::kLpfFrequency);
	return {
	    {env2_to_lpf, "lpfFrequency.envelope2"},
	    {depth(PatchSource::Aftertouch, env2_to_lpf), "lpfFrequency.envelope2.aftertouch"},
	    {depth(PatchSource::LfoGlobal1, param::kPitch), "pitch.lfo1"},
	    {depth(PatchSource::Velocity, param::kVolume), "volume.velocity"},
	    {depth(PatchSource::LfoGlobal1, param::kPan), "pan.lfo1"},
	    {depth(PatchSource::LfoGlobal2, param::kLpfFrequency), "lpfFrequency.lfo3"},
	    {depth(PatchSource::Sidechain, param::kVolumePostFX), "volumePostFX.compressor"},
	    {depth(PatchSource::LfoLocal1, param::kOscAVolume), "oscAVolume.lfo2"},
	    {depth(PatchSource::Note, param::kHpfFrequency), "hpfFrequency.note"},
	    {depth(PatchSource::Random, param::kReverbAmount), "reverbAmount.random"},
	    {depth(PatchSource::Y, depth(PatchSource::X, param::kPitch)), "pitch.x.y"},
	    {depth(PatchSource::LfoGlobal1, kUnknownDestination), "none.lfo1"},
	};
}

} // namespace

// clang-format off
describe route_key("a route's key in a song's baseline tables", ${
	it("spells each route as #5425 does: destination, then sources from the param outward", _ {
		for (const auto& [route, key] : named_routes()) {
			expect(classic::route_key(route)).to_equal(key);
		}
	});

	it("reads each key back as its route", _ {
		for (const auto& [route, key] : named_routes()) {
			expect(classic::route_of_key(key)).to_equal(std::optional{route});
		}
	});

	it("names no route for a plain param, a third source, or a cable to a param no cable reaches", _ {
		expect(classic::route_key(param::kPitch)).to_equal(std::string{});
		const ParamId two = depth(PatchSource::Y, depth(PatchSource::X, param::kPitch));
		expect(classic::route_key(depth(PatchSource::Note, two))).to_equal(std::string{});
		expect(classic::route_key(depth(PatchSource::LfoGlobal1, param::kPortamento))).to_equal(std::string{});
	});

	it("reads no route from a key naming an unknown param or source, no source, three sources, or an unpatched param", _ {
		for (const char* key : {"wobble.lfo1", "pitch.wobble", "pitch", "pitch.", "pitch.x.y.note", "portamento.lfo1",
		                        "range.lfo1", "pitch.none", ".lfo1", ""}) {
			expect(classic::route_of_key(key)).to_equal(std::optional<ParamId>{});
		}
	});
});
// clang-format on

CPPSPEC_SPEC(route_key)
