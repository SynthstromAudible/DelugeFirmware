// deluge.base.site: the assembly that writes a device-form site record.
#include "support/spec_main.h"
#include <cppspec.hpp>

import std;
import deluge.base.site;

using namespace deluge::site;

namespace {
constexpr fixed_string kAudio{"audio"};
constexpr fixed_string kQuoted{"a\"b {}%"};
constexpr fixed_string kPlain{"ready"};
constexpr fixed_string kControl{"t\x01\xc3\xa9"};
} // namespace

// clang-format off
describe site_asm("deluge.base.site device records", ${
	it("writes the header, the types, the channel and the format, escaped for asm", _ {
		constexpr auto kAsm = device_record_asm<kAudio, kQuoted, Kind::Log, Level::Info, std::uint8_t>();
		expect(std::string{kAsm.view()}).to_equal(std::string{
		    ".Lsite_at%=:\n"
		    ".pushsection .deluge.sites,\"o\",%%progbits,.Lsite_at%=\n"
		    ".balign 4\n"
		    ".Lsite_rec%=:\n"
		    ".long .Lsite_at%=\n"
		    ".byte 1, 2, 1, 5\n"
		    ".short 7, 0\n"
		    ".byte 1\n"
		    ".ascii \"audio\"\n"
		    ".ascii \"a\\\"b {}%%\"\n"
		    ".popsection\n"
		    "movw %0, :lower16:.Lsite_rec%=\n"});
	});

	it("writes no type line for a site without arguments", _ {
		constexpr auto kAsm = device_record_asm<kAudio, kPlain, Kind::Log, Level::Warn>();
		expect(std::string{kAsm.view()}).to_contain(std::string{".byte 1, 3, 0, 5\n.short 5, 0\n.ascii \"audio\"\n"});
	});

	it("writes control and non-ASCII bytes as octal escapes", _ {
		constexpr auto kAsm = device_record_asm<kAudio, kControl, Kind::Log, Level::Debug>();
		expect(std::string{kAsm.view()}).to_contain(std::string{".ascii \"t\\001\\303\\251\"\n"});
	});
});
// clang-format on

DELUGE_SPEC(site_asm_spec, site_asm)
