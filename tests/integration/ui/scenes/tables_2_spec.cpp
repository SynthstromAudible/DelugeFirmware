/// @file
/// @brief The second menu tables -- the whole sound-editor root.
///
/// These tables cover the six sound subtrees (filters, compressor, unison, oscillators, envelopes, LFOs) and the root
/// itself with everything else hanging off it: actions, master, arpeggiator, randomizer, FX, sidechain, voice, bend,
/// the sequence direction and the output-MIDI page. Checked here: `validate_tree` over the root, the `select_chain`
/// edges and their targets, the patch-cable items, the writes whose effect a read cannot see, and the `MenuScene`
/// renders of the root list and the cable pages.

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/cables.h"
#include "libdeluge/board.h"
#include "libdeluge/control_surface.h"
#include "model/lane_owner.h"
#include "modulation/params/param.h"
#include "ports/menu_view_of.h"
#include "project/arp_record.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "support/param_values.h"
#include "support/sound_fixtures.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/patch_cables.h"
#include "ui/scenes/menu/nodes/sound_actions.h"
#include "ui/scenes/menu/nodes/sound_arp.h"
#include "ui/scenes/menu/nodes/sound_bend.h"
#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/menu/nodes/sound_fx.h"
#include "ui/scenes/menu/nodes/sound_master.h"
#include "ui/scenes/menu/nodes/sound_root.h"
#include "ui/scenes/menu/nodes/sound_sidechain.h"
#include "ui/scenes/menu/nodes/sound_unison.h"
#include "ui/scenes/menu/nodes/sound_voice.h"
#include "ui/scenes/menu/relevance.h"
#include "ui/scenes/menu/shortcuts.h"
#include "ui/scenes/menu/validate.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"

#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/sound/source_resources.h"

#include "base/notify/notice_queue.h"
#include "support/menu_engine.h"
#include "support/popup_capture.h"
#include "support/song_fixture.h"
#include "support/tables_2_fixtures.h"

#include "support/mocks/fake_surfaces.h"
#include "support/printers/controller_mapping_printer.h"
#include "support/printers/param_id_printer.h"

#include "support/matchers/address_of.h"

#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "support/menu_context.h"

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.instruments.classic.patch;
import deluge.ui.widgets.core.style;
import deluge.ui.shell.profile;
import deluge.ui.shell.profiles.deluge;
import deluge.ui.shell.router;
import deluge.ui.shell.scene;
import deluge.ui.shell.shell;

using namespace deluge::ui::scenes;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::Node;

namespace t2 = deluge::ui::scenes::spec::tables2;

namespace {

using deluge::test::matchers::address_of;

namespace nodes = deluge::ui::scenes::menu::nodes;
namespace bindings = deluge::ui::scenes::menu::bindings;

using t2::chain_name;
using t2::chain_targets_contain;
using t2::fixture;
using t2::install;
using t2::kit_fixture;
using t2::KitRig;
using t2::Rigged;
using t2::seed_cable;
using t2::select_drum;
using t2::shown;
using t2::text_of;

/// @brief Reach `Output::activeClip`, which is `protected` (`model/output.h`) and whose only public setter also
/// re-sends
///        MIDI program changes. The [class.protected] route: the pointer-to-member is formed inside a derived class;
///        never instantiated.
struct OutputPeek : ::Output {
	static Clip*& active_clip_of(::Output& out) { return out.*(&OutputPeek::activeClip); }
};

/// @brief A `Shell` over `FakeSurfaceSet` with the application's scene registry, for the goldens.
struct Rig {
	const deluge::ui::shell::BoardProfile& profile;
	deluge::ui::shell::SceneRegistry reg = scene_registry();
	uitest::FakeSurfaceSet fake;
	deluge::ui::shell::Shell shell{fake, profile, reg, deluge::ui::shell::Services{}, deluge::ui::shell::ShellConfig{}};

	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;

	/// @brief Tear the stack down, so every scene's `on_exit` always runs.
	///
	/// `MenuScene` is a process singleton (`ui/shell/scene.cppm`'s `SceneState` cache): an example that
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

	explicit Rig(const DelugeBoard& board = deluge::ui::shell::kDelugeBoard,
	             const deluge::ui::shell::BoardProfile& p = deluge_profile())
	    : profile(p), fake(board, p) {}

	void open(const Node& root, const MenuContext& ctx) {
		(void)menu::assign_node_ids(nodes::kSoundRootRoots);
		menu_scene().open(root, ctx);
		shell.init(deluge::ui::shell::SceneId{deluge::ui::shell::SceneKind::FirstApp, menu::node_id(root)});
	}

	/// @brief One select-encoder press edge, at its own matrix position (`kMatrix`,
	///        `ui/shell/profiles/deluge.cpp` -- the same (4, 3) `menu_scene_spec.cpp` names).
	///
	/// The patch-cable strength and source-selection pages are
	/// reached only through a select press, so a golden of either has to press one.
	void enter(uint32_t at_ms) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, 4, 3, 255}, at_ms);
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, 4, 3, 0}, at_ms);
	}
};

/// @brief A 128x64 single-panel board, so the same scene can be recorded at the other shipped
///        panel geometry (the shape `menu_scene_spec.cpp` established).
constexpr DelugeDisplayDesc kDisplays64[] = {{128, 64, 0}};

DelugeBoard board_64() {
	DelugeBoard b = deluge::ui::shell::kDelugeBoard;
	b.display_height = 64;
	b.display_count = 1;
	b.displays = kDisplays64;
	return b;
}

const deluge::ui::shell::BoardProfile& profile_64() {
	static const deluge::ui::shell::BoardProfile p = [] {
		static constexpr const deluge::ui::widgets::core::Style* kStyles[] = {
		    &deluge::ui::widgets::core::kDelugeStyle64};
		deluge::ui::shell::BoardProfile q = deluge_profile();
		q.style_by_index = kStyles;
		return q;
	}();
	return p;
}

/// @brief Is @p target named by some node's static `children` span, anywhere in the whole tree?
///
/// The point of the chain-only pages is that the answer is *no* for four of them: nothing but a
/// `chain_targets` span reaches them, in the port or in legacy.
bool reachable_by_children(const Node* target) {
	std::vector<const Node*> stack(nodes::kAllRoots.begin(), nodes::kAllRoots.end());
	std::set<const Node*> seen;
	while (!stack.empty()) {
		const Node* n = stack.back();
		stack.pop_back();
		if (n == nullptr || !seen.insert(n).second) {
			continue;
		}
		for (const Node* c : n->children) {
			if (c == target) {
				return true;
			}
			stack.push_back(c);
		}
		// Chain targets are traversed (so a page reached only *below* a chained page is still
		// searched) but never counted as a `children` hit themselves.
		for (const Node* t : n->chain_targets) {
			stack.push_back(t);
		}
	}
	return false;
}

} // namespace

// clang-format off

describe tables_2_values("scenes::menu sound-editor tables: values", $ {

	it("shows the per-finger bend range wherever legacy shows it", _ {
		// `perFingerBendRangeMenu` lives only inside `bendMenu`, i.e. at
		// `navigationDepth == 1`, where `bend_range::PerFinger::isRelevant`'s first arm short-circuits to true --
		// so legacy always draws it on the Bend Range page, including on a synth where
		// `editingKit()` is false. The node must agree, or the page loses one of its two items.
		Rigged& synth = fixture();
		expect(nodes::bend_range_per_finger.relevant).to_be_null();
		expect(menu::bindings::relevant(nodes::bend_range_per_finger, synth.ctx)).to_be_true(); // a melodic track's row
		expect(nodes::bend.relevant).not_().to_be_null();
		if (nodes::bend.relevant != nullptr) {
			expect(nodes::bend.relevant(synth.ctx)).to_be_true();
		}
		// ... while `drumBendRangeMenu`, the same class as a *root child* at depth 0, is kit-only.
		// Its row applies on a kit row's sound drum alone (`kOnSoundDrum`).
		expect(menu::bindings::relevant(nodes::drum_bend_range, synth.ctx)).to_be_false();
		KitRig& kit = kit_fixture();
		const MenuContext kit_ctx = select_drum(kit, kit.drum_a);
		expect(menu::bindings::relevant(nodes::drum_bend_range, kit_ctx)).to_be_true();
		install(synth.ctx, synth.song.song);
	});

});

describe tables_2_validation("scenes::menu sound-editor tables: validation", $ {
	it("validates the sound root clean", _ {
		Rigged& f = fixture();
		const MenuContext contexts[] = {f.ctx};
		const auto issues = menu::validate_tree(
		    nodes::kSoundRootRoots, contexts, nodes::kRangeSpecificNodes, nodes::kHalfPrecisionNodes,
		    menu::ValidateOptions{.skip_shortcut_sweep = true});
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
		// Everything legacy names twice under one parent is told apart: the `FormattedTitle` siblings
		// (the sample recorders, oscillator and FM modulator levels, `env1Menu`..`env4Menu`) by their
		// `title_arg`, and the rest by `validate.cpp`'s `co_visible` -- the randomizer's eleven
		// sound/MIDI pairs, the arpeggiator's rhythm, sequence-length and note-mode twins, and
		// `bendMenu` beside `drumBendRangeMenu` -- because no context shows both.
		expect(duplicates).to_equal(size_t(0));
		expect(others).to_equal(size_t(0));
	});

});

describe tables_2_chaining("scenes::menu sound-editor tables: selectButtonPress chaining", $ {

	it("declares the four chain-only arp pages exactly as their legacy base class reads and writes", _ {
		// `arpOctaveModeToNoteModeMenu` and its three relatives add only the chain to the reads and writes of their
		// base classes (`origin/main:src/deluge/gui/menu_item/arpeggiator/octave_mode.h`,
		// `origin/main:src/deluge/gui/menu_item/arpeggiator/note_mode.h` and
		// `origin/main:src/deluge/gui/menu_item/arpeggiator/note_mode_for_drums.h`; only
		// `origin/main:src/deluge/gui/menu_item/arpeggiator/octave_mode.h` overrides `selectButtonPress`), so each must
		// be indistinguishable from the page already in `arpPatternMenu` apart from the chain itself. Comparing against
		// the sibling node -- not against a copy of the field values -- is what makes this fail if one drifts.
		struct Twin {
			const Node* chained;
			const Node* plain;
		};
		const Twin twins[] = {
		    {&nodes::arp_octave_mode_to_note_mode, &nodes::arp_octave_mode},
		    {&nodes::arp_octave_mode_to_note_mode_drums, &nodes::arp_octave_mode},
		    {&nodes::arp_note_mode_from_octave_mode, &nodes::arp_note_mode},
		    {&nodes::arp_note_mode_from_octave_mode_drums, &nodes::arp_note_mode_drums},
		};
		for (const Twin& t : twins) {
			expect(t.chained->name).to_equal(t.plain->name);
			expect(t.chained->title).to_equal(t.plain->title);
			expect(static_cast<int>(t.chained->kind)).to_equal(static_cast<int>(t.plain->kind));
			expect(address_of(t.chained->relevant)).to_equal(address_of(t.plain->relevant));
			expect(address_of(t.chained->bind.get)).to_equal(address_of(t.plain->bind.get));
			expect(address_of(t.chained->bind.set)).to_equal(address_of(t.plain->bind.set));
			expect(static_cast<const void*>(t.chained->bind.names.data()))
			    .to_equal(static_cast<const void*>(t.plain->bind.names.data()));
			// ... and is a page in its own right, not one of the plain ones under another name.
			expect(t.chained).not_().to_equal(t.plain);
		}
	});

	it("numbers every chain target, including the four pages no children span reaches", _ {
		// The reachability rule: `assign_node_ids` follows `chain_targets` as well as `children`,
		// or `SceneId::arg` could not name a chained page and `MenuScene::on_enter` could not
		// restore one. Asserted over the WHOLE tree, since that is the walk the app performs.
		(void)menu::assign_node_ids(nodes::kAllRoots);
		const Node* chained[] = {
		    &nodes::arp_octave_mode_to_note_mode,       &nodes::arp_octave_mode_to_note_mode_drums,
		    &nodes::arp_note_mode_from_octave_mode,     &nodes::arp_note_mode_from_octave_mode_drums,
		    &nodes::unison_spread,                      &nodes::voice_count,
		};
		for (const Node* n : chained) {
			const uint16_t id = menu::node_id(*n);
			expect(id).not_().to_equal(uint16_t(0));
			expect(menu::node_by_id(id)).to_equal(n);
		}
		// The four arp pages are reachable ONLY through a chain -- no span in the tree names them.
		const Node* chain_only[] = {&nodes::arp_octave_mode_to_note_mode,
		                            &nodes::arp_octave_mode_to_note_mode_drums,
		                            &nodes::arp_note_mode_from_octave_mode,
		                            &nodes::arp_note_mode_from_octave_mode_drums};
		for (const Node* n : chain_only) {
			expect(reachable_by_children(n)).to_be_false();
		}
		// ... while `unison_spread` and `voice_count` are ordinary columns as well as chain targets.
		expect(reachable_by_children(&nodes::unison_spread)).to_be_true();
		expect(reachable_by_children(&nodes::voice_count)).to_be_true();
	});

	it("sets select_chain and chain_targets together, everywhere in the tree", _ {
		// `Flag::ChainTargetsMismatch`: a hook with no targets is a page nothing can number; targets
		// with no hook is a page nothing can open. Checked over `kAllRoots` through the validator
		// itself, so the rule is exercised and not merely present.
		Rigged& f = fixture();
		const MenuContext contexts[] = {f.ctx};
		const auto issues =
		    menu::validate_tree(nodes::kAllRoots, contexts, {}, {},
		                        menu::ValidateOptions{.skip_shortcut_sweep = true});
		size_t mismatches = 0;
		for (const menu::Issue& i : issues) {
			if (i.kind == menu::Issue::Kind::FlagMismatch
			    && i.detail == static_cast<uint16_t>(menu::Flag::ChainTargetsMismatch)) {
				mismatches++;
			}
		}
		expect(mismatches).to_equal(size_t(0));
	});
});

describe tables_2_patch_cables("scenes::menu sound-editor tables: the patch-cable items", $ {

	it("chains every PATCHED node, and only those", _ {
		// The affected set, measured by `dynamic_cast<PatchedParam*>` over a lockstep walk, is
		// **exactly** the nodes with `bind.param.kind == PATCHED`, 53 of them.
		// That equality is what `with_patch_chain` is applied on, so it is what is pinned here:
		// every PATCHED node chains to `source_selection_regular`, and no node that chains there is
		// anything else.
		size_t patched = 0;
		size_t chained_to_picker = 0;
		std::vector<const Node*> stack(nodes::kAllRoots.begin(), nodes::kAllRoots.end());
		std::set<const Node*> seen;
		while (!stack.empty()) {
			const Node* n = stack.back();
			stack.pop_back();
			if (n == nullptr || !seen.insert(n).second) {
				continue;
			}
			for (const Node* c : n->children) {
				stack.push_back(c);
			}
			for (const Node* t : n->chain_targets) {
				stack.push_back(t);
			}
			// Main's PatchedParam items: a sound's patched params, and its arp rate (here the arp's, patching to its
			// matrix destination)
			const bool is_patched = n->bind.patch_destination.has_value();
			const bool to_picker = chain_targets_contain(*n, &nodes::source_selection_regular);
			if (is_patched) {
				patched++;
			}
			if (to_picker) {
				chained_to_picker++;
			}
			// Named rather than counted, so a failure says which node lost (or gained) its chain.
			expect(text_of(n->name) + (is_patched ? " PATCHED" : " -")).to_equal(text_of(n->name)
			                                                                    + (to_picker ? " PATCHED" : " -"));
		}
		// main's 53, and the DX7's transpose, amp mod and level (OSC1's columns in DX7 mode, the port's own)
		expect(patched).to_equal(size_t(56));
		expect(chained_to_picker).to_equal(size_t(56));
	});

	it("gives a cable it creates the polarity the page was showing, not the source's default", _ {
		// The half of main's write path that is not the value: `getModelStack(..., allowCreation = true)` calls
		// `setPatchCablePolarity(polarity_in_the_ui_)` on the `!patch_cable_exists_` arm
		// (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`), so a polarity the user chose *before* the
		// cable existed survives its creation.
		//
		// `PatchCableSet::getPatchCableIndex` (`modulation/patch/patch_cable_set.cpp`) already
		// gives a new cable `setDefaultPolarity()`, so the *default* needs no help -- what would be lost is a chosen
		// one. Hence the sentinel below: the page is put in the polarity that is NOT the source's default, and the
		// created cable must come out in it.
		Rigged& f = fixture();
		install(f.ctx, f.song.song);

		constexpr PatchSource kSource = PatchSource::Envelope3;
		deluge::instruments::classic::patch::CableTarget learn = deluge::instruments::classic::patch::CableTarget::depth_of(deluge::modulation::params::LOCAL_HPF_RESONANCE, kSource);
		PatchCableSet* set = spec::menu_engine(f.ctx, *f.song.song).params->getPatchCableSetAllowJibberish();
		expect(set).not_().to_be_null();
		expect(set->getPatchCableIndex(kSource, [] {
			deluge::instruments::classic::patch::CableTarget d = deluge::instruments::classic::patch::CableTarget::param(deluge::modulation::params::LOCAL_HPF_RESONANCE);
			return d;
		}())).to_equal(kNoSelection); // no such cable yet

		// The page, in the polarity opposite to what a fresh cable would be given.
		const Polarity fresh = PatchCable::getDefaultPolarity(kSource);
		const Polarity chosen = fresh == Polarity::Bipolar ? Polarity::Unipolar : Polarity::Bipolar;
		expect(deluge::instruments::classic::has_polarity(kSource)).to_be_true();

		menu::MenuState st{};
		st.walk.patching_param = deluge::modulation::params::LOCAL_HPF_RESONANCE;
		st.walk.patch_source = kSource;
		st.walk.patch_polarity = chosen;
		st.edit_int = 2000;
		nodes::kPatchCableStrengthRegularItem.commit(f.ctx, st);

		deluge::instruments::classic::patch::CableTarget destination = deluge::instruments::classic::patch::CableTarget::param(deluge::modulation::params::LOCAL_HPF_RESONANCE);
		const uint8_t created = set->getPatchCableIndex(kSource, destination);
		expect(created).not_().to_equal(kNoSelection); // the write created it
		expect(static_cast<int>(set->patchCables[created].polarity)).to_equal(static_cast<int>(chosen));
		// The cable's record, which a save writes, holds the same polarity.
		const std::optional<size_t> record = set->records().find(kSource, destination);
		expect(record.has_value()).to_be_true();
		expect(static_cast<int>(set->records()[*record].polarity)).to_equal(static_cast<int>(chosen));
		// ... and that really is a different answer from the one creation alone would have given.
		expect(static_cast<int>(chosen)).not_().to_equal(static_cast<int>(fresh));

		// `on_focus` reads it back off the cable, which is `PatchCableStrength::beginSession`'s own arm
		// (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`).
		menu::MenuState reopened{};
		reopened.walk.patching_param = deluge::modulation::params::LOCAL_HPF_RESONANCE;
		reopened.walk.patch_source = kSource;
		nodes::kPatchCableStrengthRegularItem.on_focus(f.ctx, reopened);
		expect(static_cast<int>(reopened.walk.patch_polarity)).to_equal(static_cast<int>(chosen));
	});

	it("names its own cable's address as the strength page's automation", _ {
		Rigged& f = fixture();
		install(f.ctx, f.song.song);
		menu::MenuState st{};
		st.walk.patching_param = deluge::modulation::params::LOCAL_LPF_FREQ;
		st.walk.patch_source = PatchSource::Envelope1;
		deluge::instruments::classic::patch::CableTarget destination = deluge::instruments::classic::patch::CableTarget::param(deluge::modulation::params::LOCAL_LPF_FREQ);
		const auto address = nodes::kPatchCableStrengthRegularItem.automation_address(f.ctx, st);
		expect(nodes::kPatchCableStrengthRegularItem.is_automation_item()).to_be_true();
		expect(address.has_value()).to_be_true();
		if (address.has_value()) {
			expect(address->id).to_equal(deluge::bridge::cable_depth(PatchSource::Envelope1, destination));
		}
		expect(nodes::kPatchCablesItem.is_automation_item()).to_be_false();
	});

	it("gives a cable it creates from a horizontal page's column the source's default polarity", _ {
		// `getModelStack(..., allowCreation = true)` applies the shown polarity only `!isInHorizontalMenu()`
		// (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`): a column's new cable takes its source's
		// default.
		Rigged& f = fixture();
		install(f.ctx, f.song.song);
		constexpr PatchSource kSource = PatchSource::LfoGlobal1;
		const Polarity fresh = PatchCable::getDefaultPolarity(kSource);
		menu::MenuState st{};
		st.depth = 0;
		st.path[0] = &nodes::sidechain; // a horizontal page, its columns custom items among them
		st.walk.patching_param = deluge::modulation::params::LOCAL_HPF_MORPH;
		st.walk.patch_source = kSource;
		st.walk.patch_polarity = fresh == Polarity::Bipolar ? Polarity::Unipolar : Polarity::Bipolar;
		st.edit_int = 1200;
		nodes::kPatchCableStrengthRegularItem.commit(f.ctx, st);
		PatchCableSet* set = spec::menu_engine(f.ctx, *f.song.song).params->getPatchCableSetAllowJibberish();
		deluge::instruments::classic::patch::CableTarget destination = deluge::instruments::classic::patch::CableTarget::param(deluge::modulation::params::LOCAL_HPF_MORPH);
		const uint8_t created = set->getPatchCableIndex(kSource, destination);
		expect(created).not_().to_equal(kNoSelection);
		expect(static_cast<int>(set->patchCables[created].polarity)).to_equal(static_cast<int>(fresh));
	});

	it("flips an existing cable's polarity in the engine and the record", _ {
		Rigged& f = fixture();
		install(f.ctx, f.song.song);
		constexpr PatchSource kSource = PatchSource::LfoGlobal1;
		deluge::instruments::classic::patch::CableTarget learn = deluge::instruments::classic::patch::CableTarget::depth_of(deluge::modulation::params::LOCAL_OSC_A_PITCH_ADJUST, kSource);
		expect(seed_cable(f.ctx, learn, 1500)).to_be_true();
		PatchCableSet* set = spec::menu_engine(f.ctx, *f.song.song).params->getPatchCableSetAllowJibberish();
		deluge::instruments::classic::patch::CableTarget destination = deluge::instruments::classic::patch::CableTarget::param(deluge::modulation::params::LOCAL_OSC_A_PITCH_ADJUST);
		const uint8_t index = set->getPatchCableIndex(kSource, destination);
		expect(index).not_().to_equal(kNoSelection);
		const Polarity flipped = set->patchCables[index].polarity == Polarity::Bipolar ? Polarity::Unipolar
		                                                                              : Polarity::Bipolar;

		menu::MenuState st{};
		st.walk.patching_param = deluge::modulation::params::LOCAL_OSC_A_PITCH_ADJUST;
		st.walk.patch_source = kSource;
		nodes::kPatchCableStrengthRegularItem.stage_polarity(st, flipped);
		nodes::kPatchCableStrengthRegularItem.write_polarity(f.ctx, st, flipped);
		expect(static_cast<int>(st.walk.patch_polarity)).to_equal(static_cast<int>(flipped));
		const uint8_t after = set->getPatchCableIndex(kSource, destination);
		expect(static_cast<int>(set->patchCables[after].polarity)).to_equal(static_cast<int>(flipped));
		expect(static_cast<int>(set->records()[after].polarity)).to_equal(static_cast<int>(flipped));
		expect(cableValueForTest(*set, set->patchCables[after])).not_().to_equal(0); // the strength stays
	});

	it("refuses a strength write on a full cable set, creating nothing", _ {
		spec::SongFixture song = spec::make_synth_song();
		menu::MenuContext ctx =
		    spec::ctx_of(*song.song, deluge::gui::menuViewOf(song.clip), 0, false, false, false, /*kit_global_fx=*/false);
		install(ctx, song.song);
		PatchCableSet* set = spec::menu_engine(ctx, *song.song).params->getPatchCableSetAllowJibberish();
		for (const PatchSource source : {PatchSource::Random, PatchSource::Velocity, PatchSource::Note}) {
			for (int32_t p = 0; set->numPatchCables < kMaxNumPatchCables && p < deluge::modulation::params::kNumParams;
			     ++p) {
				deluge::instruments::classic::patch::CableTarget learn = deluge::instruments::classic::patch::CableTarget::depth_of(p, source);
				(void)seed_cable(ctx, learn, 100);
			}
		}
		expect(set->numPatchCables).to_equal(static_cast<uint8_t>(kMaxNumPatchCables));
		menu::MenuState st{};
		st.walk.patching_param = deluge::modulation::params::LOCAL_LPF_FREQ;
		st.walk.patch_source = PatchSource::Aftertouch;
		st.edit_int = 2000;
		{
			// #5425: the refusal says why, and the commit tells the session it was refused
			deluge::ui::scenes::spec::PopupCapture popups;
			expect(nodes::kPatchCableStrengthRegularItem.commit(ctx, st)).to_be_false();
			expect(popups.last(deluge::ui::scenes::spec::PopupEvent::Kind::ERROR_CODE))
			    .to_equal(std::optional<std::string>{std::to_string(static_cast<int32_t>(Error::TooManyPatchCables))});
		}
		// the error's notice is the next render's otherwise
		for (deluge::base::notify::Notice notice; deluge::base::notify::notices().pop(notice);) {
		}
		deluge::instruments::classic::patch::CableTarget destination = deluge::instruments::classic::patch::CableTarget::param(deluge::modulation::params::LOCAL_LPF_FREQ);
		expect(set->getPatchCableIndex(PatchSource::Aftertouch, destination)).to_equal(kNoSelection);
		expect(set->numPatchCables).to_equal(static_cast<uint8_t>(kMaxNumPatchCables));
		install(fixture().ctx, fixture().song.song);
	});

});

describe tables_2_pixels("scenes::menu sound-editor tables: pixels", $ {
	it("renders the sound-editor root list", _ {
		Rigged& f = fixture();
		deluge::base::notify::dirty().drain();
		Rig r;
		r.open(nodes::sound_root, f.ctx);
		r.shell.tick(0);
		expect_golden(self, "ui/menu/menu_sound_root_48.pbm", r.fake.pbm(0));
	});

	it("renders the sound-editor root list on a 64-row panel", _ {
		Rigged& f = fixture();
		deluge::base::notify::dirty().drain();
		Rig r{board_64(), profile_64()};
		r.open(nodes::sound_root, f.ctx);
		r.shell.tick(0);
		expect_golden(self, "ui/menu/menu_sound_root_64.pbm", r.fake.pbm(0));
	});

	it("renders the mod-matrix list and the cable-strength page, on both shipped panel geometries", _ {
		// Both geometries for both pages, because neither screen has a golden anywhere else and the
		// row arithmetic behind them (`menu_rect`, `title`, `show_decimal`) is panel-dependent --
		// a 64-row bug once shipped for exactly this reason.
		Rigged& f = fixture();
		install(f.ctx, f.song.song);
		deluge::instruments::classic::patch::CableTarget plain = deluge::instruments::classic::patch::CableTarget::depth_of(deluge::modulation::params::LOCAL_LPF_FREQ, PatchSource::Envelope1);
		expect(seed_cable(f.ctx, plain, 1234)).to_be_true();

		deluge::base::notify::dirty().drain();
		{
			Rig r;
			r.open(nodes::patch_cables, f.ctx);
			r.shell.tick(0);
			expect_golden(self, "ui/menu/menu_patch_cables_48.pbm", r.fake.pbm(0));
		}
		{
			Rig r{board_64(), profile_64()};
			r.open(nodes::patch_cables, f.ctx);
			r.shell.tick(0);
			expect_golden(self, "ui/menu/menu_patch_cables_64.pbm", r.fake.pbm(0));
		}
		// The strength page, reached the way a user reaches it: a select press on the cable list.
		{
			Rig r;
			r.open(nodes::patch_cables, f.ctx);
			r.shell.tick(0);
			r.enter(20);
			r.shell.tick(30);
			r.shell.tick(40);
			expect(menu_scene().focused()).to_equal(&nodes::patch_cable_strength_regular);
			expect_golden(self, "ui/menu/menu_cable_strength_48.pbm", r.fake.pbm(0));
		}
		{
			Rig r{board_64(), profile_64()};
			r.open(nodes::patch_cables, f.ctx);
			r.shell.tick(0);
			r.enter(20);
			r.shell.tick(30);
			r.shell.tick(40);
			expect_golden(self, "ui/menu/menu_cable_strength_64.pbm", r.fake.pbm(0));
		}
	});

	it("renders the three-stage routing diagram, reached the way a user reaches it, on both panels", _ {
		// `vibrato` -> `source_selection_range` -> `patch_cable_strength_range`: the page whose
		// diagram has three stages, because the cable it edits modulates another cable's depth.
		// Its own widget is pinned byte-for-byte against legacy in `tests/unit/ui/widgets/routing_spec.cpp`;
		// this records what the whole page composes to.
		Rigged& f = fixture();
		install(f.ctx, f.song.song);
		deluge::base::notify::dirty().drain();
		for (bool tall : {false, true}) {
			Rig r = tall ? Rig{board_64(), profile_64()} : Rig{};
			r.open(nodes::vibrato, f.ctx);
			r.shell.tick(0);
			r.enter(20);
			r.shell.tick(30);
			r.shell.tick(40);
			r.enter(50);
			r.shell.tick(60);
			r.shell.tick(70);
			expect(menu_scene().focused()).to_equal(&nodes::patch_cable_strength_range);
			expect_golden(self, tall ? "ui/menu/menu_cable_strength_range_64.pbm"
			                         : "ui/menu/menu_cable_strength_range_48.pbm",
			              r.fake.pbm(0));
		}
	});

	it("renders the source picker the 53 PatchedParam nodes chain to, on both panels", _ {
		Rigged& f = fixture();
		install(f.ctx, f.song.song);
		deluge::base::notify::dirty().drain();
		{
			Rig r;
			r.open(nodes::lpf_freq, f.ctx);
			r.shell.tick(0);
			r.enter(20);
			r.shell.tick(30);
			r.shell.tick(40);
			expect(menu_scene().focused()).to_equal(&nodes::source_selection_regular);
			expect_golden(self, "ui/menu/menu_source_selection_48.pbm", r.fake.pbm(0));
		}
		{
			Rig r{board_64(), profile_64()};
			r.open(nodes::lpf_freq, f.ctx);
			r.shell.tick(0);
			r.enter(20);
			r.shell.tick(30);
			r.shell.tick(40);
			expect_golden(self, "ui/menu/menu_source_selection_64.pbm", r.fake.pbm(0));
		}
	});
});
describe tables_2_writes("scenes::menu sound-editor tables: writes", $ {

	it("asks each drum its own allowNoteTails when sweeping the kit-arp toggle", _ {
		// Main's sweep (`IncludeInKitArp::writeCurrentValue` in
		// `origin/main:src/deluge/gui/menu_item/arpeggiator/include_in_kit_arp.h`) builds a model stack per `SoundDrum`
		// and skips the ones that cannot hold a note tail; the port must too, or the two end up with different
		// `includeInKitArp` across the kit. Made observable by giving drum A an arpeggiator -- `Sound::allowNoteTails`
		// returns true outright when the arp is on (`sound.cpp`) -- while drum B keeps its sample setup's answer.
		KitRig& k = kit_fixture();
		k.drum_a->arpSettings.mode = ArpMode::ARP; // `Sound::allowNoteTails` (`sound.cpp`) -- arp on, tails allowed
		k.drum_b->arpSettings.mode = ArpMode::OFF;
		for (SoundDrum* drum : {k.drum_a, k.drum_b}) { // each row's record out of the kit's arp
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			std::optional<deluge::project::ArpRecord>& arp = drum->writeDoc()->arp.write();
			if (!arp) {
				arp.emplace();
			}
			arp->kit_arp = false;
		}

		const MenuContext ctx_a = select_drum(k, k.drum_a);
		// ... and make drum B refuse: `Sound::envelopeHasSustainEver` is
		// false when envelope 0's sustain is at the bottom of its range and its decay does not
		// exceed its release, and `allowNoteTails` returns false outright when it is.
		NoteRow* row_b = k.song.clip->getNoteRowForDrum(k.drum_b);
		expect(row_b).not_().to_be_null();
		if (row_b != nullptr) {
			PatchedParamSet* params_b = row_b->params().getPatchedParamSet();
			namespace mp = deluge::modulation::params;
			setValueForTest(*params_b, mp::LOCAL_ENV_0_SUSTAIN, -2147483648);
			setValueForTest(*params_b, mp::LOCAL_ENV_0_DECAY, -2147483648);
			setValueForTest(*params_b, mp::LOCAL_ENV_0_RELEASE, 2147483647);
		}

		expect(spec::drum_allows_note_tails(k.drum_a)).to_be_true();
		// The whole point: the two drums must disagree, or the sweep test proves nothing.
		expect(spec::drum_allows_note_tails(k.drum_b)).to_be_false();

		const MenuContext held = select_drum(k, k.drum_a, /*affect_entire_held=*/true);
		menu::bindings::write(nodes::arp_include_in_kit_arp, held, 1);

		// Drum A takes the write; drum B, which cannot hold a tail, is left alone -- exactly what
		// `IncludeInKitArp::writeCurrentValue`
		// (`origin/main:src/deluge/gui/menu_item/arpeggiator/include_in_kit_arp.h`) does, and what the context-wide
		// test this replaces did not.
		expect(k.drum_a->recordedArp().includeInKitArp).to_be_true(); // what the render plays from the take
		expect(k.drum_b->recordedArp().includeInKitArp).to_be_false();

		k.drum_a->arpSettings.mode = ArpMode::OFF;
		install(fixture().ctx, fixture().song.song);
	});

	it("writes the play direction to the note row on a kit row and to the clip otherwise", _ {
		// `sequence::Direction::writeCurrentValue` (`origin/main:src/deluge/gui/menu_item/sequence/direction.h`) writes
		// the *resolved* note row when there is one and the clip when there is not; `bindings::direction_target` and
		// `direction_where` (`ui/scenes/menu/bindings.cpp`) resolve the kit row's.
		Rigged& f = fixture();
		install(f.ctx, f.song.song);
		const auto want_clip = static_cast<int32_t>(SequenceDirection::REVERSE);
		menu::bindings::write(nodes::sequence_direction, f.ctx, want_clip);
		expect(static_cast<int32_t>(f.song.clip->sequenceDirectionMode)).to_equal(want_clip);

		KitRig& k = kit_fixture();
		const MenuContext kit_ctx = select_drum(k, k.drum_a);
		expect(k.song.clip->affectEntire).to_be_false(); // the precondition of the kit-row arm
		NoteRow* row = k.song.clip->getNoteRowForDrum(k.drum_a);
		expect(row).not_().to_be_null();
		const auto want_row = static_cast<int32_t>(SequenceDirection::PINGPONG);
		const auto clip_before = static_cast<int32_t>(k.song.clip->sequenceDirectionMode);
		menu::bindings::write(nodes::sequence_direction, kit_ctx, want_row);
		if (row != nullptr) {
			expect(static_cast<int32_t>(row->sequenceDirectionMode())).to_equal(want_row);
		}
		expect(static_cast<int32_t>(k.song.clip->sequenceDirectionMode)).to_equal(clip_before);
		install(f.ctx, f.song.song);
	});

	it("drives each hook whose effect a read cannot see, and asserts its effect", _ {
		// Each of the four hooks in `t2::kWritesNeedingBootedUi` is driven here on its own and its
		// persisted effect asserted -- including the two arpeggiator ones, whose real work
		// (`silenceArp` on a toggle, `updatePresetFromCurrentSettings`,
		// `updateSettingsFromCurrentPreset`, `flagForceArpRestart`, and the kit-wide sweep over
		// every `Drum` rather than every `SoundDrum`) is invisible to `bindings::read`.
		Rigged& f = fixture();
		install(f.ctx, f.song.song);
		size_t covered = 0;

		{ // --- synth_mode --------------------------------------------------------------------
			// Ring mod takes two ring-moddable oscillators (the model refuses it otherwise, as main's menu does), so
			// both sources are saws while the hook is driven.
			const OscType osc_before[2] = {spec::menu_engine(f.ctx, *f.song.song).sound->oscType(0), spec::menu_engine(f.ctx, *f.song.song).sound->oscType(1)};
			deluge::test::setOscType(*spec::menu_engine(f.ctx, *f.song.song).sound, 0, OscType::Saw);
			deluge::test::setOscType(*spec::menu_engine(f.ctx, *f.song.song).sound, 1, OscType::Saw);
			const SynthMode before = spec::menu_engine(f.ctx, *f.song.song).sound->getSynthMode();
			menu::bindings::write(nodes::synth_mode, f.ctx, static_cast<int32_t>(SynthMode::Ringmod));
			expect(spec::menu_engine(f.ctx, *f.song.song).sound->getSynthMode()).to_equal(SynthMode::Ringmod);
			menu::bindings::write(nodes::synth_mode, f.ctx, static_cast<int32_t>(SynthMode::Subtractive));
			expect(spec::menu_engine(f.ctx, *f.song.song).sound->getSynthMode()).to_equal(SynthMode::Subtractive);
			menu::bindings::write(nodes::synth_mode, f.ctx, static_cast<int32_t>(before));
			deluge::test::setOscType(*spec::menu_engine(f.ctx, *f.song.song).sound, 0, osc_before[0]);
			deluge::test::setOscType(*spec::menu_engine(f.ctx, *f.song.song).sound, 1, osc_before[1]);
			covered++;
		}

		{ // --- mod_fx_type -------------------------------------------------------------------
			const ModFxType before = deluge::model::effects_owner_of(deluge::ui::scenes::spec::menu_engine(f.ctx, *f.song.song).mod)->binding->renderEffects().mod_fx.type;
			menu::bindings::write(nodes::mod_fx_type, f.ctx, static_cast<int32_t>(ModFxType::None));
			expect(deluge::model::effects_owner_of(deluge::ui::scenes::spec::menu_engine(f.ctx, *f.song.song).mod)->binding->renderEffects().mod_fx.type)
			    .to_equal(ModFxType::None);
			menu::bindings::write(nodes::mod_fx_type, f.ctx, static_cast<int32_t>(ModFxType::Flanger));
			expect(deluge::model::effects_owner_of(deluge::ui::scenes::spec::menu_engine(f.ctx, *f.song.song).mod)->binding->renderEffects().mod_fx.type)
			    .to_equal(ModFxType::Flanger);
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
				deluge::model::changeEffects(*deluge::model::effects_owner_of(deluge::ui::scenes::spec::menu_engine(f.ctx, *f.song.song).mod), [&](deluge::effects::EffectStates& e) { e.mod_fx.type = before; });
			}
			covered++;
		}

		// The toggle's silencing only fires on a clip that is actually sounding (main
		// `origin/main:src/deluge/gui/menu_item/arpeggiator/mode.h`), and `song_fixture.h` never makes its clip the
		// output's active one -- nothing in the fixture plays. Arranged here, and put back.
		Clip* const saved_active = OutputPeek::active_clip_of(*spec::menu_engine(f.ctx, *f.song.song).output);
		OutputPeek::active_clip_of(*spec::menu_engine(f.ctx, *f.song.song).output) = spec::menu_engine(f.ctx, *f.song.song).clip;
		expect(spec::menu_engine(f.ctx, *f.song.song).clip->isActiveOnOutput()).to_be_true();

		{ // --- arp_mode: the silence block and the preset re-derivation ----------------------
			ArpeggiatorSettings* arp = spec::menu_engine(f.ctx, *f.song.song).arp;
			expect(arp).not_().to_be_null();
			arp->mode = ArpMode::OFF;
			arp->preset = ArpPreset::OFF;
			arp->octaveMode = ArpOctaveMode::DOWN;
			arp->noteMode = ArpNoteMode::DOWN;
			// `Sound::allNotesOff` clears this first thing: the one effect
			// of `silenceArp`'s synth arm that lands in readable model state.
			spec::menu_engine(f.ctx, *f.song.song).sound->invertReversed = true;

			menu::bindings::write(nodes::arp_mode, f.ctx, static_cast<int32_t>(ArpMode::ARP));

			expect(arp->mode).to_equal(ArpMode::ARP);
			// DOWN/DOWN is `ArpPreset::DOWN` (`arpeggiator.cpp`) -- false unless
			// `updatePresetFromCurrentSettings()` ran.
			expect(arp->preset).to_equal(ArpPreset::DOWN);
			expect(spec::menu_engine(f.ctx, *f.song.song).sound->invertReversed).to_be_false();
			covered++;
		}

		{ // --- arp_preset: the settings re-derivation, the restart flag, the silence block ----
			ArpeggiatorSettings* arp = spec::menu_engine(f.ctx, *f.song.song).arp;
			arp->mode = ArpMode::OFF;
			arp->preset = ArpPreset::OFF;
			arp->octaveMode = ArpOctaveMode::RANDOM;
			arp->noteMode = ArpNoteMode::RANDOM;
			arp->flagForceArpRestart = false;
			spec::menu_engine(f.ctx, *f.song.song).sound->invertReversed = true;

			menu::bindings::write(nodes::arp_preset, f.ctx, static_cast<int32_t>(ArpPreset::DOWN));

			expect(arp->preset).to_equal(ArpPreset::DOWN);
			// `ArpeggiatorSettings::updateSettingsFromCurrentPreset()` is the only thing
			// that moves these three.
			expect(arp->mode).to_equal(ArpMode::ARP);
			expect(arp->octaveMode).to_equal(ArpOctaveMode::DOWN);
			expect(arp->noteMode).to_equal(ArpNoteMode::DOWN);
			expect(arp->flagForceArpRestart).to_be_true();
			expect(spec::menu_engine(f.ctx, *f.song.song).sound->invertReversed).to_be_false();

			arp->mode = ArpMode::OFF;
			arp->preset = ArpPreset::OFF;
			arp->flagForceArpRestart = false;
			covered++;
		}

		OutputPeek::active_clip_of(*spec::menu_engine(f.ctx, *f.song.song).output) = saved_active;
		expect(covered).to_equal(std::size(t2::kWritesNeedingBootedUi));

		// --- and the kit sweep the generic `*_writes` loop cannot reach for these two ----------
		// The arp items' kit sweep (`SetKitLaneSetting`) reaches every `Drum`'s lane, not every
		// `SoundDrum` the way the generic fan-out does -- so the affect-entire sweep for the arp
		// items needs its own check. Both drums must come out fully re-derived, not merely with
		// `preset` stored.
		KitRig& k = kit_fixture();
		const MenuContext held = select_drum(k, k.drum_a, /*affect_entire_held=*/true);
		for (SoundDrum* drum : {k.drum_a, k.drum_b}) {
			drum->arpSettings.mode = ArpMode::OFF;
			drum->arpSettings.preset = ArpPreset::OFF;
			drum->arpSettings.octaveMode = ArpOctaveMode::RANDOM;
			drum->arpSettings.noteMode = ArpNoteMode::RANDOM;
			drum->arpSettings.flagForceArpRestart = false;
		}
		menu::bindings::write(nodes::arp_preset, held, static_cast<int32_t>(ArpPreset::UP));
		for (SoundDrum* drum : {k.drum_a, k.drum_b}) {
			// What the render plays from the take, which restarts the arp (track_plays_spec)
			const ArpeggiatorSettings arp = drum->recordedArp();
			expect(arp.preset).to_equal(ArpPreset::UP);
			expect(arp.mode).to_equal(ArpMode::ARP);
			expect(arp.octaveMode).to_equal(ArpOctaveMode::UP);
			expect(arp.noteMode).to_equal(ArpNoteMode::UP);
			drum->arpSettings.mode = ArpMode::OFF;
			drum->arpSettings.preset = ArpPreset::OFF;
			drum->arpSettings.flagForceArpRestart = false;
		}
		install(f.ctx, f.song.song);
	});
});
// clang-format on

// clang-format off
// clang-format on

DELUGE_SPEC(tables_2_spec, tables_2_values, tables_2_validation, tables_2_chaining, tables_2_patch_cables,
            tables_2_pixels, tables_2_writes)
