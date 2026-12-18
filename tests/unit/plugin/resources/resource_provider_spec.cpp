// The shared resource provider: leases on paths, one build per (kind, path) run off the caller's thread, views
// published once built, built-ins and files, and memory returned when the last lease goes.

#include "dsp/float/wavetable/table.h"
#include "plugin/instrument.h"
#include "plugin/resources/resource_provider.h"
#include "plugin/resources/seams.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <new>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cppspec.hpp>

namespace {

namespace res = deluge::plugin::resources;
namespace wt = deluge::dsp::fp::wavetable;
using deluge::plugin::kNoResource;
using deluge::plugin::ResourceHandle;
using deluge::plugin::ResourceKind;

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

/// Files from a map.
struct MapFiles final : res::FileSource {
	std::map<std::string, Samples> files;
	std::function<void()> on_read; ///< Runs inside the build, as it reads: a release landing mid-build.
	[[nodiscard]] std::optional<Samples> read(std::string_view path) override {
		if (on_read) {
			on_read();
		}
		const auto found = files.find(std::string{path});
		if (found == files.end()) {
			return std::nullopt;
		}
		return found->second;
	}
};

/// Heap memory that counts what is live.
struct CountingMemory final : res::Memory {
	int live = 0;
	int allocations = 0;
	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align) override {
		++live;
		++allocations;
		return ::operator new(bytes, std::align_val_t{align});
	}
	void free(void* p, std::size_t align) override {
		--live;
		::operator delete(p, std::align_val_t{align});
	}
};

struct Rig {
	QueueRunner runner;
	MapFiles files;
	CountingMemory memory;
	res::ResourceProvider provider{runner, files, memory};
};

[[nodiscard]] const wt::View* view_of(const Rig& rig, ResourceHandle h) {
	return static_cast<const wt::View*>(rig.provider.view(h));
}

/// @p cycles cycles of 2048 samples: a sine whose second harmonic grows cycle by cycle.
[[nodiscard]] res::FileSource::Samples cycles_of(uint32_t cycles) {
	res::FileSource::Samples s;
	s.cycle_size = 2048;
	s.samples.resize(static_cast<std::size_t>(cycles) * 2048);
	for (uint32_t j = 0; j < cycles; ++j) {
		for (std::size_t n = 0; n < 2048; ++n) {
			const double x = 2.0 * std::numbers::pi * static_cast<double>(n) / 2048.0;
			s.samples[(j * 2048) + n] =
			    static_cast<float>((0.5 * std::sin(x)) + (0.1 * static_cast<double>(j) * std::sin(2.0 * x)));
		}
	}
	return s;
}

} // namespace

// clang-format off
describe resource_provider("the shared resource provider", ${
	it("serves a built-in once its build has run", _ {
		Rig rig;
		const ResourceHandle h = rig.provider.request(ResourceKind::FloatWavetable, "builtin:sine-saw@44100");
		expect(h).not_().to_equal(kNoResource);
		expect(view_of(rig, h)).to_be_null();
		rig.runner.run_all();
		const wt::View* v = view_of(rig, h);
		expect(v).not_().to_be_null();
		expect(v->frames).to_equal(uint32_t{16});
		expect(v->samples).not_().to_be_null();
	});

	it("builds a built-in once whatever the rate, for every lease on it", _ {
		Rig rig;
		const ResourceHandle a = rig.provider.request(ResourceKind::FloatWavetable, "builtin:harmonic-scan@44100");
		const ResourceHandle b = rig.provider.request(ResourceKind::FloatWavetable, "builtin:harmonic-scan@88200");
		expect(rig.runner.jobs.size()).to_equal(std::size_t{1});
		rig.runner.run_all();
		expect(view_of(rig, a)).not_().to_be_null();
		expect(view_of(rig, a)).to_equal(view_of(rig, b));
	});

	it("builds a shared path once and keeps it for the remaining lease", _ {
		Rig rig;
		rig.files.files["WT/A.wav"] = cycles_of(2);
		const ResourceHandle a = rig.provider.request(ResourceKind::FloatWavetable, "WT/A.wav");
		const ResourceHandle b = rig.provider.request(ResourceKind::FloatWavetable, "WT/A.wav");
		expect(a).not_().to_equal(b);
		expect(rig.runner.jobs.size()).to_equal(std::size_t{1});
		rig.runner.run_all();
		expect(view_of(rig, a)).to_equal(view_of(rig, b));
		rig.provider.release(a);
		expect(view_of(rig, b)).not_().to_be_null();
		expect(rig.memory.live).to_be_greater_than(0);
		rig.provider.release(b);
		expect(rig.memory.live).to_equal(0);
	});

	it("keeps one Vowels table per rate", _ {
		Rig rig;
		const ResourceHandle a = rig.provider.request(ResourceKind::FloatWavetable, "builtin:vowels@44100");
		const ResourceHandle b = rig.provider.request(ResourceKind::FloatWavetable, "builtin:vowels@88200");
		expect(rig.runner.jobs.size()).to_equal(std::size_t{2});
		rig.runner.run_all();
		expect(view_of(rig, a)).not_().to_be_null();
		expect(view_of(rig, b)).not_().to_be_null();
		expect(view_of(rig, a)).not_().to_equal(view_of(rig, b));
	});

	it("keeps a flat and a rotating build of one path apart", _ {
		Rig rig;
		rig.files.files["WT/A.wav"] = cycles_of(4);
		const ResourceHandle flat = rig.provider.request(ResourceKind::FloatWavetable, "WT/A.wav");
		const ResourceHandle rotating = rig.provider.request(ResourceKind::FloatWavetable2D, "WT/A.wav");
		expect(rig.runner.jobs.size()).to_equal(std::size_t{2});
		rig.runner.run_all();
		expect(view_of(rig, flat)->frames).to_equal(wt::frames_for(wt::Kind::PLAIN, 4));
		expect(view_of(rig, rotating)->frames).to_equal(wt::frames_for(wt::Kind::ROTATING, 4));
	});

	it("keeps a built built-in after its last lease, so the next request has it at once", _ {
		Rig rig;
		const ResourceHandle a = rig.provider.request(ResourceKind::FloatWavetable, "builtin:sine-saw@44100");
		rig.runner.run_all();
		const void* built = rig.provider.view(a);
		rig.provider.release(a); // a deactivate: every lease goes
		expect(rig.memory.live).to_be_greater_than(0);
		const ResourceHandle b = rig.provider.request(ResourceKind::FloatWavetable, "builtin:sine-saw@44100");
		expect(rig.runner.jobs.size()).to_equal(std::size_t{0});
		expect(rig.provider.view(b)).to_equal(built);
	});

	it("frees a table whose last lease goes while its build is running", _ {
		Rig rig;
		rig.files.files["WT/A.wav"] = cycles_of(2);
		const ResourceHandle h = rig.provider.request(ResourceKind::FloatWavetable, "WT/A.wav");
		rig.files.on_read = [&] { rig.provider.release(h); };
		rig.runner.run_all();
		expect(view_of(rig, h)).to_be_null();
		expect(rig.memory.live).to_equal(0);
		const ResourceHandle again = rig.provider.request(ResourceKind::FloatWavetable, "WT/A.wav");
		expect(rig.runner.jobs.size()).to_equal(std::size_t{1}); // the orphan is not shared
		rig.files.on_read = nullptr;
		rig.runner.run_all();
		expect(view_of(rig, again)).not_().to_be_null();
	});

	it("holds kMaxLeases leases at once, and refuses one more", _ {
		Rig rig;
		std::vector<ResourceHandle> held;
		for (std::size_t i = 0; i < res::ResourceProvider::kMaxLeases; ++i) {
			held.push_back(rig.provider.request(ResourceKind::FloatWavetable, "builtin:drawbars@44100"));
		}
		expect(res::ResourceProvider::kMaxLeases).to_be_greater_than(std::size_t{4095});
		expect(std::ranges::count(held, kNoResource)).to_equal(0);
		expect(rig.provider.request(ResourceKind::FloatWavetable, "builtin:drawbars@44100")).to_equal(kNoResource);
		rig.provider.release(held[7]);
		expect(rig.provider.request(ResourceKind::FloatWavetable, "builtin:drawbars@44100")).not_().to_equal(kNoResource);
	});

	it("frees a table whose last lease went while it built", _ {
		Rig rig;
		const ResourceHandle h = rig.provider.request(ResourceKind::FloatWavetable, "builtin:drawbars@44100");
		rig.provider.release(h);
		rig.runner.run_all();
		expect(view_of(rig, h)).to_be_null();
		expect(rig.memory.live).to_equal(0);
	});

	it("serves no view for an unknown built-in, a refused file or a missing file", _ {
		Rig rig;
		res::FileSource::Samples odd;
		odd.cycle_size = 3; // under the builder's 8-sample floor
		odd.samples.assign(6, 0.f);
		rig.files.files["WT/odd.wav"] = odd;
		const ResourceHandle unknown = rig.provider.request(ResourceKind::FloatWavetable, "builtin:nope@44100");
		const ResourceHandle refused = rig.provider.request(ResourceKind::FloatWavetable, "WT/odd.wav");
		const ResourceHandle missing = rig.provider.request(ResourceKind::FloatWavetable, "WT/missing.wav");
		rig.runner.run_all();
		expect(view_of(rig, unknown)).to_be_null();
		expect(view_of(rig, refused)).to_be_null();
		expect(view_of(rig, missing)).to_be_null();
		rig.provider.release(unknown);
		rig.provider.release(refused);
		rig.provider.release(missing);
		expect(rig.memory.live).to_equal(0);
	});

	it("builds a failed file again on the next request, while the old lease still holds it", _ {
		Rig rig;
		const ResourceHandle old = rig.provider.request(ResourceKind::FloatWavetable, "WT/late.wav");
		rig.runner.run_all();
		expect(view_of(rig, old)).to_be_null(); // not there yet
		rig.files.files["WT/late.wav"] = cycles_of(2);
		const ResourceHandle again = rig.provider.request(ResourceKind::FloatWavetable, "WT/late.wav");
		expect(rig.runner.jobs.size()).to_equal(std::size_t{1});
		rig.runner.run_all();
		expect(view_of(rig, again)).not_().to_be_null();
		rig.provider.release(old); // the failed entry goes; the new one stays
		expect(view_of(rig, again)).not_().to_be_null();
		const ResourceHandle third = rig.provider.request(ResourceKind::FloatWavetable, "WT/late.wav");
		expect(rig.runner.jobs.size()).to_equal(std::size_t{0}); // built: shared, not rebuilt
		expect(view_of(rig, third)).to_equal(view_of(rig, again));
	});

	it("never hands out a released handle again, and has no view for one it never gave", _ {
		Rig rig;
		const ResourceHandle a = rig.provider.request(ResourceKind::FloatWavetable, "builtin:sine-saw@44100");
		rig.provider.release(a);
		const ResourceHandle b = rig.provider.request(ResourceKind::FloatWavetable, "builtin:sine-saw@44100");
		expect(b).not_().to_equal(a);
		expect(rig.provider.view(kNoResource)).to_be_null();
		expect(rig.provider.view(b + 1000)).to_be_null();
		rig.provider.release(kNoResource); // ignored
		rig.provider.release(a);           // already released: ignored
		rig.runner.run_all();
		expect(view_of(rig, b)).not_().to_be_null();
	});

	it("returns every table's memory when it is destroyed", _ {
		QueueRunner runner;
		MapFiles files;
		CountingMemory memory;
		{
			res::ResourceProvider provider{runner, files, memory};
			std::ignore = provider.request(ResourceKind::FloatWavetable, "builtin:sine-saw@44100");
			runner.run_all();
			expect(memory.live).to_be_greater_than(0);
		}
		expect(memory.live).to_equal(0);
	});
});
// clang-format on

CPPSPEC_SPEC(resource_provider)
