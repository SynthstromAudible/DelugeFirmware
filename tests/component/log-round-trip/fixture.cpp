// The round trip's fixture: one call per argument type, hint and named-field form, on one channel. compare.py
// finds each call's line by its `fixture::` prefix, so start each call on a line of its own; a wrapped call is found
// by its first line.
#include "fixture.h"

import std;
import deluge.base.log;

using namespace deluge::log::literals;
using fixture = deluge::log::Channel<"fixture", deluge::log::Level::Trace>;

void log_everything() {
	fixture::trace("u8 {}"_f, std::uint8_t{200});
	fixture::debug("u16 {:x}"_f, std::uint16_t{0xbeef});
	fixture::info("u32 {:X} {:b}"_f, std::uint32_t{0xdeadbeef}, std::uint32_t{5});
	fixture::info("u64 {}"_f, std::uint64_t{1} << 40);
	fixture::info("signed {} {} {} {}"_f, std::int8_t{-1}, std::int16_t{-300}, std::int32_t{-70000},
	              std::int64_t{-(std::int64_t{1} << 40)});
	fixture::warn("bool {} {}"_f, true, false);
	fixture::warn("float {} {}"_f, 1.5F, -0.25);
	fixture::warn("str {name}"_f, std::string_view{"voice"});
	fixture::info("time {:us} {:ms}"_f, std::uint32_t{1500}, std::uint32_t{20});
	fixture::info("named {count} of {total}"_f, std::uint16_t{3}, std::uint16_t{8});
	fixture::info("cut {}"_f,
	              std::string_view{"0123456789012345678901234567890123456789012345678901234567890123456789"});
	fixture::info("capped {phase} of {}"_f, deluge::site::capped<4>("steady"), std::uint8_t{2});
	fixture::info("quote \" percent % brace {{}}"_f);
}
