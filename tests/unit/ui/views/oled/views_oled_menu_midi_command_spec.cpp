/// @file
/// @brief The menu's MIDI command page (`views::oled::menu_midi_command`): each case from a literal struct, never the
///        binding, and a press reported as `entered`.

#include "ui/views/oled/menu_midi.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/core/state.h"
#include "unit/ui/views/oled/support/fixtures.h"

#include "unit/ui/widgets/support/frames.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

using namespace deluge::ui;
using namespace deluge::ui::views::oled;
namespace uitest = deluge::ui::test;

namespace {

MenuMidiCommand assigned(std::string_view channel, std::optional<int32_t> channel_number, std::string_view kind,
                         int32_t number, std::string_view device = "ANY MIDI DEVICE") {
	return {.title = "PLAY",
	        .assigned = true,
	        .unassigned = "UNASSIGNED",
	        .device = device,
	        .channel = channel,
	        .channel_number = channel_number,
	        .kind = kind,
	        .number = number};
}

const std::array<std::pair<const char*, MenuMidiCommand>, 7> kCases{{
    {"unassigned", MenuMidiCommand{.title = "PLAY", .assigned = false, .unassigned = "UNASSIGNED"}},
    {"note", assigned("CHANNEL", 3, "Note", 60)},
    {"lower_zone", assigned("MPE LOWER ZONE", std::nullopt, "Note", 48)},
    {"upper_zone", assigned("MPE UPPER ZONE", std::nullopt, "Note", 72)},
    {"cc", assigned("CHANNEL", 1, "CC", 74)},
    {"pc", assigned("CHANNEL", 16, "PC", 5)},
    {"long_device", assigned("CHANNEL", 2, "Note", 36, "A VERY LONG USB MIDI DEVICE NAME")},
}};

} // namespace

// clang-format off
describe views_oled_menu_midi_command("ui::views::oled::menu_midi_command", $ {
	it("draws each case on both panels", _ {
		for (const auto& [name, m] : kCases) {
			uitest::Rig48 r48;
			widgets::core::ScrollText s48{};
			(void)menu_midi_command(r48.frame, m, s48);
			expect_golden(self, "ui/views/oled/menu_midi_command_" + std::string{name} + "_48.pbm", r48.pbm());
			uitest::Rig64 r64;
			widgets::core::ScrollText s64{};
			(void)menu_midi_command(r64.frame, m, s64);
			expect_golden(self, "ui/views/oled/menu_midi_command_" + std::string{name} + "_64.pbm", r64.pbm());
		}
	});

	it("arms the device row's side-scroll for a name too long for the panel, and not for one that fits", _ {
		uitest::Rig48 long_name;
		widgets::core::ScrollText s_long{};
		(void)menu_midi_command(long_name.frame, kCases[6].second, s_long);
		expect(long_name.gate.next_deadline().has_value()).to_be_true();

		uitest::Rig48 short_name;
		widgets::core::ScrollText s_short{};
		(void)menu_midi_command(short_name.frame, kCases[1].second, s_short);
		expect(short_name.gate.next_deadline().has_value()).to_be_false();
	});

	it("draws a different page for each band", _ {
		uitest::Rig48 note;
		uitest::Rig48 cc;
		widgets::core::ScrollText s{};
		(void)menu_midi_command(note.frame, kCases[1].second, s);
		(void)menu_midi_command(cc.frame, kCases[4].second, s);
		expect(note.pbm()).not_().to_equal(cc.pbm());
	});

	it("reports a press as entered and leaves the turn unclaimed", _ {
		uitest::Rig48 r;
		r.input.turn = 1;
		r.input.select_pressed = true;
		widgets::core::ScrollText s{};
		const widgets::core::Response resp = menu_midi_command(r.frame, kCases[1].second, s);
		expect(resp.entered).to_be_true();
		expect(r.ctx.claims.turn).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(views_oled_menu_midi_command_spec, views_oled_menu_midi_command)
