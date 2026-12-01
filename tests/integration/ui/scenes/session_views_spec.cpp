/// @file
/// @brief The session's widgets and views against legacy's own render of the same song: the rows layout, the grid
///        layout and the resting screen, each drawn from `SessionFacts` and compared with what `SessionView` draws.

#include "support/differential/differential.h"
#include "support/session_rig.h"
#include "unit/ui/widgets/support/frames.h"

#include "gui/ui/shell_host/shell_host.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/display/oled.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/views/grid/session_grid.h"
#include "ui/views/grid/session_rows.h"
#include "ui/views/oled/session_main.h"
#include "ui/widgets/grid/selection_pulse.h"

#include "cppspec.hpp"

#include <format>
#include <string>

#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ss = deluge::ui::test::session;
namespace vg = deluge::ui::views::grid;
namespace wg = deluge::ui::widgets::grid;
namespace bind = deluge::ui::scenes::bind;
using deluge::ui::shell::ButtonId;

namespace {

ss::Rig* g_rig = nullptr;
bool g_playing = false;

void enter_eight_clips() {
	g_rig->reseed(ss::SongKind::EightClips);
	if (g_playing) {
		ss::Rig::play();
	}
}

RGB rgb(bind::PadColour c) {
	return RGB{c.r, c.g, c.b};
}

/// @brief Legacy's pads as it renders them (before the driver's greyout), one row a line, top row first.
std::string legacy_pads() {
	std::memset(PadLEDs::image, 0, sizeof(PadLEDs::image));
	uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
	(void)sessionView.renderMainPads(0xFFFFFFFFu, PadLEDs::image, occupancy, true);
	(void)sessionView.renderSidebar(0xFFFFFFFFu, PadLEDs::image, occupancy);
	std::string out;
	for (int32_t y = kDisplayHeight - 1; y >= 0; --y) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			const RGB c = PadLEDs::image[y][x];
			out += std::format("{:02x}{:02x}{:02x} ", c.r, c.g, c.b);
		}
		out += '\n';
	}
	return out;
}

std::string rig_pads(deluge::ui::test::GridRig& r) {
	std::string out;
	for (int32_t y = kDisplayHeight - 1; y >= 0; --y) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			const RGB c = r.grid.at(x, y);
			out += std::format("{:02x}{:02x}{:02x} ", c.r, c.g, c.b);
		}
		out += '\n';
	}
	return out;
}

wg::StatusPad status_of(const bind::SessionClipFact& c, bool any_soloing) {
	return wg::StatusPad{
	    .active = c.active,
	    .soloing_or_armed_solo = c.soloing || c.armed_to_solo,
	    .armed = c.armed,
	    .armed_for_recording = c.armed_for_recording,
	    .wants_linear_record = c.wants_linear_record,
	    .overdub_clone = c.overdub_clone,
	    .any_soloing = any_soloing,
	    .arm_flash_on = view.clipArmFlashOn,
	    .has_midi_command = c.has_mute_command,
	    .launch = c.launch_style == deluge::project::LaunchStyle::FILL   ? wg::LaunchStyle::Fill
	              : c.launch_style == deluge::project::LaunchStyle::ONCE ? wg::LaunchStyle::Once
	                                                                     : wg::LaunchStyle::Default,
	};
}

/// @brief The rows layout from the facts, the rows scrolled by the song's scroll.
vg::SessionRows rows_from_facts() {
	const bind::SessionFacts& facts = deluge::gui::shell_host::session_facts();
	const auto clips = facts.clips();
	const bool any_soloing = facts.any_soloing();
	vg::SessionRows d{};
	const int32_t scroll = currentSong->persistentView.songViewYScroll;
	for (int32_t y = 0; y < 8; ++y) {
		const int32_t index = y + scroll;
		if (index < 0 || index >= std::ssize(clips)) {
			continue;
		}
		const bind::SessionClipFact& c = clips[index];
		vg::SessionRow row{};
		const bind::RowImage image = facts.row_image(c.clip);
		for (size_t x = 0; x < 16; ++x) {
			row.pads[x] = rgb(image.pads[x]);
		}
		d.rows[y] = row;
		d.sidebar.left[y] = status_of(c, any_soloing);
		d.sidebar.right[y] = wg::SectionPad{.colour = rgb(facts.section(c.section).colour)};
	}
	return d;
}

/// @brief The grid layout from the facts, as legacy lays it out (track x from the scroll, section y from the top).
vg::SessionGrid grid_from_facts() {
	const bind::SessionFacts& facts = deluge::gui::shell_host::session_facts();
	const auto tracks = facts.grid_tracks();
	const bool any_soloing = facts.any_soloing();
	const auto& v = currentSong->persistentView;
	vg::SessionGrid d{};
	for (int32_t y = 0; y < 8; ++y) {
		const int32_t section = (7 - y) + v.songGridScrollY;
		d.sections[y] = wg::SectionPad{.colour = rgb(facts.section(static_cast<uint8_t>(section)).colour)};
		for (int32_t x = 0; x < 16; ++x) {
			const int32_t track = x + v.songGridScrollX;
			if (track >= std::ssize(tracks)) {
				continue;
			}
			const auto clip = facts.clip_at(tracks[track], static_cast<uint8_t>(section));
			if (!clip) {
				continue;
			}
			d.cells[y][x] = wg::GridCell{
			    .track_hue = clip->output_hue,
			    .active = clip->active,
			    .soloing = clip->soloing || clip->armed_to_solo,
			    .armed = clip->armed,
			    .arm_flash_on = view.clipArmFlashOn,
			    .any_soloing = any_soloing,
			};
		}
	}
	d.modes = wg::ModeColumn{.active = sessionView.gridMode() == SessionGridModeLaunch   ? wg::GridMode::Launch
	                                   : sessionView.gridMode() == SessionGridModeMacros ? wg::GridMode::Macros
	                                                                                     : wg::GridMode::Edit};
	return d;
}

/// @brief The steps of @p steps fed to legacy.
void feed(ss::LegacySide& legacy, const std::vector<diff::Step>& steps) {
	legacy.enter();
	uint32_t at = diff::kFirstFrameMs;
	for (const diff::Step& s : steps) {
		legacy.feed(s, ++at);
	}
}

} // namespace

// clang-format off
describe session_views("scenes/session the session's widgets and views against SessionView's render", $ {
	it("draws the rows layout as legacy does: rows, status and section pads, stopped, soloing and armed", _ {
		ss::Rig rig;
		g_rig = &rig;
		ss::LegacySide legacy{enter_eight_clips};
		using diff::Step;
		const std::vector<std::vector<Step>> states{
		    {},
		    {Step::press(ButtonId::XEnc, true), Step::pad(16, 2, true), Step::pad(16, 2, false), Step::press(ButtonId::XEnc, false)},
		    {Step::pad(16, 6, true), Step::pad(16, 6, false), Step::pad(16, 1, true), Step::pad(16, 1, false)},
		};
		for (const bool playing : {false, true}) {
			g_playing = playing;
			for (size_t i = 0; i < states.size(); ++i) {
				feed(legacy, states[i]);
				const std::string want = legacy_pads();
				deluge::ui::test::GridRig r;
				vg::session_rows(r.frame, rows_from_facts());
				expect(std::format("state {} {}\n", i, playing ? "playing" : "stopped") + rig_pads(r))
				    .to_equal(std::format("state {} {}\n", i, playing ? "playing" : "stopped") + want);
			}
		}
		g_playing = false;
		g_rig = nullptr;
	});

	it("draws the grid layout as legacy does: cells, sections and the mode column", _ {
		ss::Rig rig;
		g_rig = &rig;
		ss::LegacySide legacy{enter_eight_clips};
		using diff::Step;
		const std::vector<Step> to_grid{Step::press(ButtonId::Session, true),
		                                Step::turn(deluge::ui::widgets::core::EncoderRole::Select, 1),
		                                Step::press(ButtonId::Session, false)};
		std::vector<Step> soloed = to_grid;
		// Launch mode, then X_ENC held: a tap solos the track's clip (in the Edit mode a tap would make one).
		soloed.insert(soloed.end(), {Step::pad(17, 7, true), Step::pad(17, 7, false), Step::press(ButtonId::XEnc, true),
		                             Step::pad(1, 7, true), Step::pad(1, 7, false), Step::press(ButtonId::XEnc, false)});
		for (const auto& steps : {to_grid, soloed}) {
			feed(legacy, steps);
			const std::string want = legacy_pads(); // first: legacy gives each track its hue as it draws
			deluge::ui::test::GridRig r;
			vg::session_grid(r.frame, grid_from_facts());
			expect(ss::launch_log() + "\n" + rig_pads(r)).to_equal(ss::launch_log() + "\n" + want);
		}
		g_rig = nullptr;
	});

	it("blends the selected clip's pulse as legacy's pulse does", _ {
		const RGB clip{200, 40, 10};
		const RGB track = RGB::fromHue(30);
		// Legacy: the clip's colour dimmed (3, or 4 for red), blended toward the track's blur by 65536 - progress.
		const RGB want = RGB::blend(clip.adjust(255, 3), track.forBlur(), static_cast<uint16_t>(65536 - 20000));
		expect(wg::selection_pulse(clip, track, 20000)).to_equal(want);
		const RGB red_want = RGB::blend(clip.adjust(255, 4), RGB(255, 0, 0).forBlur(), static_cast<uint16_t>(65536 - 1));
		expect(wg::selection_pulse(clip, RGB(255, 0, 0), 1)).to_equal(red_want);
	});

	it("draws main's resting screen as legacy does, stopped and with a song name", _ {
		for (const char* name : {"", "SONG7"}) {
			ss::Rig rig{ss::SongKind::EightClips};
			currentSong->project.metadata.name = name;
			deluge::hid::display::OLED::clearMainImage();
			static_cast<UI&>(sessionView).renderOLED(deluge::hid::display::OLED::main);
			const std::string want = page_major_to_pbm(deluge::hid::display::OLED::main.bytes().data(), 128, 48);
			const bind::SessionScreen screen = deluge::gui::shell_host::session_facts().screen();
			deluge::ui::test::Rig48 r;
			deluge::ui::widgets::core::ScrollText name_scroll{};
			deluge::ui::widgets::core::ScrollText info_scroll{};
			deluge::ui::views::oled::session_main(
			    r.frame,
			    deluge::ui::views::oled::SessionResting{.tempo = screen.tempo, .song_name = screen.song_name,
			                                            .root_and_scale = screen.root_and_scale},
			    name_scroll, info_scroll);
			expect(std::string{name} + "\n" + r.pbm()).to_equal(std::string{name} + "\n" + want);
		}
	});
});
// clang-format on

DELUGE_SPEC(session_views_spec, session_views)
