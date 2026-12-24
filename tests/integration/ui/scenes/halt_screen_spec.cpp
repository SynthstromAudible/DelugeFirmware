// The halt screen: what a contract violation or a Rust panic leaves on the OLED once the device has stopped.

#include "base/panic.h"
#include "deluge_base_events.h"
#include "hid/display/halt_screen.h"
#include "hid/display/oled.h"
#include "libdeluge/tier.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

using deluge::hid::display::halt_fault_kind;
using deluge::hid::display::halt_lines;
using deluge::hid::display::OLED;

constexpr std::array<std::uint8_t, 6> kBuildId{0xde, 0xad, 0xbe, 0xef, 0x01, 0x02};

/// Whether the OLED's main image has any pixel lit.
bool main_image_lit() {
	const auto& image = OLED::main.hackGetImageStore();
	return std::ranges::any_of(image,
	                           [](const auto& row) { return std::ranges::any_of(row, [](auto b) { return b; }); });
}

} // namespace

// clang-format off
describe halt_screen_spec_body("the halt screen", ${
	it("names the site in eight hex digits, the build by its id's first four bytes, and the tier", _ {
		const auto lines = halt_lines(0x1a2b, kBuildId, DELUGE_TIER_AUDIO);
		expect(std::string_view{lines[0].data()}).to_equal("Halted: site 00001a2b");
		expect(std::string_view{lines[1].data()}).to_equal("Build deadbeef");
		expect(std::string_view{lines[2].data()}).to_equal("Tier: audio");
		expect(std::string_view{lines[3].data()}).to_equal("Note both, reboot.");
	});

	it("names each tier in a word", _ {
		expect(std::string_view{halt_lines(1, kBuildId, DELUGE_TIER_INTERACTION)[2].data()}).to_equal("Tier: ui");
		expect(std::string_view{halt_lines(1, kBuildId, DELUGE_TIER_STORAGE)[2].data()}).to_equal("Tier: storage");
	});

	it("calls a Rust panic a panic, not a site id the ELF has no record for", _ {
		const auto lines = halt_lines(DELUGE_EVENTS_SITE_PANIC, kBuildId, DELUGE_TIER_INTERACTION);
		expect(std::string_view{lines[0].data()}).to_equal("Halted: Rust panic");
	});

	it("draws a Rust panic's pads as a panic and every other site's as a contract violation", _ {
		expect(halt_fault_kind(DELUGE_EVENTS_SITE_PANIC)).to_equal(DELUGE_CPU_FAULT_RUST_PANIC);
		expect(halt_fault_kind(0x5f0)).to_equal(DELUGE_CPU_FAULT_CONTRACT);
	});

	it("says so when the image has no build id", _ {
		expect(std::string_view{halt_lines(1, {}, DELUGE_TIER_AUDIO)[1].data()}).to_equal("Build unknown");
	});

	it("fits every line on the panel, the widest site included", _ {
		for (const auto& line : halt_lines(0xffff'ffff, kBuildId, DELUGE_TIER_STORAGE)) {
			expect(std::string_view{line.data()}.size()).not_().to_be_greater_than(std::size_t{21});
		}
	});

	it("draws onto a cleared screen and returns", _ {
		OLED oled;
		OLED::clearMainImage();
		expect(main_image_lit()).to_be_false();
		oled.showHalt(0x1a2b, kBuildId, DELUGE_TIER_AUDIO);
		expect(main_image_lit()).to_be_true();
		OLED::clearMainImage();
	});
});
// clang-format on

DELUGE_SPEC(halt_screen_spec, halt_screen_spec_body)
