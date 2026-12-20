/// @file
/// @brief The shortcut tables' shape and bounds, the roots that share a table, the drum roots' name-editor swap, the
///        second-layer fallback, `shortcut_pos` round trips, `validate_tree` with the shortcut sweep on, the V1 layer,
///        the blink cadence and plans, and a `Shell` built without a shortcuts field.

#include "definitions_cxx.hpp"
#include "modulation/params/param.h"
#include "project/device_settings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/patch_cables.h"
#include "ui/scenes/menu/nodes/roots.h"
#include "ui/scenes/menu/nodes/settings.h"
#include "ui/scenes/menu/nodes/sound_actions.h"
#include "ui/scenes/menu/nodes/sound_env.h"
#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/menu/nodes/sound_osc.h"
#include "ui/scenes/menu/nodes/sound_randomizer.h"
#include "ui/scenes/menu/shortcut_blink.h"
#include "ui/scenes/menu/shortcuts.h"
#include "ui/scenes/menu/validate.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"

#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"

#include "support/global_guest_menu.h"
#include "support/shortcut_layout.h"
#include "support/shortcuts_fixtures.h"

#include "support/mocks/fake_surfaces.h"
#include "support/printers/pad_flash_printer.h"
#include "support/printers/shortcut_blink_printer.h"
#include "ui/widgets/grid/frame.h"
#include "unit/ui/widgets/support/frames.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

using namespace deluge::ui::scenes;
using deluge::project::ShortcutsVersion;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::MenuState;
using deluge::ui::scenes::menu::Node;
using deluge::ui::scenes::menu::ShortcutPos;
using deluge::ui::scenes::spec::UiStackGuard;
using deluge::ui::scenes::spec::shortcuts::FreeverbModel;
using deluge::ui::scenes::spec::shortcuts::install_sound_context;
using deluge::ui::scenes::spec::shortcuts::seed_blink_cables;
using deluge::ui::scenes::spec::shortcuts::select_language;
using deluge::ui::scenes::spec::shortcuts::sound_fixture;
using deluge::ui::scenes::spec::shortcuts::text_of;

namespace {

namespace nodes = deluge::ui::scenes::menu::nodes;

using Root = MenuContext::Root;

/// @brief Every root, so a shape rule can be stated once over all of them.
const std::vector<Root>& all_roots() {
	static const std::vector<Root> list = [] {
		std::vector<Root> v;
		for (uint8_t i = 0; i < static_cast<uint8_t>(Root::Count); i++) {
			v.push_back(static_cast<Root>(i));
		}
		return v;
	}();
	return list;
}

} // namespace

// clang-format off
describe shortcuts_transcription("scenes::menu shortcut tables: transcription", $ {

	it("resolves the four inline MIDI/CV cells that are in no legacy table", _ {
		// `potentialShortcutPadAction`'s own `else if` chain, in the
		// arm `editingCVOrMIDIClip() || editingNonAudioDrumRow()` takes -- so all three of the roots
		// that arm covers, and none of the others.
		for (Root root : {Root::MidiOrCv, Root::MidiDrum, Root::GateDrum}) {
			expect(menu::shortcut_node(root, ShortcutsVersion::V3, false, 4, 7)).to_equal(&nodes::sequence_direction);
			expect(menu::shortcut_node(root, ShortcutsVersion::V3, false, 15, 1)).to_equal(&nodes::spread_velocity_midi);
			expect(menu::shortcut_node(root, ShortcutsVersion::V3, false, 15, 2)).to_equal(&nodes::randomizer_lock);
			expect(menu::shortcut_node(root, ShortcutsVersion::V3, false, 15, 3)).to_equal(&nodes::note_probability_midi);
			// The second layer is the same layer here, so the toggle must not lose them.
			expect(menu::shortcut_node(root, ShortcutsVersion::V3, true, 4, 7)).to_equal(&nodes::sequence_direction);
			// The `default:` of the randomizer switch in main's `SoundEditor::get_basic_shortcut_action`
			// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) -- the randomizer column is y = 1..3 and nothing else.
			expect(menu::shortcut_node(root, ShortcutsVersion::V3, false, 15, 0)).to_be_null();
			expect(menu::shortcut_node(root, ShortcutsVersion::V3, false, 15, 4)).to_be_null();
		}
		// Not the sound roots: (4, 7) there is `paramShortcutsForSounds`' own `sequenceDirectionMenu`
		// cell, and (15, 1..3) the *non*-MIDI randomizer trio -- both from the table, both blinkable.
		expect(menu::shortcut_node(Root::Sound, ShortcutsVersion::V3, false, 15, 1)).to_equal(&nodes::spread_velocity);
		expect(menu::shortcut_node(Root::AudioClip, ShortcutsVersion::V3, false, 15, 1)).to_be_null();
	});

	it("keeps those four cells out of the layers, so the blink never reports them", _ {
		// The asymmetry is the point: `updatePadLightsFor`'s MIDI/CV and gate-drum arms
		// (`SoundEditor::updatePadLightsFor`) scan column 11 and nothing else, so legacy navigates from
		// these pads and never lights them. Removing the resolve-only split would fail here.
		for (Root root : {Root::MidiOrCv, Root::MidiDrum, Root::GateDrum}) {
			const auto layer = menu::shortcut_layer(root, ShortcutsVersion::V3, false);
			expect(layer[size_t(7) * menu::kShortcutCols + 4]).to_be_null();
			for (uint8_t y = 1; y <= 3; y++) {
				expect(layer[size_t(y) * menu::kShortcutCols + 15]).to_be_null();
			}
			expect(menu::shortcut_pos(root, ShortcutsVersion::V3, nodes::sequence_direction).valid).to_be_false();
			expect(menu::shortcut_pos(root, ShortcutsVersion::V3, nodes::spread_velocity_midi).valid).to_be_false();
			expect(menu::shortcut_pos(root, ShortcutsVersion::V3, nodes::randomizer_lock).valid).to_be_false();
			expect(menu::shortcut_pos(root, ShortcutsVersion::V3, nodes::note_probability_midi).valid).to_be_false();
		}
	});

	it("refuses the two kit global-FX cells legacy's own guard never let it press", _ {
		// The mirror of the four inline cells above. `paramShortcutsForKitGlobalFX` holds
		// `randomizerLockMenu` at (15, 2) and `randomizerNoteProbabilityMenu` at (15, 3), but the arm
		// is gated `(x <= kDisplayWidth - 2) || (x == 15 && y == 1)` (`SoundEditor::potentialShortcutPadAction`),
		// so legacy can only ever press column 15 at y == 1.
		expect(menu::shortcut_node(Root::KitGlobalFx, ShortcutsVersion::V3, false, 15, 1)).to_equal(&nodes::spread_velocity);
		expect(menu::shortcut_node(Root::KitGlobalFx, ShortcutsVersion::V3, false, 15, 2)).to_be_null();
		expect(menu::shortcut_node(Root::KitGlobalFx, ShortcutsVersion::V3, false, 15, 3)).to_be_null();
		expect(menu::shortcut_node(Root::KitGlobalFx, ShortcutsVersion::V3, true, 15, 2)).to_be_null();
		// The guard admits everything up to column 14, so nothing else is lost.
		expect(menu::shortcut_node(Root::KitGlobalFx, ShortcutsVersion::V3, false, 14, 0)).to_equal(&nodes::global_delay_rate);

		// But the blink side has no such guard (main's `SoundEditor::setupShortcutsBlinkFromTable`,
		// `origin/main:src/deluge/gui/ui/sound_editor.cpp`), so the two cells are still in the layer and still report a
		// pad. Removing the press gate, or applying it to the layer as well, fails one half of this.
		const auto layer = menu::shortcut_layer(Root::KitGlobalFx, ShortcutsVersion::V3, false);
		expect(layer[size_t(2) * menu::kShortcutCols + 15]).to_equal(&nodes::randomizer_lock);
		expect(layer[size_t(3) * menu::kShortcutCols + 15]).to_equal(&nodes::note_probability);
		const ShortcutPos lock = menu::shortcut_pos(Root::KitGlobalFx, ShortcutsVersion::V3, nodes::randomizer_lock);
		expect(lock.valid).to_be_true();
		expect(int32_t{lock.x}).to_equal(int32_t{15});
		expect(int32_t{lock.y}).to_equal(int32_t{2});

		// And no other root grows a gate: the sound table's own column 15 stays pressable.
		expect(menu::shortcut_node(Root::Sound, ShortcutsVersion::V3, false, 15, 2)).to_equal(&nodes::randomizer_lock);
	});

	it("swaps the name editor for the drum one on the two drum roots", _ {
		install_sound_context();
		// `SoundEditor::potentialShortcutPadAction` rewrites
		// `editNameMenu` to `drumNameEditMenu` for a kit output or a non-audio drum row; the port
		// bakes that into the drum roots' own layers.
		const auto at = [](Root root, uint8_t x, uint8_t y) { return menu::shortcut_node(root, ShortcutsVersion::V3, false, x, y); };
		expect(at(Root::Sound, 11, 5)).to_equal(&nodes::edit_name);
		expect(at(Root::Drum, 11, 5)).to_equal(&nodes::drum_name_edit);
		expect(at(Root::MidiOrCv, 11, 5)).to_equal(&nodes::edit_name);
		expect(at(Root::MidiDrum, 11, 5)).to_equal(&nodes::drum_name_edit);
		expect(at(Root::GateDrum, 11, 5)).to_equal(&nodes::drum_name_edit);

		// ... and nothing else about those layers differs.
		const auto sound = menu::shortcut_layer(Root::Sound, ShortcutsVersion::V3, false);
		const auto drum = menu::shortcut_layer(Root::Drum, ShortcutsVersion::V3, false);
		size_t differing = 0;
		for (size_t i = 0; i < sound.size(); i++) {
			differing += size_t(sound[i] != drum[i]);
		}
		expect(differing).to_equal(size_t(1));
	});
});

describe shortcuts_shape("scenes::menu shortcut tables: shape", $ {
	it("gives every root a full 16x8 layer, both layers", _ {
		for (Root root : all_roots()) {
			for (bool second : {false, true}) {
				expect(menu::shortcut_layer(root, ShortcutsVersion::V3, second).size())
				    .to_equal(size_t(menu::kShortcutCols) * menu::kShortcutRows);
			}
		}
	});

	it("resolves nothing outside the 16x8 grid", _ {
		for (Root root : all_roots()) {
			expect(menu::shortcut_node(root, ShortcutsVersion::V3, false, menu::kShortcutCols, 0)).to_be_null();
			expect(menu::shortcut_node(root, ShortcutsVersion::V3, false, 0, menu::kShortcutRows)).to_be_null();
			expect(menu::shortcut_node(root, ShortcutsVersion::V3, true, 255, 255)).to_be_null();
		}
	});

	it("gives only the two sound roots a distinct second layer", _ {
		for (Root root : all_roots()) {
			const bool distinct = menu::shortcut_layer(root, ShortcutsVersion::V3, true).data() != menu::shortcut_layer(root, ShortcutsVersion::V3, false).data();
			expect(distinct).to_equal(root == Root::Sound || root == Root::Drum);
		}
	});

	it("shares one table between the two session roots, and leaves settings empty", _ {
		expect(static_cast<const void*>(menu::shortcut_layer(Root::Song, ShortcutsVersion::V3, false).data()))
		    .to_equal(static_cast<const void*>(menu::shortcut_layer(Root::Performance, ShortcutsVersion::V3, false).data()));
		for (const Node* cell : menu::shortcut_layer(Root::Settings, ShortcutsVersion::V3, false)) {
			expect(cell).to_be_null();
		}
		for (const Node* cell : menu::shortcut_layer(Root::Settings, ShortcutsVersion::V3, true)) {
			expect(cell).to_be_null();
		}
	});

	it("falls back to the first layer where the second has no cell", _ {
		// Legacy's own rule (`SoundEditor::potentialShortcutPadAction`): the second layer *replaces* a cell only
		// where it has one, so a second press of a pad without a second-layer item re-opens the
		// first-layer one rather than nothing.
		expect(menu::shortcut_node(Root::Sound, ShortcutsVersion::V3, true, 8, 0)).to_equal(&nodes::env3_release);
		expect(menu::shortcut_node(Root::Sound, ShortcutsVersion::V3, false, 8, 0)).to_equal(&nodes::env1_release);
		expect(menu::shortcut_node(Root::Sound, ShortcutsVersion::V3, true, 8, 7)).to_equal(&nodes::lpf_freq);
		expect(menu::shortcut_node(Root::Sound, ShortcutsVersion::V3, false, 8, 7)).to_equal(&nodes::lpf_freq);
	});

	it("round-trips every cell through shortcut_pos", _ {
		for (Root root : all_roots()) {
			// The second layer is searched first, so a node that is only in the first layer must
			// still be found there, and one in both reports its second-layer pad.
			for (bool second : {true, false}) {
				const auto layer = menu::shortcut_layer(root, ShortcutsVersion::V3, second);
				for (uint8_t y = 0; y < menu::kShortcutRows; y++) {
					for (uint8_t x = 0; x < menu::kShortcutCols; x++) {
						const Node* cell = layer[static_cast<size_t>(y) * menu::kShortcutCols + x];
						if (cell == nullptr) {
							continue;
						}
						const ShortcutPos pos = menu::shortcut_pos(root, ShortcutsVersion::V3, *cell);
						expect(pos.valid).to_be_true();
						// ... and a press finds it again, EXCEPT where the arm's own guard excluded
						// the pad from the press path in the first place: legacy's kit global-FX arm
						// admits column 15 only at y == 1 (`SoundEditor::potentialShortcutPadAction`), while the
						// blink side scans the whole table. Spelled out here rather than skipped, so
						// this fails if the gate's shape changes.
						const bool pressable = root != Root::KitGlobalFx || pos.x <= 14 || pos.y == 1;
						expect(menu::shortcut_node(root, ShortcutsVersion::V3, second, pos.x, pos.y)).to_equal(pressable ? cell : nullptr);
					}
				}
			}
		}
	});

	it("reports no pad for a node with no shortcut anywhere", _ {
		// `root_settings` is a root; nothing in any table points at it.
		for (Root root : all_roots()) {
			expect(menu::shortcut_pos(root, ShortcutsVersion::V3, nodes::root_settings).valid).to_be_false();
		}
	});
});

describe shortcuts_validation("scenes::menu shortcut tables: validation", $ {
	it("points every cell at a node some root reaches", _ {
		select_language();
		// The `ShortcutToNothing` rule's real run: over `kAllRoots`, with the sweep left ON (every
		// other caller validates a *subset* of the tree and stands the sweep down, because a cell in
		// another root's table says nothing about the subtree under test).
		const auto issues = menu::validate_tree(nodes::kAllRoots, {}, {}, {},
		                                        menu::ValidateOptions{});
		size_t dangling = 0;
		for (const menu::Issue& i : issues) {
			if (i.kind == menu::Issue::Kind::ShortcutToNothing) {
				dangling++;
			}
		}
		expect(dangling).to_equal(size_t(0));
	});

	it("has exactly the custom-node count the cap is sized from, and does not trip the cap", _ {
		// `validate_tree`'s `TooManyCustom` rule counts custom *nodes*, not distinct `CustomItem`
		// instances (a shared item would collapse the count and the rule could never fire). This
		// pins the real number, which `validate.h`'s
		// `kMaxCustomNodes` is sized just above and `src/ui/scenes/README.md` quotes.
		//
		// The whole tree is enumerated through the id registry rather than re-walked here:
		// `assign_node_ids` numbers exactly the statically reachable set, 1..assigned.
		select_language();
		const uint16_t assigned = menu::assign_node_ids(nodes::kAllRoots);
		size_t custom_nodes = 0;
		size_t distinct_items = 0;
		std::set<const menu::CustomItem*> items;
		for (uint16_t id = 1; id <= assigned; id++) {
			const Node* n = menu::node_by_id(id);
			if (n != nullptr && n->kind == menu::Kind::Custom && n->custom != nullptr) {
				custom_nodes++;
				items.insert(n->custom);
			}
		}
		distinct_items = items.size();
		expect(custom_nodes).to_equal(menu::kShippedCustomNodes);
		to_be_at_most(expect(custom_nodes), menu::kMaxCustomNodes);
		// Every custom node has an item of its own and no two nodes share one, so there are as many
		// distinct instances as custom nodes (63) and `nodes::kPending` is not among them -- nothing
		// points at it. `output_items_spec.cpp` asserts the placeholder-free claim directly.
		//
		// Items are per-node rather than shared or parameterised by the node, because the state an
		// item acts on has to be a property of the item: `CustomItem::on_focus` and
		// `CustomItem::learn_*` are handed a `MenuContext` and a `MenuState`, never their own
		// `Node`, so an instance shared across the two oscillators (the `FileBrowserItem`s,
		// `MarkerItem`s and `AudioRecorderItem`s), across the three `EditNameItem` targets, the six
		// context-menu openers, the four `ActionItem`s, the two `ActiveScalesItem`s (one per
		// `ScaleSet`) or the twelve `MidiCommandItem`s (one per learnable `GlobalMIDICommand`) could
		// not tell which of its nodes it was being asked about. The families are
		// `BatteryLevelItem` and `FirmwareVersionItem`; `kEditClipName`, `kEditOutputName` and
		// `kEditDrumName` (`nodes/edit_name.h`); the `ContextMenuItem`s (`nodes/context_menu_items.h`);
		// `kMidiCommandPlayItem` .. `kMidiCommandShiftItem` (`nodes/midi_command.h`); `kPatchCablesItem`,
		// the two `SourceSelectionItem`s (regular/range), the two navigated `PatchCableStrengthItem`s
		// plus the two `Fixed` ones (`kVibratoItem`, `kSidechainVolumeItem`) and `kMultiRangeItem`;
		// `kCvSelectionItem`, `kGateSelectionItem` and `kMidiDevicesItem` (`nodes/dynamic.h`); the
		// four `ActionItem`s (`kStartStemExportItem`, `kSetClipLengthItem`, `kSongMidiLearnItem`,
		// `kConfigureSongMacrosItem`) and `kPerformEditorItem` (`nodes/actions.h`); the
		// `ActiveScalesItem`s (`nodes/scales.h`); the sample family (`nodes/sample.h`);
		// `kMidiDeviceLinked` and `kSpecificOutputSelector` (`nodes/output_items.h`); and
		// `kMpeDirectionItem`, `kMpeZoneItem` and `kMpeZoneChannelsItem` (`nodes/midi_device.h`), the
		// three pages of the MPE arm under the per-device MIDI page `midi_devices` chains to; and the five DX7 pages
		// (`nodes/dx.h`). Those
		// three are bespoke because their value is `MenuState` navigation state
		// (`mpe_direction`/`mpe_zone`) that a `Binding::get`/`set` -- handed only a
		// `const MenuContext&` -- cannot see, and the direction selector additionally computes its
		// title from that value.
		expect(distinct_items).to_equal(size_t(63));
		expect(distinct_items).to_equal(menu::kShippedCustomNodes); // one item per node, nothing shared

		const auto issues = menu::validate_tree(nodes::kAllRoots, {}, {}, {}, menu::ValidateOptions{});
		size_t too_many = 0;
		for (const menu::Issue& i : issues) {
			if (i.kind == menu::Issue::Kind::TooManyCustom) {
				too_many++;
			}
		}
		expect(too_many).to_equal(size_t(0));
	});

	it("owes no placeholder at all, and says so by identity rather than by a count", _ {
		// This is a SET rather than a count, because a count is a net with a hole in it: one
		// placeholder finished and another added somewhere else would cancel out, and the number that
		// says "the tree is not done" would not move.
		//
		// **The set is empty**: the file/sample family (`nodes/sample.h`) and
		// `nodes::kMidiDeviceLinked` / `nodes::kSpecificOutputSelector` (`nodes/output_items.h`) all
		// have real items. The example is kept, empty: it is the assertion a table that adds a *new*
		// placeholder fails, and it is the only one that names which node arrived.
		//
		// Named nodes, not string ids: two oscillators declare `FILE_BROWSER` under the same name
		// (`nodes/sound_osc.h`'s `SOURCE_NODES` macro), so a set keyed on the label could not tell
		// them apart. The comparison prints `id=name-string-id` pairs in node-id order, so a failure
		// says which node arrived rather than only that a count moved.
		select_language();
		const uint16_t assigned = menu::assign_node_ids(nodes::kAllRoots);

		// Sorted by node id, not by pointer: a `std::set<const Node*>` orders by address, which
		// varies with link order and would make the two sides of a failure hard to read against each
		// other.
		const auto describe = [](const std::set<const Node*>& nodes_in) {
			std::vector<std::string> parts;
			parts.reserve(nodes_in.size());
			for (const Node* n : nodes_in) {
				const uint16_t id = menu::node_id(*n);
				std::string entry = std::to_string(id);
				entry.insert(0, 4 - std::min<size_t>(4, entry.size()), '0'); // fixed width, so the sort is numeric
				parts.push_back(entry + "=" + std::to_string(n->name));
			}
			std::sort(parts.begin(), parts.end());
			std::string out;
			for (const std::string& part : parts) {
				out += part + " ";
			}
			return out.empty() ? std::string{"(none)"} : out;
		};
		const std::set<const Node*> want{}; // `menu::kPendingCustomNodes` is 0
		static_assert(menu::kPendingCustomNodes == 0);

		std::set<const Node*> found;
		for (uint16_t id = 1; id <= assigned; id++) {
			const Node* n = menu::node_by_id(id);
			if (n != nullptr && n->kind == menu::Kind::Custom && n->custom != nullptr && n->custom->is_placeholder()) {
				found.insert(n);
			}
		}
		expect(describe(found)).to_equal(describe(want));

		// And the rule itself agrees with the walk. There is no option that suppresses `PlaceholderCustom` (`validate.h`), so a
		// default-constructed `ValidateOptions` IS the strict one. (The
		// shortcut sweep stays on -- this is `kAllRoots`, the one caller for which it means
		// anything.)
		const auto strict = menu::validate_tree(nodes::kAllRoots, {}, {}, {}, menu::ValidateOptions{});
		std::set<const Node*> reported;
		for (const menu::Issue& i : strict) {
			if (i.kind == menu::Issue::Kind::PlaceholderCustom) {
				reported.insert(i.node);
			}
		}
		expect(describe(reported)).to_equal(describe(want));
	});

	it("numbers the tree when the application's registry is built, not only when a spec asks", _ {
		// `MenuScene::save_state`, `restore_state` and the shortcut-pad jump silently no-op unless
		// `assign_node_ids` has run, so `ui::scenes::assigned_node_ids()` is called from both
		// `menu_scene()` and `scene_registry()` and an application that built only its registry
		// still has numbered nodes.
		//
		// Written so it does not depend on which spec ran before it: the registry's own count is
		// compared against a fresh numbering of the very set it numbers, and the roots are then
		// checked against *that*.
		const uint16_t at_registry = deluge::ui::scenes::assigned_node_ids();
		expect(at_registry).to_be_greater_than(uint16_t(0));
		expect(menu::assign_node_ids(menu::nodes::kAllRoots)).to_equal(at_registry);
		for (const Node* root : menu::MenuScene::roots()) {
			expect(root).not_().to_be_null();
			if (root != nullptr) {
				expect(menu::node_id(*root)).not_().to_equal(uint16_t(0));
			}
		}
	});

	it("gives every shortcut target a node id, so the pad jump can name it", _ {
		(void)menu::assign_node_ids(nodes::kAllRoots);
		for (Root root : all_roots()) {
			for (bool second : {false, true}) {
				for (const Node* cell : menu::shortcut_layer(root, ShortcutsVersion::V3, second)) {
					if (cell != nullptr) {
						expect(menu::node_id(*cell)).not_().to_equal(uint16_t(0));
					}
				}
			}
		}
	});
});

describe shortcuts_profile("shell::BoardProfile without the shortcuts field", $ {
	it("still builds and runs a Shell over deluge_profile()", _ {
		// `BoardProfile` has no shortcuts field, and the profile the application uses builds and runs a `Shell`.
		const deluge::ui::shell::BoardProfile& p = deluge_profile();
		uitest::FakeSurfaceSet fake(deluge::ui::shell::kDelugeBoard, p);
		deluge::ui::shell::SceneRegistry reg = scene_registry();
		deluge::ui::shell::Shell shell{fake, p, reg, deluge::ui::shell::Services{}, deluge::ui::shell::ShellConfig{}};
		shell.init(deluge::ui::shell::SceneId{deluge::ui::shell::SceneKind::Null, 0});
		shell.tick(0);
		expect(p.sidebar_cols).to_equal(uint8_t(2));
	});
});
// clang-format on

// clang-format off
describe shortcuts_version_1("scenes::menu shortcut tables: the SHORTCUTS_VERSION_1 layer", $ {

	it("blinks no pad while the audio clip's marker editor is up on START or END, as updatePadLightsFor does", _ {
		MenuContext ctx = install_sound_context();
		ctx.root = Root::AudioClip;
		const spec::ShortcutLayout guard{ShortcutsVersion::V1};
		const MenuState st{};
		expect(menu::plan_blinks(ctx, st, nodes::audio_clip_waveform_start)).to_equal(menu::BlinkPlan{});
		expect(menu::plan_blinks(ctx, st, nodes::audio_clip_waveform)).to_equal(menu::BlinkPlan{});
		// An item with a pad of its own does blink there.
		expect(menu::plan_blinks(ctx, st, nodes::audio_clip_reverse).param.valid).to_be_true();
	});

	it("leaves every other root's layer alone, and the V3 layer as it was", _ {
		install_sound_context();
		// The version selects a layer here rather than editing one, so the V3 layer is untouched by V1.
		const Node* song_before = menu::shortcut_node(Root::Song, ShortcutsVersion::V3, false, 0, 7);
		const Node* second_before = menu::shortcut_node(Root::Sound, ShortcutsVersion::V3, true, 8, 0);
		const Node* midi_before = menu::shortcut_node(Root::MidiOrCv, ShortcutsVersion::V3, false, 11, 0);
		expect(menu::shortcut_node(Root::Song, ShortcutsVersion::V1, false, 0, 7)).to_equal(song_before);
		expect(menu::shortcut_node(Root::Sound, ShortcutsVersion::V1, true, 8, 0)).to_equal(second_before);
		expect(menu::shortcut_node(Root::MidiOrCv, ShortcutsVersion::V1, false, 11, 0)).to_equal(midi_before);
		expect(menu::shortcut_node(Root::Sound, ShortcutsVersion::V3, false, 0, 6)).to_equal(&nodes::sample0_interpolation);
		expect(menu::shortcut_node(Root::AudioClip, ShortcutsVersion::V3, false, 0, 6)).to_equal(&nodes::audio_clip_interpolation);
	});

	it("finds the V1 pad through shortcut_pos too, so the blink follows the version", _ {
		install_sound_context();
		// The reverse lookup reads the same layers, so it must move with them -- otherwise the pad a press opens and
		// the pad that blinks for the item it opened would disagree.
		const ShortcutPos pos = menu::shortcut_pos(Root::Sound, ShortcutsVersion::V1, nodes::sample0_end);
		expect(pos.valid).to_be_true();
		expect(pos.x).to_equal(uint8_t(0));
		expect(pos.y).to_equal(uint8_t(6));
	});
});

describe shortcut_blink_cadence("scenes::menu shortcut blink: legacy's counter", $ {
	using deluge::ui::widgets::grid::FlashColour;
	using deluge::ui::widgets::grid::PadFlash;

	// `SoundEditor::blinkShortcut` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`): the counter's even steps are the
	// 20 ms source phase, the odd steps the 180 ms param phase; `counter >> 1` is the cycle the
	// frequency masks are tested against.

	/// Every flash `fire_blink_step` makes for @p plan at each of @p steps, tagged with its step.
	const auto fire = [](const menu::BlinkPlan& plan, uint32_t first, uint32_t last) {
		std::vector<std::pair<uint32_t, PadFlash>> out;
		for (uint32_t step = first; step <= last; step++) {
			deluge::ui::test::GridRig rig;
			menu::fire_blink_step(rig.frame, plan, step);
			for (const PadFlash& f : rig.flashes.flashes()) {
				out.emplace_back(step, f);
			}
		}
		return out;
	};

	it("steps legacy's counter: 20 ms source phase, 180 ms param phase", _ {
		const uint32_t anchor = 1000;
		const std::pair<uint32_t, uint32_t> steps[] = {{0, 0}, {19, 0}, {20, 1}, {199, 1}, {200, 2}, {219, 2}, {220, 3}};
		for (const auto& [offset, step] : steps) {
			expect(menu::blink_step(anchor, anchor + offset)).to_equal(step);
		}
		expect(menu::ms_to_next_step(anchor, anchor)).to_equal(uint32_t{20});
		expect(menu::ms_to_next_step(anchor, anchor + 20)).to_equal(uint32_t{180});
		expect(menu::ms_to_next_step(anchor, anchor + 190)).to_equal(uint32_t{10});
		expect(uint32_t{menu::kBlinkCycleMs}).to_equal(uint32_t{200});
	});

	it("flashes a frequency-3 param pad on every fourth cycle only", _ {
		menu::BlinkPlan plan;
		plan.param = menu::ParamBlink{.x = 6, .y = 0, .valid = true, .freq_mask = 3};
		const auto got = fire(plan, 1, 17);
		expect(got.size()).to_equal(size_t(3));
		const uint32_t want_steps[] = {1, 9, 17};
		for (size_t i = 0; i < got.size() && i < 3; i++) {
			expect(got[i].first).to_equal(want_steps[i]);
			expect(got[i].second).to_equal(PadFlash{6, 0, FlashColour::Default});
		}
	});

	it("flashes a frequency-0 param pad on every cycle, a frequency-1 one on every other", _ {
		menu::BlinkPlan every;
		every.param = menu::ParamBlink{.x = 8, .y = 7, .valid = true, .freq_mask = 0};
		const auto a = fire(every, 0, 7);
		expect(a.size()).to_equal(size_t(4)); // steps 1, 3, 5, 7
		for (size_t i = 0; i < a.size(); i++) {
			expect(a[i].first).to_equal(uint32_t(2 * i + 1));
		}

		menu::BlinkPlan other;
		other.param = menu::ParamBlink{.x = 8, .y = 7, .valid = true, .freq_mask = 1};
		const auto b = fire(other, 0, 7);
		expect(b.size()).to_equal(size_t(2)); // steps 1, 5: cycles 0 and 2
		const uint32_t want_steps[] = {1, 5};
		for (size_t i = 0; i < b.size() && i < 2; i++) {
			expect(b[i].first).to_equal(want_steps[i]);
		}
	});

	it("flashes sources on the even steps at pad 14 + sx, and alternates to yellow on odd cycles when asked", _ {
		menu::BlinkPlan plan;
		plan.sources[1][1] = menu::SourceBlink{.freq_mask = 0, .colour = FlashColour::Default, .alternates = true};
		const auto got = fire(plan, 0, 5);
		expect(got.size()).to_equal(size_t(3)); // steps 0, 2, 4; nothing on the odd steps
		const std::pair<uint32_t, PadFlash> want[] = {{0, {15, 1, FlashColour::Default}},
		                                              {2, {15, 1, FlashColour::Yellow}},
		                                              {4, {15, 1, FlashColour::Default}}};
		for (size_t i = 0; i < got.size() && i < 3; i++) {
			expect(got[i].first).to_equal(want[i].first);
			expect(got[i].second).to_equal(want[i].second);
		}

		menu::BlinkPlan slow;
		slow.sources[0][4] = menu::SourceBlink{.freq_mask = 3, .colour = FlashColour::Palette6, .alternates = true};
		const auto s = fire(slow, 0, 17);
		expect(s.size()).to_equal(size_t(3)); // cycles 0, 4, 8
		const std::pair<uint32_t, PadFlash> want_slow[] = {{0, {14, 4, FlashColour::Palette6}},
		                                                   {8, {14, 4, FlashColour::Yellow}},
		                                                   {16, {14, 4, FlashColour::Palette6}}};
		for (size_t i = 0; i < s.size() && i < 3; i++) {
			expect(s[i].first).to_equal(want_slow[i].first);
			expect(s[i].second).to_equal(want_slow[i].second);
		}
	});
});
// clang-format on

namespace {} // namespace

// clang-format off
describe shortcut_blink_plan("scenes::menu shortcut blink plan", $ {

	it("folds the volume triple to POST_FX's pad on a strength page", _ {
		namespace p = deluge::modulation::params;
		const MenuContext& ctx = install_sound_context();
		MenuState post_fx{};
		post_fx.walk.patching_param = p::GLOBAL_VOLUME_POST_FX;
		post_fx.walk.patch_source = PatchSource::Aftertouch;
		const menu::BlinkPlan want = menu::plan_blinks(ctx, post_fx, nodes::patch_cable_strength_regular);
		expect(want.param.valid).to_be_true();
		for (const uint8_t param : {uint8_t{p::LOCAL_VOLUME}, uint8_t{p::GLOBAL_VOLUME_POST_REVERB_SEND}}) {
			MenuState st = post_fx;
			st.walk.patching_param = param;
			const menu::BlinkPlan got = menu::plan_blinks(ctx, st, nodes::patch_cable_strength_regular);
			expect(got.param).to_equal(want.param);
		}
	});
});



// clang-format on

DELUGE_SPEC(shortcuts_spec, shortcuts_transcription, shortcuts_shape, shortcuts_validation, shortcuts_profile,
            shortcuts_version_1, shortcut_blink_cadence, shortcut_blink_plan)
