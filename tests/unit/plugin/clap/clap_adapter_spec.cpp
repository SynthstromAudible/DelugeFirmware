// The CLAP adapter: an instrument made a clap_plugin_t gets CLAP's events as ours, blocks split to its piece, its
// note ends back as CLAP's, its params, memory and budget served; Hosted drives it with our events.

#include "plugin/clap/clap_host.h"
#include "plugin/clap/convert.h"
#include "plugin/clap/ext/budget.h"
#include "plugin/clap/hosted.h"
#include "plugin/clap/make_plugin.h"
#include "plugin/events.h"
#include "plugin/instrument.h"
#include "plugin/resource_service.h"

#include "plugin/types/cull_kind.h"
#include "plugin/types/param.h"
#include "test_clap_host.h"

#include <clap/audio-buffer.h>
#include <clap/events.h>
#include <clap/ext/params.h>
#include <clap/ext/state.h>

#include <algorithm>
#include <array>
#include <clap/plugin.h>
#include <clap/process.h>
#include <clap/stream.h>
#include <clap/version.h>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <variant>
#include <vector>

#include <cppspec.hpp>

namespace {

using namespace spec_clap;

using Adapter = ClapPlugin<Recorder>;

constexpr clap_plugin_descriptor_t kDescriptor{.clap_version = CLAP_VERSION,
                                               .id = "spec.recorder",
                                               .name = "Recorder",
                                               .vendor = "spec",
                                               .url = "",
                                               .manual_url = "",
                                               .support_url = "",
                                               .version = "1",
                                               .description = "",
                                               .features = nullptr};

/// CLAP events in one buffer, read back in order.
struct ClapList {
	std::vector<ClapEvent> events;
	clap_input_events_t list{.ctx = this,
	                         .size =
	                             [](const clap_input_events_t* l) {
		                             return static_cast<uint32_t>(static_cast<ClapList*>(l->ctx)->events.size());
	                             },
	                         .get = [](const clap_input_events_t* l, uint32_t i) -> const clap_event_header_t* {
		                         return &static_cast<ClapList*>(l->ctx)->events[i].header;
	                         }};
};
/// Note ends CLAP's way.
struct ClapOut {
	std::vector<clap_event_note_t> ends;
	clap_output_events_t list{.ctx = this, .try_push = [](const clap_output_events_t* l, const clap_event_header_t* e) {
		                          if (e->type == CLAP_EVENT_NOTE_END) {
			                          static_cast<ClapOut*>(l->ctx)->ends.push_back(
			                              reinterpret_cast<const clap_event_note_t&>(*e));
		                          }
		                          return true;
	                          }};
};

[[nodiscard]] clap_event_header_t header(uint16_t type, uint32_t size, uint32_t time) {
	return {.size = size, .time = time, .space_id = CLAP_CORE_EVENT_SPACE_ID, .type = type, .flags = 0};
}
[[nodiscard]] ClapEvent note(uint16_t type, uint32_t time, int32_t id, int16_t key, double velocity) {
	ClapEvent e{};
	e.note = {.header = header(type, sizeof(clap_event_note_t), time),
	          .note_id = id,
	          .port_index = 0,
	          .channel = 0,
	          .key = key,
	          .velocity = velocity};
	return e;
}

/// One activated, processing plugin over a recorder, on the spec host.
struct Rig {
	explicit Rig(uint32_t max_frames = 128) {
		plugin = make_plugin<Recorder>(&host.host, &kDescriptor);
		plugin->init(plugin);
		plugin->activate(plugin, 44100.0, 1, max_frames);
		plugin->start_processing(plugin);
	}
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
	Rig(Rig&&) = delete;
	Rig& operator=(Rig&&) = delete;
	~Rig() {
		if (plugin != nullptr) {
			plugin->destroy(plugin);
		}
	}
	Recorder<ClapHost>& recorder() { return Adapter::of(plugin).instrument(); }

	clap_process_status run(uint32_t frames, ClapList& in, ClapOut& out,
	                        const clap_event_transport_t* transport = nullptr) {
		left.assign(frames, 99.f);
		right.assign(frames, 99.f);
		std::array<float*, 2> channels{left.data(), right.data()};
		clap_audio_buffer_t buffer{
		    .data32 = channels.data(), .data64 = nullptr, .channel_count = 2, .latency = 0, .constant_mask = 0};
		const clap_process_t process{.steady_time = -1,
		                             .frames_count = frames,
		                             .transport = transport,
		                             .audio_inputs = nullptr,
		                             .audio_outputs = &buffer,
		                             .audio_inputs_count = 0,
		                             .audio_outputs_count = 1,
		                             .in_events = &in.list,
		                             .out_events = &out.list};
		return plugin->process(plugin, &process);
	}

	TestClapHost host;
	const clap_plugin_t* plugin = nullptr;
	std::vector<float> left;
	std::vector<float> right;
};

/// A lease service that records what reaches it.
struct FakeService final : deluge::plugin::ResourceService {
	std::vector<std::string> requested;
	std::vector<deluge::plugin::ResourceHandle> released;
	mutable int views = 0;
	[[nodiscard]] deluge::plugin::ResourceHandle request(deluge::plugin::ResourceKind /*kind*/,
	                                                     std::string_view path) override {
		requested.emplace_back(path);
		return 500 + static_cast<deluge::plugin::ResourceHandle>(requested.size());
	}
	void release(deluge::plugin::ResourceHandle handle) override { released.push_back(handle); }
	[[nodiscard]] const void* view(deluge::plugin::ResourceHandle /*handle*/) const override {
		++views;
		return this;
	}
};

/// Registers @p service as the fallback while it lives.
struct Registered {
	explicit Registered(deluge::plugin::ResourceService* service) { resource_fallback() = service; }
	~Registered() { resource_fallback() = nullptr; }
	Registered(const Registered&) = delete;
	Registered& operator=(const Registered&) = delete;
	Registered(Registered&&) = delete;
	Registered& operator=(Registered&&) = delete;
};

} // namespace

// clang-format off
describe clap_adapter("an instrument behind CLAP's ABI", ${
	it("leases through the DAW's resources when it has them", _ {
		TestClapHost host;
		FakeService fallback;
		const Registered registered{&fallback};
		ClapHost h{&host.host};
		const auto lease = h.request(deluge::plugin::ResourceKind::FloatWavetable, "WT/A.wav");
		expect(host.leases.size()).to_equal(std::size_t{1});
		expect(fallback.requested.size()).to_equal(std::size_t{0});
		h.release(lease);
		expect(fallback.released.size()).to_equal(std::size_t{0});
	});

	it("leases through the fallback when the DAW has none", _ {
		TestClapHost host;
		host.offer_resources = false;
		FakeService fallback;
		const Registered registered{&fallback};
		ClapHost h{&host.host};
		const auto lease = h.request(deluge::plugin::ResourceKind::FloatWavetable, "builtin:vowels@88200");
		expect(lease).to_equal(deluge::plugin::ResourceHandle{501});
		expect(fallback.requested).to_equal(std::vector<std::string>{"builtin:vowels@88200"});
		expect(h.view(lease)).to_equal(static_cast<const void*>(&fallback));
		expect(fallback.views).to_equal(1);
		h.release(lease);
		expect(fallback.released).to_equal(std::vector<deluge::plugin::ResourceHandle>{501});
		expect(host.leases.size()).to_equal(std::size_t{0});
	});

	it("has no resources when the DAW has none and nothing is registered", _ {
		TestClapHost host;
		host.offer_resources = false;
		ClapHost h{&host.host};
		const auto lease = h.request(deluge::plugin::ResourceKind::FloatWavetable, "WT/A.wav");
		expect(lease).to_equal(deluge::plugin::kNoResource);
		expect(h.view(lease)).to_be_null();
	});

	it("converts CLAP note, expression, param and MIDI events to ours, in order", _ {
		Rig rig;
		ClapList in;
		in.events.push_back(note(CLAP_EVENT_NOTE_ON, 0, 5, 60, 0.5));
		ClapEvent midi{};
		midi.midi = {.header = header(CLAP_EVENT_MIDI, sizeof(clap_event_midi_t), 3), .port_index = 0,
		             .data = {0x90, 62, 127}};
		in.events.push_back(midi);
		ClapEvent tuning{};
		tuning.expression = {.header = header(CLAP_EVENT_NOTE_EXPRESSION, sizeof(clap_event_note_expression_t), 3),
		                     .expression_id = CLAP_NOTE_EXPRESSION_TUNING, .note_id = 5, .port_index = 0,
		                     .channel = 0, .key = 60, .value = 2.0};
		in.events.push_back(tuning);
		ClapEvent param{};
		param.value = {.header = header(CLAP_EVENT_PARAM_VALUE, sizeof(clap_event_param_value_t), 7), .param_id = 9,
		               .cookie = nullptr, .note_id = -1, .port_index = -1, .channel = -1, .key = -1, .value = 0.25};
		in.events.push_back(param);
		in.events.push_back(note(CLAP_EVENT_NOTE_OFF, 9, 5, 60, 0.0));
		ClapEvent pan = tuning;
		pan.expression.expression_id = CLAP_NOTE_EXPRESSION_PAN;
		pan.expression.header.time = 9;
		in.events.push_back(pan);
		ClapOut out;
		expect(rig.run(64, in, out)).to_equal(CLAP_PROCESS_CONTINUE);
		const auto& seen = rig.recorder().seen;
		expect(seen.size()).to_equal(std::size_t{5});
		expect(seen[0].event.offset).to_equal(0U);
		expect(std::get<NoteOn>(seen[0].event.body).velocity).to_equal(0.5f);
		expect(seen[1].event.offset).to_equal(3U);
		expect(std::get<NoteOn>(seen[1].event.body).note_id).to_equal(kAnyNote);
		expect(std::get<NoteOn>(seen[1].event.body).key).to_equal(int16_t{62});
		expect(std::get<NoteOn>(seen[1].event.body).velocity).to_equal(1.f);
		expect(std::get<NoteExpression>(seen[2].event.body).value).to_equal(2.f);
		expect(seen[3].event.offset).to_equal(7U);
		expect(std::get<ParamValue>(seen[3].event.body).value).to_equal(0.25f);
		expect(std::get<NoteOff>(seen[4].event.body).note_id).to_equal(5);
	});

	it("splits a block longer than its piece, events by offset", _ {
		Rig rig{64};
		ClapList in;
		in.events.push_back(note(CLAP_EVENT_NOTE_ON, 100, 1, 60, 1.0));
		ClapOut out;
		std::ignore = rig.run(150, in, out);
		const auto& calls = rig.recorder().calls;
		expect(calls.size()).to_equal(std::size_t{3});
		expect(calls[0]).to_equal(64U);
		expect(calls[1]).to_equal(64U);
		expect(calls[2]).to_equal(22U);
		expect(rig.recorder().seen.size()).to_equal(std::size_t{1});
		expect(rig.recorder().seen[0].frames).to_equal(64U);
		expect(rig.recorder().seen[0].event.offset).to_equal(36U);
		expect(rig.left[63]).to_equal(63.f);
		expect(rig.left[64]).to_equal(0.f);
		expect(rig.left[149]).to_equal(21.f);
		expect(rig.right[149]).to_equal(-21.f);
	});

	it("hands the host's transport to the instrument, moved on to each piece's first sample", _ {
		Rig rig{64};
		ClapList in;
		ClapOut out;
		std::ignore = rig.run(64, in, out);
		expect(rig.recorder().transports.back().valid).to_equal(false); // no transport
		const clap_event_transport_t t = to_clap(Transport{.tempo = 120.f, .beat = 3.0, .playing = true, .valid = true, .beat_valid = true});
		std::ignore = rig.run(150, in, out, &t);
		const auto& got = rig.recorder().transports;
		expect(got.size()).to_equal(std::size_t{4});
		expect(got[1].valid).to_equal(true);
		expect(got[1].playing).to_equal(true);
		expect(got[1].tempo).to_equal(120.f);
		expect(got[1].beat).to_equal(3.0);
		// 64 samples at 44.1 kHz and 120 BPM: 64 · 2 / 44100 beats on
		expect(got[2].beat).to_be_within(1e-9).of(3.0 + (64.0 * 2.0 / 44100.0));
		const clap_event_transport_t stopped = to_clap(Transport{.tempo = 90.f, .beat = 1.5, .playing = false, .valid = true, .beat_valid = true});
		std::ignore = rig.run(150, in, out, &stopped);
		expect(got.back().beat).to_equal(1.5); // stopped: every piece at the song's place
		expect(got.back().playing).to_equal(false);
	});

	it("reports note ends as CLAP note-end events", _ {
		Rig rig;
		rig.recorder().end_next = 5;
		ClapList in;
		ClapOut out;
		std::ignore = rig.run(32, in, out);
		expect(out.ends.size()).to_equal(std::size_t{1});
		expect(out.ends[0].note_id).to_equal(5);
		expect(out.ends[0].key).to_equal(int16_t{60});
	});

	it("publishes the instrument's params", _ {
		Rig rig;
		const auto* params =
		    static_cast<const clap_plugin_params_t*>(rig.plugin->get_extension(rig.plugin, CLAP_EXT_PARAMS));
		expect(params != nullptr).to_equal(true);
		expect(params->count(rig.plugin)).to_equal(3U);
		clap_param_info_t info{};
		expect(params->get_info(rig.plugin, 1, &info)).to_equal(true);
		expect(info.id).to_equal(9U);
		expect(info.max_value).to_equal(10.0);
		expect(info.default_value).to_equal(2.0);
		double value = 0.0;
		expect(params->get_value(rig.plugin, 9, &value)).to_equal(true);
		expect(value).to_equal(2.0);
	});

	it("shows a param's value to three decimals", _ {
		Rig rig;
		const auto* params =
		    static_cast<const clap_plugin_params_t*>(rig.plugin->get_extension(rig.plugin, CLAP_EXT_PARAMS));
		std::array<char, 32> text{};
		expect(params->value_to_text(rig.plugin, 9, 2.0, text.data(), text.size())).to_equal(true);
		expect(std::string{text.data()}).to_equal(std::string{"2.000"});
		expect(params->value_to_text(rig.plugin, 9, -0.5, text.data(), text.size())).to_equal(true);
		expect(std::string{text.data()}).to_equal(std::string{"-0.500"});
		expect(params->value_to_text(rig.plugin, 9, 1234.5678, text.data(), text.size())).to_equal(true);
		expect(std::string{text.data()}).to_equal(std::string{"1234.568"});
		expect(params->value_to_text(rig.plugin, 9, 1.0, text.data(), 4)).to_equal(false); // "1.000" needs 6
	});

	it("names a setting's steps and leaves it unautomated", _ {
		Rig rig;
		const auto* params =
		    static_cast<const clap_plugin_params_t*>(rig.plugin->get_extension(rig.plugin, CLAP_EXT_PARAMS));
		clap_param_info_t info{};
		expect(params->get_info(rig.plugin, 2, &info)).to_equal(true);
		expect(info.id).to_equal(12U);
		expect(info.flags & CLAP_PARAM_IS_AUTOMATABLE).to_equal(0U);
		expect(info.flags & CLAP_PARAM_IS_STEPPED).to_equal(static_cast<uint32_t>(CLAP_PARAM_IS_STEPPED));
		expect(info.flags & CLAP_PARAM_IS_ENUM).to_equal(static_cast<uint32_t>(CLAP_PARAM_IS_ENUM));
		std::array<char, 32> text{};
		expect(params->value_to_text(rig.plugin, 12, 2.0, text.data(), text.size())).to_equal(true);
		expect(std::string{text.data()}).to_equal(std::string{"Grains"});
		double value = -1.0;
		expect(params->text_to_value(rig.plugin, 12, "mallet", &value)).to_equal(true);
		expect(value).to_equal(1.0);
		expect(params->text_to_value(rig.plugin, 12, "2", &value)).to_equal(true);
		expect(value).to_equal(2.0);
		expect(params->get_info(rig.plugin, 1, &info)).to_equal(true);
		expect(info.flags & CLAP_PARAM_IS_AUTOMATABLE).to_equal(static_cast<uint32_t>(CLAP_PARAM_IS_AUTOMATABLE));
	});

	it("allocates through the host's memory and frees it all", _ {
		auto rig = std::make_unique<Rig>();
		expect(rig->host.allocations.size()).to_equal(std::size_t{1});
		expect(rig->host.allocations.begin()->second.bytes).to_equal(std::size_t{256});
		expect(rig->host.allocations.begin()->second.placement).to_equal(static_cast<uint8_t>(Placement::Fast));
		rig->plugin->destroy(rig->plugin);
		expect(rig->host.allocations.size()).to_equal(std::size_t{0});
		rig->plugin = nullptr;
	});

	it("serves the budget extension", _ {
		Rig rig;
		const auto* budget = static_cast<const DelugeBudget*>(rig.plugin->get_extension(rig.plugin, kBudgetExt));
		expect(budget != nullptr).to_equal(true);
		expect(budget->voice_count(rig.plugin)).to_equal(3U);
		uint32_t rating = 0;
		expect(budget->cull_rating(rig.plugin, false, &rating)).to_equal(false);
		rig.recorder().rating = 7;
		expect(budget->cull_rating(rig.plugin, false, &rating)).to_equal(true);
		expect(rating).to_equal(7U);
		budget->cull(rig.plugin, static_cast<uint8_t>(CullKind::SpeedUp));
		expect(rig.recorder().culled.size()).to_equal(std::size_t{1});
		expect(rig.recorder().culled[0]).to_equal(CullKind::SpeedUp);
	});

	it("is driven by Hosted with our events, and applies a flushed param", _ {
		TestClapHost host;
		auto hosted = Hosted::adopt(make_plugin<Recorder>(&host.host, &kDescriptor));
		expect(hosted.has_value()).to_equal(true);
		expect(hosted->activate(44100.0, 1, 128)).to_equal(true);
		expect(hosted->set_param(ParamId{9}, 4.0)).to_equal(true);
		expect(hosted->param(ParamId{9}).value_or(0.0)).to_equal(4.0);
		expect(hosted->start()).to_equal(true);
		EventList<4> events;
		std::ignore = events.push({.offset = 2, .body = NoteOn{.note_id = 8, .key = 64, .velocity = 0.75f}});
		std::vector<float> left(16);
		std::vector<float> right(16);
		NoteEnds<64> ends;
		expect(hosted->process(16, events.events(), left, right, &ends)).to_equal(CLAP_PROCESS_CONTINUE);
		expect(left[15]).to_equal(15.f);
		auto& recorder = Adapter::of(hosted->plugin()).instrument();
		expect(recorder.seen.size()).to_equal(std::size_t{2}); // the flushed param, then the note
		expect(std::get<NoteOn>(recorder.seen[1].event.body).velocity).to_equal(0.75f);
		expect(recorder.seen[1].event.offset).to_equal(2U);
	});

	it("applies a flushed param at once, active or not", _ {
		TestClapHost host;
		auto hosted = Hosted::adopt(make_plugin<Recorder>(&host.host, &kDescriptor));
		expect(hosted->set_param(ParamId{9}, 5.0)).to_equal(true);
		expect(hosted->param(ParamId{9}).value_or(0.0)).to_equal(5.0);
	});

	it("saves its params with its state for a CLAP host, and restores them", _ {
		TestClapHost host;
		auto hosted = Hosted::adopt(make_plugin<Recorder>(&host.host, &kDescriptor));
		std::ignore = hosted->set_param(ParamId{9}, 7.0);
		const auto* state =
		    static_cast<const clap_plugin_state_t*>(hosted->plugin()->get_extension(hosted->plugin(), CLAP_EXT_STATE));
		std::string bytes;
		clap_ostream_t out{.ctx = &bytes, .write = [](const clap_ostream_t* s, const void* buffer, uint64_t size) {
			                   static_cast<std::string*>(s->ctx)->append(static_cast<const char*>(buffer), size);
			                   return static_cast<int64_t>(size);
		                   }};
		expect(state->save(hosted->plugin(), &out)).to_equal(true);
		std::ignore = hosted->set_param(ParamId{9}, 1.0);
		struct Reader {
			std::string* bytes;
			std::size_t at;
		} reader{&bytes, 0};
		clap_istream_t in{.ctx = &reader, .read = [](const clap_istream_t* s, void* buffer, uint64_t size) {
			                  auto& r = *static_cast<Reader*>(s->ctx);
			                  const std::size_t n = std::min<std::size_t>(size, r.bytes->size() - r.at);
			                  std::memcpy(buffer, r.bytes->data() + r.at, n);
			                  r.at += n;
			                  return static_cast<int64_t>(n);
		                  }};
		expect(state->load(hosted->plugin(), &in)).to_equal(true);
		expect(hosted->param(ParamId{9}).value_or(0.0)).to_equal(7.0);
		expect(host.value_rescans).to_equal(1U); // the host is told the values changed
	});

	it("refuses to process before processing starts", _ {
		TestClapHost host;
		const clap_plugin_t* plugin = make_plugin<Recorder>(&host.host, &kDescriptor);
		plugin->init(plugin);
		plugin->activate(plugin, 44100.0, 1, 128);
		std::array<float, 8> left{};
		std::array<float, 8> right{};
		std::array<float*, 2> channels{left.data(), right.data()};
		clap_audio_buffer_t buffer{
		    .data32 = channels.data(), .data64 = nullptr, .channel_count = 2, .latency = 0, .constant_mask = 0};
		ClapList in;
		ClapOut out;
		const clap_process_t process{.steady_time = -1, .frames_count = 8, .transport = nullptr,
		                             .audio_inputs = nullptr, .audio_outputs = &buffer, .audio_inputs_count = 0,
		                             .audio_outputs_count = 1, .in_events = &in.list, .out_events = &out.list};
		expect(plugin->process(plugin, &process)).to_equal(CLAP_PROCESS_ERROR);
		plugin->destroy(plugin);
	});

	it("applies a block of no frames' params", _ {
		Rig rig;
		ClapList in;
		ClapEvent param{};
		param.value = {.header = header(CLAP_EVENT_PARAM_VALUE, sizeof(clap_event_param_value_t), 0), .param_id = 9,
		               .cookie = nullptr, .note_id = -1, .port_index = -1, .channel = -1, .key = -1, .value = 6.0};
		in.events.push_back(param);
		ClapOut out;
		std::ignore = rig.run(0, in, out);
		expect(rig.recorder().nine).to_equal(6.f);
	});

	it("takes a load while active at the next block, and tells the host on the main thread", _ {
		Rig rig;
		const auto* state = static_cast<const clap_plugin_state_t*>(rig.plugin->get_extension(rig.plugin, CLAP_EXT_STATE));
		std::string bytes = R"({"state":{"value":1},"params":{"9":1090519040}})"; // 8.0f's bits
		struct Reader {
			std::string* bytes;
			std::size_t at;
		} reader{&bytes, 0};
		clap_istream_t stream{.ctx = &reader, .read = [](const clap_istream_t* s, void* buffer, uint64_t size) {
			                      auto& r = *static_cast<Reader*>(s->ctx);
			                      const std::size_t n = std::min<std::size_t>(size, r.bytes->size() - r.at);
			                      std::memcpy(buffer, r.bytes->data() + r.at, n);
			                      r.at += n;
			                      return static_cast<int64_t>(n);
		                      }};
		expect(state->load(rig.plugin, &stream)).to_equal(true);
		expect(rig.recorder().nine).to_equal(2.f); // not yet: the audio thread takes it
		ClapList in;
		ClapOut out;
		std::ignore = rig.run(8, in, out);
		expect(rig.recorder().nine).to_equal(8.f);
		expect(rig.host.callbacks_asked).to_be_greater_than(0U);
		rig.plugin->on_main_thread(rig.plugin);
		expect(rig.host.value_rescans).to_equal(1U);
		expect(rig.recorder().main_thread_calls).to_equal(1U);
	});
});
// clang-format on

CPPSPEC_SPEC(clap_adapter)
