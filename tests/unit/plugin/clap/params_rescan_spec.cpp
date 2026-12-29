// Params are the instance's: a plugin whose state changes its param list asks its CLAP host to restart while active
// and rescans everything once deactivated (CLAP lets a param list change only then); one deactivated rescans at once.

#include "plugin/clap/clap_host.h"
#include "plugin/clap/hosted.h"
#include "plugin/clap/make_plugin.h"

#include "plugin/instrument.h"
#include "plugin/plugin.h"
#include "plugin/types/activate.h"
#include "plugin/types/cull_kind.h"
#include "plugin/types/float_param.h"
#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "serialization/tree.h"
#include "test_clap_host.h"

#include <array>
#include <clap/ext/params.h>
#include <clap/plugin.h>
#include <clap/version.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

#include <cppspec.hpp>

import deluge.serialization.value;

namespace {

using namespace spec_clap;

/// An instrument with as many params as its state says (1 to 3).
template <class H>
struct Morph {
	struct State {
		int32_t count = 1;
	};
	static constexpr PluginDescriptor descriptor() { return {.id = PluginId{"test.morph"}}; }
	static deluge::serialization::Value encode(const State& state, const CodecContext& /*context*/) {
		auto map = deluge::serialization::Value::make_map();
		map.set("count", deluge::serialization::Value::make_integer(state.count));
		return map;
	}
	static std::expected<void, StateError> decode(const deluge::serialization::Value& value, State& out,
	                                              const CodecContext& /*context*/) {
		if (!value.is_map()) {
			return std::unexpected(StateError::NotAMap);
		}
		out.count = deluge::serialization::int_of(value.find("count")).value_or(out.count);
		return {};
	}
	static constexpr std::array<FloatParam, 3> kAll{
	    FloatParam{.id = ParamId{1}, .name = "one"},
	    FloatParam{.id = ParamId{2}, .name = "two"},
	    FloatParam{.id = ParamId{3}, .name = "three"},
	};
	[[nodiscard]] std::span<const FloatParam> params() const {
		return std::span<const FloatParam>{kAll}.first(static_cast<std::size_t>(std::clamp(state_.count, 1, 3)));
	}
	[[nodiscard]] float value(ParamId /*id*/) const { return 0.f; }
	[[nodiscard]] const State& state() const { return state_; }
	bool activate(const Activate& /*activate*/, H& /*host*/) { return true; }
	void deactivate() {}
	bool set_state(const State& state) {
		state_ = state;
		return true;
	}
	void start_processing() {}
	void stop_processing() {}
	void on_main_thread() {}
	Status process(const ProcessIn& /*in*/, ProcessOut& /*out*/) { return Status::Sleep; }
	[[nodiscard]] uint32_t marginal_cost() const { return 0; }
	[[nodiscard]] std::optional<uint32_t> cull_rating(bool /*skip*/) const { return std::nullopt; }
	void cull(CullKind /*kind*/) {}
	[[nodiscard]] uint32_t voice_count() const { return 0; }
	State state_;
};

constexpr clap_plugin_descriptor_t kDescriptor{.clap_version = CLAP_VERSION,
                                               .id = "test.morph",
                                               .name = "Morph",
                                               .vendor = "spec",
                                               .url = "",
                                               .manual_url = "",
                                               .support_url = "",
                                               .version = "1",
                                               .description = "",
                                               .features = nullptr};

[[nodiscard]] deluge::serialization::Value count_of(int32_t n) {
	return Morph<ClapHost>::encode({.count = n}, {});
}

} // namespace

// clang-format off
describe params_rescan("a plugin whose state changes its params", ${
	it("asks its CLAP host to restart while active, and rescans everything once deactivated", _ {
		TestClapHost host;
		std::optional<Hosted> h = Hosted::adopt(make_plugin<Morph>(&host.host, &kDescriptor));
		const auto* params = static_cast<const clap_plugin_params_t*>(h->plugin()->get_extension(h->plugin(), CLAP_EXT_PARAMS));
		expect(params->count(h->plugin())).to_equal(1U);
		expect(h->activate(44100.0, 1, 128)).to_be_true();
		expect(h->decode(count_of(1), {})).to_be_true();
		expect(host.restarts_asked).to_equal(0U); // the same params: nothing to tell
		expect(h->decode(count_of(3), {})).to_be_true();
		expect(host.restarts_asked).to_equal(1U);
		expect(host.all_rescans).to_equal(0U); // not while active
		expect(params->count(h->plugin())).to_equal(1U); // the list a CLAP host reads changes only once deactivated
		clap_param_info_t info{};
		expect(params->get_info(h->plugin(), 1, &info)).to_be_false();
		h->deactivate();
		expect(host.all_rescans).to_equal(1U);
		expect(params->count(h->plugin())).to_equal(3U);
		expect(h->decode(count_of(2), {})).to_be_true(); // deactivated: rescanned at once
		expect(host.all_rescans).to_equal(2U);
		expect(host.restarts_asked).to_equal(1U);
	});
});
// clang-format on

CPPSPEC_SPEC(params_rescan)
