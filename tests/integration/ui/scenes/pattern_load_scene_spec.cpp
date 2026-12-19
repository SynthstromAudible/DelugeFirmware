/// @file
/// @brief The pattern load browser over a fake loader, for what the differential cannot pin down: each row's title and
///        LEDs, what the scene asks the loader and when, the mode's popup, PLAY, a paste closing it, BACK and the
///        sidebar undoing the visit, deletion and the selection it moves, and input refused under a UI mode. Through
///        the app's catalogue, on `tests/fixtures/card-pattern.card`.

#include "support/fake_song_ports.h"
#include "support/pattern_card.h"

#include "base/notify/notice_queue.h"
#include "fakes.h"
#include "gui/l10n/strings.h"
#include "gui/ui/shell_host/lister.h"
#include "ui/scenes/bind/ports/card_actions.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/pattern_load.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/pattern_load/pattern_load_scene.h"
#include "ui/scenes/profile.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/pattern_load.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/menu/context.h"
#include <optional>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace pt = deluge::ui::scenes::pattern_load;
namespace cm = deluge::ui::scenes::context_menu;
namespace fx = deluge::ui::scenes::spec;
using deluge::ui::shell::Action;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::Result;
using deluge::ui::shell::UiEvent;
using fx::FakePatternLoad;

/// @brief The pattern load browser opened over a fake loader, as the host opens it, with the opening listing landed.
struct Opened {
	/// A lister the next fixture binds in place of the host's, which lands at once: one that holds the opening listing
	/// out. Reset by each fixture.
	inline static deluge::ui::scenes::bind::Lister* held_lister = nullptr;
	FakePatternLoad load;
	bind::test::RecordingCardActions cards;
	const deluge::ui::shell::InputLowering lowering{deluge::ui::scenes::deluge_profile(), {}};
	explicit Opened(bind::PatternRow row = bind::PatternRow::Melodic, bind::PasteMode mode = bind::PasteMode::Plain) {
		fx::write_card();
		drain();
		load.bound_row = row;
		load.bound_mode = mode;
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.lister = held_lister != nullptr ? held_lister : &deluge::gui::shell_host::lister();
		ctx.ports.pattern_load = &load;
		ctx.ports.card_actions = &cards;
		pt::pattern_load_scene().open(ctx);
		(void)pt::pattern_load_scene().on_enter(deluge::ui::shell::SceneId{pt::kPatternLoadSceneKind, 0});
		(void)pt::pattern_load_scene().after_render(); // the opening listing, run inline, lands
	}
	~Opened() { pt::pattern_load_scene().on_exit(); }
	Opened(const Opened&) = delete;
	Opened& operator=(const Opened&) = delete;

	/// @brief Empty the notice queue.
	static void drain() {
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
	}

	Result send(UiEvent event, bool shift = false) {
		const deluge::ui::shell::UiContext ctx{
		    lowering.held(), lowering.held_pads(), shift, false, 0, lowering.profile(), &lowering};
		return pt::pattern_load_scene().handle(event, ctx);
	}
	Result press(ButtonId b, bool on = true, bool shift = false) {
		return send(UiEvent{.kind = UiEvent::Kind::Button, .on = on, .button = b}, shift);
	}
	Result click(ButtonId b) {
		(void)press(b, true);
		return press(b, false);
	}
	Result turn(int8_t delta) {
		return send(UiEvent{
		    .kind = UiEvent::Kind::Encoder, .encoder = deluge::ui::widgets::core::EncoderRole::Select, .delta = delta});
	}
	Result pad(uint8_t x, uint8_t y, uint8_t velocity) {
		return send(UiEvent{.kind = UiEvent::Kind::Pad, .x = x, .y = y, .velocity = velocity, .on = velocity > 0});
	}
};

/// @return Whether @p r takes the browser down.
bool closes(const Result& r) {
	for (const Action& a : r.actions) {
		if (a.kind == Action::Kind::Remove && a.pop_to == pt::kPatternLoadSceneKind) {
			return true;
		}
	}
	return false;
}

/// @return Whether @p r redraws the whole screen.
bool repaints(const Result& r) {
	for (const Action& a : r.actions) {
		if (a.kind == Action::Kind::RepaintAll) {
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

/// @return The popup string @p r asks the shell to show, or -1.
int popup_of(const Result& r) {
	for (const Action& a : r.actions) {
		if (a.kind == Action::Kind::Popup) {
			return a.popup_string;
		}
	}
	return -1;
}

/// @return Whether a popup notice of @p text is queued, the queue emptied.
bool popup_queued(deluge::l10n::String text) {
	bool seen = false;
	deluge::base::notify::Notice n;
	while (deluge::base::notify::notices().pop(n)) {
		seen =
		    seen || (n.kind == deluge::base::notify::Notice::Kind::Text && n.string_id == static_cast<uint16_t>(text));
	}
	return seen;
}

/// @return How the LED @p b is lit in the browser's frame: "blink", "on", "off" or "" when the browser leaves it.
std::string led_of(ButtonId b) {
	deluge::ui::widgets::core::LedFrame frame;
	pt::pattern_load_scene().leds(frame);
	for (const auto& [id, led] : frame.entries()) {
		if (id == static_cast<deluge::ui::widgets::core::LedId>(b)) {
			using Kind = deluge::ui::widgets::core::LedState::Kind;
			return led.kind == Kind::On ? "on" : (led.kind == Kind::Off ? "off" : "blink");
		}
	}
	return "";
}

const std::string kPat000 = "preview(PATTERNS/MELODIC/PAT000.XML)";

} // namespace

// clang-format off
describe pattern_load_scene("the pattern load browser", $ {
	it("shows the screen beneath until its folder lands, then appears whole", _ {
		deluge::ui::scenes::bind::test::FakeLister held;
		Opened::held_lister = &held;
		Opened o;
		Opened::held_lister = nullptr;
		expect(pt::pattern_load_scene().oled_transparent(deluge::ui::shell::SurfaceRole::Main)).to_be_true();
		expect(pt::pattern_load_scene().greyout_mask().cols).to_equal(uint32_t{0});
		held.land("PATTERNS/MELODIC", {{"PAT000.XML", false}});
		(void)pt::pattern_load_scene().after_render();
		expect(pt::pattern_load_scene().oled_transparent(deluge::ui::shell::SurfaceRole::Main)).to_be_false();
	});

	it("defers input while its folder lists, and takes it once the folder lands", _ {
		deluge::ui::scenes::bind::test::FakeLister held;
		Opened::held_lister = &held;
		Opened o;
		Opened::held_lister = nullptr;
		expect(pt::pattern_load_scene().defers_input()).to_be_true();
		held.land("PATTERNS/MELODIC", {{"PAT000.XML", false}});
		(void)pt::pattern_load_scene().after_render();
		expect(pt::pattern_load_scene().defers_input()).to_be_false();
	});

	it("names each row by its title and folder, blinking LOAD and BACK with SAVE off", _ {
		expect(std::string{pt::descriptor(bind::PatternRow::Melodic).title}).to_equal(std::string{"Load Pattern"});
		expect(std::string{pt::descriptor(bind::PatternRow::Kit).title}).to_equal(std::string{"Load Kit Pattern"});
		expect(std::string{pt::descriptor(bind::PatternRow::Drum).default_dir}).to_equal(std::string{"PATTERNS/RHYTHMIC/DRUM"});
		Opened o;
		expect(led_of(ButtonId::Load)).to_equal(std::string{"blink"});
		expect(led_of(ButtonId::Back)).to_equal(std::string{"blink"});
		expect(led_of(ButtonId::Save)).to_equal(std::string{"off"});
		expect(pt::pattern_load_scene().greyout_mask().cols).to_equal(uint32_t{0b11});
	});

	it("begins the visit and previews the pattern the opening listing lands on, as main does", _ {
		Opened o;
		expect(o.load.calls.at(0)).to_equal(std::string{"begin"});
		expect(o.load.calls.back()).to_equal(kPat000);
	});

	it("says the paste mode as it opens", _ {
		Opened o{bind::PatternRow::Melodic, bind::PasteMode::NoScaling};
		expect(popup_queued(deluge::l10n::String::STRING_FOR_PATTERN_NOSCALING)).to_be_true();
		Opened other{bind::PatternRow::Melodic, bind::PasteMode::NoOverwrite};
		expect(popup_queued(deluge::l10n::String::STRING_FOR_PATTERN_NOOVERWRITE)).to_be_true();
	});

	it("previews nothing on a turn, telling the loader the selection moved", _ {
		Opened o;
		const std::size_t before = o.load.calls.size();
		(void)o.turn(1);
		expect(o.load.calls.size()).to_equal(before + 1);
		expect(o.load.calls.back()).to_equal(std::string{"scrolled"});
	});

	it("previews the selected pattern on PLAY's press with PREVIEW, and sounds it on press and release", _ {
		Opened o;
		o.load.calls.clear();
		const Result down = o.press(ButtonId::Play, true);
		expect(popup_of(down)).to_equal(static_cast<int>(deluge::l10n::String::STRING_FOR_PATTERN_PREVIEW));
		(void)o.press(ButtonId::Play, false);
		expect(o.load.calls).to_equal(std::vector<std::string>{kPat000, "audition", "audition"});
	});

	it("only sounds on PLAY over a folder", _ {
		Opened o;
		(void)o.turn(3);
		o.load.calls.clear();
		(void)o.click(ButtonId::Play);
		expect(o.load.calls).to_equal(std::vector<std::string>{"audition", "audition"});
	});

	it("pastes the selected pattern on Select and closes; goes into a folder", _ {
		Opened o;
		expect(closes(o.click(ButtonId::SelectEnc))).to_be_true();
		bool pasted = false;
		for (const std::string& c : o.load.calls) {
			pasted = pasted || c == "paste(PATTERNS/MELODIC/PAT000.XML)";
		}
		expect(pasted).to_be_true();
		Opened deeper;
		(void)deeper.turn(3);
		expect(closes(deeper.click(ButtonId::SelectEnc))).to_be_false();
		(void)pt::pattern_load_scene().after_render();
		expect(std::string{pt::pattern_load_scene().current_dir()}).to_equal(std::string{"PATTERNS/MELODIC/ZGROOVES"});
	});

	it("undoes the visit and closes on BACK in the pattern folder; goes up from deeper", _ {
		Opened o;
		expect(closes(o.press(ButtonId::Back, true))).to_be_true();
		expect(o.load.calls.back()).to_equal(std::string{"cancel_preview"});
		bool undone = false;
		for (const std::string& c : o.load.calls) {
			undone = undone || c == "undo_all";
		}
		expect(undone).to_be_true();
		Opened deeper;
		(void)deeper.turn(3);
		(void)deeper.click(ButtonId::SelectEnc);
		(void)pt::pattern_load_scene().after_render();
		expect(closes(deeper.press(ButtonId::Back, true))).to_be_false();
	});

	it("undoes the visit and closes on a sidebar pad, as BACK in the pattern folder does", _ {
		Opened o;
		expect(closes(o.pad(16, 0, 64))).to_be_true();
		bool undone = false;
		for (const std::string& c : o.load.calls) {
			undone = undone || c == "undo_all";
		}
		expect(undone).to_be_true();
	});

	it("offers DELETE for a file on Shift+SAVE and refuses a folder", _ {
		Opened o;
		expect(pushes_menu(o.press(ButtonId::Save, true, true))).to_be_true();
		Opened folder;
		(void)folder.turn(3);
		expect(popup_of(folder.press(ButtonId::Save, true, true)))
		    .to_equal(static_cast<int>(deluge::l10n::String::STRING_FOR_FOLDERS_CANNOT_BE_DELETED_ON_THE_DELUGE));
	});

	it("tells the loader the selection moved when the selected pattern is deleted, and redraws", _ {
		Opened o;
		o.load.calls.clear();
		pt::pattern_load_scene().file_delete_done("PATTERNS/MELODIC/PAT000.XML", deluge::ui::scenes::bind::FileDeleteOutcome::Removed);
		expect(o.load.calls).to_equal(std::vector<std::string>{"scrolled"});
		expect(pt::pattern_load_scene().next_timer().value_or(1)).to_equal(uint32_t{0});
		expect(repaints(pt::pattern_load_scene().after_render())).to_be_true();
		expect(std::string{pt::pattern_load_scene().entered_text()}).to_equal(std::string{"PAT001"});
		pt::pattern_load_scene().file_delete_done("PATTERNS/MELODIC/OTHER.XML", deluge::ui::scenes::bind::FileDeleteOutcome::Removed);
		expect(o.load.calls.size()).to_equal(std::size_t{1});
	});

	it("takes no BACK, Select, turn or deletion while a UI mode is set beneath", _ {
		Opened o;
		o.load.mode_set = true;
		const std::size_t before = o.load.calls.size();
		expect(closes(o.press(ButtonId::Back, true))).to_be_false();
		expect(closes(o.click(ButtonId::SelectEnc))).to_be_false();
		(void)o.turn(1);
		expect(pushes_menu(o.press(ButtonId::Save, true, true))).to_be_false();
		expect(o.load.calls.size()).to_equal(before);
	});

	it("drops a preview still out as it closes", _ {
		Opened o;
		(void)o.click(ButtonId::Play);
		pt::pattern_load_scene().on_exit();
		expect(o.load.in_flight()).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(pattern_load_scene_spec, pattern_load_scene)
