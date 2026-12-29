/// @file
/// @brief `ContextMenuScene` -- the one scene that replaces legacy's `gui::ContextMenu` hierarchy
///        -- driven through a real `Shell` over `uitest::FakeSurfaceSet`.
///
/// Three parts: the `Descriptor` table (main's five reset confirmations and the other context menus as data), the
/// window rule, and the scene's behaviour (`selectEncoderAction` / `buttonAction` / `padAction` /
/// `setupAndCheckAvailability` / `getGreyoutColsAndRows`).
///
/// A reset is checked by what it leaves behind, run from `kPerturbed` (`support/reset_witness.h`).
/// `tests/unit/ui/widgets/option_window_spec.cpp` checks the window at option counts and positions no shipped
/// descriptor reaches.
///
/// @note The spec may include `gui/`; the library may not. Same rule `menu_scene_spec.cpp` and
///       `rename_scene_spec.cpp` run under.

#include "app/composition.h"
#include "definitions_cxx.hpp"
#include "gui/ui/menu_view_of.h"
#include "gui/ui/shell_action_dispatch.h"
#include "hid/display/screensaver.h"
#include "libdeluge/board.h"
#include "libdeluge/control_surface.h"
#include "ports/host_ports.h"
#include "project/lane_write_scope.h"
#include "project/owner_key.h"
#include "project/song.h"
#include "support/printers/pitch_class_set_printer.h"
#include "support/scale_presets.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"

#include "base/notify/notice_queue.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"

#include "base/error.h"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "hid/display/oled_canvas/canvas.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "storage/flash_storage.h"

#include "support/host_flash.h"
#include "support/popup_capture.h"
#include "support/reset_witness.h"
#include "support/song_fixture.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/oled/frame.h"
#include "unit/ui/widgets/support/frames.h"

#include "fakes.h"

#include "support/mocks/fake_surfaces.h"
#include "support/printers/context_menu_printer.h"

#include "support/matchers/address_of.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "support/menu_context.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.music.core;

using namespace deluge::ui::scenes;
using deluge::l10n::String;
using deluge::ui::scenes::context_menu::context_menu_scene;
using deluge::ui::scenes::context_menu::ContextMenuScene;
using deluge::ui::scenes::context_menu::Descriptor;
using deluge::ui::scenes::context_menu::DescriptorId;
using deluge::ui::scenes::context_menu::Selection;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::shell::BoardProfile;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::ButtonSet;
using deluge::ui::shell::Result;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
using deluge::ui::shell::Shell;
using deluge::ui::shell::ShellConfig;
using deluge::ui::shell::SurfaceRole;
using deluge::ui::shell::UiContext;
using deluge::ui::shell::UiEvent;

namespace {

using deluge::test::matchers::address_of;

/// `Action` unqualified is the model's own undo `Action`; the shell's is a different type with the
/// same name (`rename_scene_spec.cpp` makes the same alias for the same reason).
using ShellAction = deluge::ui::shell::Action;

/// @brief Per-example reset of the process-global state this spec touches: the menu's rows, the notice queue, and the
/// panel globals main's confirmation window was drawn under (`support/reset_witness.h`).
void reset_globals() {
	menu_scene().reset_process_state(); // each example starts with the rows a boot has
	deluge::base::notify::Notice discard;
	while (deluge::base::notify::notices().pop(discard)) {}
	spec::reset::pin_panel_globals();
}

/// @brief A 128x64 single-panel board, so the same scene can be recorded at the other shipped
///        panel geometry.
constexpr DelugeDisplayDesc kDisplays64[] = {{128, 64, 0}};

/// Board encoder indices and matrix coordinates (`ui/shell/profiles/deluge.cpp`).
constexpr uint8_t kSelectEncoder = 3;
constexpr uint8_t kSelectEncButtonX = 4, kSelectEncButtonY = 3;

/// @brief An opaque scene that declares no LED and does nothing: what goes over a menu and comes off again.
constexpr SceneKind kBlinklessKind = static_cast<SceneKind>(static_cast<uint8_t>(SceneKind::FirstApp) + 30);

class BlinklessScene final : public deluge::ui::shell::Scene {
public:
	SceneKind kind() const override { return kBlinklessKind; }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }
	void render_oled(deluge::ui::shell::SurfaceRole, deluge::ui::widgets::oled::OledFrame&) override {}
};

/// @brief The application's registry with the blinkless scene added.
deluge::ui::shell::SceneRegistry registry_with_blinkless() {
	static BlinklessScene scene;
	static const std::array<deluge::ui::shell::Scene*, deluge::ui::shell::kMaxSceneKinds> table = [] {
		std::array<deluge::ui::shell::Scene*, deluge::ui::shell::kMaxSceneKinds> t{};
		const auto app = scene_registry().by_kind;
		for (size_t i = 0; i < app.size() && i < t.size(); i++) {
			t[i] = app[i];
		}
		t[static_cast<size_t>(kBlinklessKind)] = &scene;
		return t;
	}();
	return deluge::ui::shell::SceneRegistry{std::span<deluge::ui::shell::Scene* const>{table}};
}

/// @brief A `Shell` over `FakeSurfaceSet` with the application's own scene registry installed.
struct Rig {
	const BoardProfile& profile;
	deluge::ui::shell::SceneRegistry reg = registry_with_blinkless();
	uitest::FakeSurfaceSet fake;
	Shell shell{fake, profile, reg, deluge::ui::shell::Services{}, ShellConfig{}};

	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;

	/// @brief Tear the stack down, so every scene's `on_exit` always runs.
	///
	/// `ContextMenuScene` is a process singleton (`ui/shell/scene.h`'s `SceneState` cache): an example
	/// that left it -- or anything pushed above it -- on the stack would make the NEXT example's
	/// `on_enter` see stale state instead of a fresh one, the cross-contamination
	/// `support/recorder_scene_fixtures.h`'s `~Rig` was written to stop (a leaked recorder there makes the next
	/// `on_enter` refuse outright and fails every later example). Popping
	/// unconditionally means every example starts from the same place whatever the one before it did.
	~Rig() {
		while (shell.stack().depth() > 0) {
			shell.stack().pop(SceneKind::Null);
		}
		menu_scene().reset_process_state(); // each example starts with the rows a boot has
	}

	explicit Rig(const DelugeBoard& board = deluge::ui::shell::kDelugeBoard, const BoardProfile& p = deluge_profile())
	    : profile(p), fake(board, p) {}

	/// @brief Open the context menu directly on @p id, over @p ctx.
	void open(const MenuContext& ctx, DescriptorId id) {
		context_menu_scene().open(ctx);
		shell.init(SceneId{context_menu::kContextMenuSceneKind, static_cast<uint16_t>(id)});
	}

	void tick(uint32_t at) { shell.tick(at); }
	void button(uint8_t x, uint8_t y, bool on, uint32_t at) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(on ? 255 : 0)}, at);
	}
};

const ShellAction* find_action(const Result& r, ShellAction::Kind k) {
	for (const ShellAction& a : r.actions) {
		if (a.kind == k) {
			return &a;
		}
	}
	return nullptr;
}

bool has_action(const Result& r, ShellAction::Kind k) {
	return find_action(r, k) != nullptr;
}

/// @brief A menu context with the host's ports and nothing else: what a reset needs to reach the app.
MenuContext host_context() {
	MenuContext ctx{};
	ctx.ports = deluge::ports::host_ports();
	return ctx;
}

MenuContext context_of(spec::SongFixture& f) {
	return spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false,
	                    /*kit_global_fx=*/false);
}

using spec::reset::kPerturbed;
using spec::reset::ResetWitness;
using spec::reset::restore;
using spec::reset::witness;

} // namespace

// clang-format off
describe cm_descriptors("scenes::context_menu descriptor table", $ {
	it("covers exactly the context menus something opens, and no others", _ {
		// The five `reset_settings::Reset` menu items (`origin/main:src/deluge/gui/ui/menus.cpp`),
		// `audio_clip::AudioSourceSelector`, the sample browser's three, the song menus the app opens through
		// `gui::ui::openSongMenu`, the save browser's OVERWRITE and OPTIONS, the preset load browser's LOAD PRESET, the
		// session's CLIP SETTINGS (`gui::ui::openClipSettings`) with its CLIP MODE, and #5425's Reset Param Values (the
		// Actions menus' `menu_item::ResetParamValues`) -- and nothing else. See the note on
		// `DescriptorId`.
		expect(static_cast<int>(DescriptorId::Count)).to_equal(21);
	});

	it("lists the song's active scales under SCALE, opening on the current one, as main's SelectScale does", _ {
		const Descriptor& d = context_menu::descriptor(DescriptorId::SelectScale);
		expect(static_cast<int>(d.title)).to_equal(static_cast<int>(String::STRING_FOR_SCALE));
		expect(d.options.size()).to_equal(size_t{deluge::test::preset_count() + 1});
		expect(static_cast<int>(d.options.back())).to_equal(static_cast<int>(String::STRING_FOR_USER_SCALE));
		deluge::project::Song model;
		model.scale.key.mode = deluge::test::preset_steps("dorian");
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed
			model.settings.write()->disabled_scales.add(deluge::test::preset("dorian")); // listed anyway: the current one
			model.settings.write()->disabled_scales.add(deluge::test::preset("lydian"));
		}
		MenuContext ctx{};
		ctx.model = &model;
		std::array<uint8_t, context_menu::kMaxOptions> listed{};
		const size_t count = d.options_now(ctx, listed);
		// every preset but lydian, and no user scale: the song has none
		expect(count).to_equal(size_t{deluge::test::preset_count() - 1});
		expect(std::ranges::count(std::span{listed.data(), count}, static_cast<uint8_t>(deluge::music::built_in_scales().index_of(deluge::test::preset("lydian")))))
		    .to_equal(std::ptrdiff_t{0});
		expect(static_cast<int>(listed[d.initial_option(ctx)])).to_equal(static_cast<int>(deluge::music::built_in_scales().index_of(deluge::test::preset("dorian"))));
		model.scale.user_scale_notes = deluge::music::PitchClassSet{0, 1, 4, 7};
		expect(d.options_now(ctx, listed)).to_equal(size_t{deluge::test::preset_count()});
	});

	it("sets the chosen scale through the song actions port, and closes", _ {
		deluge::ui::scenes::bind::test::RecordingSongActions actions;
		MenuContext ctx{};
		ctx.ports.song_actions = &actions;
		const Descriptor& d = context_menu::descriptor(DescriptorId::SelectScale);
		const auto blues = static_cast<uint8_t>(deluge::music::built_in_scales().index_of(deluge::test::preset("blues")));
		expect(d.accept(ctx, blues)).to_equal(context_menu::AfterAccept::Close);
		expect(actions.scales).to_equal(std::vector<deluge::music::ScaleChoice>{deluge::test::preset("blues")});
	});

	it("gives LOAD PRESET main's heading and its one option, CLONE, as a loading menu accepted on LOAD", _ {
		// `context_menu::LoadInstrumentPreset` (`origin/main:src/deluge/gui/context_menu/load_instrument_preset.cpp`), a `ContextMenuForLoading`.
		const Descriptor& load = context_menu::descriptor(DescriptorId::LoadPreset);
		expect(static_cast<int>(load.title)).to_equal(static_cast<int>(String::STRING_FOR_LOAD_PRESET));
		expect(load.options.size()).to_equal(size_t(1));
		expect(static_cast<int>(load.options.empty() ? String{} : load.options[0])).to_equal(static_cast<int>(String::STRING_FOR_CLONE));
		expect(load.leds.size()).to_equal(size_t{2});
		expect(static_cast<int>(load.accept_button)).to_equal(static_cast<int>(deluge::ui::shell::ButtonId::Load));
	});

	it("gives the delete-file menu main's heading and option, as a saving menu", _ {
		// `context_menu::DeleteFile` (`origin/main:src/deluge/gui/context_menu/delete_file.cpp`), a `ContextMenuForSaving`.
		const Descriptor& del = context_menu::descriptor(DescriptorId::DeleteFile);
		expect(static_cast<int>(del.title)).to_equal(static_cast<int>(String::STRING_FOR_DELETE_QMARK));
		expect(del.options.size()).to_equal(size_t(1));
		expect(static_cast<int>(del.options.empty() ? String{} : del.options[0])).to_equal(static_cast<int>(String::STRING_FOR_OK));
		expect(del.leds.size()).to_equal(size_t{2});
		expect(context_menu::descriptor(DescriptorId::SampleBrowserKit).leds.empty()).to_be_true();
	});

	it("accepts the saving menus on SAVE as on Select, as ContextMenuForSaving::getAcceptButton does", _ {
		for (const DescriptorId id : {DescriptorId::DeleteFile, DescriptorId::OverwriteFile, DescriptorId::SaveOptions}) {
			expect(static_cast<int>(context_menu::descriptor(id).accept_button))
			    .to_equal(static_cast<int>(deluge::ui::shell::ButtonId::Save));
		}
		expect(static_cast<int>(context_menu::descriptor(DescriptorId::ClearSong).accept_button))
		    .to_equal(static_cast<int>(deluge::ui::shell::ButtonId::None));
	});

	it("gives the sample browser's two folder menus main's headings and options", _ {
		// `context_menu::sample_browser::Kit` and `::Synth` (`origin/main:src/deluge/gui/context_menu/sample_browser/`).
		const Descriptor& kit = context_menu::descriptor(DescriptorId::SampleBrowserKit);
		expect(static_cast<int>(kit.title)).to_equal(static_cast<int>(String::STRING_FOR_SAMPLES));
		expect(kit.options.size()).to_equal(size_t(2));
		expect(static_cast<int>(kit.options[0])).to_equal(static_cast<int>(String::STRING_FOR_LOAD_ALL));
		expect(static_cast<int>(kit.options.size() > 1 ? kit.options[1] : String{}))
		    .to_equal(static_cast<int>(String::STRING_FOR_SLICE));
		const Descriptor& synth = context_menu::descriptor(DescriptorId::SampleBrowserSynth);
		expect(static_cast<int>(synth.title)).to_equal(static_cast<int>(String::STRING_FOR_LOAD_FILES));
		const uint16_t want[] = {static_cast<uint16_t>(String::STRING_FOR_MULTISAMPLES),
		                         static_cast<uint16_t>(String::STRING_FOR_BASIC),
		                         static_cast<uint16_t>(String::STRING_FOR_SINGLE_CYCLE),
		                         static_cast<uint16_t>(String::STRING_FOR_WAVETABLE)};
		expect(synth.options.size()).to_equal(std::size(want));
		for (size_t i = 0; i < std::size(want) && i < synth.options.size(); i++) {
			expect(static_cast<int>(synth.options[i])).to_equal(static_cast<int>(want[i]));
		}
		// Both hand pads to the browser beneath, refuse input while the load they started runs, and offer what the
		// browser holds: the kit's SLICE only on a file.
		expect(kit.pad).not_().to_be_null();
		expect(kit.busy).not_().to_be_null();
		expect(kit.options_now).not_().to_be_null();
		expect(synth.pad).not_().to_be_null();
		expect(synth.busy).not_().to_be_null();
		expect(synth.options_now).not_().to_be_null();
	});

	it("gives every one of them ResetSettings' own heading and single OK option", _ {
		// `ResetSettings::getTitle()` is `STRING_FOR_ARE_YOU_SURE_QMARK` and `getOptions()` is a
		// one-element `{STRING_FOR_OK}` -- NOT a NO/YES pair. All five share both; only the action
		// differs, which is exactly what `ResetSettingsAction` selects.
		for (int i = 0; i <= static_cast<int>(DescriptorId::ResetAll); i++) {
			const Descriptor& d = context_menu::descriptor(static_cast<DescriptorId>(i));
			expect(static_cast<int>(d.title)).to_equal(static_cast<int>(String::STRING_FOR_ARE_YOU_SURE_QMARK));
			expect(d.options.size()).to_equal(size_t(1));
			expect(static_cast<int>(d.options[0])).to_equal(static_cast<int>(String::STRING_FOR_OK));
			expect(d.accept).not_().to_be_null();
			// The three hooks the sixth descriptor needs are null on all five of these,
			// which is what "the five reset descriptors are unchanged" means concretely. Asserted, so
			// a table edit that gave one of them a hook by accident is caught here rather than by a
			// surprising screen.
			expect(d.initial_option).to_be_null();
			expect(d.on_move).to_be_null();
			expect(d.footer).to_be_null();
			expect(d.options_now).to_be_null();
			expect(d.pad).to_be_null();
			expect(d.busy).to_be_null();
		}
	});

	it("runs each reset through the device actions port and closes", _ {
		using Kind = deluge::ui::scenes::bind::test::RecordingDeviceActions::Kind;
		const std::array<Kind, 5> kinds{Kind::RESET_SETTINGS, Kind::RESET_COMMUNITY_FEATURES, Kind::RESET_MIDI_FOLLOW,
		                                Kind::RESET_MIDI_DEVICES, Kind::FACTORY_RESET};
		for (int i = 0; i <= static_cast<int>(DescriptorId::ResetAll); i++) {
			deluge::ui::scenes::bind::test::RecordingDeviceActions actions;
			MenuContext ctx{};
			ctx.ports.device_actions = &actions;
			const Descriptor& d = context_menu::descriptor(static_cast<DescriptorId>(i));
			expect(d.accept(ctx, 0)).to_equal(context_menu::AfterAccept::Close);
			expect(actions.calls.size()).to_equal(std::size_t{1});
			if (!actions.calls.empty()) {
				expect(static_cast<int>(actions.calls.front())).to_equal(static_cast<int>(kinds.at(i)));
			}
		}
	});

	it("runs no reset with no device actions port, and still closes", _ {
		for (int i = 0; i <= static_cast<int>(DescriptorId::ResetAll); i++) {
			expect(context_menu::descriptor(static_cast<DescriptorId>(i)).accept(MenuContext{}, 0))
			    .to_equal(context_menu::AfterAccept::Close);
		}
	});

	it("gives each one a distinct action", _ {
		// Five different `ResetSettingsAction` arms, so five different function pointers -- the
		// check that catches a copy-paste in the table, which sharing a heading and an option list
		// makes easy to make and impossible to see.
		for (int i = 0; i < static_cast<int>(DescriptorId::Count); i++) {
			for (int j = i + 1; j < static_cast<int>(DescriptorId::Count); j++) {
				expect(address_of(context_menu::descriptor(static_cast<DescriptorId>(i)).accept))
				    .not_().to_equal(address_of(context_menu::descriptor(static_cast<DescriptorId>(j)).accept));
			}
		}
	});

	it("falls back to entry 0 for an out-of-range id", _ {
		expect(address_of(context_menu::descriptor(DescriptorId::Count).accept))
		    .to_equal(address_of(context_menu::descriptor(DescriptorId::ResetFlash).accept));
	});
});

describe cm_window("scenes::context_menu window rule", $ {
	it("keeps the cursor on the bottom row while it walks down", _ {
		// `ContextMenu::selectEncoderAction`, which is NOT `list_window_start`'s centre-the-cursor
		// rule: `scrollPos` only follows once the cursor has already left it.
		Selection s;
		expect(static_cast<int>(s.option)).to_equal(0);
		expect(static_cast<int>(s.scroll)).to_equal(0);

		s = context_menu::step(s, +1, 5);   // was on scrollPos -> the window stays put
		expect(static_cast<int>(s.option)).to_equal(1);
		expect(static_cast<int>(s.scroll)).to_equal(0);

		s = context_menu::step(s, +1, 5);   // no longer on it -> the window follows
		expect(static_cast<int>(s.option)).to_equal(2);
		expect(static_cast<int>(s.scroll)).to_equal(1);

		s = context_menu::step(s, +1, 5);
		expect(static_cast<int>(s.option)).to_equal(3);
		expect(static_cast<int>(s.scroll)).to_equal(2);
	});

	it("pulls the window up as soon as the cursor passes its top", _ {
		Selection s{3, 2};
		s = context_menu::step(s, -1, 5);   // still inside the window
		expect(static_cast<int>(s.option)).to_equal(2);
		expect(static_cast<int>(s.scroll)).to_equal(2);
		s = context_menu::step(s, -1, 5);   // `if (currentOption < scrollPos) scrollPos = currentOption;`
		expect(static_cast<int>(s.option)).to_equal(1);
		expect(static_cast<int>(s.scroll)).to_equal(1);
	});

	it("refuses a turn off either end rather than clamping", _ {
		// Legacy restores `oldCurrentOption` and returns: neither the cursor nor the window moves,
		// and the cursor does NOT stick to the last option the way `list` would clamp it.
		expect(context_menu::step(Selection{0, 0}, -1, 5)).to_equal(Selection{0, 0});
		expect(context_menu::step(Selection{4, 3}, +1, 5)).to_equal(Selection{4, 3});
		// An accelerated turn that would overshoot is refused whole, not partly applied.
		expect(context_menu::step(Selection{0, 0}, +9, 5)).to_equal(Selection{0, 0});
		// And an empty list moves nothing.
		expect(context_menu::step(Selection{0, 0}, +1, 0)).to_equal(Selection{0, 0});
	});

	it("does not move a single-option menu, which is every shipped descriptor", _ {
		expect(context_menu::step(Selection{0, 0}, +1, 1)).to_equal(Selection{0, 0});
		expect(context_menu::step(Selection{0, 0}, -1, 1)).to_equal(Selection{0, 0});
	});
});

describe cm_composition("scenes::context_menu::ContextMenuScene composition", $ {
	it("registers at FirstApp + 2 and composes over the view underneath", _ {
		const deluge::ui::shell::SceneRegistry reg = scene_registry();
		expect(reg.find(context_menu::kContextMenuSceneKind)).to_equal(&context_menu_scene());
		expect(static_cast<int>(context_menu::kContextMenuSceneKind))
		    .to_equal(static_cast<int>(SceneKind::FirstApp) + 2);

		const deluge::ui::shell::Scene& s = context_menu_scene();
		// `ContextMenu`'s constructor sets `oledShowsUIUnderneath = true` (`origin/main:src/deluge/gui/context_menu/context_menu.h`).
		expect(s.oled_transparent(SurfaceRole::Main)).to_be_true();
		expect(s.is_grid_overlay()).to_be_true();
		expect(s.occludes_grid()).to_be_false();
		// `greyout_mask()` is where the greyout lives: legacy's
		// `getGreyoutColsAndRows` sets `*cols = 0xFFFFFFFF` and leaves `*rows` at the caller's zero
		// (`origin/main:src/deluge/gui/context_menu/context_menu.cpp`), which is a mask, not the shell's halve-everything dim. Same
		// split `MenuScene` and `RenameScene` make.
		expect(static_cast<uint64_t>(s.greyout_mask().cols)).to_equal(uint64_t{0xFFFFFFFFu});
		expect(static_cast<uint64_t>(s.greyout_mask().rows)).to_equal(uint64_t{0});
		expect(s.input_transparent()).to_be_false();
	});
	it("greys the rows its opener names and no columns, for the audio input selector", _ {
		// `AudioInputSelector::getGreyoutColsAndRows` (`origin/main:src/deluge/gui/context_menu/audio_input_selector.cpp`)
		// sets the rows of the view underneath that do not show the track, and no column.
		reset_globals();
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		const MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false,
		                                     /*kit_global_fx=*/false);
		auto& s = context_menu_scene();
		s.open(ctx);
		s.grey_rows(0b1111'1011u);
		expect(s.on_enter({context_menu::kContextMenuSceneKind, std::to_underlying(DescriptorId::AudioSource)}))
		    .to_be_true();
		expect(static_cast<uint64_t>(s.greyout_mask().cols)).to_equal(uint64_t{0});
		expect(static_cast<uint64_t>(s.greyout_mask().rows)).to_equal(uint64_t{0b1111'1011u});
		s.on_exit();
		s.open(ctx);
		expect(s.on_enter({context_menu::kContextMenuSceneKind, std::to_underlying(DescriptorId::AudioSource)}))
		    .to_be_true();
		expect(static_cast<uint64_t>(s.greyout_mask().rows)).to_equal(uint64_t{0});
		s.on_exit();
	});
});

describe cm_open("scenes::context_menu::ContextMenuScene opening", $ {

	it("refuses an argument past the end of the table", _ {
		reset_globals();
		expect(context_menu_scene().on_enter(SceneId{context_menu::kContextMenuSceneKind, 99})).to_be_false();
	});

});

describe cm_input("scenes::context_menu::ContextMenuScene input", $ {

	it("names itself when it closes, rather than popping whatever is on top", _ {
		reset_globals();
		spec::SongFixture f = spec::make_synth_song();
		context_menu_scene().open(context_of(f));
		expect(context_menu_scene().on_enter(
		           SceneId{context_menu::kContextMenuSceneKind, static_cast<uint16_t>(DescriptorId::ResetMidiFollow)}))
		    .to_be_true();

		// BACK is claimed by the window as it draws, and acted on after the render.
		deluge::ui::test::Rig48 frame;
		frame.input.back_pressed = true;
		context_menu_scene().render_oled(deluge::ui::shell::SurfaceRole::Main, frame.frame);
		const Result back = context_menu_scene().after_render();
		expect(back.handled).to_be_true();
		const ShellAction* removal = find_action(back, ShellAction::Kind::Remove);
		expect(removal).not_().to_be_null();
		expect(static_cast<int>(removal->pop_to))
		    .to_equal(static_cast<int>(context_menu::kContextMenuSceneKind));
		// `Remove`, not `Pop`: the accept hooks raise notices, so an overlay can legitimately be
		// pushed above this scene between the decision and the router applying it.
		expect(has_action(back, ShellAction::Kind::Pop)).to_be_false();
		context_menu_scene().on_exit();
	});

});

describe cm_actions("scenes::context_menu::ContextMenuScene actions", $ {

	it("cannot drive the full factory reset, and pins it by elimination instead", _ {
		// **The one exclusion.** `Deluge::factoryReset()` is the other four actions back to back
		// (`deluge/deluge.cpp`), so driving it would run `deluge::midi::settings::factory_reset` (every
		// device back to factory, SETTINGS/MIDI emptied) AND `FlashStorage::resetSettings`' ~60 global
		// writes in one go -- far more than `ResetWitness` restores, and it would leave this
		// process' MIDI settings reset underneath every later example. Not driven.
		//
		// What pins it anyway: the four examples above identify their hooks behaviourally
		// (`ResetFlash`/`ResetMidiFollow`/`ResetCommunityFeatures` each move their own subsystem;
		// `ResetMidiDevices` moves none), and the table's five `accept` pointers are pairwise
		// distinct ("gives each one a distinct action"). One entry left, one hook left.
		//
		// The residual risk is therefore exactly: a `ResetAll` entry pointing at some SIXTH hook
		// that is not in the table at all. That is what this asserts is not the case.
		bool matches_a_known_hook = false;
		for (int i = 0; i < static_cast<int>(DescriptorId::Count); i++) {
			if (i == static_cast<int>(DescriptorId::ResetAll)) {
				continue;
			}
			matches_a_known_hook = matches_a_known_hook
			                       || context_menu::descriptor(DescriptorId::ResetAll).accept
			                              == context_menu::descriptor(static_cast<DescriptorId>(i)).accept;
		}
		expect(matches_a_known_hook).to_be_false();
		expect(context_menu::descriptor(DescriptorId::ResetAll).accept).not_().to_be_null();
	});
});

describe cm_live_settings("scenes::context_menu resets re-apply on the guest what main reads live", $ {
	it("a community-features reset reaches the guest's shift machine and the open menu's layout", _ {
		reset_globals();
		const ResetWitness entry = witness();
		const uint32_t sticky = runtimeFeatureSettings.get(RuntimeFeatureSettingType::ShiftIsSticky);
		const uint32_t horizontal = runtimeFeatureSettings.get(RuntimeFeatureSettingType::HorizontalMenus);
		const MenuContext ctx = host_context(); // the app's menu context carries the host's ports
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShiftIsSticky, RuntimeFeatureStateToggle::On);
		deluge::app::legacy_app().shell().lowering().set_shift_is_sticky(true);
		// A SHIFT latched under the old setting: main's `shiftCurrentlyStuck`, which the reset leaves set.
		deluge::app::legacy_app().shell().lowering().seed_shift(/*pressed=*/false, /*stuck=*/true, 0);
		menu_scene().set_horizontal_menus(false);

		(void)context_menu::descriptor(DescriptorId::ResetCommunityFeatures).accept(ctx, 0);
		expect(runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::ShiftIsSticky)).to_be_false(); // the default
		expect(runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::HorizontalMenus)).to_be_true(); // the default
		expect(deluge::app::legacy_app().shell().lowering().shift_is_sticky()).to_be_false();
		expect(deluge::app::legacy_app().shell().lowering().sticky()).to_be_true(); // the latch outlives the reset, as in main
		expect(deluge::app::legacy_app().shell().lowering().shift()).to_be_true();
		expect(menu_scene().menu_context().horizontal_menus).to_be_true();

		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShiftIsSticky, sticky);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus, horizontal);
		deluge::app::legacy_app().shell().lowering().set_shift_is_sticky(sticky == RuntimeFeatureStateToggle::On);
		deluge::app::legacy_app().shell().lowering().clear_shift_sticky();
		restore(entry);
		reset_globals();
	});

	it("leaves rounded corners as main does after it, stale until the next boot", _ {
		reset_globals();
		const ResetWitness entry = witness();
		const uint32_t rounded = runtimeFeatureSettings.get(RuntimeFeatureSettingType::RoundedCorners);
		const MenuContext ctx = host_context(); // the app's menu context carries the host's ports
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::RoundedCorners, RuntimeFeatureStateToggle::Off);
		deluge::gui::ui::pushShellRoundedCorners();

		(void)context_menu::descriptor(DescriptorId::ResetCommunityFeatures).accept(ctx, 0);
		expect(runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::RoundedCorners)).to_be_true(); // the default
		expect(deluge::hid::display::oled_canvas::Canvas::roundedCornersEnabled).to_be_false();
		expect(deluge::app::legacy_app().shell().surfaces().oled()[0].style->rounded).to_be_false();

		runtimeFeatureSettings.set(RuntimeFeatureSettingType::RoundedCorners, rounded);
		deluge::gui::ui::pushShellRoundedCorners();
		restore(entry);
		reset_globals();
	});

	it("a flash reset restyles the guest's highlighting and re-times its screensaver", _ {
		reset_globals();
		spec::ErasedFlash flash; // the reset programs the settings sector -- see `support/host_flash.h`
		const ResetWitness entry = witness();
		const MenuHighlighting highlighting = FlashStorage::accessibilityMenuHighlighting;
		const ScreensaverMode mode = FlashStorage::screensaverMode;
		const uint8_t minutes = FlashStorage::screensaverTimeoutMinutes;
		const MenuContext ctx = host_context(); // the app's menu context carries the host's ports
		FlashStorage::accessibilityMenuHighlighting = MenuHighlighting::NO_INVERSION;
		deluge::gui::ui::pushShellHighlighting();
		FlashStorage::screensaverMode = ScreensaverMode::OFF;
		deluge::hid::display::Screensaver::settingsChanged();
		expect(deluge::app::legacy_app().shell().screensaver_idle_ms()).to_equal(uint32_t{0});

		(void)context_menu::descriptor(DescriptorId::ResetFlash).accept(ctx, 0);
		expect(deluge::app::legacy_app().shell().surfaces().oled()[0].style->highlighting)
		    .to_equal(deluge::ui::widgets::core::Highlighting::PartialInversion); // `resetSettings`' default
		expect(deluge::app::legacy_app().shell().screensaver_idle_ms())
		    .to_equal(static_cast<uint32_t>(kDefaultScreensaverTimeoutMinutes) * 60000u); // a minute, as `arm()` counts

		FlashStorage::accessibilityMenuHighlighting = highlighting;
		FlashStorage::screensaverMode = mode;
		FlashStorage::screensaverTimeoutMinutes = minutes;
		deluge::gui::ui::pushShellHighlighting();
		deluge::hid::display::Screensaver::settingsChanged();
		restore(entry);
		reset_globals();
	});
});

describe cm_reset_param_values("scenes::context_menu Reset Param Values", $ {
	it("gives Reset Param Values Reset Settings' heading and single OK option", _ {
		const Descriptor& d = context_menu::descriptor(DescriptorId::ResetParamValues);
		expect(d.title).to_equal(String::STRING_FOR_ARE_YOU_SURE_QMARK);
		expect(d.options.size()).to_equal(std::size_t{1});
		if (d.options.size() == 1) {
			expect(d.options[0]).to_equal(String::STRING_FOR_OK);
		}
	});

	it("resets the set the menu edits through the write port, and closes", _ {
		deluge::ui::scenes::bind::test::RecordingWrites writes;
		spec::SongFixture f = spec::make_synth_song();
		MenuContext ctx = context_of(f);
		ctx.ports.writes = &writes;
		expect(context_menu::descriptor(DescriptorId::ResetParamValues).accept(ctx, 0))
		    .to_equal(context_menu::AfterAccept::Close);
		expect(writes.resets.size()).to_equal(std::size_t{1});
		if (writes.resets.size() == 1) {
			const deluge::project::OwnerKey& key = writes.resets.front();
			expect(std::tuple{static_cast<int>(key.owner.kind), key.owner.id, key.clip_id})
			    .to_equal(std::tuple{static_cast<int>(deluge::project::OwnerId::Kind::INSTRUMENT), *f.instrument->id(),
			                         std::optional<uint32_t>{f.clip->id()}});
		}
	});

	it("says why a reset was refused: a recording in progress, or the error it ran into", _ {
		const auto said = [](deluge::ui::scenes::bind::ResetRefusal refusal) {
			deluge::ui::scenes::spec::PopupCapture popups;
			deluge::ui::scenes::bind::test::RecordingWrites writes;
			writes.accept = false;
			writes.refusal = refusal;
			spec::SongFixture f = spec::make_synth_song();
			MenuContext ctx = context_of(f);
			ctx.ports.writes = &writes;
			(void)context_menu::descriptor(DescriptorId::ResetParamValues).accept(ctx, 0);
			return popups.events();
		};
		const std::vector<deluge::ui::scenes::spec::PopupEvent> recording = said({.recording = true});
		expect(recording.size()).to_equal(std::size_t{1});
		if (recording.size() == 1) {
			expect(recording.front().text).to_equal(std::string{deluge::l10n::get(String::STRING_FOR_RECORDING_IN_PROGRESS)});
		}
		const std::vector<deluge::ui::scenes::spec::PopupEvent> failed = said(
		    {.error = deluge::ui::scenes::bind::ErrorCode{.code = static_cast<int16_t>(deluge::Error::INSUFFICIENT_RAM)}});
		expect(failed.size()).to_equal(std::size_t{1});
		if (failed.size() == 1) {
			expect(static_cast<int>(failed.front().kind))
			    .to_equal(static_cast<int>(deluge::ui::scenes::spec::PopupEvent::Kind::ERROR_CODE));
		}
	});

});
// clang-format on

DELUGE_SPEC(context_menu_scene_spec, cm_descriptors, cm_window, cm_composition, cm_open, cm_input, cm_actions,
            cm_live_settings, cm_reset_param_values)
