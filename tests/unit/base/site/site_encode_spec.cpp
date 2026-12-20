// deluge.base.site: argument types, their wire encoding and the host-form site record.
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"
#include <cppspec.hpp>

import std;
import deluge.base.site;

using namespace deluge::site;

namespace {
enum class Colour : std::uint16_t { Red = 3 };
struct Voice {
	std::uint8_t id;
};
std::uint8_t log_value(const Voice& v) {
	return v.id;
}

using Bytes = std::vector<std::uint8_t>;

template <class T>
Bytes encoded(const T& v) {
	Body<80> body;
	body.put(v);
	return {body.view().begin(), body.view().end()};
}

constexpr fixed_string kStorage{"storage"};
constexpr fixed_string kFormat{"n={}"};
} // namespace

// clang-format off
describe site_encode("deluge.base.site argument encoding", ${
	it("names each argument's type", _ {
		static_assert(arg_type_of<std::uint32_t>() == ArgType::U32);
		static_assert(arg_type_of<std::int8_t>() == ArgType::I8);
		static_assert(arg_type_of<bool>() == ArgType::Bool);
		static_assert(arg_type_of<double>() == ArgType::F64);
		static_assert(arg_type_of<Colour>() == ArgType::U16);
		static_assert(arg_type_of<const char*>() == ArgType::Str);
		static_assert(arg_type_of<std::string_view>() == ArgType::Str);
		static_assert(arg_type_of<Voice>() == ArgType::U8);
		static_assert(arg_type_of<const int*>() == (sizeof(void*) == 4 ? ArgType::U32 : ArgType::U64));
		static_assert(max_encoded_size<std::string_view>() == 65);
		expect(true).to_be_true();
	});

	it("encodes little-endian at the exact width", _ {
		expect(encoded(std::uint32_t{0x01020304})).to_equal(Bytes{4, 3, 2, 1});
		expect(encoded(std::int16_t{-2})).to_equal(Bytes{0xfe, 0xff});
		expect(encoded(true)).to_equal(Bytes{1});
		expect(encoded(Colour::Red)).to_equal(Bytes{3, 0});
		expect(encoded(Voice{9})).to_equal(Bytes{9});
	});

	it("length-prefixes strings and cuts them at 64 bytes on a UTF-8 boundary", _ {
		expect(encoded(std::string_view{"ok"})).to_equal(Bytes{2, 'o', 'k'});
		const std::string long_text = std::string(63, 'a') + "\xc3\xa9"; // é, two bytes, straddling byte 64
		expect(encoded(std::string_view{long_text}).front()).to_equal(std::uint8_t{63});
		expect(encoded(static_cast<const char*>(nullptr))).to_equal(Bytes{6, '(', 'n', 'u', 'l', 'l', ')'});
	});

	it("cuts a capped text at its own cap and counts only that against the frame", _ {
		static_assert(arg_type_of<Capped<8>>() == ArgType::Str);
		static_assert(max_encoded_size<Capped<8>>() == 9);
		static_assert(max_encoded_size<Capped<64>>() == 65);
		expect(encoded(capped<4>("abcdefgh"))).to_equal(Bytes{4, 'a', 'b', 'c', 'd'});
		expect(encoded(capped<8>(std::string_view{"ok"}))).to_equal(Bytes{2, 'o', 'k'});
		expect(encoded(capped<8>(static_cast<const char*>(nullptr)))).to_equal(Bytes{6, '(', 'n', 'u', 'l', 'l', ')'});
		// "é" is two bytes: a cap of 2 after "a" keeps "a" whole and drops the half character.
		expect(encoded(capped<2>("a\xc3\xa9"))).to_equal(Bytes{1, 'a'});
	});

	it("writes LEB128", _ {
		Body<16> body;
		body.put_leb(300);
		to_equal_bytes(expect(body.view()), Bytes{0xac, 0x02});
	});

	it("gives each record the site's channel, level and signature", _ {
		const Record& r = record_v<kStorage, kFormat, Kind::Log, Level::Warn, std::uint32_t>;
		expect(std::string_view{r.channel, r.channel_len}).to_equal("storage");
		expect(std::string_view{r.format, r.format_len}).to_equal("n={}");
		expect(r.level).to_equal(std::uint8_t{3});
		expect(r.arg_count).to_equal(std::uint8_t{1});
		expect(r.arg_types[0]).to_equal(std::uint8_t{3});
		expect(site_id<kStorage, kFormat, Kind::Log, Level::Warn, std::uint32_t>())
		    .to_equal(reinterpret_cast<std::uintptr_t>(&r));
	});
});
// clang-format on

DELUGE_SPEC(site_encode_spec, site_encode)
