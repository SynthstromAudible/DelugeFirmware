// deluge.base.log on the host sink: captures, runtime levels and the unexpected-error count.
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
});
// clang-format on

DELUGE_SPEC(log_spec, log_core)
