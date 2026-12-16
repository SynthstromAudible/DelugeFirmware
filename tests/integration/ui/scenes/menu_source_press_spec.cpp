/// @file
/// @brief SHIFT and a patching-source pad under the menu: the press opens the page that patches that source to
///        what the menu shows, as `SoundEditor::potentialShortcutPadAction`'s source arm does in `main`.

#include "definitions_cxx.hpp"
#include "gui/l10n/language.h"
#include "gui/ui/menu_view_of.h"
#include "libdeluge/control_surface.h"
#include "project/device_settings.h"
#include "synth/modulation/cable.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_core.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/patch_cables.h"
#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/menu/nodes/sound_master.h"
#include "ui/scenes/menu/nodes/sound_root.h"
#include "ui/scenes/menu/nodes/sound_sidechain.h"
#include "ui/scenes/menu/pads.h"
#include "ui/scenes/menu/shortcuts.h"
#include "ui/scenes/menu/value_session.h"
#include "ui/scenes/menu/walk.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"

#include "base/notify/notice_queue.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"

#include "gui/l10n/l10n.h"
#include "modulation/params/param.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"

#include "support/menu_rig.h"
#include "support/popup_capture.h"
#include "support/shortcut_layout.h"
#include "support/song_fixture.h"

#include "support/mocks/fake_surfaces.h"
#include "ui/views/oled/menu.h"
#include "ui/views/oled/menu_cables.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/values.h"
#include "unit/ui/widgets/support/frames.h"

#include "support/menu_context.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::MenuScene;
using deluge::ui::scenes::menu::Node;
using deluge::ui::shell::BoardProfile;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
using deluge::ui::shell::Shell;
using deluge::ui::shell::ShellConfig;

namespace {

namespace nodes = deluge::ui::scenes::menu::nodes;
namespace params = deluge::modulation::params;

constexpr uint8_t kShiftX = 8, kShiftY = 0;
constexpr uint8_t kSelectEncoder = 3;
constexpr uint8_t kSelectEncButtonX = 4, kSelectEncButtonY = 3;
constexpr uint8_t kMidiX = 5, kMidiY = 2;
constexpr uint8_t kCvX = 5, kCvY = 3;
constexpr uint8_t kBackX = 7, kBackY = 1;
/// The MIDI and CV buttons' board LEDs on the Deluge profile (`ui/shell/profiles/deluge.cpp`).
constexpr uint8_t kMidiLed = 23, kCvLed = 32;

void select_language() {
	deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
	deluge::base::notify::Notice discard;
	while (deluge::base::notify::notices().pop(discard)) {}
}

struct Rig {
	spec::SongFixture song = spec::make_synth_song();
	const BoardProfile& profile = deluge_profile();
	deluge::ui::shell::SceneRegistry reg = scene_registry();
	uitest::FakeSurfaceSet fake{deluge::ui::shell::kDelugeBoard, deluge_profile()};
	Shell shell{fake, profile, reg, deluge::ui::shell::Services{}, ShellConfig{}};
	uint32_t now = 0;

	Rig() = default;
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
	~Rig() { spec::reset_menu_singleton(shell); }

	/// @brief Open the sound menu on @p at, as a shortcut landing would.
	void open(const Node& at) {
		const MenuContext ctx = spec::ctx_of(*song.song, deluge::gui::menuViewOf(song.clip), 0, false, false, false,
		                                     /*kit_global_fx=*/false);
		(void)menu::assign_node_ids(MenuScene::roots());
		menu_scene().open(at, ctx);
		shell.init(SceneId{SceneKind::FirstApp, menu::node_id(at)});
		tick();
	}
	void tick() { shell.tick(now += 10); }
	void shift(bool down) {
		shell.on_board_event(
		    DelugeInputEvent{DELUGE_EVENT_BUTTON, kShiftX, kShiftY, static_cast<int16_t>(down ? 255 : 0)}, now += 10);
		tick();
	}
	void pad(uint8_t x, uint8_t y, bool down) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, x, y, static_cast<int16_t>(down ? 64 : 0)}, now += 10);
		tick();
		tick();
	}
	/// @brief SHIFT held across one press and release of (@p x, @p y).
	void shift_press(uint8_t x, uint8_t y) {
		shift(true);
		pad(x, y, true);
		pad(x, y, false);
		shift(false);
	}
	void button(uint8_t x, uint8_t y, bool down) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(down ? 255 : 0)},
		                     now += 10);
		tick();
	}
	void press(uint8_t x, uint8_t y) {
		button(x, y, true);
		button(x, y, false);
		tick();
	}
	/// @brief @p detents of the select encoder, two edges each.
	void turn(int32_t detents) {
		shell.on_board_event(
		    DelugeInputEvent{DELUGE_EVENT_ENCODER, kSelectEncoder, 0, static_cast<int16_t>(detents * 2)}, now += 10);
		tick();
		tick();
	}
	/// @brief Whether board LED @p led is lit, as the surfaces were last told.
	bool led(uint8_t led) const {
		return ("\n" + fake.state()).find("\nled " + std::to_string(led) + " on\n") != std::string::npos;
	}
	/// @brief Open the VELOCITY -> volume cable's strength page (the fixture's synth patches it).
	void open_velocity_cable() {
		open(nodes::master_volume);
		shift_press(15, 1);
	}
	const menu::MenuState& st() const { return menu_scene().state(); }
};

/// @brief The engine's cable from @p source to the param the open strength page patches, on @p r's synth clip, or
///        null.
PatchCable* volume_cable(Rig& r, PatchSource source) {
	PatchCableSet& set = *r.song.clip->paramManager.getPatchCableSet();
	const uint8_t index = set.getPatchCableIndex(
	    source, deluge::synth::CableTarget::param(static_cast<uint8_t>(r.st().walk.patching_param)));
	return index == 255 ? nullptr : &set.patchCables[index];
}

/// @brief One render of the open strength page with SELECT held and a turn of @p detents, as the shell would hand it;
///        `after_render` is the caller's.
void render_held_turn(int8_t detents, bool back = false) {
	deluge::ui::test::Rig48 rig;
	rig.begin_tick(1000);
	rig.input.turn = detents;
	rig.input.select_held = true;
	rig.input.back_pressed = back;
	menu_scene().render_oled(deluge::ui::shell::SurfaceRole::Main, rig.frame);
}

} // namespace

// clang-format off
describe menu_source_press("scenes::MenuScene -- SHIFT and a patching-source pad", $ {
	it("opens the cable strength page for a source pressed on a patched param", _ {
		select_language();
		Rig r;
		r.open(nodes::master_volume);
		r.shift_press(15, 1); // VELOCITY
		expect(menu_scene().focused()).to_equal(&nodes::patch_cable_strength_regular);
		expect(int(r.st().depth)).to_equal(1);
		expect(int(r.st().walk.patch_source)).to_equal(int(PatchSource::Velocity));
	});

	it("opens the volume cable the source already drives, not a new POST_FX one", _ {
		// `Regular::checkPermissionToBeginSession`
		// (`origin/main:src/deluge/gui/menu_item/patch_cable_strength/regular.cpp`): a source POST_FX refuses is
		// retried on POST_REVERB_SEND, then LOCAL_VOLUME, each asked on its own. The fixture's synth patches VELOCITY
		// to LOCAL_VOLUME.
		select_language();
		Rig r;
		r.open(nodes::master_volume);
		r.shift_press(15, 1); // VELOCITY
		expect(int(r.st().walk.patching_param)).to_equal(int(params::LOCAL_VOLUME));
		expect(r.st().edit_int).not_().to_equal(0); // the existing cable's depth, not an empty one
	});

	it("a second press of the active source on a patch-cable page takes its second layer", _ {
		select_language();
		Rig r;
		r.open(nodes::lpf_freq); // ENV1 cannot patch to the volume triple
		r.shift_press(14, 6); // Envelope0
		expect(int(r.st().walk.patch_source)).to_equal(int(PatchSource::Envelope0));
		r.shift_press(14, 6); // the active source's pad again: Envelope2
		expect(menu_scene().focused()).to_equal(&nodes::patch_cable_strength_regular);
		expect(int(r.st().walk.patch_source)).to_equal(int(PatchSource::Envelope2));
	});

	it("opens the range page when another source pad is held", _ {
		select_language();
		Rig r;
		r.open(nodes::master_volume);
		r.shift(true);
		r.pad(15, 1, true); // VELOCITY, held
		r.pad(15, 2, true); // RANDOM, on that cable's depth
		expect(menu_scene().focused()).to_equal(&nodes::patch_cable_strength_range);
		expect(int(r.st().walk.patch_source)).to_equal(int(PatchSource::Velocity));
		expect(int(r.st().walk.patch_range_source)).to_equal(int(PatchSource::Random));
	});

	it("closes the menu when nothing below depth 0 takes the press", _ {
		// A strength page at the root answers "ask the item above"; there is none, so the menu closes (`main`'s
		// `exitCompletely()`). Driven at the unit: the page opens only with its walk already chosen.
		select_language();
		Rig r;
		const MenuContext ctx = spec::ctx_of(*r.song.song, deluge::gui::menuViewOf(r.song.clip), 0, false, false,
		                                     false, /*kit_global_fx=*/false);
		menu::MenuContext core_ctx = ctx;
		menu::MenuState st{};
		st.path[0] = &nodes::patch_cable_strength_regular;
		st.walk.patching_param = params::LOCAL_LPF_FREQ;
		st.walk.patch_source = PatchSource::Velocity;
		menu::MenuPads pads;
		menu::MenuWalk walk;
		menu::ValueSession session;
		const deluge::ui::shell::ButtonSet held{};
		const deluge::ui::widgets::core::PadMask held_pads{};
		const deluge::ui::shell::UiContext ui{held, held_pads, true, false, 0, deluge_profile()};
		const std::optional<deluge::ui::shell::Result> got =
		    pads.source_press(menu::MenuCore{core_ctx, st}, walk, session, 15, 2, ui);
		expect(got.has_value()).to_be_true();
		if (got.has_value()) {
			expect(got->handled).to_be_true();
		}
		const bool removes = got.has_value() && !got->actions.empty()
		                     && got->actions[0].kind == deluge::ui::shell::Action::Kind::Remove;
		expect(removes).to_be_true();
	});

	it("falls through to the randomizer on (15,1) when no item takes it", _ {
		const spec::ShortcutLayout pinned_v3{deluge::project::ShortcutsVersion::V3}; // the layout the lookups name
		select_language();
		Rig r;
		r.open(nodes::synth_mode);
		r.shift_press(15, 1);
		const Node* randomizer = menu::shortcut_node(MenuContext::Root::Sound, deluge::project::ShortcutsVersion::V3, false, 15, 1);
		expect(randomizer).not_().to_be_null();
		expect(menu_scene().focused_value()).to_equal(randomizer);
	});

	it("swallows a source cell past the last patch source", _ {
		select_language();
		const spec::ShortcutLayout v1{deluge::project::ShortcutsVersion::V1}; // (15, 7) names no source
		Rig r;
		r.open(nodes::master_volume);
		deluge::ui::scenes::spec::PopupCapture popups;
		r.shift_press(15, 7);
		expect(popups.seen()).to_equal(std::vector<std::string>{}); // no PARAMETER NOT APPLICABLE for a non-source
		expect(r.shell.stack().depth()).to_equal(size_t(1));
		expect(menu_scene().focused()).to_equal(&nodes::master_volume);
	});

	it("keeps the second-layer flag when a source pad is pressed", _ {
		select_language();
		Rig r;
		r.open(nodes::synth_mode); // takes no source: the press reaches the shortcut path
		menu_scene().state_for_spec().second_layer = true;
		r.shift_press(15, 0); // AFTERTOUCH, not a shortcut
		expect(r.st().second_layer).to_be_true();
	});

	it("never toggles the second layer from a fixed cable's own pad", _ {
		const spec::ShortcutLayout pinned_v3{deluge::project::ShortcutsVersion::V3}; // the layout the lookups name
		select_language();
		Rig r;
		r.open(nodes::vibrato);
		const menu::ShortcutPos own = menu::shortcut_pos(MenuContext::Root::Sound, deluge::project::ShortcutsVersion::V3, nodes::vibrato);
		expect(own.valid).to_be_true();
		r.shift_press(own.x, own.y);
		expect(r.st().second_layer).to_be_false();
	});

	it("lights MIDI on a bipolar cable's page and CV on a unipolar one, and the two buttons switch it", _ {
		// `PatchCableStrength::buttonAction` and `updatePolarityUI`
		// (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`).
		select_language();
		Rig r;
		r.open_velocity_cable();
		r.press(kCvX, kCvY);
		expect(r.st().walk.patch_polarity).to_equal(Polarity::Unipolar);
		expect(r.led(kCvLed)).to_be_true();
		expect(r.led(kMidiLed)).to_be_false();
		r.press(kMidiX, kMidiY);
		expect(r.st().walk.patch_polarity).to_equal(Polarity::Bipolar);
		expect(r.led(kMidiLed)).to_be_true();
		expect(r.led(kCvLed)).to_be_false();
		expect(menu_scene().focused()).to_equal(&nodes::patch_cable_strength_regular);
	});

	it("puts MIDI and CV out on BACK from the page", _ {
		// `endSession` (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`); the MASTER page focused on
		// VOLUME lights KIT only.
		select_language();
		Rig r;
		r.open_velocity_cable();
		r.press(kMidiX, kMidiY);
		r.press(kBackX, kBackY);
		expect(menu_scene().focused()).not_().to_equal(&nodes::patch_cable_strength_regular);
		expect(r.led(kMidiLed)).to_be_false();
		expect(r.led(kCvLed)).to_be_false();
	});

	it("leaves MIDI and CV to the page buttons on a horizontal page focused on a cable column", _ {
		// Legacy's `beginSession` on a horizontal page's column lights nothing: only the strength page itself, the
		// focused screen, declares the pair. DUCK is the SIDECHAIN page's first column, so the page lights SYNTH and
		// neither MIDI nor CV; its source, SIDECHAIN, has a polarity the strength page would light.
		select_language();
		Rig r;
		r.open(nodes::sidechain);
		expect(menu_scene().focused()).to_equal(&nodes::sidechain);
		expect(menu_scene().focused_value()).to_equal(&nodes::sidechain_volume);
		expect(r.led(kMidiLed)).to_be_false();
		expect(r.led(kCvLed)).to_be_false();
	});

	it("a turn with Select held switches the polarity, leaves the strength, and its release opens nothing", _ {
		// `PatchCableStrength::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`):
		// up unipolar, down bipolar, `selectButtonPressUsedUp`.
		select_language();
		Rig r;
		r.open_velocity_cable();
		const int32_t strength = r.st().edit_int;
		r.button(kSelectEncButtonX, kSelectEncButtonY, true);
		r.turn(2);
		expect(r.st().walk.patch_polarity).to_equal(Polarity::Unipolar);
		expect(r.st().edit_int).to_equal(strength);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false);
		r.tick();
		expect(menu_scene().focused()).to_equal(&nodes::patch_cable_strength_regular);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true);
		r.turn(-2);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false);
		r.tick();
		expect(r.st().walk.patch_polarity).to_equal(Polarity::Bipolar);
		expect(r.st().edit_int).to_equal(strength);
		expect(menu_scene().focused()).to_equal(&nodes::patch_cable_strength_regular);
	});

	it("presents one row per cable the sound holds, accelerated, its empty press going up", _ {
		select_language();
		Rig r;
		r.open(nodes::patch_cables);
		static nodes::PatchCablesItem::Rows text;
		const deluge::ui::views::oled::MenuList m =
		    nodes::kPatchCablesItem.present(menu_scene().menu_context(), r.st(), text);
		expect(m.rows.empty()).to_be_false();
		for (const deluge::ui::widgets::oled::ListRow& row : m.rows) {
			expect(row.label.empty()).to_be_false();
			expect(row.selectable).to_be_true();
		}
		expect(m.accelerate).to_be_true();
		expect(m.empty_press_enters).to_be_true();
		expect(m.title.empty()).to_be_false();
	});

	it("presents the source picker's given sources as named rows", _ {
		select_language();
		Rig r;
		r.open(nodes::master_volume);
		r.shift_press(15, 1);
		const std::array<PatchSource, 2> sources{PatchSource::Velocity, PatchSource::Aftertouch};
		static nodes::SourceSelectionItem::Rows text;
		const deluge::ui::views::oled::MenuList m = nodes::kSourceSelectionRegularItem.present(r.st(), sources, text);
		expect(m.rows.size()).to_equal(size_t{2});
		expect(m.rows[0].label.empty()).to_be_false();
		expect(std::string{m.rows[0].label}).not_().to_equal(std::string{m.rows[1].label});
	});

	it("presents the VELOCITY cable's page: two stages, its polarity, its staged strength and cursor", _ {
		select_language();
		Rig r;
		r.open_velocity_cable();
		const deluge::ui::views::oled::MenuCableStrength m = nodes::kPatchCableStrengthRegularItem.present(
		    menu_scene().menu_context(), r.st(), deluge::ui::widgets::oled::DecimalTick{.cursor_moved = true});
		expect(int32_t{m.stage_count}).to_equal(2);
		expect(m.stages[0].empty()).to_be_false();
		expect(m.polarised).to_be_true();
		expect(m.unipolar).to_equal(r.st().walk.patch_polarity == Polarity::Unipolar);
		expect(m.value).to_equal(r.st().edit_int);
		expect(int32_t{m.edit_pos}).to_equal(int32_t{r.st().decimal_pos});
		expect(m.tick.cursor_moved).to_be_true();
	});

	it("a press on a non-empty cable list enters the cable under the cursor", _ {
		select_language();
		Rig r;
		r.open(nodes::patch_cables);
		expect(menu_scene().focused()).to_equal(&nodes::patch_cables);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false);
		r.tick();
		expect(menu_scene().focused()).to_equal(&nodes::patch_cable_strength_regular);
	});

	it("a Select-held turn leaves the cable's polarity written by the end of the tick", _ {
		select_language();
		Rig r;
		r.open_velocity_cable();
		const int32_t strength = r.st().edit_int;
		expect(volume_cable(r, PatchSource::Velocity)).not_().to_be_null();
		r.button(kSelectEncButtonX, kSelectEncButtonY, true);
		r.turn(2);
		r.tick();
		const PatchCable* cable = volume_cable(r, PatchSource::Velocity);
		expect(cable).not_().to_be_null();
		if (cable != nullptr) {
			expect(cable->polarity).to_equal(Polarity::Unipolar);
		}
		expect(r.st().edit_int).to_equal(strength);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false);
	});

	it("the MIDI and CV buttons write the polarity at once", _ {
		select_language();
		Rig r;
		r.open_velocity_cable();
		r.press(kCvX, kCvY);
		const PatchCable* cable = volume_cable(r, PatchSource::Velocity);
		expect(cable).not_().to_be_null();
		if (cable != nullptr) {
			expect(cable->polarity).to_equal(Polarity::Unipolar);
		}
	});

	it("APatchCableRecreatedFromItsMenuHasThePolarityItShows", _ {
		// #5425 (upstream-pr/5425 9bdd98940, instrument_input_tests.cpp): the page's strength turned to zero and up
		// again leaves the route with the polarity the page shows, not the default (#5425 removes the route at zero
		// and makes it again; ours keeps it at zero depth)
		select_language();
		Rig r;
		r.open_velocity_cable();
		r.press(kCvX, kCvY);
		for (int detent = 0; detent < 200 && r.st().edit_int > 0; ++detent) {
			r.turn(-1);
		}
		expect(r.st().edit_int).to_equal(0);
		r.turn(1);
		const PatchCable* cable = volume_cable(r, PatchSource::Velocity);
		expect(cable).not_().to_be_null();
		if (cable != nullptr) {
			expect(std::pair{cable->polarity, r.st().walk.patch_polarity})
			    .to_equal(std::pair{Polarity::Unipolar, Polarity::Unipolar});
		}
	});

	it("a Select-held turn stages the polarity in its render and writes it only in after_render", _ {
		select_language();
		Rig r;
		r.open_velocity_cable();
		const PatchCable* cable = volume_cable(r, PatchSource::Velocity);
		expect(cable).not_().to_be_null();
		if (cable == nullptr) {
			return;
		}
		expect(cable->polarity).not_().to_equal(Polarity::Unipolar);
		render_held_turn(1);
		expect(r.st().walk.patch_polarity).to_equal(Polarity::Unipolar);
		expect(volume_cable(r, PatchSource::Velocity)->polarity).not_().to_equal(Polarity::Unipolar);
		(void)menu_scene().after_render();
		expect(volume_cable(r, PatchSource::Velocity)->polarity).to_equal(Polarity::Unipolar);
	});

	it("a Select-held turn then BACK on the same tick writes the polarity to the page's cable", _ {
		select_language();
		Rig r;
		r.open_velocity_cable();
		render_held_turn(1, /*back=*/true);
		(void)menu_scene().after_render();
		const PatchCable* cable = volume_cable(r, PatchSource::Velocity);
		expect(cable).not_().to_be_null();
		if (cable != nullptr) {
			expect(cable->polarity).to_equal(Polarity::Unipolar);
		}
	});

	it("a Select-held turn asks for no whole-surface repaint: the polarity's OLED dirty flag covers it", _ {
		select_language();
		Rig r;
		r.open_velocity_cable();
		render_held_turn(1);
		const deluge::ui::shell::Result result = menu_scene().after_render();
		for (const deluge::ui::shell::Action& a : result.actions) {
			expect(static_cast<int>(a.kind)).not_().to_equal(static_cast<int>(deluge::ui::shell::Action::Kind::RepaintAll));
		}
		expect(volume_cable(r, PatchSource::Velocity)->polarity).to_equal(Polarity::Unipolar);
	});

	it("writes a staged polarity even on a tick that leaves the menu at once", _ {
		select_language();
		Rig r;
		r.open_velocity_cable();
		render_held_turn(1);
		menu_scene().state_for_spec().walk.exit_completely = true;
		(void)menu_scene().after_render();
		// Looked up after the write: a compile starts from the model's order, so the cable may sit elsewhere.
		const PatchCable* cable = volume_cable(r, PatchSource::Velocity);
		expect(cable).not_().to_be_null();
		if (cable != nullptr) {
			expect(cable->polarity).to_equal(Polarity::Unipolar);
		}
	});

	it("a staged polarity survives a value re-read before the drain", _ {
		select_language();
		Rig r;
		r.open_velocity_cable();
		render_held_turn(1);
		nodes::kPatchCableStrengthRegularItem.on_reread(menu_scene().menu_context(), menu_scene().state_for_spec());
		(void)menu_scene().after_render();
		const PatchCable* cable = volume_cable(r, PatchSource::Velocity);
		expect(cable).not_().to_be_null();
		if (cable != nullptr) {
			expect(cable->polarity).to_equal(Polarity::Unipolar);
		}
	});

#ifdef DELUGE_HOST
	it("drains a staged polarity after the value commit and before navigation", _ {
		select_language();
		Rig r;
		r.open_velocity_cable();
		render_held_turn(1);
		menu_scene().state_for_spec().tick.render_resp.entered = true;
		(void)menu_scene().after_render();
		using Band = MenuScene::DrainBand;
		const std::span<const Band> got = menu_scene().drain_trace();
		const auto at = [&](Band b) { return std::find(got.begin(), got.end(), b) - got.begin(); };
		expect(at(Band::ItemPending)).to_be_less_than(static_cast<std::ptrdiff_t>(got.size()));
		expect(at(Band::ItemPending)).to_be_less_than(at(Band::Navigation));
	});
#endif

	it("a Select-held turn with no cable yet writes nothing until the strength makes the cable", _ {
		select_language();
		Rig r;
		// The first source pad the fixture leaves unpatched to master volume.
		bool found = false;
		for (uint8_t y = 0; y < 8 && !found; y++) {
			r.open(nodes::master_volume);
			r.shift_press(15, y);
			found = menu_scene().focused() == &nodes::patch_cable_strength_regular
			        && volume_cable(r, r.st().walk.patch_source) == nullptr;
		}
		expect(found).to_be_true();
		const PatchSource source = r.st().walk.patch_source;
		r.button(kSelectEncButtonX, kSelectEncButtonY, true);
		r.turn(2);
		r.tick();
		r.button(kSelectEncButtonX, kSelectEncButtonY, false);
		r.tick();
		expect(volume_cable(r, source)).to_be_null();
		r.turn(1);
		r.tick();
		const PatchCable* made = volume_cable(r, source);
		expect(made).not_().to_be_null();
		if (made != nullptr) {
			expect(made->polarity).to_equal(Polarity::Unipolar);
		}
	});

	it("SHIFT and a turn edits the strength five places a detent and leaves the polarity", _ {
		// `SoundEditor::selectEncoderAction`'s 5x under SHIFT (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), then
		// `Decimal::selectEncoderAction`; no polarity arm without Select held.
		select_language();
		Rig r;
		r.open_velocity_cable();
		r.press(kCvX, kCvY); // unipolar, so a down turn that flipped it would show
		const int32_t strength = r.st().edit_int;
		r.shift(true);
		r.turn(-1);
		r.shift(false);
		expect(r.st().edit_int).to_equal(std::max(strength - 500, int32_t{kMinMenuPatchCableValue}));
		expect(r.st().walk.patch_polarity).to_equal(Polarity::Unipolar);
	});
});
// clang-format on

DELUGE_SPEC(menu_source_press_spec, menu_source_press)
