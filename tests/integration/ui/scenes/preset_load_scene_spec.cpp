/// @file
/// @brief The preset load browser over a fake loader, for what the differential cannot pin down: each row's title and
///        LEDs, what the scene asks the loader and when, a load's end closing it or not, BACK dropping a load before
///        it leaves, the type keys' refusals, the long press, the clip's audition column and encoder, and input
///        refused while a commit runs (the long press is the differential's). Through the app's catalogue, on
///        `tests/fixtures/card-preset-load.card`.

#include "definitions_cxx.hpp"
#include "support/fake_song_ports.h"
#include "support/preset_card.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/preset_load.h"
#include "ui/scenes/menu/context.h"
#include "unit/ui/widgets/support/frames.h"

#include "base/notify/notice_queue.h"
#include "fakes.h"
#include "ports/lister.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/preset_load/preset_load_scene.h"
#include "ui/scenes/profile.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "definitions_cxx.hpp"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/preset_load.h"
#include "ui/scenes/menu/context.h"
#include <optional>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.shell.input_lowering;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

using deluge::ui::gfx::Color;

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace pl = deluge::ui::scenes::preset_load;
namespace cm = deluge::ui::scenes::context_menu;
namespace fx = deluge::ui::scenes::spec;
using deluge::ui::shell::Action;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::Result;
using deluge::ui::shell::UiEvent;
using fx::FakePresetLoad;

/// @brief The load browser opened over a fake loader, as the host opens it, with the opening listing landed.
struct Opened {
	/// A lister the next fixture binds in place of the host's, which lands at once: one that holds the opening listing
	/// out. Reset by each fixture.
	inline static deluge::ui::scenes::bind::Lister* held_lister = nullptr;
	FakePresetLoad load;
	bind::test::RecordingCardActions cards;
	const deluge::ui::shell::InputLowering lowering{deluge::ui::scenes::deluge_profile(), {}};
	explicit Opened(bind::PresetLoadRow row = bind::PresetLoadRow::Synth, bool over_clip = false,
	                deluge::ui::scenes::menu::RootView root_view = deluge::ui::scenes::menu::RootView::Other) {
		fx::write_load_presets();
		load.bound_row = row;
		load.shows_audition = over_clip;
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.lister = held_lister != nullptr ? held_lister : &deluge::ports::lister();
		ctx.ports.preset_load = &load;
		ctx.ports.card_actions = &cards;
		ctx.root_view = root_view;
		pl::preset_load_scene().open(ctx);
		(void)pl::preset_load_scene().on_enter(deluge::ui::shell::SceneId{pl::kPresetLoadSceneKind, 0});
		(void)pl::preset_load_scene().after_render(); // the opening listing, run inline, lands
	}
	~Opened() { pl::preset_load_scene().on_exit(); }
	Opened(const Opened&) = delete;
	Opened& operator=(const Opened&) = delete;

	Result send(UiEvent event, bool shift = false) {
		const deluge::ui::shell::UiContext ctx{
		    lowering.held(),    lowering.held_pads(),   shift, false, 0, lowering.profile(),
		    lowering.presses(), lowering.hold_time_ms()};
		return pl::preset_load_scene().handle(event, ctx);
	}
	Result press(ButtonId b, bool on = true) {
		return send(UiEvent{.kind = UiEvent::Kind::Button, .on = on, .button = b});
	}
	Result click(ButtonId b) {
		(void)press(b, true);
		return press(b, false);
	}
	Result turn(int8_t delta,
	            deluge::ui::widgets::core::EncoderRole role = deluge::ui::widgets::core::EncoderRole::Select,
	            bool shift = false) {
		return send(UiEvent{.kind = UiEvent::Kind::Encoder, .encoder = role, .delta = delta}, shift);
	}
	Result pad(uint8_t x, uint8_t y, uint8_t velocity) {
		return send(UiEvent{.kind = UiEvent::Kind::Pad, .x = x, .y = y, .velocity = velocity, .on = velocity > 0});
	}
};

/// @return Whether @p r takes the browser down.
bool closes(const Result& r) {
	for (const Action& a : r.actions) {
		if (a.kind == Action::Kind::Remove && a.pop_to == pl::kPresetLoadSceneKind) {
			return true;
		}
	}
	return false;
}

/// @return Whether @p r pushes the context menu.
bool pushes_menu(const Result& r) {
	for (const Action& a : r.actions) {
		if (a.kind == Action::Kind::Push && a.id.kind == cm::kContextMenuSceneKind) {
			return true;
		}
	}
	return false;
}

/// @return How the LED @p b is lit in the browser's frame: "blink", "on", "off" or "" when the browser leaves it.
std::string led_of(ButtonId b) {
	deluge::ui::widgets::core::LedFrame frame;
	pl::preset_load_scene().leds(frame);
	for (const auto& [id, led] : frame.entries()) {
		if (id == static_cast<deluge::ui::widgets::core::LedId>(b)) {
			using Kind = deluge::ui::widgets::core::LedState::Kind;
			return led.kind == Kind::On ? "on" : (led.kind == Kind::Off ? "off" : "blink");
		}
	}
	return "";
}

/// @return Whether a notice with @p error is queued, the queue emptied.
bool error_queued(Error error) {
	bool seen = false;
	deluge::base::notify::Notice n;
	while (deluge::base::notify::notices().pop(n)) {
		seen = seen
		       || (n.kind == deluge::base::notify::Notice::Kind::Error && n.error_code == static_cast<int16_t>(error));
	}
	return seen;
}

} // namespace

// clang-format off
describe preset_load_scene("the preset load browser", $ {
	it("shows the screen beneath until its folder lands, then appears whole", _ {
		deluge::ui::scenes::bind::test::FakeLister held;
		Opened::held_lister = &held;
		Opened o;
		Opened::held_lister = nullptr;
		expect(pl::preset_load_scene().oled_transparent(deluge::ui::shell::SurfaceRole::Main)).to_be_true();
		expect(pl::preset_load_scene().greyout_mask().cols).to_equal(uint32_t{0});
		held.land("SYNTHS", {{"SYNT000.XML", false}});
		(void)pl::preset_load_scene().after_render();
		expect(pl::preset_load_scene().oled_transparent(deluge::ui::shell::SurfaceRole::Main)).to_be_false();
	});

	it("defers input while its folder lists, and takes it once the folder lands", _ {
		deluge::ui::scenes::bind::test::FakeLister held;
		Opened::held_lister = &held;
		Opened o;
		Opened::held_lister = nullptr;
		expect(pl::preset_load_scene().defers_input()).to_be_true();
		held.land("SYNTHS", {{"SYNT000.XML", false}});
		(void)pl::preset_load_scene().after_render();
		expect(pl::preset_load_scene().defers_input()).to_be_false();
	});

	it("names each row by its title and blinks its type's LEDs with LOAD and BACK", _ {
		expect(std::string{pl::descriptor(bind::PresetLoadRow::Synth).title}).to_equal(std::string{"Load synth"});
		expect(std::string{pl::descriptor(bind::PresetLoadRow::Kit).title}).to_equal(std::string{"Load kit"});
		expect(std::string{pl::descriptor(bind::PresetLoadRow::MidiPreset).title}).to_equal(std::string{"Load midi preset"});
		expect(std::string{pl::descriptor(bind::PresetLoadRow::SynthToKitRow).title}).to_equal(std::string{"Synth to row"});
		Opened o{bind::PresetLoadRow::SynthToKitRow};
		expect(led_of(ButtonId::Synth)).to_equal(std::string{"blink"});
		expect(led_of(ButtonId::Kit)).to_equal(std::string{"blink"});
		expect(led_of(ButtonId::Midi)).to_equal(std::string{"off"});
		expect(led_of(ButtonId::Load)).to_equal(std::string{"blink"});
		expect(led_of(ButtonId::Back)).to_equal(std::string{"blink"});
		expect(led_of(ButtonId::Save)).to_equal(std::string{"off"});
	});

	it("begins the visit, lands where the loader says, loads the entry it lands on and tells the visit", _ {
		Opened o;
		expect(o.load.calls.size()).to_be_greater_than(std::size_t{2});
		expect(o.load.calls[0]).to_equal(std::string{"begin"});
		expect(o.load.calls[1]).to_equal(std::string{"load(SYNT000)"});
		expect(o.load.calls[2]).to_equal(std::string{"arrived"});
		expect(std::string{pl::preset_load_scene().current_dir()}).to_equal(std::string{"SYNTHS"});
	});

	it("loads each entry a turn lands on, and keeps the browser up when a scroll-load ends", _ {
		Opened o;
		(void)o.turn(1);
		expect(o.load.calls.back()).to_equal(std::string{"load(SYNT001)"});
		o.load.land(static_cast<int16_t>(Error::FILE_CORRUPTED));
		expect(closes(pl::preset_load_scene().after_render())).to_be_false();
	});

	it("drops a load still out on BACK and stays; BACK with none out leaves, putting back what was there", _ {
		Opened o;
		(void)o.turn(1);
		expect(closes(o.press(ButtonId::Back))).to_be_false();
		expect(o.load.calls.back()).to_equal(std::string{"cancel"});
		const Result r = o.press(ButtonId::Back);
		expect(closes(r)).to_be_true();
		expect(o.load.calls.back()).to_equal(std::string{"cancel_loads"});
		bool reverted = false;
		for (const std::string& c : o.load.calls) {
			reverted = reverted || c.starts_with("revert(");
		}
		expect(reverted).to_be_true();
	});

	it("keeps a preset on Select: closes once it lands, stays when it failed, and takes no input meanwhile", _ {
		Opened o;
		(void)o.click(ButtonId::SelectEnc);
		expect(o.load.calls.back()).to_equal(std::string{"commit(SYNT000)"});
		const std::size_t before = o.load.calls.size();
		(void)o.turn(1);
		(void)o.click(ButtonId::Back);
		expect(o.load.calls.size()).to_equal(before);
		o.load.land(static_cast<int16_t>(Error::FILE_CORRUPTED));
		expect(closes(pl::preset_load_scene().after_render())).to_be_false();
		(void)o.click(ButtonId::SelectEnc);
		o.load.land();
		expect(closes(pl::preset_load_scene().after_render())).to_be_true();
	});

	it("refuses a type key the loader refuses, and closes after a change to CV", _ {
		Opened o;
		o.load.type_changes = false;
		const std::size_t before = o.load.calls.size();
		(void)o.press(ButtonId::Kit);
		expect(o.load.calls.size()).to_equal(before);
		o.load.type_changes = true;
		expect(closes(o.press(ButtonId::Cv))).to_be_true();
		expect(o.load.calls.back()).to_equal(std::string{"cancel_loads"});
	});

	it("keeps its folder drawn while another type's folder lists", _ {
		deluge::ui::scenes::bind::test::FakeLister held;
		Opened::held_lister = &held;
		Opened o;
		Opened::held_lister = nullptr;
		held.land("SYNTHS", {{"SYNT000.XML", false}});
		(void)pl::preset_load_scene().after_render();
		o.load.opens = {.dir = "KITS"};
		(void)o.press(ButtonId::Kit);
		expect(pl::preset_load_scene().defers_input()).to_be_true();
		expect(pl::preset_load_scene().oled_transparent(deluge::ui::shell::SurfaceRole::Main)).to_be_false();
		expect(std::string{pl::preset_load_scene().current_dir()}).to_equal(std::string{"SYNTHS"});
	});

	it("lists another type's folder on its key, loading the entry it lands on", _ {
		Opened o;
		o.load.opens = {.dir = "KITS"};
		(void)o.press(ButtonId::Kit);
		(void)pl::preset_load_scene().after_render();
		expect(std::string{pl::preset_load_scene().current_dir()}).to_equal(std::string{"KITS"});
		expect(static_cast<int>(pl::preset_load_scene().row())).to_equal(static_cast<int>(bind::PresetLoadRow::Kit));
		expect(o.load.calls.back()).to_equal(std::string{"arrived"});
	});

	it("over a clip's view, hands the audition column and the encoder to the clip, and leaves on the mute column", _ {
		Opened o{bind::PresetLoadRow::Synth, true};
		(void)o.pad(17, 2, 64);
		(void)o.pad(17, 2, 0);
		expect(o.load.calls[o.load.calls.size() - 2]).to_equal(std::string{"audition(2,down)"});
		expect(o.load.calls.back()).to_equal(std::string{"audition(2,up)"});
		(void)o.turn(1, deluge::ui::widgets::core::EncoderRole::Vertical);
		expect(o.load.calls.back()).to_equal(std::string{"vertical(1)"});
		const std::size_t before = o.load.calls.size();
		(void)o.turn(1, deluge::ui::widgets::core::EncoderRole::Vertical, true);
		expect(o.load.calls.size()).to_equal(before);
		o.load.error = static_cast<int16_t>(Error::FILE_CORRUPTED);
		(void)o.pad(17, 2, 64);
		expect(o.load.calls.size()).to_equal(before);
		expect(error_queued(Error::FILE_CORRUPTED)).to_be_true();
		expect(closes(o.pad(16, 0, 64))).to_be_true();
		expect(pl::preset_load_scene().greyout_mask().cols).to_equal(uint32_t{0b10});
	});

	it("takes no exit, type key, BACK, Select, deletion or turn while a UI mode is set beneath, as an audition held", _ {
		Opened o{bind::PresetLoadRow::Synth, true};
		o.load.mode_set = true;
		const std::size_t before = o.load.calls.size();
		expect(closes(o.pad(16, 0, 64))).to_be_false();
		expect(closes(o.press(ButtonId::Back))).to_be_false();
		(void)o.press(ButtonId::Kit);
		(void)o.click(ButtonId::SelectEnc);
		(void)o.turn(1);
		expect(pushes_menu(o.send(UiEvent{.kind = UiEvent::Kind::Button, .button = ButtonId::Save, .on = true}, true)))
		    .to_be_false();
		expect(o.load.calls.size()).to_equal(before);
		o.load.mode_set = false;
		expect(closes(o.pad(16, 0, 64))).to_be_true();
	});

	it("draws the clip's sidebar over a view whose own is another, and leaves the sidebar to a clip view", _ {
		Opened o{bind::PresetLoadRow::Synth, true};
		expect(static_cast<int>(pl::preset_load_scene().pad_regions())).to_equal(static_cast<int>(deluge::ui::shell::PadRegions::Main));
		o.load.sidebar = bind::ClipSidebar{};
		(*o.load.sidebar)[3][1] = {.r = 10, .g = 20, .b = 30};
		deluge::ui::test::GridRig rig;
		pl::preset_load_scene().render_grid(rig.frame);
		expect(static_cast<int>(pl::preset_load_scene().pad_regions())).to_equal(static_cast<int>(deluge::ui::shell::PadRegions::All));
		const Color c = rig.frame.peek(17, 3);
		expect(static_cast<int>(c.g)).to_equal(20);
	});

	it("greys every column and leaves on the audition column when no clip is beneath", _ {
		Opened o;
		expect(pl::preset_load_scene().greyout_mask().cols).to_equal(uint32_t{0xFFFFFFFF});
		expect(closes(o.pad(17, 0, 64))).to_be_true();
	});

	// `LoadInstrumentPresetUI::opened` over the keyboard:
	// `PadLEDs::skipGreyoutFade()` (`origin/main:src/deluge/hid/led/pad_leds.h`).
	it("greys the keyboard at once, where over any other view the greyout fades in", _ {
		{
			Opened o{bind::PresetLoadRow::Synth, false, deluge::ui::scenes::menu::RootView::Keyboard};
			expect(pl::preset_load_scene().greyout_changes_instantly()).to_be_true();
		}
		Opened o;
		expect(pl::preset_load_scene().greyout_changes_instantly()).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(preset_load_scene_spec, preset_load_scene)
