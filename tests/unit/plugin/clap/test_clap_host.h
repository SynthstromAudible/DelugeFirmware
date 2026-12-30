// A CLAP host for specs, serving the Deluge's host extensions over counters, and a recording instrument.

#pragma once

#include "plugin/clap/ext/budget.h"
#include "plugin/clap/ext/memory.h"
#include "plugin/clap/ext/resources.h"
#include "plugin/events.h"
#include "plugin/instrument.h"
#include "plugin/plugin.h"
#include "plugin/types/activate.h"
#include "plugin/types/cull_kind.h"
#include "plugin/types/float_param.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include "plugin/types/placement.h"
#include "plugin/types/plugin_id.h"
#include "serialization/tree.h"

#include <algorithm>
#include <clap/ext/params.h>
#include <clap/host.h>
#include <clap/id.h>
#include <clap/plugin.h>
#include <clap/version.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <map>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <variant>
#include <vector>

import deluge.serialization.value;

namespace spec_clap {

using namespace deluge::plugin;
using namespace deluge::plugin::clap;

/// @brief How the test host's budget answers admit().
enum class BudgetMode : uint8_t {
	ALWAYS,   ///< Every note fits.
	CAPACITY, ///< Notes fit up to `capacity` booked cycles; past it, the best participant's victim is culled.
};

/// @brief One budget participant the test host can cull: a plugin's table.
struct Participant {
	const clap_plugin_t* plugin = nullptr;
	const DelugeBudget* budget = nullptr;
};

/// @brief The host. Its clap_host_t's host_data points back at it.
struct TestClapHost {
	TestClapHost() {
		host.host_data = this;
		host.get_extension = [](const clap_host_t* h, const char* id) -> const void* {
			auto& self = *static_cast<TestClapHost*>(h->host_data);
			if (std::strcmp(id, kBudgetHostExt) == 0) {
				return &self.budget_ext;
			}
			if (std::strcmp(id, kMemoryExt) == 0) {
				return &self.memory_ext;
			}
			if (self.offer_resources && std::strcmp(id, kResourcesExt) == 0) {
				return &self.resources_ext;
			}
			if (std::strcmp(id, CLAP_EXT_PARAMS) == 0) {
				return &self.params_ext;
			}
			return nullptr;
		};
	}
	TestClapHost(const TestClapHost&) = delete;
	TestClapHost& operator=(const TestClapHost&) = delete;
	TestClapHost(TestClapHost&&) = delete;
	TestClapHost& operator=(TestClapHost&&) = delete;
	~TestClapHost() = default;

	static TestClapHost& of(const clap_host_t* h) { return *static_cast<TestClapHost*>(h->host_data); }

	/// The cull walk: the participant with the strictly highest rating (the first on a tie) loses its victim.
	void cull_best() {
		const Participant* best = nullptr;
		uint32_t best_rating = 0;
		for (const Participant& p : participants) {
			uint32_t rating = 0;
			if (p.budget->cull_rating(p.plugin, false, &rating) && (best == nullptr || best_rating < rating)) {
				best = &p;
				best_rating = rating;
			}
		}
		if (best != nullptr) {
			best->budget->cull(best->plugin, static_cast<uint8_t>(CullKind::FastRelease));
		}
	}

	clap_host_t host{.clap_version = CLAP_VERSION,
	                 .host_data = nullptr,
	                 .name = "spec host",
	                 .vendor = "spec",
	                 .url = "",
	                 .version = "1",
	                 .get_extension = nullptr,
	                 .request_restart = [](const clap_host_t* h) { ++of(h).restarts_asked; },
	                 .request_process = [](const clap_host_t* /*h*/) {},
	                 .request_callback = [](const clap_host_t* h) { ++of(h).callbacks_asked; }};

	bool offer_resources = true; ///< Whether get_extension offers deluge.resources (a desktop DAW does not).
	BudgetMode mode = BudgetMode::ALWAYS;
	uint32_t capacity = 0;
	uint32_t booked = 0;
	std::vector<uint32_t> admitted;
	std::vector<Participant> participants;
	uint32_t tick = 0;

	struct Allocation {
		std::size_t bytes;
		uint8_t placement;
	};
	std::map<void*, Allocation> allocations;
	std::size_t allocation_count = 0; ///< Ever made.

	std::map<std::string, const void*> tables;
	std::map<uint32_t, std::string> leases;
	std::vector<std::string> released;
	uint32_t next_lease = 1;

	uint32_t value_rescans = 0;   ///< clap.params rescans asking for values.
	uint32_t all_rescans = 0;     ///< clap.params rescans of everything (the param list changed).
	uint32_t restarts_asked = 0;  ///< request_restart calls.
	uint32_t callbacks_asked = 0; ///< request_callback calls.
	clap_host_params_t params_ext{
	    .rescan =
	        [](const clap_host_t* h, clap_param_rescan_flags flags) {
		        if ((flags & CLAP_PARAM_RESCAN_VALUES) != 0) {
			        ++of(h).value_rescans;
		        }
		        if ((flags & CLAP_PARAM_RESCAN_ALL) != 0) {
			        ++of(h).all_rescans;
		        }
	        },
	    .clear = [](const clap_host_t* /*h*/, clap_id /*id*/, clap_param_clear_flags /*flags*/) {},
	    .request_flush = [](const clap_host_t* /*h*/) {},
	};
	DelugeBudgetHost budget_ext{
	    .admit =
	        [](const clap_host_t* h, uint32_t cycles) {
		        auto& self = of(h);
		        self.admitted.push_back(cycles);
		        if (self.mode == BudgetMode::CAPACITY && self.booked + cycles > self.capacity) {
			        self.cull_best();
		        }
		        self.booked += cycles;
	        },
	    .direness = [](const clap_host_t* /*h*/) { return int32_t{0}; },
	    .clock = [](const clap_host_t* h) { return ++of(h).tick; },
	};
	DelugeMemory memory_ext{
	    .allocate = [](const clap_host_t* h, size_t bytes, size_t align, uint8_t placement) -> void* {
		    void* p = ::operator new(bytes, std::align_val_t{std::max<size_t>(align, 64)}, std::nothrow);
		    if (p != nullptr) {
			    of(h).allocations[p] = {bytes, placement};
			    ++of(h).allocation_count;
		    }
		    return p;
	    },
	    .free =
	        [](const clap_host_t* h, void* p) {
		        auto& self = of(h);
		        const auto found = self.allocations.find(p);
		        if (found != self.allocations.end()) {
			        self.allocations.erase(found);
		        }
		        ::operator delete(p, std::align_val_t{64});
	        },
	};
	DelugeResources resources_ext{
	    .request =
	        [](const clap_host_t* h, uint8_t /*kind*/, const char* path) {
		        auto& self = of(h);
		        const uint32_t lease = self.next_lease++;
		        self.leases[lease] = path;
		        return lease;
	        },
	    .release =
	        [](const clap_host_t* h, uint32_t handle) {
		        auto& self = of(h);
		        const auto found = self.leases.find(handle);
		        if (found != self.leases.end()) {
			        self.released.push_back(found->second);
			        self.leases.erase(found);
		        }
	        },
	    .view = [](const clap_host_t* h, uint32_t handle) -> const void* {
		    auto& self = of(h);
		    const auto lease = self.leases.find(handle);
		    if (lease == self.leases.end()) {
			    return nullptr;
		    }
		    const auto table = self.tables.find(lease->second);
		    return table == self.tables.end() ? nullptr : table->second;
	    },
	};
};

/// @brief An instrument that records what it is given: every event (with its block's frames), writes i and −i, and
/// can end a note on its next block.
template <class H>
struct Recorder {
	struct State {
		int32_t value = 0;
	};
	struct Seen {
		uint32_t frames;
		Event event;
	};

	static constexpr PluginDescriptor descriptor() {
		return {.id = PluginId{"test.recorder"}, .kind = PluginKind::Instrument};
	}
	static deluge::serialization::Value encode(const State& state, const CodecContext& /*context*/) {
		auto map = deluge::serialization::Value::make_map();
		map.set("value", deluge::serialization::Value::make_integer(state.value));
		return map;
	}
	static std::expected<void, StateError> decode(const deluge::serialization::Value& value, State& out,
	                                              const CodecContext& /*context*/) {
		if (!value.is_map()) {
			return std::unexpected(StateError::NotAMap);
		}
		out.value = deluge::serialization::int_of(value.find("value")).value_or(out.value);
		return {};
	}
	static std::span<const FloatParam> params() {
		static constexpr std::array<std::string_view, 3> kKinds{"Noise", "Mallet", "Grains"};
		static constexpr std::array<FloatParam, 3> kParams{
		    FloatParam{.id = ParamId{3}, .name = "three", .min = -1.f, .max = 1.f, .default_value = 0.f},
		    FloatParam{.id = ParamId{9}, .name = "nine", .min = 0.f, .max = 10.f, .default_value = 2.f},
		    FloatParam{.id = ParamId{12},
			           .name = "kind",
			           .min = 0.f,
			           .max = 2.f,
			           .default_value = 0.f,
			           .flags = ParamFlags{ParamFlag::Stepped} | ParamFlag::Enum | ParamFlag::Setting,
			           .choices = kKinds},
		};
		return kParams;
	}
	[[nodiscard]] float value(ParamId id) const { return id.value == 9 ? nine : 0.f; }
	[[nodiscard]] const State& state() const { return state_; }
	bool activate(const Activate& activate, H& host) {
		host_ = &host;
		max_block = activate.max_block;
		memory = host.allocate(256, 16, Placement::Fast);
		return memory != nullptr;
	}
	void deactivate() {
		host_->free(memory);
		memory = nullptr;
	}
	bool set_state(const State& state) {
		state_ = state;
		return true;
	}
	void start_processing() {}
	void stop_processing() {}
	void on_main_thread() { ++main_thread_calls; }
	Status process(const ProcessIn& in, ProcessOut& out) {
		calls.push_back(in.frames);
		transports.push_back(in.transport);
		for (const Event& e : in.events) {
			seen.push_back({in.frames, e});
			if (const auto* p = std::get_if<ParamValue>(&e.body); p != nullptr && p->id.value == 9) {
				nine = p->value;
			}
		}
		for (uint32_t i = 0; i < in.frames; ++i) {
			out.left[i] = static_cast<float>(i);
			out.right[i] = -static_cast<float>(i);
		}
		if (end_next && out.note_ends != nullptr) {
			std::ignore = out.note_ends->push(NoteEnd{.note_id = *end_next, .key = 60});
			end_next.reset();
		}
		return Status::Continue;
	}
	[[nodiscard]] uint32_t marginal_cost() const { return 100; }
	[[nodiscard]] std::optional<uint32_t> cull_rating(bool /*skip*/) const { return rating; }
	void cull(CullKind kind) { culled.push_back(kind); }
	[[nodiscard]] uint32_t voice_count() const { return voices; }

	H* host_ = nullptr;
	State state_;
	uint32_t max_block = 0;
	void* memory = nullptr;
	float nine = 2.f;
	std::vector<uint32_t> calls;
	std::vector<Transport> transports; ///< Each block's.
	std::vector<Seen> seen;
	std::optional<NoteId> end_next;
	std::optional<uint32_t> rating;
	std::vector<CullKind> culled;
	uint32_t voices = 3;
	uint32_t main_thread_calls = 0;
};

} // namespace spec_clap
