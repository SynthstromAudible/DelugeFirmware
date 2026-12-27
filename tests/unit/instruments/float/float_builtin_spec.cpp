// The float instrument on the built-in wavetables through the CLAP adapter, as a desktop DAW hosts it: no
// deluge.resources, so its leases go to the shared provider the plugin registers. Silent until a table's build has
// run, then the table, for warp (flat and rotating) and for a Wavetable FM operator.

#include "instruments/float/float_instrument.h"
#include "instruments/float/rows/warp_row.h"
#include "instruments/float/rows/wfm_row.h"
import deluge.instruments.modern.state;
#include "plugin/clap/clap_host.h"
#include "plugin/clap/hosted.h"
#include "plugin/clap/make_plugin.h"
#include "plugin/events.h"
#include "plugin/instrument.h"
#include "plugin/resource_service.h"
#include "plugin/resources/resource_provider.h"
#include "plugin/resources/seams.h"

import deluge.instruments.modern.audio.pool;
#include "test_host.h"

#include <clap/plugin.h>
#include <clap/process.h>
#include <clap/version.h>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cppspec.hpp>
import deluge.dsp.fp.warp;

namespace {

using namespace spec_float;
namespace sfp = deluge::instruments::modern::audio::pool;
namespace warp = deluge::dsp::fp::warp;
namespace res = deluge::plugin::resources;

template <class H>
using Both = FloatInstrument<H, WarpRow, WfmRow>;
using BothState = deluge::instruments::modern::state::State<WarpRow, WfmRow>;

/// Queues jobs; the spec runs them.
struct QueueRunner final : res::JobRunner {
	std::vector<std::function<void()>> jobs;
	void run(std::function<void()> job) override { jobs.push_back(std::move(job)); }
	void run_all() {
		std::vector<std::function<void()>> now = std::move(jobs);
		jobs.clear();
		for (auto& job : now) {
			job();
		}
	}
};

/// No files: the built-ins only.
struct NoFiles final : res::FileSource {
	[[nodiscard]] std::optional<Samples> read(std::string_view /*path*/) override { return std::nullopt; }
};

struct Heap final : res::Memory {
	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align) override {
		return ::operator new(bytes, std::align_val_t{align});
	}
	void free(void* p, std::size_t align) override { ::operator delete(p, std::align_val_t{align}); }
};

/// The provider, with the paths asked of it recorded.
struct Recording final : plugin::ResourceService {
	explicit Recording(plugin::ResourceService& inner) : inner{inner} {}
	[[nodiscard]] plugin::ResourceHandle request(plugin::ResourceKind kind, std::string_view path) override {
		paths.emplace_back(path);
		return inner.request(kind, path);
	}
	void release(plugin::ResourceHandle handle) override { inner.release(handle); }
	[[nodiscard]] const void* view(plugin::ResourceHandle handle) const override { return inner.view(handle); }
	plugin::ResourceService& inner;
	std::vector<std::string> paths;
};

/// A desktop DAW's plugin: the float instrument over warp and Wavetable FM behind CLAP, its host without
/// deluge.resources, the provider registered as the fallback before the plugin is made.
struct DawRig {
	explicit DawRig(const BothState& state) {
		plugin::clap::resource_fallback() = &recording;
		host.offer_resources = false;
		hosted.emplace(*plugin::clap::Hosted::adopt(plugin::clap::make_plugin<Both>(&host.host, &kDescriptor)));
		plugin::clap::ClapPlugin<Both>::of(hosted->plugin()).instrument().set_state(state);
		std::ignore = hosted->activate(44100.0, 1, kBlock);
		std::ignore = hosted->start();
	}
	DawRig(const DawRig&) = delete;
	DawRig& operator=(const DawRig&) = delete;
	DawRig(DawRig&&) = delete;
	DawRig& operator=(DawRig&&) = delete;
	~DawRig() {
		hosted.reset(); // its leases released while the provider lives
		plugin::clap::resource_fallback() = nullptr;
	}

	plugin::Status block(std::span<const plugin::Event> events, std::span<float> left, std::span<float> right,
	                     plugin::NoteEnds<64>& ends) {
		const clap_process_status s = hosted->process(kBlock, events, left, right, &ends, transport);
		advance(transport);
		return s == CLAP_PROCESS_SLEEP  ? plugin::Status::Sleep
		       : s == CLAP_PROCESS_TAIL ? plugin::Status::Tail
		                                : plugin::Status::Continue;
	}

	static constexpr clap_plugin_descriptor_t kDescriptor{.clap_version = CLAP_VERSION,
	                                                      .id = "spec.float.builtin",
	                                                      .name = "Float",
	                                                      .vendor = "spec",
	                                                      .url = "",
	                                                      .manual_url = "",
	                                                      .support_url = "",
	                                                      .version = "1",
	                                                      .description = "",
	                                                      .features = nullptr};
	QueueRunner runner;
	NoFiles files;
	Heap memory;
	res::ResourceProvider provider{runner, files, memory};
	Recording recording{provider};
	spec_clap::TestClapHost host;
	std::optional<plugin::clap::Hosted> hosted;
	plugin::Transport transport{};
};

[[nodiscard]] plugin::Event note_on(plugin::NoteId id, int16_t key) {
	return {.offset = 0, .body = plugin::NoteOn{.note_id = id, .key = key}};
}

/// A warp layer, osc 1 @p shape on @p path (osc 2's level stays 0).
[[nodiscard]] BothState warp_on(std::string_view path, warp::Shape shape = warp::Shape::WAVETABLE) {
	BothState s;
	sfp::WarpSound sound;
	sound.osc[0].shape = shape;
	s.layers[0].engine = sound;
	s.layers[0].wavetables[0].set(path);
	return s;
}

[[nodiscard]] bool finite(const std::vector<float>& x) {
	for (const float v : x) {
		if (!std::isfinite(v)) {
			return false;
		}
	}
	return true;
}

/// Three blocks of a note before the builds run, and three after.
struct Heard {
	float before = 0.f;  ///< Peak before.
	bool queued = false; ///< Whether a build was waiting.
	bool finite = false; ///< Whether every sample after is finite.
	float after = 0.f;   ///< Peak after.
};

[[nodiscard]] Heard play(DawRig& rig) {
	Script s;
	s[0] = {note_on(1, 60)};
	Heard h;
	const Run before = run(rig, s, 3);
	h.before = peak(before.left, 0, before.left.size());
	h.queued = !rig.runner.jobs.empty();
	rig.runner.run_all();
	const Run after = run(rig, {}, 3);
	h.finite = finite(after.left);
	h.after = peak(after.left, 0, after.left.size());
	return h;
}

} // namespace

// clang-format off
describe float_builtin("the float instrument on the built-in wavetables, through a DAW's plugin", ${
	it("plays warp osc 1 on builtin:harmonic-scan once its build has run", _ {
		DawRig rig{warp_on("builtin:harmonic-scan")};
		expect(rig.recording.paths).to_equal(std::vector<std::string>{"builtin:harmonic-scan@44100"});
		const Heard h = play(rig);
		expect(h.before).to_equal(0.f);
		expect(h.queued).to_equal(true);
		expect(h.finite).to_equal(true);
		expect(h.after).to_be_greater_than(0.01f);
	});

	it("plays WAVETABLE_2D on a built-in as a rotating table", _ {
		DawRig rig{warp_on("builtin:sine-saw", warp::Shape::WAVETABLE_2D)};
		const Heard h = play(rig);
		expect(h.before).to_equal(0.f);
		expect(h.queued).to_equal(true);
		expect(h.finite).to_equal(true);
		expect(h.after).to_be_greater_than(0.01f);
	});

	it("plays a Wavetable FM operator on builtin:vowels at its read rate", _ {
		BothState s;
		sfp::WfmSound sound;
		sound.ops[0].shape = sfp::WfmShape::Wavetable; // op 1 the only one heard (the others' outputs are 0)
		s.layers[0].engine = sound;
		s.layers[0].wavetables[0].set("builtin:vowels");
		DawRig rig{s};
		// the default grid has cells on: the voice renders at 2x, so Vowels is built for 88.2 kHz
		expect(rig.recording.paths).to_equal(std::vector<std::string>{"builtin:vowels@88200"});
		const Heard h = play(rig);
		expect(h.before).to_equal(0.f);
		expect(h.queued).to_equal(true);
		expect(h.finite).to_equal(true);
		expect(h.after).to_be_greater_than(0.01f);
	});

	it("gives a new layer's built-ins without any paths set", _ {
		BothState s;
		sfp::WarpSound sound;
		sound.osc[0].shape = warp::Shape::WAVETABLE; // the new layer's builtin:sine-saw
		s.layers[0].engine = sound;
		DawRig rig{s};
		expect(rig.recording.paths).to_equal(std::vector<std::string>{"builtin:sine-saw@44100"});
		const Heard h = play(rig);
		expect(h.before).to_equal(0.f);
		expect(h.queued).to_equal(true);
		expect(h.finite).to_equal(true);
		expect(h.after).to_be_greater_than(0.01f);
	});
});
// clang-format on

CPPSPEC_SPEC(float_builtin)
