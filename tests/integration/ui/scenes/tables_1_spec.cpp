/// @file
/// @brief The first menu tables: the seventeen sound-subtree roots (`src/ui/scenes/menu/nodes/*.cpp`).
///
/// Their shape, `validate_tree` over the seventeen roots, the relevance registry's names for every predicate the
/// tables use, one `MenuScene` render of the LPF page, and the note-range picker, which labels, edits, inserts, deletes
/// and scrolls its ranges as main's `MultiRange` does.

#include "base/notify/dirty_set.h"
#include "gui/l10n/strings.h"
#include "gui/ui/menu_view_of.h"
#include "hid/display/display.h"
#include "model/edits/setting_edit.h"
#include "model/song/song.h"
#include "processing/sound/sound_instrument.h"
#include "processing/sound/source_resources.h"
#include "project/song.h"
#include "support/fake_ports.h"
#include "support/matchers/address_of.h"
#include "support/menu_engine.h"
#include "support/mocks/fake_surfaces.h"
#include "support/printers/controller_mapping_printer.h"
#include "support/song_fixture.h"
#include "support/tables_1_fixtures.h"
#include "support/tables_2_fixtures.h"
#include "synth/sources/source_state.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/multi_range.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/menu/nodes/sound_osc.h"
#include "ui/scenes/menu/relevance.h"
#include "ui/scenes/menu/shortcuts.h"
#include "ui/scenes/menu/validate.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"
#include "ui/widgets/oled/value_steps.h"
#include "unit/ui/widgets/support/frames.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "support/menu_context.h"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.music.core;

#include "cppspec.hpp"

import deluge.ui.gfx.oled.metrics;

using namespace deluge::ui::scenes;
using deluge::l10n::String;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::Node;

namespace t1 = deluge::ui::scenes::spec::tables1;

namespace {

using deluge::test::matchers::address_of;

namespace nodes = deluge::ui::scenes::menu::nodes;
namespace bindings = deluge::ui::scenes::menu::bindings;

using deluge::synth::SourceRange;
using t1::Fixture;
using t1::fixture;
using t1::RangeFixture;
using t1::shown;
using t1::text_of;

/// @brief One picker row's label, as the port builds it.
std::string label_of(const MenuContext& ctx, int32_t index) {
	char buf[32];
	deluge::ui::shell::TextScratch scratch;
	return std::string{nodes::range_row_label(ctx, index, buf, sizeof(buf), scratch)};
}

/// @brief A `Shell` over `FakeSurfaceSet` with the application's scene registry, for the golden.
struct Rig {
	const deluge::ui::shell::BoardProfile& profile = deluge_profile();
	deluge::ui::shell::SceneRegistry reg = scene_registry();
	uitest::FakeSurfaceSet fake{deluge::ui::shell::kDelugeBoard, deluge_profile()};
	deluge::ui::shell::Shell shell{fake, profile, reg, deluge::ui::shell::Services{}, deluge::ui::shell::ShellConfig{}};

	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
	Rig() = default;

	/// @brief Tear the stack down, so every scene's `on_exit` always runs.
	///
	/// `MenuScene` is a process singleton (`ui/shell/scene.h`'s `SceneState` cache): an example that
	/// left it -- or anything pushed above it -- on the stack would make the NEXT example's
	/// `on_enter` see stale state instead of a fresh one, the cross-contamination
	/// `support/recorder_scene_fixtures.h`'s `~Rig` was written to stop (a leaked recorder there makes the next
	/// `on_enter` refuse outright and fails every later example). Popping
	/// unconditionally means every example starts from the same place whatever the one before it did.
	~Rig() {
		while (shell.stack().depth() > 0) {
			shell.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
		menu_scene().reset_process_state(); // each example starts with the rows a boot has
	}

	void open(const Node& root, const MenuContext& ctx) {
		(void)menu::assign_node_ids(nodes::kBatch1Roots);
		menu_scene().open(root, ctx);
		shell.init(deluge::ui::shell::SceneId{deluge::ui::shell::SceneKind::FirstApp, menu::node_id(root)});
	}
};

/// @brief Every node under `nodes::kBatch1Roots`, through children and chain targets, each once.
std::vector<const Node*> batch_nodes() {
	std::vector<const Node*> out;
	std::set<const Node*> seen;
	std::vector<const Node*> pending{nodes::kBatch1Roots.begin(), nodes::kBatch1Roots.end()};
	while (!pending.empty()) {
		const Node* node = pending.back();
		pending.pop_back();
		if (!seen.insert(node).second) {
			continue;
		}
		out.push_back(node);
		pending.insert(pending.end(), node->children.begin(), node->children.end());
		pending.insert(pending.end(), node->chain_targets.begin(), node->chain_targets.end());
	}
	return out;
}

} // namespace

// clang-format off
describe tables_1_shape("scenes::menu sound-subtree tables: shape", $ {
	it("declares seventeen roots, one per legacy top-level menu", _ {
		expect(nodes::kBatch1Roots.size()).to_equal(size_t(17));
	});

});

describe tables_1_values("scenes::menu sound-subtree tables: values", $ {

	it("has a registered name for every predicate the tables use", _ {
		for (const Node* node : batch_nodes()) {
			if (node->relevant == nullptr) {
				continue;
			}
			expect(menu::relevance::name_of(node->relevant)).not_().to_equal(std::string_view{"?"});
		}
		// The registry is hand-maintained (see `relevance.cpp`'s note): C++ cannot enumerate a
		// header's declarations, so what is checkable is that it has the documented number of rows,
		// that no row is null, and that no two rows share a name or a function.
		const auto registry = menu::relevance::registry();
		// The 21 predicates `relevance.h` declares plus the sixteen `nodes::relevant_*_iterance_step_*`
		// rows (`relevance.cpp`'s `static_assert` is the authority; this asserts the count is
		// deliberate). 21 + 16 = 37.
		expect(registry.size()).to_equal(size_t(39));
		for (size_t i = 0; i < registry.size(); i++) {
			expect(registry[i].fn).not_().to_be_null();
			expect(registry[i].name.empty()).to_be_false();
			for (size_t j = i + 1; j < registry.size(); j++) {
				expect(address_of(registry[i].fn)).not_().to_equal(address_of(registry[j].fn));
				expect(registry[i].name).not_().to_equal(registry[j].name);
			}
		}
	});
});

describe tables_1_validation("scenes::menu sound-subtree tables: validation", $ {
	it("validates clean, its FormattedTitle siblings told apart by their title_arg", _ {
		Fixture& f = fixture();
		const MenuContext contexts[] = {f.ctx};
		// Only the shortcut sweep is stood down, and only because this is a *subtree*: the rule is
		// quantified over every root's table, so pointed at these roots it would report every cell in
		// every other root's (`validate.h`'s `skip_shortcut_sweep`). Nothing else is: no
		// placeholder option is passed: every node in the tree has a real item.
		const auto issues =
		    menu::validate_tree(nodes::kBatch1Roots, contexts, nodes::kRangeSpecificNodes,
		                        nodes::kHalfPrecisionNodes, menu::ValidateOptions{.skip_shortcut_sweep = true});
		size_t duplicates = 0;
		size_t others = 0;
		for (const menu::Issue& i : issues) {
			if (i.kind == menu::Issue::Kind::DuplicateName) {
				duplicates++;
			}
			else {
				others++;
			}
		}
		// The sample recorders, oscillator levels and FM modulator levels share an l10n id in pairs;
		// legacy tells each pair apart with a `FormattedTitle` argument, which is their `title_arg`.
		expect(duplicates).to_equal(size_t(0));
		expect(others).to_equal(size_t(0));
	});

	it("reports no placeholder, even when strict", _ {
		Fixture& f = fixture();
		const MenuContext contexts[] = {f.ctx};
		// This tree is clean under the default (strict) options: both file selectors, the
		// four sample loop points and both audio recorders have real items (`nodes/sample.h`).
		// `tests/integration/ui/scenes/sample_items_spec.cpp` pins which item each of those nodes got, and this
		// is the same claim `output_items_spec.cpp` makes over `kAllRoots`, made here over `kBatch1Roots`.
		const auto issues =
		    menu::validate_tree(nodes::kBatch1Roots, contexts, nodes::kRangeSpecificNodes,
		                        nodes::kHalfPrecisionNodes, menu::ValidateOptions{.skip_shortcut_sweep = true});
		size_t placeholders = 0;
		for (const menu::Issue& i : issues) {
			if (i.kind == menu::Issue::Kind::PlaceholderCustom) {
				placeholders++;
			}
			expect(i.kind).not_().to_equal(menu::Issue::Kind::NullCustom);
		}
		expect(placeholders).to_equal(size_t(0));
	});

	it("assigns an id to every node under kBatch1Roots", _ {
		Fixture& f = fixture();
		const MenuContext contexts[] = {f.ctx};
		(void)menu::validate_tree(nodes::kBatch1Roots, contexts, {}, {},
		                          menu::ValidateOptions{.skip_shortcut_sweep = true});
		for (const Node* root : nodes::kBatch1Roots) {
			expect(menu::node_id(*root)).not_().to_equal(uint16_t(0));
			for (const Node* kid : root->children) {
				expect(menu::node_id(*kid)).not_().to_equal(uint16_t(0));
			}
		}
	});
});

describe tables_1_pixels("scenes::menu sound-subtree tables: pixels", $ {
	it("renders the LPF page", _ {
		Fixture& f = fixture();
		deluge::base::notify::dirty().drain();
		Rig r;
		const Node* filters = nodes::kSoundFiltersChildren[0];
		r.open(*filters->children[0], f.ctx);
		r.shell.tick(0);
		expect_golden(self, "ui/menu/tables1_lpf_48.pbm", r.fake.pbm(0));
	});
});

describe tables_1_range_picker("scenes::menu sound-subtree tables: the multi-range picker", $ {

	it("names a black-key top note with the flat glyph in a flat key", _ {
		// In a key spelled with flats, a black key's name is the next letter up and the font's flat glyph.
		RangeFixture f{3};
		const int16_t tops[] = {46, 70, 32767}; // A#1/Bb1, A#3/Bb3, the top
		f.set_tops(tops);
		deluge::project::Song model;
		model.scale.key.mode = deluge::music::PitchClassSet{0, 2, 4, 5, 7, 9, 11};
		f.ctx.model = &model;

		const std::string flat_b3 = std::string{"B"} + deluge::ui::gfx::oled::kFlatGlyph + "3";
		model.scale.key.root = 5; // F major
		const std::string flats = label_of(f.ctx, 1);
		expect(flats.substr(flats.size() - flat_b3.size())).to_equal(flat_b3);
		model.scale.key.root = 0; // C major
		const std::string sharps = label_of(f.ctx, 1);
		expect(sharps.substr(sharps.size() - 3)).to_equal(std::string{"A#3"});
		expect(flats.size()).to_equal(sharps.size());
	});

	it("chains to the node it stood in for, and its chain_targets are the range-specific set", _ {
		// `MultiRange::selectButtonPress` returns the item the picker was heading to; the port's equivalent pair is
		// `MenuWalkState::pending_after_range` and this hook.
		RangeFixture f{2};
		menu::MenuState st{};
		expect(nodes::multi_range_chain(f.ctx, st)).to_be_null(); // nothing pending -> ascend
		st.walk.pending_after_range = &nodes::source0_transpose;
		expect(nodes::multi_range_chain(f.ctx, st)).to_equal(&nodes::source0_transpose);

		// The span has to be the whole `range_specific` set, because any one of them can be what
		// `permission_for` refused. Asserted against `nodes::kRangeSpecificNodes` itself so the two
		// lists cannot drift (`nodes/multi_range.h` says why it is spelled twice).
		expect(nodes::kMultiRangeChain.size()).to_equal(nodes::kRangeSpecificNodes.size());
		for (const Node* n : nodes::kRangeSpecificNodes) {
			expect(nodes::kMultiRangeChain).to_contain(n);
		}
		// And the picker itself is NOT range-specific -- see `nodes/multi_range.h`: it would recurse.
		expect(nodes::multi_range.range_specific).to_be_false();
	});

	it("getOrCreateFirstRange is run for a zero-range source", _ {
		// `checkPermissionToBeginSessionForRangeSpecificParam` creates the source's first range
		// before answering anything; `permission_for` is a pure predicate and does not.
		// `menu::ensure_first_range` does it, and
		// `MenuScene::enter_child` is what calls it.
		RangeFixture f{0};
		expect(menu::range_count(f.ctx)).to_equal(int32_t(0));
		expect(spec::menu_engine(f.ctx, *f.song.song).range).to_be_null();

		expect(menu::ensure_first_range(f.ctx)).to_be_true();
		// One range now exists, and the context points at it, so a range-dependent item opens rather than
		// bouncing to a one-row picker.
		expect(menu::range_count(f.ctx)).to_equal(int32_t(1));
		expect(spec::menu_engine(f.ctx, *f.song.song).range).not_().to_be_null();
		expect(static_cast<int>(f.ctx.range_index)).to_equal(0);
		expect(menu::permission_for(nodes::source0_transpose, f.ctx)).to_equal(menu::Permission::Yes);
		// `SourceResources::getOrCreateFirstRange` gives the new range the top of the keyboard.
		expect(menu::range_top_note(f.ctx, 0)).to_equal(int32_t(32767));

		// Idempotent: a second call must not add a second range.
		expect(menu::ensure_first_range(f.ctx)).to_be_true();
		expect(menu::range_count(f.ctx)).to_equal(int32_t(1));
	});

	it("deletes through the sound port, the cursor going to the range below, and not while a popup is up", _ {
		// `deletePress` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp` `MultiRange::deletePress`): nothing
		// while an edge is edited or a popup is up.
		RangeFixture f{3};
		auto* sound = static_cast<SoundInstrument*>(f.song.instrument);
		menu::MenuState state{};
		state.list[0].cursor = 2;
		MenuContext gated = f.ctx;
		spec::HeldPorts popup{gated};
		popup.ui.popup = true;
		nodes::range_delete_press(gated, state);
		expect(static_cast<int32_t>(std::ssize(sound->sourceResources[0].ranges))).to_equal(3);
		state.edit_edge = deluge::ui::widgets::oled::RangeEdge::Left;
		nodes::range_delete_press(f.ctx, state);
		expect(static_cast<int32_t>(std::ssize(sound->sourceResources[0].ranges))).to_equal(3);
		state.edit_edge = deluge::ui::widgets::oled::RangeEdge::Off;
		nodes::range_delete_press(f.ctx, state);
		expect(static_cast<int32_t>(std::ssize(sound->sourceResources[0].ranges))).to_equal(2);
		expect(static_cast<int32_t>(state.list[0].cursor)).to_equal(1);
		expect(static_cast<int32_t>(state.walk.range_choice)).to_equal(1);
		display->cancelPopup();

		// `selectEncoderAction` is refused whole while a popup is up (`MultiRange::selectEncoderAction` in
		// `origin/main:src/deluge/gui/menu_item/multi_range.cpp`): the turn moves no cursor.
		menu::MenuState picker{};
		picker.list[0].cursor = 0;
		{
			deluge::ui::test::Rig48 rig;
			rig.input.turn = 1;
			nodes::kMultiRangeItem.draw(rig.frame, gated, picker);
			expect(static_cast<int32_t>(picker.list[0].cursor)).to_equal(0);
		}
		{
			deluge::ui::test::Rig48 rig;
			rig.input.turn = 1;
			nodes::kMultiRangeItem.draw(rig.frame, f.ctx, picker);
			expect(static_cast<int32_t>(picker.list[0].cursor)).to_equal(1);
		}
	});

	it("moves to a played note's range as noteOnToChangeRange does, a note at a range's top inside it, and not mid-edge", _ {
		// `MultiRange::noteOnToChangeRange` and `SourceResources::getRangeIndex`: the first range whose top is at or above the note.
		RangeFixture f{3};
		auto* sound = static_cast<SoundInstrument*>(f.song.instrument);
		const int16_t tops[] = {40, 60, 32767};
		for (int32_t i = 0; i < 3; i++) {
			sound->sourceResources[0].ranges.getElement(i)->topNote = tops[i];
		}
		deluge::edits::recordRanges(*sound, 0);
		MenuContext ctx = spec::ctx_of(*f.song.song, deluge::gui::menuViewOf(f.song.clip), 0, false, false, false,
		                               /*kit_global_fx=*/false);
		menu::MenuState picker{};
		picker.list[0].cursor = 2;
		expect(nodes::range_note_press(ctx, picker, 40)).to_be_true();
		expect(static_cast<int32_t>(picker.list[0].cursor)).to_equal(0);
		expect(static_cast<int32_t>(ctx.range_index)).to_equal(0);
		expect(static_cast<int32_t>(sound->sourceResources[0].getRangeIndex(40))).to_equal(0);
		picker.edit_edge = deluge::ui::widgets::oled::RangeEdge::Right;
		expect(nodes::range_note_press(ctx, picker, 70)).to_be_false();
		expect(static_cast<int32_t>(picker.list[0].cursor)).to_equal(0);
	});

	it("selects a range the way setCurrentMultiRange does", _ {
		RangeFixture f{3};
		menu::select_range(f.ctx, 2);
		expect(static_cast<int>(f.ctx.range_index)).to_equal(2);
		expect(spec::menu_engine(f.ctx, *f.song.song).range).to_equal(spec::menu_engine(f.ctx, *f.song.song).source->ranges.getElement(2));
		// Out of range is ignored rather than clamped -- every caller has clamped already.
		menu::select_range(f.ctx, 7);
		expect(static_cast<int>(f.ctx.range_index)).to_equal(2);
	});
});
// clang-format on

// clang-format off
// clang-format on

DELUGE_SPEC(tables_1_spec, tables_1_shape, tables_1_values, tables_1_validation, tables_1_pixels, tables_1_range_picker)
