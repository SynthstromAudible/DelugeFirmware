// A host for the modern instrument's specs, driven directly or through CLAP's ABI: a scripted budget, counted
// allocations, an in-memory resource map, a voice clock; and a runner that plays a list of blocks through either.

#pragma once

#include "plugin/clap/clap_host.h"
#include "plugin/clap/hosted.h"
#include "plugin/clap/make_plugin.h"
#include "plugin/events.h"
#include "plugin/instrument.h"

#include "plugin/types/engine_view.h"
#include "plugin/types/placement.h"
#include "plugin/types/resource.h"
#include "test_clap_host.h"

#include <algorithm>
#include <clap/plugin.h>
#include <clap/process.h>
#include <clap/version.h>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
import deluge.dsp.fp.envelope;
import deluge.instruments.modern.audio.layers;
import deluge.instruments.modern.audio.matrix;
import deluge.instruments.modern.audio.rows;
import deluge.instruments.modern.instrument;
import deluge.instruments.modern.state;

namespace spec_modern {

using namespace deluge::instruments::modern::instrument;
using namespace deluge::instruments::modern::audio::layers;
using namespace deluge::instruments::modern::audio::rows;
using namespace deluge::instruments::modern::state;
namespace plugin = deluge::plugin;
namespace matrix = deluge::instruments::modern::audio::matrix;

/// The amp program a new layer's ENV 1 makes at 44.1 kHz: the pool's settings the instrument sets.
[[nodiscard]] inline deluge::dsp::fp::Program default_amp() {
	return deluge::instruments::modern::audio::matrix::env_program({}, {}, 44100.f);
}

/// @brief The direct path's host.
struct TestHost {
	spec_clap::BudgetMode mode = spec_clap::BudgetMode::ALWAYS;
	uint32_t capacity = 0;
	uint32_t booked = 0;
	std::vector<uint32_t> admitted;
	/// The participants a CAPACITY admit culls through: each a rating and a cull.
	struct Participant {
		std::function<std::optional<uint32_t>()> rating;
		std::function<void()> cull;
	};
	std::vector<Participant> participants;
	uint32_t tick = 0;

	struct Allocation {
		std::size_t bytes;
		plugin::Placement placement;
	};
	std::map<void*, Allocation> allocations;
	std::map<std::string, const void*> tables;
	std::map<uint32_t, std::string> leases;
	std::vector<std::string> released;
	uint32_t next_lease = 1;

	void admit(uint32_t cycles) {
		admitted.push_back(cycles);
		if (mode == spec_clap::BudgetMode::CAPACITY && booked + cycles > capacity) {
			const Participant* best = nullptr;
			uint32_t best_rating = 0;
			for (const Participant& p : participants) {
				const std::optional<uint32_t> r = p.rating();
				if (r && (best == nullptr || best_rating < *r)) {
					best = &p;
					best_rating = *r;
				}
			}
			if (best != nullptr) {
				best->cull();
			}
		}
		booked += cycles;
	}
	[[nodiscard]] int32_t direness() const { return 0; }
	[[nodiscard]] uint32_t clock() const { return ++const_cast<TestHost*>(this)->tick; }
	bool refuse_large = false;  ///< Every LARGE allocation fails (a host out of SDRAM).
	bool refuse_render = false; ///< Every RENDER allocation fails (a host out of on-chip SRAM).
	std::vector<std::pair<std::size_t, std::size_t>> spills; ///< Each spill the instrument told: its layer and bytes.
	void note_spill(std::size_t layer, std::size_t bytes) { spills.emplace_back(layer, bytes); }
	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align, plugin::Placement where) {
		if ((refuse_large && where == plugin::Placement::Large)
		    || (refuse_render && where == plugin::Placement::Render)) {
			return nullptr;
		}
		void* p = ::operator new(bytes, std::align_val_t{std::max<std::size_t>(align, 64)}, std::nothrow);
		if (p != nullptr) {
			allocations[p] = {bytes, where};
		}
		return p;
	}
	void request_main() { ++main_requests; }
	uint32_t main_requests = 0;
	void free(void* p) {
		allocations.erase(p);
		::operator delete(p, std::align_val_t{64});
	}
	[[nodiscard]] plugin::ResourceHandle request(plugin::ResourceKind kind, std::string_view path) {
		const uint32_t lease = next_lease++;
		leases[lease] = std::string{path};
		kinds[lease] = kind;
		return lease;
	}
	std::map<uint32_t, plugin::ResourceKind> kinds; ///< Each lease's kind, as requested (kept after release).
	void release(plugin::ResourceHandle handle) {
		const auto found = leases.find(handle);
		if (found != leases.end()) {
			released.push_back(found->second);
			leases.erase(found);
		}
	}
	[[nodiscard]] const void* view(plugin::ResourceHandle handle) const {
		const auto lease = leases.find(handle);
		if (lease == leases.end()) {
			return nullptr;
		}
		const auto table = tables.find(lease->second);
		return table == tables.end() ? nullptr : table->second;
	}
};

using Direct = Instrument<TestHost, WarpRow>;
template <class H>
using WarpInstrumentOver = Instrument<H, WarpRow>;

constexpr uint32_t kBlock = 64;

/// @brief What a run gives back.
struct Run {
	std::vector<float> left;
	std::vector<float> right;
	std::vector<plugin::NoteEnd> ends;
	std::vector<std::size_t> end_blocks; ///< The block each NoteEnd came in.
	std::vector<plugin::Status> status;
	std::size_t paths_differ = 0; ///< Samples or note ends where the direct and CLAP paths disagreed (both()).
};

/// @brief Blocks of events, by block index.
using Script = std::map<std::size_t, std::vector<plugin::Event>>;

/// @brief @p t moved on by a block, while it plays.
inline void advance(plugin::Transport& t) {
	if (t.beat_valid && t.playing) {
		t.beat += (static_cast<double>(kBlock) * static_cast<double>(t.tempo)) / (60.0 * 44100.0);
	}
}

/// @brief The direct path: the instrument as C++ over a TestHost.
struct DirectRig {
	explicit DirectRig(const Direct::State& state = {}) {
		std::ignore = inst.set_state(state);
		std::ignore = inst.activate({.sample_rate = 44100.f, .max_block = kBlock}, host);
		inst.start_processing();
	}
	DirectRig(const DirectRig&) = delete;
	DirectRig& operator=(const DirectRig&) = delete;
	DirectRig(DirectRig&&) = delete;
	DirectRig& operator=(DirectRig&&) = delete;
	~DirectRig() { inst.deactivate(); }

	plugin::Status block(std::span<const plugin::Event> events, std::span<float> left, std::span<float> right,
	                     plugin::NoteEnds<64>& ends) {
		plugin::ProcessOut out{
		    .left = left, .right = right, .note_ends = &ends, .engine_view = view, .engine_view_layer = view_layer};
		const plugin::Status s = inst.process({.frames = kBlock, .events = events, .transport = transport}, out);
		advance(transport);
		return s;
	}

	TestHost host;
	Direct inst;
	plugin::Transport transport{};      ///< The host's, moved on by each block while it plays.
	plugin::EngineView* view = nullptr; ///< Where each block's engine view goes, if anywhere.
	uint8_t view_layer = 0;             ///< The layer it watches.
};

/// @brief The modern instrument over the warp and Wavetable FM rows.
using WarpWfm = Instrument<TestHost, WarpRow, WfmRow>;

/// @brief The direct path over the warp and Wavetable FM rows.
struct WfmRig {
	explicit WfmRig(const WarpWfm::State& state = {}) {
		std::ignore = inst.set_state(state);
		std::ignore = inst.activate({.sample_rate = 44100.f, .max_block = kBlock}, host);
		inst.start_processing();
	}
	WfmRig(const WfmRig&) = delete;
	WfmRig& operator=(const WfmRig&) = delete;
	WfmRig(WfmRig&&) = delete;
	WfmRig& operator=(WfmRig&&) = delete;
	~WfmRig() { inst.deactivate(); }
	plugin::Status block(std::span<const plugin::Event> events, std::span<float> left, std::span<float> right,
	                     plugin::NoteEnds<64>& ends) {
		plugin::ProcessOut out{.left = left, .right = right, .note_ends = &ends};
		return inst.process({.frames = kBlock, .events = events}, out);
	}
	TestHost host;
	WarpWfm inst;
};

/// @brief The CLAP path: the same instrument made a clap_plugin_t, held by Hosted.
struct ClapRig {
	explicit ClapRig(const Direct::State& state = {}) {
		hosted.emplace(
		    *plugin::clap::Hosted::adopt(plugin::clap::make_plugin<WarpInstrumentOver>(&host.host, &kDescriptor)));
		instrument().set_state(as_clap(state));
		std::ignore = hosted->activate(44100.0, 1, kBlock);
		std::ignore = hosted->start();
	}
	ClapRig(const ClapRig&) = delete;
	ClapRig& operator=(const ClapRig&) = delete;
	ClapRig(ClapRig&&) = delete;
	ClapRig& operator=(ClapRig&&) = delete;
	~ClapRig() { hosted.reset(); }

	plugin::Status block(std::span<const plugin::Event> events, std::span<float> left, std::span<float> right,
	                     plugin::NoteEnds<64>& ends) {
		const clap_process_status s = hosted->process(kBlock, events, left, right, &ends, transport);
		advance(transport);
		return s == CLAP_PROCESS_SLEEP  ? plugin::Status::Sleep
		       : s == CLAP_PROCESS_TAIL ? plugin::Status::Tail
		                                : plugin::Status::Continue;
	}
	Instrument<plugin::clap::ClapHost, WarpRow>& instrument() {
		return plugin::clap::ClapPlugin<WarpInstrumentOver>::of(hosted->plugin()).instrument();
	}
	static Instrument<plugin::clap::ClapHost, WarpRow>::State as_clap(const Direct::State& state) {
		return state; // the same State type: State<WarpRow> whatever the host
	}

	static constexpr clap_plugin_descriptor_t kDescriptor{.clap_version = CLAP_VERSION,
	                                                      .id = "spec.float",
	                                                      .name = "Float",
	                                                      .vendor = "spec",
	                                                      .url = "",
	                                                      .manual_url = "",
	                                                      .support_url = "",
	                                                      .version = "1",
	                                                      .description = "",
	                                                      .features = nullptr};
	spec_clap::TestClapHost host;
	std::optional<plugin::clap::Hosted> hosted;
	plugin::Transport transport{}; ///< The host's, moved on by each block while it plays.
};

/// @brief Plays @p blocks blocks of @p script through @p rig.
template <class Rig>
Run run(Rig& rig, const Script& script, std::size_t blocks) {
	Run r;
	r.left.resize(blocks * kBlock);
	r.right.resize(blocks * kBlock);
	for (std::size_t b = 0; b < blocks; ++b) {
		plugin::EventList<64> list;
		if (const auto found = script.find(b); found != script.end()) {
			for (const plugin::Event& e : found->second) {
				std::ignore = list.push(e);
			}
		}
		plugin::NoteEnds<64> ends;
		r.status.push_back(rig.block(list.events(), std::span{r.left}.subspan(b * kBlock, kBlock),
		                             std::span{r.right}.subspan(b * kBlock, kBlock), ends));
		for (const plugin::NoteEnd& e : ends.ends()) {
			r.ends.push_back(e);
			r.end_blocks.push_back(b);
		}
	}
	return r;
}

/// @brief Peak magnitude of samples [from, to).
[[nodiscard]] inline float peak(const std::vector<float>& x, std::size_t from, std::size_t to) {
	float p = 0.f;
	for (std::size_t i = from; i < to && i < x.size(); ++i) {
		p = std::max(p, std::abs(x[i]));
	}
	return p;
}

} // namespace spec_modern
