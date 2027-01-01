/// @file
/// @brief The automation view under the menu: the facts about the root UI the menu and the knobs hold, read
///        again as the root, or the view's editor, changes while the menu is open; and the param the view follows as
///        the menu moves (`dispatchMenuTransitions`).
///
/// Runs over the real automation and instrument clip roots and guest on a fresh synth (`spec::make_synth_song`). The
/// root facts open the menu through the shortcut entry (`support/menu_over_root.h`); the retarget examples drive the
/// real `MenuScene` in a `Shell` of their own, with the automation view seated as the root, and drain the menu's
/// transition record after each tick as the guest's timer does.

#include "app/composition.h"
#include "app/guest.h"
#include "app/hosts.h"
#include "app/root_view.h"
#include "definitions_cxx.hpp"
#include "libdeluge/control_surface.h"
#include "model/action/action_logger.h"
#include "model/edits/clip_address_for.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_selection.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "ports/automation_view.h"
#include "ports/instrument_clip_view.h"
#include "ports/keyboard_root.h"
#include "ports/knob_focus.h"
#include "ports/menu_view_of.h"
#include "ports/root_answers.h"
#include "ports/shell_automation_glue.h"
#include "ports/view.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound_drum.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "support/held_gestures.h"
#include "support/root_input.h"
#include "support/root_view_is.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/root_kinds.h"
#include "ui/scenes/root_scene.h"
#include "util/menu_entry.h"
#include "util/sound_menu_open.h"

#include "support/global_guest_menu.h"
#include "support/menu_over_root.h"
#include "support/song_fixture.h"

#include "support/mocks/fake_surfaces.h"

#include "support/menu_context.h"
#include <cstddef>
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.instruments.classic.patch;
import deluge.ui.shell.gesture;
import deluge.ui.shell.profile;
import deluge.ui.shell.profiles.deluge;
import deluge.ui.shell.router;
import deluge.ui.shell.scene;
import deluge.ui.shell.shell;

namespace params = deluge::modulation::params;
namespace spec = deluge::ui::scenes::spec;
namespace menu = deluge::ui::scenes::menu;
namespace nodes = deluge::ui::scenes::menu::nodes;
using deluge::ui::scenes::menu_scene;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::Node;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
using deluge::ui::shell::Shell;
using spec::GlobalGuestGuard;
using spec::open_shortcut_over;
using spec::open_shortcut_over_automation;
using spec::UiStackGuard;

namespace {

/// The automation view on @p clip's overview, nothing selected.
void on_overview(InstrumentClip* clip) {
	automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
	clip->selectedParam.reset();
	// The view's scene opened on the clip, as the view opens it when it is the root.
	deluge::ui::scenes::automation::automation_scene().open(deluge::edits::clipAddressFor(*clip),
	                                                        &currentSong->project);
	deluge::ui::scenes::spec::stage({});
}

/// The automation view's editor on @p clip's LPF frequency.
void on_lpf_freq(InstrumentClip* clip) {
	(void)clip;
	automation_select_param(*deluge::bridge::pluginParamOf(params::Kind::Patched, params::LOCAL_LPF_FREQ), true);
}

/// Whether the automation view is on @p clip's param (@p kind, @p id), in its editor.
bool view_on(InstrumentClip* clip, params::Kind kind, int32_t id) {
	return automation_in_automation_editor() && deluge::bridge::runtimePairOf(clip->selectedParam).kind == kind
	       && deluge::bridge::runtimePairOf(clip->selectedParam).index == id;
}

/// The automation view in menu view on the LPF frequency, entered from the instrument clip view as the menu's CLIP
/// enters it: the clip view becomes the root beneath whatever menu is open.
void menu_view_from_clip_view() {
	deluge::app::seat_root_beneath(deluge::ui::scenes::root_kind::kInstrumentClip);
	automation_enter_menu_view(*deluge::bridge::pluginParamOf(params::Kind::Patched, params::LOCAL_LPF_FREQ), true);
}

/// The vibrato page's cable, LFO 1 onto pitch, in the view's numbering: its descriptor word.
constexpr int32_t kVibratoCable = static_cast<int32_t>(
    deluge::instruments::classic::patch::CableTarget::depth_of(params::LOCAL_PITCH_ADJUST, PatchSource::LfoGlobal1)
        .word);

constexpr uint8_t kKitX = 5, kKitY = 1;
constexpr uint8_t kMidiX = 5, kMidiY = 2;
constexpr uint8_t kSelectEncButtonX = 4, kSelectEncButtonY = 3;
constexpr uint8_t kBackX = 7, kBackY = 1;
constexpr uint8_t kShiftX = 8, kShiftY = 0;
constexpr uint8_t kSelectEncoder = 3;

/// @brief The real `MenuScene` in a `Shell` of its own over fake surfaces, with the automation view seated as the root
/// on a fresh
///        synth's clip, on its overview; every tick is followed by the guest's transition drain.
struct Rig {
	UiStackGuard ui_guard;
	spec::SongFixture song = spec::make_synth_song();
	deluge::ui::shell::SceneRegistry reg = deluge::ui::scenes::scene_registry();
	uitest::FakeSurfaceSet fake{deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()};
	Shell shell{fake, deluge::ui::scenes::deluge_profile(), reg, deluge::ui::shell::Services{},
	            deluge::ui::shell::ShellConfig{}};
	uint32_t now = 0;

	Rig() {
		on_overview(song.clip);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kAutomation);
		deluge::ui::scenes::automation::automation_scene().set_menu_view(false);
	}
	~Rig() {
		while (shell.stack().depth() > 0) {
			shell.stack().pop(SceneKind::Null);
		}
		menu_scene().reset_process_state();
	}
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;

	/// Open the menu at @p root, over the automation view.
	void open(const Node& root) {
		MenuContext ctx = spec::ctx_of(*song.song, deluge::gui::menuViewOf(song.clip), 0, false, false, false,
		                               /*kit_global_fx=*/false);
		ctx.root_view = deluge::ui::scenes::menu::RootView::Automation;
		ctx.root_greyout = MenuContext::RootGreyout::SpareSidebar;
		(void)menu::assign_node_ids(nodes::kAllRoots);
		menu_scene().open(root, ctx);
		shell.init(SceneId{SceneKind::FirstApp, menu::node_id(root)});
		tick();
	}
	/// One tick of the shell, then the guest's drain of the menu's transition record.
	void tick() {
		now += 10;
		shell.tick(now);
		deluge::gui::ui::dispatchMenuTransitions();
	}
	void button(uint8_t x, uint8_t y, bool on) {
		now += 200; // past the page buttons' 140 ms debounce
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(on ? 255 : 0)}, now);
	}
	/// A press and release of the button at (@p x, @p y), each followed by a tick.
	void press(uint8_t x, uint8_t y) {
		button(x, y, true);
		tick();
		button(x, y, false);
		tick();
	}
	/// A shift-held shortcut pad at (@p x, @p y).
	void shortcut(uint8_t x, uint8_t y) {
		button(kShiftX, kShiftY, true);
		now += 10;
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, x, y, 64}, now);
		tick();
		now += 10;
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, x, y, 0}, now);
		button(kShiftX, kShiftY, false);
		tick();
	}
	/// @p detents clicks of the select encoder.
	void turn(int16_t detents) {
		now += 10;
		shell.on_board_event(
		    DelugeInputEvent{DELUGE_EVENT_ENCODER, kSelectEncoder, 0, static_cast<int16_t>(detents * 2)}, now);
		tick();
	}
};

} // namespace

// clang-format off
describe automation_root_facts("the menu's root facts under the automation view", $ {
	it("are the automation view's overview at open", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		on_overview(fx.clip);
		expect(open_shortcut_over_automation(fx.clip, 8, 7)).to_be_true();
		const MenuContext& ctx = menu_scene().menu_context();
		expect(std::to_underlying(ctx.root_view)).to_equal(std::to_underlying(deluge::ui::scenes::menu::RootView::Automation));
		expect(std::to_underlying(ctx.root_view)).not_().to_equal(std::to_underlying(deluge::ui::scenes::menu::RootView::Keyboard));
		expect(ctx.root_greyout).to_equal(MenuContext::RootGreyout::SpareSidebar);
	});

	it("follow the view into its editor, for the menu's greyout and the knobs", _ {
		// `SoundEditor::getGreyoutColsAndRows` re-reads `automation_in_automation_editor()` every time
		// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`): the editor greys nothing.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		on_overview(fx.clip);
		expect(open_shortcut_over_automation(fx.clip, 8, 7)).to_be_true();
		on_lpf_freq(fx.clip);
		deluge::app::guest().refresh_root_facts();
		expect(menu_scene().menu_context().root_greyout).to_equal(MenuContext::RootGreyout::Nothing);
		expect(deluge::ui::scenes::root_facts_of(deluge::app::application().shell().stack()).automation_editor).to_equal(true);
		deluge::ui::test::root_input::tick();
		expect(deluge::app::application().shell().greyout().cols).to_equal(0u); // greys nothing
		expect(deluge::app::application().shell().greyout().rows).to_equal(0u);

	});

	it("follow a new root", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		on_overview(fx.clip);
		expect(open_shortcut_over_automation(fx.clip, 8, 7)).to_be_true();
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		deluge::app::guest().refresh_root_facts();
		const MenuContext& ctx = menu_scene().menu_context();
		expect(std::to_underlying(ctx.root_view)).not_().to_equal(std::to_underlying(deluge::ui::scenes::menu::RootView::Automation));
		expect(ctx.root_greyout).to_equal(MenuContext::RootGreyout::InstrumentClip);
	});
});

describe automation_retarget("the automation view follows the menu's param", $ {
	it("selects nothing on SELECT into a page focused on a setting, and retargets as the column buttons move", _ {
		// `handlePotentialParamMenuChange`: entering the LPF page lands on MODE, which is no param; KIT and MIDI move
		// the column onto frequency and resonance, each a param, and the view follows.
		Rig r;
		r.open(nodes::sound_filters);
		r.press(kSelectEncButtonX, kSelectEncButtonY);
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_mode);
		expect(automation_in_automation_editor()).to_be_false();
		r.press(kKitX, kKitY);
		expect(view_on(r.song.clip, params::Kind::Patched, params::LOCAL_LPF_FREQ)).to_be_true();
		r.press(kMidiX, kMidiY);
		expect(view_on(r.song.clip, params::Kind::Patched, params::LOCAL_LPF_RESONANCE)).to_be_true();
	});

	it("makes a Select turn on the view's param an undo step, and undoes it to the value before", _ {
		Rig r;
		r.open(nodes::sound_filters);
		r.press(kSelectEncButtonX, kSelectEncButtonY);
		r.press(kKitX, kKitY);
		expect(view_on(r.song.clip, params::Kind::Patched, params::LOCAL_LPF_FREQ)).to_be_true();
		const deluge::project::ParamAddress lpf{
		    .owner = deluge::project::OwnerId::instrument(*r.song.instrument->id()),
		    .space = deluge::project::ParamSpace::ENGINE,
		    .id = deluge::bridge::paramIdOf(params::Kind::Patched, params::LOCAL_LPF_FREQ),
		    .clip_id = r.song.clip->id()};
		const auto offset = [&] {
			const deluge::project::DocAutoParam* lane = r.song.song->project.read_param(lpf);
			return lane != nullptr ? std::optional{lane->clip_offset} : std::nullopt;
		};
		actionLogger.deleteAllLogs();
		// What the app's stack observer sends while the menu is up over the root (steps_allowed_by_ui): no step a
		// legacy menu write would open
		actionLogger.set_steps_allowed(false);
		const std::optional<int64_t> before = offset();
		r.turn(2);
		expect(offset()).not_().to_equal(before);
		expect(actionLogger.history_broken()).to_equal(false);
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		expect(offset()).to_equal(before);
		actionLogger.deleteAllLogs();
		actionLogger.set_steps_allowed(true);
	});

	it("returns the view to its overview on BACK from a param to a list", _ {
		Rig r;
		r.open(nodes::sound_filters);
		r.press(kSelectEncButtonX, kSelectEncButtonY);
		r.press(kKitX, kKitY);
		expect(automation_in_automation_editor()).to_be_true();
		r.press(kBackX, kBackY);
		expect(menu_scene().focused()).to_equal(&nodes::sound_filters);
		expect(automation_in_automation_editor()).to_be_false();
	});

	it("retargets on a shortcut, onto the param the menu was already on too", _ {
		Rig r;
		r.open(nodes::sound_filters);
		r.shortcut(8, 7);
		expect(view_on(r.song.clip, params::Kind::Patched, params::LOCAL_LPF_FREQ)).to_be_true();
		on_lpf_freq(r.song.clip);
		r.song.clip->selectedParam = deluge::bridge::pluginParamOf(params::Kind::Patched, params::LOCAL_HPF_FREQ); // the view moved on by itself
		r.shortcut(8, 7);
		expect(view_on(r.song.clip, params::Kind::Patched, params::LOCAL_LPF_FREQ)).to_be_true();
	});

	it("selects a cable from its page", _ {
		Rig r;
		r.open(nodes::sound_filters);
		r.shortcut(6, 2);
		expect(view_on(r.song.clip, params::Kind::PatchCable, kVibratoCable)).to_be_true();
		expect(r.song.clip->lastSelectedPatchSource).to_equal(PatchSource::LfoGlobal1);
	});

	it("leaves the view on its param when BACK leaves the menu", _ {
		// `exitCompletely` sends nothing: the view stays where the menu left it (copied quirk).
		Rig r;
		r.open(nodes::sound_filters);
		r.shortcut(8, 7);
		expect(view_on(r.song.clip, params::Kind::Patched, params::LOCAL_LPF_FREQ)).to_be_true();
		r.press(kBackX, kBackY);
		expect(r.shell.stack().depth()).to_equal(size_t(0));
		expect(view_on(r.song.clip, params::Kind::Patched, params::LOCAL_LPF_FREQ)).to_be_true();
	});

	it("does not retarget on a select turn", _ {
		Rig r;
		r.open(nodes::sound_filters);
		r.shortcut(8, 7);
		r.song.clip->selectedParam = deluge::bridge::pluginParamOf(params::Kind::Patched, params::LOCAL_HPF_FREQ);
		r.turn(1);
		expect(view_on(r.song.clip, params::Kind::Patched, params::LOCAL_HPF_FREQ)).to_be_true();
	});

	it("does nothing over another root", _ {
		Rig r;
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		r.open(nodes::sound_filters);
		r.shortcut(8, 7);
		expect(r.song.clip->selectedParam).not_().to_have_value();
	});
});
describe automation_menu_view("CLIP, X_ENC and KEYBOARD reach the automation view from the menu", $ {
	it("enters the view on the menu's param in menu view on CLIP, and leaves it on a second CLIP", _ {
		// `Automation::buttonAction`'s CLIP arm, on a horizontal page's param column.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		on_overview(fx.clip);
		deluge::ui::scenes::automation::automation_scene().set_menu_view(false);
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 7)).to_be_true();
deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Clip, true);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Clip, false);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		expect(automation_on_menu_view()).to_be_true();
		expect(view_on(fx.clip, params::Kind::Patched, params::LOCAL_LPF_FREQ)).to_be_true();
		expect(std::to_underlying(menu_scene().menu_context().root_view)).to_equal(std::to_underlying(deluge::ui::scenes::menu::RootView::Automation));
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Clip, true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip});
		expect(automation_on_menu_view()).to_be_false();
		expect(std::to_underlying(menu_scene().menu_context().root_view)).not_().to_equal(std::to_underlying(deluge::ui::scenes::menu::RootView::Automation));
	});

	it("leaves CLIP on an item with no param to the menu", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		on_overview(fx.clip);
		deluge::ui::scenes::automation::automation_scene().set_menu_view(false);
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 5)).to_be_true(); // LPF MODE, a setting
deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Clip, true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip});
		expect(automation_on_menu_view()).to_be_false();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Clip, false);
	});

	it("gives X_ENC on a param to the view under it, and not over another root", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		on_overview(fx.clip);
		expect(open_shortcut_over_automation(fx.clip, 8, 7)).to_be_true();
		using deluge::ui::shell::Gesture;
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::XEnc, true);
		expect(deluge::ports::view::held(Gesture::XEncoderHeld)).to_be_true(); // the view under the menu holds it
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::XEnc, false);
		expect(deluge::ports::view::held(Gesture::XEncoderHeld)).to_be_false();
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::XEnc, true);
		// Not the automation view's off its root.
		expect(deluge::ui::scenes::automation::automation_scene().gestures().has(Gesture::XEncoderHeld)).to_be_false();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::XEnc, false);
	});

	it("leaves menu view for the keyboard on KEYBOARD", _ {
		// `SoundEditor::buttonAction`'s KEYBOARD arm over the automation view.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		on_overview(fx.clip);
		expect(open_shortcut_over_automation(fx.clip, 8, 7)).to_be_true();
		menu_view_from_clip_view();
		fx.clip->onAutomationClipView = true;
		deluge::ui::scenes::spec::stage({});
deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Keyboard, true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kKeyboard});
		expect(automation_on_menu_view()).to_be_false();
		expect(fx.clip->onAutomationClipView).to_be_false();
		expect(std::to_underlying(menu_scene().menu_context().root_view)).to_equal(std::to_underlying(deluge::ui::scenes::menu::RootView::Keyboard));
	});

	it("leaves KEYBOARD to the sound editor's own arm, over every root", _ {
		// `SoundEditor::buttonAction`'s KEYBOARD arm covers the clip view, the keyboard screen and the automation view
		// alike (`forwardMenuViewButton`); the automation item's forward takes only CLIP and X_ENC.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 7)).to_be_true();
		deluge::ui::scenes::spec::stage({});
		expect(deluge::gui::ui::forwardAutomationButton(deluge::ui::shell::ButtonId::Keyboard, true).has_value()).to_be_false();
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip});
	});

	it("in menu view, swaps back on a shortcut and on a move to another param, and stays on BACK out", _ {
		// `Automation::buttonAction`'s SELECT arm in menu view returns to the UI CLIP left, for a shortcut (even to the
		// same param) and any move onto a param; BACK out of the menu sends nothing (copied quirk).
		{
			Rig r;
			menu_view_from_clip_view();
			r.open(nodes::sound_filters);
			r.shortcut(8, 7);
			expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip});
			expect(automation_on_menu_view()).to_be_false();
		}
		{
			Rig r;
			menu_view_from_clip_view();
			r.open(nodes::sound_filters);
			r.press(kSelectEncButtonX, kSelectEncButtonY); // onto MODE, no param: nothing
			expect(automation_on_menu_view()).to_be_true();
			r.press(kKitX, kKitY); // onto frequency
			expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip});
		}
		{
			Rig r;
			menu_view_from_clip_view();
			r.open(nodes::sound_filters);
			r.press(kSelectEncButtonX, kSelectEncButtonY);
			r.press(kBackX, kBackY);
			r.press(kBackX, kBackY);
			expect(r.shell.stack().depth()).to_equal(size_t(0));
			expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
			expect(automation_on_menu_view()).to_be_true();
		}
		deluge::ui::scenes::automation::automation_scene().set_menu_view(false);
	});
});
describe automation_encoders("the knobs and encoders under the menu", $ {
	it("turns a gold knob into the view's param in its editor", _ {
		// `SoundEditor::modEncoderAction` hands the turn to the view, which edits its selected param (HPF frequency, no
		// knob's) rather than the knob's own.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		on_overview(fx.clip);
		expect(open_shortcut_over_automation(fx.clip, 9, 7)).to_be_true();
		deluge::ports::focus_knobs_on(fx.clip); // as the clip view leaves it
		automation_select_param(*deluge::bridge::pluginParamOf(params::Kind::Patched, params::LOCAL_HPF_FREQ), true);
		expect(deluge::gui::ui::automationEditorTakesKnobs()).to_be_true();
		PatchedParamSet& patched = *fx.clip->paramManager.getPatchedParamSet();
		const int32_t before = deluge::players::shownValue(patched, params::LOCAL_HPF_FREQ);
deluge::ui::test::root_input::gold(1, 8);
		expect(deluge::players::shownValue(patched, params::LOCAL_HPF_FREQ)).not_().to_equal(before);
	});

	it("leaves the gold knobs to the menu's knobs on the view's overview", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		on_overview(fx.clip);
		expect(open_shortcut_over_automation(fx.clip, 9, 7)).to_be_true();
		deluge::ports::focus_knobs_on(fx.clip); // as the clip view leaves it
		expect(deluge::gui::ui::automationEditorTakesKnobs()).to_be_false();
		PatchedParamSet& patched = *fx.clip->paramManager.getPatchedParamSet();
		const int32_t before = deluge::players::shownValue(patched, params::LOCAL_HPF_FREQ);
deluge::ui::test::root_input::gold(1, 8);
		expect(deluge::players::shownValue(patched, params::LOCAL_HPF_FREQ)).to_equal(before);
	});

	it("passes a vertical turn to the root, and keeps it with SHIFT held", _ {
		// `SoundEditor::verticalEncoderAction`: the root's, unless SHIFT or X_ENC is held.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		deluge::ui::scenes::spec::stage({});
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		(void)deluge::app::open_root_view(deluge::ui::scenes::root_kind::kInstrumentClip); // the scene holds the clip, whose rows the turn scrolls
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 7)).to_be_true();
		const int32_t before = fx.clip->yScroll;
		deluge::ui::test::root_input::vertical(1);
		expect(fx.clip->yScroll).not_().to_equal(before);
		const int32_t moved = fx.clip->yScroll;
		{
			spec::ShiftHeld shift;
			deluge::ui::test::root_input::vertical(1);
		}
		expect(fx.clip->yScroll).to_equal(moved);
	});
});
describe automation_sound_menu("the root views see the menu scene as the sound menu", $ {
	it("reads the menu scene over the automation view as the open sound menu, and not once it is gone", _ {
		spec::SongFixture fx = spec::make_synth_song();
		on_overview(fx.clip);
		{
			GlobalGuestGuard guest_guard;
			UiStackGuard ui_guard;
			expect(open_shortcut_over_automation(fx.clip, 8, 7)).to_be_true();
			expect(deluge::gui::ui::soundMenuOpen()).to_be_true();
			expect(deluge::gui::ui::soundMenuOpen()).to_be_true();
		}
		expect(deluge::gui::ui::soundMenuOpen()).to_be_false();
	});

	it("takes a kit's context from the menu open over it, not from the clip's affect-entire", _ {
		// `AutomationView::getAffectEntire`: in a kit's sound menu, the kit's effects menu reads as affect-entire and
		// a row's menu as not, whatever the clip says -- so a row's shortcut, then CLIP, edits the row.
		spec::SongFixture fx = spec::make_kit_song();
		(void)spec::add_drum<SoundDrum>(fx);
		on_overview(fx.clip);
		fx.clip->affectEntire = true;
		{
			GlobalGuestGuard guest_guard;
			UiStackGuard ui_guard;
			(void)menu::assign_node_ids(nodes::kAllRoots);
			deluge::app::seat_root(deluge::ui::scenes::root_kind::kAutomation);
			expect(deluge::gui::ui::openMenuAtShortcut(fx.clip, 8, 7, false, false, false, /*kitGlobalFx=*/false))
			    .to_be_true();
			expect(deluge::ports::root_affect_entire()).to_be_false();
		}
		{
			GlobalGuestGuard guest_guard;
			UiStackGuard ui_guard;
			fx.clip->affectEntire = false;
			(void)menu::assign_node_ids(nodes::kAllRoots);
			deluge::app::seat_root(deluge::ui::scenes::root_kind::kAutomation);
			expect(deluge::gui::ui::openMenuAtShortcut(fx.clip, 8, 7, false, false, false, /*kitGlobalFx=*/true))
			    .to_be_true();
			expect(deluge::ports::root_affect_entire()).to_be_true();
		}
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kAutomation);
		expect(deluge::ports::root_affect_entire()).to_be_false(); // the clip's again
		deluge::app::take_down_uis();
	});
});
// clang-format on

DELUGE_SPEC(automation_retarget_spec, automation_root_facts, automation_retarget, automation_menu_view,
            automation_encoders, automation_sound_menu)
