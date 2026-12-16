/// @file
/// @brief A sound's patch cables as a load reads them (`bridge::loadCables`): a file holding more than a param manager
///        can keeps the first 32 and says so with too many patch cables, and the load goes on (main #5403).

#include "definitions_cxx.hpp"
#include "instruments/classic/params.h"
#include "model/project_bridge/cable_bridge.h"
#include "modulation/patch/patch_cable_set.h"
#include "serialization/tree.h"

#include "serialization/value.h"
#include "support/popup_capture.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace spec = deluge::ui::scenes::spec;

namespace {

using deluge::serialization::Value;

/// @brief A `patchCables` node of @p count cables from LFO 1, each to its own param.
Value lfo_cables(size_t count) {
	Value cables = Value::makeArray();
	for (size_t i = 0; i < count; ++i) {
		Value cable = Value::makeMap();
		cable.set("source", Value::makeScalar("lfo1"));
		cable.set("destination", Value::makeScalar(std::string(deluge::instruments::classic::kParams[i].file_name)));
		cable.set("amount", Value::makeScalar("0x10000000"));
		Value box = Value::makeMap();
		box.set("patchCable", std::move(cable));
		cables.append(std::move(box));
	}
	return cables;
}

/// @brief The too-many-patch-cables error notices @p popups saw.
size_t cable_errors(const spec::PopupCapture& popups) {
	const std::string code = std::to_string(static_cast<int32_t>(Error::TooManyPatchCables));
	size_t n = 0;
	for (const spec::PopupEvent& event : popups.events()) {
		n += event.kind == spec::PopupEvent::Kind::ERROR_CODE && event.text == code ? 1 : 0;
	}
	return n;
}

} // namespace

// clang-format off
describe cable_load_spec_body("bridge::loadCables at the cable limit", $ {
	it("keeps 32 of 33 cables and says too many patch cables once, and the load goes on", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet* set = f.clip->paramManager.getPatchCableSet();
		spec::PopupCapture popups;
		Error failure = Error::NONE;
		deluge::bridge::loadCables(*set, lfo_cables(kMaxNumPatchCables + 1), 0, &failure);
		expect(set->numPatchCables).to_equal(static_cast<uint8_t>(kMaxNumPatchCables));
		expect(failure).to_equal(Error::NONE);
		expect(cable_errors(popups)).to_equal(size_t{1});
		spec::make_current(nullptr);
	});

	it("says nothing for a file of 32 cables", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet* set = f.clip->paramManager.getPatchCableSet();
		spec::PopupCapture popups;
		Error failure = Error::NONE;
		deluge::bridge::loadCables(*set, lfo_cables(kMaxNumPatchCables), 0, &failure);
		expect(set->numPatchCables).to_equal(static_cast<uint8_t>(kMaxNumPatchCables));
		expect(cable_errors(popups)).to_equal(size_t{0});
		spec::make_current(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(cable_load_spec, cable_load_spec_body)
