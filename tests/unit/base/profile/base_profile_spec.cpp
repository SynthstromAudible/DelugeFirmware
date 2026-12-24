// deluge.base.profile on the host sink: spans, counters and stats as records, gated by their channel's level.
#include "deluge_base_events.h"
#include "libdeluge/trace.h"
#include "support/spec_main.h"
#include <cppspec.hpp>

import std;
import deluge.base.profile;

using namespace deluge;
using namespace deluge::log::literals;

namespace {
using spec = profile::Channel<"spec_profile">;

/// Puts the spec channel at trace until it goes, then back at debug.
struct Traced {
	Traced() { log::set_level_from("spec_profile=trace"); }
	~Traced() { log::set_level_from("spec_profile=debug"); }
	Traced(const Traced&) = delete;
	Traced& operator=(const Traced&) = delete;
	Traced(Traced&&) = delete;
	Traced& operator=(Traced&&) = delete;
};
} // namespace

// clang-format off
describe profile_core("deluge.base.profile", ${
	it("records a span's begin, named by its arguments, and its end", _ {
		const Traced traced;
		const log::Capture logs;
		{
			const auto span = spec::span("block {n}"_f, std::uint8_t{3});
		}
		expect(logs.records().size()).to_equal(2U);
		if (logs.records().size() != 2) {
			return;
		}
		expect(logs.records()[0].kind()).to_equal(site::Kind::Span);
		expect(logs.records()[0].text()).to_equal("block 3");
		expect(logs.records()[0].json()).to_contain(R"("end":false)");
		expect(logs.records()[1].kind()).to_equal(site::Kind::Span);
		expect(logs.records()[1].text()).to_equal("");
		expect(logs.records()[1].json()).to_contain(R"("end":true)");
	});

	it("nests spans, each end after the ends of those it holds", _ {
		const Traced traced;
		const log::Capture logs;
		{
			const auto outer = spec::span("outer"_f);
			const auto inner = spec::span("inner"_f);
		}
		std::vector<std::string> texts;
		for (const log::Record& r : logs.records()) {
			texts.push_back(r.text());
		}
		expect(texts).to_equal(std::vector<std::string>{"outer", "inner", "", ""});
	});

	it("records a counter sample with its value", _ {
		const Traced traced;
		const log::Capture logs;
		spec::count("refill queue"_f, std::uint32_t{7});
		expect(logs.text()).to_equal("refill queue 7");
	});

	it("records nothing while the channel is at its default level, debug", _ {
		const log::Capture logs;
		{
			const auto span = spec::span("quiet"_f);
		}
		spec::count("quiet"_f, 1U);
		expect(logs.records().size()).to_equal(0U);
	});

	it("accumulates a stat and takes it with a reset", _ {
		profile::add<"spec_profile", "voice render">(10);
		profile::add<"spec_profile", "voice render">(30);
		DelugeStat got{};
		expect(deluge_stat_take(&profile::stat<"spec_profile", "voice render">(), &got)).to_equal(true);
		expect(got.count).to_equal(2U);
		expect(got.min).to_equal(10U);
		expect(got.max).to_equal(30U);
		expect(got.sum).to_equal(std::uint64_t{40});
		DelugeStat again{};
		expect(deluge_stat_take(&profile::stat<"spec_profile", "voice render">(), &again)).to_equal(true);
		expect(again.count).to_equal(0U);
	});

	it("reports a stat as a record only while its channel is at trace", _ {
		profile::add<"spec_profile", "note on">(5);
		{
			const log::Capture logs;
			deluge_stats_report_now();
			expect(logs.records().size()).to_equal(0U);
		}
		const Traced traced;
		const log::Capture logs;
		deluge_stats_report_now();
		expect(logs.text()).to_equal("note on count=1 min=5 max=5 mean=5");
	});

	it("reports a stat another library registers", _ {
		static constexpr std::array<std::uint8_t, 4> kTypes{DELUGE_EVENTS_U32, DELUGE_EVENTS_U32, DELUGE_EVENTS_U32,
		                                                    DELUGE_EVENTS_U64};
		static constexpr std::string_view kChannel = "spec_profile";
		static constexpr std::string_view kName = "foreign";
		static const DelugeEventsSite kSite{
		    .kind = DELUGE_EVENTS_KIND_STAT,
		    .level = DELUGE_EVENTS_TRACE,
		    .arg_count = kTypes.size(),
		    .reserved = 0,
		    .arg_types = kTypes.data(),
		    .channel = kChannel.data(),
		    .channel_len = kChannel.size(),
		    .format = kName.data(),
		    .format_len = kName.size(),
		    .file = nullptr,
		    .file_len = 0,
		    .line = 0,
		};
		static std::atomic<std::uint8_t> level{DELUGE_EVENTS_TRACE};
		static DelugeStat stat{
		    .site = reinterpret_cast<std::uintptr_t>(&kSite),
		    .level = &level,
		    .count = 1,
		    .min = 7,
		    .max = 7,
		    .reserved = 0,
		    .sum = 7,
		};
		deluge_stat_register(&stat);
		const log::Capture logs;
		deluge_stats_report_now();
		expect(logs.text()).to_equal("foreign count=1 min=7 max=7 mean=7");
	});

	it("writes an event file whose frames carry their records", _ {
		const auto path = std::filesystem::temp_directory_path()
		                  / std::format("base_profile_spec_{}.events", std::chrono::steady_clock::now().time_since_epoch().count());
		{
			const Traced traced;
			log::write_events_to(path);
			{
				const auto span = spec::span("file span"_f);
			}
			log::write_events_to({});
		}
		std::ifstream in(path, std::ios::binary);
		const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(in), {}};
		in.close();
		std::filesystem::remove(path);
		// Each frame's site id: [len][site LEB128][Δt LEB128][payload].
		std::vector<std::uint64_t> sites;
		for (std::size_t at = 0; at < bytes.size(); at += 1 + bytes[at]) {
			std::uint64_t site = 0;
			for (std::size_t i = at + 1, shift = 0; i < bytes.size(); ++i, shift += 7) {
				site |= std::uint64_t{bytes[i] & 0x7fU} << shift;
				if ((bytes[i] & 0x80U) == 0) {
					break;
				}
			}
			sites.push_back(site);
		}
		// A heartbeat, the span's record, its begin and its end.
		expect(sites.size()).to_equal(4U);
		if (sites.size() != 4) {
			return;
		}
		expect(sites[0]).to_equal(std::uint64_t{DELUGE_EVENTS_SITE_HEARTBEAT});
		expect(sites[1]).to_equal(std::uint64_t{DELUGE_EVENTS_SITE_RECORD});
		expect(sites[2]).to_equal(sites[3]);
		expect(sites[2]).to_be_greater_than(std::uint64_t{DELUGE_EVENTS_SITE_RECORD});
	});

	it("prints no span to stderr outside a capture", _ {
		const Traced traced;
		std::ostringstream err;
		std::streambuf* const previous = std::cerr.rdbuf(err.rdbuf());
		{
			const auto span = spec::span("not on stderr"_f);
		}
		std::cerr.rdbuf(previous);
		expect(err.str()).to_equal("");
	});
});
// clang-format on

DELUGE_SPEC(base_profile_spec, profile_core)
