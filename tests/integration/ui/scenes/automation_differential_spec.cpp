/// @file
/// @brief The automation view (`AutomationScene` through its root view): the ledger's own checks and the examples that
///        drive the view beyond the ledger.
///
/// The case ledger and its leg are `support/automation_ledger.h`'s; the leg runs in its own files
/// (`automation_differential_root_view_spec`, `automation_differential_walks_spec`). Here run the RECORD cases in
/// order and the ledger's own checks, the frozen frames' among them: every case's file is there, and the reference
/// file names each one's side.
///
/// The examples after the cases pin `main`'s behaviour where a fix was proposed: a learned CC and the menu writing a
/// lane under the param editor, a single pad's write and its undo. With `AUTOMATION_FIXES_OUT` naming a file they write
/// the digests they read there.

#include "base/notify/dirty_set.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "hid/led/indicator_leds.h"
#include "model/action/action_logger.h"
#include "model/song/song.h"
#include "project/clip_address.h"
#include "project/lane_write_scope.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "support/automation_rig.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/knob_indicators.h"
#include "support/midi_live_group.h"
#include "support/note_edit_rig.h"
#include "support/received_midi.h"
#include "ui/scenes/automation/context.h"
#include "ui/scenes/automation/value_scale.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/services/mod_knobs.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_readout.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/widgets/grid/frame.h"
#include "unit/ui/widgets/support/frames.h"

#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_guest_follow.h"
#include "gui/ui/shell_host/arrangement_rows.h"
#include "gui/ui/shell_host/arrangement_scroll.h"
#include "gui/ui/shell_host/automation_facts.h"
#include "gui/ui/shell_host/note_edits.h"
#include "gui/ui/shell_host/track_edits.h"
#include "gui/ui/shell_host/velocity_edits.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "io/midi/mapping_index.h"
#include "io/midi/midi_device_manager.h"
#include "model/clip/clip_writes.h"
#include "model/drum/gate_drum.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/learn_mapping.h"
#include "model/edits/param_address_for.h"
#include "model/edits/set_param_value.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/topology_bridge.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_targets.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "processing/players/playing_value.h"
#include "project/controller_mapping.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/param_node.h"
#include "storage/flash_storage.h"
#include "storage/storage_manager.h"
#include "synth/modulation/cable.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/automation/velocity.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/arrangement_scroll.h"
#include "ui/scenes/bind/ports/velocity_edits.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/audition_voices.h"
#include "plugin/types/param.h"
#include "project/clip_address.h"
#include "project/note_params.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/menu/context.h"
#include <expected>
#include <span>

#include "support/automation_ledger.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::test::automation_ledger;

namespace {

using am::RootRun;

/// @brief The highest velocity of the square at column @p x on the kit's row @p row (from the bottom), or the melodic
///        clip's row @p row; 0 for none.
int square_velocity(K k, size_t row, uint8_t x) {
	const bind::VelocityFacts& facts = deluge::gui::shell_host::velocity_facts();
	const project::ClipAddress clip{.clip_id = currentSong->getCurrentClip()->id()};
	return facts.row_squares(facts.row_at(clip, note_row(k, row)), am::clip_window()).squares[x].highest;
}

/// @brief Whether a frame's model shows AFFECT ENTIRE's LED lit.
bool affect_entire_lit(const std::string& model) {
	const std::string led = std::format("b{} ", static_cast<int>(ButtonId::AffectEntire));
	return model.find(" " + led) != std::string::npos || model.find("=" + led) != std::string::npos;
}

/// @brief Whether CROSS SCREEN's LED is lit, which the frame's model leaves out.
bool cross_screen_lit() {
	return indicator_leds::ledStates[static_cast<int32_t>(IndicatorLED::CROSS_SCREEN_EDIT)];
}

using am::nodes_of;

/// @brief The nodes in @p after that @p before does not hold, as `pos/value` with `~` for a ramped one.
std::string new_nodes(const std::vector<project::ParamNode>& before, const std::vector<project::ParamNode>& after) {
	std::string out;
	for (const project::ParamNode& node : after) {
		if (std::ranges::find(before, node) == before.end()) {
			out += std::format(" {}/{}{}", node.pos, node.value, node.interpolated ? "~" : "");
		}
	}
	return out;
}

/// @brief Every node of @p nodes, as `new_nodes` writes them.
std::string nodes_text(const std::vector<project::ParamNode>& nodes) {
	return new_nodes({}, nodes);
}

/// @brief Whether any of @p after's nodes that @p before does not hold is ramped to.
bool any_new_ramp(const std::vector<project::ParamNode>& before, const std::vector<project::ParamNode>& after) {
	// A ramp is new where no node ramped at its position before: a write that moves the whole curve (#5425's layered
	// editing) moves its ramps' values, and makes no ramp
	return std::ranges::any_of(after, [&](const project::ParamNode& node) {
		return node.interpolated && std::ranges::none_of(before, [&](const project::ParamNode& was) {
			       return was.pos == node.pos && was.interpolated;
		       });
	});
}

/// @brief What a write changes: the lane's nodes and current value, the undo depth and the last step's type.
struct Probe {
	std::vector<project::ParamNode> nodes;
	int32_t value = 0;
	int32_t undo = 0;
	int32_t last = -1;
	[[nodiscard]] std::string log() const { return std::format("undo={} last={}", undo, last); }
	[[nodiscard]] std::string text() const {
		return std::format("value={} {} nodes:{}", value, log(), nodes_text(nodes));
	}
};

/// @brief The lane @p address names, and the undo log, as they stand.
Probe probe(const project::ParamAddress& address) {
	Probe out{.nodes = nodes_of(address), .undo = ne::undo_steps()};
	if (const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(*currentSong, address);
	    lane && lane->auto_param != nullptr) {
		out.value = deluge::players::shownValue(*lane);
	}
	if (const Action* last = actionLogger.firstAction[BEFORE]) {
		out.last = static_cast<int32_t>(last->type);
	}
	return out;
}

/// @brief The CC the examples learn onto the low-pass filter, and its channel.
constexpr uint8_t kLearnedCc = 21;
constexpr uint8_t kLearnedChannel = 0;

/// @brief The low-pass filter of the current clip's instrument learned to `kLearnedCc`, as a knob's learn makes it.
void learn_lpf() {
	const Output* const output = getCurrentClip()->output;
	deluge::edits::learnMappingFor(
	    project::MidiCommand{.channel_or_zone = kLearnedChannel, .note_or_cc = kLearnedCc},
	    project::OwnerParamTarget{
	        .owner = {.kind = project::ControlsAddress::Kind::OUTPUT, .id = output->id().value_or(0)},
	        .param = *deluge::modulation::params::kSoundParamShortcuts[kLpfX][kLpfY]});
}

/// @brief `kLearnedCc` at @p value on DIN, as the app's MIDI input hands it over.
void send_learned_cc(uint8_t value) {
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		deluge::midi::refreshMappingIndex();
	}
	bool thru = false;
	deluge::test::received::cc(deluge::test::group_of(MIDIDeviceManager::dinMIDIPorts), kLearnedChannel, kLearnedCc,
	                           value, &thru);
}

/// @brief The shortcut cable's depth on the current clip's sound.
project::ParamAddress shortcut_cable() {
	const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
	return project::ParamAddress::of(owner.owner, *deluge::modulation::params::kSoundParamShortcuts[kCableX][kCableY],
	                                 owner.clip_id);
}

/// @brief The sound @p cable's depth belongs to.
project::ParamAddress owner_of(const project::ParamAddress& cable) {
	return {.owner = cable.owner, .clip_id = cable.clip_id};
}

/// @brief Whether the sound holds @p cable: its lane found with nothing made.
bool cable_held(const project::ParamAddress& cable) {
	const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact_found(*currentSong, cable);
	return lane && lane->auto_param != nullptr;
}

/// @brief @p cable taken out of its sound, as the menu's delete takes it, with no step of its own, the player
///        following.
void delete_cable(const project::ParamAddress& cable) {
	const std::optional<size_t> index =
	    deluge::edits::cables::index_of_depth(deluge::edits::cables::list_at(*currentSong, owner_of(cable)), cable.id);
	if (index) {
		(void)deluge::edits::cables::remove(*currentSong, owner_of(cable), *index);
	}
	deluge::modulation::publishDirtyLanes(true);
}

/// @brief The sound @p cable's depth belongs to filled with other cables until the mod matrix takes no more.
void fill_cables(const project::ParamAddress& cable) {
	const project::ParamAddress owner = owner_of(cable);
	for (uint8_t source = std::to_underlying(PatchSource::Envelope0);
	     source <= std::to_underlying(PatchSource::Random)
	     && std::ssize(deluge::edits::cables::list_at(*currentSong, owner)) < kMaxNumPatchCables;
	     ++source) {
		for (uint8_t param = 0;
		     param < 8 && std::ssize(deluge::edits::cables::list_at(*currentSong, owner)) < kMaxNumPatchCables;
		     ++param) {
			(void)deluge::edits::cables::add(*currentSong, owner,
			                                 {static_cast<PatchSource>(source),
			                                  deluge::synth::CableTarget::param(param),
			                                  deluge::synth::CablePolarity::Bipolar});
		}
	}
	deluge::modulation::publishDirtyLanes(true);
}

/// @brief A write onto the shortcut cable its sound no longer holds: whether the write made the cable, the undo steps
///        it took, and whether one undo took the cable back out.
struct CableWrite {
	bool held_before = true;
	bool held_written = false;
	int32_t steps = 0;
	bool held_undone = true;
	[[nodiscard]] std::string text() const {
		return std::format("held_before={} held_written={} steps={} held_undone={}", held_before, held_written, steps,
		                   held_undone);
	}
};

/// @brief The shortcut cable selected (the selection makes it) and @p setup fed, the cable then deleted under the
///        editor, @p write fed and BACK tapped once, into @p run.
template <typename Run>
CableWrite write_onto_deleted_cable(Run& run, const Steps& setup, const Steps& write) {
	run.feed(Steps{}.pad(kCableX, kCableY).then(setup));
	const project::ParamAddress cable = shortcut_cable();
	delete_cable(cable);
	// The selection's step closed, as the menu's own step for the delete would close it
	if (Action* const open = actionLogger.firstAction[BEFORE]) {
		open->openForAdditions = false;
	}
	run.feed(Steps{}.idle(10));
	CableWrite out{.held_before = cable_held(cable)};
	const int32_t before = ne::undo_steps();
	run.feed(write);
	out.held_written = cable_held(cable);
	out.steps = ne::undo_steps() - before;
	run.feed(Steps{}.tap(ButtonId::Back));
	out.held_undone = cable_held(cable);
	return out;
}

/// @brief The view's run of write_onto_deleted_cable(): it takes the cable and the write back with one undo.
template <typename Self>
void expect_one_step_for_cable_and_write(Self& self, const Steps& setup, const Steps& write) {
	RootRun run{K::SYNTH};
	const CableWrite ours = write_onto_deleted_cable(run, setup, write);
	expect(ours.text()).to_equal(std::string{"held_before=false held_written=true steps=1 held_undone=false"});
}

/// @brief The range the lane-change examples hold: square 2 on row 1, square 9 on row 6.
constexpr uint8_t kRangeFirstX = 2;
constexpr uint8_t kRangeFirstY = 1;
constexpr uint8_t kRangeSecondX = 9;
constexpr uint8_t kRangeSecondY = 6;

/// @brief The pan lane of the current clip's sound: the shortcut the lane-change examples switch to.
std::optional<project::ParamAddress> pan_address() {
	const std::optional<project::ParamTarget> target = deluge::modulation::params::kSoundParamShortcuts[kPanX][kPanY];
	const Clip* const clip = getCurrentClip();
	if (!target || clip == nullptr) {
		return std::nullopt;
	}
	const bind::LaneOwner owner =
	    deluge::gui::shell_host::automation_facts().owner_of(project::ClipAddress{.clip_id = clip->id()}, false);
	return project::ParamAddress::of(owner.owner, *target, owner.clip_id);
}

/// @brief The pan lane's nodes after @p steps from a fresh synth: the same gold turn, over the pad selection or the
///        range @p steps leave on the lane.
std::vector<project::ParamNode> pan_nodes_after(const Steps& steps) {
	RootRun run{K::SYNTH};
	run.feed(steps);
	run.settle(600);
	run.feed(Steps{}.turn(EncoderRole::GoldLower, 3));
	const std::optional<project::ParamAddress> pan = pan_address();
	return pan ? nodes_of(*pan) : std::vector<project::ParamNode>{};
}

} // namespace

// clang-format off
describe automation_differential("scenes/automation the automation view against its frozen frames and main's behaviour", $ {
	it("lands a select turn where main's walk does, wrapping both ways and entering from nothing selected", _ {
		using deluge::ui::scenes::automation::walk_index;
		expect(walk_index(5, 1, 1).value_or(99)).to_equal(size_t{2});
		expect(walk_index(5, 4, 1).value_or(99)).to_equal(size_t{0});
		expect(walk_index(5, 0, -1).value_or(99)).to_equal(size_t{4});
		expect(walk_index(5, 2, -12).value_or(99)).to_equal(size_t{0});
		expect(walk_index(5, 3, 635).value_or(99)).to_equal(size_t{3});
		expect(walk_index(5, std::nullopt, 1).value_or(99)).to_equal(size_t{0});
		expect(walk_index(5, std::nullopt, -1).value_or(99)).to_equal(size_t{4});
		expect(walk_index(5, std::nullopt, 7).value_or(99)).to_equal(size_t{1});
		expect(walk_index(0, 0, 1).has_value()).to_be_false();
		expect(walk_index(5, 2, 0).has_value()).to_be_false();
	});

	it("holds the frozen frames of every case and walk, stopped and playing, one frame before the steps and one after "
	   "each", _ {
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : all_cases()) {
				const std::string name = run_name(lc.c.name, playing);
				const std::optional<std::vector<diff::Frame>> read = frozen(name);
				expect(read.has_value()).to_be_true(name + " is frozen");
				if (read) {
					expect(read->size()).to_equal(lc.c.steps.size() + 1, name);
				}
			}
		}
	});

	it("names each frozen file's side, and for the scene's the snapshot on main or the ledger row it stands for", _ {
		const std::optional<std::string> held = diff::read_file(oracle_dir() / kReferenceFile);
		expect(held.has_value()).to_be_true(std::string{kReferenceFile} + " is frozen");
		expect(held.value_or(std::string{})).to_equal(reference_text(all_cases()));
		size_t files = 0;
		for (const auto& entry : std::filesystem::directory_iterator(oracle_dir())) {
			files += entry.path().extension() == ".txt" ? 1 : 0;
		}
		expect(files).to_equal(2 * all_cases().size());
	});

	// The arranger's scene runs under the automation view: each case starts it afresh, so the RECORD cases agree with
	// their frozen frames alone and in either order.
	it("agrees with the frozen frames on the RECORD cases alone and in either order", _ {
		const std::vector<LedgerCase> cases = all_cases();
		const auto named = [&](std::string_view gesture) -> const LedgerCase* {
			const std::string name = std::format("{} {}", gesture, context_name(K::ARRANGEMENT));
			const auto found = std::ranges::find(cases, name, [](const LedgerCase& lc) { return lc.c.name; });
			return found != cases.end() ? &*found : nullptr;
		};
		const std::vector<std::vector<std::string_view>> orders{
		    {"status_record_hold"},
		    {"status_record_arm", "status_record_hold", "status_record_hold_audition"},
		    {"status_record_hold_audition", "status_record_hold", "status_record_arm", "status_record_hold_leaves"},
		};
		for (const auto& order : orders) {
			am::Rig rig{K::ARRANGEMENT};
			am::ShimSide view{rig};
			for (const std::string_view name : order) {
				const LedgerCase* const found = named(name);
				expect(found).not_().to_be_null(std::string{name});
				if (found == nullptr) {
					continue;
				}
				const LedgerCase& lc = *found;
				const diff::Case c{.name = run_name(lc.c.name, false), .steps = lc.c.steps, .mask = frozen_mask(lc)};
				const std::optional<std::vector<diff::Frame>> want = frozen(c.name);
				expect(want.has_value()).to_be_true(c.name + " is frozen");
				if (!want) {
					continue;
				}
				rig.kind = lc.song;
				rig.playing = false;
				rig.prepare = lc.prepare;
				diff::FrozenSide oracle{*want};
				am::NoCancels oracle_raised{oracle};
				am::NoCancels view_raised{view};
				expect(diff::report(c, diff::run(c, oracle_raised, view_raised))).to_equal(std::string{});
			}
		}
	});

	// The param editor's lane is the owner's selection in the model: a selection made, then cleared, under the view
	// (as the menu or an undo makes it) moves the view into the param editor and back to the overview.
	it("follows the model's selection made and cleared under it", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide scene{rig};
		const auto run = [](diff::Side& side) {
			std::vector<diff::Frame> frames;
			side.enter();
			uint32_t at = diff::kFirstFrameMs;
			frames.push_back(side.frame(at));
			const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
			const project::ParamTarget pan = *deluge::modulation::params::kSoundParamShortcuts[kPanX][kPanY];
			deluge::gui::shell_host::automation_selection().select_param(owner, pan, std::nullopt);
			frames.push_back(side.frame(at += 10));
			deluge::gui::shell_host::automation_selection().clear_param(owner);
			frames.push_back(side.frame(at += 10));
			return frames;
		};
		const std::vector<diff::Frame> got = run(scene);
		expect(got.size()).to_equal(size_t{3});
		if (got.size() != 3) {
			return;
		}
		expect(got[0].model).to_contain(std::string{" mode=o "});
		expect(got[1].model).to_contain(std::format("@{},{} ", kPanX, kPanY), "the pan's shortcut remembered");
		expect(got[1].model).to_contain(std::string{" mode=p "});
		expect(got[2].model).to_contain(std::string{" mode=o "});
	});

	// A colour turn under an audition is a row edit whether or not it moves anything (main's `commandShiftColour`):
	// the audition's release closes the nudge step it began. The audition is the session's here, as the sidebar that
	// begins one is not this scene's yet.
	it("marks the auditioned row edited on a SHIFT colour turn, as main does", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide scene{rig};
		scene.enter();
		auto& session = deluge::gui::ui::shared_note_edit_session();
		session.audition_press(ne::kNoteRows[0], project::PitchRow{.clip = project::ClipId{getCurrentClip()->id()},
		                                                          .pitch = 60});
		expect(session.row_edited()).to_be_false("before the turn");
		uint32_t at = diff::kFirstFrameMs;
		scene.feed(diff::Step::press(ButtonId::Shift, true), ++at);
		scene.feed(diff::Step::turn(EncoderRole::Vertical, 1), ++at);
		scene.feed(diff::Step::press(ButtonId::Shift, false), ++at);
		expect(session.row_edited()).to_be_true("after the turn");
		session.end_auditions();
	});

	// SHIFT + a vertical turn with a kit row auditioned moves that row's own colour, wrapping at 72, and files no undo
	// step (main's `commandShiftColour`): the audition the sidebar's pad begins, and one the session holds.
	it("moves an auditioned kit row's own colour on a SHIFT turn, wrapping, as main does", _ {
		const uint8_t y = note_row(K::KIT, 0);
		const auto row_colour = [y] {
			const ::NoteRow* const row = getCurrentInstrumentClip()->getNoteRowOnScreen(y, currentSong);
			return row != nullptr ? std::optional<int32_t>{row->colourOffset()} : std::nullopt;
		};
		const auto undo_step_filed = [] { return actionLogger.firstAction[BEFORE] != nullptr; };
		// The row starts at 18 on each side, whatever colour the song's seed gave it, so the second turn passes zero
		// and wraps.
		const auto pin_colour = [y] {
			::NoteRow* const row = getCurrentInstrumentClip()->getNoteRowOnScreen(y, currentSong);
			if (row != nullptr) {
				row->setColourOffset(18);
			}
			return row != nullptr;
		};
		{
			RootRun run{K::KIT};
			expect(pin_colour()).to_be_true("the row pinned");
			run.feed(Steps{}
			             .down(kAudition, y)
			             .hold(ButtonId::Shift)
			             .turn(EncoderRole::Vertical, -10)
			             .turn(EncoderRole::Vertical, -10)
			             .release(ButtonId::Shift)
			             .up(kAudition, y));
			expect(row_colour()).to_equal(std::optional<int32_t>{70}, "the sidebar's audition: wrapping at 72");
			expect(undo_step_filed()).to_be_false("the sidebar's audition: no undo step");
		}

		am::Rig rig{K::KIT};
		am::ShimSide scene{rig};
		scene.enter();
		expect(pin_colour()).to_be_true("the row pinned again");
		auto& session = deluge::gui::ui::shared_note_edit_session();
		session.audition_press(y, deluge::gui::shell_host::shown_row_address(y));
		uint32_t at = diff::kFirstFrameMs;
		scene.feed(diff::Step::press(ButtonId::Shift, true), ++at);
		scene.feed(diff::Step::turn(EncoderRole::Vertical, -10), ++at);
		scene.feed(diff::Step::turn(EncoderRole::Vertical, -10), ++at);
		scene.feed(diff::Step::press(ButtonId::Shift, false), ++at);
		session.end_auditions();
		expect(row_colour()).to_equal(std::optional<int32_t>{70}, "the session's audition: wrapping at 72");
		expect(undo_step_filed()).to_be_false("the session's audition: no undo step");
	});

	it("opens SELECT's menu at the clip's root, the song's in the arrangement, or the note editor's with pad selection "
	   "and a pad held",
	   _ {
		const auto menu_after_select = [](const Steps& steps, size_t select_at, K k = K::SYNTH) {
			am::Rig rig{k};
			am::ShimSide scene{rig};
			scene.enter();
			uint32_t at = diff::kFirstFrameMs;
			std::string model;
			for (size_t i = 0; i < steps.s.size(); ++i) {
				scene.feed(steps.s[i], ++at);
				if (i == select_at) {
					model = scene.frame(++at).model;
				}
			}
			return model;
		};
		const Steps plain = editor(K::SYNTH).tap(ButtonId::SelectEnc).tap(ButtonId::Back);
		const Steps held = editor(K::SYNTH)
		                       .shift_pad(kPadSelectionX, kPadSelectionY)
		                       .down(4, 3)
		                       .tap(ButtonId::SelectEnc)
		                       .up(4, 3)
		                       .tap(ButtonId::Back);
		const auto sound = static_cast<int>(deluge::ui::scenes::menu::MenuContext::Root::Sound);
		const auto note_editor = static_cast<int>(deluge::ui::scenes::menu::MenuContext::Root::NoteEditor);
		// The SELECT tap is a press and a release: the frame after the release shows the menu.
		expect(menu_after_select(plain, editor(K::SYNTH).s.size() + 1))
		    .to_contain(std::format(" menu_root={} depth=0", sound));
		expect(menu_after_select(held, held.s.size() - 4)).to_contain(std::format(" menu_root={} ", note_editor));
		// The arrangement's SELECT opens the song's root, its own params, over the editor and the overview.
		const auto song = static_cast<int>(deluge::ui::scenes::menu::MenuContext::Root::Song);
		const Steps arranged = editor(K::ARRANGEMENT).tap(ButtonId::SelectEnc).tap(ButtonId::Back);
		expect(menu_after_select(arranged, editor(K::ARRANGEMENT).s.size() + 1, K::ARRANGEMENT))
		    .to_contain(std::format(" menu_root={} depth=0", song));
		const Steps overview = Steps{}.tap(ButtonId::SelectEnc).tap(ButtonId::Back);
		expect(menu_after_select(overview, 1, K::ARRANGEMENT)).to_contain(std::format(" menu_root={} depth=0", song));
	});

	// Another drum selected under a kit row's param editor sends the editor back to the overview, the clip's
	// selection cleared: an audition on another row selects it, through the sidebar's pad and through the session.
	it("goes back to the overview when another drum is selected under the editor, as main does", _ {
		const uint8_t other = note_row(K::KIT, 1);
		{
			RootRun run{K::KIT};
			run.feed(editor(K::KIT));
			expect(run.last.model).to_contain(std::string{" mode=p "}, "the editor");
			run.feed(Steps{}.pad(kAudition, other));
			expect(run.last.model).to_contain(std::string{" mode=o "}, "the overview");
			expect(run.last.model).to_contain(std::string{" c0=- "}, "the clip's selection cleared");
		}
		// A mute press on another row goes back to the overview too, and selects that row's drum, so the drum the
		// scene follows changes with it.
		{
			RootRun run{K::KIT};
			run.feed(editor(K::KIT));
			const ::Drum* const before = static_cast<Kit*>(getCurrentClip()->output)->selected_drum();
			run.feed(Steps{}.pad(kMute, other));
			expect(run.last.model).to_contain(std::string{" mode=o "}, "the overview after the mute press");
			const ::Drum* const after = static_cast<Kit*>(getCurrentClip()->output)->selected_drum();
			expect(after).not_().to_equal(before, "the mute press selects the other drum");
			// `main`'s `handleMutePadAction` runs `initParameterSelection` and no `blinkShortcuts`: dark.
			const uint32_t t0 = deluge::gui::ui::shellRuntime().nowMs() + 1000000;
			for (const uint32_t at : {t0, t0 + 3000}) {
				deluge::ui::test::GridRig g;
				g.begin_tick(at);
				RootRun::scene().render_grid(g.frame);
				expect(std::ranges::count_if(g.flashes.flashes(),
				                             [](const deluge::ui::widgets::grid::PadFlash& f) {
					                             return f.x == kInterpolationX && f.y == kInterpolationY;
				                             }))
				    .to_equal(0, "no interpolation flash after the mute press's drum change");
			}
		}

		am::Rig rig{K::KIT};
		am::ShimSide scene{rig};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		for (const diff::Step& step : editor(K::KIT).s) {
			scene.feed(step, ++at);
		}
		expect(scene.frame(++at).model).to_contain(std::string{" mode=p "}, "the scene's editor");
		const ::Drum* const before = static_cast<Kit*>(getCurrentClip()->output)->selected_drum();
		for (const diff::Step& step : Steps{}.pad(kAudition, other).s) {
			scene.feed(step, ++at);
		}
		expect(static_cast<Kit*>(getCurrentClip()->output)->selected_drum())
		    .not_()
		    .to_equal(before, "the audition selects the other drum");
		const std::string after = scene.frame(++at).model;
		expect(after).to_contain(std::string{" mode=o "}, "the scene's overview");
		expect(after).to_contain(std::string{" c0=- "}, "the scene clears the clip's selection");
	});

	// `main`'s `auditionPadAction` on another drum under the editor: `initParameterSelection` cancels the popup and
	// stops every shortcut blink (`resetShortcutBlinking`, no `blinkShortcuts` after), then `drawNoteCode` draws the
	// drum's name. The interpolation shortcut stays dark until the next selection's `blinkShortcuts`.
	it("shows the drum's name as another drum's audition sends the editor to the overview, the shortcuts dark until "
	   "the next selection, as main does",
	   _ {
		const auto interpolation_flashes_at = [](uint32_t now) {
			deluge::ui::test::GridRig g;
			g.begin_tick(now);
			RootRun::scene().render_grid(g.frame);
			return static_cast<int>(
			    std::ranges::count_if(g.flashes.flashes(), [](const deluge::ui::widgets::grid::PadFlash& f) {
				    return f.x == kInterpolationX && f.y == kInterpolationY;
			    }));
		};
		const uint8_t other = note_row(K::KIT, 1);
		RootRun run{K::KIT};
		run.feed(editor(K::KIT));
		expect(RootRun::scene().interpolation()).to_be_true();
		run.forget_popups();
		run.feed(Steps{}.down(kAudition, other));
		expect(run.last.model).to_contain(std::string{" mode=o "}, "the overview");
		run.settle();
		expect(deluge::gui::ui::shared_note_edit_session().readout().up()).to_be_true("the drum's name up while the pad is held: " + run.popups);
		const uint32_t t0 = deluge::gui::ui::shellRuntime().nowMs() + 1000000;
		expect(interpolation_flashes_at(t0)).to_equal(0, "no interpolation flash after the drum change");
		expect(interpolation_flashes_at(t0 + 3000)).to_equal(0, "nor 3 s on");
		run.feed(Steps{}.up(kAudition, other).pad(kLpfX, kLpfY));
		expect(run.last.model).to_contain(std::string{" mode=p "}, "the next selection");
		expect(interpolation_flashes_at(t0 + 6000)).to_equal(1, "the selection flashes it");
	});

	// Interpolation turned on while the drum change has its blink unset: `main`'s `toggleAutomationInterpolation` runs
	// `blinkInterpolationShortcut`, which flashes it at once.
	it("flashes the interpolation shortcut at once as it is turned on after a drum change, as main does", _ {
		const auto interpolation_flashes_at = [](uint32_t now) {
			deluge::ui::test::GridRig g;
			g.begin_tick(now);
			RootRun::scene().render_grid(g.frame);
			return static_cast<int>(
			    std::ranges::count_if(g.flashes.flashes(), [](const deluge::ui::widgets::grid::PadFlash& f) {
				    return f.x == kInterpolationX && f.y == kInterpolationY;
			    }));
		};
		const uint8_t other = note_row(K::KIT, 1);
		RootRun run{K::KIT};
		run.feed(editor(K::KIT));
		run.feed(Steps{}.down(kAudition, other));
		expect(run.last.model).to_contain(std::string{" mode=o "}, "the overview");
		const uint32_t t0 = deluge::gui::ui::shellRuntime().nowMs() + 1000000;
		expect(interpolation_flashes_at(t0)).to_equal(0, "dark after the drum change");
		run.feed(Steps{}.up(kAudition, other).hold(ButtonId::Shift).pad(kInterpolationX, kInterpolationY));
		expect(RootRun::scene().interpolation()).to_be_false("SHIFT and its shortcut turned it off");
		run.feed(Steps{}.pad(kInterpolationX, kInterpolationY).release(ButtonId::Shift));
		expect(RootRun::scene().interpolation()).to_be_true("and on again");
		expect(interpolation_flashes_at(t0 + 10)).to_equal(1, "a flash at once");
		expect(interpolation_flashes_at(t0 + 20)).to_equal(0);
		expect(interpolation_flashes_at(t0 + 3010)).to_equal(1, "the next 3 s on");
	});

	// Back into the note editor on a pitch with no row (the clip view's rows scrolled under the selected pad row):
	// `main` makes the pitch's row as the view first draws the row's name, before any input; the scene makes it as it
	// opens.
	it("makes the selected pitch's row as it resumes into the note editor, before any input, as main does", _ {
		// CLIP's press opens the view; its release would be the scene's first input, so the case ends before it.
		const Steps steps = note_editor(K::SYNTH).tap(ButtonId::Clip).turn(EncoderRole::Vertical, 5).hold(ButtonId::Clip);
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)side.frame(at);
		for (const diff::Step& step : steps.s) {
			side.feed(step, ++at);
			(void)side.frame(++at);
		}
		expect(static_cast<int>(am::ShimSide::scene().mode()))
		    .to_equal(static_cast<int>(deluge::ui::scenes::automation::Mode::Note), "the view resumed into the note editor");
		const uint8_t selected = deluge::gui::ui::note_edit::selected_y().value_or(0);
		expect(getCurrentInstrumentClip()->getNoteRowOnScreen(selected, currentSong))
		    .not_()
		    .to_be_null("the selected pad row's pitch has its row");
	});

	// A select makes nothing, an expression set included: a kit row's expression shortcut selected, then a note added
	// in the note editor, leaves the row with no expression lanes.
	it("makes no expression lanes for a kit row's expression shortcut, a note added after", _ {
		RootRun run{K::KIT};
		const auto expression_set = [] {
			::Drum* const drum = static_cast<Kit*>(getCurrentClip()->output)->selected_drum();
			::NoteRow* const row = drum != nullptr ? getCurrentInstrumentClip()->getNoteRowForDrum(drum) : nullptr;
			return row != nullptr ? static_cast<const void*>(row->paramManager.getExpressionParamSet()) : nullptr;
		};
		expect(expression_set()).to_be_null("the row starts with no expression lanes");
		run.feed(Steps{}.pad(15, 0));
		expect(run.last.model).to_contain(std::string{" mode=p "}, "the expression lane's editor");
		expect(expression_set()).to_be_null("the select makes none");
		const std::string before = ne::clip_digest(*getCurrentInstrumentClip());
		run.feed(to_overview().then(note_editor(K::KIT)).pad(5, 6));
		expect(ne::clip_digest(*getCurrentInstrumentClip())).not_().to_equal(before, "the note is added");
		expect(expression_set()).to_be_null("nor does the note");
	});

	// The knobs' rings follow the selected lane: a missing lane shows the value its first write would start from, not
	// the last lane's.
	it("shows a missing CC's starting value on the rings after a CC with a value, pitch bend bipolar", _ {
		const auto rings = [] {
			std::string out;
			for (int32_t k = 0; k < 2; ++k) {
				out += std::format("{}{} ", deluge::ui::test::indicator_level(k),
				                   deluge::ui::test::indicator_shown(k).bipolar ? "b" : "");
			}
			return out;
		};
		const auto fresh_rings = [&](uint8_t x, uint8_t y) {
			RootRun fresh{K::MIDI};
			fresh.feed(Steps{}.pad(x, y));
			return rings();
		};
		const std::string missing_cc = fresh_rings(0, 1);
		const std::string bend = fresh_rings(kBendX, kBendY);
		expect(bend).to_contain(std::string{"b"}, "pitch bend's rings are bipolar");
		for (const auto& [x, y, want] : {std::tuple{uint8_t{0}, uint8_t{1}, missing_cc},
		                                  std::tuple{uint8_t{kBendX}, uint8_t{kBendY}, bend}}) {
			RootRun run{K::MIDI};
			run.feed(Steps{}.pad(kLpfX, kLpfY).pad(4, 7).then(to_overview()));
			const std::string written = rings();
			run.feed(Steps{}.pad(x, y));
			expect(rings()).to_equal(want, std::format("({},{}) after CC 74's written lane, whose rings were {}", x, y,
			                                           written));
		}
	});

	it("names the ledger row and the task each case waits on", _ {
		for (const LedgerCase& lc : all_cases()) {
			expect(lc.ledger_row).to_be_greater_than(0);
			expect(static_cast<int>(lc.task)).to_be_greater_than(9, lc.c.name + " waits on " + pending(lc));
			// The bound is 19: the CC rename waits on the root view, whose shell carries the scene it pushes.
			expect(static_cast<int>(lc.task)).to_be_less_than(19, lc.c.name + " waits on " + pending(lc));
		}
	});

	it("ties every case main decides to a snapshot recorded on main", _ {
		size_t decided = 0;
		size_t awaiting_seen = 0;
		for (const LedgerCase& lc : all_cases()) {
			if (lc.main_decides()) {
				++decided;
				expect(emulator_snapshot_exists(lc.emulator)).to_be_true(lc.c.name + " -> " + std::string{lc.emulator});
				const bool awaiting = std::ranges::find(kAwaitingSnapshot, lc.c.name) != kAwaitingSnapshot.end();
				const bool names_snapshot = lc.emulator.find(':') != std::string_view::npos;
				expect(names_snapshot).not_().to_equal(awaiting, lc.c.name + " names a snapshot unless it awaits one");
				awaiting_seen += awaiting ? 1 : 0;
			}
		}
		expect(decided).to_equal(main_cases().size() + kDecidedCells.size());
		expect(awaiting_seen).to_equal(kAwaitingSnapshot.size());
	});

	// An undo that restores the clip's scroll or zoom (`undoClipScroll`, `undoClipZoom`, which hand the restored
	// navigation to the view) slides the editor's pads there, as `main`'s `ActionLogger` slides its view
	// (`initiateXScroll`, `initiateXZoom`), and the editor's pads take no press until the slide ends, as `main`'s edit
	// pads take none in the scroll and zoom modes.
	it("slides the editor's pads to an undo's restored scroll and zoom, taking no edit press until it ends", _ {
		for (const bool zoom : {false, true}) {
			const std::string what = zoom ? "zoom" : "scroll";
			RootRun run{K::SYNTH};
			run.feed(editor(K::SYNTH));
			auto& nav = currentSong->persistentView;
			const int32_t scroll = nav.xScroll[NAVIGATION_CLIP];
			const auto zoomed = static_cast<int32_t>(nav.xZoom[NAVIGATION_CLIP]);
			if (zoom) {
				nav.xZoom[NAVIGATION_CLIP] = zoomed >> 1;
			}
			else {
				nav.xScroll[NAVIGATION_CLIP] = scroll + (kDisplayWidth * zoomed);
			}
			automation_navigation_restored();
			expect(RootRun::scene().sliding()).to_be_true(what + ": the restored navigation slides");
			run.at_ms += 1;
			run.side.feed(diff::Step::pad(9, 6, true), run.at_ms);
			run.settle();
			expect(run.last.model).to_contain(std::string{" presses=0 "}, what + ": the press during the slide is not taken");
			expect(RootRun::scene().sliding()).to_be_false(what + ": the slide ended with the frame");
			run.step(diff::Step::pad(9, 6, false));
			nav.xScroll[NAVIGATION_CLIP] = scroll;
			nav.xZoom[NAVIGATION_CLIP] = zoomed;
		}
	});

	// A learned CC over the param editor, with nothing held and with pads held, after a ramped range: `main` writes no
	// ramped node for it. The view's interpolation flags are reset after each of the editor's own writes, so the
	// region write the model reads them in sees them off. Each CC is checked to have written: the lane's value moves
	// and the undo log takes a step or a different last step.
	it("writes a learned CC over the param editor without a ramp, as main does", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		expect(RootRun::scene().interpolation()).to_be_true("interpolation starts on");
		run.feed(range());
		const std::optional<project::ParamAddress> lpf = lpf_address();
		expect(lpf.has_value()).to_be_true("the low-pass filter's lane");
		if (!lpf) {
			return;
		}
		note_digest("learned: after the range", run.last.model);
		const std::vector<project::ParamNode> ranged = nodes_of(*lpf);
		expect(std::ranges::any_of(ranged, [](const project::ParamNode& n) { return n.interpolated; }))
		    .to_be_true("the editor's range ramps");
		learn_lpf();
		// One CC, its write checked: the lane's nodes, value and the undo log before and after.
		const auto cc = [&](std::string_view label, uint8_t value) {
			const Probe before = probe(*lpf);
			send_learned_cc(value);
			run.settle(10);
			const Probe after = probe(*lpf);
			note_digest(std::format("learned: {}: {} -> {}", label, before.text(), after.text()), run.last.model);
			expect(after.value).not_().to_equal(before.value, std::string{label} + ": the value moves");
			expect(after.log()).not_().to_equal(before.log(), std::string{label} + ": the undo log takes it");
			expect(any_new_ramp(before.nodes, after.nodes)).to_be_false(new_nodes(before.nodes, after.nodes));
		};
		// The knob's first CC places it and writes nothing; the next ones write, each after a step of another kind
		// (a further CC with nothing between would join the open step).
		send_learned_cc(0);
		run.settle(10);
		note_digest("learned: CC 0, nothing held, the knob placed", run.last.model);
		cc("CC 127, nothing held", 127);
		// Each held pad writes its own square (the editor's write) before the CC: compare from there.
		run.feed(Steps{}.down(10, 6));
		cc("CC 20 with (10,6) held", 20);
		run.feed(Steps{}.down(12, 2).down(15, 2));
		cc("CC 100 with (10,6), (12,2) and (15,2) held", 100);
		run.feed(Steps{}.up(15, 2).up(12, 2).up(10, 6));
	});

	// The same learned CC in the note editor over a held note: the note's region is the knobs' region, so the write
	// reaches the region path while the automation view is the root. It steps.
	it("writes a learned CC over a held note in the note editor as a step, as main does", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH).then(range()));
		const std::optional<project::ParamAddress> lpf = lpf_address();
		expect(lpf.has_value()).to_be_true("the low-pass filter's lane");
		if (!lpf) {
			return;
		}
		const std::vector<project::ParamNode> ranged = nodes_of(*lpf);
		learn_lpf();
		run.feed(to_overview().then(note_editor(K::SYNTH)).down(2, 6).wait(600));
		expect(run.last.model).to_contain(std::string{" mode=n "});
		send_learned_cc(110);
		run.settle(10);
		const std::vector<project::ParamNode> after = nodes_of(*lpf);
		run.feed(Steps{}.up(2, 6));
		note_digest("learned in the note editor: CC 110 over the held note at square 2", run.last.model);
		note_digest("learned in the note editor: new nodes:" + new_nodes(ranged, after), "");
		expect(new_nodes(ranged, after).empty()).to_be_false("the held note's region is written");
		expect(any_new_ramp(ranged, after)).to_be_false(new_nodes(ranged, after));
	});

	// The menu's value over the param editor (the menu view), with nothing held, a pad held and a range held, after
	// a ramped range: `main` writes no ramped node for it. Each turn is checked to have written (the lane's value
	// moves); the turns go down from the filter's open default, three detents at a time, clear of its floor.
	it("writes the menu's value over the param editor without a ramp, as main does", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH).then(range()));
		const std::optional<project::ParamAddress> lpf = lpf_address();
		expect(lpf.has_value()).to_be_true("the low-pass filter's lane");
		if (!lpf) {
			return;
		}
		run.feed(menu_view());
		expect(automation_on_menu_view()).to_be_true(run.last.model);
		const auto turn = [&](std::string_view label) {
			const Probe before = probe(*lpf);
			run.feed(Steps{}.turn(EncoderRole::Select, -3));
			const Probe after = probe(*lpf);
			note_digest(std::format("menu: {}: {} -> {}", label, before.text(), after.text()), run.last.model);
			expect(after.value).not_().to_equal(before.value, std::string{label} + ": the value moves");
			expect(any_new_ramp(before.nodes, after.nodes)).to_be_false(new_nodes(before.nodes, after.nodes));
		};
		turn("Select -3, nothing held");
		// Each held pad writes its own square (the editor's write) before the turn: compare from there.
		run.feed(Steps{}.down(5, 3).wait(600));
		turn("Select -3 with (5,3) held past the hold time");
		run.feed(Steps{}.up(5, 3).down(8, 5).down(12, 5));
		turn("Select -3 with (8,5) and (12,5) held");
		run.feed(Steps{}.up(12, 5).up(8, 5).tap(ButtonId::Back));
	});

	// A range lasts while its first pad is held: the upper knob edits its second end after that pad is let go. Once
	// the hold ends, the range is gone: a knob edits the clip value as a gold knob does (#5425), and no end of the
	// range is edited again.
	it("keeps a range while its hold lasts and no end of it after, as main does", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH).down(2, 1).wait(600).down(10, 6).wait(600).up(10, 6));
		const std::optional<project::ParamAddress> lpf = lpf_address();
		expect(lpf.has_value()).to_be_true("the low-pass filter's lane");
		if (!lpf) {
			return;
		}
		expect(automation_range_selected()).to_be_true("the range lasts while (2,1) is held");
		const std::vector<project::ParamNode> ranged = nodes_of(*lpf);
		run.feed(Steps{}.turn(EncoderRole::GoldUpper, 2));
		const std::vector<project::ParamNode> turned = nodes_of(*lpf);
		note_digest("range kept: the upper knob over the released end:" + new_nodes(ranged, turned), run.last.model);
		expect(new_nodes(ranged, turned).empty()).to_be_false("the range's second end is edited");
		run.feed(Steps{}.up(2, 1));
		expect(automation_range_selected()).to_be_false("the range ends with its hold");
		const std::vector<project::ParamNode> released = nodes_of(*lpf);
		run.feed(Steps{}.turn(EncoderRole::GoldUpper, 1));
		const std::vector<project::ParamNode> after = nodes_of(*lpf);
		note_digest("range gone: the upper knob after the hold:" + new_nodes(released, after), run.last.model);
		// No end of the range is edited: the turn moves the clip value, every node with it (#5425's layered editing)
		std::vector<std::pair<int32_t, bool>> places_released;
		std::vector<std::pair<int32_t, bool>> places_after;
		std::vector<int64_t> moves;
		for (size_t i = 0; i < std::min(released.size(), after.size()); ++i) {
			places_released.emplace_back(released[i].pos, released[i].interpolated);
			places_after.emplace_back(after[i].pos, after[i].interpolated);
			moves.push_back(int64_t{after[i].value} - released[i].value);
		}
		expect(std::pair{places_after, after.size()}).to_equal(std::pair{places_released, released.size()});
		expect(std::ranges::count(moves, moves.empty() ? 0 : moves.front())).to_equal(std::ranges::ssize(moves));
		expect(moves.empty() ? int64_t{0} : moves.front()).not_().to_equal(int64_t{0});
	});

	// One pad's write is one undo step, and its lane is what one write of the same region makes: `main` writes the
	// region twice, and the second write changes nothing.
	it("files a single pad's write as one undo step, its lane as one write makes it, as main does", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		const std::optional<project::ParamAddress> lpf = lpf_address();
		expect(lpf.has_value()).to_be_true("the low-pass filter's lane");
		if (!lpf) {
			return;
		}
		const int32_t undo_before = ne::undo_steps();
		const std::vector<project::ParamNode> before = nodes_of(*lpf);
		note_digest("single pad: before", run.last.model);
		run.feed(Steps{}.pad(4, 3));
		const std::vector<project::ParamNode> written = nodes_of(*lpf);
		const int32_t undo_written = ne::undo_steps();
		note_digest("single pad: after (4,3)", run.last.model);
		run.feed(Steps{}.tap(ButtonId::Back));
		const std::vector<project::ParamNode> undone = nodes_of(*lpf);
		const int32_t undo_undone = ne::undo_steps();
		note_digest("single pad: after BACK 1", run.last.model);
		run.feed(Steps{}.tap(ButtonId::Back));
		const std::vector<project::ParamNode> undone_twice = nodes_of(*lpf);
		note_digest("single pad: after BACK 2", run.last.model);
		expect(undo_written).to_equal(undo_before + 1);
		expect(undo_undone).to_equal(undo_before);
		expect(nodes_text(undone)).to_equal(nodes_text(before));
		expect(nodes_text(undone_twice)).to_equal(nodes_text(before));

		// The same region written once, as the editor's single press writes it: a node on each side at the lane's
		// value there, then the pad's square.
		const auto zoom = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
		const int32_t start = 4 * zoom;
		const auto centre = std::ranges::find_if(written, [&](const project::ParamNode& n) { return n.pos == start; });
		expect(nodes_text(written)).to_contain(std::format(" {}/", start), "the pad's square starts a node");
		if (centre == written.end()) {
			return;
		}
		constexpr int32_t kNodeWidth = 3;
		const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact_found(*currentSong, *lpf);
		expect(lane.has_value()).to_be_true("the low-pass filter's lane is held");
		if (!lane) {
			return;
		}
		const int32_t left = deluge::players::valuePossiblyAtPos(*lane, start - kNodeWidth);
		const int32_t right = deluge::players::valuePossiblyAtPos(*lane, start + kNodeWidth);
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		using Resolve = deluge::edits::SetParamValue::Resolve;
		deluge::edits::SetParamValue left_edit{*lpf, left, start - kNodeWidth, kNodeWidth, Resolve::EXACT};
		deluge::edits::SetParamValue right_edit{*lpf, right, start + kNodeWidth, kNodeWidth, Resolve::EXACT};
		deluge::edits::SetParamValue pad_edit{*lpf, static_cast<int32_t>(centre->value), start, zoom, Resolve::EXACT};
		(void)deluge::edits::apply(ctx, left_edit);
		(void)deluge::edits::apply(ctx, right_edit);
		(void)deluge::edits::apply(ctx, pad_edit);
		const std::vector<project::ParamNode> once = nodes_of(*lpf);
		run.settle(10);
		note_digest("single pad: the same region written once", run.last.model);
		expect(nodes_text(once)).to_equal(nodes_text(written));
	});

	it("makes a cable its sound no longer holds with a pad's write, one undo taking back both", _ {
		expect_one_step_for_cable_and_write(self, Steps{}, Steps{}.pad(4, 5));
	});

	it("makes a cable its sound no longer holds with a knob's write with no pad held, one undo taking back both", _ {
		expect_one_step_for_cable_and_write(self, Steps{}, Steps{}.turn(EncoderRole::GoldUpper, 3));
	});

	it("makes a cable its sound no longer holds with a paste, one undo taking back both", _ {
		expect_one_step_for_cable_and_write(
		    self, Steps{}.pad(4, 5).chord(ButtonId::Learn, ButtonId::XEnc),
		    Steps{}.hold(ButtonId::Learn).chord(ButtonId::Shift, ButtonId::XEnc).release(ButtonId::Learn));
	});

	it("opens no step and keeps the redo for a write whose cable the full mod matrix refuses", _ {
		RootRun run{K::SYNTH};
		const project::ParamAddress cable = shortcut_cable();
		fill_cables(cable);
		expect(std::ssize(deluge::edits::cables::list_at(*currentSong, owner_of(cable)))).to_equal(kMaxNumPatchCables);
		run.feed(editor(K::SYNTH).pad(4, 3).tap(ButtonId::Back).then(to_overview()).pad(kCableX, kCableY));
		const int32_t undo = ne::undo_steps();
		const int32_t redo = am::detail::redo_steps();
		expect(redo).to_be_greater_than(0);
		expect(cable_held(cable)).to_be_false();
		run.feed(Steps{}.pad(4, 5).turn(EncoderRole::GoldUpper, 3));
		expect(cable_held(cable)).to_be_false();
		expect(ne::undo_steps()).to_equal(undo);
		expect(am::detail::redo_steps()).to_equal(redo);
	});

	// `main`'s delete looks the lane up making it (`getPatchCableAutoParamFromId`); a cable the full mod matrix
	// refuses gives no autoParam, so `main` deletes nothing and shows no popup.
	it("shows no AUTOMATION DELETED and makes nothing for a cable the full mod matrix refuses", _ {
		RootRun run{K::SYNTH};
		const project::ParamAddress cable = shortcut_cable();
		fill_cables(cable);
		run.feed(editor(K::SYNTH).pad(4, 3).tap(ButtonId::Back).then(to_overview()).pad(kCableX, kCableY));
		run.settle();
		run.forget_popups();
		const int32_t undo = ne::undo_steps();
		const int32_t redo = am::detail::redo_steps();
		expect(cable_held(cable)).to_be_false();
		run.feed(Steps{}.hold(ButtonId::XEnc).tap(ButtonId::Back).release(ButtonId::XEnc));
		run.settle();
		expect(run.popups).not_().to_contain(std::string{"Automation deleted"});
		expect(cable_held(cable)).to_be_false();
		expect(std::ssize(deluge::edits::cables::list_at(*currentSong, owner_of(cable)))).to_equal(kMaxNumPatchCables);
		expect(ne::undo_steps()).to_equal(undo);
		expect(am::detail::redo_steps()).to_equal(redo);
	});

	// The arrangement context's sidebar reads the arrangement's rows as they stand at each frame and press, the context
	// shown throughout: a track added after the others takes a row with its status pad at the next frame, a tap there
	// mutes that track, and the track moved and then removed leaves its rows as the arrangement now has them.
	it("follows the arrangement's tracks as they are added, moved and removed beneath it", _ {
		am::Rig rig{K::ARRANGEMENT};
		am::ShimSide scene{rig};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		const bind::ArrangementRows& rows = deluge::gui::shell_host::arrangement_rows();
		const auto lit = [&] {
			// The rows' change asks for the pads again, as the command that makes it does.
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
			const diff::Frame f = scene.frame(++at);
			std::string column;
			for (size_t row = 0; row < diff::Mask::kRows; ++row) {
				column += f.pads[row][kMute] == diff::Frame::Rgb{} ? '.' : '#';
			}
			return column;
		};
		const auto row_of = [&](project::TrackId track) -> std::optional<uint8_t> {
			const auto on_screen = rows.rows_on_screen();
			for (size_t y = 0; y < on_screen.size(); ++y) {
				if (on_screen[y] == track) {
					return static_cast<uint8_t>(y);
				}
			}
			return std::nullopt;
		};
		const auto tap = [&](uint8_t y) {
			for (const diff::Step& step : Steps{}.pad(kMute, y).s) {
				scene.feed(step, ++at);
			}
		};
		// The arrangement's first rows on the screen from the bottom row up.
		currentSong->persistentView.arrangementYScroll = 0;
		const std::string before = lit();

		Instrument* const added = StorageManager::createNewNonAudioInstrument(OutputType::MIDI_OUT, 5, 0);
		currentSong->addOutput(added, false);
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		added->setupWithoutActiveClip(setupModelStackWithSong(memory, currentSong));
		deluge::model::clip_writes::adopt_all(*currentSong);
		deluge::bridge::refresh_topology(*currentSong);
		const project::TrackId track{added->id().value_or(0)};
		const std::string with = lit();
		expect(std::ranges::count(with, '#')).to_equal(std::ranges::count(before, '#') + 1, before + " -> " + with);
		const std::optional<uint8_t> row = row_of(track);
		expect(row.has_value()).to_be_true("the added track has a row");
		if (!row) {
			return;
		}
		tap(*row);
		expect(added->mutedInArrangementMode).to_be_true("its status pad mutes it");

		expect(deluge::gui::shell_host::move_track(track, -1)).to_be_true("the track moves down");
		deluge::bridge::refresh_topology(*currentSong);
		const std::optional<uint8_t> moved = row_of(track);
		expect(moved.has_value()).to_be_true("the moved track has a row");
		if (moved) {
			expect(static_cast<int>(*moved)).not_().to_equal(static_cast<int>(*row), "the moved track's row");
			(void)lit();
			tap(*moved);
		}
		expect(added->mutedInArrangementMode).to_be_false("its new row's status pad unmutes it");

		expect(deluge::gui::shell_host::delete_track(track).has_value()).to_be_true("the track is removed");
		deluge::bridge::refresh_topology(*currentSong);
		expect(lit()).to_equal(before);
	});

	// `main`'s graphics routine runs the arranger's frame once per frame period, playing or stopped; a tick for input
	// between frames runs none.
	it("runs the arrangement's frame once per frame period, stopped, whatever ticks between", _ {
		am::Rig rig{K::ARRANGEMENT};
		am::ShimSide scene{rig};
		scene.enter();
		expect(am::ShimSide::scene().frame_driven()).to_be_true("the arrangement context is frame-driven");
		// The entry's tick ran the first frame; ticks every millisecond for ten frame periods run ten more.
		expect(scene.arrangement_frames(1, 10 * deluge::ui::shell::kGraphicsRoutineMs)).to_equal(10u);
	});

	it("runs no arrangement frame in a clip's context", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide scene{rig};
		scene.enter();
		expect(am::ShimSide::scene().frame_driven()).to_be_false("a clip's context is not frame-driven");
		expect(scene.arrangement_frames(1, 10 * deluge::ui::shell::kGraphicsRoutineMs)).to_equal(0u);
	});

	// The song's VU meter on: the arrangement's status and audition pads take no press, the track left as it was.
	it("leaves the arrangement's sidebar alone under the VU meter, as main does", _ {
		am::Rig rig{K::ARRANGEMENT};
		am::ShimSide scene{rig};
		const diff::Case c{.name = "sidebar_under_vu_meter arrangement",
		                   .steps = Steps{}.pad(kMute, 0).down(kAudition, 0).up(kAudition, 0).s};
		deluge::gui::ui::sharedModKnobs().set_vu_meter(true);
		const std::vector<diff::Frame> frames = diff::record(c, scene);
		const bool muted_any = std::ranges::any_of(deluge::gui::shell_host::arrangement_rows().tracks(),
		                                           [](const bind::ArrangementTrack& t) { return t.muted; });
		deluge::gui::ui::sharedModKnobs().set_vu_meter(false);
		// Each press is refused: the view's state and the model stay as the first frame shows them.
		for (size_t i = 1; i < frames.size(); ++i) {
			expect(frames[i].model).to_equal(frames.front().model, std::format("frame {}", i));
		}
		expect(muted_any).to_be_false("no track muted");
	});

	// A row's audition held through CLIP, SESSION and KEYBOARD: each leave is refused and the hold survives it, its
	// track still on the screen and its audition pad still red, until its own release ends it.
	it("keeps a row's audition held through CLIP, SESSION and KEYBOARD, as main does", _ {
		am::Rig rig{K::ARRANGEMENT};
		am::ShimSide scene{rig};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		const auto feed = [&](const Steps& steps) {
			for (const diff::Step& step : steps.s) {
				scene.feed(step, ++at);
			}
			return scene.frame(++at);
		};
		const auto audition_pad = [](const diff::Frame& f) {
			const diff::Frame::Rgb c = f.pads[0][kAudition];
			return std::format("{},{},{}", c.r, c.g, c.b);
		};
		const diff::Frame overview = scene.frame(++at);
		const diff::Frame held = feed(Steps{}.down(kAudition, 0));
		expect(held.oled).not_().to_equal(overview.oled, "the press shows its track");
		expect(audition_pad(held)).to_equal(std::string{"255,0,0"}, "the audition pad lit red");
		const diff::Frame after = feed(Steps{}.tap(ButtonId::Clip).tap(ButtonId::Session).tap(ButtonId::Keyboard));
		expect(after.model).to_contain(std::string{" root=t "}, "the view is still the root");
		expect(after.oled).to_equal(held.oled, "the track still on the screen");
		expect(audition_pad(after)).to_equal(std::string{"255,0,0"}, "the audition pad still red");
		const diff::Frame released = feed(Steps{}.up(kAudition, 0));
		expect(released.oled).to_equal(overview.oled, "the release ends the hold");
		expect(audition_pad(released)).to_equal(std::string{"0,0,0"}, "the audition pad dark again");
	});

	// A press on the square's own velocity row, then a second pad in its column: the midpoint is an edit, so the first
	// press's quick release keeps the note, as main's `setVelocity` clears the press's delete-on-release.
	it("keeps the note a midpoint edited when the first press is let go quickly, as main does", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide scene{rig};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		for (const diff::Step& step : note_editor(K::SYNTH).s) {
			scene.feed(step, ++at);
		}
		const bind::VelocityFacts& facts = deluge::gui::shell_host::velocity_facts();
		const project::ClipAddress clip{.clip_id = currentSong->getCurrentClip()->id()};
		const auto square = [&] { return facts.row_squares(facts.row_at(clip, note_row(K::SYNTH, 0)), am::clip_window()).squares[2]; };
		expect(static_cast<int>(square().highest)).to_equal(60);
		for (const diff::Step& step : Steps{}.down(2, 3).down(2, 6).up(2, 6).up(2, 3).s) {
			scene.feed(step, ++at);
		}
		(void)scene.frame(++at);
		expect(std::to_underlying(square().kind)).to_equal(std::to_underlying(bind::SquareKind::Head), "the note kept");
		expect(static_cast<int>(square().highest))
		    .to_equal(static_cast<int>(deluge::ui::scenes::automation::velocity_midpoint(6, 3)), "at the midpoint");
		expect(static_cast<int>(deluge::gui::ui::shared_note_edit_session().count())).to_equal(0);
	});

	// A quick tap on a lower pad sets the square's velocity and keeps the note: `main`'s `velocityEditPadAction` sends
	// it to `adjustNoteVelocity`, whose `setVelocity` clears the press's delete-on-release. A quick tap on the pad of
	// the square's own (highest) velocity goes to `instrumentClipView.editPadAction` as a plain press on the note,
	// whose short release deletes it.
	it("keeps the note a lower-pad tap sets, and deletes it for a tap on its own velocity's pad, as main does", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide scene{rig};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		for (const diff::Step& step : note_editor(K::SYNTH).s) {
			scene.feed(step, ++at);
		}
		const bind::VelocityFacts& facts = deluge::gui::shell_host::velocity_facts();
		const project::ClipAddress clip{.clip_id = currentSong->getCurrentClip()->id()};
		const auto square = [&] { return facts.row_squares(facts.row_at(clip, note_row(K::SYNTH, 0)), am::clip_window()).squares[2]; };
		expect(static_cast<int>(square().highest)).to_equal(60);
		for (const diff::Step& step : Steps{}.pad(2, 1).s) {
			scene.feed(step, ++at);
		}
		(void)scene.frame(++at);
		expect(std::to_underlying(square().kind)).to_equal(std::to_underlying(bind::SquareKind::Head), "the note kept");
		// `velocityEditPadAction` sets a lower pad's `getVelocityFromY`: `padPressValues` (0, 18, 37, …) at row 1.
		expect(static_cast<int>(square().highest)).to_equal(18, "at the lower pad's velocity");
		// The same pad again: now the square's own velocity's pad.
		for (const diff::Step& step : Steps{}.pad(2, 1).s) {
			scene.feed(step, ++at);
		}
		(void)scene.frame(++at);
		expect(std::to_underlying(square().kind)).to_equal(std::to_underlying(bind::SquareKind::None), "the note deleted");
		expect(static_cast<int>(deluge::gui::ui::shared_note_edit_session().count())).to_equal(0);
	});

	// The tempo encoder under an audition quantizes until the audition's release, which ends it, as main's
	// `commandStopQuantize` does. The quantize is entered directly: the scene's root leaves the tempo encoder to the host.
	it("ends the tempo encoder's quantize with the audition's release, as main does", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide scene{rig};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		const uint8_t row = note_row(K::SYNTH, 0);
		scene.feed(diff::Step::pad(kAudition, row, true), ++at);
		(void)scene.frame(++at);
		enterUIMode(UI_MODE_QUANTIZE);
		scene.feed(diff::Step::pad(kAudition, row, false), ++at);
		(void)scene.frame(++at);
		expect(isUIModeActive(UI_MODE_QUANTIZE)).to_be_false("the release ends the quantize");
		expect(isUIModeActive(UI_MODE_AUDITIONING)).to_be_false("and the audition");
	});

	// Three detents left under a held audition shorten the synth's first row by three squares, so square 14 is past the
	// row's own loop end. `main` makes the press's velocity the instrument's default before the
	// clip's pad press refuses a square past the row's end, so no note lands but the default has moved; the view refuses
	// the press whole, the row and the default as they were.
	it("refuses a note press past a melodic row's own loop end, setting no default velocity", _ {
		const uint8_t row = note_row(K::SYNTH, 0);
		const Steps shortened =
		    note_editor(K::SYNTH).down(kAudition, row).turn(EncoderRole::Horizontal, -3).up(kAudition, row);
		const Steps press = Steps{}.down(14, 6).up(14, 6);
		const uint8_t velocity = deluge::ui::scenes::automation::velocity_for_row(6);

		am::Rig rig{K::SYNTH};
		am::ShimSide scene{rig};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		const auto feed = [&](const Steps& steps) {
			for (const diff::Step& step : steps.s) {
				scene.feed(step, ++at);
				(void)scene.frame(++at);
			}
		};
		feed(shortened);
		const bind::VelocityFacts& facts = deluge::gui::shell_host::velocity_facts();
		const project::ClipAddress clip{.clip_id = currentSong->getCurrentClip()->id()};
		expect(static_cast<bool>(facts.row_squares(facts.row_at(clip, row), am::clip_window()).past_end[14]))
		    .to_be_true("square 14 is past the row's end");
		const std::string scene_before = ne::clip_digest(*getCurrentInstrumentClip());
		const uint8_t scene_default = getCurrentInstrument()->defaultVelocity;
		expect(scene_default).not_().to_equal(velocity, "the default differs from the press's velocity");
		feed(press);
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(scene_before, "the view adds nothing");
		expect(getCurrentInstrument()->defaultVelocity).to_equal(scene_default, "nor sets the default");
		// The view is in the note editor: a press on an empty square inside the row adds its note.
		feed(Steps{}.down(5, 6).up(5, 6));
		expect(ne::clip_digest(*getCurrentInstrumentClip())).not_().to_equal(scene_before, "a press inside the row adds");
	});

	// The audition pad's strike reaches the scene's audition: a row struck at 100 sounds at 100.
	it("auditions a row at the strike its pad brings, past the rig's usual 64", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide scene{rig};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		const uint8_t row = note_row(K::SYNTH, 0);
		scene.strike_at(100);
		scene.feed(diff::Step::pad(kAudition, row, true), ++at);
		(void)scene.frame(++at);
		expect(deluge::gui::ui::shared_note_edit_session().row_velocity(row)).to_equal(std::optional<uint8_t>{100});
		scene.feed(diff::Step::pad(kAudition, row, false), ++at);
		(void)scene.frame(++at);
	});

	// An audition pressed while the tempo encoder quantizes sounds nothing, as main's `auditioningSilently` makes it.
	it("auditions a row silently while the tempo encoder quantizes, as main does", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide scene{rig};
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		const uint8_t row = note_row(K::SYNTH, 0);
		enterUIMode(UI_MODE_QUANTIZE);
		scene.feed(diff::Step::pad(kAudition, row, true), ++at);
		(void)scene.frame(++at);
		expect(deluge::gui::ui::note_edit::silent()).to_be_true("the audition is silent");
		expect(deluge::gui::ui::shared_note_edit_session().row_velocity(row)).to_equal(std::optional<uint8_t>{});
		scene.feed(diff::Step::pad(kAudition, row, false), ++at);
		(void)scene.frame(++at);
		expect(isUIModeActive(UI_MODE_QUANTIZE)).to_be_false("the release ends the quantize");
	});

	// ---- The velocity fold (`main`'s #5365). `main` decides each: the values are its `VelocityFold`'s on the same
	// presses, and the parity scripts' snapshots named in `main_cases` show them on `main`'s image. ----

	// A kit under AFFECT ENTIRE opens the note editor folded, from the automation view's velocity shortcut and from the
	// instrument clip view's, where both refused it before.
	it("opens a kit under AFFECT ENTIRE folded from the velocity shortcut, as main does", _ {
		RootRun run{K::KIT_AFFECT_ENTIRE};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE));
		expect(run.last.model).to_contain(std::string{" mode=n "}, "the view's note editor");
		expect(RootRun::scene().folded()).to_be_true("folded");
		expect(affect_entire_lit(run.last.model)).to_be_true("AFFECT ENTIRE lit while folded");

		// The instrument clip view's shortcut, through the host's `NOTE_VELOCITY` entry.
		RootRun clip{K::KIT_AFFECT_ENTIRE};
		clip.feed(Steps{}.tap(ButtonId::Clip));
		expect(static_cast<UI*>(getRootUI())).to_equal(static_cast<UI*>(&instrumentClipRootView()), "the instrument clip view");
		clip.feed(note_editor(K::KIT_AFFECT_ENTIRE));
		expect(static_cast<UI*>(getRootUI())).to_equal(static_cast<UI*>(&automationView), "the clip view's shortcut opens the view");
		expect(clip.last.model).to_contain(std::string{" mode=n "}, "on the note editor");
	});

	// Every note starting in the pressed column, in every row, scaled by one ratio so the highest takes the pad's
	// velocity: the second row's 80 becomes 110 (row 6), the first row's 60 becomes 60 * 110 / 80 = 82.5, 83.
	it("scales a fold column's notes across its rows by one ratio, as main does", _ {
		RootRun run{K::KIT_AFFECT_ENTIRE, false, kit_shared_column};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(60);
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 1, 2)).to_equal(80);
		const int32_t undo = ne::undo_steps();
		run.feed(Steps{}.down(2, 6));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(83, "the first row keeps its ratio");
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 1, 2)).to_equal(110, "the highest takes the pad's velocity");
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 3)).to_equal(60, "the next column untouched");
		run.feed(Steps{}.up(2, 6));
		expect(ne::undo_steps()).to_equal(undo + 1, "the hold is one undo step");
	});

	it("takes two pads' midpoint for a second press in the held fold column, as main does", _ {
		RootRun run{K::KIT_AFFECT_ENTIRE};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE).down(2, 7).down(2, 5));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(109, "(127 + 91) / 2");
		run.feed(Steps{}.up(2, 5).up(2, 7));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(109);
	});

	// From the held column's highest (square 2 set to 37 by its press) to the second pad's 110, over the columns with a
	// note starting (2, 3, 5, 9, 12 and 14): 37 + 73 * i / 5, rounded.
	it("ramps the fold's step columns between two presses, as main does", _ {
		RootRun run{K::KIT_AFFECT_ENTIRE};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE).down(2, 2).down(14, 6));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(37);
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 3)).to_equal(52);
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 1, 5)).to_equal(66);
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 2, 9)).to_equal(81);
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 1, 12)).to_equal(95);
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 14)).to_equal(110);
		run.feed(Steps{}.up(14, 6).up(2, 2));
	});

	// 1 to 55 over 13 step columns: step 7 is 54 * 7 / 12 = 31.5 exactly, rounded up to 33. `main`'s formula in plain
	// single precision lands on 31.499998 and gives 32; its device build (fast-math: the fraction a reciprocal product)
	// lands just over the tie and gives 33, as `fold_ramp13_step7` shows on a 37-to-91 ramp's tie (69).
	it("rounds the fold ramp's true tie half up, as main's device build does", _ {
		RootRun run{K::KIT_AFFECT_ENTIRE, false, kit_thirteen_steps};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE).down(2, 0).down(14, 3).up(14, 3).up(2, 0));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(1);
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 2, 9)).to_equal(33, "step 7 of 13");
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 14)).to_equal(55);
	});

	// `a01-automation-kit-entire`'s fold replayed on its song: each stage reads the value `main`'s OLED shows at the
	// snapshot, but one: two pads in one column fine-tuned move once, 101 where `main` shows 102.
	it("replays main's recorded kit fold to the values main shows", _ {
		const K k = K::KIT_AFFECT_ENTIRE;
		RootRun run{k, false, main_kit_song};
		Steps done = main_kit_fold(KitFold::Folded);
		run.feed(done);
		expect(RootRun::scene().folded()).to_be_true("fold_kit_folded: folded");
		const auto to = [&](KitFold stage) {
			const Steps all = main_kit_fold(stage);
			run.feed(Steps{.s = {all.s.begin() + static_cast<std::ptrdiff_t>(done.s.size()), all.s.end()}});
			done = all;
		};
		to(KitFold::ScaleHeld);
		expect(square_velocity(k, 1, 4)).to_equal(91, "fold_scale_held: 91");
		expect(square_velocity(k, 0, 4)).to_equal(53, "64 * 91 / 110, by the same ratio");
		to(KitFold::ScaleReleased);
		const std::string scaled = ne::clip_digest(*getCurrentInstrumentClip());
		to(KitFold::EmptyColumn);
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(scaled, "fold_empty_column: nothing written");
		to(KitFold::TwoPadsHeld);
		expect(square_velocity(k, 0, 8)).to_equal(109, "fold_two_pads_held: 109");
		to(KitFold::TwoPadsFine);
		expect(square_velocity(k, 1, 6)).to_equal(101, "fold_two_pads_fine: `main` 102, moving the column twice");
		to(KitFold::ToggleAuditionHeld);
		expect(RootRun::scene().folded()).to_be_true("fold_toggle_audition_held: still folded");
		to(KitFold::RampHeld);
		expect(square_velocity(k, 0, 0)).to_equal(37, "fold_ramp13_held: L 37");
		expect(square_velocity(k, 0, 12)).to_equal(91, "R 91");
		expect(square_velocity(k, 1, 7)).to_equal(69, "step 7 of 13 on its tie");
		to(KitFold::Unfolded);
		expect(RootRun::scene().folded()).to_be_false("fold_kit_unfolded: unfolded");
		to(KitFold::Step7);
		expect(square_velocity(k, 1, 7)).to_equal(69, "fold_ramp13_step7: 69");
	});

	// 55 and 110 in one column pressed to 55: the first row's 55 * 55 / 110 is 27.5 exactly, rounded up to 28, which
	// `main` shows at `scale_tie_row0_velocity` (its scale 55 / 110 is exact in single precision too).
	it("rounds a fold scale's true tie up, as main shows", _ {
		const K k = K::KIT_AFFECT_ENTIRE;
		RootRun run{k, false, main_kit_scale_tie};
		run.feed(main_kit_fold(KitFold::Folded).down(4, 3).up(4, 3));
		expect(square_velocity(k, 1, 4)).to_equal(55);
		expect(square_velocity(k, 0, 4)).to_equal(28, "27.5, rounded up");
	});

	// 18 and 37 in one column fine-tuned to 19 and 38, then pressed to 127: the first row's 19 * 127 / 38 is 63.5
	// exactly, rounded up to 64. `main` shows 63 at `scale_div_row0_velocity`: its scale 127 / 38 in single
	// precision lands below the tie. The scripts' differences list it.
	it("rounds a fold scale's true tie up where main's single precision rounds it down", _ {
		const K k = K::KIT_AFFECT_ENTIRE;
		RootRun run{k, false, main_kit_scale_down};
		run.feed(main_kit_fold(KitFold::Folded).down(13, 2).turn(EncoderRole::Horizontal, 1).up(13, 2));
		expect(square_velocity(k, 0, 13)).to_equal(19);
		expect(square_velocity(k, 1, 13)).to_equal(38);
		run.feed(Steps{}.down(13, 7).up(13, 7));
		expect(square_velocity(k, 1, 13)).to_equal(127);
		expect(square_velocity(k, 0, 13)).to_equal(64, "63.5, rounded up; `main` 63");
	});

	it("replays main's recorded synth fold to the values main shows", _ {
		const K k = K::SYNTH;
		RootRun run{k, false, main_synth_song};
		run.feed(main_synth_fold(SynthFold::Unfolded));
		expect(RootRun::scene().folded()).to_be_false("synth_unfolded_editor");
		run.feed(Steps{}.tap(ButtonId::AffectEntire));
		expect(RootRun::scene().folded()).to_be_true("synth_folded");
		run.feed(Steps{}.down(5, 4));
		expect(square_velocity(k, 1, 5)).to_equal(73, "synth_fold_press: 73");
		run.feed(Steps{}.turn(EncoderRole::Horizontal, 1));
		expect(square_velocity(k, 1, 5)).to_equal(74, "synth_fold_fine: 74");
		run.feed(Steps{}.up(5, 4));
	});

	// A press there holds nothing: a press in another column after it sets that column alone, with no ramp from it.
	it("ignores a fold press on a column where no note starts, holding nothing, as main does", _ {
		RootRun run{K::KIT_AFFECT_ENTIRE};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE));
		const std::string before = ne::clip_digest(*getCurrentInstrumentClip());
		const int32_t undo = ne::undo_steps();
		run.feed(Steps{}.pad(7, 5));
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(before, "nothing written");
		expect(ne::undo_steps()).to_equal(undo, "no undo step");
		run.feed(Steps{}.down(7, 5).down(2, 5));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(91, "a single press: the pad's velocity");
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 3)).to_equal(60, "no ramp");
		run.feed(Steps{}.up(2, 5).up(7, 5));
	});

	// The horizontal encoder with a fold press held moves each held column's notes a step a detent. Two pads held in
	// one column move it once a detent: `main` walks the presses, moving it twice.
	it("fine-tunes each held fold column once a detent, two pads in one column included", _ {
		RootRun run{K::KIT_AFFECT_ENTIRE};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE).down(2, 5));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(91);
		run.feed(Steps{}.turn(EncoderRole::Horizontal, 1));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(92);
		run.feed(Steps{}.turn(EncoderRole::Horizontal, -2));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(90);
		run.feed(Steps{}.down(2, 6));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(100, "the midpoint of 91 and 110");
		run.feed(Steps{}.turn(EncoderRole::Horizontal, 1));
		expect(square_velocity(K::KIT_AFFECT_ENTIRE, 0, 2)).to_equal(101, "once for the column, not once a pad");
		run.feed(Steps{}.up(2, 6).up(2, 5));
	});

	// AFFECT ENTIRE in a synth's note editor folds it and pops up "Fold", its LED lit; again unfolds it ("Unfold").
	// With an audition or the horizontal encoder's button held it does nothing: `main` toggles only with no UI mode
	// active.
	it("toggles a synth's fold with AFFECT ENTIRE, Fold and Unfold, the LED following, as main does", _ {
		RootRun run{K::SYNTH};
		run.feed(note_editor(K::SYNTH));
		expect(RootRun::scene().folded()).to_be_false();
		expect(affect_entire_lit(run.last.model)).to_be_false("unfolded: AFFECT ENTIRE dark");
		const int32_t undo = ne::undo_steps();
		run.feed(Steps{}.tap(ButtonId::AffectEntire));
		expect(RootRun::scene().folded()).to_be_true("folded");
		expect(run.last.model).to_contain(std::string{" mode=n "}, "the editor kept");
		expect(affect_entire_lit(run.last.model)).to_be_true("folded: AFFECT ENTIRE lit");
		expect(run.popups).to_contain(std::string{"Fold"});
		run.popups.clear();
		run.feed(Steps{}.tap(ButtonId::AffectEntire));
		expect(RootRun::scene().folded()).to_be_false("unfolded");
		expect(run.popups).to_contain(std::string{"Unfold"});
		expect(ne::undo_steps()).to_equal(undo, "a toggle files no undo step");
		const uint8_t row = note_row(K::SYNTH, 0);
		run.feed(Steps{}.down(kAudition, row).tap(ButtonId::AffectEntire).up(kAudition, row));
		expect(RootRun::scene().folded()).to_be_false("an audition held refuses the toggle");
		run.feed(Steps{}.hold(ButtonId::XEnc).tap(ButtonId::AffectEntire).release(ButtonId::XEnc));
		expect(RootRun::scene().folded()).to_be_false("the horizontal encoder's button held refuses the toggle");
	});

	// A kit's fold is its affect-entire: AFFECT ENTIRE in the folded editor turns it off and unfolds onto the selected
	// row, as the clip's own toggle does.
	it("unfolds a kit by turning its affect-entire off, the editor kept, as main does", _ {
		RootRun run{K::KIT_AFFECT_ENTIRE};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE).tap(ButtonId::AffectEntire));
		expect(getCurrentInstrumentClip()->affectEntire).to_be_false("the kit's affect-entire off");
		expect(RootRun::scene().folded()).to_be_false();
		expect(run.last.model).to_contain(std::string{" mode=n "});
		expect(run.popups).to_contain(std::string{"Unfold"});
		run.feed(Steps{}.tap(ButtonId::AffectEntire));
		expect(getCurrentInstrumentClip()->affectEntire).to_be_true("on again");
		expect(RootRun::scene().folded()).to_be_true();
	});

	// The melodic flag is the scene's, one for every non-kit clip, unsaved: it outlives leaving the editor, and a fresh
	// scene (a boot) starts unfolded.
	it("keeps a synth's fold through leaving the editor and loses it on a fresh start, as main does", _ {
		{
			RootRun run{K::SYNTH};
			run.feed(note_editor(K::SYNTH).tap(ButtonId::AffectEntire).then(to_overview()));
			expect(run.last.model).to_contain(std::string{" mode=o "}, "the overview");
			expect(RootRun::scene().folded()).to_be_false("off the editor");
			run.feed(note_editor(K::SYNTH));
			expect(RootRun::scene().folded()).to_be_true("back in the editor, folded");
		}
		RootRun fresh{K::SYNTH};
		fresh.feed(note_editor(K::SYNTH));
		expect(RootRun::scene().folded()).to_be_false("a fresh start");
	});

	// A fold ramp and a fine-tune in one hold file one undo step.
	it("files a fold hold's ramp and fine-tune as one undo step, as main does", _ {
		RootRun run{K::KIT_AFFECT_ENTIRE};
		run.feed(note_editor(K::KIT_AFFECT_ENTIRE));
		const int32_t undo = ne::undo_steps();
		run.feed(Steps{}.down(2, 2).down(14, 6).turn(EncoderRole::Horizontal, 1).up(14, 6).up(2, 2));
		expect(ne::undo_steps()).to_equal(undo + 1);
	});

	// `main`'s AFFECT ENTIRE LED in the note editor shows the fold: a kit under affect-entire opens folded, a synth
	// unfolded.
	it("lights AFFECT ENTIRE in the note editor for a kit under affect-entire, not an unfolded synth, as main does", _ {
		const auto lit = [] { return indicator_leds::ledStates[static_cast<int32_t>(IndicatorLED::AFFECT_ENTIRE)]; };
		RootRun synth{K::SYNTH};
		synth.feed(note_editor(K::SYNTH));
		expect(synth.last.model).to_contain(std::string{" mode=n "});
		expect(static_cast<bool>(lit())).to_be_false("a synth's editor, unfolded");
		RootRun kit{K::KIT_AFFECT_ENTIRE};
		kit.feed(note_editor(K::KIT_AFFECT_ENTIRE));
		expect(static_cast<bool>(lit())).to_be_true("a kit under affect-entire");
	});

	// CROSS_SCREEN alone toggles the arrangement's follow mode, which keeps the screen on the play cursor as playback
	// leaves it; CROSS_SCREEN held over another button's press leaves the mode as it is. The follow runs in the view's
	// frames, ticked here over a frame period.
	it("follows the play cursor in the arrangement's follow mode, CROSS_SCREEN alone toggling it", _ {
		am::Rig rig{K::ARRANGEMENT};
		am::ShimSide scene{rig};
		scene.enter();
		// The arrangement played from its start, as PLAY in the arranger plays it.
		currentSong->persistentView.lastClipInstanceEnteredStartPos = 0;
		am::Rig::play();
		expect(arrangement.hasPlaybackActive()).to_be_true("the arrangement plays");
		uint32_t at = diff::kFirstFrameMs;
		const auto feed = [&](const Steps& steps) {
			for (const diff::Step& step : steps.s) {
				scene.feed(step, ++at);
			}
		};
		bind::ArrangementScroll& scroll = deluge::gui::shell_host::arrangement_scroll();
		const bind::ArrangementRows& rows = deluge::gui::shell_host::arrangement_rows();
		const bool was = scroll.follow_mode();
		feed(Steps{}.hold(ButtonId::CrossScreen).tap(ButtonId::Shift).release(ButtonId::CrossScreen));
		expect(scroll.follow_mode()).to_equal(was, "another press under CROSS_SCREEN");
		feed(Steps{}.tap(ButtonId::CrossScreen));
		expect(scroll.follow_mode()).to_equal(!was, "CROSS_SCREEN alone");
		if (was) {
			feed(Steps{}.tap(ButtonId::CrossScreen));
		}
		expect(scroll.follow_mode()).to_be_true("the follow mode on");
		const int32_t start = rows.navigation().x_scroll;
		const auto zoom = static_cast<int32_t>(rows.navigation().x_zoom);
		arrangement.lastProcessedPos = start + zoom * 20;
		// The view's frames over the next frame period, which run the follow.
		(void)scene.arrangement_frames(at + 1, at + 40);
		expect(rows.navigation().x_scroll).to_be_greater_than(start, "the screen follows the play cursor");
		// The arranger's one follow is the instance that stepped: the view keeps none of its own.
		expect(deluge::gui::shared_arrangement_follow().following()).to_be_true("the shared follow stepped");
		playbackHandler.endPlayback();
	});

	// `main`'s automation view has no `playbackEnded`: the arranger's return to where playback began belongs to the
	// arranger's own view, so the automation view's arrangement stays where the follow left it, near the start or far.
	it("leaves the arrangement's screen where the follow left it when playback stops, near the start and far", _ {
		for (const int32_t columns : {3, 40}) {
			am::Rig rig{K::ARRANGEMENT};
			am::ShimSide scene{rig};
			scene.enter();
			currentSong->persistentView.lastClipInstanceEnteredStartPos = 0;
			am::Rig::play();
			deluge::gui::shell_host::arrangement_scroll().set_follow_mode(true);
			const bind::ArrangementRows& rows = deluge::gui::shell_host::arrangement_rows();
			const auto zoom = static_cast<int32_t>(rows.navigation().x_zoom);
			arrangement.lastProcessedPos = zoom * columns;
			uint32_t at = diff::kFirstFrameMs;
			(void)scene.arrangement_frames(at + 1, at + 40);
			const int32_t left_at = rows.navigation().x_scroll;
			playbackHandler.endPlayback();
			(void)scene.arrangement_frames(at + 41, at + 120);
			expect(rows.navigation().x_scroll).to_equal(left_at, "the screen stays where playback left it");
		}
	});

	// SHIFT with a shortcut over the note editor switches to the param editor: `main`'s `handleParameterSelection`
	// ends the held note presses first (`endNoteEditorPadPresses`), so the note stops and its edit step closes.
	it("lets a held note go as SHIFT and a shortcut switch the note editor to a param editor, as main does", _ {
		RootRun run{K::SYNTH};
		run.feed(note_editor(K::SYNTH).down(4, 3));
		auto& session = deluge::gui::ui::shared_note_edit_session();
		expect(static_cast<int>(session.count())).to_equal(1, "the note held");
		run.feed(Steps{}.shift_pad(kLpfX, kLpfY));
		expect(run.last.model).to_contain(std::string{" mode=p "}, "the param editor");
		expect(static_cast<int>(session.count())).to_equal(0, "the held note let go by the switch");
		run.feed(Steps{}.up(4, 3));
		expect(static_cast<int>(session.count())).to_equal(0, "its release takes nothing");
	});

	// The lane changes through SHIFT + a shortcut: `main`'s `handleParameterSelection` leaves the pad selection's cursor
	// and a range held where they are, so the knob after it edits what it edited before, on the new lane.
	it("keeps the pad selection's column through a SHIFT and shortcut lane change, as main does", _ {
		const std::vector<project::ParamNode> direct =
		    pan_nodes_after(Steps{}.pad(kPanX, kPanY).shift_pad(kPadSelectionX, kPadSelectionY).pad(5, 3));
		const std::vector<project::ParamNode> switched = pan_nodes_after(
		    editor(K::SYNTH).shift_pad(kPadSelectionX, kPadSelectionY).pad(5, 3).shift_pad(kPanX, kPanY));
		expect(direct.empty()).to_be_false("the knob writes on the selected column");
		expect(nodes_text(switched)).to_equal(nodes_text(direct));
	});

	// The held range, ends kept: the knob's turn writes the line between them on the new lane, which a fresh editor's
	// turn (one column, a step) does not.
	it("keeps a held range through a SHIFT and shortcut lane change, as main does", _ {
		const std::vector<project::ParamNode> switched = pan_nodes_after(editor(K::SYNTH)
		                                                                     .down(kRangeFirstX, kRangeFirstY)
		                                                                     .down(kRangeSecondX, kRangeSecondY)
		                                                                     .shift_pad(kPanX, kPanY));
		expect(any_new_ramp({}, switched)).to_be_true("the range's line written on the new lane");
	});

	// With the device setting that disables the audition pad shortcuts off, a held audition acts as SHIFT does for the
	// shortcut pads, as `main`'s `shortcutPadAction` reads it: it selects the lane and toggles interpolation. With the
	// setting on (the default), the same presses are edits.
	it("takes a held audition as SHIFT for the shortcuts only with the audition shortcuts enabled, as main does", _ {
		const bool disabled = FlashStorage::automationDisableAuditionPadShortcuts;
		const auto press = [&](bool shortcuts_disabled) {
			FlashStorage::automationDisableAuditionPadShortcuts = shortcuts_disabled;
			RootRun run{K::SYNTH};
			run.feed(editor(K::SYNTH).down(kAudition, note_row(K::SYNTH, 0)));
			run.feed(Steps{}.pad(kPanX, kPanY));
			const std::string lane = run.last.model;
			run.feed(Steps{}.pad(kInterpolationX, kInterpolationY));
			return std::pair{lane, run.last.model};
		};
		const auto [off_lane, off_interp] = press(false);
		const auto [on_lane, on_interp] = press(true);
		FlashStorage::automationDisableAuditionPadShortcuts = disabled;
		expect(off_lane).to_contain(std::string{"@6,3"}, "the pan lane selected");
		expect(off_interp).to_contain(std::string{" interp=0 "}, "interpolation toggled");
		expect(on_lane).not_().to_contain(std::string{"@6,3"}, "the pad is an edit with the shortcuts disabled");
		expect(on_interp).to_contain(std::string{" interp=1 "}, "interpolation left alone");
	});

	// CROSS_SCREEN alone in the note editor toggles the clip's wrap editing, at the screen's width, when the clip spans
	// more than one screen, as `main`'s `handleCrossScreenButtonAction`; another press while it is held keeps it.
	it("toggles wrap editing from the note editor on CROSS_SCREEN alone, as main does", _ {
		RootRun run{K::SYNTH};
		run.feed(note_editor(K::SYNTH));
		InstrumentClip* clip = getCurrentInstrumentClip();
		currentSong->persistentView.xZoom[NAVIGATION_CLIP] = clip->loopLength() / (2 * kDisplayWidth);
		run.feed(Steps{}.tap(ButtonId::CrossScreen));
		expect(clip->wrapEditing).to_be_true("two screens: wrap on");
		expect(cross_screen_lit()).to_be_true("its LED lit");
		expect(clip->wrapEditLevel).to_equal(static_cast<uint32_t>(clip->loopLength() / 2));
		run.feed(Steps{}.hold(ButtonId::CrossScreen).tap(ButtonId::AffectEntire).release(ButtonId::CrossScreen));
		expect(clip->wrapEditing).to_be_true("another press kept the toggle");
		run.feed(Steps{}.tap(ButtonId::CrossScreen));
		expect(clip->wrapEditing).to_be_false("wrap off");
		expect(cross_screen_lit()).to_be_false("its LED out");
	});

	// An empty arrangement row's audition press is the arranger's: once the track it makes has landed, the arranger
	// holds it through the UI mode while the pad is down. The view refuses CLIP, SESSION and KEYBOARD while the mode
	// lasts, as `main`'s do, and its pads do nothing.
	it("refuses a leave while the arranger holds a row's audition under it, as main does", _ {
		RootRun run{K::ARRANGEMENT};
		currentUIMode = UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION;
		for (const ButtonId b : {ButtonId::Clip, ButtonId::Session, ButtonId::Keyboard}) {
			run.feed(Steps{}.tap(b));
			expect(run.last.model)
			    .to_contain(std::string{" root=t "}, std::format("the view is still the root after button {}", static_cast<int>(b)));
		}
		currentUIMode = UI_MODE_NONE;
		run.feed(Steps{}.tap(ButtonId::Session));
		expect(run.last.model).not_().to_contain(std::string{" root=t "}, "the view leaves once nothing is held");
	});

	// The arranger's hold on an empty row lasts: the view's main pads do nothing under it, as main's.
	it("takes no main pad while the arranger holds a row's audition under it, as main does", _ {
		const std::string untouched = [] {
			RootRun run{K::ARRANGEMENT};
			run.feed(Steps{}.pad(kLpfX, kLpfY));
			return run.last.model;
		}();
		RootRun run{K::ARRANGEMENT};
		expect(untouched).to_contain(std::string{" mode=p "}, "a main pad selects a param when nothing is held");
		currentUIMode = UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION;
		run.feed(Steps{}.pad(kLpfX, kLpfY));
		expect(run.last.model).to_contain(std::string{" mode=o "}, "the pad is refused while the hold lasts");
		currentUIMode = UI_MODE_NONE;
	});
});
// clang-format on

DELUGE_SPEC(automation_differential_spec, automation_differential)
