/// @file
/// @brief `PerformanceScene` under the shell and through its root view on the firmware's shell: the session's and the
///        arranger's sidebars beneath it, its layout file's reader, and undo following its columns.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/performance_root.h"
#include "hid/led/pad_leds.h"
#include "host/chains/params.h"
#include "model/song/song.h"
#include "plugin/types/param.h"
#include "processing/engines/audio_engine.h"
#include "support/arranger_rig.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/performance_rig.h"
#include "support/preset_card.h"
#include "support/scene_steps.h"
#include "support/session_rig.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/bind/ports/performance_root.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/performance/performance_state.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/mod_knobs.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/grid/columns.h"

#include "gui/ui/shell_host/performance_layouts.h"
#include "gui/ui/shell_host/performance_root.h"
#include "gui/views/automation_root.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "host/chains/params.h"
#include "plugin/types/param.h"
#include "ui/scenes/bind/ports/performance_params.h"
#include "ui/scenes/bind/ports/performance_root.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_views.h"
#include <cstdint>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;

using deluge::ui::gfx::Color;

namespace diff = deluge::ui::test::differential;
namespace perf = deluge::ui::test::performance;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief Builds a case's steps as a parity script writes them.
struct Steps {
	std::vector<diff::Step> s;
	Steps& tap(ButtonId b) {
		s.push_back(diff::Step::press(b, true));
		s.push_back(diff::Step::press(b, false));
		return *this;
	}
	/// @brief @p held down, @p b tapped, @p held up.
	Steps& chord(ButtonId held, ButtonId b) {
		s.push_back(diff::Step::press(held, true));
		tap(b);
		s.push_back(diff::Step::press(held, false));
		return *this;
	}
	Steps& pad(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		s.push_back(diff::Step::pad(x, y, false));
		return *this;
	}
	Steps& down(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		return *this;
	}
	Steps& up(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, false));
		return *this;
	}
	Steps& turn(EncoderRole role, int8_t detents) {
		s.push_back(diff::Step::turn(role, detents));
		return *this;
	}
	Steps& hold(ButtonId b) {
		s.push_back(diff::Step::press(b, true));
		return *this;
	}
	Steps& release(ButtonId b) {
		s.push_back(diff::Step::press(b, false));
		return *this;
	}
	/// @brief A pad pressed and still held @p ms later.
	Steps& wait_down(uint8_t x, uint8_t y, uint16_t ms) {
		s.push_back(diff::Step::pad(x, y, true).then_wait(ms));
		return *this;
	}
};

/// @brief Pad (@p x, @p y) of @p f as hex.
std::string main_pads_of(const diff::Frame& f, size_t x, size_t y) {
	const diff::Frame::Rgb& c = f.pads[y][x];
	return std::format("{:02x}{:02x}{:02x}", c.r, c.g, c.b);
}

/// @brief The rig every case runs on.
perf::Rig* g_rig = nullptr;

/// @brief A fresh song for the scene's side.
void reseed_song() {
	g_rig->reseed();
}

} // namespace

// clang-format off
describe performance_session_sidebar("scenes/performance the session's sidebar under PerformanceScene", $ {
	it("takes the session's sidebar as the session does: X held solos, a held section pad edits its repeats, LEARN held offers the clip, a queued launch counts down", _ {
		perf::Rig rig;
		g_rig = &rig;
		auto frames = [&](perf::Rig::SessionSong song, const Steps& steps) {
			rig.session_song = song;
			perf::SceneSide side{reseed_song, rig.popups};
			return diff::record(diff::Case{.name = "sidebar", .steps = steps.s}, side);
		};
		const perf::Rig::SessionSong stopped{};
		const perf::Rig::SessionSong playing{.playing = true};

		// X held over a status pad solos its clip (the kit clip on row 4), as `session_differential_spec`'s status_solo.
		const auto solo = frames(stopped, Steps{}.hold(ButtonId::XEnc).down(16, 4));
		expect(solo.back().model).to_contain(" 4k--S--/0/1 ");

		// A section pad held past its hold time opens the repeats editor; SELECT turns the count.
		const auto repeats = frames(stopped, Steps{}.wait_down(17, 5, 400).turn(EncoderRole::Select, 2));
		expect(repeats[1].popups).to_contain("Repeats: infinite");
		expect(repeats[2].popups).to_contain("Repeats: 2");

		// Playing, a status tap queues a launch, whose countdown the view shows as the session's did under it.
		const auto launch = frames(playing, Steps{}.pad(16, 7));
		expect(launch.back().model).not_().to_contain("queued=0 ");
		// Its screen is the countdown, drawn over the view's own as legacy's graphics routine drew it.
		expect(launch.back().oled).not_().to_equal(launch.front().oled);

		// LEARN held: a status pad offers its clip's launch to MIDI learn.
		rig.session_song = stopped;
		perf::SceneSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)side.frame(at);
		side.feed(diff::Step::press(ButtonId::Learn, true), ++at);
		side.feed(diff::Step::pad(16, 7, true), ++at);
		(void)side.frame(++at);
		expect(static_cast<int>(side.learn().pressed().kind))
		    .to_equal(static_cast<int>(deluge::ui::scenes::services::LearnKind::CLIP));
		side.feed(diff::Step::pad(16, 7, false), ++at);
		side.feed(diff::Step::press(ButtonId::Learn, false), ++at);

		rig.session_song.reset();
		g_rig = nullptr;
	});
});
// clang-format off
describe performance_arranger_sidebar("scenes/performance the arranger's sidebar under PerformanceScene", $ {
	it("solos a track from its status pad with X held, as the arranger's X hold does, and auditions nothing meanwhile", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		const Steps steps =
		    Steps{}.hold(ButtonId::XEnc).pad(16, 1).down(17, 2).up(17, 2).release(ButtonId::XEnc).pad(16, 0);
		const auto check = [&](const std::vector<diff::Frame>& frames) {
			// The kit (row 1) solos; the MIDI track's audition pad lights nothing; with X let go, the synth mutes.
			expect(frames[2].model).to_contain("[1 t2 k 'KIT000' -S--:");
			expect(frames[2].model).to_contain("[0 t1 s 'SYNT001' ----:");
			expect(main_pads_of(frames[4], 17, 2)).to_equal(std::string{"000000"});
			expect(frames.back().model).to_contain("[0 t1 s 'SYNT001' M---:");
		};
		{
			perf::SceneSide side{reseed_song, rig.popups};
			check(diff::record(diff::Case{.name = "sidebar", .steps = steps.s}, side));
		}
		{
			perf::ShimSide side{reseed_song, rig.popups};
			check(diff::record(diff::Case{.name = "sidebar", .steps = steps.s}, side));
		}
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("draws a held track's audition pad unpressed while X is held over it, and pressed again when X is let go", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		const Steps steps = Steps{}.down(17, 1).hold(ButtonId::XEnc).release(ButtonId::XEnc).up(17, 1);
		const auto check = [&](const std::vector<diff::Frame>& frames) {
			const std::string held = main_pads_of(frames[1], 17, 1);
			expect(held).not_().to_equal(std::string{"000000"});
			expect(main_pads_of(frames[2], 17, 1)).to_equal(std::string{"000000"});
			expect(main_pads_of(frames[3], 17, 1)).to_equal(held);
			expect(main_pads_of(frames[4], 17, 1)).to_equal(std::string{"000000"});
		};
		{
			perf::SceneSide side{reseed_song, rig.popups};
			check(diff::record(diff::Case{.name = "sidebar", .steps = steps.s}, side));
		}
		{
			perf::ShimSide side{reseed_song, rig.popups};
			check(diff::record(diff::Case{.name = "sidebar", .steps = steps.s}, side));
		}
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("draws the VU meter into the sidebar it sends, as legacy's sidebar render drew it", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		(void)side.frame(ms);
		side.feed(diff::Step::press(ButtonId::Mod0, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, false), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, false), ++ms);
		(void)side.frame(++ms);
		AudioEngine::approxRMSLevel.l = 14.5f;
		AudioEngine::approxRMSLevel.r = 12.0f;
		// The meter for these levels: each sidebar column lit from the bottom to its level's row (the grid widget's).
		Color meter[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		for (const auto& [x, level] : {std::pair{kDisplayWidth, AudioEngine::approxRMSLevel.l},
		                               std::pair{kDisplayWidth + 1, AudioEngine::approxRMSLevel.r}}) {
			const int32_t top = deluge::ui::widgets::grid::vu_max_row(level);
			for (int32_t y = 0; y < kDisplayHeight; y++) {
				meter[y][x] = top != deluge::ui::widgets::grid::kVuSilent && y <= top
				                   ? deluge::ui::widgets::grid::vu_row_colour(y)
				                   : deluge::ui::gfx::colors::black;
			}
		}
		performanceView.graphicsRoutine();
		// A turn repaints the whole frame: the meter is in it.
		side.feed(diff::Step::turn(EncoderRole::Select, 1), ++ms);
		const diff::Frame f = side.frame(ms);
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			for (size_t x = 16; x < 18; ++x) {
				const Color c = PadLEDs::prepareColour(static_cast<int32_t>(x), static_cast<int32_t>(y), meter[y][x]);
				expect(main_pads_of(f, x, y)).to_equal(std::format("{:02x}{:02x}{:02x}", c.r, c.g, c.b));
			}
		}
		AudioEngine::approxRMSLevel.l = 0;
		AudioEngine::approxRMSLevel.r = 0;
		deluge::gui::ui::sharedModKnobs().set_vu_meter(false);
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("lands a new track on an empty row's pad under the view, auditioned while the pad is down", _ {
		deluge::ui::scenes::spec::write_load_presets();
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		const diff::Frame opened = side.frame(ms);
		side.feed(diff::Step::pad(17, 6, true), ++ms);
		(void)side.frame(ms);
		deluge::ui::test::arranger::settle_loads();
		ms += 400;
		(void)side.frame(ms);
		// The landing is drawn at the frame after it.
		const diff::Frame landed = side.frame(ms += 50);
		// A seventh track, in the place the row stands for, its row's status pad lit and its audition pad pressed.
		expect(landed.model).to_contain("[6 t");
		expect(main_pads_of(landed, 16, 6)).not_().to_equal(std::string{"000000"});
		expect(main_pads_of(landed, 17, 6)).not_().to_equal(std::string{"000000"});
		expect(landed.oled).not_().to_equal(opened.oled);
		side.feed(diff::Step::pad(17, 6, false), ++ms);
		expect(main_pads_of(side.frame(ms), 17, 6)).to_equal(std::string{"000000"});
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("blinks the type of a preset that lands after its track's pad was let go, KEYBOARD out, as the arranger does", _ {
		deluge::ui::scenes::spec::write_load_presets();
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		namespace ss = deluge::ui::test::session;
		const auto led = [](ButtonId b) { return std::format("b{}", static_cast<int>(b)); };
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		(void)side.frame(ms);
		// The synth's preset stepped on SELECT, its pad let go before the new one lands.
		const auto land = [&] {
			side.feed(diff::Step::pad(17, 0, true), ++ms);
			side.feed(diff::Step::turn(EncoderRole::Select, 1), ++ms);
			side.feed(diff::Step::pad(17, 0, false), ++ms);
			(void)side.frame(ms);
			deluge::ui::test::arranger::settle_loads();
			(void)side.frame(ms += 400);
			(void)side.frame(ms += 50);
		};
		auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		land();
		ss::g_digest_shell_blinks = true;
		const std::string leds = ss::legacy_leds();
		ss::g_digest_shell_blinks = false;
		expect(leds).to_contain(led(ButtonId::Synth) + "* ");
		expect(leds).not_().to_contain(led(ButtonId::Keyboard) + " ");
		// The blink the view itself declares, not only the one the preset's load lit.
		expect(deluge::gui::ui::shellRuntime().shell().led_blinking(
		           static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Synth)))
		    .to_equal(true);
		// Left, the blink goes with the view.
		expect(arranger.type_leds_under_performance().blinking.has_value()).to_equal(true);
		arranger.performance_left();
		expect(arranger.type_leds_under_performance().blinking.has_value()).to_equal(false);
		// Opened again, the view's focus sets its LEDs: no type blinks.
		land();
		expect(arranger.type_leds_under_performance().blinking.has_value()).to_equal(true);
		arranger.performance_entered();
		expect(arranger.type_leds_under_performance().blinking.has_value()).to_equal(false);
		(void)side.frame(ms += 50);
		expect(deluge::gui::ui::shellRuntime().shell().led_blinking(
		           static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Synth)))
		    .to_equal(false);
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("ends a held track's hold when the view leaves for the automation view's arranger context, which could not end "
	   "it", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		(void)side.frame(ms);
		side.feed(diff::Step::pad(17, 1, true), ++ms);
		(void)side.frame(ms);
		expect(deluge::ui::scenes::arranger::arranger_scene().held_track().has_value()).to_equal(true);
		automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::ARRANGEMENT);
		side.feed(diff::Step::press(ButtonId::Keyboard, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Keyboard, false), ++ms);
		(void)side.frame(ms);
		expect(static_cast<int>(getRootUI()->getUIType())).to_equal(static_cast<int>(UIType::AUTOMATION));
		expect(deluge::ui::scenes::arranger::arranger_scene().held_track().has_value()).to_equal(false);
		automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
		currentUIMode = UI_MODE_NONE;
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("refuses CLIP while a track is held beneath, as main's arranger mode refuses it, the view's presses kept", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		(void)side.frame(ms);
		const auto perf_state = []() -> const auto& {
			return deluge::ui::scenes::performance::performance_scene().state();
		};
		// A column's press kept as the last one, then the kit's track held: CLIP releases nothing and goes nowhere.
		side.feed(diff::Step::pad(0, 4, true), ++ms);
		(void)side.frame(ms);
		side.feed(diff::Step::pad(17, 1, true), ++ms);
		(void)side.frame(ms);
		ms += 600;
		side.feed(diff::Step::pad(0, 4, false), ms);
		(void)side.frame(ms);
		expect(perf_state().last_press.active).to_equal(true);
		expect(deluge::gui::shell_host::performance_root().clip_may_leave()).to_equal(false);
		side.feed(diff::Step::press(ButtonId::Clip, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Clip, false), ++ms);
		(void)side.frame(ms);
		expect(perf_state().last_press.active).to_equal(true);
		expect(static_cast<int>(getRootUI()->getUIType())).to_equal(static_cast<int>(UIType::PERFORMANCE));
		// Let go, CLIP may act again.
		side.feed(diff::Step::pad(17, 1, false), ++ms);
		(void)side.frame(ms);
		expect(deluge::gui::shell_host::performance_root().clip_may_leave()).to_equal(true);
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("drops a new track's pending landing when the view is left, so a later landing takes no hold", _ {
		deluge::ui::scenes::spec::write_load_presets();
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		(void)side.frame(ms);
		auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		// The empty row's pad down makes a track that is still loading; the view is left before it lands.
		side.feed(diff::Step::pad(17, 6, true), ++ms);
		(void)side.frame(ms);
		arranger.performance_left();
		deluge::ui::test::arranger::settle_loads();
		(void)side.frame(ms += 400);
		(void)side.frame(ms += 50);
		expect(arranger.held_track().has_value()).to_equal(false);
		side.feed(diff::Step::pad(17, 6, false), ++ms);
		(void)side.frame(ms);
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("opens with no track held: a hold a view without the scene left behind ends at the view's entry", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		(void)side.frame(ms);
		auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		const auto auditioning = [] {
			const auto* const kit = static_cast<const Kit*>(currentSong->getOutputFromIndex(1));
			bool any = false;
			for (int32_t i = 0; const Drum* drum = kit->drum_at(i); ++i) {
				any = any || drum->auditioned;
			}
			return std::format("{}", any);
		};
		side.feed(diff::Step::pad(17, 1, true), ++ms);
		(void)side.frame(ms);
		expect(arranger.held_track().has_value()).to_equal(true);
		expect("held: " + auditioning()).to_equal(std::string{"held: true"});
		arranger.performance_entered();
		expect(arranger.held_track().has_value()).to_equal(false);
		expect("entered: " + auditioning()).to_equal(std::string{"entered: false"});
		side.feed(diff::Step::pad(17, 1, false), ++ms);
		(void)side.frame(ms);
		currentUIMode = UI_MODE_NONE;
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("decides the VU meter's showing as legacy's render does, and takes a fresh level while a clip is held for selection", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		(void)side.frame(ms);
		// Off: no meter.
		expect(deluge::gui::ui::root_knobs::vu_meter_shows()).to_equal(false);
		// MOD 0 pressed twice: the meter on, the knobs on level/pan.
		side.feed(diff::Step::press(ButtonId::Mod0, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, false), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, false), ++ms);
		(void)side.frame(++ms);
		expect(deluge::gui::shell_host::knob_mode()).to_equal(0);
		expect(deluge::gui::ui::root_knobs::vu_meter_shows()).to_equal(true);
		// Another knob mode on the song's knobs: none.
		side.feed(diff::Step::press(ButtonId::Mod1, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod1, false), ++ms);
		(void)side.frame(++ms);
		expect(deluge::gui::shell_host::knob_mode()).to_equal(1);
		expect(deluge::gui::ui::root_knobs::vu_meter_shows()).to_equal(false);
		side.feed(diff::Step::press(ButtonId::Mod0, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, false), ++ms);
		(void)side.frame(++ms);
		expect(deluge::gui::ui::root_knobs::vu_meter_shows()).to_equal(true);
		// The graphics routine's level, one sample a frame.
		AudioEngine::approxRMSLevel.l = 14.5f;
		AudioEngine::approxRMSLevel.r = 12.0f;
		performanceView.graphicsRoutine();
		const auto left = [] {
			const std::optional<deluge::ui::scenes::bind::VuLevels> v =
			    deluge::gui::shell_host::performance_root().arranger_vu_meter();
			return v ? std::format("{}", v->left) : std::string{"none"};
		};
		expect(left()).to_equal(std::format("{}", 14.5f));
		// The synth's track held, its session clip the one for selection (the meter off the sidebar while it is
		// pressed, as main's pad guard has it, then back on the clip's knobs): the routine takes no level, and the
		// meter reads the level as it stands, not the one taken before.
		side.feed(diff::Step::press(ButtonId::Mod1, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod1, false), ++ms);
		side.feed(diff::Step::pad(17, 0, true), ++ms);
		(void)side.frame(ms);
		expect(deluge::ui::scenes::arranger::arranger_scene().clip_for_selection().has_value()).to_equal(true);
		side.feed(diff::Step::press(ButtonId::Mod0, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, false), ++ms);
		deluge::gui::ui::sharedModKnobs().set_vu_meter(true);
		(void)side.frame(++ms);
		expect(deluge::gui::ui::root_knobs::vu_meter_shows()).to_equal(true);
		AudioEngine::approxRMSLevel.l = 10.0f;
		performanceView.graphicsRoutine();
		expect(left()).to_equal(std::format("{}", 10.0f));
		side.feed(diff::Step::pad(17, 0, false), ++ms);
		(void)side.frame(ms);
		AudioEngine::approxRMSLevel.l = 0;
		AudioEngine::approxRMSLevel.r = 0;
		deluge::gui::ui::sharedModKnobs().set_vu_meter(false);
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("steps a held track's preset on SELECT under the view: the new preset takes its row and hold, its names shown", _ {
		deluge::ui::scenes::spec::write_load_presets();
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		const diff::Frame opened = side.frame(ms);
		side.feed(diff::Step::pad(17, 0, true), ++ms);
		const diff::Frame held = side.frame(ms);
		side.feed(diff::Step::turn(EncoderRole::Select, 1), ++ms);
		(void)side.frame(ms);
		deluge::ui::test::arranger::settle_loads();
		ms += 400;
		(void)side.frame(ms);
		// The landing is drawn at the frame after it.
		const diff::Frame stepped = side.frame(ms += 50);
		expect(stepped.model).not_().to_contain("[0 t1 s 'SYNT001'");
		expect(stepped.model).to_contain("[0 t");
		expect(stepped.oled).not_().to_equal(held.oled);
		expect(stepped.oled).not_().to_equal(opened.oled);
		expect(main_pads_of(stepped, 17, 0)).to_equal(main_pads_of(held, 17, 0));
		side.feed(diff::Step::pad(17, 0, false), ++ms);
		expect(main_pads_of(side.frame(ms), 17, 0)).to_equal(std::string{"000000"});
		rig.arranged = false;
		g_rig = nullptr;
	});
});
// clang-format on

describe performance_layout_file(
    "the performance view's layout file, as the host reads it", $ {
	    it(
	        "reads no layout from bytes that are not a layout file", _ {
		        std::string bytes = "not a layout";
		        expect(deluge::gui::shell_host::performance_layout_from_xml(
		                   std::span{reinterpret_cast<uint8_t*>(bytes.data()), bytes.size()})
				           .has_value())
		            .to_be_false();
	        });
    });

/// @brief The scene's own shell from a fresh visit, fed step by step, each step followed by its frame.
struct Played {
	perf::SceneSide& scene;
	uint32_t ms = diff::kFirstFrameMs;
	explicit Played(perf::SceneSide& side) : scene(side) {
		scene.enter();
		(void)scene.frame(ms);
	}
	void steps(const std::vector<diff::Step>& steps) {
		for (const diff::Step& st : steps) {
			scene.feed(st, ++ms);
			(void)scene.frame(ms);
		}
	}
	/// @brief A write to the song's @p param that is not the view's own and not an undo (a gold knob's), its own step.
	void outside_write(deluge::plugin::ParamId param, int32_t knob_pos) {
		(void)deluge::gui::shell_host::host_ports().performance->set_knob_pos(param, knob_pos);
		deluge::gui::shell_host::host_ports().performance->close_step(); // the knob's turn ends its own step
		(void)scene.frame(++ms);
	}
};

describe performance_undo_follows(
    "an undo's re-derived columns, which legacy's frames cannot show", $ {
	    namespace gp = deluge::host::chains::param;

	    it(
	        "lets a column an undo re-derived go when its lit row is tapped", _ {
		        perf::Rig rig;
		        g_rig = &rig;
		        perf::SceneSide side{reseed_song, rig.popups};
		        auto& scene = deluge::ui::scenes::performance::performance_scene();
		        Played p{side};
		        p.steps(Steps{}.pad(0, 3).tap(ButtonId::Back).s); // row 3 latched, then undone
		        // The column follows the song onto the row its value is on (the low-pass frequency's default, row 7),
				// latched.
		        const std::optional<int8_t> lit = scene.state().press[0].row;
		        expect(lit).to_equal(std::optional<int8_t>{7});
		        expect(scene.state().press[0].latched).to_be_true();
		        if (lit) {
			        p.steps(Steps{}.pad(0, static_cast<uint8_t>(*lit)).s);
			        expect(scene.state().press[0].row.has_value()).to_be_false();
		        }
		        g_rig = nullptr;
	        });

	    it(
	        "lights a column again when a redo brings back the press an undo left on no row", _ {
		        perf::Rig rig;
		        g_rig = &rig;
		        perf::SceneSide side{reseed_song, rig.popups};
		        auto& scene = deluge::ui::scenes::performance::performance_scene();
		        Played p{side};
		        p.outside_write(gp::kLpfFrequency, 30);           // off every row, its own step
		        p.steps(Steps{}.pad(0, 3).tap(ButtonId::Back).s); // row 3 latched, then undone: back to 30, no row
		        expect(scene.state().press[0].row.has_value()).to_be_false();
		        p.steps(Steps{}.chord(ButtonId::Shift, ButtonId::Back).s); // the redo
		        expect(scene.state().press[0].row).to_equal(std::optional<int8_t>{3});
		        expect(scene.state().press[0].latched).to_be_true();
		        g_rig = nullptr;
	        });

	    it(
	        "keeps a latched column whose param a knob moved through an undo of another column", _ {
		        perf::Rig rig;
		        g_rig = &rig;
		        perf::SceneSide side{reseed_song, rig.popups};
		        auto& scene = deluge::ui::scenes::performance::performance_scene();
		        Played p{side};
		        p.steps(Steps{}.pad(0, 2).s);                     // the low-pass frequency latched on row 2
		        p.outside_write(gp::kLpfFrequency, 30);           // a gold knob moves it
		        p.steps(Steps{}.pad(1, 5).tap(ButtonId::Back).s); // another column latched, then undone
		        expect(scene.state().press[0].latched).to_be_true();
		        expect(scene.state().press[0].row).to_equal(std::optional<int8_t>{2});
		        g_rig = nullptr;
	        });
    });
// clang-format on

DELUGE_SPEC(performance_differential_spec, performance_layout_file, performance_undo_follows,
            performance_session_sidebar, performance_arranger_sidebar)
