// The instrument concept: events sort by offset, a minimal instrument satisfies the concept, a type without
// process does not.

#include "plugin/events.h"
#include "plugin/instrument.h"
#include "plugin/plugin.h"
#include "plugin/types/activate.h"
#include "plugin/types/cull_kind.h"
#include "plugin/types/float_param.h"
#include "plugin/types/param.h"
#include "plugin/types/placement.h"
#include "plugin/types/plugin_id.h"
#include "plugin/types/resource.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>

#include <cppspec.hpp>

import deluge.serialization.value;

namespace {

using namespace deluge::plugin;

struct FakeHost {
	void admit(uint32_t /*cycles*/) {}
	[[nodiscard]] int32_t direness() const { return 0; }
	[[nodiscard]] uint32_t clock() const { return 1; }
	[[nodiscard]] void* allocate(std::size_t /*bytes*/, std::size_t /*align*/, Placement /*where*/) { return nullptr; }
	void free(void* /*p*/) {}
	void request_main() {}
	[[nodiscard]] ResourceHandle request(ResourceKind /*kind*/, std::string_view /*path*/) { return kNoResource; }
	void release(ResourceHandle /*handle*/) {}
	[[nodiscard]] const void* view(ResourceHandle /*handle*/) const { return nullptr; }
};

struct Silent {
	struct State {};
	static constexpr PluginDescriptor descriptor() {
		return {.id = PluginId{"test.silent"}, .kind = PluginKind::Instrument};
	}
	static deluge::serialization::Value encode(const State& /*state*/, const CodecContext& /*context*/) {
		return deluge::serialization::Value::make_map();
	}
	static std::expected<void, StateError> decode(const deluge::serialization::Value& /*value*/, State& /*out*/,
	                                              const CodecContext& /*context*/) {
		return {};
	}
	static std::span<const FloatParam> params() { return {}; }
	[[nodiscard]] float value(ParamId /*id*/) const { return 0.f; }
	[[nodiscard]] const State& state() const { return state_; }
	bool activate(const Activate& /*activate*/, FakeHost& /*host*/) { return true; }
	void deactivate() {}
	bool set_state(const State& /*state*/) { return true; }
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

struct NoProcess {
	struct State {};
	static constexpr PluginDescriptor descriptor() { return {.id = PluginId{"test.no-process"}}; }
};

} // namespace

// clang-format off
describe instrument_concept("the instrument concept", ${
	it("keeps events in offset order, equal offsets in arrival order", _ {
		EventList<8> list;
		expect(list.push({.offset = 10, .body = NoteOn{.note_id = 1, .key = 60}})).to_equal(true);
		expect(list.push({.offset = 2, .body = NoteOn{.note_id = 2, .key = 61}})).to_equal(true);
		expect(list.push({.offset = 10, .body = NoteOff{.note_id = 1, .key = 60}})).to_equal(true);
		const auto events = list.events();
		expect(events.size()).to_equal(std::size_t{3});
		expect(std::get<NoteOn>(events[0].body).note_id).to_equal(2);
		expect(std::get<NoteOn>(events[1].body).note_id).to_equal(1);
		expect(events[2].body.index()).to_equal(std::size_t{1}); // NoteOff
	});

	it("refuses an event past its capacity", _ {
		EventList<1> list;
		expect(list.push({.offset = 0, .body = NoteChoke{}})).to_equal(true);
		expect(list.push({.offset = 0, .body = NoteChoke{}})).to_equal(false);
		expect(list.events().size()).to_equal(std::size_t{1});
	});

	it("is satisfied by an instrument with every call, and not by one without process", _ {
		expect(instrument<Silent, FakeHost>).to_equal(true);
		expect(instrument<NoProcess, FakeHost>).to_equal(false);
	});
});
// clang-format on

CPPSPEC_SPEC(instrument_concept)
