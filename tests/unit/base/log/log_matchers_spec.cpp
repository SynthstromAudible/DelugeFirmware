// The log record matchers (tests/support/matchers/log_matchers.h).
#include "support/matchers/log_matchers.h"
#include "support/spec_main.h"
#include <cppspec.hpp>

import std;
import deluge.base.log;

using namespace deluge;
using namespace deluge::log::literals;
using deluge::test::matchers::expect_record;

namespace {
using spec_audio = log::Channel<"spec_audio", log::Level::Trace>;
} // namespace

// clang-format off
describe log_matchers("log record matchers", ${
	it("finds a record by channel, level and format, and checks its fields", _ {
		const log::Capture logs;
		spec_audio::warn("voice pool full, stole {count}"_f, std::uint32_t{3});
		to_contain_record(expect(logs.records()),
		                  expect_record<spec_audio>(log::Level::Warn, "voice pool full, stole {count}"_f)
		                      .with_field("count", 3));
		to_contain_record(expect(logs.records()).not_(),
		                  expect_record<spec_audio>(log::Level::Warn, "voice pool full, stole {count}"_f)
		                      .with_field("count", 4));
		to_contain_record(expect(logs.records()).not_(),
		                  expect_record<spec_audio>(log::Level::Error, "voice pool full, stole {count}"_f));
		expect(logs.text()).to_contain("stole 3");
	});
});
// clang-format on

DELUGE_SPEC(log_matchers_spec, log_matchers)
