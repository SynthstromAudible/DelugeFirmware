// The desktop's seams: the worker thread runs jobs in order off the caller's thread, and the disk source reads a WAV
// by a path relative to its root.

#include "plugin/resources/host_seams.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <mutex>
#include <thread>
#include <vector>

#include <cppspec.hpp>

namespace {

namespace res = deluge::plugin::resources;
namespace fs = std::filesystem;

/// A 16-bit mono WAV of @p samples.
void write_wav(const fs::path& p, const std::vector<int16_t>& samples) {
	std::ofstream out{p, std::ios::binary};
	const auto put = [&](uint32_t v, int bytes) {
		for (int k = 0; k < bytes; ++k) {
			out.put(static_cast<char>((v >> (8 * k)) & 0xFF));
		}
	};
	const auto data = static_cast<uint32_t>(samples.size() * 2);
	out.write("RIFF", 4);
	put(36 + data, 4);
	out.write("WAVEfmt ", 8);
	put(16, 4);
	put(1, 2);
	put(1, 2);
	put(44100, 4);
	put(88200, 4);
	put(2, 2);
	put(16, 2);
	out.write("data", 4);
	put(data, 4);
	for (const int16_t s : samples) {
		put(static_cast<uint16_t>(s), 2);
	}
}

} // namespace

// clang-format off
describe host_seams("the desktop's resource seams", ${
	it("runs jobs in order on its own thread", _ {
		std::vector<int> order;
		std::mutex m;
		std::atomic<int> done{0};
		std::thread::id worker;
		{
			res::ThreadRunner runner;
			for (int i = 0; i < 5; ++i) {
				runner.run([&, i] {
					const std::scoped_lock lock{m};
					order.push_back(i);
					worker = std::this_thread::get_id();
					++done;
				});
			}
			for (int spins = 0; done.load() < 5 && spins < 2000; ++spins) {
				std::this_thread::sleep_for(std::chrono::milliseconds{1});
			}
		}
		expect(done.load()).to_equal(5);
		expect(order).to_equal(std::vector<int>{0, 1, 2, 3, 4});
		expect(worker).not_().to_equal(std::this_thread::get_id());
	});

	it("reads a WAV by a path relative to its root, and nothing for a missing one", _ {
		const fs::path root = fs::temp_directory_path() / "deluge_host_seams_spec";
		fs::create_directories(root / "WT");
		write_wav(root / "WT" / "a.wav", {16384, -16384, 0, 8192});
		res::DiskFiles files{root};
		const auto read = files.read("WT/a.wav");
		expect(read.has_value()).to_equal(true);
		expect(read->samples.size()).to_equal(std::size_t{4});
		expect(read->samples[0]).to_be_within(1e-6f).of(0.5f);
		expect(files.read("WT/missing.wav").has_value()).to_equal(false);
		expect(files.read((root / "WT" / "a.wav").string()).has_value()).to_equal(true); // absolute
		fs::remove_all(root);
	});

	it("makes a module's shared object once however often it is acquired, and frees it on the last release", _ {
		struct Counted {
			Counted() { ++made(); }
			~Counted() { ++gone(); }
			Counted(const Counted&) = delete;
			Counted& operator=(const Counted&) = delete;
			Counted(Counted&&) = delete;
			Counted& operator=(Counted&&) = delete;
			static int& made() { static int n = 0; return n; }
			static int& gone() { static int n = 0; return n; }
		};
		res::SharedOnce<Counted> shared;
		Counted* a = shared.acquire();
		Counted* b = shared.acquire(); // a wrapper and its host both init
		expect(a).to_equal(b);
		expect(Counted::made()).to_equal(1);
		int lasts = 0;
		shared.release([&] { ++lasts; });
		expect(Counted::gone()).to_equal(0); // the other user still has it
		expect(lasts).to_equal(0);
		shared.release([&] { ++lasts; });
		expect(Counted::gone()).to_equal(1);
		expect(lasts).to_equal(1);
		shared.release([&] { ++lasts; }); // an unmatched deinit: ignored
		expect(Counted::gone()).to_equal(1);
		expect(lasts).to_equal(1);
	});

	it("allocates aligned from the heap", _ {
		res::HeapMemory memory;
		void* p = memory.allocate(1000, 64);
		expect(p).not_().to_be_null();
		expect(reinterpret_cast<std::uintptr_t>(p) % 64).to_equal(std::uintptr_t{0}); // NOLINT
		memory.free(p, 64);
	});
});
// clang-format on

CPPSPEC_SPEC(host_seams)
