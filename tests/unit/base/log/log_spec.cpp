// deluge.base.log on the host sink: captures, runtime levels and the unexpected-error count.
#include "deluge_base_events.h"
#include "libdeluge/trace.h"
#include "support/spec_main.h"
#include <cppspec.hpp>

import std;
import deluge.base.log;
import deluge.base.site;

using namespace deluge;
using namespace deluge::log::literals;

namespace {
using spec_storage = log::Channel<"spec_storage", log::Level::Trace>;
using spec_quiet = log::Channel<"spec_quiet", log::Level::Warn>;

/// A record with its location, as a Rust site's carries one.
constexpr std::array<std::uint8_t, 0> kNoArgs{};
const DelugeEventsSite kLocatedSite{
    .kind = DELUGE_EVENTS_KIND_LOG,
    .level = DELUGE_EVENTS_ERROR,
    .arg_count = 0,
    .reserved = 0,
    .arg_types = kNoArgs.data(),
    .channel = "spec_storage",
    .channel_len = 12,
    .format = "located",
    .format_len = 7,
    .file = "src/lib.rs",
    .file_len = 10,
    .line = 42,
};

/// The payload of the first inline record frame in @p bytes, an event file's frames.
std::vector<std::uint8_t> first_record_payload(const std::vector<std::uint8_t>& bytes) {
	for (std::size_t at = 0; at + 2 < bytes.size(); at += 1 + bytes[at]) {
		// [len][site][Δt][payload]: the reserved sites and a first frame's Δt are one byte each.
		if (bytes[at + 1] == DELUGE_EVENTS_SITE_RECORD) {
			return {bytes.begin() + static_cast<std::ptrdiff_t>(at) + 3,
			        bytes.begin() + static_cast<std::ptrdiff_t>(at) + 1 + bytes[at]};
		}
	}
	return {};
}
} // namespace

// clang-format off
describe log_core("deluge.base.log", ${
	it("captures a record with its channel, level, text and named fields", _ {
		const log::Capture logs;
		spec_storage::info("loaded {count} samples in {:ms}"_f, std::uint32_t{5}, std::uint64_t{12});
		expect(logs.records().size()).to_equal(1U);
		if (logs.records().empty()) {
			return;
		}
		const log::Record& r = logs.records().front();
		expect(r.channel()).to_equal("spec_storage");
		expect(r.level()).to_equal(log::Level::Info);
		expect(r.text()).to_equal("loaded 5 samples in 12 ms");
		expect(std::get<std::uint64_t>(*r.field("count"))).to_equal(5U);
		expect(std::get<std::uint64_t>(*r.field("1"))).to_equal(12U);
		expect(r.field("missing").has_value()).to_be_false();
	});

	it("carries strings, signed values and the JSON view", _ {
		const log::Capture logs;
		spec_storage::warn("{name} moved by {delta}"_f, "kick.wav", std::int16_t{-3});
		expect(logs.records().size()).to_equal(1U);
		if (logs.records().empty()) {
			return;
		}
		const log::Record& r = logs.records().front();
		expect(r.text()).to_equal("kick.wav moved by -3");
		expect(std::get<std::string>(*r.field("name"))).to_equal("kick.wav");
		expect(r.json()).to_equal(
		    R"({"channel":"spec_storage","level":"warn","text":"kick.wav moved by -3","fields":{"name":"kick.wav","delta":-3}})");
	});

	it("names an event in its JSON by its format's first word", _ {
		const log::Capture logs;
		spec_storage::info("SPEC-EVENT n={n}"_f, std::uint32_t{3});
		expect(logs.records().size()).to_equal(1U);
		if (logs.records().empty()) {
			return;
		}
		expect(logs.records().front().json())
		    .to_equal(R"({"channel":"spec_storage","level":"info","event":"SPEC-EVENT","text":"SPEC-EVENT n=3",)"
		              R"("fields":{"n":3}})");
	});

	it("drops a call below the channel's runtime level", _ {
		const log::Capture logs;
		spec_quiet::info("not shown"_f);
		spec_quiet::warn("shown"_f);
		expect(logs.text()).to_equal("shown");
	});

	it("takes levels from DELUGE_LOG text, above the channel's floor", _ {
		const log::Capture logs;
		log::set_level_from("spec_quiet=error");
		spec_quiet::warn("hidden"_f);
		log::set_level_from("spec_quiet=warn");
		spec_quiet::warn("shown again"_f);
		expect(logs.text()).to_equal("shown again");
	});

	it("prints to stderr, outside a capture, only what reaches the channel's level", _ {
		log::set_level_from("spec_storage=warn");
		std::ostringstream err;
		std::streambuf* const previous = std::cerr.rdbuf(err.rdbuf());
		spec_storage::debug("quiet"_f);
		spec_storage::warn("loud"_f);
		std::cerr.rdbuf(previous);
		log::set_level_from("spec_storage=trace");
		expect(err.str()).to_equal("[warn spec_storage] loud\n");
	});

	it("takes a level by the channel name's hash, as a device's level command names it", _ {
		const log::Capture logs;
		deluge_trace_set_level(deluge::site::channel_hash("spec_quiet"), 4);
		spec_quiet::warn("hidden"_f);
		spec_quiet::error("shown"_f);
		deluge_trace_set_level(deluge::site::channel_hash("spec_quiet"), 3);
		spec_quiet::warn("shown again"_f);
		expect(logs.text()).to_equal("shown\nshown again");
	});

	it("puts a channel another library declares under the same rules", _ {
		static std::atomic<std::uint8_t> level{DELUGE_EVENTS_DEBUG};
		constexpr std::string_view kName = "spec_foreign";
		deluge_log_register_channel(kName.data(), kName.size(), &level);
		log::set_level_from("spec_foreign=error");
		expect(level.load()).to_equal(std::uint8_t{DELUGE_EVENTS_ERROR});
		deluge_trace_set_level(deluge::site::channel_hash("spec_foreign"), DELUGE_EVENTS_TRACE);
		expect(level.load()).to_equal(std::uint8_t{DELUGE_EVENTS_TRACE});
	});

	it("sends records to the innermost capture only", _ {
		const log::Capture outer;
		{
			const log::Capture inner;
			spec_storage::debug("inner"_f);
			expect(inner.records().size()).to_equal(1U);
		}
		spec_storage::debug("outer"_f);
		expect(outer.text()).to_equal("outer");
	});

	it("counts no error a capture took as unexpected", _ {
		const std::size_t before = log::unexpected_errors();
		{
			const log::Capture logs;
			spec_storage::error("expected here"_f);
		}
		expect(log::unexpected_errors()).to_equal(before);
	});

	it("writes a record's location after its format in the event file", _ {
		const auto path = std::filesystem::temp_directory_path()
		                  / std::format("log_spec_{}.events", std::chrono::steady_clock::now().time_since_epoch().count());
		{
			const log::Capture logs;
			log::write_events_to(path);
			std::array<std::uint8_t, 10> body{};
			std::size_t n = 0;
			for (auto id = reinterpret_cast<std::uintptr_t>(&kLocatedSite);; id >>= 7) {
				body[n++] = static_cast<std::uint8_t>((id & 0x7fU) | (id > 0x7f ? 0x80U : 0U));
				if (id <= 0x7f) {
					break;
				}
			}
			deluge_trace_emit(body.data(), n);
			log::write_events_to({});
		}
		std::ifstream in(path, std::ios::binary);
		const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(in), {}};
		in.close();
		std::filesystem::remove(path);
		const std::vector<std::uint8_t> payload = first_record_payload(bytes);
		const std::vector<std::uint8_t> tail{10, 0, 's', 'r', 'c', '/', 'l', 'i', 'b', '.', 'r', 's', 42, 0, 0, 0};
		expect(payload.size()).to_be_greater_than(tail.size());
		if (payload.size() <= tail.size()) {
			return;
		}
		expect(std::vector<std::uint8_t>(payload.end() - static_cast<std::ptrdiff_t>(tail.size()), payload.end()))
		    .to_equal(tail);
	});
});
// clang-format on

DELUGE_SPEC(log_spec, log_core)
