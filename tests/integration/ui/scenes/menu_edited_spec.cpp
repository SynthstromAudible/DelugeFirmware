/// @file
/// @brief The instrument the menu edits counts as edited by the user, as `SoundEditor::selectEncoderAction`
///        marks it: after a select turn on an item that edits the instrument
///        (`MenuItem::selectEncoderActionEditsInstrument`), when there is a sound to edit, never in the settings menu.
///
/// The menu is opened on the global guest over the instrument clip view, as `openMenu` leaves it, and every turn
/// arrives through `ShellHostUI::selectEncoderAction`, the hook the firmware calls.

#include "definitions_cxx.hpp"
#include "fakes.h"
#include "gui/ui/menu_view_of.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/edits/learn_mapping.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/param_held.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/knob_target.h"
#include "modulation/params/param.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/controller_mapping.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/param_address.h"
#include "storage/storage_manager.h"
#include "support/root_input.h"

#include "ports/host_ports.h"
#include "ui/scenes/bind/knob_focus.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_core.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/multi_range.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/output_items.h"
#include "ui/scenes/menu/nodes/settings.h"
#include "ui/scenes/menu/nodes/sound_arp.h"
#include "ui/scenes/menu/nodes/sound_fx.h"
#include "ui/scenes/menu/nodes/sound_master.h"
#include "ui/scenes/menu/nodes/sound_root.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/root_kinds.h"
#include "ui/shell/scene.h"

#include "support/feature_setting.h"
#include "support/global_guest_menu.h"
#include "support/song_fixture.h"
#include "support/ui_mode_guard.h"

#include "support/printers/project_address_printer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <variant>
#include <vector>

#include "support/menu_context.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace menu = deluge::ui::scenes::menu;
namespace nodes = deluge::ui::scenes::menu::nodes;
namespace spec = deluge::ui::scenes::spec;
using deluge::ui::scenes::menu_scene;

/// @brief The clip plays @p f's instrument, as a song's load leaves it: `beenEdited` copies the clip's arp from it.
void activate(spec::SongFixture& f) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip));
}

/// @brief Open @p node with @p ctx on the global guest over the instrument clip view, and let it draw.
bool open_on_guest(const menu::Node& node, const menu::MenuContext& ctx) {
	seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
	(void)menu::assign_node_ids(nodes::kAllRoots);
	menu_scene().open(node, ctx);
	shellHostUI.setInitialScene(
	    deluge::ui::shell::SceneId{deluge::ui::shell::SceneKind::FirstApp, menu::node_id(node)});
	if (!deluge::gui::ui::openGuest()) {
		return false;
	}
	for (int32_t i = 0; i < 4; i++) {
		deluge::ui::test::root_input::tick();
	}
	return true;
}

/// @brief One select detent through the guest, and the tick that acts on it.
void select_turn() {
	deluge::ui::test::root_input::select(1);
	deluge::ui::test::root_input::tick();
}

/// @brief A synth built the way a preset load builds one, its params backed up with the song, not yet in it.
SoundInstrument* loose_synth(::Song& song) {
	ParamManagerForTimeline params;
	auto* synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
	synth->setupAsDefaultSynth(&params);
	deluge::bridge::hold_params(synth, nullptr, &params, true);
	return synth;
}

int32_t read_zero(const menu::MenuContext&) {
	return 0;
}
void write_nothing(const menu::MenuContext&, int32_t) {
}

/// Two value leaves: target-less toggles, so listing them reads nothing.
constexpr menu::Node value_a = menu::toggle_item(0, read_zero, write_nothing);
constexpr menu::Node value_b = menu::toggle_item(0, read_zero, write_nothing);
constexpr const menu::Node* kValues[] = {&value_a, &value_b};
/// Legacy's `Submenu` and `HorizontalMenu`, each over the two values.
constexpr menu::Node plain_list = menu::submenu(0, kValues);
constexpr menu::Node horizontal_column = menu::submenu(0, kValues, menu::Layout::Horizontal);
/// A horizontal page: a value column, a plain submenu column and a horizontal submenu column.
constexpr const menu::Node* kPageColumns[] = {&value_a, &plain_list, &horizontal_column};
constexpr menu::Node page = menu::submenu(0, kPageColumns, menu::Layout::Horizontal);

/// The MIDI device definition's link toggle: a bespoke item whose legacy item is a `Toggle`.
const menu::Node linked_toggle = menu::custom(0, &nodes::kMidiDeviceLinked);

/// Every horizontal page that is a column of a horizontal page, found from the roots. A group lists its members'
/// columns, not the members, so a member page is never its current item.
void collect_nested_pages(const menu::Node& node, std::set<const menu::Node*>& seen,
                          std::vector<const menu::Node*>& out) {
	if (node.kind != menu::Kind::Submenu || !seen.insert(&node).second) {
		return;
	}
	for (const menu::Node* child : node.children) {
		if (node.layout == menu::Layout::Horizontal && !node.is_group && child->kind == menu::Kind::Submenu
		    && child->layout == menu::Layout::Horizontal) {
			out.push_back(child);
		}
		collect_nested_pages(*child, seen, out);
	}
}

/// Every node under @p node, itself included.
void collect_descendants(const menu::Node& node, std::set<const menu::Node*>& seen) {
	if (!seen.insert(&node).second) {
		return;
	}
	for (const menu::Node* child : node.children) {
		collect_descendants(*child, seen);
	}
}

/// @brief @p node on screen at the root, its list cursor and its column focus both at @p at.
menu::MenuState on(const menu::Node& node, int16_t at = 0) {
	menu::MenuState st{};
	st.path[0] = &node;
	st.depth = 0;
	st.list[0].cursor = at;
	st.columns[0].focused = static_cast<int8_t>(at);
	return st;
}

/// @brief How many times @p sink was asked to mark an instrument edited.
std::ptrdiff_t edited_marks(const deluge::ui::scenes::bind::test::RecordingControlsSink& sink) {
	using Gesture = deluge::ui::scenes::bind::test::RecordingControlsSink::Gesture;
	return std::ranges::count_if(sink.gestures,
	                             [](const Gesture& g) { return g.kind == Gesture::Kind::INSTRUMENT_EDITED; });
}

} // namespace

// clang-format off
describe menu_edited_guest("the menu scene marks the instrument it edits, as SoundEditor::selectEncoderAction does", $ {
	it("marks a synth edited after a turn on one of its settings", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(fx.instrument->editedByUser).to_be_false();
		expect(open_on_guest(nodes::synth_mode, spec::menu_context_at(fx, menu::MenuContext::Root::Sound))).to_be_true();
		expect(fx.instrument->editedByUser).to_be_false(); // opening edits nothing
		select_turn();
		expect(fx.instrument->editedByUser).to_be_true();
	});

	it("marks it through the context's controls sink", _ {
		// The sinks outlive the guard: its pop runs the menu's exit, which ends the writes' run
		deluge::ui::scenes::bind::test::RecordingWrites writes;
		deluge::ui::scenes::bind::test::RecordingControlsSink recording;
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		menu::MenuContext ctx = spec::menu_context_at(fx, menu::MenuContext::Root::Sound);
		ctx.ports.writes = &writes;
		ctx.ports.controls_sink = &recording;
		expect(open_on_guest(nodes::synth_mode, ctx)).to_be_true();
		select_turn();
		expect(static_cast<int>(edited_marks(recording))).to_equal(1);
		const auto* sound = std::get_if<deluge::ui::scenes::bind::SoundFocus>(&recording.gestures.back().focus.owner);
		expect(sound).not_().to_be_null("the edit's sound focus");
		if (sound != nullptr) {
			expect(sound->slot).to_equal(*ctx.addresses.slot, "the edit's sound slot");
		}
	});

	it("marks nothing where the context has no controls sink", _ {
		deluge::ui::scenes::bind::test::RecordingWrites writes; // outlives the guard, whose pop ends its run
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		menu::MenuContext ctx = spec::menu_context_at(fx, menu::MenuContext::Root::Sound);
		ctx.ports.writes = &writes;
		ctx.ports.controls_sink = nullptr;
		expect(open_on_guest(nodes::synth_mode, ctx)).to_be_true();
		select_turn();
		expect(fx.instrument->editedByUser).to_be_false();
	});

	it("marks it after a turn on a param column of a horizontal page", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_on_guest(nodes::delay, spec::menu_context_at(fx, menu::MenuContext::Root::Sound))).to_be_true();
		select_turn(); // the first column, the delay amount
		expect(fx.instrument->editedByUser).to_be_true();
	});

	it("marks a kit row's kit", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_kit_song();
		(void)spec::add_drum<SoundDrum>(fx);
		activate(fx);
		const menu::MenuContext ctx = spec::menu_context_at(fx, menu::MenuContext::Root::Drum);
		expect(ctx.addresses.slot.has_value()).to_be_true();
		expect(ctx.addresses.kit_output.has_value()).to_be_true();
		expect(open_on_guest(nodes::delay_type, ctx)).to_be_true();
		select_turn();
		expect(fx.instrument->editedByUser).to_be_true();
	});

	it("leaves the kit unmarked in its own effects, where legacy has no sound", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_kit_song();
		(void)spec::add_drum<SoundDrum>(fx);
		static_cast<InstrumentClip*>(fx.clip)->affectEntire = true;
		activate(fx);
		const menu::MenuContext ctx =
		    spec::ctx_of(*fx.song, deluge::gui::menuViewOf(fx.clip), 0, /*performance_view=*/false,
		                 /*session_or_arranger_root=*/false, /*session_view_root=*/false, /*kit_global_fx=*/true);
		expect(ctx.root).to_equal(menu::MenuContext::Root::KitGlobalFx);
		expect(ctx.addresses.slot.has_value()).to_be_false();
		expect(open_on_guest(nodes::delay_type, ctx)).to_be_true();
		select_turn();
		expect(fx.instrument->editedByUser).to_be_false();
	});

	it("resolves no sound where legacy's currentSound is null: audio, MIDI and CV clips, MIDI and gate rows", _ {
		const auto slot_of = [](::Song& song, Clip* clip) {
			return spec::ctx_of(song, deluge::gui::menuViewOf(clip), 0, false, false, false, false)
			    .addresses.slot.has_value();
		};
		spec::AudioSongFixture audio = spec::make_audio_clip_song();
		expect(slot_of(*audio.song, audio.clip)).to_be_false();
		spec::SongFixture midi = spec::make_midi_song();
		expect(slot_of(*midi.song, midi.clip)).to_be_false();
		spec::SongFixture cv = spec::make_cv_song();
		expect(slot_of(*cv.song, cv.clip)).to_be_false();
		spec::SongFixture midi_row = spec::make_kit_song();
		(void)spec::add_drum<MIDIDrum>(midi_row);
		expect(slot_of(*midi_row.song, midi_row.clip)).to_be_false();
		spec::SongFixture gate_row = spec::make_kit_song();
		(void)spec::add_drum<GateDrum>(gate_row);
		expect(slot_of(*gate_row.song, gate_row.clip)).to_be_false();
		spec::SongFixture sound_row = spec::make_kit_song();
		(void)spec::add_drum<SoundDrum>(sound_row);
		expect(slot_of(*sound_row.song, sound_row.clip)).to_be_true(); // the control: a sound row has one
	});

	it("leaves the instrument unmarked in the settings menu, even opened over a synth", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::UiModeGuard mode_guard;
		spec::FeatureSetting quantize(RuntimeFeatureSettingType::Quantize, 0);
		spec::SongFixture fx = spec::make_synth_song();
		const menu::MenuContext ctx = spec::menu_context_at(fx, menu::MenuContext::Root::Settings);
		expect(ctx.addresses.slot.has_value()).to_be_true(); // legacy's currentSound is set here too
		expect(open_on_guest(nodes::feature_quantize, ctx)).to_be_true();
		select_turn();
		expect(fx.instrument->editedByUser).to_be_false();
	});

	it("leaves it unmarked when a turn only moves a plain list", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_on_guest(nodes::sound_root, spec::menu_context_at(fx, menu::MenuContext::Root::Sound))).to_be_true();
		const int32_t before = menu_scene().state().list[0].cursor;
		select_turn();
		expect(static_cast<int32_t>(menu_scene().state().list[0].cursor)).to_equal(before + 1);
		expect(fx.instrument->editedByUser).to_be_false();
	});

	it("copies the clip's arp into the synth's default arp, as beenEdited does", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		activate(fx);
		expect(open_on_guest(nodes::arp_mode, spec::menu_context_at(fx, menu::MenuContext::Root::Sound))).to_be_true();
		select_turn();
		auto* synth = static_cast<SoundInstrument*>(fx.instrument);
		expect(fx.clip->arpSettings.mode).not_().to_equal(ArpMode::OFF);
		expect(synth->defaultArpSettings.mode).to_equal(fx.clip->arpSettings.mode);
	});

	it("keeps a synth edited only through the menu across a preset change: it hibernates, not deleted", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		activate(fx);
		expect(open_on_guest(nodes::synth_mode, spec::menu_context_at(fx, menu::MenuContext::Root::Sound))).to_be_true();
		select_turn();
		spec::GlobalGuestGuard::empty_guest_stack();
		nullifyUIs();
		Instrument* edited = fx.instrument;
		fx.song->replaceInstrument(edited, loose_synth(*fx.song)); // `Song::replaceInstrument`, a preset scroll's
		expect(fx.song->live.parked.parked().head()).to_equal(edited);
	});

	it("deletes an unedited synth on a preset change, the control", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		activate(fx);
		expect(open_on_guest(nodes::synth_mode, spec::menu_context_at(fx, menu::MenuContext::Root::Sound))).to_be_true();
		spec::GlobalGuestGuard::empty_guest_stack();
		nullifyUIs();
		fx.song->replaceInstrument(fx.instrument, loose_synth(*fx.song));
		expect(fx.song->live.parked.parked().head()).to_be_null();
	});
});
describe menu_edited_rule("menu::select_turn_edits_instrument, MenuItem::selectEncoderActionEditsInstrument", $ {
	it("answers true on a leaf whose legacy item is a Value", _ {
		const menu::MenuContext ctx{};
		expect(menu::select_turn_edits_instrument(ctx, on(nodes::synth_mode))).to_be_true();   // Enum
		expect(menu::select_turn_edits_instrument(ctx, on(nodes::master_volume))).to_be_true(); // a param, Int
		expect(menu::select_turn_edits_instrument(ctx, on(value_a))).to_be_true();              // Toggle
	});

	it("answers for a bespoke item as its legacy item does", _ {
		const menu::MenuContext ctx{};
		expect(menu::select_turn_edits_instrument(ctx, on(nodes::multi_range))).to_be_true();   // MultiRange: a Value
		expect(menu::select_turn_edits_instrument(ctx, on(nodes::patch_cables))).to_be_false(); // PatchCables: not
		expect(menu::select_turn_edits_instrument(ctx, on(linked_toggle))).to_be_true();        // Linked: a Toggle
	});

	it("answers false on a plain submenu, whatever row its cursor is on", _ {
		const menu::MenuContext ctx{};
		expect(menu::selected_child(ctx, on(plain_list, 1), plain_list)).to_equal(&value_b);
		expect(menu::select_turn_edits_instrument(ctx, on(plain_list, 1))).to_be_false();
	});

	it("asks a horizontal page's focused column", _ {
		const menu::MenuContext ctx{};
		expect(menu::selected_child(ctx, on(page, 0), page)).to_equal(&value_a);
		expect(menu::select_turn_edits_instrument(ctx, on(page, 0))).to_be_true();
		expect(menu::selected_child(ctx, on(page, 1), page)).to_equal(&plain_list);
		expect(menu::select_turn_edits_instrument(ctx, on(page, 1))).to_be_false(); // a plain submenu column
		expect(menu::selected_child(ctx, on(page, 2), page)).to_equal(&horizontal_column);
		expect(menu::select_turn_edits_instrument(ctx, on(page, 2))).to_be_true(); // its own current item, a value
	});

	it("reads a nested horizontal page's first column: every column of every such page is a value", _ {
		// `HorizontalMenu::selectEncoderActionEditsInstrument` asks the nested page's persistent current item; reading the
		// first column is exact only while every column answers alike.
		const menu::MenuContext ctx{};
		std::set<const menu::Node*> seen;
		std::vector<const menu::Node*> nested;
		for (const menu::Node* root : nodes::kAllRoots) {
			collect_nested_pages(*root, seen, nested);
		}
		expect(nested.empty()).to_be_false();
		bool all_values = true;
		for (const menu::Node* nested_page : nested) {
			expect(nested_page->dynamic_children).to_be_null();
			for (const menu::Node* column : nested_page->children) {
				all_values = all_values && menu::select_turn_edits_instrument(ctx, on(*column));
			}
		}
		expect(all_values).to_be_true();
	});

	it("asks the row under the cursor on a horizontal page drawn as a list", _ {
		menu::MenuContext ctx{};
		ctx.horizontal_menus = false;
		// The cursor and the column focus apart, so only the cursor's answer can pass: row 0 a value, column 1 not.
		menu::MenuState st = on(page, 1);
		st.list[0].cursor = 0;
		expect(menu::selected_child(ctx, st, page)).to_equal(&value_a);
		expect(menu::select_turn_edits_instrument(ctx, st)).to_be_true();
		st.list[0].cursor = 1;
		st.columns[0].focused = 0;
		expect(menu::select_turn_edits_instrument(ctx, st)).to_be_false(); // row 1, the plain submenu
	});
});
describe menu_edited_unlearn("MenuItemWithCCLearning::unlearnAction through the menu's sink", $ {
	it("marks the current instrument edited once a param's knob is unlearned", _ {
		namespace params = deluge::modulation::params;
		spec::SongFixture fx = spec::make_synth_song();
		activate(fx);
		expect(getCurrentInstrument()).to_equal(fx.instrument);
		const deluge::project::OwnerParamTarget knob{
		    {deluge::project::ControlsAddress::Kind::OUTPUT, *fx.instrument->id()},
		    deluge::project::engine_target(
		        deluge::bridge::controlTargetOf(deluge::modulation::knobParam(params::LOCAL_VOLUME),
		                                        params::Kind::UnpatchedSound)
		            .id.value)};
		deluge::edits::learnMappingFor(deluge::project::MidiCommand{.channel_or_zone = 1, .note_or_cc = 74}, knob);
		expect(fx.song->project.mappings.find(knob)).not_().to_be_null();
		fx.instrument->editedByUser = false;
		expect(deluge::ports::host_ports().learn->learn(knob, std::nullopt, std::nullopt)).to_be_true();
		expect(fx.instrument->editedByUser).to_be_true();
	});

	it("has no knob to unlearn under the Settings root: main's sink skips the mark there, and ours has no such gate", _ {
		// Legacy marks only outside the Settings menu (`!inSettingsMenu()`). The sink marks on any unlearn, and the menu
		// unlearns only a param's knob, so no Settings node may bind a param; one that did would need the gate.
		std::set<const menu::Node*> seen;
		collect_descendants(nodes::root_settings, seen);
		expect(seen.size()).to_be_greater_than(1);
		bool any_param = false;
		for (const menu::Node* node : seen) {
			any_param = any_param || node->bind.param.valid();
		}
		expect(any_param).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(menu_edited_spec, menu_edited_guest, menu_edited_rule, menu_edited_unlearn)
