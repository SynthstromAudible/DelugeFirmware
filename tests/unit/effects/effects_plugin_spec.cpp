#include "effect_test_states.h"
#include "effects/plugin.h"
#include "effects/state.h"
#include "effects/words.h"
#include "plugin/plugin.h"
#include "plugin/state_handle.h"
#include "plugin/types/plugin_id.h"
#include "serialization/value.h"
#include "support/printers/plugin_id_printer.h"
#include "support/printers/state_handle_printer.h"
#include "support/printers/value_printer.h"

#include <ostream>
#include <utility>

#include <cppspec.hpp>

using deluge::effects::DelugeEffects;
using deluge::plugin::StateHandle;

using namespace deluge::effects::testing;

namespace {
/// Another engine over the same state, so a handle can be asked for the wrong one.
struct OtherEffects : DelugeEffects {
	static constexpr deluge::plugin::PluginDescriptor descriptor() {
		return {.id = deluge::plugin::PluginId{"test.other-effects"},
		        .version = 1,
		        .kind = deluge::plugin::PluginKind::Effect};
	}
};
} // namespace

// clang-format off
describe effects_plugin("a host chain's effects held through a state handle", ${
	it("copies deeply", _ {
		const StateHandle original = StateHandle::of<DelugeEffects>(busy());
		StateHandle copy = original;
		copy.as<DelugeEffects>()->filter.lpf_mode = deluge::effects::LpfMode::SvfBand;
		expect(*original.as<DelugeEffects>()).to_equal(busy());
		expect(copy).not_().to_equal(original);
	});

	it("keeps the state where it was when the handle moves", _ {
		StateHandle handle = StateHandle::of<DelugeEffects>(busy());
		const deluge::effects::EffectStates* before = handle.as<DelugeEffects>();
		const StateHandle moved = std::move(handle);
		expect(moved.as<DelugeEffects>()).to_equal(before);
	});

	it("names the effects engine, and answers no other", _ {
		const StateHandle handle = StateHandle::of<DelugeEffects>(busy());
		expect(handle.plugin()).to_equal(deluge::plugin::kDelugeEffects);
		expect(handle.as<OtherEffects>()).to_be_null();
	});

	it("encodes what it decodes", _ {
		const StateHandle handle = StateHandle::of<DelugeEffects>(busy());
		const deluge::serialization::Value encoded = handle.encode(kAtOne);
		StateHandle read = StateHandle::of<DelugeEffects>({});
		expect(read.decode(encoded, kAtOne).has_value()).to_be_true();
		expect(read.encode(kAtOne)).to_equal(encoded);
	});
});

CPPSPEC_SPEC(effects_plugin)
