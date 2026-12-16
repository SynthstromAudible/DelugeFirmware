// An effect behind CLAP's ABI: the one adapter makes it a clap_plugin_t with an in-place audio port pair and the tail
// extension, and no note port; Hosted drives it in place; its memory reaches the host through an EffectHost.

#include "plugin/clap/effect_host.h"
#include "plugin/clap/ext/budget.h"
#include "plugin/clap/hosted.h"
#include "plugin/clap/make_plugin.h"

#include "../effect_fixtures.h"
#include "plugin/effect.h"
#include "plugin/events.h"
#include "plugin/instrument.h"

#include <algorithm>
#include <clap/audio-buffer.h>
#include <clap/events.h>
#include <clap/ext/audio-ports.h>
#include <clap/ext/note-ports.h>
#include <clap/ext/tail.h>

#include <array>
#include <bit>
#include <clap/plugin.h>
#include <clap/process.h>
#include <clap/version.h>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <tuple>
#include <vector>

#include <cppspec.hpp>

namespace {

namespace plugin = deluge::plugin;
using plugin::clap::EffectHost;
using plugin::clap::Hosted;
using plugin::clap::make_plugin;

constexpr clap_plugin_descriptor_t kGainDescriptor{.clap_version = CLAP_VERSION,
                                                   .id = "spec.gain",
                                                   .name = "Gain",
                                                   .vendor = "spec",
                                                   .url = "",
                                                   .manual_url = "",
                                                   .support_url = "",
                                                   .version = "1",
                                                   .description = "",
                                                   .features = nullptr};
constexpr clap_plugin_descriptor_t kRingerDescriptor{.clap_version = CLAP_VERSION,
                                                     .id = "spec.ringer",
                                                     .name = "Ringer",
                                                     .vendor = "spec",
                                                     .url = "",
                                                     .manual_url = "",
                                                     .support_url = "",
                                                     .version = "1",
                                                     .description = "",
                                                     .features = nullptr};

constexpr uint32_t kBlock = 64;

/// The input's sample @p i: a slow ramp, so every block differs.
[[nodiscard]] float input(std::size_t i) {
	return 0.5f * static_cast<float>(i % 300) / 300.f;
}

/// A hosted effect, activated and processing.
[[nodiscard]] std::optional<Hosted> hosted(const clap_plugin_t* plugin) {
	std::optional<Hosted> h = Hosted::adopt(plugin);
	if (h && h->activate(44100.0, 1, kBlock)) {
		std::ignore = h->start();
	}
	return h;
}

} // namespace

// clang-format off
describe effect_clap("an effect behind CLAP's ABI", ${
	it("renders hosted what the C++ effect renders called directly, bit for bit", _ {
		spec_fx::Host direct_host;
		spec_fx::Gain<spec_fx::Host> direct;
		expect(direct.activate({.sample_rate = 44100.f, .max_block = kBlock}, direct_host)).to_be_true();
		direct.start_processing();

		spec_fx::Host host;
		EffectHost<spec_fx::Host> effect_host{host};
		std::optional<Hosted> fx = hosted(make_plugin<spec_fx::Gain>(effect_host.host(), &kGainDescriptor));
		expect(fx.has_value()).to_be_true();

		std::vector<float> l1(1000), r1(1000), l2(1000), r2(1000);
		for (std::size_t i = 0; i < 1000; ++i) {
			l1[i] = l2[i] = input(i);
			r1[i] = r2[i] = -input(i + 7);
		}
		const std::array<plugin::Event, 1> change{
		    plugin::Event{.offset = 0, .body = plugin::ParamValue{.id = spec_fx::Gain<spec_fx::Host>::kGain, .value = 0.25f}}};
		for (std::size_t start = 0, block = 0; start < 1000; start += kBlock, ++block) {
			const auto n = static_cast<uint32_t>(std::min<std::size_t>(kBlock, 1000 - start));
			const std::span<const plugin::Event> events = block == 3 ? std::span<const plugin::Event>{change} : std::span<const plugin::Event>{};
			plugin::EffectBlock b{.frames = n, .events = events, .left = {&l1[start], n}, .right = {&r1[start], n}};
			std::ignore = direct.process(b);
			std::ignore = fx->process_in_place(n, events, {&l2[start], n}, {&r2[start], n});
		}
		for (std::size_t i = 0; i < 1000; ++i) {
			expect(std::bit_cast<uint32_t>(l2[i])).to_equal(std::bit_cast<uint32_t>(l1[i]));
			expect(std::bit_cast<uint32_t>(r2[i])).to_equal(std::bit_cast<uint32_t>(r1[i]));
		}
		expect(l2[3 * kBlock + 63]).not_().to_equal(input(3 * kBlock + 63));
	});

	it("copies the input into the output when the host gives two buffers", _ {
		spec_fx::Host host;
		EffectHost<spec_fx::Host> effect_host{host};
		const clap_plugin_t* p = make_plugin<spec_fx::Gain>(effect_host.host(), &kGainDescriptor);
		expect(p->init(p)).to_be_true();
		expect(p->activate(p, 44100.0, 1, kBlock)).to_be_true();
		expect(p->start_processing(p)).to_be_true();
		std::vector<float> in_l(kBlock, 0.5f), in_r(kBlock, -0.5f), out_l(kBlock, 9.f), out_r(kBlock, 9.f);
		std::array<float*, 2> in_channels{in_l.data(), in_r.data()};
		std::array<float*, 2> out_channels{out_l.data(), out_r.data()};
		clap_audio_buffer_t in{.data32 = in_channels.data(), .data64 = nullptr, .channel_count = 2, .latency = 0, .constant_mask = 0};
		clap_audio_buffer_t out{.data32 = out_channels.data(), .data64 = nullptr, .channel_count = 2, .latency = 0, .constant_mask = 0};
		clap_input_events_t no_events{.ctx = nullptr, .size = [](const clap_input_events_t*) { return 0U; },
		                              .get = [](const clap_input_events_t*, uint32_t) -> const clap_event_header_t* { return nullptr; }};
		const clap_process_t process{.steady_time = -1, .frames_count = kBlock, .transport = nullptr, .audio_inputs = &in,
		                             .audio_outputs = &out, .audio_inputs_count = 1, .audio_outputs_count = 1,
		                             .in_events = &no_events, .out_events = nullptr};
		expect(p->process(p, &process)).to_equal(CLAP_PROCESS_CONTINUE);
		expect(out_l[10]).to_be_within(1e-6f).of(0.5f);
		expect(out_r[63]).to_be_within(1e-6f).of(-0.5f);
		expect(in_l[10]).to_equal(0.5f);
		p->destroy(p);
	});

	it("processes silence when the host gives no input", _ {
		spec_fx::Host host;
		EffectHost<spec_fx::Host> effect_host{host};
		const clap_plugin_t* p = make_plugin<spec_fx::Gain>(effect_host.host(), &kGainDescriptor);
		expect(p->init(p)).to_be_true();
		expect(p->activate(p, 44100.0, 1, kBlock)).to_be_true();
		expect(p->start_processing(p)).to_be_true();
		std::vector<float> out_l(kBlock, 9.f), out_r(kBlock, 9.f);
		std::array<float*, 2> out_channels{out_l.data(), out_r.data()};
		clap_audio_buffer_t out{.data32 = out_channels.data(), .data64 = nullptr, .channel_count = 2, .latency = 0, .constant_mask = 0};
		clap_input_events_t no_events{.ctx = nullptr, .size = [](const clap_input_events_t*) { return 0U; },
		                              .get = [](const clap_input_events_t*, uint32_t) -> const clap_event_header_t* { return nullptr; }};
		const clap_process_t process{.steady_time = -1, .frames_count = kBlock, .transport = nullptr, .audio_inputs = nullptr,
		                             .audio_outputs = &out, .audio_inputs_count = 0, .audio_outputs_count = 1,
		                             .in_events = &no_events, .out_events = nullptr};
		std::ignore = p->process(p, &process);
		expect(std::ranges::all_of(out_l, [](float s) { return s == 0.f; })).to_be_true();
		expect(std::ranges::all_of(out_r, [](float s) { return s == 0.f; })).to_be_true();
		p->destroy(p);
	});

	it("allocates a hosted effect's memory through its EffectHost's host", _ {
		spec_fx::Host host;
		{
			EffectHost<spec_fx::Host> effect_host{host};
			std::optional<Hosted> fx = hosted(make_plugin<spec_fx::Ringer>(effect_host.host(), &kRingerDescriptor));
			expect(fx.has_value()).to_be_true();
			expect(host.allocations).to_equal(std::size_t{1});
			expect(static_cast<int>(host.live.begin()->second.second)).to_equal(static_cast<int>(plugin::Placement::Large));
		}
		expect(host.frees).to_equal(std::size_t{1});
		expect(host.live.empty()).to_be_true();
	});

	it("reports its tail: Tail while ringing, then Sleep", _ {
		spec_fx::Host host;
		EffectHost<spec_fx::Host> effect_host{host};
		std::optional<Hosted> fx = hosted(make_plugin<spec_fx::Ringer>(effect_host.host(), &kRingerDescriptor));
		const auto* tail = static_cast<const clap_plugin_tail_t*>(fx->plugin()->get_extension(fx->plugin(), CLAP_EXT_TAIL));
		expect(tail).not_().to_be_null();
		std::vector<float> l(kBlock, 0.5f), r(kBlock, 0.5f);
		expect(fx->process_in_place(kBlock, {}, l, r)).to_equal(CLAP_PROCESS_CONTINUE);
		expect(tail->get(fx->plugin())).to_equal(0U);
		std::ranges::fill(l, 0.f);
		std::ranges::fill(r, 0.f);
		expect(fx->process_in_place(kBlock, {}, l, r)).to_equal(CLAP_PROCESS_TAIL);
		expect(tail->get(fx->plugin())).to_equal(static_cast<uint32_t>(INT32_MAX));
		clap_process_status status = CLAP_PROCESS_TAIL;
		for (int i = 0; i < 100000 && status == CLAP_PROCESS_TAIL; ++i) {
			std::ranges::fill(l, 0.f);
			std::ranges::fill(r, 0.f);
			status = fx->process_in_place(kBlock, {}, l, r);
		}
		expect(status).to_equal(CLAP_PROCESS_SLEEP);
		expect(tail->get(fx->plugin())).to_equal(0U);
	});

	it("keeps Hosted small enough to make, move and hold on the device's stack", _ {
		// The program stack is 32 KB: a Hosted is made, moved into an optional and into a slot, so its event buffer
		// must not live inside it
		expect(sizeof(Hosted)).to_be_less_than(std::size_t{256});
	});

	it("has no note ports and one in-place audio port pair", _ {
		spec_fx::Host host;
		EffectHost<spec_fx::Host> effect_host{host};
		std::optional<Hosted> fx = hosted(make_plugin<spec_fx::Gain>(effect_host.host(), &kGainDescriptor));
		const clap_plugin_t* p = fx->plugin();
		expect(p->get_extension(p, CLAP_EXT_NOTE_PORTS)).to_be_null();
		const auto* ports = static_cast<const clap_plugin_audio_ports_t*>(p->get_extension(p, CLAP_EXT_AUDIO_PORTS));
		expect(ports->count(p, true)).to_equal(1U);
		expect(ports->count(p, false)).to_equal(1U);
		clap_audio_port_info_t in{};
		clap_audio_port_info_t out{};
		expect(ports->get(p, 0, true, &in)).to_be_true();
		expect(ports->get(p, 0, false, &out)).to_be_true();
		expect(in.channel_count).to_equal(2U);
		expect(out.channel_count).to_equal(2U);
		expect(in.flags & CLAP_AUDIO_PORT_IS_MAIN).to_equal(static_cast<uint32_t>(CLAP_AUDIO_PORT_IS_MAIN));

		expect(in.in_place_pair).to_equal(out.id);
		expect(out.in_place_pair).to_equal(in.id);
		expect(p->get_extension(p, deluge::plugin::clap::kBudgetExt)).to_be_null();
	});
});
// clang-format on

CPPSPEC_SPEC(effect_clap)
