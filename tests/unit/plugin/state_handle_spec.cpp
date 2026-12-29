#include "plugin/plugin.h"
#include "plugin/state_handle.h"
#include "plugin/types/plugin_id.h"
#include "serialization/tree.h"
#include "support/printers/plugin_id_printer.h"
#include "support/printers/state_handle_printer.h"

#include <cstdint>
#include <expected>
#include <utility>

#include <cppspec.hpp>

import deluge.serialization.value;

namespace {
struct CounterState {
	int32_t value{0};
	bool operator==(const CounterState&) const = default;
};
/// A plugin whose state is one number.
struct CounterPlugin {
	using State = CounterState;
	static constexpr deluge::plugin::PluginDescriptor descriptor() {
		return {.id = deluge::plugin::PluginId{"test.counter"},
		        .version = 1,
		        .kind = deluge::plugin::PluginKind::Instrument};
	}
	static deluge::serialization::Value encode(const State& s, const deluge::plugin::CodecContext&) {
		auto map = deluge::serialization::Value::make_map();
		map.set("value", deluge::serialization::Value::make_integer(s.value));
		return map;
	}
	static std::expected<void, deluge::plugin::StateError> decode(const deluge::serialization::Value& v, State& s,
	                                                              const deluge::plugin::CodecContext&) {
		if (!v.is_map()) {
			return std::unexpected(deluge::plugin::StateError::NotAMap);
		}
		s.value = deluge::serialization::int_of(v.find("value")).value_or(s.value);
		return {};
	}
};
/// Another plugin, so a handle can be asked for the wrong one.
struct OtherPlugin : CounterPlugin {
	static constexpr deluge::plugin::PluginDescriptor descriptor() {
		return {
		    .id = deluge::plugin::PluginId{"test.other"}, .version = 1, .kind = deluge::plugin::PluginKind::Instrument};
	}
};
using deluge::plugin::StateHandle;
} // namespace

// clang-format off
describe state_handle("a plugin's state, held without knowing its type", ${
	it("is empty until made of a state", _ {
		const StateHandle empty;
		expect(empty.has_value()).to_be_false();
		const StateHandle held = StateHandle::of<CounterPlugin>({.value = 3});
		expect(held.has_value()).to_be_true();
		expect(held.plugin()).to_equal(CounterPlugin::descriptor().id);
	});

	it("copies deeply", _ {
		StateHandle a = StateHandle::of<CounterPlugin>({.value = 3});
		StateHandle b = a;
		b.as<CounterPlugin>()->value = 9;
		expect(a.as<CounterPlugin>()->value).to_equal(3);
		expect(b.as<CounterPlugin>()->value).to_equal(9);
	});

	it("keeps its state where it was when it moves", _ {
		StateHandle a = StateHandle::of<CounterPlugin>({.value = 4});
		CounterState* at = a.as<CounterPlugin>();
		StateHandle b = std::move(a);
		expect(b.as<CounterPlugin>()).to_equal(at);
		StateHandle c;
		c = std::move(b);
		expect(c.as<CounterPlugin>()).to_equal(at);
	});

	it("compares its states", _ {
		expect(StateHandle::of<CounterPlugin>({.value = 1})).to_equal(StateHandle::of<CounterPlugin>({.value = 1}));
		expect(StateHandle::of<CounterPlugin>({.value = 1}))
		    .not_()
		    .to_equal(StateHandle::of<CounterPlugin>({.value = 2}));
		expect(StateHandle::of<CounterPlugin>({.value = 1}))
		    .not_()
		    .to_equal(StateHandle::of<OtherPlugin>({.value = 1}));
		expect(StateHandle{}).to_equal(StateHandle{});
	});

	it("gives its state only to its own plugin", _ {
		StateHandle a = StateHandle::of<CounterPlugin>({.value = 1});
		expect(a.as<OtherPlugin>()).to_be_null();
		const StateHandle& c = a;
		expect(c.as<CounterPlugin>()).not_().to_be_null();
	});

	it("encodes and decodes its state through its plugin", _ {
		StateHandle a = StateHandle::of<CounterPlugin>({.value = 6});
		const deluge::serialization::Value v = a.encode({});
		StateHandle b = StateHandle::of<CounterPlugin>({});
		expect(b.decode(v, {}).has_value()).to_be_true();
		expect(b).to_equal(a);
	});
});
// clang-format on

CPPSPEC_SPEC(state_handle)
