/// @file
/// @brief Settings that live in `FlashStorage` and what reads them: flash byte 60's shortcut layout, the pad colours
///        and the default-range draws.

#include "definitions_cxx.hpp"
#include "gui/colour/pad_colour.h"
#include "libdeluge/flash.h"
#include "libdeluge/usb.h"
#include "project/device_settings.h"
#include "storage/flash_storage.h"
#include "support/host_flash.h"
#include "support/printers/color_printer.h"
#include "util/functions.h"
#include "util/synth_noise.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <string>
#include <utility>

#include "support/shortcut_layout.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;

using deluge::ui::gfx::Color;

namespace menu = deluge::ui::scenes::menu;
namespace spec = deluge::ui::scenes::spec;

namespace {
/// @brief Flash byte 60, put back however the example ends.
struct ShortcutsByteGuard {
	uint8_t saved = FlashStorage::shortcutsVersion;
	ShortcutsByteGuard() = default;
	~ShortcutsByteGuard() { FlashStorage::shortcutsVersion = saved; }
	ShortcutsByteGuard(const ShortcutsByteGuard&) = delete;
	ShortcutsByteGuard& operator=(const ShortcutsByteGuard&) = delete;
};

/// @brief Flash byte 36, put back however the example ends.
struct PlayCursorGuard {
	uint8_t saved = FlashStorage::flashCursor;
	PlayCursorGuard() = default;
	~PlayCursorGuard() { FlashStorage::flashCursor = saved; }
	PlayCursorGuard(const PlayCursorGuard&) = delete;
	PlayCursorGuard& operator=(const PlayCursorGuard&) = delete;
};

/// @brief A play-cursor form as the settings store it.
constexpr uint8_t stored(deluge::project::FlashCursor cursor) {
	return static_cast<uint8_t>(std::to_underlying(cursor));
}

/// @brief The six pad colours and the three default ranges, put back however the example ends.
struct SettingsGuard {
	uint8_t colours[FlashStorage::NUM_PAD_COLOUR_SLOTS];
	FlashStorage::DefaultRange ranges[FlashStorage::NUM_DEFAULT_RANGE_SLOTS];
	SettingsGuard() {
		std::copy(std::begin(FlashStorage::padColours), std::end(FlashStorage::padColours), std::begin(colours));
		std::copy(std::begin(FlashStorage::defaultRanges), std::end(FlashStorage::defaultRanges), std::begin(ranges));
	}
	~SettingsGuard() {
		std::copy(std::begin(colours), std::end(colours), std::begin(FlashStorage::padColours));
		std::copy(std::begin(ranges), std::end(ranges), std::begin(FlashStorage::defaultRanges));
	}
	SettingsGuard(const SettingsGuard&) = delete;
	SettingsGuard& operator=(const SettingsGuard&) = delete;
};

/// @brief Save the settings, put @p value in flash byte @p at, and read the settings back, as a boot reads a sector
///        another firmware wrote.
void read_settings_with_byte(uint32_t at, uint8_t value) {
	FlashStorage::writeSettings();
	uint8_t sector[256];
	deluge_flash_read(0, sector, sizeof(sector));
	sector[at] = value;
	deluge_flash_erase(0);
	deluge_flash_program(0, sector, sizeof(sector));
	FlashStorage::readSettings();
}

/// @brief The settings at bytes 167, 198 and 255, put back however the example ends.
struct MainBytesGuard {
	SampleRepeatMode slice_mode = FlashStorage::defaultSliceMode;
	bool usb_audio = FlashStorage::usbAudioEnabled;
	DelugeUsbRole usb_role = FlashStorage::usbRole;
	MainBytesGuard() = default;
	~MainBytesGuard() {
		FlashStorage::defaultSliceMode = slice_mode;
		FlashStorage::usbAudioEnabled = usb_audio;
		FlashStorage::usbRole = usb_role;
	}
	MainBytesGuard(const MainBytesGuard&) = delete;
	MainBytesGuard& operator=(const MainBytesGuard&) = delete;
};

using Sector = std::array<uint8_t, 256>;

/// @brief The settings sector as the last write left it.
Sector saved_sector() {
	Sector sector{};
	deluge_flash_read(0, sector.data(), sector.size());
	return sector;
}

/// @brief Put @p sector in flash and read the settings from it, as a boot does.
void boot_from(const Sector& sector) {
	deluge_flash_erase(0);
	deluge_flash_program(0, sector.data(), sector.size());
	FlashStorage::readSettings();
}

/// @brief The bytes where @p a and @p b differ, as "at:a/b" in hex; empty when they are the same.
std::string sector_differences(const Sector& a, const Sector& b) {
	std::string out;
	for (size_t i = 0; i < a.size(); i++) {
		if (a[i] != b[i]) {
			out += std::format("{}:{:02x}/{:02x} ", i, a[i], b[i]);
		}
	}
	return out;
}

/// @brief A sector main 2516a216c's writeSettings would write for these settings: next's own sector with main's
///        bytes where the two differ -- 167 main's fifth slice mode (4), 198 USB audio mode multitrack (2), 201-204
///        the gold and black acceleration caps (2.57x, 1.20x in hundredths, little endian), and nothing at 255.
///        Gold's low byte, 1, is a USB role next knows, so a role read from 201 would show.
Sector main_sector() {
	FlashStorage::writeSettings();
	Sector sector = saved_sector();
	sector[167] = 4;
	sector[198] = 2;
	sector[201] = 257 & 0xff;
	sector[202] = 257 >> 8;
	sector[203] = 120;
	sector[204] = 0;
	sector[255] = 0;
	return sector;
}
} // namespace

// clang-format off
describe flash_shortcuts_byte("the shortcut layout is flash byte 60", $ {
	it("selecting a layout writes the byte the settings write stores", _ {
		ShortcutsByteGuard guard;
		spec::set_shortcut_layout(deluge::project::ShortcutsVersion::V1);
		expect(static_cast<int32_t>(FlashStorage::shortcutsVersion)).to_equal(0);
		spec::set_shortcut_layout(deluge::project::ShortcutsVersion::V3);
		expect(static_cast<int32_t>(FlashStorage::shortcutsVersion)).to_equal(1);
	});

	it("reads the byte for the layout, any value but 0 as the current one, as main's switch does", _ {
		ShortcutsByteGuard guard;
		FlashStorage::shortcutsVersion = 0;
		expect(spec::shortcut_layout()).to_equal(deluge::project::ShortcutsVersion::V1);
		FlashStorage::shortcutsVersion = 1;
		expect(spec::shortcut_layout()).to_equal(deluge::project::ShortcutsVersion::V3);
		FlashStorage::shortcutsVersion = 7;
		expect(spec::shortcut_layout()).to_equal(deluge::project::ShortcutsVersion::V3);
	});
});

describe flash_play_cursor("the play-cursor form is flash byte 36, kept by the settings and not by the pad driver", $ {
	it("writes the form the setting holds to byte 36", _ {
		PlayCursorGuard guard;
		deluge::ui::scenes::spec::ErasedFlash flash;
		FlashStorage::flashCursor = stored(deluge::project::FlashCursor::OFF);
		FlashStorage::writeSettings();
		expect(static_cast<int32_t>(saved_sector()[36])).to_equal(static_cast<int32_t>(stored(deluge::project::FlashCursor::OFF)));
		FlashStorage::flashCursor = stored(deluge::project::FlashCursor::FAST);
		FlashStorage::writeSettings();
		expect(static_cast<int32_t>(saved_sector()[36])).to_equal(static_cast<int32_t>(stored(deluge::project::FlashCursor::FAST)));
	});

	it("reads byte 36 into the setting", _ {
		PlayCursorGuard guard;
		deluge::ui::scenes::spec::ErasedFlash flash;
		FlashStorage::flashCursor = stored(deluge::project::FlashCursor::SLOW);
		read_settings_with_byte(36, stored(deluge::project::FlashCursor::OFF));
		expect(static_cast<int32_t>(FlashStorage::flashCursor)).to_equal(static_cast<int32_t>(stored(deluge::project::FlashCursor::OFF)));
		read_settings_with_byte(36, stored(deluge::project::FlashCursor::FAST));
		expect(static_cast<int32_t>(FlashStorage::flashCursor)).to_equal(static_cast<int32_t>(stored(deluge::project::FlashCursor::FAST)));
	});
});

describe flash_pad_colours("a pad-colour setting paints main's colour for its value", $ {
	it("paints each of the nine values as main's Colour::getRGB does", _ {
		SettingsGuard guard;
		namespace c = deluge::ui::gfx::colors;
		const Color want[deluge::gui::kNumPadColours] = {c::red,  c::enabled, c::blue,  c::yellow_orange, c::cyan,
		                                               c::magenta, c::amber, c::white, c::pink};
		for (uint8_t v = 0; v < deluge::gui::kNumPadColours; v++) {
			FlashStorage::padColours[FlashStorage::PAD_COLOUR_ACTIVE] = v;
			expect(deluge::gui::padColourRGB(FlashStorage::PAD_COLOUR_ACTIVE)).to_equal(want[v]);
		}
	});

	it("reads the slot it is asked for", _ {
		SettingsGuard guard;
		FlashStorage::padColours[FlashStorage::PAD_COLOUR_ACTIVE] = deluge::gui::RED;
		FlashStorage::padColours[FlashStorage::PAD_COLOUR_MUTED] = deluge::gui::BLUE;
		expect(deluge::gui::padColourRGB(FlashStorage::PAD_COLOUR_MUTED)).to_equal(deluge::ui::gfx::colors::blue);
	});

	it("reads a stored colour past the nine as the slot's default, which has a colour to paint", _ {
		SettingsGuard guard;
		deluge::ui::scenes::spec::ErasedFlash flash;
		FlashStorage::padColours[FlashStorage::PAD_COLOUR_ACTIVE] = deluge::gui::PINK;
		read_settings_with_byte(74, deluge::gui::kNumPadColours); // byte 74 is the active colour
		expect(static_cast<int32_t>(FlashStorage::padColours[FlashStorage::PAD_COLOUR_ACTIVE]))
		    .to_equal(static_cast<int32_t>(deluge::gui::GREEN));
	});
});

describe flash_default_draws("a new song's tempo, swing and key are drawn from the default ranges as main draws them", $ {
	it("draws the lower bound when the bounds are equal, and takes no random number", _ {
		SettingsGuard guard;
		FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_TEMPO] = {133, 133};
		deluge_seed_noise(1234);
		const int32_t next = random(1000);
		deluge_seed_noise(1234);
		expect(FlashStorage::drawDefaultRange(FlashStorage::DEFAULT_RANGE_TEMPO)).to_equal(133);
		expect(random(1000)).to_equal(next);
	});

	it("draws lower + random(upper - lower) for tempo and swing", _ {
		SettingsGuard guard;
		for (const FlashStorage::DefaultRangeSlot slot :
		     {FlashStorage::DEFAULT_RANGE_TEMPO, FlashStorage::DEFAULT_RANGE_SWING_AMOUNT}) {
			FlashStorage::defaultRanges[slot] = {40, 42};
			for (uint32_t seed = 1; seed <= 16; seed++) {
				deluge_seed_noise(seed);
				const int32_t want = 40 + random(2);
				deluge_seed_noise(seed);
				expect(FlashStorage::drawDefaultRange(slot)).to_equal(want);
			}
		}
	});

	it("draws the key across the octave's wrap and leaves the result unreduced, as main does", _ {
		SettingsGuard guard;
		FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_KEY] = {10, 2};
		for (uint32_t seed = 1; seed <= 16; seed++) {
			deluge_seed_noise(seed);
			const int32_t want = 10 + random(4);
			deluge_seed_noise(seed);
			expect(FlashStorage::drawDefaultRange(FlashStorage::DEFAULT_RANGE_KEY)).to_equal(want);
		}
	});

	it("reads a key bound past the octave as stored and draws it unreduced, as main's readSettings keeps it", _ {
		SettingsGuard guard;
		deluge::ui::scenes::spec::ErasedFlash flash;
		FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_TEMPO] = {120, 120}; // byte 53 nonzero: the ranges read
		FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_KEY] = {0, 200};
		read_settings_with_byte(57, 200); // byte 57 is the key's lower bound
		expect(static_cast<int32_t>(FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_KEY].lower)).to_equal(200);
		expect(FlashStorage::drawDefaultRange(FlashStorage::DEFAULT_RANGE_KEY)).to_equal(200);
	});
});

describe flash_main_layout("the settings sector means what main's does (main #5391, #5309, #5307)", $ {
	it("loads a sector main wrote and saves it back byte-identical when nothing changed", _ {
		MainBytesGuard guard;
		deluge::ui::scenes::spec::ErasedFlash flash;
		const Sector main = main_sector();
		boot_from(main);
		expect(FlashStorage::defaultSliceMode).to_equal(SampleRepeatMode::Stretch);
		expect(FlashStorage::usbAudioEnabled).to_equal(true);
		expect(static_cast<int32_t>(FlashStorage::usbRole)).to_equal(static_cast<int32_t>(DELUGE_USB_ROLE_AUTO));
		FlashStorage::writeSettings();
		expect(sector_differences(main, saved_sector())).to_equal(std::string{});
	});

	it("writes a changed slice mode or USB audio setting over main's value", _ {
		MainBytesGuard guard;
		deluge::ui::scenes::spec::ErasedFlash flash;
		boot_from(main_sector());
		FlashStorage::defaultSliceMode = SampleRepeatMode::Loop;
		FlashStorage::usbAudioEnabled = false;
		FlashStorage::writeSettings();
		const Sector saved = saved_sector();
		expect(static_cast<int32_t>(saved[167])).to_equal(static_cast<int32_t>(SampleRepeatMode::Loop));
		expect(static_cast<int32_t>(saved[198])).to_equal(1);
	});

	it("keeps next's USB role at byte 255, out of main's bytes", _ {
		MainBytesGuard guard;
		deluge::ui::scenes::spec::ErasedFlash flash;
		FlashStorage::usbRole = DELUGE_USB_ROLE_DEVICES;
		FlashStorage::writeSettings();
		Sector sector = saved_sector();
		expect(static_cast<int32_t>(sector[255])).to_equal(static_cast<int32_t>(DELUGE_USB_ROLE_DEVICES));
		sector[255] = DELUGE_USB_ROLE_COMPUTER;
		boot_from(sector);
		expect(static_cast<int32_t>(FlashStorage::usbRole)).to_equal(static_cast<int32_t>(DELUGE_USB_ROLE_COMPUTER));
	});

	it("reads a sector saved before these bytes (198 on zero) as every default, and writes main's default caps", _ {
		MainBytesGuard guard;
		deluge::ui::scenes::spec::ErasedFlash flash;
		FlashStorage::usbAudioEnabled = false;
		FlashStorage::usbRole = DELUGE_USB_ROLE_DEVICES;
		FlashStorage::writeSettings();
		Sector sector = saved_sector();
		std::fill(sector.begin() + 198, sector.end(), 0);
		boot_from(sector);
		expect(FlashStorage::usbAudioEnabled).to_equal(true);
		expect(static_cast<int32_t>(FlashStorage::usbRole)).to_equal(static_cast<int32_t>(DELUGE_USB_ROLE_AUTO));
		FlashStorage::writeSettings();
		const Sector saved = saved_sector();
		expect(saved[201] | (saved[202] << 8)).to_equal(200); // main's kDefaultGoldEncoderMultiplier: gold's 2.00x
		expect(saved[203] | (saved[204] << 8)).to_equal(500); // main's kDefaultBlackEncoderMultiplier: the menu's 5.00x
	});
});
// clang-format on

DELUGE_SPEC(flash_settings_spec, flash_shortcuts_byte, flash_play_cursor, flash_pad_colours, flash_default_draws,
            flash_main_layout)
