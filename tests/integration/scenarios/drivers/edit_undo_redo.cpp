// Self-checking Edit undo/redo hook.
//
//   edit_undo_redo <song.XML>
//
// Drives the EDIT path (deluge::edits::SetParamValue -> apply) over a REAL loaded song, proving what the
// song-less edit_substrate unit driver cannot: that a loaded-song edit resolves through a live DOM address
// (addressFor -> ParamAddress, resolveParam == doc()) and that the REAL undo/redo path (ActionLogger::revert)
// restores state. Self-checking (no baseline): exit 0 = all pass, 1 = load error, 2 = usage/IO, 3 = check failed.
//
// Undo is feasible headless here (unlike edit_substrate's empty song): a loaded song has real clips, so getNewAction's
// clip snapshot allocates and the Action opens; revert only MOVES Actions between queues (no consequence free ->
// no audio-engine pump). recording=OFF so the pre-log opens the Action. Assertions compare currentValue + nodes,
// NOT base_value(0, *doc()) (undo does not restore the store scalar).

#include "app/hosts.h"
#include "board_layout.hpp"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "effects/reverb.h"
#include "host/chains/params.h"
#include "instruments/classic/cables.h"
#include "libdeluge/system.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/channel/instance_copy.h"
#include "model/channel/recording_changes.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/drum/drum.h"
#include "model/edits/add_note.h"
#include "model/edits/cable_model.h"
#include "model/edits/change_scale.h"
#include "model/edits/clear_clip.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/clip_edits.h"
#include "model/edits/clip_length.h"
#include "model/edits/delete_param_automation.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/edits/instance_edits.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/lane_capture.h"
#include "model/edits/midi_cc_model.h"
#include "model/edits/move_mod_knob_cc.h"
#include "model/edits/multiply_clip.h"
#include "model/edits/note_address_for.h"
#include "model/edits/nudge_note.h"
#include "model/edits/param_address_for.h"
#include "model/edits/paste_note_row.h"
#include "model/edits/record_expression_value.h"
#include "model/edits/record_note.h"
#include "model/edits/remove_note.h"
#include "model/edits/repeat_note_edit.h"
#include "model/edits/resize_audio_clip.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/set_clip_colour.h"
#include "model/edits/set_euclidean_events.h"
#include "model/edits/set_note_row_length.h"
#include "model/edits/set_param_value.h"
#include "model/edits/set_patch_cable.h"
#include "model/edits/set_song_settings.h"
#include "model/edits/setting_edit.h"
#include "model/edits/shift_clip.h"
#include "model/edits/shift_note_row.h"
#include "model/edits/square.h"
#include "model/edits/take_facts.h"
#include "model/edits/track_edits.h"
#include "model/edits/write_recorder.h"
#include "model/fx/chain_params.h"
#include "model/fx/effects_owner.h"
#include "model/fx/song_stutter.h"
#include "model/fx/stutter_gesture.h"
#include "model/instrument/kit.h"
#include "model/instrument/live_note.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_projection.h"
#include "model/project_bridge/param_reads.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/param_tree.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/project_bridge/song_serialization.h"
#include "model/sample/sample.h"
#include "model/session/output_swaps.h"
#include "model/session/session_model.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "model/topology/instance_list.h"
#include "model/topology/topology_snapshot.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/copied_param_automation.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/automation/record_events.h"
#include "modulation/automation/working_copies.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param.h"
#include "modulation/params/param_behaviour.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "playback/recording_pass.h"
#include "plugin/types/param.h"
#include "plugin/types/param_kind.h"
#include "plugin/types/param_mapping.h"
#include "ports/arrangement_edits.h"
#include "ports/clip_edits.h"
#include "ports/clip_writes.h"
#include "ports/engine_host.h"
#include "ports/host_ports.h"
#include "ports/instrument_clip_view.h"
#include "ports/launch_actions.h"
#include "ports/note_clipboard.h"
#include "ports/note_edits.h"
#include "ports/note_row_edits.h"
#include "ports/note_writes.h"
#include "ports/session_root.h"
#include "ports/shell_guest_note_session.h"
#include "ports/song_clip_timeline.h"
#include "ports/view.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/address_index.h"
#include "processing/players/param_reads.h"
#include "processing/players/played_row.h"
#include "processing/players/played_set.h"
#include "processing/players/player_block.h"
#include "processing/players/player_commands.h"
#include "processing/players/playing_value.h"
#include "processing/players/reaction_counts.h"
#include "processing/players/sound_player.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/backed_params.h"
#include "project/clip_address.h"
#include "project/doc_audio_clip.h"
#include "project/edit_guard.h"
#include "project/fraction.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/iterance.h"
#include "project/lane_write_scope.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/setting_group.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "scenarios/drivers/tree_load.h"
#include "scenarios/guest_drive.h"
#include "serialization/tree.h"
#include "storage/audio/audio_file.h"
#include "storage/document_format.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"
#include "support/cable_invariant.h"
#include "support/cc_invariant.h"
#include "support/held_gestures.h"
#include "support/lane_stacks.h"
#include "support/root_view_is.h"
#include "ui/controls/knob_focus.h"
#include "ui/controls/knob_math.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/note_clipboard.h"
#include "ui/scenes/bind/ports/note_writes.h"
#include "ui/scenes/bind/target.h"
#include "ui/scenes/root_kinds.h"
#include "ui/scenes/services/note_turns.h"
#include "ui/scenes/timeline/timeline.h"
#include "util/notify.h"
#include "util/output_trace.h"
#include "util/render_model_writes.h"
#include "util/structural_edit_probe.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "board_layout.hpp"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "effects/state.h"
#include "model/action/step_owner.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/topology/render_instances.h"
#include "model/topology/revert_probe.h"
#include "model/topology/topology_publication.h"
#include "model/topology/track_table.h"
#include "modulation/action/action_type.h"
#include "playback/mode/arrangement.h"
#include "plugin/types/param.h"
#include "plugin/types/param_kind.h"
#include "plugin/types/param_mapping.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/edit_guard.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/note_address.h"
#include "project/owner_key.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/setting_group.h"
#include "project/topology/ids.h"
#include "project/while_recording.h"
#include "scenarios/drivers/driver.h"
#include "scenarios/slot_coherence.h"
#include "support/current_song.h"
#include "support/lane_values.h"
#include "ui/controls/facts.h"
#include "ui/controls/knob_focus.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/clip_writes.h"
#include "ui/scenes/bind/ports/launch_actions.h"
#include "ui/scenes/bind/ports/note_clipboard.h"
#include "ui/scenes/bind/ports/ports.h"

#include <variant>

import deluge.music.core;
import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;
import deluge.serialization.schema;
import deluge.serialization.value;
import deluge.note_devices.arp.params;
import deluge.ui.shell.gesture;
import deluge.ui.shell.profile;

/// @return @p output's arrangement instances in the current song, as every reader reads them.
[[nodiscard]] static deluge::model::InstanceList arranged(const Output& output) {
	return deluge::model::instances_of(*currentSong, output);
}

using deluge::project::Iterance;

/// Makes the grid layout's clips through the session model its pad presses reach: a copy into a free cell, and a press
/// on an empty cell of a track. Neither touches the history before them.
struct GridClipsProbe {
	/// A copy of @p source into a free cell of @p track's column, in @p section.
	static Clip* clone(Clip& source, Output* track, uint32_t section) {
		return deluge::model::session_model::grid_create_clip(section, track, &source, nullptr).value_or(nullptr);
	}
	/// A new clip on @p track, in @p section.
	static Clip* create(Output& track, uint32_t section) {
		return deluge::model::session_model::grid_create_clip_in_track(section, track).value_or(nullptr);
	}
};

namespace {

// A kept main saturation lane on a clip's own param set (project/main_keys.h), as a main-saved song leaves one.
void keepMainSaturationLane(Clip& clip) {
	auto params = deluge::serialization::Value::make_map();
	params.set("saturation", deluge::serialization::Value::make_text("0x10000000"));
	clip.docClip_->extras.keep(std::string{Clip::kClipParamsKey}, std::move(params));
}

// Whether the clip still holds a kept main saturation lane.
bool keepsMainSaturationLane(const Clip& clip) {
	return clip.docClip_->extras.holds(Clip::kClipParamsKey);
}

/// Collections found publishing stale lanes.
int32_t g_lanesStale = 0;

using deluge::scenarios::driver::Io;

/// Where this driver's prints go: what its process wrote to stdout and stderr.
Io io{};

namespace params = deluge::modulation::params;

namespace {

/// @brief Take the popup down between turns, as a pause would let it time out: the one popup slot the note and row
///        editors' popups are notices in (`deluge::base::notify::popup_up`).
void cancel_popups() {
	deluge::base::notify::notice_cancel_popup();
}

/// @brief The base of the lane @p stack stands for, over its owner's baseline.
int32_t base_of(const ModelStackWithAutoParam& stack) {
	return deluge::project::base_value(stack.paramCollection->baselineOf(stack.paramId), *stack.doc());
}

/// @brief Make @p value the base of the lane @p stack stands for, over its owner's baseline.
void set_base_of(const ModelStackWithAutoParam& stack, int32_t value) {
	deluge::project::set_base(*stack.doc(), stack.paramCollection->baselineOf(stack.paramId), value);
}

/// @brief The frame of the lane @p stack stands for: its owner's baseline.
deluge::project::LaneFrame frame_of(const ModelStackWithAutoParam& stack) {
	return stack.paramCollection->frameOf(stack.paramId);
}

int failures = 0;
void check(bool ok, const char* what) {
	if (!ok) {
		std::fprintf(io.err, "CHECK FAIL: %s\n", what);
		failures++;
	}
}

/// Fails when a listed clip's manager, or a drum row's, does not read its lanes from the model's tree.
void check_all_bound(const char* when) {
	for (Clip* clip : AllClips::everywhere(currentSong)) {
		if (clip->output == nullptr || !clip->output->id()) {
			continue;
		}
		if (clip->paramManager.summaries[0].paramCollection != nullptr
		    && !deluge::bridge::bound_to_tree(clip->paramManager)) {
			int kind = -1;
			for (ParamCollectionSummary& summary : clip->paramManager.summaries) {
				if (summary.paramCollection == nullptr) {
					break;
				}
				if (!summary.paramCollection->domStoreIsExternal()) {
					kind = static_cast<int>(summary.paramCollection->getParamKind());
					break;
				}
			}
			std::fprintf(io.err,
			             "BOUND FAIL after %s: a clip's manager is not bound to the tree (output %d, kind %d)\n", when,
			             static_cast<int>(clip->output->type), kind);
			failures++;
			return;
		}
		if (clip->type != ClipType::INSTRUMENT || clip->output->type != OutputType::KIT) {
			continue;
		}
		for (NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
			if (row.drum != nullptr && row.drum->id() && row.params().summaries[0].paramCollection != nullptr
			    && !deluge::bridge::bound_to_tree(row.params())) {
				std::fprintf(io.err, "BOUND FAIL after %s: a drum row's manager is not bound to the tree\n", when);
				failures++;
				return;
			}
		}
	}
}

/// Fails when the current song's topology records differ from its runtime lists.
void check_topology(const char* when) {
	if (currentSong == nullptr) {
		return;
	}
	check_all_bound(when);
	// The pass's batch handed over and taken, as the pass end and the next block would: the checks below read what the
	// render reads
	currentSong->live.rows.settle(*currentSong);
	if (const std::string what = deluge::harness::topology_incoherence(*currentSong); !what.empty()) {
		std::fprintf(io.err, "TOPOLOGY FAIL after %s: %s\n", when, what.c_str());
		failures++;
	}
	if (deluge::model::tracks_table_of(*currentSong) == nullptr) {
		std::fprintf(io.err, "TRACK-TABLE FAIL after %s: no track table is published for the song\n", when);
		failures++;
	}
	else if (!deluge::model::track_table_agrees(*currentSong)) {
		std::fprintf(io.err, "TRACK-TABLE FAIL after %s: the published track table is not the records\n", when);
		failures++;
	}
	const deluge::model::TopologySnapshot* published = deluge::model::published_topology();
	const std::optional<deluge::model::TopologySnapshot> records = deluge::model::build_topology_snapshot(*currentSong);
	if (published == nullptr || !records || !(*published == *records)) {
		std::fprintf(io.err, "SNAPSHOT FAIL after %s: the published snapshot is not the records'\n", when);
		failures++;
	}
	// Equivalence: the incremental publication equals a rebuild from the runtime
	deluge::project::Topology scratch_ids = currentSong->project.topology;
	const std::optional<deluge::model::TopologySnapshot> rebuilt =
	    deluge::model::build_topology_snapshot(deluge::bridge::read_topology(*currentSong, scratch_ids),
		                                       deluge::bridge::read_clip_places(*currentSong), *currentSong);
	if (published == nullptr || !rebuilt || !(*published == *rebuilt)) {
		std::fprintf(io.err, "EQUIVALENCE FAIL after %s: the published snapshot is not one rebuilt from scratch\n",
		             when);
		failures++;
	}
}

/// An Edit applied as the gesture applies it, then the topology checked.
Error apply_checked(deluge::edits::Context& ctx, deluge::edits::Edit& edit) {
	const Error error = deluge::edits::apply(ctx, edit);
	check_topology("an apply");
	return error;
}

/// A ReversibleEdit applied as the gesture applies it, in the step @p opening opens or joins, then the topology
/// checked.
Error apply_checked(deluge::edits::Context& ctx, deluge::edits::ReversibleEdit& edit,
                    deluge::edits::StepOpening opening) {
	const Error error = deluge::edits::apply(ctx, edit, opening);
	check_topology("an apply");
	return error;
}

/// A ReversibleEdit applied into @p step, as a gesture holding its step applies it, then the topology checked.
Error apply_checked(deluge::edits::Context& ctx, deluge::edits::ReversibleEdit& edit, Action* step) {
	const Error error = deluge::edits::apply(ctx, edit, step);
	check_topology("an apply");
	return error;
}

/// The step a note gesture opens: NOTE_EDIT, joining.
constexpr deluge::edits::StepOpening kNoteStep{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::ALLOWED};

/// The step a nudge opens: NOTE_NUDGE, joining.
constexpr deluge::edits::StepOpening kNudgeStep{.type = ActionType::NOTE_NUDGE, .addition = ActionAddition::ALLOWED};

/// @p stack's row's address (an unaddressed row gives a null address, which every Edit refuses).
deluge::project::NoteRowAddress address_or_none(ModelStackWithNoteRow& stack) {
	return deluge::edits::noteRowAddressFor(stack).value_or(deluge::project::NoteRowAddress{});
}

/// Whether the newest step holds only Edits' inverses and param records: no note snapshot of the engine's own.
bool newest_step_by_edits() {
	const Action* step = actionLogger.firstAction[BEFORE];
	if (step == nullptr) {
		return false;
	}
	for (const Consequence* c = step->firstConsequence; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			return false;
		}
	}
	return true;
}

/// As newest_step_by_edits(), allowing an audio clip's own sample record (untyped), which a clear of its sample keeps.
bool newest_step_by_edits_or_audio() {
	const Action* step = actionLogger.firstAction[BEFORE];
	if (step == nullptr) {
		return false;
	}
	for (const Consequence* c = step->firstConsequence; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT && c->type != 0) {
			return false;
		}
	}
	return true;
}

/// An undo or redo, then the topology checked.
/// The undo probes' counts before the next revert: each revert must leave them where they were.
int32_t g_publishes_mid_revert = 0;
int32_t g_stale_at_reversion_done = 0;

/// An undo or redo, then the topology checked, and that the undo published once its walk was whole and before the
/// playback mode re-read the song.
void revert_checked(TimeType time, bool update_visually, bool do_navigation) {
	actionLogger.revert(time, update_visually, do_navigation);
	const char* const what = time == BEFORE ? "an undo" : "a redo";
	check_topology(what);
	namespace probe = deluge::model::revert_probe;
	if (probe::publishes_mid_revert() != g_publishes_mid_revert) {
		std::fprintf(io.err, "REVERT FAIL after %s: it published part-way through its walk\n", what);
		failures++;
	}
	if (probe::stale_at_reversion_done() != g_stale_at_reversion_done) {
		std::fprintf(io.err, "REVERT FAIL after %s: its topology was stale when the playback mode re-read the song\n",
		             what);
		failures++;
	}
	g_publishes_mid_revert = probe::publishes_mid_revert();
	g_stale_at_reversion_done = probe::stale_at_reversion_done();
}

// Same native load as param_record_diff. `xml` must be writable and outlive all uses.
Song* load_song(char* xml, size_t xmlLen, deluge::storage::DocumentFormat format, Error* loadErr) {
	void* mem = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* song = new (mem) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);

	// Load via the record-first Value tree: parse the whole XML to a Value, then
	// replay it to readFromFile through ValueTreeDeserializer -- bit-identical to the streaming load.
	std::optional<deluge::serialization::Value> tree =
	    parseDocument(std::string_view(reinterpret_cast<const char*>(xml), static_cast<size_t>(xmlLen)), format);
	Error e = Error::FILE_CORRUPTED;
	if (tree) {
		deluge::storage::ValueTreeDeserializer adapter(*tree, sourceFormatOf(format));
		e = openTreeFile(adapter, "song", format);
		if (e == Error::NONE) {
			e = deluge::bridge::loadSong(*song, adapter);
		}
	}
	*loadErr = e;
	if (e != Error::NONE) {
		return nullptr;
	}
	deluge::test::make_current(song);
	deluge::bridge::mark_topology_dirty(); // as the app's song change does: the next publish point publishes it
	song->setCurrentClip(nullptr);
	return song;
}

// A comparable snapshot of one param lane: the played value, the base (what a save writes) and a copy of the nodes.
struct Snapshot {
	int32_t currentValue;
	int32_t base;
	std::vector<deluge::project::ParamNode> nodes;
};
Snapshot snapshotOf(ModelStackWithAutoParam* msap) {
	Snapshot s;
	s.currentValue = deluge::players::shownValue(*msap);
	s.base = base_of(*msap);
	s.nodes = deluge::test::resolved_nodes(*msap->doc());
	return s;
}
bool equalSnapshot(const Snapshot& a, const Snapshot& b) {
	if (a.currentValue != b.currentValue || a.base != b.base || a.nodes.size() != b.nodes.size()) {
		return false;
	}
	for (size_t i = 0; i < a.nodes.size(); i++) {
		if (a.nodes[i].pos != b.nodes[i].pos || a.nodes[i].value != b.nodes[i].value
		    || a.nodes[i].interpolated != b.nodes[i].interpolated) {
			return false;
		}
	}
	return true;
}

// The render reads a lane through its collection, never by address: wherever an owner's address resolves, the
// collection's lane for the param is the one the address names. Every clip's unpatched and patched params, and the
// song's.
void laneAgreementTarget(Song* song) {
	int32_t checked = 0;
	int32_t mismatches = 0;
	const auto agree = [&](ModelStackWithAutoParam* lane) {
		if (lane == nullptr || lane->autoParam == nullptr) {
			return;
		}
		const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
		if (!address) {
			return;
		}
		deluge::project::DocAutoParam* resolved = song->project.resolve_param(*address, deluge::edits::recorder());
		if (resolved == nullptr) {
			return;
		}
		checked++;
		if (lane->paramCollection->findDocParamForKey(lane->paramId) != resolved) {
			mismatches++;
		}
	};
	const auto walk = [&](ModelStackWithThreeMainThings* owner, ParamManager& manager) {
		// The sets a manager holds: getUnpatchedParamSet and getPatchedParamSet freeze on a missing one.
		if (manager.summaries[0].paramCollection != nullptr) {
			for (int32_t p = 0; p < params::kMaxNumUnpatchedParams; p++) {
				agree(owner->getUnpatchedAutoParamFromId(p));
			}
		}
		if (manager.summaries[1].paramCollection != nullptr) {
			for (int32_t p = 0; p < params::kNumParams; p++) {
				agree(owner->getPatchedAutoParamFromId(p));
			}
		}
	};
	{
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
		ModelStackWithThreeMainThings* owner = song->setupModelStackWithSongAsTimelineCounter(memory);
		walk(owner, song->paramManager);
	}
	for (Clip* clip : AllClips::everywhere(song)) {
		// A MIDI or CV clip's manager holds a MIDIParamCollection, not param sets.
		if (clip->output == nullptr || !clip->paramManager.containsAnyMainParamCollections()
		    || (clip->output->type != OutputType::SYNTH && clip->output->type != OutputType::KIT
		        && clip->output->type != OutputType::AUDIO)) {
			continue;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
		ModelStackWithThreeMainThings* owner = setupModelStackWithThreeMainThingsButNoNoteRow(
		    memory, song, deluge::model::owner_of(*clip->output), clip, &clip->paramManager);
		walk(owner, clip->paramManager);
	}
	// The render's direct reads never create a set's store: an unbound set reads the unheld lane and stays unbound; a
	// bound one reads its store's lane.
	{
		ParamManagerForTimeline fresh;
		if (fresh.setupWithPatching() == Error::NONE) {
			PatchedParamSet* set = fresh.getPatchedParamSet();
			check(set->findDocParamForKey(0) == nullptr, "a fresh set starts unbound");
			const deluge::project::LaneView unbound = set->playedLane(0);
			check(unbound.empty() && unbound.base == 0, "an unbound set's lane plays as an unautomated one");
			check(set->findDocParamForKey(0) == nullptr, "reading an unbound set creates no store");

			// The render's lookup of an unbound set's lane misses: it gets the unheld lane, writes nothing to it,
			// and a write something else made there is found, counted and undone at the next miss.
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
			ModelStackWithThreeMainThings* owner = song->setupModelStackWithSongAsTimelineCounter(memory);
			owner->paramManager = &fresh;
			ModelStackWithAutoParam* lane = owner->getPatchedAutoParamFromId(0);
			if (lane != nullptr && lane->autoParam != nullptr) {
				deluge::memory::RenderBlock block;
				const uint32_t faults = deluge::modulation::renderModelReads;
				deluge::project::DocAutoParam* missed = lane->doc();
				check(deluge::modulation::renderModelReads == faults + 1, "the render's miss is a counted fault");
				check(missed != nullptr && isUnheldLane(*missed), "the render's miss reads the unheld lane");
				check(set->findDocParamForKey(0) == nullptr, "the render's miss creates no store");
#if ALPHA_OR_BETA_VERSION
				const uint32_t before = deluge::modulation::unheldLaneWrites;
				deluge::project::set_base(*missed, 0, 5);
				missed = lane->doc();
				check(deluge::modulation::unheldLaneWrites == before + 1, "a write to the unheld lane is counted");
				check(base_value(0, *missed) == 0, "a write to the unheld lane is undone");
				deluge::modulation::unheldLaneWrites = before;
#endif
				deluge::modulation::renderModelReads = faults; // this leg's own faults
			}
			else {
				check(false, "the fresh set's lane is reachable");
			}
			(void)set->docForParam(0)->write_nodes().insertSorted(0);
			check(set->playedLane(0).size() == 1, "a bound set's lane plays its store's");
		}
	}
	std::fprintf(io.out, "LH-AGREE checked=%d mismatches=%d\n", static_cast<int>(checked),
	             static_cast<int>(mismatches));
	check(mismatches == 0, "the collection's lane is the one its address resolves to");
}

namespace {
/// Which owner a lane walked by forEachLaneStack belongs to.
enum class LaneCategory : uint8_t { Song, Clip, Row, Cc, Expression, Cable, Clipless, Count };

/// Every lane the song holds, as an engine stack built in a buffer of the walk's: the song's lanes, every clip's
/// unpatched and patched lanes and its sounds' cables, every row's (a kit row's sound drum's, a melodic row's MPE),
/// every MIDI clip's CCs, every expression set's lanes and every owner's clipless lanes. Lanes the song does not hold
/// (a CC never made) are skipped. @p visit gets each lane's stack and its category.
template <typename Visit>
void forEachLaneStack(Song* song, Visit&& visit) {
	const auto agree = [&](ModelStackWithAutoParam* stack, LaneCategory category) {
		if (stack != nullptr && stack->autoParam != nullptr) {
			visit(stack, category);
		}
	};
	const auto walk = [&](ModelStackWithThreeMainThings* owner, ParamManager& manager, LaneCategory category) {
		if (!manager.containsAnyMainParamCollections()) {
			// Only an expression set (a melodic row's MPE lanes)
			if (manager.getExpressionParamSet() != nullptr) {
				for (int32_t e = 0; e < kNumExpressionDimensions; e++) {
					agree(owner->getExpressionAutoParamFromID(e), LaneCategory::Expression);
				}
			}
			return;
		}
		const auto holds = [&](int32_t slot, params::Kind kind) {
			ParamCollection* collection = manager.summaries[slot].paramCollection;
			return collection != nullptr && collection->getParamKind() == kind;
		};
		if (holds(0, params::Kind::UnpatchedSound) || holds(0, params::Kind::UnpatchedGlobal)) {
			for (int32_t p = 0; p < params::kMaxNumUnpatchedParams; p++) {
				agree(owner->getUnpatchedAutoParamFromId(p), category);
			}
		}
		if (holds(1, params::Kind::Patched)) {
			for (int32_t p = 0; p < params::kNumParams; p++) {
				agree(owner->getPatchedAutoParamFromId(p), category);
			}
			if (PatchCableSet* cables = manager.getPatchCableSetAllowJibberish();
			    cables != nullptr && manager.getPatchCableSetSummary()->paramCollection != nullptr) {
				for (int32_t c = 0; c < cables->numPatchCables; c++) {
					const PatchCable& cable = cables->patchCables[c];
					agree(cables->getAutoParamFromId(
					          owner->addParamCollectionAndId(cables, manager.getPatchCableSetSummary(),
							                                 PatchCableSet::getParamId(cable.destination, cable.from)),
					          false),
					      LaneCategory::Cable);
				}
			}
		}
		if (manager.getExpressionParamSet() != nullptr) {
			for (int32_t e = 0; e < kNumExpressionDimensions; e++) {
				agree(owner->getExpressionAutoParamFromID(e), LaneCategory::Expression);
			}
		}
		if (holds(0, params::Kind::Midi)) {
			MIDIParamCollection* ccs = manager.getMIDIParamCollection();
			for (int32_t cc = 0; cc < kNumRealCCNumbers; cc++) {
				agree(ccs->getAutoParamFromId(
				          owner->addParamCollectionAndId(ccs, manager.getMIDIParamCollectionSummary(), cc), false),
				      LaneCategory::Cc);
			}
		}
	};
	{
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
		walk(song->setupModelStackWithSongAsTimelineCounter(memory), song->paramManager, LaneCategory::Song);
	}
	for (Clip* clip : AllClips::everywhere(song)) {
		if (clip->output == nullptr || !clip->paramManager.containsAnyMainParamCollections()) {
			continue;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
		walk(setupModelStackWithThreeMainThingsButNoNoteRow(memory, song, deluge::model::owner_of(*clip->output), clip,
		                                                    &clip->paramManager),
		     clip->paramManager, LaneCategory::Clip);
		if (clip->type != ClipType::INSTRUMENT) {
			continue;
		}
		auto* ic = static_cast<InstrumentClip*>(clip);
		for (int32_t i = 0; i < std::ssize(ic->noteRows); i++) {
			NoteRow& row = ic->noteRows[i];
			// A melodic row holds an expression set alone (its MPE lanes); a kit row's sound drum, its main sets.
			if (!row.params().containsAnyParamCollectionsIncludingExpression()) {
				continue;
			}
			const deluge::model::LaneOwner owner =
			    row.drum != nullptr ? deluge::model::owner_of(*row.drum) : deluge::model::owner_of(*clip->output);
			alignas(ModelStackWithAutoParam) char rowMemory[MODEL_STACK_MAX_SIZE]{};
			walk(setupModelStackWithTimelineCounter(rowMemory, song, clip)
			         ->addNoteRow(ic->getNoteRowId(&row, i), &row) // a kit row's index, a melodic row's pitch
			         ->addOtherTwoThings(owner, &row.params()),
			     row.params(), LaneCategory::Row);
		}
	}
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (ParamManagerForTimeline* clipless = output->clipless_params();
		    clipless != nullptr && clipless->containsAnyMainParamCollections()) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
			walk(setupModelStackWithThreeMainThingsButNoNoteRow(memory, song, deluge::model::owner_of(*output), nullptr,
			                                                    clipless),
			     *clipless, LaneCategory::Clipless);
		}
	}
}
} // namespace

// laneAddressWithoutStack: a lane's address and store come from its LaneTarget's own fields, with no ModelStack built
// (bridge::targetStackBuilds stays put across address_of and doc_of): the address is the one the stack walk gives, for
// every lane forEachLaneStack walks (P5-4a2c3b1).
void laneAddressWithoutStackTarget(Song* song) {
	std::fprintf(io.out, "# target lane-address-without-stack\n");
	std::array<int32_t, static_cast<size_t>(LaneCategory::Count)> counts{};
	int32_t mismatches = 0;
	int32_t builds = 0;
	forEachLaneStack(song, [&](ModelStackWithAutoParam* stack, LaneCategory category) {
		const std::optional<deluge::project::ParamAddress> walked = deluge::edits::addressFor(*stack);
		const deluge::bridge::LaneTarget lane = deluge::bridge::target_of(*stack, std::nullopt);
		const uint32_t before = deluge::bridge::targetStackBuilds();
		const std::optional<deluge::project::ParamAddress> address = deluge::bridge::address_of(lane);
		const deluge::project::DocAutoParam* doc = deluge::bridge::doc_of(lane);
		builds += static_cast<int32_t>(deluge::bridge::targetStackBuilds() - before);
		mismatches += address != walked || doc == nullptr ? 1 : 0;
		counts[static_cast<size_t>(category)]++;
	});
	const auto count = [&](LaneCategory category) { return counts[static_cast<size_t>(category)]; };
	std::fprintf(io.out,
	             "LEG-RAN lane-address-without-stack song=%d clip=%d row=%d cc=%d expression=%d cable=%d clipless=%d "
	             "builds=%d mismatches=%d\n",
	             count(LaneCategory::Song), count(LaneCategory::Clip), count(LaneCategory::Row),
	             count(LaneCategory::Cc), count(LaneCategory::Expression), count(LaneCategory::Cable),
	             count(LaneCategory::Clipless), builds, mismatches);
	check(builds == 0, "lane-address-without-stack: a lane's address and store build no ModelStack");
	check(mismatches == 0, "lane-address-without-stack: a lane's address is the stack walk's");
}

// laneOpsMatchMembers: each AutoParam operation left as a member gives, as a free function over the lane
// (deluge::automation, lane_ops.h), what the member gives through the lane's engine stack. Every lane: its loop
// length. The first lanes with two nodes or more also run the trim as the member and as the free function from the
// same nodes, and the nodes they leave must be equal; the lane is put back after each (P5-4a2c3b1).
void laneOpsMatchMembersTarget(Song* song) {
	namespace automation = deluge::automation;
	std::fprintf(io.out, "# target lane-ops-match-members\n");
	int32_t lanes = 0;
	int32_t edited = 0;
	int32_t mismatches = 0;
	const auto differ = [&](bool same, const char* what) {
		if (!same) {
			mismatches++;
			std::fprintf(io.err, "lane-ops-match-members: %s\n", what);
		}
	};
	forEachLaneStack(song, [&](ModelStackWithAutoParam* stack, LaneCategory) {
		const deluge::bridge::LaneTarget lane = deluge::bridge::target_of(*stack, std::nullopt);
		AutoParam& param = *stack->autoParam;
		if (lane.timeline == nullptr) {
			differ(automation::loop_length_of(lane) == 0, "loop length without a timeline");
			return; // a clipless lane: no loop to read it over
		}
		const auto length = static_cast<uint32_t>(automation::loop_length_of(lane));
		differ(static_cast<int32_t>(length) == stack->getLoopLength(), "loop length");
		lanes++;
		if (length == 0 || stack->doc()->nodes().empty()) {
			return;
		}
		if (edited >= 6 || stack->doc()->nodes().size() < 2 || playbackHandler.isEitherClockActive()) {
			return;
		}
		edited++;
		deluge::project::DocAutoParam& doc = *stack->doc();
		const deluge::project::DocAutoParam kept = doc;
		const auto restore = [&] {
			deluge::project::DocAutoParam& now = *stack->doc();
			now.clip_offset = kept.clip_offset; // the lane as it was: its offsets and nodes
			now.write_nodes() = kept.nodes();
			deluge::modulation::markLanesChanged(*stack->paramCollection);
		};
		// Each edit as the member, its nodes taken, the lane put back, then as the free function
		const auto both = [&](const char* what, auto&& member, auto&& free) {
			member();
			const std::vector<deluge::project::ParamNode> byMember = deluge::test::resolved_nodes(*stack->doc());
			const int32_t baseByMember = base_of(*stack);
			restore();
			free();
			differ(deluge::test::resolved_nodes(*stack->doc()) == byMember && base_of(*stack) == baseByMember, what);
			restore();
		};
		both(
		    "trim", [&] { param.trimToLength(length / 2, stack); },
		    [&] { automation::trim_to_length(lane, length / 2, length); });
	});
	std::fprintf(io.out, "LEG-RAN lane-ops-match-members lanes=%d edited=%d mismatches=%d\n", lanes, edited,
	             mismatches);
	check(mismatches == 0, "lane-ops-match-members: the free function is the member");
}

// laneOpsWithoutAddress: a sound being set up (its own set, in no song's tree, with no address yet) takes a value set
// through its LaneTarget alone: the set holds it, and the AddressIndex is never asked (P5-4a2c3b1, Review Focus 1).
void laneOpsWithoutAddressTarget(Song* song) {
	std::fprintf(io.out, "# target lane-ops-without-address\n");
	ParamManagerForTimeline setUp;
	if (setUp.setupWithPatching() != Error::NONE) {
		check(false, "lane-ops-without-address: a sound's sets are made");
		return;
	}
	Sound::initParams(&setUp);
	UnpatchedParamSet& unpatched = *setUp.getUnpatchedParamSet();
	constexpr int32_t kId = params::UNPATCHED_STUTTER_RATE;
	const deluge::bridge::LaneTarget lane{
	    .song = song,
	    .collection = &unpatched,
	    .summary = setUp.getUnpatchedParamSetSummary(),
	    .kind = params::Kind::UnpatchedSound,
	    .param_id = kId,
	    .auto_param = &unpatched.params[kId],
	};
	const uint32_t lookups = deluge::players::addressIndexLookups;
	const int32_t value = deluge::players::shownValue(unpatched, kId) ^ 0x10000000;
	deluge::automation::set_current_value_no_reversion(lane, value);
	std::fprintf(io.out, "LEG-RAN lane-ops-without-address\n");
	check(unpatched.findDocParamForKey(kId) != nullptr
	          && base_value(unpatched.baselineOf(kId), *unpatched.findDocParamForKey(kId)) == value,
	      "lane-ops-without-address: the set holds the value");
	check(deluge::players::addressIndexLookups == lookups, "lane-ops-without-address: no address is looked up");
	// A knob turned there: the user's write, unlogged as a sound being set up has no undo
	const int32_t turned = value ^ 0x01000000;
	deluge::automation::set_current_value_from_user(lane, turned, deluge::project::WhileRecording::Record,
	                                                /*shouldLogAction=*/false);
	std::fprintf(io.out, "LEG-RAN lane-ops-without-address-turn\n");
	check(unpatched.findDocParamForKey(kId) != nullptr
	          && base_value(unpatched.baselineOf(kId), *unpatched.findDocParamForKey(kId)) == turned,
	      "lane-ops-without-address: a knob turn lands on the set");
	check(deluge::players::addressIndexLookups == lookups, "lane-ops-without-address: a knob turn looks up no address");
}

namespace {
/// The lane of patched param @p p of @p row's sound drum in @p clip, built in @p memory; null for a row with no sound
/// drum or no such lane.
ModelStackWithAutoParam* drumLane(Song& song, InstrumentClip& clip, int32_t index, int32_t p, void* memory) {
	NoteRow& row = clip.noteRows[index];
	if (row.drum == nullptr || row.drum->type != DrumType::SOUND || !row.params().containsAnyMainParamCollections()) {
		return nullptr;
	}
	ModelStackWithAutoParam* lane = setupModelStackWithTimelineCounter(memory, &song, &clip)
	                                    ->addNoteRow(index, &row)
	                                    ->addOtherTwoThings(deluge::model::owner_of(*row.drum), &row.params())
	                                    ->getPatchedAutoParamFromId(p);
	return lane != nullptr && lane->autoParam != nullptr ? lane : nullptr;
}

/// The active clip of the song's first kit with at least @p rows sound-drum rows, or null.
InstrumentClip* kitClipWithDrumRows(Song& song, int32_t rows) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::KIT || output->getActiveClip() == nullptr) {
			continue;
		}
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		const auto sounding = std::ranges::count_if(clip->noteRows, [](const NoteRow& row) {
			return row.drum != nullptr && row.drum->type == DrumType::SOUND && row.row_id();
		});
		if (sounding >= rows) {
			return clip;
		}
	}
	return nullptr;
}
} // namespace

// The interaction hooks answer by address as by collection: for the song's lanes, every synth, kit and audio clip's
// and every kit row's sound drum's, the address index finds the lane's collection, shownValue by address is the
// collection's, and a value posted by address plays in the lane's player.
void addressHooksAnswerTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target address-hooks-answer\n");
	int32_t checked = 0;
	int32_t found = 0;
	int32_t shown = 0;
	int32_t heldChecked = 0;
	int32_t ccChecked = 0;
	const auto agree = [&](ModelStackWithAutoParam* lane) {
		if (lane == nullptr || lane->autoParam == nullptr) {
			return;
		}
		const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
		if (!address || !deluge::bridge::lane_at(*song, *address)) {
			return; // no lane by address (a clipless set, an unaddressed owner)
		}
		checked++;
		found += players::AddressIndex::instance().find(*song, *address) == lane->paramCollection ? 1 : 0;
		shown += players::shownValue(*song, *address) == players::shownValue(*lane) ? 1 : 0;
	};
	const auto walk = [&](ModelStackWithThreeMainThings* owner, ParamManager& manager) {
		if (manager.summaries[0].paramCollection != nullptr) {
			for (int32_t p = 0; p < params::kMaxNumUnpatchedParams; p++) {
				agree(owner->getUnpatchedAutoParamFromId(p));
			}
		}
		if (manager.summaries[1].paramCollection != nullptr) {
			for (int32_t p = 0; p < params::kNumParams; p++) {
				agree(owner->getPatchedAutoParamFromId(p));
			}
		}
	};
	{
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
		walk(song->setupModelStackWithSongAsTimelineCounter(memory), song->paramManager);
	}
	for (Clip* clip : AllClips::everywhere(song)) {
		if (clip->output == nullptr || !clip->paramManager.containsAnyMainParamCollections()
		    || (clip->output->type != OutputType::SYNTH && clip->output->type != OutputType::KIT
		        && clip->output->type != OutputType::AUDIO)) {
			continue;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
		walk(setupModelStackWithThreeMainThingsButNoNoteRow(memory, song, deluge::model::owner_of(*clip->output), clip,
		                                                    &clip->paramManager),
		     clip->paramManager);
		if (clip->output->type == OutputType::KIT) {
			auto* kitClip = static_cast<InstrumentClip*>(clip);
			for (int32_t i = 0; i < std::ssize(kitClip->noteRows); i++) {
				for (int32_t p = 0; p < params::kNumParams; p++) {
					alignas(ModelStackWithAutoParam) char laneMemory[MODEL_STACK_MAX_SIZE]{};
					agree(drumLane(*song, *kitClip, i, p, laneMemory));
				}
			}
		}
	}
	// Each sound instrument's clipless set, which only the write path's resolution finds (lane_at finds no owner with
	// no clip)
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH) {
			continue;
		}
		ParamManager* held = deluge::bridge::held_params_exact(*output, nullptr);
		if (held == nullptr || !held->containsAnyMainParamCollections()) {
			continue;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
		ModelStackWithThreeMainThings* owner = setupModelStackWithThreeMainThingsButNoNoteRow(
		    memory, song, deluge::model::owner_of(*output), nullptr, held);
		for (int32_t p = 0; p < params::kNumParams; p++) {
			ModelStackWithAutoParam* lane = owner->getPatchedAutoParamFromId(p);
			if (lane == nullptr || lane->autoParam == nullptr) {
				continue;
			}
			const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
			if (!address || address->clip_id) {
				continue;
			}
			checked++;
			heldChecked++;
			found += players::AddressIndex::instance().find(*song, *address) == lane->paramCollection ? 1 : 0;
			shown += players::shownValue(*song, *address) == players::shownValue(*lane) ? 1 : 0;
		}
	}
	// Each MIDI clip's CC lanes (the clip owns them), by address against lane_at's
	for (Clip* clip : AllClips::everywhere(song)) {
		if (clip->output == nullptr || clip->output->type != OutputType::MIDI_OUT
		    || clip->type != ClipType::INSTRUMENT) {
			continue;
		}
		for (uint32_t cc = 0; cc < 120; cc++) {
			const deluge::project::ParamAddress address{deluge::project::OwnerId::clip(clip->id()),
			                                            deluge::project::ParamSpace::MIDI_CC,
			                                            deluge::plugin::ParamId{cc}};
			const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_at(*song, address);
			if (!lane || lane->collection == nullptr) {
				continue;
			}
			checked++;
			ccChecked++;
			found += players::AddressIndex::instance().find(*song, address) == lane->collection ? 1 : 0;
			shown +=
			    players::shownValue(*song, address) == players::shownValue(*lane->collection, lane->param_id) ? 1 : 0;
		}
	}
	std::fprintf(io.out, "ADDRESS-HOOKS checked=%d found=%d shown=%d held=%d cc=%d\n", static_cast<int>(checked),
	             static_cast<int>(found), static_cast<int>(shown), static_cast<int>(heldChecked),
	             static_cast<int>(ccChecked));
	check(found == checked, "address-hooks: the index finds each lane's collection by its address");
	check(shown == checked, "address-hooks: shownValue by address is the collection's");

	// A value posted by address plays in the song's player, and shows by address
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithAutoParam* volume =
	    song->setupModelStackWithSongAsTimelineCounter(memory)->getUnpatchedAutoParamFromId(
	        deluge::modulation::params::UNPATCHED_VOLUME);
	const std::optional<deluge::project::ParamAddress> address =
	    volume != nullptr && volume->autoParam != nullptr ? deluge::edits::addressFor(*volume) : std::nullopt;
	if (!address) {
		return;
	}
	// A lane changed in the model with no mark is published once its owner is marked by its key: the song's engine
	// sets
	{
		deluge::modulation::publishDirtyLanes(true);
		const int32_t staleBefore = deluge::modulation::checkPublished(*song);
		deluge::project::DocAutoParam& lane = *volume->doc();
		const int32_t base = base_value(0, lane);
		deluge::project::set_base(lane, 0, base ^ 0x00400000);
		check(deluge::modulation::checkPublished(*song) == staleBefore + 1,
		      "address-hooks: an unmarked model change is not published");
		deluge::modulation::markLanesChanged(*song, deluge::project::OwnerKey::of(*address),
		                                     deluge::project::ParamSpace::ENGINE);
		deluge::modulation::publishDirtyLanes(true);
		check(deluge::modulation::checkPublished(*song) == staleBefore,
		      "address-hooks: marked by its owner's key, the change is published");
		deluge::project::set_base(lane, 0, base);
		deluge::modulation::markLanesChanged(*song, deluge::project::OwnerKey::of(*address),
		                                     deluge::project::ParamSpace::ENGINE);
		deluge::modulation::publishDirtyLanes(true);
	}
	{
		AudioExcludedSection section;
		players::playBlock(*song);
	}
	if (!players::playingValue(*song, *address)) {
		return; // no player plays the song's params
	}
	const int32_t before = players::shownValue(*song, *address);
	const int32_t posted = before ^ 0x01000000;
	players::postPlayed(*song, *address, players::PlayerCommand::Kind::TEMPORARY, posted);
	check(players::playingValue(*song, *address) == std::optional<int32_t>{posted},
	      "address-hooks: a value posted by address plays in the lane's player");
	check(players::shownValue(*song, *address) == posted, "address-hooks: and shows by address");
	players::postPlayed(*song, *address, players::PlayerCommand::Kind::TEMPORARY, before);
}

// The song's volume automated, played by the song's player, then its automation cleared: the clear reveals the clip
// value under the curve (#5425's layered editing), which the player then plays; an undo brings the automation back over
// it and a redo reveals it again.
void clearRevealsClipValueTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target clear-reveals-clip-value\n");
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithAutoParam* volume =
	    song->setupModelStackWithSongAsTimelineCounter(memory)->getUnpatchedAutoParamFromId(
	        deluge::modulation::params::UNPATCHED_VOLUME);
	const std::optional<deluge::project::ParamAddress> address =
	    volume != nullptr && volume->autoParam != nullptr ? deluge::edits::addressFor(*volume) : std::nullopt;
	if (!address) {
		return;
	}
	const auto play = [&] {
		deluge::modulation::publishDirtyLanes(true);
		AudioExcludedSection section;
		players::playBlock(*song);
	};
	actionLogger.deleteAllLogs();
	const int32_t played_early = players::shownValue(*song, *address) ^ 0x01000000; // over the loop's start
	const int32_t played_late = played_early ^ 0x02000000;                          // and over its end
	deluge::edits::Context ctx{*song, song->project};
	deluge::edits::SetParamValue early{*address, played_early, deluge::project::WhileRecording::Record, 0, 24};
	deluge::edits::SetParamValue late{*address, played_late, deluge::project::WhileRecording::Record, 48, 24};
	check(apply_checked(ctx, early) == Error::NONE && apply_checked(ctx, late) == Error::NONE,
	      "clear-reveals-clip-value: the song's volume is automated");
	play();
	volume->autoParam->setPlayPos(4, volume, false); // the player seeks into the first region
	const std::optional<int32_t> played = players::playingValue(*song, *address);
	if (!played) {
		actionLogger.deleteAllLogs();
		return; // no player plays the song's params
	}
	std::fprintf(io.out, "LEG-RAN clear-reveals-clip-value\n");
	const int32_t base = base_of(*volume);
	check(*played != base, "clear-reveals-clip-value: the player plays the automation, not the clip value");
	actionLogger.deleteAllLogs();

	check(deluge::edits::delete_param_automation(ctx, *address) == Error::NONE,
	      "clear-reveals-clip-value: the automation is cleared");
	play();
	const deluge::project::DocAutoParam& lane = *volume->doc();
	check(lane.nodes().empty() && base_of(*volume) == base,
	      "clear-reveals-clip-value: the model keeps the clip value it held under the curve");
	check(players::playingValue(*song, *address) == std::optional{base},
	      "clear-reveals-clip-value: the player plays the revealed clip value");

	revert_checked(BEFORE, /*updateVisually=*/false, /*doNavigation=*/false);
	play();
	check(!volume->doc()->nodes().empty() && base_of(*volume) == base,
	      "clear-reveals-clip-value: undone, the automation is back over the clip value");
	revert_checked(AFTER, /*updateVisually=*/false, /*doNavigation=*/false);
	play();
	check(volume->doc()->nodes().empty() && base_of(*volume) == base
	          && players::playingValue(*song, *address) == std::optional{base},
	      "clear-reveals-clip-value: redone, the clip value is revealed and played again");
	actionLogger.deleteAllLogs();
}

// A kit row moved, then edited by its address: the index finds the moved row's lane, and the edit plays on that
// row's drum. Undone, the row and the lane are back where they were.
void rowMoveKeepsAddressTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target row-move-keeps-address\n");
	InstrumentClip* clip = kitClipWithDrumRows(*song, 2);
	if (clip == nullptr) {
		return;
	}
	int32_t last = static_cast<int32_t>(std::ssize(clip->noteRows)) - 1;
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
	const int32_t p = deluge::bridge::patchedIndex(deluge::instruments::classic::params::kVolume);
	while (last > 0 && drumLane(*song, *clip, last, p, memory) == nullptr) {
		last--;
	}
	ModelStackWithAutoParam* lane = drumLane(*song, *clip, last, p, memory);
	if (lane == nullptr || last == 0 || !lane->laneView().empty()) {
		return;
	}
	const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
	if (!address) {
		return;
	}
	auto* drum = static_cast<SoundDrum*>(clip->noteRows[last].drum);
	ParamCollection* collection = lane->paramCollection;
	const deluge::project::NoteRowId row = *clip->noteRows[last].row_id();
	check(players::AddressIndex::instance().find(*song, *address) == collection,
	      "row-move: the index finds the row's lane before the move");
	deluge::edits::Context ctx{*song, song->project};
	deluge::edits::MoveNoteRow move{deluge::project::ClipId{clip->id()}, row, 0};
	if (deluge::edits::apply(ctx, move, nullptr) != Error::NONE) {
		return;
	}
	check(clip->noteRows[0].drum == drum, "row-move: the row is first");
	check(players::AddressIndex::instance().find(*song, *address) == clip->noteRows[0].params().getPatchedParamSet(),
	      "row-move: the index finds the moved row's lane by the same address");
	const int32_t original = players::shownValue(*song, *address);
	const int32_t value = original ^ 0x02000000;
	deluge::edits::SetParamValue edit{*address, value, deluge::project::WhileRecording::Record,
	                                  0,        0,     deluge::edits::SetParamValue::Resolve::WRITE};
	check(deluge::edits::apply(ctx, edit) == Error::NONE, "row-move: the edit by address applies");
	{
		AudioExcludedSection section;
		players::playBlock(*song);
	}
	if (drum->player().plays(clip->noteRows[0].params())) {
		check(drum->player().patched(p) == value, "row-move: the edit plays on the moved row's drum");
	}
	check(players::shownValue(*song, *address) == value, "row-move: the edit shows by address");
	deluge::edits::SetParamValue back{*address, original, deluge::project::WhileRecording::Record,
	                                  0,        0,        deluge::edits::SetParamValue::Resolve::WRITE};
	(void)deluge::edits::apply(ctx, back);
	deluge::edits::MoveNoteRow moveBack{deluge::project::ClipId{clip->id()}, row, last};
	check(deluge::edits::apply(ctx, moveBack, nullptr) == Error::NONE && clip->noteRows[last].drum == drum,
	      "row-move: moved back, the row is where it was");
	check(players::AddressIndex::instance().find(*song, *address) == clip->noteRows[last].params().getPatchedParamSet(),
	      "row-move: moved back, the index finds the row's lane there");
	actionLogger.deleteAllLogs();
}

// The song's automation mode switched on the render (a song swap into an arranger song at a launch event runs
// setupPlayback there): its reads and posts go by the song's own set, never through the index, which the render must
// not reach; and the index itself refuses the render, allocating nothing.
void songAutomationOnRenderTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target song-automation-on-render\n");
	const uint32_t lookups = players::addressIndexRenderLookups;
	const uint32_t modelReads = deluge::modulation::renderModelReads;
	const bool was = song->runtimeView.paramsInAutomationMode;
	{
		AudioExcludedSection section;
		const deluge::memory::RenderBlock render;
		song->setParamsInAutomationMode(!was);
		song->setParamsInAutomationMode(was);
	}
	check(players::addressIndexRenderLookups == lookups,
	      "song-automation-on-render: the song's automation mode reaches no index from the render");
	check(deluge::modulation::renderModelReads == modelReads,
	      "song-automation-on-render: the song's automation mode reads no lane in the model from the render");
	const deluge::project::ParamAddress volume = deluge::project::ParamAddress::of(
	    deluge::project::OwnerId::song(),
	    {deluge::project::ParamSpace::ENGINE,
		 deluge::bridge::paramIdOf(song->paramManager.getUnpatchedParamSet()->getParamKind(), 0)});
	players::AddressIndex::instance().mark_stale();
	const deluge::bridge::OwnerLane* onRender = nullptr;
	uint32_t allocations = 0;
	{
		AudioExcludedSection section;
		const deluge::memory::RenderBlock render;
		const uint32_t before = deluge::memory::audioTierAllocations();
		onRender = players::AddressIndex::instance().owner(*song, deluge::project::OwnerKey::of(volume));
		allocations = deluge::memory::audioTierAllocations() - before;
	}
	check(onRender == nullptr && allocations == 0,
	      "song-automation-on-render: the index answers nothing on the render and allocates nothing");
	players::addressIndexRenderLookups = lookups; // the refused lookup above was this leg's own
	check(players::AddressIndex::instance().owner(*song, deluge::project::OwnerKey::of(volume)) != nullptr,
	      "song-automation-on-render: off the render the index finds the song");
}

// A melodic clip transposed (each row's pitch changes in place, no row made or gone): a note row's old address no
// longer names it, and its new address does.
void transposeMovesRowKeyTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target transpose-moves-row-key\n");
	for (Clip* clip : AllClips::everywhere(song)) {
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr || clip->output->type != OutputType::SYNTH) {
			continue;
		}
		auto* melodic = static_cast<InstrumentClip*>(clip);
		if (melodic->noteRows.empty()) {
			continue;
		}
		NoteRow& row = melodic->noteRows[0];
		const int32_t y = row.y();
		const auto key = [&](int32_t note) {
			return deluge::project::OwnerKey{deluge::project::OwnerId::note_row(clip->id(), note), clip->id()};
		};
		const deluge::bridge::OwnerLane* before = players::AddressIndex::instance().owner(*song, key(y));
		if (before == nullptr || before->lane.note_row != &row) {
			continue;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
		{
			AudioExcludedSection section;
			melodic->transpose(1, setupModelStackWithTimelineCounter(memory, song, clip));
		}
		const deluge::bridge::OwnerLane* old = players::AddressIndex::instance().owner(*song, key(y));
		const deluge::bridge::OwnerLane* moved = players::AddressIndex::instance().owner(*song, key(y + 1));
		check(old == nullptr || old->lane.note_row != &row,
		      "transpose-moves-row-key: the old pitch no longer names the row");
		check(moved != nullptr && moved->lane.note_row == &row, "transpose-moves-row-key: the new pitch names the row");
		{
			AudioExcludedSection section;
			melodic->transpose(-1, setupModelStackWithTimelineCounter(memory, song, clip));
		}
		const deluge::bridge::OwnerLane* back = players::AddressIndex::instance().owner(*song, key(y));
		check(back != nullptr && back->lane.note_row == &row,
		      "transpose-moves-row-key: transposed back, the old pitch names it");
		return;
	}
}

// A MIDI or CV track's own params are its active clip's: another clip made active, its clipless key names the new
// clip's params.
void activeClipMovesTrackKeyTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target active-clip-moves-track-key\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if ((output->type != OutputType::MIDI_OUT && output->type != OutputType::CV) || !output->id()
		    || output->getActiveClip() == nullptr) {
			continue;
		}
		Clip* active = output->getActiveClip();
		Clip* other = nullptr;
		for (Clip* clip : AllClips::everywhere(song)) {
			if (clip->output == output && clip != active) {
				other = clip;
				break;
			}
		}
		if (other == nullptr) {
			continue;
		}
		const deluge::project::OwnerKey key{deluge::project::OwnerId::instrument(*output->id())};
		const deluge::bridge::OwnerLane* before = players::AddressIndex::instance().owner(*song, key);
		if (before == nullptr || before->lane.engine_manager != &active->paramManager) {
			continue;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
		{
			AudioExcludedSection section;
			(void)output->setActiveClip(setupModelStackWithTimelineCounter(memory, song, other));
		}
		const deluge::bridge::OwnerLane* after = players::AddressIndex::instance().owner(*song, key);
		check(after != nullptr && after->lane.engine_manager == &other->paramManager,
		      "active-clip-moves-track-key: the track's key names its new active clip's params");
		{
			AudioExcludedSection section;
			(void)output->setActiveClip(setupModelStackWithTimelineCounter(memory, song, active));
		}
		return;
	}
}

// A synth clip with no expression set gets one while its player plays it (a bend range set, a first pitch bend): the
// player reads the new set's bend ranges from the next block, keeping what it plays.
void expressionSetJoinsPlayerTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target expression-set-joins-player\n");
	for (Clip* clip : AllClips::everywhere(song)) {
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr || clip->output->type != OutputType::SYNTH
		    || clip->paramManager.getExpressionParamSet() != nullptr) {
			continue;
		}
		auto* sound = static_cast<SoundInstrument*>(clip->output);
		if (!sound->player().plays(clip->paramManager)) {
			continue;
		}
		const int32_t p = deluge::bridge::patchedIndex(deluge::instruments::classic::params::kVolume);
		const int32_t before = sound->player().patched(p);
		ExpressionParamSet* expression = nullptr;
		{
			AudioExcludedSection section;
			expression = clip->paramManager.getOrCreateExpressionParamSet();
		}
		if (expression == nullptr) {
			return;
		}
		expression->setBendRange(0, 23);
		{
			AudioExcludedSection section;
			players::playBlock(*song);
		}
		check(sound->player().expression() == expression,
		      "expression-set-joins-player: the player reads the expression set made after its bind");
		check(sound->player().bend_ranges()[0] == 23, "expression-set-joins-player: the player plays its bend range");
		check(sound->player().patched(p) == before, "expression-set-joins-player: the player keeps what it plays");
		return;
	}
}

// A kit row removed (its drum's lanes gone with it) and the removal undone: the address answers again, from the row
// that came back.
void hibernatedDrumComesBackTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target hibernated-drum-comes-back\n");
	InstrumentClip* clip = kitClipWithDrumRows(*song, 1);
	if (clip == nullptr) {
		return;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
	const int32_t p = deluge::bridge::patchedIndex(deluge::instruments::classic::params::kVolume);
	int32_t index = 0;
	while (index < std::ssize(clip->noteRows) && drumLane(*song, *clip, index, p, memory) == nullptr) {
		index++;
	}
	ModelStackWithAutoParam* lane =
	    index < std::ssize(clip->noteRows) ? drumLane(*song, *clip, index, p, memory) : nullptr;
	const std::optional<deluge::project::ParamAddress> address =
	    lane != nullptr ? deluge::edits::addressFor(*lane) : std::nullopt;
	if (!address) {
		return;
	}
	const int32_t value = players::shownValue(*lane);
	const deluge::project::NoteRowId row = *clip->noteRows[index].row_id();
	deluge::edits::Context ctx{*song, song->project};
	deluge::edits::RemoveNoteRow remove{deluge::project::ClipId{clip->id()}, row};
	constexpr deluge::edits::StepOpening kStep{.type = ActionType::MISC, .addition = ActionAddition::NOT_ALLOWED};
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	if (deluge::edits::apply(ctx, remove, kStep) != Error::NONE) {
		return;
	}
	check(players::AddressIndex::instance().find(*song, *address) == nullptr,
	      "hibernated-drum: with its row gone, the address finds no lane");
	revert_checked(BEFORE, false, false);
	ParamCollection* back = players::AddressIndex::instance().find(*song, *address);
	check(back != nullptr, "hibernated-drum: undone, the address finds the row's lane again");
	check(players::shownValue(*song, *address) == value, "hibernated-drum: undone, the address shows the lane's value");
	actionLogger.deleteAllLogs();
}

/// Every collection's published snapshot must still equal its model after an edit, an undo or a redo.
void checkLanesPublished(int line) {
	const int32_t stale = deluge::modulation::checkPublished(*currentSong);
	if (stale != 0) {
		std::fprintf(io.err, "line %d: %d collection(s) published lanes that differ from the model\n", line,
		             static_cast<int>(stale));
		g_lanesStale += stale;
	}
}

// Script apply(SetParamValue) -> undo -> redo over one resolved param lane, asserting the invariants.
void scriptEditUndoRedo(const char* label, Song* song, ModelStackWithAutoParam* msap) {
	std::fprintf(io.out, "# target %s\n", label);

	// (1) The edit resolves through a LIVE DOM address (not the engine fallback) — the coverage edit_substrate lacks.
	std::optional<deluge::project::ParamAddress> addr = deluge::edits::addressFor(*msap);
	check(addr.has_value(), "addressFor resolves a real ParamAddress");
	if (!addr) {
		return;
	}
	check(song->project.resolve_param(*addr, deluge::edits::recorder()) == msap->doc(),
	      "resolve_param(addr, deluge::edits::recorder()) == doc() (addressed path is live)");

	Snapshot pre = snapshotOf(msap);
	int32_t newValue = deluge::players::shownValue(*msap) + 12345678; // guaranteed != current

	// (2) Forward: the Edit funnels the mutation; its frame holds the lane as a pair.
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetParamValue edit{*addr, newValue, deluge::project::WhileRecording::Record,
	                                  0,     0,        deluge::edits::SetParamValue::Resolve::EXACT};
	check(apply_checked(ctx, edit) == Error::NONE, "apply succeeds");
	checkLanesPublished(__LINE__);
	Snapshot post = snapshotOf(msap);
	check(post.currentValue == newValue, "forward: value mutated");

	Action* a = actionLogger.firstAction[BEFORE];
	check(a != nullptr, "an Action was opened");
	if (!a) {
		return;
	}
	check(a->type == ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE, "Action type is param change");

	// (3) Real UNDO restores the pre-edit lane state (cv + nodes).
	revert_checked(BEFORE, /*updateVisually=*/false, /*doNavigation=*/false);
	checkLanesPublished(__LINE__);
	check(equalSnapshot(snapshotOf(msap), pre), "undo restores cv+nodes to pre-edit");

	// (4) Real REDO re-applies the edited lane state.
	revert_checked(AFTER, /*updateVisually=*/false, /*doNavigation=*/false);
	checkLanesPublished(__LINE__);
	check(equalSnapshot(snapshotOf(msap), post), "redo restores cv+nodes to post-edit");
}

// Presence of a note at pos in a note-row (NoteVector is an OrderedPosVector<Note>).
bool noteAtPos(NoteRow* noteRow, int32_t pos) {
	int32_t i = noteRow->notes().first_at_or_after(pos);
	return i < std::ssize(noteRow->notes()) && noteRow->notes()[i].pos == pos;
}

// Drive RemoveNote+undo/redo on a real note and AddNote+undo/redo re-inserting it into the (now clear) slot
// with its own length — robust against attemptNoteAdd's overlap rules (no guessing a free pos). Shared by the
// melodic and kit targets.
void driveNoteEdits(Song* song, InstrumentClip* clip, NoteRow* noteRow, int32_t rowIndex, const char* label) {
	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	int32_t noteRowId = clip->getNoteRowId(noteRow, rowIndex);
	ModelStackWithNoteRow* ms = setupModelStackWithTimelineCounter(mem, song, clip)->addNoteRow(noteRowId, noteRow);
	check(deluge::edits::noteRowAddressFor(*ms).has_value(), "note: noteRowAddressFor resolves");

	Note& seed = noteRow->write_notes()[0];
	int32_t pos0 = seed.pos, len0 = seed.length, vel0 = seed.velocity, prob0 = seed.probability;
	Iterance iter0 = seed.iterance;
	check(noteAtPos(noteRow, pos0), "note: seed note present");

	deluge::edits::Context ctx{*currentSong, currentSong->project};

	// A. RemoveNote the real note -> undo restores -> redo removes.
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::RemoveNote rem{address_or_none(*ms), pos0};
	check(apply_checked(ctx, rem, kNoteStep) == Error::NONE, "note-remove: apply succeeds");
	check(newest_step_by_edits(), "note-remove: the step holds the Edit's inverse, no note record of the engine's");
	checkLanesPublished(__LINE__);
	check(!noteAtPos(noteRow, pos0), "note-remove: note absent after remove");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(noteAtPos(noteRow, pos0), "note-remove: undo restores the note");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(!noteAtPos(noteRow, pos0), "note-remove: redo removes the note again");

	// B. AddNote it back into the now-clear slot (same length -> no overlap) -> undo -> redo.
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::AddNote add{address_or_none(*ms), pos0, len0, vel0, prob0, iter0, /*fill=*/0};
	check(apply_checked(ctx, add, kNoteStep) == Error::NONE, "note-add: apply succeeds");
	checkLanesPublished(__LINE__);
	check(noteAtPos(noteRow, pos0), "note-add: note present after add");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(!noteAtPos(noteRow, pos0), "note-add: undo removes the note");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(noteAtPos(noteRow, pos0), "note-add: redo restores the note");
	(void)label;
}

// Each cable topology op through EditCable -> undo -> redo on a real synth clip: undo restores the records (order
// included) and the depth lanes, and redo re-applies them. Then create-on-edit: a depth written to a missing cable adds

/// @return Whether the model's cable list at @p key equals @p set's records: each cable's depth id and polarity, in the
///         records' order. A key the model doesn't hold agrees only with no cables.
bool tree_cables_agree(Song& song, const deluge::project::OwnerId& owner, std::optional<uint32_t> clip,
                       const PatchCableSet& set) {
	const deluge::project::DocParamManager* doc = song.project.backed_params.find(owner, clip);
	const auto records = set.records().records();
	if (doc == nullptr) {
		return records.empty();
	}
	// The model's list is the set's list (edit order), and the player's compiled records are a permutation of it...
	const std::span<const deluge::project::DocCable> list = set.cableList();
	if (!std::ranges::equal(doc->cables, list) || list.size() != records.size()) {
		return false;
	}
	for (const deluge::instruments::classic::patch::CableRecord& record : records) {
		const deluge::project::DocCable cable{
		    .depth = {static_cast<uint32_t>(PatchCableSet::getParamId(record.target, record.source))},
		    .polarity = static_cast<uint8_t>(record.polarity)};
		if (std::ranges::find(list, cable) == list.end()) {
			return false;
		}
	}
	// And the player is the compile of that list, playing the routing the compile makes.
	return deluge::test::cables_follow_list(set);
}

/// Every loaded MIDI clip's CC collection follows its model list (P5-4a2c3b3): the same CCs, sorted, each lane the
/// list entry's.
void ccRecordsInTreeTarget(Song* song) {
	int32_t checked = 0;
	for (Clip* clip : AllClips::everywhere(song)) {
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr
		    || clip->output->type != OutputType::MIDI_OUT) {
			continue;
		}
		MIDIParamCollection* ccs = clip->paramManager.getMIDIParamCollection();
		if (ccs == nullptr) {
			continue;
		}
		const deluge::project::ParamAddress owner{.owner = deluge::project::OwnerId::clip(clip->id())};
		const std::span<const deluge::project::DocMidiParam> list = deluge::edits::midi_ccs::list_at(*song, owner);
		check(deluge::test::ccs_follow_list(*ccs, list), "cc-records: a MIDI clip's CCs follow the model's list");
		check(std::ranges::is_sorted(list, {}, &deluge::project::DocMidiParam::cc),
		      "cc-records: the model's CC list is sorted by CC");
		checked++;
	}
	std::fprintf(io.out, "# target cc-records-in-tree n=%d\n", checked);
}

/// A MIDI clip's play position set on the render, as a song swapped in at a launch event sets its clips': the
/// automated CCs a load left unsent go out, read from the lanes published to the render, none read in the model.
void ccStartOnRenderTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* candidate = song->live.clips.session_clips[c];
		if (candidate->type == ClipType::INSTRUMENT && candidate->output != nullptr
		    && candidate->output->type == OutputType::MIDI_OUT && candidate->isActiveOnOutput()
		    && candidate->paramManager.getMIDIParamCollection()->params.size() != 0) {
			clip = static_cast<InstrumentClip*>(candidate);
		}
	}
	if (clip == nullptr) {
		return;
	}
	std::fprintf(io.out, "# target cc-start-on-render\n");
	MIDIParamCollection& ccs = *clip->paramManager.getMIDIParamCollection();
	deluge::project::DocAutoParam& lane = *ccs.docForParam(0);
	const bool wasAutomated = !lane.nodes().empty();
	if (!wasAutomated) {
		(void)lane.write_nodes().insertSorted(0);
	}
	check(deluge::modulation::publishParamManager(clip->paramManager), "cc-start-on-render: the lane is published");
	ccs.noteLaneRead();
	const uint32_t modelReads = deluge::modulation::renderModelReads;
	{
		AudioExcludedSection section;
		const deluge::memory::RenderBlock render;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
		ModelStackWithThreeMainThings* owner = setupModelStackWithThreeMainThingsButNoNoteRow(
		    memory, song, deluge::model::owner_of(*clip->output), clip, &clip->paramManager);
		ccs.setPlayPos(0, owner->addParamCollection(&ccs, clip->paramManager.getMIDIParamCollectionSummary()), false);
	}
	check(deluge::modulation::renderModelReads == modelReads,
	      "cc-start-on-render: the render reads no CC lane in the model");
	check(!ccs.sendsEveryValueAtNextStart(), "cc-start-on-render: the automated CCs are sent");
	if (!wasAutomated) {
		ccs.docForParam(0)->write_nodes().clear();
	}
	(void)deluge::modulation::publishParamManager(clip->paramManager);
}

/// A CC made by a write is recorded in the write's Action: one undo takes back the write and the CC, one redo brings
/// both back, and the collection follows the model's list throughout.
void ccTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* candidate = song->live.clips.session_clips[c];
		if (candidate->type == ClipType::INSTRUMENT && candidate->output != nullptr
		    && candidate->output->type == OutputType::MIDI_OUT) {
			clip = static_cast<InstrumentClip*>(candidate);
		}
	}
	if (clip == nullptr) {
		return;
	}
	MIDIParamCollection& ccs = *clip->paramManager.getMIDIParamCollection();
	const deluge::project::ParamAddress owner{.owner = deluge::project::OwnerId::clip(clip->id())};
	const auto listed = [&] {
		std::vector<uint8_t> list;
		for (const deluge::project::DocMidiParam& entry : deluge::edits::midi_ccs::list_at(*song, owner)) {
			list.push_back(entry.cc);
		}
		return list;
	};
	uint32_t cc = 0;
	while (cc < 120 && ccs.params.getParamFromCC(static_cast<int32_t>(cc)) != nullptr) {
		cc++;
	}
	if (cc == 120) {
		return;
	}
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	const std::vector<uint8_t> before = listed();
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetParamValue write{
	    {.owner = owner.owner, .space = deluge::project::ParamSpace::MIDI_CC, .id = {cc}},
	    1 << 28,
	    deluge::project::WhileRecording::Record,
	    0,
	    0,
	    deluge::edits::SetParamValue::Resolve::WRITE};
	check(apply_checked(ctx, write) == Error::NONE, "cc make: the write applies");
	checkLanesPublished(__LINE__);
	const std::vector<uint8_t> after = listed();
	check(after.size() == before.size() + 1 && std::ranges::is_sorted(after), "cc make: the CC joins the sorted list");
	check(deluge::test::ccs_follow_list(ccs, deluge::edits::midi_ccs::list_at(*song, owner)), "cc make: followed");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(listed() == before, "cc make: one undo takes back the CC");
	check(ccs.params.getParamFromCC(static_cast<int32_t>(cc)) == nullptr, "cc make: undone in the collection too");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(listed() == after, "cc make: redo brings the CC back");
	check(deluge::players::shownValue(ccs, static_cast<int32_t>(cc)) == (1 << 28),
	      "cc make: redo brings the write back");
	check(deluge::test::ccs_follow_list(ccs, deluge::edits::midi_ccs::list_at(*song, owner)), "cc make: redo followed");
	std::fprintf(io.out, "# cc-make cc=%u\nLEG-RAN cc-make\n", cc);
}

/// A MIDI track's knob moved to the next free CC is one undo step: undo puts the knob and every clip's CC list (each
/// CC's nodes and base) back, redo moves them again (P5-4a2c3b3, decision 6).
void knobMoveTarget(Song* song) {
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::MIDI_OUT || output->doc() == nullptr || !output->id()) {
			continue;
		}
		auto& midi = *static_cast<MIDIInstrument*>(output);
		// The first knob that sends a CC
		const auto sending =
		    std::ranges::find_if(midi.modKnobCCAssignments, [](int8_t cc) { return cc < CC_NUMBER_NONE; });
		if (sending == midi.modKnobCCAssignments.end()) {
			continue;
		}
		const auto k = static_cast<uint8_t>(sending - midi.modKnobCCAssignments.begin());
		// Each clip of the track's CC list, as CC, base and nodes in order.
		const auto lists = [&] {
			std::vector<int32_t> flat;
			for (Clip* clip : AllClips::everywhere(song)) {
				if (clip->output != output) {
					continue;
				}
				for (const deluge::project::DocMidiParam& entry :
				     deluge::edits::midi_ccs::list_at(*song, {.owner = deluge::project::OwnerId::clip(clip->id())})) {
					flat.insert(flat.end(), {entry.cc, base_value(0, entry.param)});
					for (const deluge::project::ParamNode& node : deluge::test::resolved_nodes(entry.param)) {
						flat.insert(flat.end(),
						            {node.pos, static_cast<int32_t>(node.value), node.interpolated ? 1 : 0});
					}
				}
			}
			return flat;
		};
		std::fprintf(io.out, "# target knob-move\n");
		actionLogger.deleteAllLogs();
		const int8_t knob = midi.modKnobCCAssignments[k];
		const std::vector<int32_t> before = lists();
		const std::optional<int32_t> moved =
		    deluge::edits::moveModKnobCCFor(deluge::project::TrackAddress{*output->id()}, k, 1);
		if (!moved || actionLogger.firstAction[BEFORE] == nullptr) {
			actionLogger.deleteAllLogs();
			return;
		}
		checkLanesPublished(__LINE__);
		const std::vector<int32_t> after = lists();
		revert_checked(BEFORE, false, false);
		checkLanesPublished(__LINE__);
		check(midi.modKnobCCAssignments[k] == knob, "knob-move: undo puts the knob back");
		check(lists() == before, "knob-move: undo puts every clip's CCs back");
		revert_checked(AFTER, false, false);
		checkLanesPublished(__LINE__);
		check(midi.modKnobCCAssignments[k] == *moved, "knob-move: redo moves the knob again");
		check(lists() == after, "knob-move: redo moves every clip's CCs again");
		std::fprintf(io.out, "# knob-move knob=%u from=%d to=%d\nLEG-RAN knob-move\n", k, knob, *moved);
		actionLogger.deleteAllLogs();
		return;
	}
}

/// Every loaded synth clip's and sound row's cables are in the model, beside their depth lanes.
void cableRecordsInTreeTarget(Song* song) {
	int32_t checked = 0;
	for (Clip* clip : AllClips::everywhere(song)) {
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr || !clip->output->id()) {
			continue;
		}
		if (clip->output->type == OutputType::SYNTH) {
			check(tree_cables_agree(*song, deluge::project::OwnerId::instrument(*clip->output->id()), clip->id(),
			                        *clip->paramManager.getPatchCableSet()),
			      "cable-records: a synth clip's cables are in the model");
			checked++;
		}
		else if (clip->output->type == OutputType::KIT) {
			for (NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
				if (row.drum != nullptr && row.drum->type == DrumType::SOUND && row.drum->id()
				    && row.params().containsAnyMainParamCollections()) {
					check(tree_cables_agree(*song, deluge::project::OwnerId::drum(*row.drum->id()), clip->id(),
					                        *row.params().getPatchCableSet()),
					      "cable-records: a sound row's cables are in the model");
					checked++;
				}
			}
		}
	}
	std::fprintf(io.out, "# target cable-records-in-tree n=%d\n", checked);
}

// it in the same Action, so one undo takes back both.
void cableTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* candidate = song->live.clips.session_clips[c];
		if (candidate->type == ClipType::INSTRUMENT && candidate->output != nullptr
		    && candidate->output->type == OutputType::SYNTH) {
			clip = static_cast<InstrumentClip*>(candidate);
		}
	}
	if (clip == nullptr) {
		return;
	}
	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithThreeMainThings* ms = setupModelStackWithThreeMainThingsButNoNoteRow(
	    mem, song, deluge::model::owner_of(*clip->output), clip, &clip->paramManager);
	PatchCableSet& cables = *clip->paramManager.getPatchCableSet();
	const deluge::project::ParamAddress soundOwner = *deluge::edits::ownerAddressFor(*ms);
	// A cable's place in the model's list (edit order), which an edit by address takes
	const auto listed = [&](PatchSource source, deluge::instruments::classic::patch::CableTarget target) {
		return deluge::edits::cables::index_in(cables.cableList(), source, target);
	};
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	auto freshAction = [] {
		actionLogger.firstAction[BEFORE] = nullptr;
		actionLogger.firstAction[AFTER] = nullptr;
	};
	const deluge::instruments::classic::patch::CableTarget cutoff =
	    deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_FREQ);
	if (cables.records().find(PatchSource::Random, cutoff).has_value()) {
		return; // the script needs RANDOM -> cutoff absent to start
	}

	// ADD
	freshAction();
	const deluge::instruments::classic::CableRecords before = cables.records();
	deluge::edits::EditCable add = deluge::edits::EditCable::add(
	    soundOwner, {PatchSource::Random, cutoff, deluge::instruments::classic::patch::CablePolarity::Bipolar});
	check(apply_checked(ctx, add) == Error::NONE, "cable add: applies");
	checkLanesPublished(__LINE__);
	const deluge::instruments::classic::CableRecords after = cables.records();
	check(after.size() == before.size() + 1, "cable add: one more record");
	const deluge::project::OwnerId synthOwner = deluge::project::OwnerId::instrument(clip->output->id().value_or(0));
	check(tree_cables_agree(*song, synthOwner, clip->id(), cables), "cable add: the model holds the new cable");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(cables.records() == before, "cable add: undo restores the records");
	check(tree_cables_agree(*song, synthOwner, clip->id(), cables), "cable add: undone in the model too");
	revert_checked(AFTER, false, false);
	check(tree_cables_agree(*song, synthOwner, clip->id(), cables), "cable add: redone in the model too");
	checkLanesPublished(__LINE__);
	check(cables.records() == after, "cable add: redo re-adds in the same order");

	// SET_POLARITY
	freshAction();
	const size_t added = *listed(PatchSource::Random, cutoff);
	deluge::edits::EditCable polarity = deluge::edits::EditCable::setPolarity(
	    soundOwner, added, deluge::instruments::classic::patch::CablePolarity::Unipolar);
	check(apply_checked(ctx, polarity) == Error::NONE, "cable polarity: applies");
	checkLanesPublished(__LINE__);
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(cables.records()[*cables.records().find(PatchSource::Random, cutoff)].polarity
	          == deluge::instruments::classic::patch::CablePolarity::Bipolar,
	      "cable polarity: undo");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(cables.records()[*cables.records().find(PatchSource::Random, cutoff)].polarity
	          == deluge::instruments::classic::patch::CablePolarity::Unipolar,
	      "cable polarity: redo");

	// REROUTE, with a depth on the cable: the depth moves with it, both ways.
	freshAction();
	const deluge::instruments::classic::patch::CableTarget resonance =
	    deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_RESONANCE);
	size_t at = *cables.records().find(PatchSource::Random, cutoff);
	cables.patchCables[at].param.setBase(*cables.docForParam(static_cast<int32_t>(at)),
	                                     cables.baselineOfCable(static_cast<int32_t>(at)), 98765);
	if (!cables.records().find(PatchSource::Random, resonance).has_value()) {
		deluge::edits::EditCable reroute =
		    deluge::edits::EditCable::reroute(soundOwner, *listed(PatchSource::Random, cutoff), resonance);
		check(apply_checked(ctx, reroute) == Error::NONE, "cable reroute: applies");
		checkLanesPublished(__LINE__);
		const size_t moved = *cables.records().find(PatchSource::Random, resonance);
		check(base_value(cables.baselineOfCable(static_cast<int32_t>(moved)),
		                 *cables.docForParam(static_cast<int32_t>(moved)))
		          == 98765,
		      "cable reroute: depth moves");
		revert_checked(BEFORE, false, false);
		checkLanesPublished(__LINE__);
		at = *cables.records().find(PatchSource::Random, cutoff);
		check(
		    base_value(cables.baselineOfCable(static_cast<int32_t>(at)), *cables.docForParam(static_cast<int32_t>(at)))
		        == 98765,
		    "cable reroute: undo moves it back");
		revert_checked(AFTER, false, false);
		checkLanesPublished(__LINE__);
		check(cables.records().find(PatchSource::Random, resonance).has_value(), "cable reroute: redo");
		revert_checked(BEFORE, false, false);
		checkLanesPublished(__LINE__);
	}

	// REMOVE, with a depth on the cable
	freshAction();
	at = *cables.records().find(PatchSource::Random, cutoff);
	cables.patchCables[at].param.setBase(*cables.docForParam(static_cast<int32_t>(at)),
	                                     cables.baselineOfCable(static_cast<int32_t>(at)), 123456);
	const deluge::instruments::classic::CableRecords withCable = cables.records();
	deluge::edits::EditCable remove =
	    deluge::edits::EditCable::remove(soundOwner, *listed(PatchSource::Random, cutoff));
	check(apply_checked(ctx, remove) == Error::NONE, "cable remove: applies");
	checkLanesPublished(__LINE__);
	check(!cables.records().find(PatchSource::Random, cutoff).has_value(), "cable remove: removes");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(cables.records() == withCable, "cable remove: undo restores the records in order");
	const size_t restored = *cables.records().find(PatchSource::Random, cutoff);
	check(base_value(cables.baselineOfCable(static_cast<int32_t>(restored)),
	                 *cables.docForParam(static_cast<int32_t>(restored)))
	          == 123456,
	      "cable remove: undo restores the depth");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(!cables.records().find(PatchSource::Random, cutoff).has_value(), "cable remove: redo removes");

	// Create-on-edit: a depth written to a missing cable adds it; one undo takes back both.
	freshAction();
	const deluge::instruments::classic::CableRecords bare = cables.records();
	const std::optional<deluge::bridge::LaneTarget> depth =
	    deluge::edits::cableDepthLaneForEdit(*song, soundOwner, PatchSource::Random, cutoff);
	check(depth.has_value(), "create-on-edit: the write finds its cable");
	if (!depth) {
		return;
	}
	deluge::edits::SetParamValue write{
	    *deluge::edits::addressFor(*depth),          1 << 28, deluge::project::WhileRecording::Record, 0, 0,
	    deluge::edits::SetParamValue::Resolve::EXACT};
	apply_checked(ctx, write);
	checkLanesPublished(__LINE__);
	check(cables.records().size() == bare.size() + 1, "create-on-edit: one more record");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(cables.records() == bare, "create-on-edit: one undo removes the cable");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	const std::optional<size_t> created = cables.records().find(PatchSource::Random, cutoff);
	check(created.has_value()
	          && deluge::players::shownValue(cables, PatchCableSet::getParamId(cables.patchCables[*created].destination,
	                                                                           cables.patchCables[*created].from))
	                 == (1 << 28),
	      "create-on-edit: redo restores the depth");

	// Delete-at-zero: depth 0, no automation, active clip; one undo restores the cable and its depth.
	freshAction();
	const deluge::instruments::classic::CableRecords live = cables.records();
	const std::optional<deluge::bridge::LaneTarget> zero =
	    deluge::edits::cableDepthLaneForEdit(*song, soundOwner, PatchSource::Random, cutoff);
	if (!zero || zero->collection == nullptr || zero->collection->findDocParamForKey(zero->param_id) == nullptr
	    || !zero->collection->findDocParamForKey(zero->param_id)->nodes().empty()) {
		return;
	}
	deluge::edits::SetParamValue clear{
	    *deluge::edits::addressFor(*zero),           0, deluge::project::WhileRecording::Record, 0, 0,
	    deluge::edits::SetParamValue::Resolve::EXACT};
	apply_checked(ctx, clear);
	checkLanesPublished(__LINE__);
	if (clip->isActiveOnOutput()) {
		check(!cables.records().find(PatchSource::Random, cutoff).has_value(), "delete-at-zero: removes the cable");
		revert_checked(BEFORE, false, false);
		checkLanesPublished(__LINE__);
		check(cables.records() == live, "delete-at-zero: one undo restores the cable in order");
		const std::optional<size_t> back = cables.records().find(PatchSource::Random, cutoff);
		check(
		    back.has_value()
		        && deluge::players::shownValue(cables, PatchCableSet::getParamId(cables.patchCables[*back].destination,
		                                                                         cables.patchCables[*back].from))
		               == (1 << 28),
		    "delete-at-zero: undo restores the depth");
	}
	else {
		check(cables.records().find(PatchSource::Random, cutoff).has_value(),
		      "delete-at-zero: keeps it on an inactive clip");
	}
}

// True if this clip is note-addressable (has a durable clip id).
bool clipIsAddressable(InstrumentClip* ic) {
	return ic->id() != 0;
}

// First MELODIC (synth/MIDI) InstrumentClip note-row with a note.
void noteTarget(Song* song) {
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips); c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT
		    || cl->output->type == OutputType::AUDIO) {
			continue;
		}
		auto* ic = (InstrumentClip*)cl;
		if (!clipIsAddressable(ic)) {
			continue;
		}
		for (int32_t r = 0; r < std::ssize(ic->noteRows); r++) {
			if (!ic->noteRows[r].notes().empty()) {
				std::fprintf(io.out, "# target note-add-remove\n");
				driveNoteEdits(song, ic, &ic->noteRows[r], r, "melodic");
				return;
			}
		}
	}
	std::fprintf(io.out, "# no-addressable-melodic-notes\n");
}

/// Every melodic clip's rows as compared across a scale change: scale mode, scroll, and each row's pitch and notes.
std::vector<int32_t> melodicShape(Song* song) {
	std::vector<int32_t> shape{song->project.scale.key.root, song->project.scale.key.mode.bits()};
	for (Clip* cl : song->live.clips.session_clips) {
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT) {
			continue;
		}
		auto* ic = static_cast<InstrumentClip*>(cl);
		shape.push_back(ic->in_scale_mode() ? 1 : 0);
		shape.push_back(ic->yScroll);
		for (const NoteRow& row : ic->noteRows) {
			shape.push_back(row.y());
			for (const Note& note : row.notes()) {
				shape.insert(shape.end(), {note.pos, note.length, note.velocity, note.anchor.byte()});
			}
		}
	}
	return shape;
}

// A scale change on the whole song (pentatonic minor: by letter, merging rows of any seven-note scale) undoes and
// redoes exactly through the real undo.
void scaleChangeTarget(Song* song) {
	const std::vector<int32_t> before = melodicShape(song);
	if (deluge::edits::change_scale(*song, deluge::edits::scale::SetScale{deluge::music::PitchClassSet{0, 3, 5, 7, 10}})
	    != Error::NONE) {
		std::fprintf(io.out, "# scale-change refused\n");
		return;
	}
	const std::vector<int32_t> after = melodicShape(song);
	revert_checked(BEFORE, false, false);
	check(melodicShape(song) == before, "scale change: undo restores every melodic row, note and marker, and the key");
	revert_checked(AFTER, false, false);
	check(melodicShape(song) == after, "scale change: redo re-applies it");
	revert_checked(BEFORE, false, false);
	check(melodicShape(song) == before, "scale change: a second undo is exact");
	std::fprintf(io.out, "# target scale-change\n");
}

// First KIT InstrumentClip SOUND-drum note-row with a note (row keyed by drum id).
void kitNoteTarget(Song* song) {
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips); c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type != OutputType::KIT) {
			continue;
		}
		auto* ic = (InstrumentClip*)cl;
		if (!clipIsAddressable(ic)) {
			continue;
		}
		for (int32_t r = 0; r < std::ssize(ic->noteRows); r++) {
			NoteRow& nr = ic->noteRows[r];
			if (!nr.notes().empty() && nr.drum != nullptr && nr.drum->type == DrumType::SOUND
			    && nr.drum->id().has_value()) {
				std::fprintf(io.out, "# target kit-note-add-remove\n");
				driveNoteEdits(song, ic, &nr, r, "kit");
				return;
			}
		}
	}
	std::fprintf(io.out, "# no-addressable-kit-notes\n");
}

// Set a melodic note-row's independent length via SetNoteRowLength, undo/redo, by the row's address.
void lengthTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	NoteRow* noteRow = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT
		    || cl->output->type == OutputType::AUDIO) {
			continue;
		}
		auto* ic = (InstrumentClip*)cl;
		if (clipIsAddressable(ic) && std::ssize(ic->noteRows) > 0) {
			clip = ic;
			noteRow = &ic->noteRows[0];
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-addressable-melodic-row\n");
		return;
	}
	std::fprintf(io.out, "# target noterow-length\n");
	song->setCurrentClip(clip);

	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithNoteRow* ms =
	    setupModelStackWithTimelineCounter(mem, song, clip)->addNoteRow(clip->getNoteRowId(noteRow, 0), noteRow);

	int32_t oldLen = ms->getLoopLength();
	int32_t newLen = oldLen * 2; // lengthening is the safe direction

	deluge::edits::Context ctx{*currentSong, currentSong->project};
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::SetNoteRowLength edit{address_or_none(*ms), newLen};
	check(apply_checked(ctx, edit,
	                    deluge::edits::StepOpening{.type = ActionType::NOTEROW_LENGTH_EDIT,
	                                               .addition = ActionAddition::ALLOWED,
	                                               .join_same_scope_only = true})
	          == Error::NONE,
	      "length: apply succeeds");
	checkLanesPublished(__LINE__);
	check(ms->getLoopLength() == newLen, "length: note-row length changed");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(ms->getLoopLength() == oldLen, "length: undo restores old length");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(ms->getLoopLength() == newLen, "length: redo re-applies new length");

	song->setCurrentClip(nullptr);
}

std::vector<int32_t> notePositions(NoteRow* nr) {
	std::vector<int32_t> v;
	for (int32_t i = 0; i < std::ssize(nr->notes()); i++) {
		v.push_back(nr->notes()[i].pos);
	}
	return v;
}

// Shift a melodic note-row horizontally via ShiftNoteRow, undo/redo (position restoration is the invariant).
void shiftTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	NoteRow* noteRow = nullptr;
	int32_t rowIndex = -1;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT
		    || cl->output->type == OutputType::AUDIO) {
			continue;
		}
		auto* ic = (InstrumentClip*)cl;
		if (!clipIsAddressable(ic)) {
			continue;
		}
		for (int32_t r = 0; r < std::ssize(ic->noteRows); r++) {
			if (!ic->noteRows[r].notes().empty()) {
				clip = ic;
				noteRow = &ic->noteRows[r];
				rowIndex = r;
				break;
			}
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-addressable-melodic-notes-for-shift\n");
		return;
	}
	std::fprintf(io.out, "# target noterow-shift\n");
	song->setCurrentClip(clip);

	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithNoteRow* ms =
	    setupModelStackWithTimelineCounter(mem, song, clip)->addNoteRow(clip->getNoteRowId(noteRow, rowIndex), noteRow);

	std::vector<int32_t> before = notePositions(noteRow);
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::ShiftNoteRow edit{address_or_none(*ms), /*shiftAmount=*/3,
	                                 /*shiftAutomation=*/false, /*shiftSequenceAndMPE=*/true};
	check(apply_checked(ctx, edit,
	                    deluge::edits::StepOpening{.type = ActionType::NOTEROW_HORIZONTAL_SHIFT,
	                                               .addition = ActionAddition::ALLOWED,
	                                               .join_same_scope_only = true})
	          == Error::NONE,
	      "shift: apply succeeds");
	checkLanesPublished(__LINE__);
	check(notePositions(noteRow) != before, "shift: note positions changed");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(notePositions(noteRow) == before, "shift: undo restores positions");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(notePositions(noteRow) != before, "shift: redo re-applies");

	song->setCurrentClip(nullptr);
}

// Rebuild a melodic note-row as a Euclidean pattern via SetEuclideanEvents, undo/redo (the old note array is
// stolen into the undo Consequence and restored). The view keeps its clamp/display; we feed already-clamped inputs.
void euclideanTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	NoteRow* noteRow = nullptr;
	int32_t rowIndex = -1;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT
		    || cl->output->type == OutputType::AUDIO) {
			continue;
		}
		auto* ic = (InstrumentClip*)cl;
		if (!clipIsAddressable(ic)) {
			continue;
		}
		for (int32_t r = 0; r < std::ssize(ic->noteRows); r++) {
			if (!ic->noteRows[r].notes().empty()) {
				clip = ic;
				noteRow = &ic->noteRows[r];
				rowIndex = r;
				break;
			}
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-addressable-melodic-notes-for-euclidean\n");
		return;
	}
	std::fprintf(io.out, "# target noterow-euclidean\n");
	song->setCurrentClip(clip); // a note-array revert resolves via getCurrentClip()

	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithNoteRow* ms =
	    setupModelStackWithTimelineCounter(mem, song, clip)->addNoteRow(clip->getNoteRowId(noteRow, rowIndex), noteRow);

	// Feed the Edit the same grid maths the view produces. squareWidth=1 gives the maximum step count
	// (numStepsAvailable == effectiveLength), which is always >= the row's note count — so we never violate the
	// view's guarantee that newNumNotes <= numStepsAvailable (that would yield duplicate positions -> E376).
	int32_t effectiveLength = ms->getLoopLength();
	uint32_t squareWidth = 1;
	int32_t numStepsAvailable = effectiveLength; // (effectiveLength - 1) / 1 + 1
	// Force a different event count than the row currently holds so the pattern (and count) provably changes.
	int32_t origCount = std::ssize(noteRow->notes());
	int32_t newNumNotes = (origCount + 1 <= numStepsAvailable) ? origCount + 1 : origCount - 1;
	if (newNumNotes < 1) {
		newNumNotes = 1;
	}

	std::vector<int32_t> before = notePositions(noteRow);
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetEuclideanEvents edit{address_or_none(*ms), newNumNotes, numStepsAvailable, effectiveLength,
	                                       squareWidth};
	check(apply_checked(ctx, edit,
	                    deluge::edits::StepOpening{.type = ActionType::EUCLIDEAN_NUM_EVENTS_EDIT,
	                                               .addition = ActionAddition::ALLOWED,
	                                               .join_same_scope_only = true})
	          == Error::NONE,
	      "euclidean: apply succeeds");
	checkLanesPublished(__LINE__);
	check(std::ssize(noteRow->notes()) == newNumNotes, "euclidean: note count matches requested events");
	check(notePositions(noteRow) != before, "euclidean: note pattern changed");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(notePositions(noteRow) == before, "euclidean: undo restores original notes");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(std::ssize(noteRow->notes()) == newNumNotes, "euclidean: redo re-applies the pattern");

	song->setCurrentClip(nullptr);
}

// Split one note in a square into two repeats via RepeatNoteEdit, undo/redo. We synthesise a single-screen
// square (wrapEditLevel == effectiveLength) around a note that has room after it, so the repeat adds exactly one
// note (no cross-screen fan-out, no position collisions).
void repeatTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	NoteRow* noteRow = nullptr;
	int32_t rowIndex = -1;
	int32_t editPos = 0;
	int32_t squareWidth = 0;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT
		    || cl->output->type == OutputType::AUDIO) {
			continue;
		}
		auto* ic = (InstrumentClip*)cl;
		if (!clipIsAddressable(ic)) {
			continue;
		}
		for (int32_t r = 0; r < std::ssize(ic->noteRows) && clip == nullptr; r++) {
			NoteRow& nr = ic->noteRows[r];
			if (nr.notes().empty()) {
				continue;
			}
			int32_t p0 = nr.notes()[0].pos;
			int32_t nextPos = (std::ssize(nr.notes()) > 1) ? nr.notes()[1].pos : nr.loopLengthIfIndependent();
			// loopLengthIfIndependent is 0 for a shared-length row; fall back to a generous span in that case.
			if (nextPos <= p0) {
				nextPos = p0 + 32;
			}
			int32_t gap = nextPos - p0;
			if (gap >= 4) { // room to place a 2nd note strictly inside [p0, p0 + gap/2)
				clip = ic;
				noteRow = &nr;
				rowIndex = r;
				editPos = p0;
				squareWidth = gap / 2;
			}
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-addressable-melodic-notes-for-repeat\n");
		return;
	}
	std::fprintf(io.out, "# target noterow-repeat\n");
	song->setCurrentClip(clip); // secret-undo / note-array revert resolve the clip via getCurrentClip()

	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithNoteRow* ms =
	    setupModelStackWithTimelineCounter(mem, song, clip)->addNoteRow(clip->getNoteRowId(noteRow, rowIndex), noteRow);

	int32_t effectiveLength = ms->getLoopLength();
	int32_t origTotal = std::ssize(noteRow->notes());

	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	const bool wrapping = clip->wrapEditing; // one screen: no cross-screen fan-out
	clip->wrapEditing = false;
	deluge::edits::RepeatNoteEdit edit{{.row = address_or_none(*ms),
	                                    .pos = static_cast<uint32_t>(editPos),
	                                    .length = static_cast<uint32_t>(squareWidth)},
	                                   /*new_count=*/2};
	check(apply_checked(ctx, edit,
	                    deluge::edits::StepOpening{.type = ActionType::NOTE_REPEAT_EDIT,
	                                               .addition = ActionAddition::ALLOWED,
	                                               .join_same_scope_only = true})
	          == Error::NONE,
	      "repeat: apply succeeds");
	checkLanesPublished(__LINE__);
	check(std::ssize(noteRow->notes()) == origTotal + 1, "repeat: one repeat note added");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(std::ssize(noteRow->notes()) == origTotal, "repeat: undo restores the original note count");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(std::ssize(noteRow->notes()) == origTotal + 1, "repeat: redo re-adds the repeat");

	song->setCurrentClip(nullptr);
	clip->wrapEditing = wrapping;
}

// Nudge one note right by +1 via NudgeNote, undo/redo. We pick a note with a free slot at pos+1 (gap >= 2) and
// one screen (the clip does not wrap-edit) so exactly that note moves.
void nudgeTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	NoteRow* noteRow = nullptr;
	int32_t rowIndex = -1;
	int32_t notePos = -1;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT
		    || cl->output->type == OutputType::AUDIO) {
			continue;
		}
		auto* ic = (InstrumentClip*)cl;
		if (!clipIsAddressable(ic)) {
			continue;
		}
		for (int32_t r = 0; r < std::ssize(ic->noteRows) && clip == nullptr; r++) {
			NoteRow& nr = ic->noteRows[r];
			if (nr.notes().empty()) {
				continue;
			}
			int32_t p0 = nr.notes()[0].pos;
			int32_t nextPos = (std::ssize(nr.notes()) > 1) ? nr.notes()[1].pos : (p0 + 2);
			if (nextPos - p0 >= 2) { // slot at p0+1 is free
				clip = ic;
				noteRow = &nr;
				rowIndex = r;
				notePos = p0;
			}
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-addressable-melodic-notes-for-nudge\n");
		return;
	}
	std::fprintf(io.out, "# target noterow-nudge\n");
	song->setCurrentClip(clip); // note-array + automation reverts resolve the clip via getCurrentClip()

	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithNoteRow* ms =
	    setupModelStackWithTimelineCounter(mem, song, clip)->addNoteRow(clip->getNoteRowId(noteRow, rowIndex), noteRow);

	check(noteAtPos(noteRow, notePos), "nudge: seed note present");

	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::NudgeNote edit{address_or_none(*ms), notePos,
	                              /*offset=*/1,
	                              /*nudgeAutomation=*/false,
	                              /*nudgeMPE=*/true};
	check(apply_checked(ctx, edit, kNudgeStep) == Error::NONE, "nudge: apply succeeds");
	check(newest_step_by_edits(), "nudge: the step holds the Edit's inverse, no note snapshot of the engine's");
	checkLanesPublished(__LINE__);
	check(noteAtPos(noteRow, notePos + 1), "nudge: note moved right by 1");
	check(!noteAtPos(noteRow, notePos), "nudge: original slot now empty");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(noteAtPos(noteRow, notePos), "nudge: undo restores the note");
	check(!noteAtPos(noteRow, notePos + 1), "nudge: undo clears the nudged slot");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(noteAtPos(noteRow, notePos + 1), "nudge: redo re-applies the nudge");

	song->setCurrentClip(nullptr);
}

/// Nudges the first note of @p clip's row @p row (at @p index) right by one, as the gesture applies the Edit.
/// @return Whether the nudge applied.
bool nudge_first_note(Song* song, InstrumentClip* clip, NoteRow* row, int32_t index) {
	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithNoteRow* ms =
	    setupModelStackWithTimelineCounter(mem, song, clip)->addNoteRow(clip->getNoteRowId(row, index), row);
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::NudgeNote edit{address_or_none(*ms), row->notes()[0].pos, 1, false, false};
	return apply_checked(ctx, edit, kNudgeStep) == Error::NONE;
}

/// A note edit whose row a later scale change merges away: undoing the scale change brings the row back under the id
/// the note edit's undo names, so undoing the note edit then finds it. Exactly one row at its y, and every melodic row,
/// note and marker as before the note edit. A merge needs an accidental, so the leg makes one beside a row with notes
/// and tries scales until one merges it away.
void noteRowGoneTarget(Song* song) {
	const deluge::music::PitchClassSet scales[] = {
	    deluge::music::PitchClassSet{0, 2, 4, 5, 7, 9, 11}, deluge::music::PitchClassSet{0, 3, 5, 7, 10},
	    deluge::music::PitchClassSet{0, 7}, deluge::music::PitchClassSet{0, 2, 3, 5, 7, 8, 10}};
	for (Clip* cl : song->live.clips.session_clips) {
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT
		    || cl->output->type == OutputType::AUDIO || !static_cast<InstrumentClip*>(cl)->in_scale_mode()) {
			continue;
		}
		auto* clip = static_cast<InstrumentClip*>(cl);
		if (!clipIsAddressable(clip)) {
			continue;
		}
		for (int32_t r = 0; r < std::ssize(clip->noteRows); r++) {
			NoteRow& source = clip->noteRows[r];
			const int32_t y = source.y() + 1;
			if (source.notes().empty() || clip->getNoteRowForYNote(y) != nullptr) {
				continue;
			}
			const Note seed = source.notes()[0];
			song->setCurrentClip(clip);
			// The accidental, made as setup: no undo
			alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
			ModelStackWithNoteRow* made =
			    clip->getOrCreateNoteRowForYNote(y, setupModelStackWithTimelineCounter(mem, song, clip));
			NoteRow* accidental = made->getNoteRowAllowNull();
			if (accidental == nullptr) {
				return;
			}
			(void)accidental->attemptNoteAdd(seed.pos, seed.length, seed.velocity, seed.probability, seed.iterance,
			                                 seed.fill, made);
			int32_t index = 0;
			accidental = clip->getNoteRowForYNote(y, &index);
			const std::optional<deluge::project::NoteRowAddress> address =
			    accidental != nullptr ? deluge::bridge::address_of(*clip, *accidental) : std::nullopt;
			actionLogger.deleteAllLogs();
			const std::vector<int32_t> before = melodicShape(song);
			if (!address || !nudge_first_note(song, clip, accidental, index)) {
				return;
			}
			for (const deluge::music::PitchClassSet& scale : scales) {
				if (deluge::edits::change_scale(*song, deluge::edits::scale::SetScale{scale}) != Error::NONE) {
					continue;
				}
				if (deluge::bridge::row_target(*song, *address).has_value()) {
					revert_checked(BEFORE, false, false); // not merged by this one: back, and try the next
					continue;
				}
				std::fprintf(io.out, "# target note-row-gone\n");
				revert_checked(BEFORE, false, false); // the scale change
				check(deluge::bridge::row_target(*song, *address).has_value(),
				      "note row gone: the scale change's undo brings the row back under its id");
				revert_checked(BEFORE, false, false); // the nudge
				int32_t at_y = 0;
				for (NoteRow& other : clip->noteRows) {
					at_y += other.y() == y ? 1 : 0;
				}
				check(at_y == 1, "note row gone: one row at its y");
				check(melodicShape(song) == before,
				      "note row gone: every melodic row, note and marker as before the edit");
				actionLogger.deleteAllLogs();
				song->setCurrentClip(nullptr);
				return;
			}
			actionLogger.deleteAllLogs();
			song->setCurrentClip(nullptr);
			std::fprintf(io.out, "# no-note-row-gone (no scale merged the accidental)\n");
			return;
		}
	}
	std::fprintf(io.out, "# no-note-row-gone\n");
}

/// The step a turn of @p type opens: joining only its own row's run.
deluge::edits::StepOpening turn_step(ActionType type) {
	return deluge::edits::StepOpening{.type = type, .addition = ActionAddition::ALLOWED, .join_same_scope_only = true};
}

/// A euclidean turn on @p row of @p clip to @p count notes, as the gesture applies it.
void turn_euclidean(Song* song, InstrumentClip* clip, NoteRow* row, int32_t index, int32_t count) {
	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithNoteRow* ms =
	    setupModelStackWithTimelineCounter(mem, song, clip)->addNoteRow(clip->getNoteRowId(row, index), row);
	const int32_t length = ms->getLoopLength();
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetEuclideanEvents edit{address_or_none(*ms), count, length, length, 1};
	(void)apply_checked(ctx, edit, turn_step(ActionType::EUCLIDEAN_NUM_EVENTS_EDIT));
}

/// A length turn on @p row to @p length, as the gesture applies it: lengthening into what its run trimmed undoes the
/// run first.
void turn_length(Song* song, InstrumentClip* clip, NoteRow* row, int32_t index, int32_t length) {
	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithNoteRow* ms =
	    setupModelStackWithTimelineCounter(mem, song, clip)->addNoteRow(clip->getNoteRowId(row, index), row);
	const deluge::project::NoteRowAddress address = address_or_none(*ms);
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	if (deluge::edits::resume_trimmed_run(ctx, address, length) && ms->getLoopLength() == length) {
		return;
	}
	deluge::edits::SetNoteRowLength edit{address, length};
	(void)apply_checked(ctx, edit, turn_step(ActionType::NOTEROW_LENGTH_EDIT));
}

/// A rotation of @p row by @p amount, as the gesture applies it.
void turn_shift(Song* song, InstrumentClip* clip, NoteRow* row, int32_t index, int32_t amount) {
	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithNoteRow* ms =
	    setupModelStackWithTimelineCounter(mem, song, clip)->addNoteRow(clip->getNoteRowId(row, index), row);
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::ShiftNoteRow edit{address_or_none(*ms), amount, false, true};
	(void)apply_checked(ctx, edit, turn_step(ActionType::NOTEROW_HORIZONTAL_SHIFT));
}

/// A repeat turn on the square [@p start, @p start + @p width) of @p row to @p count notes, as the gesture applies it.
void turn_repeat(Song* song, InstrumentClip* clip, NoteRow* row, int32_t index, int32_t start, int32_t width,
                 int32_t count) {
	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithNoteRow* ms =
	    setupModelStackWithTimelineCounter(mem, song, clip)->addNoteRow(clip->getNoteRowId(row, index), row);
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	const bool wrapping = clip->wrapEditing; // one screen: no cross-screen fan-out
	clip->wrapEditing = false;
	deluge::edits::RepeatNoteEdit edit{
	    {.row = address_or_none(*ms), .pos = static_cast<uint32_t>(start), .length = static_cast<uint32_t>(width)},
	    count};
	(void)apply_checked(ctx, edit, turn_step(ActionType::NOTE_REPEAT_EDIT));
	clip->wrapEditing = wrapping;
}

/// The notes of @p row in [@p start, @p start + @p width).
int32_t notes_in(NoteRow* row, int32_t start, int32_t width) {
	int32_t count = 0;
	for (const Note& note : row->notes()) {
		count += note.pos >= start && note.pos < start + width ? 1 : 0;
	}
	return count;
}

/// The number of undo steps.
int32_t undo_steps() {
	int32_t steps = 0;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		steps++;
	}
	return steps;
}

/// A melodic, addressable clip with a row of at least two notes: its row's index, or -1.
InstrumentClip* melodic_clip_with_notes(Song* song, int32_t* row_index) {
	for (Clip* cl : song->live.clips.session_clips) {
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT
		    || cl->output->type == OutputType::AUDIO || !clipIsAddressable(static_cast<InstrumentClip*>(cl))) {
			continue;
		}
		auto* ic = static_cast<InstrumentClip*>(cl);
		for (int32_t r = 0; r < std::ssize(ic->noteRows); r++) {
			if (ic->noteRows[r].notes().size() >= 2) {
				*row_index = r;
				return ic;
			}
		}
	}
	return nullptr;
}

/// The value encoders, through the view's ports: a held note's velocity and probability, a row's probability (its
/// default with its notes), and a row value on a pitch with no row (the row made in the same step). A turn's first
/// detent only shows the value, the next changes it. Each is one step of Edits' inverses, undone and redone exactly.
void noteValueTarget(Song* song) {
	int32_t index = -1;
	InstrumentClip* clip = melodic_clip_with_notes(song, &index);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-note-values\n");
		return;
	}
	std::fprintf(io.out, "# target note-values\n");
	song->setCurrentClip(clip);
	const std::optional<deluge::project::NoteRowAddress> address =
	    deluge::bridge::address_of(*clip, clip->noteRows[index]);
	if (!address) {
		check(false, "note-values: the row has an address");
		return;
	}
	const auto row = [&] { return clip->find_row(address->row); };
	const deluge::project::NoteSpan span{.row = *address, .pos = static_cast<uint32_t>(row()->notes()[0].pos)};
	const auto turn_notes = [&](deluge::project::NoteParam param, int32_t offset, int32_t detents = 2) {
		cancel_popups();
		for (int32_t detent = 0; detent < detents; detent++) {
			deluge::ui::scenes::services::turn_notes(
			    deluge::ports::note_edits(), deluge::gui::ui::shared_note_edit_session(), {&span, 1},
			    deluge::project::NoteParamChange{.param = param, .offset = offset});
		}
		cancel_popups();
	};

	// A velocity turn on the held note
	actionLogger.deleteAllLogs();
	const int32_t velocity = row()->notes()[0].velocity;
	const int32_t delta = velocity > 100 ? -5 : 5;
	turn_notes(deluge::project::NoteParam::VELOCITY, delta);
	check(row()->notes()[0].velocity == velocity + delta, "note velocity: the held note's velocity changes");
	check(newest_step_by_edits(), "note velocity: the step holds the Edit's inverse, no note snapshot of the engine's");
	revert_checked(BEFORE, false, false);
	check(row()->notes()[0].velocity == velocity, "note velocity: undone");
	revert_checked(AFTER, false, false);
	check(row()->notes()[0].velocity == velocity + delta, "note velocity: redone");

	revert_checked(BEFORE, false, false);

	// A held turn of several changing detents: one step, its inverse merged, one undo back to before the turn
	actionLogger.deleteAllLogs();
	turn_notes(deluge::project::NoteParam::VELOCITY, delta / 5, 4);
	check(row()->notes()[0].velocity == velocity + 3 * (delta / 5), "note velocity run: three detents change it");
	check(undo_steps() == 1, "note velocity run: one step");
	const Action* run = actionLogger.firstAction[BEFORE];
	int32_t records = 0;
	for (const Consequence* c = run != nullptr ? run->firstConsequence : nullptr; c != nullptr; c = c->next) {
		records++;
	}
	check(records == 1, "note velocity run: the turns' inverses merged into one");
	revert_checked(BEFORE, false, false);
	check(row()->notes()[0].velocity == velocity, "note velocity run: one undo back to before the turn");

	// No step can open (the arrangement records): the turn is refused, nothing changed
	actionLogger.deleteAllLogs();
	const RecordingMode recording = playbackHandler.recording;
	playbackHandler.recording = RecordingMode::ARRANGEMENT;
	turn_notes(deluge::project::NoteParam::VELOCITY, delta);
	playbackHandler.recording = recording;
	check(row()->notes()[0].velocity == velocity, "note velocity: refused when no step can open");

	// A probability turn on the held note
	actionLogger.deleteAllLogs();
	const int32_t probability = row()->notes()[0].probability;
	turn_notes(deluge::project::NoteParam::PROBABILITY, (probability & 127) > 10 ? -1 : 1);
	const int32_t turned = row()->notes()[0].probability;
	check(turned != probability, "note probability: the held note's probability changes");
	check(newest_step_by_edits(),
	      "note probability: the step holds the Edit's inverse, no note snapshot of the engine's");
	revert_checked(BEFORE, false, false);
	check(row()->notes()[0].probability == probability, "note probability: undone");
	revert_checked(AFTER, false, false);
	check(row()->notes()[0].probability == turned, "note probability: redone");

	// A row's probability: the default and every note; undo brings both back
	actionLogger.deleteAllLogs();
	const uint8_t row_default = row()->note_defaults().probability;
	const std::vector<int32_t> note_probabilities = [&] {
		std::vector<int32_t> values;
		for (Note& note : row()->write_notes()) {
			values.push_back(note.probability);
		}
		return values;
	}();
	const deluge::project::RowParamChange row_turn{.param = deluge::project::RowParam::PROBABILITY,
	                                               .offset = (row_default & 127) > 10 ? -1 : 1};
	cancel_popups();
	deluge::ui::scenes::services::turn_row(deluge::ports::note_edits(), deluge::gui::ui::shared_note_edit_session(),
	                                       *address, row_turn);
	deluge::ui::scenes::services::turn_row(deluge::ports::note_edits(), deluge::gui::ui::shared_note_edit_session(),
	                                       *address, row_turn);
	cancel_popups();
	const uint8_t row_turned = row()->note_defaults().probability;
	check(row_turned != row_default, "row probability: the row's default changes");
	bool every = true;
	for (Note& note : row()->write_notes()) {
		every = every && note.probability == row_turned;
	}
	check(every, "row probability: every note takes the row's value");
	check(newest_step_by_edits(),
	      "row probability: the step holds the Edit's inverse, no note snapshot of the engine's");
	revert_checked(BEFORE, false, false);
	check(row()->note_defaults().probability == row_default, "row probability: undo restores the row's default");
	bool restored = std::ssize(row()->notes()) == std::ssize(note_probabilities);
	for (int32_t i = 0; restored && i < std::ssize(note_probabilities); i++) {
		restored = row()->notes()[i].probability == note_probabilities[i];
	}
	check(restored, "row probability: undo restores its notes");
	revert_checked(AFTER, false, false);
	check(row()->note_defaults().probability == row_turned, "row probability: redone");

	// A row value on a pitch with no row: the row is made in the step, and undo takes it away
	int16_t pitch = -1;
	for (int16_t y = 0; y < 128; y++) {
		if (clip->getNoteRowForYNote(y) == nullptr) {
			pitch = y;
			break;
		}
	}
	if (pitch >= 0) {
		actionLogger.deleteAllLogs();
		const deluge::project::PitchRow at{.clip = address->clip, .pitch = pitch};
		const deluge::project::RowParamChange up{.param = deluge::project::RowParam::PROBABILITY, .offset = -1};
		cancel_popups();
		deluge::ui::scenes::services::turn_row(deluge::ports::note_edits(), deluge::gui::ui::shared_note_edit_session(),
		                                       at, up);
		deluge::ui::scenes::services::turn_row(deluge::ports::note_edits(), deluge::gui::ui::shared_note_edit_session(),
		                                       at, up);
		deluge::ui::scenes::services::turn_row(deluge::ports::note_edits(), deluge::gui::ui::shared_note_edit_session(),
		                                       at,
		                                       up); // a further turn, on the row the last one made
		cancel_popups();
		check(clip->getNoteRowForYNote(pitch) != nullptr, "pitch row value: the row is made");
		check(undo_steps() == 1, "pitch row value: the run is one step");
		check(newest_step_by_edits(), "pitch row value: the step holds the Edit's inverse, no record of the engine's");
		revert_checked(BEFORE, false, false);
		check(clip->getNoteRowForYNote(pitch) == nullptr, "pitch row value: undo takes the made row away");
		revert_checked(AFTER, false, false);
		check(clip->getNoteRowForYNote(pitch) != nullptr, "pitch row value: redo makes it again");
		revert_checked(BEFORE, false, false);
	}
	actionLogger.deleteAllLogs();
}

/// The mute pad, through the view's port, on a melodic row and on a kit row: one step of an Edit's inverse, undone and
/// redone exactly.
void rowMuteTarget(Song* song) {
	bool any = false;
	for (Clip* cl : song->live.clips.session_clips) {
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::AUDIO
		    || !clipIsAddressable(static_cast<InstrumentClip*>(cl))) {
			continue;
		}
		auto* clip = static_cast<InstrumentClip*>(cl);
		const bool kit = clip->output->type == OutputType::KIT;
		NoteRow* found = nullptr;
		for (NoteRow& row : clip->noteRows) {
			if (!row.notes().empty() && (!kit || row.drum != nullptr)) {
				found = &row;
				break;
			}
		}
		const std::optional<deluge::project::NoteRowAddress> address =
		    found != nullptr ? deluge::bridge::address_of(*clip, *found) : std::nullopt;
		if (!address) {
			continue;
		}
		any = true;
		const char* const what = kit ? "kit row mute" : "row mute";
		std::fprintf(io.out, "# target %s\n", what);
		song->setCurrentClip(clip);
		const auto muted = [&] { return clip->find_row(address->row)->muted(); };
		const bool was = muted();
		actionLogger.deleteAllLogs();
		deluge::ports::press_row_mute_pad(*address);
		check(muted() != was, (std::string{what} + ": the row's mute flips").c_str());
		check(newest_step_by_edits(),
		      (std::string{what} + ": the step holds the Edit's inverse, no mute record of the engine's").c_str());
		revert_checked(BEFORE, false, false);
		check(muted() == was, (std::string{what} + ": undone").c_str());
		revert_checked(AFTER, false, false);
		check(muted() != was, (std::string{what} + ": redone").c_str());
		revert_checked(BEFORE, false, false);
		actionLogger.deleteAllLogs();
		if (kit) {
			break;
		}
	}
	if (!any) {
		std::fprintf(io.out, "# no-row-mute\n");
	}
}

/// Quantize turns as the device drives them (the tempo encoder, pressed, in the quantize mode): two turns are one step,
/// each from the run's oldest notes, so +3 then +3 lands where one +6 does; one undo goes back to before the run.
void quantizeRunTarget(Song* song) {
	int32_t index = -1;
	InstrumentClip* clip = melodic_clip_with_notes(song, &index);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-quantize-run\n");
		return;
	}
	const std::optional<deluge::project::NoteRowAddress> address =
	    deluge::bridge::address_of(*clip, clip->noteRows[index]);
	NoteRow* first = &clip->noteRows[index];
	if (!address || first->notes()[1].pos - first->notes()[0].pos <= 40) {
		std::fprintf(io.out, "# no-quantize-run\n");
		return;
	}
	std::fprintf(io.out, "# target quantize-run\n");
	song->setCurrentClip(clip);
	const auto row = [&] { return clip->find_row(address->row); };
	first->write_notes()[0].pos += 20; // a note off the grid
	// A quantize-all run as the tempo encoder's gesture makes it: each turn quantizes every row at the run's amount
	// so far, from no amount, one column of the clip's zoom being the grid
	const auto turns = [&](std::initializer_list<int8_t> offsets) {
		const deluge::ui::scenes::timeline::TimelineState timeline = deluge::ports::song_clip_timeline();
		const auto square = static_cast<uint32_t>(timeline.pos_from_square(1) - timeline.pos_from_square(0));
		int8_t amount = 0;
		for (const int8_t offset : offsets) {
			amount = static_cast<int8_t>(amount + offset);
			(void)deluge::ports::quantize({.clip_id = clip->id()}, std::nullopt, amount, square);
		}
	};

	actionLogger.deleteAllLogs();
	const std::vector<int32_t> original = notePositions(row());
	turns({3, 3});
	const std::vector<int32_t> after = notePositions(row());
	check(after != original, "quantize run: the notes move");
	check(undo_steps() == 1, "quantize run: two turns are one step");
	check(newest_step_by_edits(), "quantize run: the step holds Edits' inverses, no note snapshot of the engine's");
	revert_checked(BEFORE, false, false);
	check(notePositions(row()) == original, "quantize run: one undo goes back to before the run");
	revert_checked(AFTER, false, false);
	check(notePositions(row()) == after, "quantize run: redo to its end");
	revert_checked(BEFORE, false, false);

	actionLogger.deleteAllLogs();
	turns({6});
	check(notePositions(row()) == after, "quantize run: +3 then +3 lands where one +6 does");
	revert_checked(BEFORE, false, false);
	actionLogger.deleteAllLogs();
}

/// Every row's notes by y, for comparing a clip before and after an edit across its rows.
std::map<int32_t, std::vector<int32_t>> notes_by_y(InstrumentClip* clip) {
	std::map<int32_t, std::vector<int32_t>> out;
	for (NoteRow& row : clip->noteRows) {
		if (!row.notes().empty()) {
			out[row.y()] = notePositions(&row);
		}
	}
	return out;
}

/// The screen transpose: the notes on screen move one step up into other rows, as one step of an Edit's inverse; undo
/// puts every row back, redo moves them again. A destination row holding a note off screen keeps it through both.
void transposeScreenTarget(Song* song) {
	int32_t index = -1;
	InstrumentClip* clip = melodic_clip_with_notes(song, &index);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-transpose-screen\n");
		return;
	}
	std::fprintf(io.out, "# target transpose-screen\n");
	song->setCurrentClip(clip);
	// A note off screen on the row the first row's notes go to: a destination that is not also a source
	const int32_t width = static_cast<int32_t>(song->persistentView.xZoom[NAVIGATION_CLIP]) * kDisplayWidth;
	const int32_t start = song->persistentView.xScroll[NAVIGATION_CLIP];
	const int32_t off_screen = start + width;
	if (off_screen + 24 < clip->loopLength()) {
		const int32_t y = clip->noteRows[index].y();
		const deluge::music::Key& key = song->project.scale.key;
		const int32_t anchor = clip->getDisplayAnchorYNote(y, song);
		const int32_t to = (clip->in_scale_mode()
		                        ? key.step_in_key(anchor, deluge::music::Direction::Up, deluge::music::Wrap::None)
		                        : key.step_chromatic(anchor, deluge::music::Direction::Up, deluge::music::Wrap::None))
		                   + (y - anchor);
		if (NoteRow* dest = clip->getNoteRowForYNote(to); dest == nullptr || dest->notes().empty()) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* stack = song->setupModelStackWithCurrentClip(memory);
			ModelStackWithNoteRow* with_row = clip->getOrCreateNoteRowForYNote(to, stack);
			if (with_row != nullptr && with_row->getNoteRowAllowNull() != nullptr) {
				with_row->getNoteRowAllowNull()->attemptNoteAdd(off_screen, 12, 64, 20, deluge::project::kIteranceOff,
				                                                0, with_row);
			}
		}
	}
	actionLogger.deleteAllLogs();
	const auto before = notes_by_y(clip);
	const int32_t screen_start = song->persistentView.xScroll[NAVIGATION_CLIP];
	(void)deluge::ports::transpose_screen(
	    {.clip_id = clip->id()}, screen_start,
	    screen_start + static_cast<int32_t>(song->persistentView.xZoom[NAVIGATION_CLIP] * kDisplayWidth), 1, false);
	const auto after = notes_by_y(clip);
	if (after == before) {
		std::fprintf(io.out, "# no-transpose-screen: nothing on screen moves\n"); // no note on screen, or out of range
		return;
	}
	check(newest_step_by_edits(),
	      "transpose screen: the step holds the Edit's inverse, no note record of the engine's");
	revert_checked(BEFORE, false, false);
	check(notes_by_y(clip) == before, "transpose screen: undo puts every row back");
	revert_checked(AFTER, false, false);
	check(notes_by_y(clip) == after, "transpose screen: redo moves them again");
	revert_checked(BEFORE, false, false);
	actionLogger.deleteAllLogs();
}

/// Pad presses on the clip view, as the device makes them: a note added by a press and release, removed by another, a
/// tail drawn by holding it and pressing a later square, and the note extended into an empty square with X held. Each
/// is one step of Edits' inverses, undone and redone exactly.
void padEntryTarget(Song* song) {
	int32_t index = -1;
	InstrumentClip* clip = melodic_clip_with_notes(song, &index);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-pad-entry\n");
		return;
	}
	song->setCurrentClip(clip);
	const std::optional<deluge::ports::view::RootKind> root = deluge::ui::scenes::spec::app_root_kind();
	// Opened as the firmware opens it, so its scene shows the clip
	deluge::app::change_root(deluge::ui::scenes::root_kind::kInstrumentClip);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = song->setupModelStackWithCurrentClip(memory);
	// A shown row with notes, and two empty squares side by side after a gap
	int32_t y = -1;
	int32_t x = -1;
	for (int32_t row_y = 0; row_y < kDisplayHeight && x < 0; row_y++) {
		ModelStackWithNoteRow* with_row = clip->getNoteRowOnScreen(row_y, stack);
		NoteRow* row = with_row->getNoteRowAllowNull();
		if (row == nullptr || row->notes().empty() || !clip->allowNoteTails(with_row)
		    || deluge::ports::host_ports()
		           .clip_rows->rows_on_screen(deluge::project::ClipAddress{.clip_id = clip->id()}, clip->yScroll)[row_y]
		           ->hidden) {
			continue; // a row showing accidentals routes a press to their rows
		}
		for (int32_t square = 0; square + 2 < kDisplayWidth; square++) {
			const auto empty = [&](int32_t at) {
				const int32_t start = deluge::ports::song_clip_timeline().pos_from_square(at);
				const int32_t width = deluge::ports::square_width(at, with_row->getLoopLength());
				const auto kind =
				    deluge::edits::classify_square(*row, with_row->getLoopLength(), start, width, true).kind;
				return width > 0 && start + width <= with_row->getLoopLength()
				       && (kind == deluge::edits::SquareKind::EXTENDABLE || kind == deluge::edits::SquareKind::EMPTY);
			};
			if (empty(square) && empty(square + 1) && empty(square + 2)) {
				y = row_y;
				x = square;
				break;
			}
		}
	}
	if (x < 0) {
		std::fprintf(io.out, "# no-pad-entry: no shown row with three empty squares\n");
		if (root) {
			deluge::app::seat_root(*root);
		}
		return;
	}
	std::fprintf(io.out, "# target pad-entry\n");
	// The board's input, through the ui pass, and the tick the clip root's scene takes it on.
	const auto press = [&](int32_t at, bool on) { deluge::harness::guestPad(at, y, on ? 64 : 0); };
	const auto x_button = [&](bool on) { deluge::harness::guestButton(deluge::ui::shell::ButtonId::XEnc, on); };
	const auto later = [] { AudioEngine::audioSampleTimer += 44100; }; // a second passes: a held press is held
	const auto check_step = [&](const char* what, const std::map<int32_t, std::vector<int32_t>>& before) {
		const auto after = notes_by_y(clip);
		check(after != before, (std::string{what} + ": the notes change").c_str());
		check(newest_step_by_edits(), (std::string{what} + ": the step holds Edits' inverses, no note record").c_str());
		revert_checked(BEFORE, false, false);
		check(notes_by_y(clip) == before, (std::string{what} + ": undone").c_str());
		revert_checked(AFTER, false, false);
		check(notes_by_y(clip) == after, (std::string{what} + ": redone").c_str());
	};
	const auto lengths = [&] {
		std::vector<int32_t> out;
		NoteRow* row = clip->getNoteRowOnScreen(y, stack)->getNoteRowAllowNull();
		for (int32_t i = 0; row != nullptr && i < std::ssize(row->notes()); i++) {
			out.push_back(row->notes()[i].length);
		}
		return out;
	};

	// A press and release on an empty square: a note
	actionLogger.deleteAllLogs();
	auto before = notes_by_y(clip);
	press(x, true);
	press(x, false);
	check_step("pad add", before);

	// A tap on it again: removed
	actionLogger.deleteAllLogs();
	before = notes_by_y(clip);
	press(x, true);
	press(x, false);
	check_step("pad delete", before);
	revert_checked(BEFORE, false, false); // the note back for the tail

	// Held, then a later square pressed: its tail drawn to there
	actionLogger.deleteAllLogs();
	const std::vector<int32_t> short_lengths = lengths();
	press(x, true);
	later();
	press(x + 2, true);
	press(x + 2, false);
	press(x, false);
	check(lengths() != short_lengths, "pad tail: the note's length changes");
	check(newest_step_by_edits(), "pad tail: the step holds Edits' inverses, no note record");
	revert_checked(BEFORE, false, false);
	check(lengths() == short_lengths, "pad tail: undone");

	// X held on the empty square after it: the note extended into the square
	actionLogger.deleteAllLogs();
	x_button(true);
	press(x + 1, true);
	x_button(false);
	press(x + 1, false);
	check(lengths().size() == short_lengths.size(), "pad extend: no note added");
	check(lengths() != short_lengths, "pad extend: the note's length changes");
	check(newest_step_by_edits(), "pad extend: the step holds Edits' inverses, no note record");
	revert_checked(BEFORE, false, false);
	check(lengths() == short_lengths, "pad extend: undone");
	revert_checked(BEFORE, false, false); // and the note added first
	actionLogger.deleteAllLogs();
	if (root) {
		deluge::app::seat_root(*root);
	}
}

/// A note placed through the clip grid's NoteWrites port on a pitch with no row: the row made, the note placed, one
/// step; undo drops the row with the note, and redo makes it again.
void notePlaceTarget(Song* song) {
	int32_t index = -1;
	InstrumentClip* clip = melodic_clip_with_notes(song, &index);
	int16_t pitch = -1;
	for (int16_t p = 0; clip != nullptr && p < 128; p++) {
		if (clip->getNoteRowForYNote(p) == nullptr) {
			pitch = p;
			break;
		}
	}
	if (pitch < 0) {
		std::fprintf(io.out, "# no-note-place\n");
		return;
	}
	std::fprintf(io.out, "# target note-place\n");
	song->setCurrentClip(clip);
	actionLogger.deleteAllLogs();
	const deluge::project::PitchRow at{.clip = deluge::project::ClipId{clip->id()}, .pitch = pitch};
	const auto placed = deluge::ports::note_writes().place(at, 0, 24);
	check(placed.has_value(), "note place: placed");
	check(clip->getNoteRowForYNote(pitch) != nullptr, "note place: the row made");
	check(newest_step_by_edits(), "note place: the step holds Edits' inverses, no note record");
	revert_checked(BEFORE, false, false);
	NoteRow* row = clip->getNoteRowForYNote(pitch);
	check(row == nullptr, "note place: undo drops the row it made with the note");
	revert_checked(AFTER, false, false);
	row = clip->getNoteRowForYNote(pitch);
	check(row != nullptr && row->notes().size() == 1, "note place: redo places it again");
	actionLogger.deleteAllLogs();
}

/// A clip's shortening run as the length gesture applies it (apply_clip_length, as ClipView's shift + horizontal does):
/// two turns are one step whose undo restores every note and own row length any turn trimmed or reset, the second's
/// included; a lengthening right after resumes the run, bringing them back without a step.
void clipLengthRunTarget(Song* song) {
	int32_t index = -1;
	InstrumentClip* clip = melodic_clip_with_notes(song, &index);
	if (clip == nullptr || clip->loopLength() < 96 || clip->wrapEditing) {
		std::fprintf(io.out, "# no-clip-length-run\n");
		return;
	}
	std::fprintf(io.out, "# target clip-length-run\n");
	song->setCurrentClip(clip);
	const int32_t length = clip->loopLength();
	// A row whose last note the second turn trims, and an empty row whose own length the second turn reaches (made
	// after the first is named: a made row moves the others)
	// (a row with its own length is not trimmed by the clip's)
	index = -1;
	for (int32_t r = 0; r < std::ssize(clip->noteRows) && index < 0; r++) {
		if (clip->noteRows[r].loopLengthIfIndependent() == 0 && clip->noteRows[r].row_id()) {
			index = r;
		}
	}
	if (index < 0) {
		std::fprintf(io.out, "# no-clip-length-run: no row following the clip's length\n");
		return;
	}
	const deluge::project::NoteRowId trimmed_id = *clip->noteRows[index].row_id();
	int16_t free_y = -1;
	for (int16_t y = 0; y < 128 && free_y < 0; y++) {
		if (clip->getNoteRowForYNote(y) == nullptr) {
			free_y = y;
		}
	}
	NoteRow* own = free_y >= 0 ? clip->make_row_at(free_y) : nullptr;
	if (own == nullptr) {
		std::fprintf(io.out, "# no-clip-length-run: no row\n");
		return;
	}
	own->setLoopLengthIfIndependent(length / 2);
	const deluge::project::NoteRowId own_id = *own->row_id();
	// And a row whose own length is the first turn's: that turn resets it, the second trims its note. A redo of the run
	// must replay both, though the run's final length alone reaches neither
	int16_t mid_y = -1;
	for (int16_t y = static_cast<int16_t>(free_y + 1); y < 128 && mid_y < 0; y++) {
		if (clip->getNoteRowForYNote(y) == nullptr) {
			mid_y = y;
		}
	}
	NoteRow* mid = mid_y >= 0 ? clip->make_row_at(mid_y) : nullptr;
	if (mid == nullptr) {
		std::fprintf(io.out, "# no-clip-length-run: no second row\n");
		return;
	}
	mid->setLoopLengthIfIndependent(length * 7 / 8);
	const deluge::project::NoteRowId mid_id = *mid->row_id();
	NoteRow* trimmed = clip->find_row(trimmed_id);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* with_row = deluge::bridge::row_stack_of(memory, *song, *clip, *trimmed);
	const int32_t late = length * 3 / 4;
	{
		NoteRow* m = clip->find_row(mid_id);
		alignas(ModelStackWithAutoParam) char mid_memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* mid_stack = deluge::bridge::row_stack_of(mid_memory, *song, *clip, *m);
		check(mid_stack != nullptr && m->attemptNoteAdd(late, 1, 64, 20, deluge::project::kIteranceOff, 0, mid_stack),
		      "clip length run: a note on the row the first turn resets");
	}
	const bool added =
	    with_row != nullptr && trimmed->attemptNoteAdd(late, 1, 64, 20, deluge::project::kIteranceOff, 0, with_row);
	const auto row = [&](deluge::project::NoteRowId id) { return clip->find_row(id); };
	const auto has_late = [&] { return noteAtPos(row(trimmed_id), late); };
	const auto own_length = [&] { return row(own_id) != nullptr ? row(own_id)->loopLengthIfIndependent() : -1; };
	const auto turn = [&](int32_t to) {
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::SetClipLength edit{*deluge::edits::clipAddressFor(*clip), static_cast<uint32_t>(to)};
		check(
		    deluge::edits::apply_clip_length(ctx, edit, deluge::project::ClipId{clip->id()}, static_cast<uint32_t>(to))
		        == Error::NONE,
		    "clip length run: a turn applies");
	};
	check(added && has_late(), "clip length run: a note in the clip's last quarter");
	actionLogger.deleteAllLogs();
	keepMainSaturationLane(*clip);
	turn(length * 7 / 8);
	check(keepsMainSaturationLane(*clip), "clip length: a length change frees nothing until the save");
	clip->forgetStaleTimedMainKeys(); // as a save does before it writes the param set
	check(!keepsMainSaturationLane(*clip), "clip length: a length change forgets main's timed saturation lane");
	revert_checked(BEFORE, false, false);

	// Two shortening turns: the second trims the note and resets the row's own length
	actionLogger.deleteAllLogs();
	turn(length * 7 / 8);
	turn(length / 2);
	check(undo_steps() == 1, "clip length run: two shortening turns are one step");
	check(newest_step_by_edits(), "clip length run: the step holds the Edit's inverse, no length or note record");
	check(!has_late(), "clip length run: the note is trimmed");
	check(own_length() == 0, "clip length run: the row's own length is reset");
	const auto mid_state = [&] {
		NoteRow* m = row(mid_id);
		return std::pair{m != nullptr ? m->loopLengthIfIndependent() : -1, m != nullptr && noteAtPos(m, late)};
	};
	check(mid_state() == std::pair{0, false}, "clip length run: the first turn resets the row, the second trims it");
	revert_checked(BEFORE, false, false);
	check(clip->loopLength() == length, "clip length run: undo restores the length");
	check(has_late(), "clip length run: undo restores the note the second turn trimmed");
	check(own_length() == length / 2, "clip length run: undo restores the row's own length");
	check(mid_state() == std::pair{length * 7 / 8, true},
	      "clip length run: undo restores the row the first turn reset");
	revert_checked(AFTER, false, false);
	check(!has_late() && clip->loopLength() == length / 2, "clip length run: redo shortens again");
	check(mid_state() == std::pair{0, false}, "clip length run: redo replays the run, the first turn's reset included");
	revert_checked(BEFORE, false, false);

	// A lengthening right after a shortening resumes the run: what it trimmed comes back, no step left
	actionLogger.deleteAllLogs();
	turn(length / 2);
	turn(length);
	check(clip->loopLength() == length, "clip length resume: the length is back");
	check(has_late(), "clip length resume: the trimmed note is back");
	check(own_length() == length / 2, "clip length resume: the row's own length is back");
	check(undo_steps() == 0, "clip length resume: no step is left");

	actionLogger.deleteAllLogs();
	if (NoteRow* r = row(trimmed_id)) {
		alignas(ModelStackWithAutoParam) char again[MODEL_STACK_MAX_SIZE];
		if (ModelStackWithNoteRow* s = deluge::bridge::row_stack_of(again, *song, *clip, *r)) {
			r->deleteNoteByPos(s, late);
		}
	}
	for (const deluge::project::NoteRowId made : {own_id, mid_id}) {
		int32_t place = 0;
		if (clip->find_row(made, &place) != nullptr) {
			(void)clip->detachNoteRowAtIndex(place);
		}
	}
}

/// Whether the newest step holds an Edit's inverse: recorded notes and lengths are Edits' inverses (beside the take's
/// start records, param snapshots, tempo, and an audio sample's record).
bool newest_step_by_recording_edits() {
	const Action* step = actionLogger.firstAction[BEFORE];
	if (step == nullptr) {
		return false;
	}
	for (const Consequence* c = step->firstConsequence; c != nullptr; c = c->next) {
		if (c->type == Consequence::CONSEQUENCE_EDIT) {
			return true;
		}
	}
	return false;
}

/// Every note of every row of @p clip as (row y, pos, length, velocity, lift, probability), and the clip's length:
/// what a recording write changes.
struct TakeState {
	int32_t length = 0;
	std::vector<std::array<int32_t, 6>> notes;
	bool operator==(const TakeState&) const = default;
};
TakeState take_state(Clip* clip) {
	TakeState state{.length = clip->loopLength()};
	if (clip->type == ClipType::INSTRUMENT) {
		auto* ic = static_cast<InstrumentClip*>(clip);
		for (int32_t r = 0; r < std::ssize(ic->noteRows); r++) {
			for (Note& note : ic->noteRows[r].write_notes()) {
				state.notes.push_back({ic->getNoteRowId(&ic->noteRows[r], r), note.pos, note.length, note.velocity,
				                       note.lift, note.probability});
			}
		}
	}
	return state;
}

/// A synth clip of its own, empty and recording linearly from the song's start: the take the recording legs write.
/// The song plays (its ticks held: this driver has no render) with recording NORMAL. Null when the song has no synth
/// track or the take does not begin.
InstrumentClip* start_take(Song* song, int16_t early_note = -1, bool begin = true) {
	Clip* source = nullptr;
	int32_t at = -1;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips); c++) {
		Clip* clip = song->live.clips.session_clips[c];
		if (clip->type == ClipType::INSTRUMENT && clip->output != nullptr && clip->output->type == OutputType::SYNTH
		    && clip->output->id() && !clip->getCurrentlyRecordingLinearly() && clip != song->getSyncScalingClip()) {
			source = clip;
			at = c;
			break;
		}
	}
	if (source == nullptr) {
		return nullptr;
	}
	deluge::edits::Context ctx{*song, song->project};
	deluge::edits::AddClip add{deluge::project::TrackId{source->output->id().value_or(0)},
	                           deluge::model::ClipList::Session, at + 1, deluge::project::ClipId{source->id()}};
	if (deluge::edits::apply(ctx, add, nullptr) != Error::NONE || !add.id()) {
		return nullptr;
	}
	Clip* empty = song->clipForId(std::to_underlying(*add.id()));
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song, empty);
	empty->clear(nullptr, stack, true, true);
	empty->armedForRecording = begin;
	source->activeIfNoSolo = false;
	empty->activeIfNoSolo = true;
	(void)empty->output->setActiveClip(stack);
	actionLogger.deleteAllLogs();
	song->setCurrentClip(empty);
	playbackHandler.recording = RecordingMode::NORMAL;
	if (early_note >= 0) {
		// struck just before the start: the start lands it
		static_cast<MelodicInstrument*>(empty->output)->earlyNotes[early_note] = {.velocity = 80,
		                                                                          .still_active = false};
	}
	playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
	if (!begin) {
		empty->armedForRecording = true;
		return empty->getCurrentlyRecordingLinearly() ? nullptr : static_cast<InstrumentClip*>(empty);
	}
	if (!empty->getCurrentlyRecordingLinearly()) {
		return nullptr;
	}
	return static_cast<InstrumentClip*>(empty);
}

/// Ends the take start_take made: playback stopped, the clip removed.
void end_take(Song* song, Clip* clip) {
	if (playbackHandler.playbackState) {
		playbackHandler.endPlayback();
	}
	playbackHandler.recording = RecordingMode::OFF;
	actionLogger.deleteAllLogs();
	if (clip != nullptr && song->clipForId(clip->id()) != nullptr) {
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::RemoveClip remove{deluge::project::ClipId{clip->id()}};
		(void)deluge::edits::apply(ctx, remove, nullptr);
	}
}

/// A note recorded live at @p pos (the take's play position set there: this driver has no render to move it).
void live_on(Song* song, InstrumentClip* clip, int32_t note, int32_t pos, bool mpe = false) {
	clip->lastProcessedPos = pos;
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song, clip);
	deluge::model::live_note::NoteOn on{.velocity = 90};
	if (mpe) {
		on.mpe = {1000, -2000, 3000};
		on.record_mpe = true;
	}
	(void)deluge::model::live_note::melodic_on(*stack, *static_cast<MelodicInstrument*>(clip->output), note, on, true);
}

/// The live note @p note ended at @p pos.
void live_off(Song* song, InstrumentClip* clip, int32_t note, int32_t pos) {
	clip->lastProcessedPos = pos;
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song, clip);
	deluge::model::live_note::melodic_off(*stack, *static_cast<MelodicInstrument*>(clip->output), note, 64, true);
}

/// One undo of the take's step brings back @p before, and a redo @p after.
void check_take_undo(const char* what, Clip* clip, const TakeState& before, const TakeState& after) {
	check(after != before, (std::string{what} + ": the write changes the take").c_str());
	revert_checked(BEFORE, false, false);
	check(take_state(clip) == before, (std::string{what} + ": one undo brings the take back").c_str());
	revert_checked(AFTER, false, false);
	check(take_state(clip) == after, (std::string{what} + ": redo writes it again").c_str());
}

/// What the render has written that it must not, counted so far: undo calls, and model records outside the allowed
/// sites (a take's length and an overdub's basics).
struct RenderWrites {
	uint32_t undo_calls = 0;
	uint32_t undo_closes = 0;
	uint32_t rows = deluge::render_model_writes(deluge::ModelWriteSite::ROW_RECORD);
	uint32_t mints = deluge::render_model_writes(deluge::ModelWriteSite::TOPOLOGY_MINT);
	uint32_t clip_lists = deluge::renderStructuralEdits(deluge::StructuralContainer::CLIP_ARRAY);
	RenderWrites() {
#if ALPHA_OR_BETA_VERSION
		undo_calls = deluge::modulation::renderUndoCalls;
		undo_closes = deluge::modulation::renderUndoCloses;
#endif
	}
	/// @return Whether the render made no undo call since @p before.
	[[nodiscard]] bool undo_same(const RenderWrites& before) const {
		return undo_calls == before.undo_calls && undo_closes == before.undo_closes;
	}
	/// @return Whether the render wrote no model record outside the allowed sites since @p before.
	[[nodiscard]] bool model_same(const RenderWrites& before) const {
		return rows == before.rows && mints == before.mints && clip_lists == before.clip_lists;
	}
};

/// Checks the render made no undo call and wrote no model record but the allowed ones since @p before: @p what
/// names the leg.
void check_render_writes(const char* what, const RenderWrites& before) {
	const RenderWrites now;
	check(now.undo_same(before), (std::string{what} + ": the render makes no undo call").c_str());
	check(now.model_same(before), (std::string{what} + ": the render writes no other model record").c_str());
}

/// Live notes recorded into a linear take, one with its expression: one step, undone and redone exactly.
void liveNoteTarget(Song* song) {
	InstrumentClip* clip = start_take(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-live-note-take\n");
		end_take(song, clip);
		return;
	}
	std::fprintf(io.out, "# target live-note\n");
	const TakeState before = take_state(clip);
	live_on(song, clip, 60, 0);
	live_off(song, clip, 60, 24);
	live_on(song, clip, 64, 48, /*mpe=*/true);
	live_off(song, clip, 64, 60);
	live_on(song, clip, 60, 72);
	live_off(song, clip, 60, 90);
	const TakeState after = take_state(clip);
	check(newest_step_by_recording_edits(), "live notes: the step holds Edits' inverses, no legacy note record");
	check_take_undo("live notes", clip, before, after);
	end_take(song, clip);
}

/// A linear take stopped early (the instant stop: SHIFT on its pad), which trims it to where it is: undone and redone
/// exactly, the trimmed notes and the length.
void instantStopTarget(Song* song) {
	InstrumentClip* clip = start_take(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-instant-stop-take\n");
		end_take(song, clip);
		return;
	}
	std::fprintf(io.out, "# target instant-stop\n");
	// The take, the stop and a note-off after it all in the take's one step, as on the device
	const TakeState before = take_state(clip);
	live_on(song, clip, 60, 0);
	live_off(song, clip, 60, 24);
	live_on(song, clip, 62, 48); // trimmed away by the stop
	live_on(song, clip, 64, 30); // held across the stop
	clip->lastProcessedPos = 36;
	int32_t index = song->live.clips.session_clips.getIndexForClip(clip);
	session.toggleClipStatus(clip, &index, /*doInstant=*/true, 0);
	live_off(song, clip, 64, 34);
	const TakeState after = take_state(clip);
	check(after.length == 37, "instant stop: the take is trimmed to where it is");
	check(newest_step_by_recording_edits(), "instant stop: the step holds Edits' inverses, no legacy record");
	check_take_undo("instant stop", clip, before, after);
	end_take(song, clip);
}

/// A take run past its loop end, extended there (on the render), with a note before the extend and one past the old
/// end after it: undo and redo of the take bring back every note and the length, in either direction.
void autoExtendTarget(Song* song) {
	InstrumentClip* clip = start_take(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-auto-extend-take\n");
		end_take(song, clip);
		return;
	}
	std::fprintf(io.out, "# target auto-extend\n");
	const TakeState before = take_state(clip);
	const int32_t length = clip->loopLength();
	live_on(song, clip, 60, length / 4);
	live_off(song, clip, 60, length / 4 + 12);
	clip->lastProcessedPos = length;
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song, clip);
	AudioEngine::audioSampleTimer += 2000;
	const RenderWrites render_before;
	deluge::memory::noteRenderBlock(true);
	clip->processCurrentPos(stack, 0); // at the loop end: posReachedEnd, as the render reaches it
	deluge::memory::noteRenderBlock(false);
	check_render_writes("auto extend", render_before);
	deluge::modulation::commitBeforeJob(*song);
	check(clip->loopLength() > length, "auto extend: the take is extended at its end");
	live_on(song, clip, 62, length + 24);
	live_off(song, clip, 62, length + 36);
	const TakeState after = take_state(clip);
	check_take_undo("auto extend", clip, before, after);
	end_take(song, clip);
}

/// A take launched to its end (on the render) with a note quantized past its end, and a pending overdub below it to
/// take that note: the note moves to the overdub's start. Undone, the overdub goes and then the take comes back
/// without the note; redone, the take, then the overdub, holding the note.
void pastEndMoveLeg(Song* song) {
	InstrumentClip* clip = start_take(song);
	if (clip == nullptr) {
		return;
	}
	std::fprintf(io.out, "# target past-end-move\n");
	const TakeState before = take_state(clip);
	const int32_t length = clip->loopLength();
	live_on(song, clip, 60, 0);
	live_off(song, clip, 60, 12);
	{
		// A note quantized forward to the take's end, as recordNoteOn lands one struck just before it
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song, clip);
		ModelStackWithNoteRow* with_row = clip->getNoteRowForYNote(60, stack);
		static_cast<void>(deluge::edits::record_note_on(*song, *clip, *with_row->getNoteRow(), length, 90, false));
		check(with_row->getNoteRow()->notes().first_at_or_after(length) < std::ssize(with_row->getNoteRow()->notes()),
		      "past-end move: a note recorded at the take's end");
	}
	int32_t index = song->live.clips.session_clips.getIndexForClip(clip);
	Clip* overdub = song->createPendingNextOverdubBelowClip(clip, index, OverDubType::ContinuousLayering);
	if (overdub == nullptr || overdub == clip) {
		std::fprintf(io.out, "# past-end move: no pending overdub in this song\n");
		end_take(song, clip);
		return;
	}
	const uint32_t overdub_id = overdub->id();
	const TakeState after_notes = take_state(clip);
	clip->armState = ArmState::ON_NORMAL;
	clip->lastProcessedPos = length;
	AudioEngine::audioSampleTimer += 2000;
	const RenderWrites render_before;
	deluge::memory::noteRenderBlock(true);
	session.doLaunch(false); // the take ends, the overdub launches
	deluge::memory::noteRenderBlock(false);
	check_render_writes("past-end move", render_before);
	deluge::modulation::commitBeforeJob(*song);
	const TakeState after = take_state(clip);
	check(after.notes.size() + 1 == after_notes.notes.size(), "past-end move: the note leaves the take");
	Clip* moved_to = song->clipForId(overdub_id);
	const TakeState overdub_after = moved_to != nullptr ? take_state(moved_to) : TakeState{};
	check(overdub_after.notes.size() == 1 && overdub_after.notes[0][1] == 0,
	      "past-end move: the overdub holds the note at its start");
	revert_checked(BEFORE, false, false); // the overdub's start
	check(song->clipForId(overdub_id) == nullptr, "past-end move: undone, the overdub goes");
	revert_checked(BEFORE, false, false); // the take
	check(take_state(clip) == before, "past-end move: undone, the take comes back");
	revert_checked(AFTER, false, false);
	check(take_state(clip) == after, "past-end move: redone, the take without the note");
	revert_checked(AFTER, false, false);
	moved_to = song->clipForId(overdub_id);
	check(moved_to != nullptr && take_state(moved_to) == overdub_after,
	      "past-end move: redone, the overdub holds the note again");
	end_take(song, moved_to);
	end_take(song, clip);
}

/// A take finished (on the render) with a note still held: the note lengthened to the take's end; undone and redone
/// exactly.
void finishMoveTarget(Song* song) {
	InstrumentClip* clip = start_take(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-finish-take\n");
		end_take(song, clip);
		return;
	}
	std::fprintf(io.out, "# target finish\n");
	const TakeState before = take_state(clip);
	const int32_t length = clip->loopLength();
	live_on(song, clip, 60, length - 24); // held: no note-off
	clip->lastProcessedPos = length;
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song, clip);
	AudioEngine::audioSampleTimer += 2000;
	const int32_t allocations_before = deluge::memory::audioTierAllocations();
	const RenderWrites render_before;
	deluge::memory::noteRenderBlock(true);
	clip->finishLinearRecording(stack, nullptr, 0);
	deluge::memory::noteRenderBlock(false);
	const int32_t render_allocations = deluge::memory::audioTierAllocations() - allocations_before;
	check_render_writes("finish", render_before);
	check(render_allocations == 0, "finish: the render allocates nothing");
	deluge::modulation::commitBeforeJob(*song); // the drain lands the finish's notes
	const TakeState after = take_state(clip);
	if (after.notes.size() != 1 || after.notes[0][2] != 24) {
		std::fprintf(io.out, "# finish: this song's held note is not lengthened\n");
	}
	check_take_undo("finish", clip, before, after);
	end_take(song, clip);

	pastEndMoveLeg(song);
}

/// A take begun with early notes (struck just before its start): they land at its start, undone and redone with it.
void earlyNotesTarget(Song* song) {
	InstrumentClip* clip = start_take(song, /*early_note=*/67);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-early-notes-take\n");
		end_take(song, clip);
		return;
	}
	std::fprintf(io.out, "# target early-notes\n");
	const TakeState after = take_state(clip);
	check(!after.notes.empty(), "early notes: the start lands the note struck before it");
	revert_checked(BEFORE, false, false);
	check(take_state(clip).notes.empty(), "early notes: undo takes it away with the start");
	revert_checked(AFTER, false, false);
	check(take_state(clip) == after, "early notes: redo brings it back");
	end_take(song, clip);
}

/// A take begun on the render with an early note struck in the count-in (on a pitch the take has no row for): the note
/// lands at its start, and one undo takes it away with the start.
void earlyNotesRenderTarget(Song* song) {
	// Only where a take begins at all: the start below is forced, which a song that begins none would refuse
	InstrumentClip* clip = start_take(song);
	end_take(song, clip);
	clip = clip != nullptr ? start_take(song, /*early_note=*/-1, /*begin=*/false) : nullptr;
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-early-render-take\n");
		end_take(song, clip);
		return;
	}
	std::fprintf(io.out, "# target early-notes-render\n");
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song, clip);
	int32_t pitch = 40; // one the take has no row for
	while (pitch < 120 && clip->getNoteRowForYNote(pitch) != nullptr) {
		pitch++;
	}
	deluge::model::live_note::NoteOn on{.velocity = 80, .in_count_in = true};
	(void)deluge::model::live_note::melodic_on(*stack, *static_cast<MelodicInstrument*>(clip->output), pitch, on, true);
	const TakeState before = take_state(clip);
	AudioEngine::audioSampleTimer += 2000;
	// The pass end hands the take's clip over and the block's top takes it, before the block reads it
	song->live.rows.settle(*song);
	const RenderWrites render_before;
	bool new_output = false;
	deluge::memory::noteRenderBlock(true);
	const bool begun = clip->opportunityToBeginSessionLinearRecording(stack, &new_output, 0);
	deluge::memory::noteRenderBlock(false);
	check_render_writes("early notes at a render start", render_before);
	deluge::modulation::commitBeforeJob(*song);
	check(begun, "early notes at a render start: the take begins");
	const TakeState after = take_state(clip);
	check(after.notes.size() == 1 && after.notes[0][1] == 0, "early notes at a render start: the note at its start");
	revert_checked(BEFORE, false, false);
	check(take_state(clip).notes.empty(), "early notes at a render start: undo takes it away with the start");
	revert_checked(AFTER, false, false);
	check(take_state(clip) == after, "early notes at a render start: redo brings it back");
	end_take(song, clip);
}

/// A take extended at its end (on the render), then a note on a new row past the old end, then stopped at once short of
/// the extend's end: undone, the take is back as it began; redone, as it was stopped.
void extendThenStopTarget(Song* song) {
	InstrumentClip* clip = start_take(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-extend-stop-take\n");
		end_take(song, clip);
		return;
	}
	std::fprintf(io.out, "# target extend-then-stop\n");
	const TakeState before = take_state(clip);
	const int32_t length = clip->loopLength();
	live_on(song, clip, 60, length / 4);
	live_off(song, clip, 60, length / 4 + 12);
	clip->lastProcessedPos = length;
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song, clip);
	AudioEngine::audioSampleTimer += 2000;
	deluge::memory::noteRenderBlock(true);
	clip->processCurrentPos(stack, 0); // the loop end: extended
	deluge::memory::noteRenderBlock(false);
	deluge::modulation::commitBeforeJob(*song);
	check(clip->loopLength() > length, "extend then stop: the take is extended");
	live_on(song, clip, 65, length + 40); // a new row, trimmed away by the stop
	live_off(song, clip, 65, length + 48);
	clip->lastProcessedPos = length + 30;
	int32_t index = song->live.clips.session_clips.getIndexForClip(clip);
	session.toggleClipStatus(clip, &index, /*doInstant=*/true, 0);
	const TakeState after = take_state(clip);
	check(after.length == length + 31, "extend then stop: the take is trimmed to where it is");
	check_take_undo("extend then stop", clip, before, after);
	end_take(song, clip);
}

/// A note held across the take's loop-end extend and ended after it, and a reversed take whose note-off wraps past the
/// start: each undone and redone exactly with the take.
void heldAndReversedTarget(Song* song) {
	InstrumentClip* clip = start_take(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-held-take\n");
		end_take(song, clip);
		return;
	}
	std::fprintf(io.out, "# target held-across-extend\n");
	const int32_t length = clip->loopLength();
	TakeState before = take_state(clip);
	live_on(song, clip, 60, length - 12); // held at the loop's end
	clip->lastProcessedPos = length;
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song, clip);
	AudioEngine::audioSampleTimer += 2000;
	deluge::memory::noteRenderBlock(true);
	clip->processCurrentPos(stack, 0); // the loop end: extended
	deluge::memory::noteRenderBlock(false);
	deluge::modulation::commitBeforeJob(*song);
	live_off(song, clip, 60, length + 12); // ended after the extend
	check_take_undo("held across extend", clip, before, take_state(clip));
	end_take(song, clip);

	clip = start_take(song);
	if (clip == nullptr) {
		return;
	}
	std::fprintf(io.out, "# target reversed-wrap\n");
	clip->currentlyPlayingReversed = true;
	before = take_state(clip);
	live_on(song, clip, 62, 12);
	live_off(song, clip, 62, clip->loopLength() - 12); // the play position has passed the start: a wrap
	live_on(song, clip, 64, 48);
	live_off(song, clip, 64, 36);
	check_take_undo("reversed take", clip, before, take_state(clip));
	clip->currentlyPlayingReversed = false;
	end_take(song, clip);
}

/// A take's change noted on the render (an extend), then the next pass begun on the render (a launch, which starts a
/// pending overdub) before the drain: the extend's inverse lands in the take's step, the overdub's start in its own.
/// With @p small_budget, the budget drops every step it may as the overdub's step opens: the take's, still waiting for
/// the drain, is not one of them.
void pass_race_leg(Song* song, bool small_budget) {
	// The check's text, named for the variant: no allocation, which the driver's allocator may refuse mid-leg
#define RACE_CHECK(text) (small_budget ? "pass race, small budget: " text : "pass race: " text)
	/// Puts the budget back however the leg ends.
	struct BudgetReset {
		BudgetReset() = default;
		BudgetReset(const BudgetReset&) = delete;
		BudgetReset& operator=(const BudgetReset&) = delete;
		~BudgetReset() { actionLogger.reset_budget_for_test(); }
	} const budget_reset;
	InstrumentClip* clip = start_take(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-pass-race-take\n");
		end_take(song, clip);
		return;
	}
	const TakeState before = take_state(clip);
	const int32_t length = clip->loopLength();
	live_on(song, clip, 60, length / 4);
	live_off(song, clip, 60, length / 4 + 12);
	int32_t index = song->live.clips.session_clips.getIndexForClip(clip);
	Clip* overdub = song->createPendingNextOverdubBelowClip(clip, index, OverDubType::ContinuousLayering);
	if (overdub == nullptr || overdub == clip) {
		std::fprintf(io.out, "# pass race: no pending overdub in this song\n");
		end_take(song, clip);
		return;
	}
	std::fprintf(io.out, small_budget ? "# target pass-race-small-budget\n" : "# target pass-race\n");
	const uint32_t overdub_id = overdub->id();
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song, clip);
	clip->lastProcessedPos = length;
	AudioEngine::audioSampleTimer += 2000;
	deluge::memory::noteRenderBlock(true);
	clip->processCurrentPos(stack, 0); // the loop end: extended, noted for the drain
	deluge::memory::noteRenderBlock(false);
	const int32_t extended = clip->playback_length(); // the render's: the record's lands at the drain
	check(extended > length, RACE_CHECK("the take is extended at its end"));
	clip->armState = ArmState::ON_NORMAL;
	clip->lastProcessedPos = extended;
	AudioEngine::audioSampleTimer += 2000;
	deluge::memory::noteRenderBlock(true);
	session.doLaunch(false); // the take ends, the overdub begins: the next pass, before the drain
	deluge::memory::noteRenderBlock(false);
	if (small_budget) {
		actionLogger.set_budget_for_test(1);
	}
	{
		// The overdub's length recorded on the interaction tier before the drain, as the instant stop records it: the
		// overdub's pass
		deluge::edits::Context ctx{*song, song->project};
		const Clip* recording = song->clipForId(overdub_id);
		check(deluge::edits::set_recorded_length(ctx, deluge::project::ClipId{overdub_id},
		                                         static_cast<uint32_t>(recording->loopLength() + 96))
		          == Error::NONE,
		      RACE_CHECK("the overdub's length recorded"));
	}
	deluge::modulation::commitBeforeJob(*song);
	const TakeState after = take_state(clip);
	const TakeState overdub_after = take_state(song->clipForId(overdub_id));
	check(undo_steps() == 2, RACE_CHECK("the take's step and the overdub's"));
	revert_checked(BEFORE, false, false);
	check(song->clipForId(overdub_id) == nullptr, RACE_CHECK("undone, the overdub goes"));
	check(clip->loopLength() == extended, RACE_CHECK("undone, the overdub's step holds no extend of the take's"));
	revert_checked(BEFORE, false, false);
	check(take_state(clip) == before, RACE_CHECK("undone, the take comes back, its extend with it"));
	revert_checked(AFTER, false, false);
	check(take_state(clip) == after, RACE_CHECK("redone, the take"));
	revert_checked(AFTER, false, false);
	Clip* redone = song->clipForId(overdub_id);
	check(redone != nullptr, RACE_CHECK("redone, the overdub"));
	check(redone != nullptr && take_state(redone) == overdub_after, RACE_CHECK("redone, the overdub's note"));
	end_take(song, redone);
	end_take(song, clip);
}
#undef RACE_CHECK

void passRaceTarget(Song* song) {
	pass_race_leg(song, /*small_budget=*/false);
	pass_race_leg(song, /*small_budget=*/true);
}

/// A take recording across a change of root view is one step: the step keeps the view it began in.
void passViewChangeTarget(Song* song) {
	InstrumentClip* clip = start_take(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-pass-view-change-take\n");
		end_take(song, clip);
		return;
	}
	std::fprintf(io.out, "# target pass-view-change\n");
	const deluge::ports::view::RootKind root =
	    deluge::ui::scenes::spec::app_root_kind().value_or(deluge::ui::scenes::root_kind::kInstrumentClip);
	const deluge::ports::view::RootKind other = root == deluge::ui::scenes::root_kind::kInstrumentClip
	                                                ? deluge::ui::scenes::root_kind::kSession
	                                                : deluge::ui::scenes::root_kind::kInstrumentClip;
	const TakeState before = take_state(clip);
	live_on(song, clip, 60, 0);
	live_off(song, clip, 60, 24);
	deluge::app::seat_root(other);
	live_on(song, clip, 64, 48);
	live_off(song, clip, 64, 60);
	deluge::app::seat_root(root);
	check(undo_steps() == 1, "pass view change: one step across the change of view");
	revert_checked(BEFORE, false, false);
	check(take_state(clip) == before, "pass view change: one undo brings the take back");
	end_take(song, clip);
}

/// A take, a note-row edit of the take's notes, and the take again: three steps, the history linear. Undone all and
/// redone all, every note comes back.
void passGestureTarget(Song* song) {
	InstrumentClip* clip = start_take(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-pass-gesture-take\n");
		end_take(song, clip);
		return;
	}
	std::fprintf(io.out, "# target pass-gesture\n");
	const TakeState before = take_state(clip);
	live_on(song, clip, 60, 0);
	live_off(song, clip, 60, 24);
	live_on(song, clip, 62, 48);
	live_off(song, clip, 62, 60);
	{
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song, clip);
		ModelStackWithNoteRow* with_row = clip->getNoteRowForYNote(62, stack);
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::RemoveNote remove{address_or_none(*with_row), 48};
		check(apply_checked(ctx, remove, kNoteStep) == Error::NONE, "pass gesture: the note-row edit applies");
	}
	live_on(song, clip, 64, 72);
	live_off(song, clip, 64, 84);
	const TakeState after = take_state(clip);
	check(undo_steps() == 3, "pass gesture: the take, the edit and the take again are three steps");
	for (int i = 0; i < 3; i++) {
		revert_checked(BEFORE, false, false);
	}
	check(take_state(clip) == before, "pass gesture: undone all, the take is empty again");
	for (int i = 0; i < 3; i++) {
		revert_checked(AFTER, false, false);
	}
	check(take_state(clip) == after, "pass gesture: redone all, every note comes back");
	end_take(song, clip);
}

/// A take with record switched off and on again through the record button: two passes, two steps.
void passRecordOffTarget(Song* song) {
	InstrumentClip* clip = start_take(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-pass-record-off-take\n");
		end_take(song, clip);
		return;
	}
	std::fprintf(io.out, "# target pass-record-off\n");
	live_on(song, clip, 60, 0);
	live_off(song, clip, 60, 24);
	const TakeState first = take_state(clip);
	playbackHandler.recordButtonPressed(); // off
	check(playbackHandler.recording == RecordingMode::OFF, "pass record off: the button switches record off");
	playbackHandler.recordButtonPressed(); // on again
	check(playbackHandler.recording == RecordingMode::NORMAL, "pass record off: and on again");
	live_on(song, clip, 64, 48);
	live_off(song, clip, 64, 60);
	check(undo_steps() == 2, "pass record off: a step for each pass");
	revert_checked(BEFORE, false, false);
	check(take_state(clip) == first, "pass record off: one undo takes back the second pass only");
	end_take(song, clip);
}

/// An audio take aborted with nothing else recording switches record off: that ends the pass, so a take armed again
/// is one of its own.
void passAbortRecordOffTarget(Song* song) {
	InstrumentClip* clip = start_take(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-pass-abort-record-off-take\n");
		end_take(song, clip);
		return;
	}
	live_on(song, clip, 60, 0);
	live_off(song, clip, 60, 24);
	{
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song, clip);
		clip->finishLinearRecording(stack, nullptr, 0); // nothing records linearly now
	}
	deluge::modulation::commitBeforeJob(*song);
	if (clip->getCurrentlyRecordingLinearly() || playbackHandler.recording != RecordingMode::NORMAL) {
		std::fprintf(io.out, "# pass abort record off: the take did not finish\n");
		end_take(song, clip);
		return;
	}
	std::fprintf(io.out, "# target pass-abort-record-off\n");
	const deluge::playback::RecordingPass before = deluge::playback::current_pass();
	session.justAbortedSomeLinearRecording();
	if (playbackHandler.recording != RecordingMode::OFF) {
		std::fprintf(io.out, "# pass abort record off: another clip of this song still records\n");
		end_take(song, clip);
		return;
	}
	check(deluge::playback::current_pass() != before, "pass abort record off: the pass ends");
	end_take(song, clip);
}

/// A long take under a small budget, its step the newest throughout: older steps are dropped, the take's never. (An
/// open step behind a newer one under the budget is the race leg's small-budget variant.)
constexpr deluge::edits::StepOpening kTempoStep{.type = ActionType::TEMPO_CHANGE,
                                                .addition = ActionAddition::NOT_ALLOWED};

/// @return The song's settings as set.
const deluge::project::SongSettings& settings_of(const Song& song) {
	return *song.project.settings.get();
}

/// @return The song's tempo as set, in samples per timer tick (UQ32.32).
uint64_t tick_of(const Song& song) {
	return settings_of(song).samples_per_timer_tick_big;
}

/// @brief A tempo of @p samples samples per timer tick, as one edit in @p opening.
Error apply_tempo(double samples, deluge::edits::StepOpening opening) {
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetSongSettings edit{[samples](Song& each) { each.setTempoFromNumSamples(samples); }};
	return deluge::edits::apply(ctx, edit, opening);
}

/// @brief A swing of @p amount, as one edit in @p opening.
Error apply_swing(int8_t amount, deluge::edits::StepOpening opening) {
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetSongSettings edit{[amount](Song& each) { each.setSwingAmount(amount); }};
	return deluge::edits::apply(ctx, edit, opening);
}

/// @return Whether the clock plays the song's settings as set: the current song's, with nothing playing on its own.
bool clock_follows(const Song& song) {
	return playbackHandler.clock() == deluge::playback::ClockTiming::of(settings_of(song));
}

void passBudgetTarget(Song* song) {
	InstrumentClip* clip = start_take(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-pass-budget-take\n");
		end_take(song, clip);
		return;
	}
	std::fprintf(io.out, "# target pass-budget\n");
	/// Puts the budget back however the leg ends.
	struct BudgetReset {
		BudgetReset() = default;
		BudgetReset(const BudgetReset&) = delete;
		BudgetReset& operator=(const BudgetReset&) = delete;
		~BudgetReset() { actionLogger.reset_budget_for_test(); }
	} const budget_reset;
	check(apply_tempo(static_cast<double>(tick_of(*song) >> 32) + 2.0, kTempoStep) == Error::NONE,
	      "pass budget: an older step");
	const TakeState before = take_state(clip);
	actionLogger.set_budget_for_test(1);
	for (int32_t n = 0; n < 24; n++) {
		live_on(song, clip, 48 + (n % 24), n * 12);
		live_off(song, clip, 48 + (n % 24), (n * 12) + 6);
		actionLogger.enforce_budget();
	}
	const TakeState after = take_state(clip);
	check(undo_steps() == 1, "pass budget: the older step is dropped, the take's kept");
	check_take_undo("pass budget", clip, before, after);
	end_take(song, clip);
}

/// A step holding only a clip's recording start, no longer the newest (a later pass's step in front of it): the
/// clip's take aborted, its step goes and the later one stays. Built directly: aborts are audio-only.
void passAbortTarget(Song* song) {
	Clip* aborted = nullptr;
	Clip* later_clip = nullptr;
	for (Clip* clip : song->live.clips.session_clips) {
		(aborted == nullptr ? aborted : later_clip) = clip;
		if (later_clip != nullptr) {
			break;
		}
	}
	if (later_clip == nullptr) {
		std::fprintf(io.out, "# no-pass-abort-clips\n");
		return;
	}
	std::fprintf(io.out, "# target pass-abort\n");
	actionLogger.deleteAllLogs();
	const auto start_step = [](Clip& clip) {
		deluge::playback::begin_pass(); // each start its own pass
		Action* step = actionLogger.step_for(ActionType::RECORD, StepOwner{deluge::playback::current_pass()});
		if (step != nullptr) {
			(void)step->add_fact(deluge::edits::TakeBegan{deluge::project::ClipId{clip.id()}});
		}
		return step;
	};
	const Action* aborted_step = start_step(*aborted);
	const Action* later_step = start_step(*later_clip);
	check(aborted_step != nullptr && later_step != nullptr, "pass abort: both steps open");
	actionLogger.drop_step_of_start_only(deluge::project::ClipId{aborted->id()});
	check(undo_steps() == 1, "pass abort: the aborted take's step goes");
	check(actionLogger.firstAction[BEFORE] == later_step, "pass abort: the later step stays");
	actionLogger.deleteAllLogs();
}

/// A run of turns on one row is one undo step, which undoes the whole run; a run back at its start keeps its step (a
/// gesture may take its turns back itself); another row's turn is a step of its own; a length run lengthened again
/// brings back the notes it trimmed.
void noteRunTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	int32_t first = -1;
	int32_t second = -1;
	for (Clip* cl : song->live.clips.session_clips) {
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT
		    || cl->output->type == OutputType::AUDIO || !clipIsAddressable(static_cast<InstrumentClip*>(cl))) {
			continue;
		}
		auto* ic = static_cast<InstrumentClip*>(cl);
		first = -1;
		second = -1;
		for (int32_t r = 0; r < std::ssize(ic->noteRows); r++) {
			if (ic->noteRows[r].notes().size() >= 2) {
				(first < 0 ? first : second) = r;
				if (second >= 0) {
					break;
				}
			}
		}
		if (first >= 0) {
			clip = ic;
			break;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-note-run\n");
		return;
	}
	std::fprintf(io.out, "# target note-run\n");
	song->setCurrentClip(clip);
	NoteRow* row = &clip->noteRows[first];
	const std::vector<int32_t> before = notePositions(row);
	const int32_t count = std::ssize(row->notes());

	// Three turns up: one step; undo back to before the run; redo to its end
	actionLogger.deleteAllLogs();
	for (int32_t turn = 1; turn <= 3; turn++) {
		turn_euclidean(song, clip, row, first, count + turn);
	}
	const std::vector<int32_t> after = notePositions(row);
	check(undo_steps() == 1, "euclidean run: three turns are one step");
	check(newest_step_by_edits(), "euclidean run: the step holds the Edit's inverse, no note snapshot of the engine's");
	revert_checked(BEFORE, false, false);
	check(notePositions(row) == before, "euclidean run: one undo returns the row to before the run");
	revert_checked(AFTER, false, false);
	check(notePositions(row) == after, "euclidean run: redo returns it to the run's end");

	// A turn and its opposite: one step, whose undo leaves the row as it was (which turns take earlier ones back is
	// the gesture's)
	actionLogger.deleteAllLogs();
	revert_checked(BEFORE, false, false); // nothing to undo: the logs are empty
	const std::vector<int32_t> start = notePositions(row);
	turn_euclidean(song, clip, row, first, std::ssize(row->notes()) + 1);
	turn_euclidean(song, clip, row, first, std::ssize(row->notes()) - 1);
	check(undo_steps() == 1, "euclidean run: a turn and its opposite keep their step");
	check(notePositions(row) == start, "euclidean run: and the row as it was");
	revert_checked(BEFORE, false, false);
	check(undo_steps() == 0 && notePositions(row) == start, "euclidean run: whose undo leaves the row as it was");

	// Another row's turn is a step of its own
	if (second >= 0) {
		NoteRow* other = &clip->noteRows[second];
		actionLogger.deleteAllLogs();
		turn_euclidean(song, clip, row, first, std::ssize(row->notes()) + 1);
		turn_euclidean(song, clip, other, second, std::ssize(other->notes()) + 1);
		check(undo_steps() == 2, "euclidean run: another row's turn is a step of its own");
		revert_checked(BEFORE, false, false);
		revert_checked(BEFORE, false, false);
	}

	// A rotation run: two rotations one step, undone together; a rotation and its opposite keep their step, whose undo
	// changes nothing
	actionLogger.deleteAllLogs();
	const std::vector<int32_t> unrotated = notePositions(row);
	turn_shift(song, clip, row, first, 3);
	turn_shift(song, clip, row, first, 3);
	check(undo_steps() == 1, "rotation run: two rotations are one step");
	revert_checked(BEFORE, false, false);
	check(notePositions(row) == unrotated, "rotation run: one undo undoes both");
	actionLogger.deleteAllLogs();
	turn_shift(song, clip, row, first, 3);
	turn_shift(song, clip, row, first, -3);
	check(undo_steps() == 1, "rotation run: a rotation and its opposite keep their step");
	check(notePositions(row) == unrotated, "rotation run: and the row as it was");
	revert_checked(BEFORE, false, false);
	check(undo_steps() == 0 && notePositions(row) == unrotated, "rotation run: whose undo leaves the row as it was");

	// Repeat runs are one square's: square A up, then square B (made 2 first, as setup) down is not A's run back
	{
		const int32_t a = row->notes()[0].pos;
		const int32_t b = row->notes()[1].pos;
		const int32_t width = (b - a) / 2;
		const int32_t widthB = 8;
		if (width >= 4) {
			turn_repeat(song, clip, row, first, b, widthB, 2);
			actionLogger.deleteAllLogs();
			turn_repeat(song, clip, row, first, a, width, 2);
			turn_repeat(song, clip, row, first, b, widthB, 1);
			check(notes_in(row, a, width) == 2, "repeat run: a turn on another square does not undo this square's");
			check(undo_steps() == 2, "repeat run: each square's turns are a step of their own");
			actionLogger.deleteAllLogs();
		}
	}

	// A length run: shorter twice (trimming), then longer once, brings back what the second turn trimmed
	actionLogger.deleteAllLogs();
	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithNoteRow* ms =
	    setupModelStackWithTimelineCounter(mem, song, clip)->addNoteRow(clip->getNoteRowId(row, first), row);
	const int32_t length = ms->getLoopLength();
	const std::vector<int32_t> whole = notePositions(row);
	turn_length(song, clip, row, first, length * 3 / 4);
	turn_length(song, clip, row, first, length / 2);
	turn_length(song, clip, row, first, length * 3 / 4);
	std::vector<int32_t> expected;
	for (const int32_t pos : whole) {
		if (pos < length * 3 / 4) {
			expected.push_back(pos);
		}
	}
	check(notePositions(row) == expected, "length run: lengthening again brings back the notes the run trimmed");
	check(undo_steps() == 1, "length run: one step");
	revert_checked(BEFORE, false, false);
	check(notePositions(row) == whole, "length run: one undo returns the row whole");
	actionLogger.deleteAllLogs();

	// A length run lengthened and turned back to its start keeps its step, whose undo changes nothing
	turn_length(song, clip, row, first, length + length / 4);
	turn_length(song, clip, row, first, length);
	check(undo_steps() == 1, "length run: a turn and its opposite keep their step");
	check(notePositions(row) == whole, "length run: and the row as it was");
	revert_checked(BEFORE, false, false);
	check(undo_steps() == 0 && notePositions(row) == whole, "length run: whose undo leaves the row as it was");
	actionLogger.deleteAllLogs();
	song->setCurrentClip(nullptr);
}

// Every note row with notes, as the song was read: main's note locks kept on it survive a save while its notes are as
// read (the fingerprint taken at read equals the one taken from the engine's notes, whatever the read normalised), and
// are forgotten once a note's value changes.
void mainNoteLocksTarget(Song* song) {
	int32_t rows = 0;
	for (Clip* cl : song->live.clips.session_clips) {
		if (cl->type != ClipType::INSTRUMENT) {
			continue;
		}
		for (NoteRow& row : static_cast<InstrumentClip*>(cl)->noteRows) {
			if (row.notes().empty() || row.docNoteRow_ == nullptr) {
				continue;
			}
			rows++;
			row.docNoteRow_->extras.keep("noteLocks", deluge::serialization::Value::make_text("0x0000000000000001"));
			row.forgetStaleMainKeys();
			check(row.docNoteRow_->extras.holds("noteLocks"), "main note locks: kept on a row whose notes are as read");
			Note& first = row.write_notes()[0];
			const int32_t velocity = first.velocity;
			first.velocity = static_cast<uint8_t>(velocity == 64 ? 65 : 64);
			row.forgetStaleMainKeys();
			check(!row.docNoteRow_->extras.holds("noteLocks"), "main note locks: forgotten once a note changed");
			first.velocity = static_cast<uint8_t>(velocity);
		}
	}
	std::fprintf(io.out, "# main note locks: %d rows\n", rows);
}

// Shift a whole clip horizontally via ShiftClip, undo/redo (position restoration is the invariant). The
// clip-tier twin of shiftTarget; exercises ClipAddress + clipAddressFor.
void clipShiftTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	NoteRow* noteRow = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT
		    || cl->output->type == OutputType::AUDIO) {
			continue;
		}
		if (!deluge::edits::clipAddressFor(*cl).has_value()) {
			continue;
		}
		auto* ic = (InstrumentClip*)cl;
		for (int32_t r = 0; r < std::ssize(ic->noteRows); r++) {
			if (!ic->noteRows[r].notes().empty()) {
				clip = ic;
				noteRow = &ic->noteRows[r];
				break;
			}
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-addressable-clip-with-notes-for-shift\n");
		return;
	}
	std::fprintf(io.out, "# target clip-shift\n");
	song->setCurrentClip(clip);

	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithTimelineCounter* ms = setupModelStackWithTimelineCounter(mem, song, clip);

	std::vector<int32_t> before = notePositions(noteRow);
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	keepMainSaturationLane(*clip);
	deluge::edits::ShiftClip edit{deluge::edits::clipAddressFor(*clip).value_or(deluge::project::ClipAddress{}),
	                              /*shiftAmount=*/3, /*shiftAutomation=*/false, /*shiftSequenceAndMPE=*/true};
	check(apply_checked(ctx, edit,
	                    deluge::edits::StepOpening{.type = ActionType::CLIP_HORIZONTAL_SHIFT,
	                                               .addition = ActionAddition::ALLOWED,
	                                               .join_same_scope_only = true})
	          == Error::NONE,
	      "clip-shift: apply succeeds");
	checkLanesPublished(__LINE__);
	check(edit.shifted(), "clip-shift: the engine reported a shift");
	check(keepsMainSaturationLane(*clip), "clip-shift: a shift that leaves the automation keeps main's lane");
	check(notePositions(noteRow) != before, "clip-shift: note positions changed");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(notePositions(noteRow) == before, "clip-shift: undo restores positions");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(notePositions(noteRow) != before, "clip-shift: redo re-applies");

	// A run shifted and shifted back keeps its step, whose undo leaves the clip as it was
	actionLogger.deleteAllLogs();
	const std::vector<int32_t> start = notePositions(noteRow);
	for (const int32_t amount : {3, -3}) {
		deluge::edits::ShiftClip turn{*deluge::edits::clipAddressFor(*clip), amount, false, true};
		(void)apply_checked(ctx, turn,
		                    deluge::edits::StepOpening{.type = ActionType::CLIP_HORIZONTAL_SHIFT,
		                                               .addition = ActionAddition::ALLOWED,
		                                               .join_same_scope_only = true});
	}
	check(undo_steps() == 1, "clip-shift run: a shift and its opposite keep their step");
	check(notePositions(noteRow) == start, "clip-shift run: and the clip as it was");
	revert_checked(BEFORE, false, false);
	check(undo_steps() == 0 && notePositions(noteRow) == start, "clip-shift run: whose undo leaves the clip as it was");
	actionLogger.deleteAllLogs();

	// A shift that moves the automation forgets main's lane, which did not move with it
	deluge::edits::ShiftClip with_lanes{*deluge::edits::clipAddressFor(*clip), 3, true, true};
	(void)apply_checked(ctx, with_lanes,
	                    deluge::edits::StepOpening{.type = ActionType::CLIP_HORIZONTAL_SHIFT,
	                                               .addition = ActionAddition::ALLOWED,
	                                               .join_same_scope_only = true});
	check(!keepsMainSaturationLane(*clip), "clip-shift: a shift with the automation forgets main's timed lane");
	revert_checked(BEFORE, false, false);
	actionLogger.deleteAllLogs();

	song->setCurrentClip(nullptr);
}

// Total notes across every row of an instrument clip.
int32_t totalNotes(InstrumentClip* ic) {
	int32_t total = 0;
	for (int32_t r = 0; r < std::ssize(ic->noteRows); r++) {
		total += std::ssize(ic->noteRows[r].notes());
	}
	return total;
}

constexpr deluge::edits::StepOpening kClearStep{.type = ActionType::CLIP_CLEAR,
                                                .addition = ActionAddition::NOT_ALLOWED};

// Clear a whole clip via ClearClip, undo/redo (note count 0 after clear, restored after undo).
void clipClearTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT
		    || cl->output->type == OutputType::AUDIO) {
			continue;
		}
		if (!deluge::edits::clipAddressFor(*cl).has_value()) {
			continue;
		}
		auto* ic = (InstrumentClip*)cl;
		if (totalNotes(ic) > 0) {
			clip = ic;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-addressable-clip-with-notes-for-clear\n");
		return;
	}
	std::fprintf(io.out, "# target clip-clear\n");
	song->setCurrentClip(clip); // clear's undo Consequences resolve the clip via getCurrentClip()

	int32_t before = totalNotes(clip);
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::ClearClip edit{*deluge::edits::clipAddressFor(*clip), /*clearAutomation=*/true,
	                              /*clearSequenceAndMPE=*/true};
	check(apply_checked(ctx, edit, kClearStep) == Error::NONE, "clip-clear: apply succeeds");
	checkLanesPublished(__LINE__);
	check(totalNotes(clip) == 0, "clip-clear: all notes cleared");
	check(newest_step_by_edits(), "clip-clear: the step holds the Edit's inverse and param records, no note record");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(totalNotes(clip) == before, "clip-clear: undo restores the notes");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(totalNotes(clip) == 0, "clip-clear: redo re-clears");
	revert_checked(BEFORE, false, false);

	// An overwriting paste's area clear and its paste: one step, one undo back
	actionLogger.deleteAllLogs();
	const int32_t width = clip->loopLength() / 2;
	Action* step = actionLogger.getNewAction(ActionType::NOTES_PASTE, ActionAddition::NOT_ALLOWED);
	deluge::edits::ClearArea area{*deluge::edits::clipAddressFor(*clip), 0, width};
	check(apply_checked(ctx, area, step) == Error::NONE, "paste-clear: the area clear applies");
	const int32_t cleared = totalNotes(clip);
	check(cleared < before || before == 0, "paste-clear: notes in the area go");
	check(newest_step_by_edits(), "paste-clear: the step holds the Edit's inverse, no note record");
	revert_checked(BEFORE, false, false);
	check(totalNotes(clip) == before, "paste-clear: undo restores the notes the clear removed");
	revert_checked(AFTER, false, false);
	check(totalNotes(clip) == cleared, "paste-clear: redo clears them again");
	revert_checked(BEFORE, false, false);
	actionLogger.deleteAllLogs();

	// A drum's overwriting paste: its row's area cleared, then the paste into the cleared area, one step; one undo back
	{
		NoteRow* row = nullptr;
		for (NoteRow& r : clip->noteRows) {
			if (r.notes().size() >= 2) {
				row = &r;
				break;
			}
		}
		const std::optional<deluge::project::NoteRowAddress> address =
		    row != nullptr ? deluge::bridge::address_of(*clip, *row) : std::nullopt;
		if (address) {
			const std::vector<int32_t> original = notePositions(row);
			actionLogger.deleteAllLogs();
			Action* paste_step = actionLogger.getNewAction(ActionType::NOTES_PASTE, ActionAddition::NOT_ALLOWED);
			deluge::edits::ClearRowArea clear_row{*address, 0, clip->loopLength()};
			check(apply_checked(ctx, clear_row, paste_step) == Error::NONE,
			      "drum paste-clear: the row's area clear applies");
			check(clip->find_row(address->row)->notes().empty(), "drum paste-clear: the row's notes in the area go");
			Note copied;
			copied.pos = 0;
			copied.length = 1;
			copied.velocity = static_cast<uint8_t>(64);
			copied.probability = static_cast<uint8_t>(deluge::project::kProbabilityValueCount);
			deluge::edits::PasteNoteRow paste{*address, {&copied, 1}, 1.0f, 0, clip->loopLength()};
			check(apply_checked(ctx, paste, paste_step) == Error::NONE, "drum paste-clear: the paste applies");
			check(newest_step_by_edits(), "drum paste-clear: the step holds Edits' inverses, no note record");
			revert_checked(BEFORE, false, false);
			check(notePositions(clip->find_row(address->row)) == original,
			      "drum paste-clear: one undo restores the row as it was");
			actionLogger.deleteAllLogs();
		}
	}

	// An audio clip's clear: its sample goes, and undo brings it back
	for (Clip* cl : song->live.clips.session_clips) {
		if (cl->type != ClipType::AUDIO) {
			continue;
		}
		auto* audio = static_cast<AudioClip*>(cl);
		std::fprintf(io.out, "# target audio-clip-clear\n");
		const AudioFile* file = audio->sampleHolder.audioFile; // the harness's songs load none: then no sample check
		deluge::edits::ClearClip clear{*deluge::edits::clipAddressFor(*audio), /*clearAutomation=*/true,
		                               /*clearSequenceAndMPE=*/true};
		check(apply_checked(ctx, clear, kClearStep) == Error::NONE, "audio-clip-clear: apply succeeds");
		check(audio->sampleHolder.audioFile == nullptr, "audio-clip-clear: the sample goes");
		check(actionLogger.firstAction[BEFORE] != nullptr, "audio-clip-clear: an undo step, its inverse never null");
		check(newest_step_by_edits_or_audio(), "audio-clip-clear: the step holds Edits and the clip's own records");
		revert_checked(BEFORE, false, false);
		check(audio->sampleHolder.audioFile == file, "audio-clip-clear: undo brings the sample back");
		actionLogger.deleteAllLogs();
		break;
	}

	song->setCurrentClip(nullptr);
}

// Double a clip's length (duplicating content) via MultiplyClip, undo/redo.
void clipMultiplyTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT
		    || cl->output->type == OutputType::AUDIO) {
			continue;
		}
		if (!deluge::edits::clipAddressFor(*cl).has_value()) {
			continue;
		}
		auto* ic = (InstrumentClip*)cl;
		// Need notes to prove content duplication, and room to double within the sequence limit.
		if (totalNotes(ic) > 0 && (int64_t)ic->loopLength() * 2 <= kMaxSequenceLength) {
			clip = ic;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-addressable-clip-for-multiply\n");
		return;
	}
	std::fprintf(io.out, "# target clip-multiply\n");
	song->setCurrentClip(clip); // multiply's undo Consequences resolve the clip via getCurrentClip()

	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithTimelineCounter* ms = setupModelStackWithTimelineCounter(mem, song, clip);

	int32_t lenBefore = clip->loopLength();
	int32_t notesBefore = totalNotes(clip);
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::MultiplyClip edit{deluge::edits::clipAddressFor(*clip).value_or(deluge::project::ClipAddress{})};
	check(apply_checked(
	          ctx, edit,
	          deluge::edits::StepOpening{.type = ActionType::CLIP_MULTIPLY, .addition = ActionAddition::NOT_ALLOWED})
	          == Error::NONE,
	      "clip-multiply: apply succeeds");
	checkLanesPublished(__LINE__);
	check(clip->loopLength() == lenBefore * 2, "clip-multiply: length doubled");
	// Content is duplicated into the new second half; exact doubling isn't guaranteed (boundary notes /
	// independent-length rows), so assert it grew and rely on undo for the exact-restoration invariant.
	check(totalNotes(clip) >= notesBefore, "clip-multiply: content duplicated (grew)");
	const int32_t notesAfter = totalNotes(clip);
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(clip->loopLength() == lenBefore, "clip-multiply: undo restores length");
	check(totalNotes(clip) == notesBefore, "clip-multiply: undo restores notes");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(clip->loopLength() == lenBefore * 2, "clip-multiply: redo re-doubles");
	check(totalNotes(clip) == notesAfter, "clip-multiply: redo repeats the notes again");
	revert_checked(BEFORE, false, false);

	song->setCurrentClip(nullptr);
}

/// A clip shift names its clip: undone while another clip is current, the clip it was made on shifts back and the
/// current one is untouched; the shell host's shift of a clip that is not current shifts that clip.
void clipShiftByIdTarget(Song* song) {
	InstrumentClip* shifted = nullptr;
	InstrumentClip* other = nullptr;
	for (Clip* cl : song->live.clips.session_clips) {
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::AUDIO
		    || !deluge::edits::clipAddressFor(*cl).has_value()) {
			continue;
		}
		auto* ic = static_cast<InstrumentClip*>(cl);
		if (totalNotes(ic) == 0) {
			continue;
		}
		(shifted == nullptr ? shifted : other) = ic;
		if (other != nullptr) {
			break;
		}
	}
	if (other == nullptr) {
		std::fprintf(io.out, "# no-two-clips-for-shift-by-id\n");
		return;
	}
	std::fprintf(io.out, "# target clip-shift-by-id\n");
	const auto positions = [](InstrumentClip* clip) {
		std::vector<int32_t> all;
		for (NoteRow& row : clip->noteRows) {
			for (const Note& note : row.notes()) {
				all.push_back(note.pos);
			}
		}
		return all;
	};
	const std::vector<int32_t> shiftedBefore = positions(shifted);
	const std::vector<int32_t> otherBefore = positions(other);
	const deluge::project::ClipAddress address{shifted->id()};

	// The gesture's shift, then another clip current, then undo
	actionLogger.deleteAllLogs();
	song->setCurrentClip(shifted);
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::ShiftClip edit{address, 3, false, true};
	(void)apply_checked(ctx, edit,
	                    deluge::edits::StepOpening{.type = ActionType::CLIP_HORIZONTAL_SHIFT,
	                                               .addition = ActionAddition::ALLOWED,
	                                               .join_same_scope_only = true});
	song->setCurrentClip(other);
	revert_checked(BEFORE, false, false);
	check(positions(shifted) == shiftedBefore, "clip shift by id: undo shifts back the clip it was made on");
	check(positions(other) == otherBefore, "clip shift by id: and leaves the current clip untouched");

	// The shell host's shift of a clip that is not current
	actionLogger.deleteAllLogs();
	song->setCurrentClip(other);
	(void)deluge::ports::clip_writes().shift_clip_horizontally(address, 3);
	check(positions(shifted) != shiftedBefore, "clip shift by id: the shell host shifts the clip it names");
	check(positions(other) == otherBefore, "clip shift by id: not the current one");
	revert_checked(BEFORE, false, false);
	check(positions(shifted) == shiftedBefore, "clip shift by id: and its undo shifts it back");
	actionLogger.deleteAllLogs();
	song->setCurrentClip(nullptr);
}

/// The marks the mixed step's records push and pop; an undo or redo out of order pops the wrong one.
std::vector<int> g_marks;

class PopMark;

/// Pushes a mark; its inverse pops it.
class PushMark final : public deluge::edits::ReversibleEdit {
public:
	explicit PushMark(int value) : value_(value) {}
	std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& ctx) override;
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	int value_;
};

/// Pops a mark, failing unless it is the top one; its inverse pushes it again.
class PopMark final : public deluge::edits::ReversibleEdit {
public:
	explicit PopMark(int value) : value_(value) {}
	std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& /*ctx*/) override {
		if (g_marks.empty() || g_marks.back() != value_) {
			return std::unexpected(Error::BUG);
		}
		g_marks.pop_back();
		return deluge::edits::make_inverse<PushMark>(value_);
	}
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	int value_;
};

std::expected<deluge::edits::Inverse, Error> PushMark::apply(deluge::edits::Context& /*ctx*/) {
	g_marks.push_back(value_);
	return deluge::edits::make_inverse<PopMark>(value_);
}

/// A legacy record of a pushed mark: undo pops it, failing unless it is the top one; redo pushes it again.
class LegacyMark final : public Consequence {
public:
	explicit LegacyMark(int value) : value_(value) {}
	Error revert(TimeType time, ModelStack* /*model_stack*/) override {
		if (time == AFTER) {
			g_marks.push_back(value_);
			return Error::NONE;
		}
		if (g_marks.empty() || g_marks.back() != value_) {
			return Error::BUG;
		}
		g_marks.pop_back();
		return Error::NONE;
	}
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	int value_;
};

/// One step mixing reversible edits and a legacy record undoes and redoes in exact reverse order.
void mixed_step_target() {
	std::fprintf(io.out, "# target mixed-step\n");
	g_marks.clear();
	actionLogger.deleteAllLogs();
	Action* step = actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED);
	check(step != nullptr, "mixed-step: a step opened");
	if (step == nullptr) {
		return;
	}
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	PushMark first{1};
	check(deluge::edits::apply(ctx, first, step) == Error::NONE, "mixed-step: first edit applies");
	g_marks.push_back(2);
	ConsequenceRecord legacy = make_consequence<LegacyMark>(2);
	check(legacy != nullptr, "mixed-step: room for the legacy record");
	if (!legacy) {
		return;
	}
	step->add_consequence(std::move(legacy));
	PushMark third{3};
	check(deluge::edits::apply(ctx, third, step) == Error::NONE, "mixed-step: third edit applies");
	step->openForAdditions = false;
	check(g_marks == std::vector<int>{1, 2, 3}, "mixed-step: all three marks pushed");

	revert_checked(BEFORE, false, false);
	check(g_marks.empty(), "mixed-step: undo pops all three, newest first");
	revert_checked(AFTER, false, false);
	check(g_marks == std::vector<int>{1, 2, 3}, "mixed-step: redo pushes all three, oldest first");
	g_marks.clear();
}

/// @return How many records @p step holds, and how many of them are ConsequenceEdits.
std::pair<int, int> count_records(const Action* step) {
	std::pair<int, int> counts{};
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		counts.first++;
		counts.second += c->type == Consequence::CONSEQUENCE_EDIT ? 1 : 0;
	}
	return counts;
}

// Set the song-global swing amount, undo/redo; two turns in one step make one record, and undo returns to the swing
// before the first. Every song has a groove, so this always runs.
void swingTarget(Song* song) {
	std::fprintf(io.out, "# target swing\n");
	const int8_t before = settings_of(*song).groove.swing_amount;
	const int8_t first = (before == 20) ? 21 : 20; // any value != current, within -49..49
	const int8_t second = static_cast<int8_t>(first + 1);

	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	constexpr deluge::edits::StepOpening kSwingStep{.type = ActionType::SWING_CHANGE,
	                                                .addition = ActionAddition::ALLOWED};
	check(apply_swing(first, kSwingStep) == Error::NONE, "swing: first turn applies");
	check_topology("an apply");
	check(apply_swing(second, kSwingStep) == Error::NONE, "swing: second turn applies");
	check_topology("an apply");
	checkLanesPublished(__LINE__);
	check(settings_of(*song).groove.swing_amount == second, "swing: value set");
	check(count_records(actionLogger.firstAction[BEFORE]) == std::pair{1, 1},
	      "swing: two turns in one step make one edit record");
	check(actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->nextAction == nullptr,
	      "swing: two turns make one step");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(settings_of(*song).groove.swing_amount == before, "swing: undo restores the swing before the first turn");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(settings_of(*song).groove.swing_amount == second, "swing: redo re-applies the last turn");
}

// Set a clip's loop length via SetClipLength in a step of its own, undo/redo: the step holds the Edit's inverse.
void clipLengthTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT
		    || cl->output->type == OutputType::AUDIO) {
			continue;
		}
		if (!deluge::edits::clipAddressFor(*cl).has_value()) {
			continue;
		}
		auto* ic = (InstrumentClip*)cl;
		if ((int64_t)ic->loopLength() * 2 <= kMaxSequenceLength) {
			clip = ic;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-addressable-clip-for-set-length\n");
		return;
	}
	std::fprintf(io.out, "# target clip-set-length\n");
	song->setCurrentClip(clip);

	int32_t before = clip->loopLength();
	int32_t newLength = before * 2;
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetClipLength edit{*deluge::edits::clipAddressFor(*clip), static_cast<uint32_t>(newLength)};
	check(apply_checked(ctx, edit,
	                    deluge::edits::StepOpening{.type = ActionType::CLIP_LENGTH_INCREASE,
	                                               .addition = ActionAddition::NOT_ALLOWED})
	          == Error::NONE,
	      "set-length: apply succeeds");
	checkLanesPublished(__LINE__);
	check(clip->loopLength() == newLength, "set-length: length set");
	check(newest_step_by_edits(), "set-length: the step holds the Edit's inverse, no length record of the engine's");

	// The DocClip holds the length the accessor returns.
	std::optional<deluge::project::ClipAddress> clipAddr = deluge::edits::clipAddressFor(*clip);
	check(clipAddr.has_value(), "set-length: clip is addressable (for the shadow store)");
	if (clipAddr) {
		deluge::project::DocClip* docClip = song->project.resolveClip(*clipAddr);
		check(docClip != nullptr, "set-length: shadow DocClip created by dual-write");
		if (docClip) {
			check(docClip->fields.loop_length == newLength, "set-length: shadow DocClip.loop_length matches engine");
		}
	}

	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(clip->loopLength() == before, "set-length: undo restores length");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(clip->loopLength() == newLength, "set-length: redo re-applies");

	// The clip is bound to its DOM record. Poke the DocClip directly (bypassing
	// setLoopLength) and confirm loopLength() reflects it — proving the read resolves through the DOM store, not the
	// engine field. (loopLength_ is still newLength here, so a different result can only come from the DOM.)
	deluge::project::DocClip* boundDoc = song->project.resolveClip(*clipAddr);
	check(boundDoc != nullptr, "set-length: clip is bound to a DocClip");
	if (boundDoc) {
		boundDoc->fields.loop_length = 424242;
		check(clip->loopLength() == 424242, "set-length: loopLength() reads the DOM store (read flip proven)");
		boundDoc->fields.loop_length = newLength; // restore
	}

	song->setCurrentClip(nullptr);
}

// AudioClip end-marker drag, guarding the length state's marker-revert path.
// Unlike clipLengthTarget (InstrumentClip, excludes AUDIO), an AudioClip end-marker drag also
// mutates sampleHolder.endPos directly and back-patches the Consequence's marker discriminator (audioClip + marker) /
// markerValueToRevertTo -- replicating AudioClipView::changeUnderlyingSampleLength exactly, which is private and not
// otherwise reachable from here.
//
// "Loaded sample" here means the clip's DocAudioClip/sampleHolder descriptor references a sample file (filePath
// set, so startPos/endPos are real parsed values, not just-constructed zeros) -- NOT that the underlying WAV was
// actually opened. This harness's load_song() (deluge::bridge::loadSong) never calls Song::loadAllSamples(), so
// sampleHolder.audioFile is nullptr for every AudioClip here even in songs with real samples; gating on audioFile
// would make this target unreachable across the whole corpus. sampleHolder.startPos/endPos ARE populated straight
// from the XML's startSamplePos/endSamplePos via deriveEngineFromDoc() regardless, so the marker-revert mechanics
// under test don't need the real audio file open.
void audioClipMarkerTarget(Song* song) {
	AudioClip* clip = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type != ClipType::AUDIO || cl->output == nullptr || cl->output->type != OutputType::AUDIO) {
			continue;
		}
		auto* ac = (AudioClip*)cl;
		// A sample-referencing, forward-playing clip: reversed clips drag sampleHolder.startPos instead, and this
		// target asserts endPos specifically. Mirrors clipLengthTarget's
		// kMaxSequenceLength guard (this target always lengthens -- see the newLength comment below).
		if (ac->sampleHolder.filePath.empty() || ac->sampleControls.isCurrentlyReversed()) {
			continue;
		}
		if ((int64_t)ac->loopLength() * 2 > kMaxSequenceLength) {
			continue;
		}
		if (!deluge::edits::clipAddressFor(*ac).has_value()) {
			continue;
		}
		clip = ac;
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-forward-sample-clip-for-marker-drag\n");
		return;
	}
	std::fprintf(io.out, "# target audio-clip-marker-drag\n");
	song->setCurrentClip(clip);

	// getSample() (`origin/main:src/deluge/gui/views/audio_clip_view.cpp`) casts sampleHolder.audioFile to Sample*;
	// it's null here for the reason explained above, so the real UI's lengthInSamples clamp is simply skipped (nothing
	// to clamp against).
	auto* sample = static_cast<Sample*>(clip->sampleHolder.audioFile);
	int32_t oldLength = clip->loopLength();
	// Always lengthen (like clipLengthTarget's before*2): Clip::lengthChanged (`model/clip/clip.cpp`) -- called from
	// Song::setClipLength only on a DEcrease -- can trim automation into its OWN Consequence on this same Action, which
	// addConsequence prepends ahead of ours (`action.cpp`: newest consequence becomes firstConsequence). That would
	// make the `firstConsequence->type == CLIP_LENGTH` check in `AudioClipView::changeUnderlyingSampleLength`
	// (`origin/main:src/deluge/gui/views/audio_clip_view.cpp`; mirrored below) fail to find our Consequence on any clip
	// carrying automation -- a real gap in the current call site, but shrinking isn't needed to exercise the
	// marker-backpatch mechanics this target guards, so avoid tripping over it here.
	int32_t newLength = oldLength * 2;

	uint64_t oldLengthSamples = clip->sampleHolder.getDurationInSamples(true);
	uint64_t newLengthSamples =
	    (uint64_t)(oldLengthSamples * (uint64_t)newLength + (oldLength >> 1)) / (uint32_t)oldLength;
	int64_t newEndPosSamples = (int64_t)clip->sampleHolder.startPos + (int64_t)newLengthSamples;
	if (sample != nullptr && newEndPosSamples > (int64_t)sample->lengthInSamples) {
		newEndPosSamples = (int64_t)sample->lengthInSamples;
	}
	const uint64_t oldValue = clip->sampleHolder.endPos;
	check(oldValue != (uint64_t)newEndPosSamples, "marker-drag: chosen drag distance actually moves the marker");

	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;

	ActionType actionType =
	    (newLength < oldLength) ? ActionType::CLIP_LENGTH_DECREASE : ActionType::CLIP_LENGTH_INCREASE;

	// The marker drag and the length it gives, as one Edit in a step of its own
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetAudioClipLength edit{*deluge::edits::clipAddressFor(*clip), static_cast<uint32_t>(newLength),
	                                       deluge::edits::AudioMarker{.which = deluge::edits::AudioMarker::Which::END,
	                                                                  .pos = static_cast<uint64_t>(newEndPosSamples)}};
	check(apply_checked(ctx, edit,
	                    deluge::edits::StepOpening{.type = actionType, .addition = ActionAddition::NOT_ALLOWED})
	          == Error::NONE,
	      "marker-drag: apply succeeds");
	checkLanesPublished(__LINE__);
	check(clip->loopLength() == newLength, "marker-drag: length set");
	check(clip->sampleHolder.endPos == (uint64_t)newEndPosSamples, "marker-drag: endPos set to dragged value");

	check(newest_step_by_edits_or_audio(), "marker-drag: the step holds the Edit's inverse, no length record");
	actionLogger.closeAction(actionType);

	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(clip->loopLength() == oldLength, "marker-drag: undo restores length");
	check(clip->sampleHolder.endPos == oldValue, "marker-drag: undo restores the marker");

	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(clip->loopLength() == newLength, "marker-drag: redo re-applies length");
	check(clip->sampleHolder.endPos == (uint64_t)newEndPosSamples, "marker-drag: redo re-applies marker");

	song->setCurrentClip(nullptr);
}

// Drag an audio clip's sample end as one ResizeAudioClip Edit: it moves the marker, sets the length and records both
// in one undo step, which undo and redo move together. The clips here hold no loaded file, so no clamp applies.
void audioClipResizeTarget(Song* song) {
	AudioClip* clip = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type != ClipType::AUDIO || cl->output == nullptr || cl->output->type != OutputType::AUDIO) {
			continue;
		}
		auto* ac = (AudioClip*)cl;
		if (ac->sampleHolder.filePath.empty() || ac->sampleControls.isCurrentlyReversed()
		    || (int64_t)ac->loopLength() * 2 > kMaxSequenceLength || !deluge::edits::clipAddressFor(*ac).has_value()) {
			continue;
		}
		clip = ac;
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-forward-sample-clip-for-resize\n");
		return;
	}
	std::fprintf(io.out, "# target audio-clip-resize\n");
	song->setCurrentClip(clip);
	const int32_t oldLength = clip->loopLength();
	const uint64_t oldEnd = clip->sampleHolder.endPos;
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;

	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::ResizeAudioClip edit{*deluge::edits::clipAddressFor(*clip),
	                                    deluge::edits::ResizeAudioClip::Kind::END, oldLength * 2, oldLength};
	check(apply_checked(ctx, edit) == Error::NONE, "resize: apply succeeds");
	checkLanesPublished(__LINE__);
	check(clip->loopLength() == oldLength * 2, "resize: length set");
	const uint64_t newEnd = clip->sampleHolder.endPos;
	check(newEnd != oldEnd, "resize: end marker moved");
	check(actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->nextAction == nullptr,
	      "resize: one undo step");

	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(clip->loopLength() == oldLength, "resize: undo restores length");
	check(clip->sampleHolder.endPos == oldEnd, "resize: undo restores marker");

	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(clip->loopLength() == oldLength * 2, "resize: redo re-applies length");
	check(clip->sampleHolder.endPos == newEnd, "resize: redo re-applies marker");

	song->setCurrentClip(nullptr);
}

// An audio take's sample landing in its step (channel::land_audio_take, what the drain does with a finished take),
// undone and redone through the record. The harness reads no sample files, so the clip starts with no sample: the
// undo empties it again (no file to bind), and the redo binds the take's path, which no file stands behind.
void audioClipSetSampleTarget(Song* song) {
	AudioClip* clip = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type != ClipType::AUDIO || cl->output == nullptr || cl->output->type != OutputType::AUDIO) {
			continue;
		}
		auto* ac = (AudioClip*)cl;
		// Need a clip with NO sample assigned, so the consequence's filePathToRevertTo captures "" and revert()
		// takes the empty branch (no loadFile call) -- see the comment above.
		if (!ac->sampleHolder.filePath.empty() || ac->doc() == nullptr) {
			continue;
		}
		clip = ac;
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-blank-audio-clip-for-set-sample\n");
		return;
	}
	std::fprintf(io.out, "# target audio-clip-set-sample\n");

	check(clip->sampleHolder.filePath.empty(), "set-sample: baseline clip has no sample (sampleHolder)");
	check(clip->doc()->file_path.empty(), "set-sample: baseline clip has no sample (the record)");
	uint64_t oldEndPos = clip->sampleHolder.endPos;
	check(clip->doc()->end_pos == oldEndPos, "set-sample: baseline endPos in sync");

	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;

	Action* action = actionLogger.getNewAction(ActionType::RECORD, ActionAddition::NOT_ALLOWED);
	check(action != nullptr, "set-sample: harness opened an Action");
	const char* newFilePath = "SAMPLES/GOLDEN_TEST_SAMPLE.WAV";
	uint64_t newEndPos = oldEndPos + 88200; // arbitrary, guaranteed-different value
	// The holder has the take, as the render's finish leaves it
	clip->sampleHolder.filePath = newFilePath;
	clip->sampleHolder.startPos = 0;
	clip->sampleHolder.endPos = newEndPos;
	if (action != nullptr) {
		deluge::channel::land_audio_take(*song, *clip, false, action);
	}
	check(action != nullptr && action->firstConsequence != nullptr, "set-sample: the step holds the take's sample");
	actionLogger.closeAction(ActionType::RECORD);

	check(clip->sampleHolder.filePath == newFilePath, "set-sample: filePath set (sampleHolder)");
	check(clip->doc()->file_path == newFilePath, "set-sample: filePath set (the record)");
	check(clip->sampleHolder.endPos == newEndPos, "set-sample: endPos set (sampleHolder)");
	check(clip->doc()->end_pos == newEndPos, "set-sample: endPos set (the record)");

	// The record names its clip: another clip current and the clip moved in the list, undo still finds it
	ClipArray& session = song->live.clips.session_clips;
	Clip* const current_before = getCurrentClip();
	if (std::ssize(session) > 1) {
		Clip* other = session[0] != clip ? session[0] : session[1];
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::MoveClip move{deluge::project::ClipId{clip->id()},
		                             static_cast<int32_t>(std::ssize(session)) - 1};
		check(deluge::edits::apply(ctx, move, nullptr) == Error::NONE, "set-sample: the clip moves (no step)");
		song->setCurrentClip(other);
	}

	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(clip->sampleHolder.filePath.empty(), "set-sample: undo restores empty filePath (sampleHolder)");
	check(clip->doc()->file_path.empty(), "set-sample: undo restores empty filePath (the record round-trip)");
	check(clip->sampleHolder.endPos == oldEndPos, "set-sample: undo restores endPos (sampleHolder)");
	check(clip->doc()->end_pos == oldEndPos, "set-sample: undo restores endPos (the record round-trip)");
	revert_checked(AFTER, false, false);
	check(clip->sampleHolder.filePath == newFilePath, "set-sample: redo sets the filePath again");
	check(clip->sampleHolder.endPos == newEndPos, "set-sample: redo sets the endPos again");
	actionLogger.deleteAllLogs();
	song->setCurrentClip(current_before);
}

// Set the song tempo (the grab-from-clip structural path), undo/redo; the step holds one edit record.
// Song-global, always runs.
void tempoTarget(Song* song) {
	std::fprintf(io.out, "# target tempo\n");
	uint64_t before = tick_of(*song);
	// Doubling the samples-per-tick halves the tempo — a guaranteed-different value.
	double target = (double)(before >> 32) * 2.0 + 1.0;

	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	check(apply_tempo(target, kTempoStep) == Error::NONE, "tempo: apply succeeds");
	check_topology("an apply");
	checkLanesPublished(__LINE__);
	check(tick_of(*song) != before, "tempo: value changed");
	check(count_records(actionLogger.firstAction[BEFORE]) == std::pair{1, 1}, "tempo: the step holds one edit record");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(tick_of(*song) == before, "tempo: undo restores");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(tick_of(*song) != before, "tempo: redo re-applies");
}

// Undoing a tempo of 1000 BPM or more back below it, while playing, resets the play position.
void fast_tempo_target(Song* song) {
	std::fprintf(io.out, "# target fast-tempo\n");
	const uint64_t before = tick_of(*song);
	const float bpm_before = playbackHandler.calculateBPM(song->getTimePerTimerTickFloat());
	if (!(bpm_before < 1000)) {
		std::fprintf(io.out, "# fast-tempo: the song is already at 1000 BPM or more\n");
		return;
	}
	const double target = song->getTimePerTimerTickFloat() * bpm_before / 1500.0;

	actionLogger.deleteAllLogs();
	check(apply_tempo(target, kTempoStep) == Error::NONE, "fast-tempo: apply succeeds");
	check(playbackHandler.calculateBPM(song->getTimePerTimerTickFloat()) >= 1000, "fast-tempo: at 1000 BPM or more");

	// Playback from a clip view plays the current clip's mode, so there must be one.
	if (song->live.clips.session_clips.empty()) {
		std::fprintf(io.out, "# fast-tempo: no session clip to play from\n");
		revert_checked(BEFORE, false, false);
		return;
	}
	Clip* const current_before = getCurrentClip();
	song->setCurrentClip(song->live.clips.session_clips[0]);
	playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
	const int64_t started_at = playbackHandler.lastSwungTickActioned;
	playbackHandler.lastSwungTickActioned = started_at + 96; // the play position has moved on
	revert_checked(BEFORE, false, false);
	check(tick_of(*song) == before, "fast-tempo: undo restores");
	check(playbackHandler.lastSwungTickActioned == started_at, "fast-tempo: undo below 1000 BPM resets the play pos");
	// While the arrangement records, the same undo leaves the play position
	revert_checked(AFTER, false, false);
	const RecordingMode recording_before = playbackHandler.recording;
	playbackHandler.recording = RecordingMode::ARRANGEMENT;
	playbackHandler.lastSwungTickActioned = started_at + 96;
	check(actionLogger.revert(BEFORE, false, false), "fast-tempo: the undo while the arrangement records");
	check(playbackHandler.lastSwungTickActioned == started_at + 96,
	      "fast-tempo: undo below 1000 BPM leaves the play pos while the arrangement records");
	playbackHandler.recording = recording_before;
	if (playbackHandler.playbackState) {
		playbackHandler.endPlayback();
	}
	song->setCurrentClip(current_before);
}

/// Undoes a tempo step while the internal clock plays, with the last and next timer ticks at @p last_ago and
/// @p next_in samples from the timer (negative: behind it), and reports where the undo leaves them.
std::pair<uint32_t, uint32_t> undo_tempo_while_playing(double step_to, int32_t last_ago, int32_t next_in) {
	constexpr uint32_t kNow = 1'000'000;
	actionLogger.deleteAllLogs();
	check(apply_tempo(step_to, kTempoStep) == Error::NONE, "tempo-timing: apply succeeds");
	AudioEngine::audioSampleTimer = kNow;
	playbackHandler.timeLastTimerTickBig = uint64_t{kNow - last_ago} << 32;
	playbackHandler.timeNextTimerTickBig = uint64_t{kNow + next_in} << 32;
	revert_checked(BEFORE, false, false);
	return {static_cast<uint32_t>(playbackHandler.timeLastTimerTickBig >> 32),
	        static_cast<uint32_t>(playbackHandler.timeNextTimerTickBig >> 32)};
}

// Undoing a tempo step while playing rescales the gaps to the last and next timer ticks by the tempo ratio, as main
// does wherever the scaled gap fits a uint32_t -- including a next tick behind the timer, whose gap wraps.
void tempo_timing_target(Song* song) {
	std::fprintf(io.out, "# target tempo-timing\n");
	if (song->live.clips.session_clips.empty()) {
		std::fprintf(io.out, "# tempo-timing: no session clip to play from\n");
		return;
	}
	const uint64_t before = tick_of(*song);
	Clip* const current_before = getCurrentClip();
	song->setCurrentClip(song->live.clips.session_clips[0]);
	{
		const deluge::project::DefaultWriteScope seed{
		    deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
		song->setTimePerTimerTick(uint64_t{1000} << 32);
	}
	playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});

	// 500 samples a tick back to 1000: both gaps double.
	const auto [last_slower, next_slower] = undo_tempo_while_playing(500.0, 300, 500);
	check(last_slower == 999'400, "tempo-timing: undo to a slower tempo doubles the last tick's gap");
	check(next_slower == 1'001'000, "tempo-timing: undo to a slower tempo doubles the next tick's gap");

	// 2000 samples a tick back to 1000, the next tick 100 samples behind the timer: its gap wraps to 2^32 - 100,
	// which the float rounds to 2^32 and halves to 2^31.
	const auto [last_faster, next_faster] = undo_tempo_while_playing(2000.0, 300, -100);
	check(last_faster == 999'850, "tempo-timing: undo to a faster tempo halves the last tick's gap");
	check(next_faster == 2'148'483'648, "tempo-timing: undo to a faster tempo halves a wrapped next tick's gap");
	std::fprintf(io.out, "LEG-RAN tempo-timing\n");

	if (playbackHandler.playbackState) {
		playbackHandler.endPlayback();
	}
	{
		const deluge::project::DefaultWriteScope seed{
		    deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
		song->setTimePerTimerTick(before);
	}
	actionLogger.deleteAllLogs();
	song->setCurrentClip(current_before);
}

// Past the undo budget the oldest whole steps drop: with room for three and a half tempo steps, ten leave three.
void budget_target(Song* song) {
	std::fprintf(io.out, "# target budget\n");
	actionLogger.deleteAllLogs();
	/// Puts the budget back however the leg ends.
	struct BudgetReset {
		BudgetReset() = default;
		BudgetReset(const BudgetReset&) = delete;
		BudgetReset& operator=(const BudgetReset&) = delete;
		~BudgetReset() { actionLogger.reset_budget_for_test(); }
	} const budget_reset;
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	constexpr int kSteps = 10;
	std::array<uint64_t, kSteps + 1> tempos{tick_of(*song)};
	for (int i = 1; i <= kSteps; i++) {
		// Alternately double and halve the samples per tick: every edit changes the tempo.
		const double ticks = static_cast<double>(tempos[i - 1] >> 32);
		check(apply_tempo((i % 2 == 1) ? (ticks * 2.0) + 1.0 : ticks / 2.0, kTempoStep) == Error::NONE,
		      "budget: a tempo edit applies");
		tempos[i] = tick_of(*song);
		if (i == 1) {
			const std::size_t step_bytes = actionLogger.step_bytes(*actionLogger.firstAction[BEFORE]);
			actionLogger.set_budget_for_test((step_bytes * 7) / 2);
		}
	}
	// The budget holds once the newest step closes: a step's records land after it opens, so the close drops for them
	actionLogger.closeAction(ActionType::TEMPO_CHANGE);
	const std::size_t budget = (actionLogger.step_bytes(*actionLogger.firstAction[BEFORE]) * 7) / 2;
	check(actionLogger.undo_memory_bytes() <= budget, "budget: undo holds no more than the budget");
	for (int i = kSteps; i > kSteps - 3; i--) {
		check(actionLogger.revert(BEFORE, false, false), "budget: one of the three kept steps undoes");
		check(tick_of(*song) == tempos[i - 1], "budget: the undo restores that step's before-tempo");
	}
	check(!actionLogger.revert(BEFORE, false, false), "budget: the older steps were dropped");
	check(tick_of(*song) == tempos[kSteps - 3], "budget: nothing more undone");
	check_topology("the budget's undos");

	// The redo list, past the budget with no undo step left to drop, goes whole.
	check(actionLogger.firstAction[AFTER] != nullptr, "budget: the undone steps are redoable");
	actionLogger.set_budget_for_test(1);
	actionLogger.enforce_budget();
	check(actionLogger.firstAction[AFTER] == nullptr, "budget: a redo list past the budget is dropped");

	// The newest undo step is never dropped, however small the budget.
	check(apply_tempo(static_cast<double>(tick_of(*song) >> 32) + 2.0, kTempoStep) == Error::NONE,
	      "budget: a tempo edit applies");
	check(actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->nextAction == nullptr,
	      "budget: the newest step stays, alone");
	actionLogger.deleteAllLogs();
}

// A record that cannot be made breaks the whole history, the open step with it: no step is kept half-recorded.
void whole_steps_target(Song* song) {
	std::fprintf(io.out, "# target whole-steps\n");
	actionLogger.deleteAllLogs();
	Action* step = actionLogger.getNewAction(ActionType::TEMPO_CHANGE, ActionAddition::NOT_ALLOWED);
	check(step != nullptr, "whole-steps: a step opened");
	if (step == nullptr) {
		return;
	}
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	g_marks.clear();
	PushMark first{1};
	check(deluge::edits::apply(ctx, first, step) == Error::NONE, "whole-steps: the first edit applies");
	deluge::memory::failNextAllocationOfSize(sizeof(ConsequenceEdit));
	PushMark second{2};
	check(deluge::edits::apply(ctx, second, step) == Error::NONE, "whole-steps: the second edit applies");
	check(!deluge::memory::allocationFailurePending(), "whole-steps: the second edit's record failed");
	check(!actionLogger.revert(BEFORE, false, false), "whole-steps: the half-recorded step is gone, with the history");
	check(actionLogger.firstAction[BEFORE] == nullptr && actionLogger.firstAction[AFTER] == nullptr,
	      "whole-steps: no history is left");
	check(g_marks == std::vector<int>{1, 2}, "whole-steps: both edits stand");
	check_topology("the whole-steps undo");
	g_marks.clear();
}

// A tempo knob turn joining a grab-tempo step keeps one step: undo returns to the tempo before the grab, redo to the
// knob's.
void tempo_join_target(Song* song) {
	std::fprintf(io.out, "# target tempo-join\n");
	actionLogger.deleteAllLogs();
	const uint64_t before = tick_of(*song);
	check(apply_tempo(static_cast<double>(before >> 32) * 2.0 + 1.0, kTempoStep) == Error::NONE,
	      "tempo-join: the grab applies");
	const double knob_samples = static_cast<double>(tick_of(*song) >> 32) + 5.0;
	check(apply_tempo(knob_samples, {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::ALLOWED})
	          == Error::NONE,
	      "tempo-join: the knob's turn applies");
	const uint64_t knob = tick_of(*song);
	check(actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->nextAction == nullptr,
	      "tempo-join: one step");
	revert_checked(BEFORE, false, false);
	check(tick_of(*song) == before, "tempo-join: undo restores the tempo");
	revert_checked(AFTER, false, false);
	check(tick_of(*song) == knob, "tempo-join: redo restores the knob's tempo");
	actionLogger.deleteAllLogs();
}

// A failed record's mark: cleared when the history goes some other way, honoured by the partial undo, and no empty
// step left by an edit that fails.
void history_marks_target(Song* song) {
	std::fprintf(io.out, "# target history-marks\n");
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	constexpr deluge::edits::StepOpening kSwingStep{.type = ActionType::SWING_CHANGE,
	                                                .addition = ActionAddition::ALLOWED};
	const int8_t swing = settings_of(*song).groove.swing_amount;

	// Dropping the history some other way clears the mark: the next step is not dropped with it.
	actionLogger.deleteAllLogs();
	actionLogger.note_record_failed();
	actionLogger.deleteAllLogs();
	check(apply_swing(static_cast<int8_t>(swing == 10 ? 11 : 10), kSwingStep) == Error::NONE,
	      "history-marks: a swing edit applies");
	actionLogger.settle();
	check(actionLogger.firstAction[BEFORE] != nullptr, "history-marks: deleting the logs cleared the mark");

	// Settling drops a broken history.
	actionLogger.note_record_failed();
	actionLogger.settle();
	check(actionLogger.firstAction[BEFORE] == nullptr, "history-marks: the broken history is gone");
	song->setSwingAmount(swing);

	// An edit that fails leaves no step behind.
	g_marks.clear();
	PopMark pop{99};
	check(deluge::edits::apply(ctx, pop, kSwingStep) == Error::BUG, "history-marks: a failing edit fails");
	check(actionLogger.firstAction[BEFORE] == nullptr, "history-marks: the failed edit left no step");
	actionLogger.deleteAllLogs();
}

/// The fields of the instance with @p id on @p output, or nullopt when it has none there.
std::optional<std::pair<int32_t, int32_t>> instance_at(const Output& output, deluge::project::InstanceId id) {
	const std::optional<int32_t> index = arranged(output).index_of(id);
	if (!index) {
		return std::nullopt;
	}
	return std::pair{arranged(output)[*index].pos, arranged(output)[*index].length};
}

/// Each instance Edit, undone and redone, by id: the instance keeps its id throughout, a move to another row included.
void instance_edits_target(Song* song) {
	namespace edits = deluge::edits;
	namespace project = deluge::project;
	Output* row = nullptr;
	Output* other = nullptr;
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (!output->id() || output->type == OutputType::KIT || output->type == OutputType::AUDIO) {
			continue;
		}
		(row == nullptr ? row : other) = output;
		if (other != nullptr) {
			break;
		}
	}
	if (row == nullptr || other == nullptr) {
		std::fprintf(io.out, "# no-two-rows-for-instance-edits\n");
		return;
	}
	std::fprintf(io.out, "# target instance-edits\n");
	actionLogger.deleteAllLogs();
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	const project::TrackId track{*row->id()};
	const project::TrackId other_track{*other->id()};
	// Past both rows' own instances, so no song's arrangement is touched
	int32_t p = 100000;
	for (const Output* output : {row, other}) {
		for (const deluge::model::InstanceView instance : arranged(*output)) {
			p = std::max(p, instance.pos + instance.length + 1000);
		}
	}
	constexpr edits::StepOpening kStep{.type = ActionType::CLIP_INSTANCE_EDIT, .addition = ActionAddition::NOT_ALLOWED};
	const auto add = [&](int32_t pos, int32_t length) -> std::optional<project::InstanceId> {
		edits::AddInstance edit{track, {.clip = std::nullopt, .pos = pos, .length = length}};
		check(edits::apply(ctx, edit, kStep) == Error::NONE, "instance-edits: an add applies");
		check_topology("an instance add");
		return edit.added();
	};

	// Add, undo, redo: back under the same id
	const std::optional<project::InstanceId> a = add(p + 200, 50);
	check(a.has_value(), "instance-edits: the add names its instance");
	if (!a) {
		return;
	}
	revert_checked(BEFORE, false, false);
	check(!instance_at(*row, *a), "instance-edits: undoing the add removes it");
	revert_checked(AFTER, false, false);
	check(instance_at(*row, *a) == std::pair{p + 200, 50}, "instance-edits: redoing the add brings it back, same id");

	// Resize, set clip, move in place, move out of order, move to another row: each undone and redone
	const auto step = [&](edits::ReversibleEdit& edit, const char* what, auto after) {
		const std::optional<std::pair<int32_t, int32_t>> before_row = instance_at(*row, *a);
		const std::optional<std::pair<int32_t, int32_t>> before_other = instance_at(*other, *a);
		check(edits::apply(ctx, edit, kStep) == Error::NONE, what);
		check_topology(what);
		check(after(), what);
		revert_checked(BEFORE, false, false);
		check(instance_at(*row, *a) == before_row && instance_at(*other, *a) == before_other,
		      "instance-edits: the undo puts the instance back, same id");
		revert_checked(AFTER, false, false);
		check(after(), "instance-edits: the redo makes the edit again, same id");
	};
	edits::ResizeInstance resize{track, *a, 80};
	step(resize, "instance-edits: resize", [&] { return instance_at(*row, *a) == std::pair{p + 200, 80}; });
	Clip* clip = nullptr;
	for (Clip* candidate : song->live.clips.session_clips) {
		if (candidate->output == row) {
			clip = candidate;
			break;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# instance-edits: no session clip on the row to set\n");
	}
	else {
		edits::SetInstanceClip set{track, *a, project::ClipId{clip->id()}, clip->loopLength()};
		step(set, "instance-edits: set clip", [&] {
			const std::optional<int32_t> i = arranged(*row).index_of(*a);
			return i && arranged(*row)[*i].clip == clip && arranged(*row)[*i].length == clip->loopLength();
		});
		edits::SetInstanceClip none{track, *a, std::nullopt, 80};
		check(edits::apply(ctx, none, kStep) == Error::NONE, "instance-edits: back to no clip");
	}
	const std::optional<project::InstanceId> b = add(p + 600, 50);
	if (!b) {
		return;
	}
	edits::MoveInstance in_place{track, *a, track, p + 300};
	step(in_place, "instance-edits: move in place", [&] { return instance_at(*row, *a) == std::pair{p + 300, 80}; });
	edits::MoveInstance past{track, *a, track, p + 800};
	step(past, "instance-edits: move past another", [&] {
		const std::optional<int32_t> ia = arranged(*row).index_of(*a);
		const std::optional<int32_t> ib = arranged(*row).index_of(*b);
		return instance_at(*row, *a) == std::pair{p + 800, 80} && ia && ib && *ib < *ia;
	});
	edits::MoveInstance across{track, *a, other_track, p + 300};
	step(across, "instance-edits: move to another row",
	     [&] { return !instance_at(*row, *a) && instance_at(*other, *a) == std::pair{p + 300, 80}; });

	// Shift a run back over an instance before it: the undo moves back exactly the run
	revert_checked(BEFORE, false, false); // the move across, undone: a is back on its own row at p + 800
	const std::optional<project::InstanceId> x = add(p - 50, 10);
	if (!x) {
		return;
	}
	edits::ShiftInstances shift{track, p, -96};
	check(edits::apply(ctx, shift, kStep) == Error::NONE, "instance-edits: shift applies");
	check_topology("an instance shift");
	check(instance_at(*row, *a) == std::pair{p + 800 - 96, 80} && instance_at(*row, *x) == std::pair{p - 50, 10},
	      "instance-edits: the shift moves the run and not the instance before it");
	revert_checked(BEFORE, false, false);
	check(instance_at(*row, *a) == std::pair{p + 800, 80} && instance_at(*row, *b) == std::pair{p + 600, 50}
	          && instance_at(*row, *x) == std::pair{p - 50, 10},
	      "instance-edits: undoing the shift moves back exactly the run");
	revert_checked(AFTER, false, false);
	check(instance_at(*row, *a) == std::pair{p + 800 - 96, 80}, "instance-edits: redoing the shift moves it again");

	// A shift forward, undone
	edits::ShiftInstances forward{track, p + 300, 96};
	check(edits::apply(ctx, forward, kStep) == Error::NONE, "instance-edits: a shift forward applies");
	// (after the shift back's redo, b is at p + 504 and a at p + 704)
	check(instance_at(*row, *b) == std::pair{p + 600, 50} && instance_at(*row, *a) == std::pair{p + 800, 80},
	      "instance-edits: the shift forward moves the run");
	revert_checked(BEFORE, false, false);
	check(instance_at(*row, *b) == std::pair{p + 504, 50}, "instance-edits: undoing the shift forward moves it back");

	// An id the arrangement does not hold: refused, nothing changed
	{
		const std::size_t before = static_cast<std::size_t>(arranged(*row).size());
		edits::RemoveInstance missing{track, project::InstanceId{0x7fffffff}};
		check(edits::apply(ctx, missing, kStep) == Error::BUG
		          && static_cast<std::size_t>(arranged(*row).size()) == before,
		      "instance-edits: removing an unknown id is refused and changes nothing");
	}

	// Leave the rows as the song had them
	for (const project::InstanceId id : {*a, *b, *x}) {
		edits::RemoveInstance remove{track, id};
		check(edits::apply(ctx, remove, nullptr) == Error::NONE, "instance-edits: a remove applies");
	}
	actionLogger.deleteAllLogs();
	check_topology("the instance edits' end");
}

/// Removing an instance with its arrangement-only clip, undone: the clip is back before the instance, which returns
/// under its id playing it; redone: both go again.
void instance_with_clip_target(Song* song) {
	Output* output = nullptr;
	std::optional<deluge::model::InstanceView> instance;
	for (Output* o = song->live.media.first_output; o != nullptr && !instance; o = o->next) {
		for (const deluge::model::InstanceView candidate : arranged(*o)) {
			if (o->id() && candidate.clip != nullptr && candidate.clip->isArrangementOnlyClip()) {
				output = o;
				instance = candidate;
				break;
			}
		}
	}
	if (!instance) {
		std::fprintf(io.out, "# no-arrangement-only-instance\n");
		return;
	}
	std::fprintf(io.out, "# target instance-with-clip\n");
	actionLogger.deleteAllLogs();
	Clip* clip = instance->clip;
	const uint32_t clip_id = clip->id();
	const deluge::project::InstanceId id = instance->id;
	const std::pair<int32_t, int32_t> fields{instance->pos, instance->length};
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	{
		// An id the arrangement does not hold: the removal is refused, and the clip is kept
		check(
		    deluge::edits::remove_instance_and_its_clip(ctx, *output, deluge::project::InstanceId{0x7fffffff}, nullptr)
		            == Error::BUG
		        && song->clipForId(clip_id) == clip,
		    "instance-with-clip: a refused removal keeps the clip");
	}
	Action* step = actionLogger.getNewAction(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	check(step != nullptr, "instance-with-clip: a step opened");
	check(deluge::edits::remove_instance_and_its_clip(ctx, *output, id, step) == Error::NONE,
	      "instance-with-clip: the removal applies");
	check_topology("removing an instance with its clip");
	check(!arranged(*output).index_of(id) && song->clipForId(clip_id) == nullptr,
	      "instance-with-clip: the instance and its clip are gone");
	revert_checked(BEFORE, false, false);
	const std::optional<int32_t> back = arranged(*output).index_of(id);
	check(back && arranged(*output)[*back].clip == clip && instance_at(*output, id) == fields
	          && song->clipForId(clip_id) == clip,
	      "instance-with-clip: undo brings the clip back and the instance, same id, playing it");
	revert_checked(AFTER, false, false);
	check(!arranged(*output).index_of(id) && song->clipForId(clip_id) == nullptr,
	      "instance-with-clip: redo removes both again");
	revert_checked(BEFORE, false, false); // the song as it was, for the legs after
	check(song->clipForId(clip_id) == clip, "instance-with-clip: the song is left as it was");
	actionLogger.deleteAllLogs();
}

/// Every output's instances: where each starts, how long, its clip and its id.
using InstanceRecord =
    std::tuple<const Output*, int32_t, int32_t, const Clip*, std::optional<deluge::project::InstanceId>>;
std::vector<InstanceRecord> instances_of(Song* song) {
	std::vector<InstanceRecord> all;
	for (const Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		for (const deluge::model::InstanceView instance : arranged(*output)) {
			all.emplace_back(output, instance.pos, instance.length, instance.clip, instance.id);
		}
	}
	return all;
}

/// The arranger holds a pad on an instance, which it names by its id; another instance goes in before it: the id still
/// names the same instance, now at the next index, with nothing moving an index along. Undoing the insert keeps it
/// named.
void held_instance_survives_insert_target(Song* song) {
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (arranged(*output).empty() || arranged(*output)[0].pos < 2) {
			continue;
		}
		std::fprintf(io.out, "# target held-instance\n");
		actionLogger.deleteAllLogs();
		const deluge::model::InstanceView held = arranged(*output)[0];
		const int32_t held_pos = held.pos;
		const int32_t held_length = held.length;
		const auto index_now = [&] { return deluge::model::instances_of(*song, *output).index_of(held.id); };
		const auto held_now = [&]() -> std::optional<deluge::model::InstanceView> {
			const std::optional<int32_t> index = index_now();
			return index ? std::optional{deluge::model::instances_of(*song, *output)[*index]} : std::nullopt;
		};
		check(index_now() == std::optional<int32_t>{0}, "held-instance: held at index 0");
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::AddInstance add{deluge::project::TrackId{output->id().value_or(0)},
		                               {.clip = std::nullopt, .pos = 0, .length = std::min(held_pos, 24)}};
		constexpr deluge::edits::StepOpening kInsertStep{.type = ActionType::CLIP_INSTANCE_EDIT,
		                                                 .addition = ActionAddition::NOT_ALLOWED};
		check(deluge::edits::apply(ctx, add, kInsertStep) == Error::NONE, "held-instance: the insert applies");
		check_topology("an insert before a held pad");
		std::optional<deluge::model::InstanceView> now = held_now();
		check(now && now->pos == held_pos && now->length == held_length,
		      "held-instance: the held pad still names its instance");
		check(index_now() == std::optional<int32_t>{1}, "held-instance: now at index 1");
		revert_checked(BEFORE, false, false);
		now = held_now();
		check(now && now->pos == held_pos, "held-instance: undoing the insert keeps it named");
		actionLogger.deleteAllLogs();
		return;
	}
	std::fprintf(io.out, "# no-instance-to-hold\n");
}

/// After a write with no undo, as the app's job end has it: the track table already the instances' (every write
/// published it), then the refresh, then the whole topology checked.
void check_after_cascade(Song* song, const char* when) {
	if (!deluge::model::track_table_agrees(*song)) {
		std::fprintf(io.err, "TRACK-TABLE FAIL after %s: the write did not publish the track table\n", when);
		failures++;
	}
	deluge::bridge::refresh_topology_if_dirty(*song);
	check_topology(when);
}

/// The writes with no undo, each through its gesture's cascade, the track table held to the instances after each
/// (check_topology): a clip's length followed by the instances that play it once, an instance given a unique clone of
/// its clip, and a session clip's removal merging its repeated instances into one.
void instance_cascades_target(Song* song) {
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		for (int32_t i = 0; i < arranged(*output).size(); i++) {
			const deluge::model::InstanceView instance = arranged(*output)[i];
			Clip* clip = instance.clip;
			const auto plays_clip = [&](const deluge::model::InstanceView& other) { return other.clip == clip; };
			if (clip == nullptr || clip->isArrangementOnlyClip() || instance.length != clip->loopLength()
			    || i + 1 < arranged(*output).size() || std::ranges::count_if(arranged(*output), plays_clip) != 1) {
				continue; // the last instance of the output, the one playing its session clip, once: room to grow
			}
			std::fprintf(io.out, "# target instance-cascades\n");
			actionLogger.deleteAllLogs();
			const int32_t length = clip->loopLength();
			song->setClipLength(clip, length * 2);
			check_after_cascade(song, "a clip's length followed by its instance");
			check(arranged(*output)[i].length == length * 2, "cascades: the instance follows its clip's length");
			song->setClipLength(clip, length);
			check_after_cascade(song, "a clip's length followed back");

			// Two more instances repeating it straight after: removing the session clip merges them into one
			const int32_t end = arranged(*output)[i].pos + length;
			deluge::edits::Context ctx{*song, song->project};
			check(deluge::edits::writes::insert(ctx, *output, clip, end, length).has_value()
			          && deluge::edits::writes::insert(ctx, *output, clip, end + length, length).has_value(),
			      "cascades: the repeats are placed");
			check_after_cascade(song, "repeats placed");
			const int32_t instances = static_cast<int32_t>(arranged(*output).size());
			song->removeSessionClip(clip, song->live.clips.session_clips.getIndexForClip(clip));
			check_after_cascade(song, "a session clip's removal merging its repeats");
			check(arranged(*output).size() == instances - 2,
			      "cascades: the session clip's repeats merged into one instance");

			// The merged instance, found where it started: a unique clone of its clip
			const int32_t start = end - length;
			const int32_t at = arranged(*output).first_at_or_after(start);
			const std::optional<deluge::model::InstanceView> merged =
			    at < arranged(*output).size() ? std::optional{arranged(*output)[at]} : std::nullopt;
			check(merged && merged->pos == start && merged->length == length * 3,
			      "cascades: the repeats merged into the instance before them");
			if (merged && merged->pos == start && merged->clip != nullptr) {
				Action* no_step = nullptr;
				check(arrangement.doUniqueCloneOnClipInstance(*output, merged->id, -1, false, &no_step) == Error::NONE,
				      "cascades: the clone is made");
				check_after_cascade(song, "an instance given a unique clone of its clip");
			}
			actionLogger.deleteAllLogs();
			return;
		}
	}
	std::fprintf(io.out, "# no-instance-to-cascade\n");
}

/// A take's start clears the arrangement from its position (instances, their arrangement-only clips, the tail of the
/// one before): undone, every instance is back under its id with its clip; redone, cleared again.
void clear_beyond_target(Song* song) {
	int32_t end = 0;
	for (const Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		for (const deluge::model::InstanceView instance : arranged(*output)) {
			end = std::max(end, instance.pos + instance.length);
		}
	}
	if (end == 0) {
		std::fprintf(io.out, "# no-arrangement-to-clear\n");
		return;
	}
	std::fprintf(io.out, "# target clear-beyond\n");
	actionLogger.deleteAllLogs();
	const std::vector<InstanceRecord> before = instances_of(song);
	const int32_t from = end / 2;
	Action* step = actionLogger.getNewAction(ActionType::ARRANGEMENT_RECORD, ActionAddition::NOT_ALLOWED);
	check(step != nullptr, "clear-beyond: the take's step opens");
	song->clearArrangementBeyondPos(from, step);
	check_topology("a clear beyond");
	const std::vector<InstanceRecord> cleared = instances_of(song);
	for (const InstanceRecord& instance : cleared) {
		check(std::get<1>(instance) < from && std::get<1>(instance) + std::get<2>(instance) <= from,
		      "clear-beyond: nothing is left at or past the position");
	}
	revert_checked(BEFORE, false, false);
	check(instances_of(song) == before, "clear-beyond: undo brings every instance back, same id and clip");
	revert_checked(AFTER, false, false);
	check(instances_of(song) == cleared, "clear-beyond: redo clears again");
	revert_checked(BEFORE, false, false);
	actionLogger.deleteAllLogs();
}

/// @return Every note of @p clip, row by row: its position and length.
std::vector<std::pair<int32_t, int32_t>> clipNotes(InstrumentClip* clip) {
	std::vector<std::pair<int32_t, int32_t>> out;
	for (const NoteRow& row : clip->noteRows) {
		for (const Note& note : row.notes()) {
			out.emplace_back(note.pos, note.length);
		}
	}
	return out;
}

// The clipboard host's copy and paste: a melodic clip's whole length copied, and pasted over its first half (the notes
// scaled to half), one NOTES_PASTE step that undo takes back and redo puts back.
void pasteTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (Clip* cl : song->live.clips.session_clips) {
		if (cl->type != ClipType::INSTRUMENT || cl->output == nullptr || cl->output->type == OutputType::KIT
		    || cl->output->type == OutputType::AUDIO || !deluge::edits::clipAddressFor(*cl).has_value()) {
			continue;
		}
		if (totalNotes(static_cast<InstrumentClip*>(cl)) > 0) {
			clip = static_cast<InstrumentClip*>(cl);
			break;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-melodic-clip-with-notes-for-paste\n");
		return;
	}
	const int32_t width = clip->loopLength();
	if (width < 2) {
		std::fprintf(io.out, "# paste-clip-too-short\n");
		return;
	}
	std::fprintf(io.out, "# target paste\n");
	song->setCurrentClip(clip);
	const deluge::ui::scenes::bind::ClipWindow copied{.clip = {.clip_id = clip->id()}, .start = 0, .end = width};
	const deluge::ui::scenes::bind::ClipWindow pasted{.clip = copied.clip, .start = 0, .end = width / 2};

	deluge::ui::scenes::bind::NoteClipboard& clipboard = deluge::ports::note_clipboard();
	check(clipboard.copy_notes(copied, false) == deluge::ui::scenes::bind::CopyResult::Copied,
	      "paste: the host copies the window");
	check(clipboard.holds_notes(), "paste: the clipboard holds the window's rows");
	const std::vector<std::pair<int32_t, int32_t>> before = clipNotes(clip);
	actionLogger.deleteAllLogs();
	check(clipboard.paste_notes(pasted, true) == deluge::ui::scenes::bind::PasteResult::Pasted,
	      "paste: the host pastes over the window");
	checkLanesPublished(__LINE__);
	const std::vector<std::pair<int32_t, int32_t>> after = clipNotes(clip);
	check(actionLogger.firstAction[BEFORE] != nullptr
	          && actionLogger.firstAction[BEFORE]->type == ActionType::NOTES_PASTE
	          && actionLogger.firstAction[BEFORE]->nextAction == nullptr,
	      "paste: one NOTES_PASTE step");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(clipNotes(clip) == before, "paste: undo restores the clip's notes");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(clipNotes(clip) == after, "paste: redo re-pastes");
	actionLogger.deleteAllLogs();
	std::fprintf(io.out, "LEG-RAN host-paste-undo\n");

	song->setCurrentClip(nullptr);
}

int32_t drumCount(Kit* kit) {
	int32_t n = 0;
	for (Drum* d : kit->drums()) {
		n++;
	}
	return n;
}

/// The clip view's kit-row gestures through the clip edits port, each one undo step: a row's drag, a row's drum flip
/// and a MIDI drum made on a new row, each applied, undone and redone.
void kitRowGesturesTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type == ClipType::INSTRUMENT && cl->output != nullptr && cl->output->type == OutputType::KIT
		    && std::ssize(((InstrumentClip*)cl)->noteRows) >= 2 && ((InstrumentClip*)cl)->noteRows[0].row_id()
		    && ((InstrumentClip*)cl)->noteRows[1].row_id()) {
			clip = (InstrumentClip*)cl;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-kit-clip-for-row-gestures\n");
		return;
	}
	std::fprintf(io.out, "# target kit-row-gestures\n");
	song->setCurrentClip(clip);
	actionLogger.deleteAllLogs();
	const deluge::project::NoteRowId first = *clip->noteRows[0].row_id();
	const deluge::project::NoteRowId second = *clip->noteRows[1].row_id();
	const auto in_order = [&](deluge::project::NoteRowId a, deluge::project::NoteRowId b) {
		return clip->noteRows[0].row_id() == a && clip->noteRows[1].row_id() == b;
	};

	const deluge::project::ClipId clip_id{clip->id()};
	check(deluge::ports::clip_edits().move_kit_row({.clip = clip_id, .row = first}, 1),
	      "row-drag: the port moves the row");
	check(actionLogger.firstAction[BEFORE] != nullptr, "row-drag: an undo step");
	check(in_order(second, first), "row-drag: the rows swap");
	check_topology("row-drag");
	revert_checked(BEFORE, false, false);
	check(in_order(first, second), "row-drag: undone");
	revert_checked(AFTER, false, false);
	check(in_order(second, first), "row-drag: redone");
	revert_checked(BEFORE, false, false);
	actionLogger.deleteAllLogs();

	// The flip of row 0 to the next drum no row plays: a spare one, added with no undo step
	auto* kit = static_cast<Kit*>(clip->output);
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::AddKitRow spare{
	    deluge::project::TrackId{kit->id().value_or(0)}, INT32_MAX,
	    deluge::project::DocDrum::with_identity({.drum_type = DrumType::GATE, .channel = 3})};
	check(deluge::edits::apply(ctx, spare, nullptr) == Error::NONE && spare.id(), "row-flip: a spare drum");
	const Drum* before = clip->noteRows[0].drum;
	if (spare.id()) {
		(void)deluge::ports::clip_edits().flip_drum({.clip = clip_id, .row = first}, 1);
		const Drum* after = clip->noteRows[0].drum;
		check(after != before, "row-flip: the row plays another drum");
		check(actionLogger.firstAction[BEFORE] != nullptr, "row-flip: an undo step");
		check_topology("row-flip");
		revert_checked(BEFORE, false, false);
		check(clip->noteRows[0].drum == before, "row-flip: undone");
		revert_checked(AFTER, false, false);
		check(clip->noteRows[0].drum == after, "row-flip: redone");
		revert_checked(BEFORE, false, false);
	}
	actionLogger.deleteAllLogs();
	if (spare.id()) {
		deluge::edits::RemoveKitRow drop{deluge::project::TrackId{kit->id().value_or(0)}, *spare.id()};
		check(deluge::edits::apply(ctx, drop, nullptr) == Error::NONE, "row-flip: the spare drum goes");
	}

	// A MIDI drum on a new row above the others: the row and its kit row one step
	const auto rows = std::ssize(clip->noteRows);
	const auto drums = std::ranges::distance(kit->drums());
	const std::optional<deluge::project::NoteRowAddress> made =
	    deluge::ports::clip_edits()
	        .create_drum_row(deluge::project::ClipAddress{.clip_id = clip->id()},
			                 deluge::ui::scenes::bind::KitRowEnd::Highest, DrumType::MIDI)
	        .value_or(std::nullopt);
	check(made.has_value() && std::ssize(clip->noteRows) == rows + 1
	          && std::ranges::distance(kit->drums()) == drums + 1,
	      "drum-row: a row and its drum");
	check(actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->nextAction == nullptr,
	      "drum-row: one undo step");
	check_topology("drum-row");
	revert_checked(BEFORE, false, false);
	check(std::ssize(clip->noteRows) == rows && std::ranges::distance(kit->drums()) == drums, "drum-row: undone");
	revert_checked(AFTER, false, false);
	check(std::ssize(clip->noteRows) == rows + 1 && std::ranges::distance(kit->drums()) == drums + 1,
	      "drum-row: redone");
	revert_checked(BEFORE, false, false);
	actionLogger.deleteAllLogs();
	song->setCurrentClip(nullptr);
}

/// The session view's clip gestures as undo steps: a clone, the delete of a clip whose track keeps another, and a
/// clip dragged up one place. Each undone and redone, with the same clip object back each time. The arranger's move to
/// the session reads its pressed pad, so its Edit is pinned by clip_edits_spec; the gestures that make or drop a track,
/// the grid's and the delete of a clip with arrangement instances are not undoable yet.
/// Two session instrument clips on different outputs, neither recording nor the sync-scaling clip: their view states
/// stay apart (a kit's selected row is its kit's). Null when the song has no two.
std::pair<InstrumentClip*, InstrumentClip*> two_view_clips(Song* song) {
	InstrumentClip* first = nullptr;
	for (Clip* clip : song->live.clips.session_clips) {
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr || clip->getCurrentlyRecordingLinearly()
		    || clip == song->getSyncScalingClip()) {
			continue;
		}
		if (first == nullptr) {
			first = static_cast<InstrumentClip*>(clip);
		}
		else if (clip->output != first->output) {
			return {first, static_cast<InstrumentClip*>(clip)};
		}
	}
	return {nullptr, nullptr};
}

/// The song's sync-scaling state: its clip, the input tick scale and the tick magnitude.
struct SyncScalingState {
	const Clip* clip;
	uint32_t scale;
	int32_t magnitude;
	bool operator==(const SyncScalingState&) const = default;
};

SyncScalingState sync_scaling_state(Song& song) {
	return {song.getSyncScalingClip(), song.getInputTickScale(), settings_of(song).clock_scale};
}

/// @brief The SYNC_SCALING gesture's write: the song's sync-scaling clip becomes the one numbered @p clip_id (none for
///        -1), through the app's write port, as the global controls write it; its step closed.
void write_sync_scaling(int32_t clip_id) {
	(void)deluge::ports::host_ports().writes->write({.target = {.kind = deluge::ui::scenes::bind::Target::Kind::MODEL,
	                                                            .path = "syncScalingClip",
	                                                            .group = deluge::project::SettingGroupId::SONG},
	                                                 .menu_value = clip_id});
	if (actionLogger.firstAction[BEFORE] != nullptr) {
		actionLogger.firstAction[BEFORE]->openForAdditions = false;
	}
}

/// @return Two session clips of different lengths, neither recording nor arrangement-only; null when the song has none.
std::pair<Clip*, Clip*> two_scaling_clips(Song* song) {
	Clip* first = nullptr;
	for (Clip* clip : song->live.clips.session_clips) {
		if (clip->output == nullptr || clip->getCurrentlyRecordingLinearly() || clip->isArrangementOnlyClip()) {
			continue;
		}
		if (first == nullptr) {
			first = clip;
		}
		else if (clip->loopLength() != first->loopLength()) {
			return {first, clip};
		}
	}
	return {nullptr, nullptr};
}

/// @return Whether the step numbered @p serial is still in the undo log.
bool step_logged(uint32_t serial) {
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		if (step->serial == serial) {
			return true;
		}
	}
	return false;
}

/// @return The song's own setting at @p path, as its record holds it.
std::optional<int64_t> song_setting(Song& song, std::string_view path) {
	const std::optional<deluge::serialization::Value> value = deluge::project::read_setting(
	    song.project, {deluge::project::SettingGroupId::SONG, deluge::project::SongAddress{}}, path);
	return value ? deluge::serialization::int_of(&*value) : std::nullopt;
}

/// A song setting at @p path written as the song menu writes it, to @p to: one undo step after an older one, which
/// stays; undo gives back the value before and redo the value after, the clock following the record throughout.
void song_setting_leg(Song& song, const std::string& name, std::string_view path, int64_t to) {
	actionLogger.deleteAllLogs();
	Action* older = actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED);
	const uint32_t olderSerial = older != nullptr ? older->serial : 0;
	actionLogger.closeAction(ActionType::MISC);
	const std::optional<int64_t> before = song_setting(song, path);
	deluge::edits::songSettingFor(path, deluge::serialization::Value::make_integer(to));
	if (actionLogger.firstAction[BEFORE] != nullptr) {
		actionLogger.firstAction[BEFORE]->openForAdditions = false;
	}
	const std::optional<int64_t> after = song_setting(song, path);
	check(after == std::optional<int64_t>{to} && after != before, (name + ": the write sets the value").c_str());
	check(actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->serial != olderSerial,
	      (name + ": the write is an undo step").c_str());
	revert_checked(BEFORE, false, false);
	check(song_setting(song, path) == before, (name + ": undo gives back the value before").c_str());
	check(clock_follows(song), (name + ": the clock follows the undo").c_str());
	check(olderSerial != 0 && step_logged(olderSerial), (name + ": the older step stays").c_str());
	revert_checked(AFTER, false, false);
	check(song_setting(song, path) == after, (name + ": redo gives back the value after").c_str());
	actionLogger.deleteAllLogs();
}

/// The reverb, the swing interval and a disabled scale, written from the song menu, each undo as a step; the reverb's
/// engine follows the record.
void songSettingsUndoTarget(Song* song) {
	std::fprintf(io.out, "# target song-settings-undo\n");
	const float room = settings_of(*song).reverb.room_size;
	const int64_t room_to = deluge::project::q31_of(room < 0.5F ? 0.8F : 0.2F);
	song_setting_leg(*song, "song-settings: reverb", "reverb/roomSize", room_to);
	check(deluge::project::q31_of(AudioEngine::reverb.settings().room_size)
	          == deluge::project::q31_of(settings_of(*song).reverb.room_size),
	      "song-settings: the engine's reverb follows the redo");
	revert_checked(BEFORE, false, false);
	const int64_t interval = song_setting(*song, "swingInterval").value_or(0);
	song_setting_leg(*song, "song-settings: swing interval", "swingInterval", interval == 5 ? 6 : 5);
	const int64_t disabled = song_setting(*song, "scales/disabled/1").value_or(0);
	song_setting_leg(*song, "song-settings: disabled scale", "scales/disabled/1", disabled != 0 ? 0 : 1);
}

/// @return The master tempo lane's value where the song plays, in hundredths of a BPM.
int32_t tempo_lane_value(Song& song) {
	const deluge::players::ManagerReads manager{song.paramManager};
	return song.reads(manager).unpatched(deluge::bridge::unpatchedIndex(deluge::host::chains::param::kTempo));
}

/// Three tempo knob turns make one step; its undo gives back the tempo, the master tempo lane keeping the last turn.
void tempoKnobRunTarget(Song* song) {
	std::fprintf(io.out, "# target tempo-knob-run\n");
	actionLogger.deleteAllLogs();
	const uint64_t before = tick_of(*song);
	const int32_t lane_before = tempo_lane_value(*song);
	const float bpm = playbackHandler.calculateBPM(song->getTimePerTimerTickFloat());
	for (int32_t turn = 1; turn <= 3; turn++) {
		deluge::edits::set_tempo_bpm(*song, bpm + static_cast<float>(turn),
		                             {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::ALLOWED});
	}
	check(tick_of(*song) != before, "tempo-knob-run: the turns set the tempo");
	const int32_t lane_turned = tempo_lane_value(*song);
	check(lane_turned != lane_before, "tempo-knob-run: the turns set the tempo lane");
	check(actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->nextAction == nullptr,
	      "tempo-knob-run: three turns make one step");
	revert_checked(BEFORE, false, false);
	check(tick_of(*song) == before, "tempo-knob-run: undo gives back the tempo");
	check(clock_follows(*song), "tempo-knob-run: the clock follows the undo");
	// The lane's unautomated value is no step's, as on the base: the undo leaves it at the last turn's
	check(tempo_lane_value(*song) == lane_turned, "tempo-knob-run: undo leaves the tempo lane at the last turn");
	actionLogger.deleteAllLogs();
}

/// A tempo step, then reverb, swing and sync-scaling steps: undoing them leaves the tempo set, and a fourth undo gives
/// back the tempo alone, refusing nothing.
void olderTempoUndoTarget(Song* song) {
	auto [clip, other] = two_scaling_clips(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-clip-for-older-tempo-undo\n");
		return;
	}
	std::fprintf(io.out, "# target older-tempo-undo\n");
	write_sync_scaling(-1);
	actionLogger.deleteAllLogs();
	const deluge::project::SongSettings before = settings_of(*song);
	check(apply_tempo(static_cast<double>(before.samples_per_timer_tick_big >> 32) + 3.0, kTempoStep) == Error::NONE,
	      "older-tempo-undo: the tempo step");
	const uint64_t tempo = tick_of(*song);
	deluge::edits::songSettingFor("reverb/roomSize", deluge::serialization::Value::make_integer(deluge::project::q31_of(
	                                                     before.reverb.room_size < 0.5F ? 0.8F : 0.2F)));
	check(apply_swing(static_cast<int8_t>(before.groove.swing_amount == 7 ? 8 : 7),
	                  {.type = ActionType::SWING_CHANGE, .addition = ActionAddition::NOT_ALLOWED})
	          == Error::NONE,
	      "older-tempo-undo: the swing step");
	write_sync_scaling(static_cast<int32_t>(clip->id()));
	for (int32_t undo = 0; undo < 3; undo++) {
		revert_checked(BEFORE, false, false);
	}
	check(tick_of(*song) == tempo, "older-tempo-undo: the newer undos leave the tempo set");
	check(settings_of(*song).reverb == before.reverb && settings_of(*song).groove == before.groove
	          && settings_of(*song).sync_scaling == before.sync_scaling,
	      "older-tempo-undo: the newer undos give back reverb, swing and sync scaling");
	check(actionLogger.revert(BEFORE, false, false), "older-tempo-undo: the tempo undo is not refused");
	check(tick_of(*song) == before.samples_per_timer_tick_big, "older-tempo-undo: the tempo goes back");
	check(clock_follows(*song), "older-tempo-undo: the clock follows");
	actionLogger.deleteAllLogs();
}

/// The first loop recording's tempo lands in the take's step: its undo gives back the tempo before.
void recordingTempoTarget(Song* song) {
	std::fprintf(io.out, "# target recording-tempo\n");
	actionLogger.deleteAllLogs();
	const uint64_t before = tick_of(*song);
	const uint64_t loop = static_cast<uint64_t>(song->getTimePerTimerTickFloat() * 96.0F * 3.0F);
	(void)playbackHandler.setTempoFromAudioClipLength(loop);
	check(tick_of(*song) != before, "recording-tempo: the loop sets the tempo");
	check(actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->type == ActionType::RECORD,
	      "recording-tempo: in a recording step");
	revert_checked(BEFORE, false, false);
	check(tick_of(*song) == before, "recording-tempo: its undo gives back the tempo");
	check(clock_follows(*song), "recording-tempo: the clock follows");
	actionLogger.deleteAllLogs();
}

/// Sync scaling set to one clip, moved to another, then cleared, each an undo step after an older one, which stays:
/// each undo gives back the clip, input tick scale and tick magnitude before it, and each redo those after.
void syncScalingTarget(Song* song) {
	auto [a, b] = two_scaling_clips(song);
	if (a == nullptr) {
		std::fprintf(io.out, "# no-two-clips-for-sync-scaling\n");
		return;
	}
	std::fprintf(io.out, "# target sync-scaling\n");
	write_sync_scaling(-1);
	Action* older = actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED);
	const uint32_t olderSerial = older != nullptr ? older->serial : 0;
	actionLogger.closeAction(ActionType::MISC);
	for (const int32_t to : {static_cast<int32_t>(a->id()), static_cast<int32_t>(b->id()), -1}) {
		const SyncScalingState before = sync_scaling_state(*song);
		const Action* const prior = actionLogger.firstAction[BEFORE];
		write_sync_scaling(to);
		const SyncScalingState after = sync_scaling_state(*song);
		check(after.clip == (to < 0 ? nullptr : song->clipForId(static_cast<uint32_t>(to))),
		      "sync-scaling: the write sets the clip");
		check(actionLogger.firstAction[BEFORE] != prior, "sync-scaling: the write is an undo step");
		revert_checked(BEFORE, false, false);
		check(sync_scaling_state(*song) == before, "sync-scaling: undo gives back the clip, scale and magnitude");
		revert_checked(AFTER, false, false);
		check(sync_scaling_state(*song) == after, "sync-scaling: redo gives back the clip, scale and magnitude");
	}
	check(olderSerial != 0 && step_logged(olderSerial), "sync-scaling: the older step survives the gesture");
}

/// Sync scaling set to a clip, cleared, and the clip deleted: undoing the delete brings the clip back by its id, and
/// undoing the clear makes it the sync-scaling clip again.
void syncScalingClipGoneTarget(Song* song) {
	// A session clip with no arrangement instances, and another left (the last may not go): its delete takes it out of
	// the song, not to the arrangement's list
	Clip* a = nullptr;
	const auto real =
	    std::ranges::count_if(song->live.clips.session_clips, [](const Clip* clip) { return !clip->isPendingOverdub; });
	for (Clip* clip : song->live.clips.session_clips) {
		if (a == nullptr && real > 1 && clip->output != nullptr && !clip->getCurrentlyRecordingLinearly()
		    && !clip->output->clipHasInstance(*song, clip)) {
			a = clip;
		}
	}
	if (a == nullptr) {
		std::fprintf(io.out, "# no-two-clips-for-sync-scaling-gone\n");
		return;
	}
	std::fprintf(io.out, "# target sync-scaling-clip-gone\n");
	const uint32_t id = a->id();
	write_sync_scaling(static_cast<int32_t>(id));
	const SyncScalingState set = sync_scaling_state(*song);
	write_sync_scaling(-1);
	check(deluge::model::session_model::remove_clip(*a, true).has_value(), "sync-scaling-gone: the clip goes");
	if (actionLogger.firstAction[BEFORE] != nullptr) {
		actionLogger.firstAction[BEFORE]->openForAdditions = false;
	}
	check(song->clipForId(id) == nullptr, "sync-scaling-gone: the clip is gone");
	revert_checked(BEFORE, false, false);
	check(song->clipForId(id) != nullptr, "sync-scaling-gone: undo brings the clip back by its id");
	revert_checked(BEFORE, false, false);
	const SyncScalingState back = sync_scaling_state(*song);
	check(back.clip == song->clipForId(id) && back.scale == set.scale && back.magnitude == set.magnitude,
	      "sync-scaling-gone: undoing the clear makes the clip the sync-scaling clip again");
	write_sync_scaling(-1);
}

/// Sync scaling set to a clip and cleared, then the clip gone with no step (no gesture's delete): undoing the clear is
/// refused, changing nothing, and the history stays. Late in the run: the clip is gone from the song for good.
void syncScalingRefusedTarget(Song* song) {
	Clip* again = nullptr;
	const auto real =
	    std::ranges::count_if(song->live.clips.session_clips, [](const Clip* clip) { return !clip->isPendingOverdub; });
	for (Clip* clip : song->live.clips.session_clips) {
		if (again == nullptr && real > 1 && clip->output != nullptr && !clip->getCurrentlyRecordingLinearly()
		    && !clip->output->clipHasInstance(*song, clip)) {
			again = clip;
		}
	}
	if (again == nullptr) {
		std::fprintf(io.out, "# no-clip-for-sync-scaling-refused\n");
		return;
	}
	std::fprintf(io.out, "# target sync-scaling-refused\n");
	const uint32_t id = again->id();
	write_sync_scaling(static_cast<int32_t>(id));
	write_sync_scaling(-1);
	const Action* const clear = actionLogger.firstAction[BEFORE];
	check(deluge::model::session_model::remove_clip(*again, false).has_value(), "sync-scaling-gone: the clip goes");
	const SyncScalingState cleared = sync_scaling_state(*song);
	check(!actionLogger.revert(BEFORE, false, false), "sync-scaling-gone: undoing the clear of a clip gone is refused");
	check(actionLogger.firstAction[BEFORE] == clear && clear != nullptr,
	      "sync-scaling-gone: the refused undo keeps the history");
	check(sync_scaling_state(*song) == cleared, "sync-scaling-gone: the refused undo changes nothing");
}

/// A step that reorders two clips, with their view states changed after it opened: undo and redo with navigation give
/// each clip its own state back, wherever the clips are.
void clipStatesTarget(Song* song) {
	auto [a, b] = two_view_clips(song);
	if (a == nullptr) {
		std::fprintf(io.out, "# no-two-clips-for-states\n");
		return;
	}
	std::fprintf(io.out, "# target clip-states\n");
	actionLogger.deleteAllLogs();
	a->yScroll = 5;
	a->wrapEditLevel = 96;
	b->yScroll = 9;
	b->wrapEditLevel = 48;
	ClipArray& session = song->live.clips.session_clips;
	const int32_t b_at = session.getIndexForClip(b);
	deluge::edits::Context ctx{*song, song->project};
	deluge::edits::MoveClip move{deluge::project::ClipId{a->id()}, b_at};
	check(deluge::edits::apply(
	          ctx, move,
	          deluge::edits::StepOpening{.type = ActionType::CLIP_EDIT, .addition = ActionAddition::NOT_ALLOWED})
	          == Error::NONE,
	      "clip states: the move applies");
	a->yScroll = 15; // the step's scrolls after: as the view left them
	b->yScroll = 19;
	actionLogger.updateAction(actionLogger.firstAction[BEFORE]);
	a->yScroll = 77;
	b->yScroll = 88;
	check(actionLogger.revert(BEFORE, false, true), "clip states: undone");
	check(a->yScroll == 5 && a->wrapEditLevel == 96, "clip states: undone, the moved clip has its own state");
	check(b->yScroll == 9 && b->wrapEditLevel == 48, "clip states: undone, the other clip has its own state");
	check(actionLogger.revert(AFTER, false, true), "clip states: redone");
	check(a->yScroll == 15 && b->yScroll == 19, "clip states: redone, each clip has its scroll after the step");
	actionLogger.deleteAllLogs();
}

/// A step that changes a clip's view state and then removes it: undo with navigation brings it back with its state.
void clipBroughtBackTarget(Song* song) {
	auto [a, b] = two_view_clips(song);
	if (a == nullptr) {
		return;
	}
	std::fprintf(io.out, "# target clip-brought-back\n");
	actionLogger.deleteAllLogs();
	a->yScroll = 5;
	a->wrapEditLevel = 96;
	const uint32_t id = a->id();
	Action* step = actionLogger.getNewAction(ActionType::CLIP_EDIT, ActionAddition::NOT_ALLOWED);
	check(step != nullptr, "brought back: a step opens");
	if (step == nullptr) {
		return;
	}
	a->yScroll = 77;
	a->wrapEditLevel = 12;
	deluge::edits::Context ctx{*song, song->project};
	deluge::edits::RemoveClip remove{deluge::project::ClipId{id}};
	check(deluge::edits::apply(ctx, remove, step) == Error::NONE, "brought back: the clip is removed");
	check(actionLogger.revert(BEFORE, false, true), "brought back: undone");
	auto* back = static_cast<InstrumentClip*>(song->clipForId(id));
	check(back != nullptr && back->yScroll == 5 && back->wrapEditLevel == 96,
	      "brought back: undone, the clip has its state from before the step");
	actionLogger.deleteAllLogs();
}

/// Whether @p clip is null or a clip @p song holds: never a clip that was freed.
bool null_or_held(Song* song, Clip* clip) {
	if (clip == nullptr) {
		return true;
	}
	for (Clip* held : AllClips::everywhere(song)) {
		if (held == clip) {
			return true;
		}
	}
	return false;
}

/// A step opened in a pending overdub that is then dropped: undo with navigation leaves no freed clip current.
void currentClipGoneTarget(Song* song) {
	auto [a, b] = two_view_clips(song);
	if (a == nullptr) {
		return;
	}
	const int32_t at = song->live.clips.session_clips.getIndexForClip(a);
	Clip* overdub = song->createPendingNextOverdubBelowClip(a, at, OverDubType::Normal);
	if (overdub == nullptr || overdub == a) {
		std::fprintf(io.out, "# current-clip-gone: no pending overdub in this song\n");
		return;
	}
	std::fprintf(io.out, "# target current-clip-gone\n");
	Clip* const before = getCurrentClip();
	actionLogger.deleteAllLogs();
	song->setCurrentClip(overdub);
	Action* step = actionLogger.getNewAction(ActionType::CLIP_EDIT, ActionAddition::NOT_ALLOWED);
	check(step != nullptr, "current clip gone: a step opens");
	(void)deluge::channel::note_dropped_clip(*overdub);
	deluge::channel::remove_dropped_clips(*song);
	if (step != nullptr) {
		(void)actionLogger.revert(BEFORE, false, true);
	}
	check(null_or_held(song, getCurrentClip()), "current clip gone: undone, no freed clip is current");
	actionLogger.deleteAllLogs();

	// Again with the undo drawn, from the arranger: a step made in the gone clip's view takes no animation into it
	Clip* overdub_again = song->createPendingNextOverdubBelowClip(a, at, OverDubType::Normal);
	if (overdub_again != nullptr && overdub_again != a) {
		const std::optional<deluge::ports::view::RootKind> root_before = deluge::ui::scenes::spec::app_root_kind();
		song->setCurrentClip(overdub_again);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip); // the step made in the clip's view
		Action* drawn = actionLogger.getNewAction(ActionType::CLIP_EDIT, ActionAddition::NOT_ALLOWED);
		(void)deluge::channel::note_dropped_clip(*overdub_again);
		deluge::channel::remove_dropped_clips(*song);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		if (drawn != nullptr) {
			(void)actionLogger.revert(BEFORE, true, true);
		}
		check(null_or_held(song, getCurrentClip()), "current clip gone: undone in view, no freed clip is current");
		check(deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kArranger),
		      "current clip gone: undone in view, the arranger stays");
		actionLogger.deleteAllLogs();
		if (root_before) {
			deluge::app::seat_root(*root_before);
		}
	}
	if (before != nullptr && null_or_held(song, before)) {
		song->setCurrentClip(before);
	}
}

void clipListsTarget(Song* song) {
	ClipArray& session = song->live.clips.session_clips;
	int32_t at = -1;
	for (int32_t c = 0; c < std::min<int32_t>(std::ssize(session), kDisplayHeight - 1) && at < 0; c++) {
		Clip* clip = session[c];
		if (clip->type == ClipType::INSTRUMENT && clip->output != nullptr && clip->output->id()
		    && !clip->getCurrentlyRecordingLinearly() && clip != song->getSyncScalingClip()) {
			at = c;
		}
	}
	if (at < 0) {
		std::fprintf(io.out, "# no-clip-for-clip-lists\n");
		return;
	}
	std::fprintf(io.out, "# target clip-lists\n");
	Clip* source = session[at];
	// The row layout's gestures, the session scrolled to its top
	const SessionLayoutType layout = song->persistentView.sessionLayout;
	song->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeRows;
	song->persistentView.songViewYScroll = 0;
	actionLogger.deleteAllLogs();
	const auto ids = [&] {
		std::vector<uint32_t> list;
		for (const Clip* clip : session) {
			list.push_back(clip->id());
		}
		return list;
	};
	const std::vector<uint32_t> before = ids();

	// The session's clone of the clip on row `at` onto the row below it (the scene's call into the host).
	(void)deluge::model::session_model::clone_rows(*source, at + 1, false);
	const std::vector<uint32_t> cloned = ids();
	check(cloned.size() == before.size() + 1, "clone: the session gains a clip");
	check(actionLogger.firstAction[BEFORE] != nullptr, "clone: an undo step");
	Clip* clone = std::ssize(session) > at + 1 ? session[at + 1] : nullptr;
	check(clone != nullptr && clone != source && clone->output == source->output, "clone: on the source's track");
	check(clone != nullptr && clone->type == ClipType::INSTRUMENT
	          && totalNotes(static_cast<InstrumentClip*>(clone)) == totalNotes(static_cast<InstrumentClip*>(source)),
	      "clone: the source's notes");
	check_topology("clone");
	revert_checked(BEFORE, false, false);
	check(ids() == before, "clone: undone");
	revert_checked(AFTER, false, false);
	check(ids() == cloned && session[at + 1] == clone, "clone: redone, the same clip");

	if (clone != nullptr) {
		(void)deluge::model::session_model::remove_clip(*clone, true);
		check(ids() == before, "delete: the clip goes");
		check(actionLogger.firstAction[BEFORE] != nullptr, "delete: an undo step");
		check_topology("delete");
		revert_checked(BEFORE, false, false);
		check(ids() == cloned && session[at + 1] == clone, "delete: undone, the same clip back");
		check(totalNotes(static_cast<InstrumentClip*>(clone)) == totalNotes(static_cast<InstrumentClip*>(source)),
		      "delete: undone, its notes kept");
		revert_checked(AFTER, false, false);
		check(ids() == before, "delete: redone");
		revert_checked(BEFORE, false, false);

		song->persistentView.songViewYScroll = 0; // the delete may have scrolled
		// The held clip dragged up a row by the vertical turn (the scene's call into the host).
		(void)deluge::model::session_model::move_clip(*clone, -1);
		const std::vector<uint32_t> moved = ids();
		check(moved != cloned && moved[at] == clone->id(), "reorder: the clip moves up one");
		check(actionLogger.firstAction[BEFORE] != nullptr, "reorder: an undo step");
		check_topology("reorder");
		revert_checked(BEFORE, false, false);
		check(ids() == cloned, "reorder: undone");
		revert_checked(AFTER, false, false);
		check(ids() == moved, "reorder: redone");
	}
	actionLogger.deleteAllLogs();
	song->persistentView.songViewYScroll = 0;
	song->persistentView.sessionLayout = layout;
}

/// The session view's delete of a clip arrangement instances play, as one undo step: its back-to-back repeat merged
/// into the instance before it, a unique clone handed in for its further instance, and the clip moved to the
/// arrangement-only list. Undone, the instances and the session clip are back and the clone is unlisted; redone, the
/// same clone plays again.
void sessionDeleteWithInstancesTarget(Song* song) {
	ClipArray& session = song->live.clips.session_clips;
	int32_t at = -1;
	for (int32_t c = 0; c < std::min<int32_t>(std::ssize(session), kDisplayHeight - 1) && at < 0; c++) {
		Clip* clip = session[c];
		if (clip->type == ClipType::INSTRUMENT && clip->output != nullptr && clip->output->id()
		    && !clip->getCurrentlyRecordingLinearly() && clip != song->getSyncScalingClip()
		    && !clip->output->clipHasInstance(*song, clip)) {
			at = c;
		}
	}
	if (at < 0) {
		std::fprintf(io.out, "# no-clip-for-session-delete-with-instances\n");
		return;
	}
	std::fprintf(io.out, "# target session-delete-with-instances\n");
	Clip* clip = session[at];
	Output* output = clip->output;
	const deluge::project::TrackId track{output->id().value_or(0)};
	const int32_t length = clip->loopLength();
	deluge::edits::Context ctx{*song, song->project};
	int32_t free_pos = 0;
	for (const deluge::model::InstanceView instance : arranged(*output)) {
		free_pos = std::max(free_pos, instance.pos + instance.length);
	}
	// The clip at free_pos, its repeat right after, and again one length further on
	std::vector<deluge::project::InstanceId> ids;
	for (const int32_t pos : {free_pos, free_pos + length, free_pos + 3 * length}) {
		deluge::edits::AddInstance add{track,
		                               {.clip = deluge::project::ClipId{clip->id()}, .pos = pos, .length = length}};
		(void)deluge::edits::apply(ctx, add, nullptr);
		ids.push_back(add.added().value_or(deluge::project::InstanceId{0}));
	}
	const auto plays = [&](deluge::project::InstanceId id) -> Clip* {
		const std::optional<int32_t> index = arranged(*output).index_of(id);
		return index ? arranged(*output)[*index].clip : nullptr;
	};
	const auto length_of = [&](deluge::project::InstanceId id) {
		const std::optional<int32_t> index = arranged(*output).index_of(id);
		return index ? arranged(*output)[*index].length : -1;
	};
	const auto in_session = [&] { return session.getIndexForClip(clip); };
	const auto arrangement_only = [&](Clip* c) {
		return c != nullptr && song->live.clips.arrangement_only_clips.getIndexForClip(c) >= 0;
	};
	const auto only_edits = [] {
		const Action* step = actionLogger.firstAction[BEFORE];
		if (step == nullptr) {
			return false;
		}
		for (const Consequence* c = step->firstConsequence; c != nullptr; c = c->next) {
			if (c->type != Consequence::CONSEQUENCE_EDIT) {
				return false;
			}
		}
		return true;
	};
	const SessionLayoutType layout = song->persistentView.sessionLayout;
	song->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeRows;
	song->persistentView.songViewYScroll = 0;
	actionLogger.deleteAllLogs();

	(void)deluge::model::session_model::remove_clip(*clip, true);
	Clip* clone = plays(ids[2]);
	const auto deleted = [&] {
		return in_session() < 0 && arrangement_only(clip) && plays(ids[0]) == clip && length_of(ids[0]) == 2 * length
		       && !arranged(*output).index_of(ids[1]) && clone != nullptr && clone != clip && arrangement_only(clone)
		       && plays(ids[2]) == clone;
	};
	check(deleted(),
	      "delete-with-instances: the repeat merged, a clone for the further instance, the clip arrangement-only");
	check(actionLogger.firstAction[BEFORE] != nullptr, "delete-with-instances: an undo step");
	check(only_edits(), "delete-with-instances: the step holds Edit inverses only");
	check_topology("delete-with-instances");
	revert_checked(BEFORE, false, false);
	check(in_session() == at && !arrangement_only(clip) && plays(ids[0]) == clip && length_of(ids[0]) == length
	          && plays(ids[1]) == clip && plays(ids[2]) == clip && !arrangement_only(clone),
	      "delete-with-instances: undone, the session clip and its three instances back, the clone unlisted");
	revert_checked(AFTER, false, false);
	check(deleted(), "delete-with-instances: redone, the same clone");
	revert_checked(BEFORE, false, false);
	for (const deluge::project::InstanceId id : ids) {
		deluge::edits::RemoveInstance remove{track, id};
		(void)deluge::edits::apply(ctx, remove, nullptr);
	}
	check_topology("delete-with-instances' end");
	actionLogger.deleteAllLogs(); // lets go of the clone: the snapshot is withdrawn until the next publish
	song->persistentView.songViewYScroll = 0;
	song->persistentView.sessionLayout = layout;
}

/// Recording begun by a launch, as one RECORD step by id: a pending overdub's (undo removes it and turns its source
/// back on; redo brings back the same object) and an empty clip's (undo aborts it and turns it off; redo turns it on).
/// The recordings begin as playback starts with recording on (Session::afterMoveToPos, the one start the interaction
/// The audio tracks of @p song, in output order.
std::vector<Output*> audio_tracks(Song* song) {
	std::vector<Output*> tracks;
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == OutputType::AUDIO && output->id()) {
			tracks.push_back(output);
		}
	}
	return tracks;
}

/// Whether each of @p outputs has no active clip or one on itself: a clip is active only on its own output.
bool active_clips_own(std::initializer_list<Output*> outputs) {
	return std::ranges::all_of(outputs, [](Output* output) {
		return output->getActiveClip() == nullptr || output->getActiveClip()->output == output;
	});
}

/// The audio rows @p instance could be dragged onto in @p song: another audio track with nothing over its span and no
/// active session clip.
std::vector<Output*> drag_targets(Song* song, const std::vector<Output*>& tracks, Output* from,
                                  const deluge::model::InstanceView& instance) {
	std::vector<Output*> targets;
	for (Output* to : tracks) {
		bool overlaps = false; // the target row has something over [pos, pos + length)
		for (const deluge::model::InstanceView other : deluge::model::instances_of(*song, *to)) {
			overlaps =
			    overlaps || (other.pos < instance.pos + instance.length && instance.pos < other.pos + other.length);
		}
		if (to != from && !overlaps && !song->doesOutputHaveActiveClipInSession(to)) {
			targets.push_back(to);
		}
	}
	return targets;
}

/// The instances on @p output, copied out of the list that reads them.
std::vector<deluge::model::InstanceView> instances_on(Song* song, Output& output) {
	std::vector<deluge::model::InstanceView> instances;
	for (const deluge::model::InstanceView instance : deluge::model::instances_of(*song, output)) {
		instances.push_back(instance);
	}
	return instances;
}

/// The pad of @p instance on @p from held and dragged over each row of @p path in turn at its place, through the
/// arranger's edits: one hold.
/// @return Whether every place was valid.
bool drag_along(Output& from, deluge::project::InstanceId instance, std::initializer_list<Output*> path) {
	Output* at = &from;
	bool valid = true;
	for (Output* to : path) {
		const std::optional<deluge::model::InstanceView> view =
		    deluge::model::instance_view(*currentSong, *at, instance);
		if (view
		    && deluge::ports::arrangement_edits().move_instance(
		        deluge::project::TrackId{at->id().value_or(0)}, instance,
		        {.track = deluge::project::TrackId{to->id().value_or(0)}, .pos = view->pos})) {
			at = to;
		}
		else {
			valid = false;
		}
	}
	return valid;
}

/// The arranger's drag of an audio instance to another audio row is one step that moves the instance and its clip
/// together: undone, both are back on their track; redone, both move again, the same clip and instance; each output's
/// active clip is its own throughout. A hold that drags over three rows is one step too. A clip with another instance
/// on its row is refused, nothing moving.
void audioDragTarget(Song* song) {
	const std::vector<Output*> tracks = audio_tracks(song);
	bool dragged = false;
	bool refused = false;
	for (Output* from : tracks) {
		const std::vector<deluge::model::InstanceView> instances = instances_on(song, *from);
		for (const deluge::model::InstanceView& instance : instances) {
			if (instance.clip == nullptr || instance.clip->getCurrentlyRecordingLinearly()) {
				continue;
			}
			const std::vector<Output*> targets = drag_targets(song, tracks, from, instance);
			if (targets.empty()) {
				continue;
			}
			Clip* clip = instance.clip;
			Output* to = targets[0];
			const bool shared = std::ranges::count(instances, clip, &deluge::model::InstanceView::clip) != 1;
			if (shared && !refused) {
				refused = true;
				std::fprintf(io.out, "# target audio-drag-refused\n");
				actionLogger.deleteAllLogs();
				check(!drag_along(*from, instance.id, {to}),
				      "audio drag of a clip with another instance on its row: refused");
				check(clip->output == from && deluge::model::instance_view(*song, *from, instance.id).has_value()
				          && actionLogger.firstAction[BEFORE] == nullptr,
				      "audio drag refused: nothing moved, no step");
				continue;
			}
			if (shared || dragged) {
				continue;
			}
			dragged = true;
			std::fprintf(io.out, "# target audio-drag\n");
			actionLogger.deleteAllLogs();
			check(drag_along(*from, instance.id, {to}), "audio drag: the place is valid");
			check(clip->output == to && deluge::model::instance_view(*song, *to, instance.id).has_value(),
			      "audio drag: the instance and its clip on the new track");
			check(active_clips_own({from, to}), "audio drag: each output's active clip its own");
			check_topology("an audio drag");
			revert_checked(BEFORE, false, false);
			check(clip->output == from && deluge::model::instance_view(*song, *from, instance.id).has_value(),
			      "audio drag undone: the instance and its clip back on their track");
			check(active_clips_own({from, to}), "audio drag undone: each output's active clip its own");
			revert_checked(AFTER, false, false);
			check(clip->output == to && deluge::model::instance_view(*song, *to, instance.id).has_value(),
			      "audio drag redone: both moved again, the same clip and instance");
			check(active_clips_own({from, to}), "audio drag redone: each output's active clip its own");
			revert_checked(BEFORE, false, false);
			if (targets.size() >= 2) {
				Output* last = targets[1];
				std::fprintf(io.out, "# target audio-drag-hold\n");
				actionLogger.deleteAllLogs();
				check(drag_along(*from, instance.id, {to, last}), "audio drag over two rows: every place valid");
				check(clip->output == last && deluge::model::instance_view(*song, *last, instance.id).has_value(),
				      "audio drag over two rows: on the last");
				check(actionLogger.firstAction[BEFORE] != nullptr
				          && actionLogger.firstAction[BEFORE]->nextAction == nullptr,
				      "audio drag over two rows: one undo step");
				revert_checked(BEFORE, false, false);
				check(clip->output == from && deluge::model::instance_view(*song, *from, instance.id).has_value(),
				      "audio drag over two rows undone: back where the hold began");
				check(active_clips_own({from, to, last}), "audio drag over two rows undone: active clips their own");
			}
			actionLogger.deleteAllLogs();
		}
	}
	if (!dragged) {
		std::fprintf(io.out, "# no-audio-drag\n");
	}
}

/// Audio-output navigation on an audio clip with no instances is one step per turn: undone, the clip is back on its
/// track; redone, on the next one again.
void audioOutputNavTarget(Song* song) {
	if (audio_tracks(song).size() < 2) {
		std::fprintf(io.out, "# no-audio-nav\n");
		return;
	}
	for (Clip* clip : song->live.clips.session_clips) {
		if (clip->type != ClipType::AUDIO || clip->output->clipHasInstance(*song, clip)
		    || clip->getCurrentlyRecordingLinearly()) {
			continue;
		}
		Output* from = clip->output;
		actionLogger.deleteAllLogs();
		// The audio clip's own view is the root while SHIFT and the select encoder move it (in the session view the
		// turn moves nothing): the turn's availability and mod LEDs read it
		const std::optional<deluge::ports::view::RootKind> root = deluge::ui::scenes::spec::app_root_kind();
		Clip* const current = getCurrentClip();
		song->setCurrentClip(clip);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kAudioClip);
		deluge::model::output_swaps::navigate_audio_outputs(1, *static_cast<AudioClip*>(clip),
		                                                    deluge::ports::swap_context());
		if (root) {
			deluge::app::seat_root(*root); // the driver always has a root to put back
		}
		song->setCurrentClip(current);
		Output* to = clip->output;
		if (to == from) {
			continue; // every other audio track has an active session clip
		}
		std::fprintf(io.out, "# target audio-nav\n");
		check(actionLogger.firstAction[BEFORE] != nullptr, "audio nav: one undo step");
		check_topology("an audio-output turn");
		revert_checked(BEFORE, false, false);
		check(clip->output == from, "audio nav undone: back on its track");
		revert_checked(AFTER, false, false);
		check(clip->output == to, "audio nav redone: on the next track again");
		revert_checked(BEFORE, false, false);
		actionLogger.deleteAllLogs();
		return;
	}
	std::fprintf(io.out, "# no-audio-nav\n");
}

/// tier makes: this driver has no render to reach a launch event).
void recordingStartTarget(Song* song) {
	Clip* source = nullptr;
	int32_t at = -1;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips); c++) {
		Clip* clip = song->live.clips.session_clips[c];
		if (clip->type == ClipType::INSTRUMENT && clip->output != nullptr && clip->output->type == OutputType::SYNTH
		    && clip->output->id() && !clip->getCurrentlyRecordingLinearly() && clip != song->getSyncScalingClip()
		    && clip->shouldCloneForOverdubs()) {
			source = clip;
			at = c;
			break;
		}
	}
	if (source == nullptr) {
		std::fprintf(io.out, "# no-clip-for-recording-start\n");
		return;
	}
	std::fprintf(io.out, "# target recording-start\n");
	const auto kinds = [] {
		std::vector<int> found;
		if (const Action* step = actionLogger.firstAction[BEFORE]) {
			for (const Consequence* c = step->firstConsequence; c != nullptr; c = c->next) {
				found.push_back(c->type);
			}
		}
		return found;
	};
	// Whether the newest step holds @p fact's kind for its clip
	const auto began = [](const deluge::edits::TakeFact& fact) {
		const Action* step = actionLogger.firstAction[BEFORE];
		if (step == nullptr) {
			return false;
		}
		return std::ranges::any_of(step->facts(), [&](const deluge::edits::TakeFact& held) {
			if (held.index() != fact.index()) {
				return false;
			}
			const auto clip_of = [](const auto& f) -> std::optional<deluge::project::ClipId> {
				if constexpr (requires { f.clip; }) {
					return f.clip;
				}
				else {
					return std::nullopt;
				}
			};
			return std::visit(clip_of, held) == std::visit(clip_of, fact);
		});
	};
	const auto stop = [] {
		if (playbackHandler.playbackState) {
			playbackHandler.endPlayback();
		}
		playbackHandler.recording = RecordingMode::OFF;
	};
	const auto active = [&](Clip* clip) { return clip != nullptr && song->isClipActive(clip); };
	Clip* const current_before = getCurrentClip();
	const bool source_active = source->activeIfNoSolo;
	source->armedForRecording = true;

	// A pending overdub below the source
	actionLogger.deleteAllLogs();
	source->activeIfNoSolo = true;
	Clip* overdub = song->createPendingNextOverdubBelowClip(source, at, OverDubType::Normal);
	check(overdub != nullptr && overdub != source, "recording-start: a pending overdub made");
	if (overdub != nullptr && overdub != source) {
		const uint32_t id = overdub->id();
		actionLogger.deleteAllLogs();
		song->setCurrentClip(source);
		playbackHandler.recording = RecordingMode::NORMAL;
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		if (!overdub->getCurrentlyRecordingLinearly()) {
			std::fprintf(io.out, "# recording-start: the overdub did not begin recording in this song\n");
			stop();
			actionLogger.deleteAllLogs();
			song->setCurrentClip(current_before);
			return;
		}
		const std::vector<int> found = kinds();
		// Other clips that began recording at the same start share the step: the overdub's start is a fact on it,
		// and its existence the oldest record
		const bool overdubStep = std::ranges::contains(found, static_cast<int>(Consequence::CONSEQUENCE_EDIT))
		                         && began(deluge::edits::OverdubBegan{deluge::project::ClipId{id}});
		check(overdubStep, "recording-start: the overdub's step holds its start and its existence, by id");
		if (!overdubStep) {
			std::fprintf(io.err, "recording-start: the overdub's step:");
			for (const int kind : found) {
				std::fprintf(io.err, " %d", kind);
			}
			std::fprintf(io.err, "\n");
		}
		revert_checked(BEFORE, false, false);
		check(song->clipForId(id) == nullptr && !song->project.clip_places.holds(deluge::project::ClipId{id}),
		      "recording-start: undone, the overdub is gone");
		// What the undo does to the session's play state is session-overdub's to judge, against the fork's
		revert_checked(AFTER, false, false);
		check(song->clipForId(id) == overdub, "recording-start: redone, the same overdub back");
		revert_checked(BEFORE, false, false);
		stop();
	}
	actionLogger.deleteAllLogs();

	// An empty clip on the source's track, playing
	deluge::edits::Context ctx{*song, song->project};
	deluge::edits::AddClip add{deluge::project::TrackId{source->output->id().value_or(0)},
	                           deluge::model::ClipList::Session, at + 1, deluge::project::ClipId{source->id()}};
	if (deluge::edits::apply(ctx, add, nullptr) == Error::NONE && add.id()) {
		Clip* empty = song->clipForId(std::to_underlying(*add.id()));
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song, empty);
		empty->clear(nullptr, stack, true, true);
		empty->armedForRecording = true;
		source->activeIfNoSolo = false;
		empty->activeIfNoSolo = true;
		(void)empty->output->setActiveClip(stack);
		actionLogger.deleteAllLogs();
		song->setCurrentClip(empty);
		playbackHandler.recording = RecordingMode::NORMAL;
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		if (empty->getCurrentlyRecordingLinearly()) {
			const std::vector<int> found = kinds();
			const bool clipStep = began(deluge::edits::TakeBegan{deluge::project::ClipId{empty->id()}});
			check(clipStep, "recording-start: the clip's step holds its begin, by id");
			if (!clipStep) {
				std::fprintf(io.err, "recording-start: the clip's step:");
				for (const int kind : found) {
					std::fprintf(io.err, " %d", kind);
				}
				std::fprintf(io.err, "\n");
			}
			revert_checked(BEFORE, false, false);
			check(!empty->getCurrentlyRecordingLinearly(), "recording-start: undone, aborted");
			revert_checked(AFTER, false, false);
		}
		else {
			std::fprintf(io.out, "# recording-start: the empty clip did not begin recording in this song\n");
		}
		stop();
		actionLogger.deleteAllLogs();
		deluge::edits::RemoveClip remove{*add.id()};
		(void)deluge::edits::apply(ctx, remove, nullptr);
		alignas(ModelStackWithAutoParam) char sourceMemory[MODEL_STACK_MAX_SIZE];
		(void)source->output->setActiveClip(setupModelStackWithTimelineCounter(sourceMemory, song, source));
	}
	source->activeIfNoSolo = source_active;
	song->setCurrentClip(current_before);
	actionLogger.deleteAllLogs();
}

/// The grid layout's clips on a track they stay on, one undo step each: a copy into another cell of its own track's
/// column, and a new clip pressed into an empty cell of a track (a clone of one of its clips, cleared). Undone, the
/// clip is gone and kept unlisted; redone, the same clip comes back first in the session list.
void gridClipsTarget(Song* song) {
	Clip* source = nullptr;
	for (Clip* clip : song->live.clips.session_clips) {
		if (clip->type == ClipType::INSTRUMENT && clip->output != nullptr && clip->output->id()
		    && !clip->getCurrentlyRecordingLinearly() && clip != song->getSyncScalingClip()) {
			source = clip;
			break;
		}
	}
	if (source == nullptr) {
		std::fprintf(io.out, "# no-clip-for-grid-clips\n");
		return;
	}
	std::fprintf(io.out, "# target grid-clips\n");
	const SessionLayoutType layout = song->persistentView.sessionLayout;
	song->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
	Clip* const current_before = getCurrentClip();
	const auto only_edits = [] {
		const Action* step = actionLogger.firstAction[BEFORE];
		if (step == nullptr) {
			return false;
		}
		for (const Consequence* c = step->firstConsequence; c != nullptr; c = c->next) {
			if (c->type != Consequence::CONSEQUENCE_EDIT) {
				return false;
			}
		}
		return true;
	};
	const auto notes_of = [](Clip* clip) {
		int32_t notes = 0;
		for (const NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
			notes += static_cast<int32_t>(row.notes().size());
		}
		return notes;
	};
	// Every undo discards the song's pending overdubs (a saved song may hold one): they are not counted
	const auto settled = [&] {
		size_t clips = 0;
		for (const Clip* clip : song->live.clips.session_clips) {
			clips += clip->isPendingOverdub ? 0 : 1;
		}
		return clips;
	};
	const auto leg = [&](const char* what, auto make, bool cleared) {
		actionLogger.deleteAllLogs();
		const size_t before = settled();
		Clip* made = make();
		if (made == nullptr) {
			std::fprintf(io.out, "# grid-clips: %s made nothing\n", what);
			return;
		}
		const deluge::project::ClipId id{made->id()};
		const std::string name = what;
		check(settled() == before + 1 && song->live.clips.session_clips[0] == made && made->output == source->output,
		      (name + ": first in the session, on the source's track").c_str());
		check(!cleared || notes_of(made) == 0, (name + ": cleared").c_str());
		check(actionLogger.firstAction[BEFORE] != nullptr && only_edits(),
		      (name + ": one undo step of Edit inverses").c_str());
		check_topology(what);
		revert_checked(BEFORE, false, false);
		check(settled() == before && song->live.unlisted_clips.holds(id),
		      (name + ": undone, gone and kept unlisted").c_str());
		revert_checked(AFTER, false, false);
		check(song->live.clips.session_clips[0] == made, (name + ": redone, the same clip first").c_str());
		revert_checked(BEFORE, false, false);
		actionLogger.deleteAllLogs();
	};
	leg(
	    "grid copy on its track", [&] { return GridClipsProbe::clone(*source, source->output, source->section()); },
	    false);
	leg("grid new clip on a track", [&] { return GridClipsProbe::create(*source->output, source->section()); }, true);
	song->persistentView.sessionLayout = layout;
	song->setCurrentClip(current_before);
}

/// Every instance of every track, by track and instance id: where it starts, how long it plays and its clip.
using ArrangementByIds = std::map<std::pair<uint32_t, uint32_t>, std::tuple<int32_t, int32_t, Clip*>>;
ArrangementByIds arrangement_by_ids(Song* song) {
	ArrangementByIds all;
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		for (const deluge::model::InstanceView instance : deluge::model::instances_of(*song, *output)) {
			all[{output->id().value_or(0), static_cast<uint32_t>(instance.id)}] = {instance.pos, instance.length,
			                                                                       instance.clip};
		}
	}
	return all;
}

/// How many of the newest step's records are Edit inverses and anything else.
struct StepKinds {
	int32_t edits = 0;
	int32_t others = 0;
};
StepKinds newest_step_kinds() {
	StepKinds kinds;
	const Action* step = actionLogger.firstAction[BEFORE];
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		(c->type == Consequence::CONSEQUENCE_EDIT ? kinds.edits : kinds.others)++;
	}
	return kinds;
}

/// The arrangement's edits through the host's `ArrangementEdits`, one leg per member, each by instance id: an instance
/// added, resized, moved along its row, pointed at a session clip and at none, given a clip of its own, made unique
/// (cloned to white), its clone moved into the session, the last instance of an arrangement-only clip removed with
/// it, time inserted and deleted, and the arrangement cleared. Each is one undo step holding Edit inverses only (a time
/// shift or a clear also the song automation's own records), the topology agrees after it, and an undo then a redo
/// bring back the same ids and clips.
void arrangementEditsTarget(Song* song) {
	Output* output = nullptr;
	Clip* source = nullptr;
	for (Clip* clip : song->live.clips.session_clips) {
		if (clip->type == ClipType::INSTRUMENT && clip->output != nullptr && clip->output->id()
		    && !clip->getCurrentlyRecordingLinearly() && clip != song->getSyncScalingClip()) {
			output = clip->output;
			source = clip;
			break;
		}
	}
	if (source == nullptr) {
		std::fprintf(io.out, "# no-clip-for-arrangement-edits\n");
		return;
	}
	std::fprintf(io.out, "# target arrangement-edits\n");
	namespace bind = deluge::ui::scenes::bind;
	bind::ArrangementEdits& edits = deluge::ports::arrangement_edits();
	const deluge::project::TrackId track{output->id().value_or(0)};
	const deluge::project::ClipId source_id{source->id()};
	int32_t free_pos = 0;
	for (const deluge::model::InstanceView instance : arranged(*output)) {
		free_pos = std::max(free_pos, instance.pos + instance.length);
	}
	const int32_t loop = source->loopLength();
	const auto view_of = [&](deluge::project::InstanceId id) {
		return deluge::model::instance_view(*song, *output, id);
	};
	const auto plays = [&](deluge::project::InstanceId id) -> Clip* {
		const std::optional<deluge::model::InstanceView> view = view_of(id);
		return view ? view->clip : nullptr;
	};
	const auto arrangement_only = [&](Clip* clip) {
		return clip != nullptr && song->live.clips.arrangement_only_clips.getIndexForClip(clip) >= 0
		       && std::ranges::contains(song->project.clip_places.arrangement_only(),
		                                deluge::project::ClipId{clip->id()});
	};
	const auto one_step_of_edits = [](const char* what) {
		const StepKinds kinds = newest_step_kinds();
		check(actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->nextAction == nullptr,
		      what);
		check(kinds.edits > 0 && kinds.others == 0, what);
		check_topology(what);
	};
	// An unrecorded instance at the free position, the history empty after it
	const auto place = [&](std::optional<deluge::project::ClipId> clip, int32_t length) {
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::AddInstance add{track, {.clip = clip, .pos = free_pos, .length = length}};
		(void)deluge::edits::apply(ctx, add, nullptr);
		actionLogger.deleteAllLogs();
		return add.added().value_or(deluge::project::InstanceId{0});
	};
	const auto unplace = [&](deluge::project::InstanceId id) {
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::RemoveInstance remove{track, id};
		(void)deluge::edits::apply(ctx, remove, nullptr);
		actionLogger.deleteAllLogs();
	};
	actionLogger.deleteAllLogs();

	// Add: a new id, gone when undone, back under it when redone
	{
		const auto added = edits.add_instance({.track = track, .pos = free_pos}, source_id, loop);
		check(added.has_value() && plays(*added) == source, "add: the instance plays its clip");
		one_step_of_edits("add: one step of Edit inverses");
		revert_checked(BEFORE, false, false);
		check(added && !view_of(*added), "add: undone, the instance is gone");
		revert_checked(AFTER, false, false);
		check(added && plays(*added) == source, "add: redone, the same id");
		revert_checked(BEFORE, false, false);
		actionLogger.deleteAllLogs();
	}

	const deluge::project::InstanceId instance = place(source_id, 2 * loop);

	// Resize: shortened, then lengthened past the arrangement's limit, which cuts it short
	{
		check(edits.resize_instance(track, instance, loop).has_value() && view_of(instance)->length == loop,
		      "resize: shortened");
		one_step_of_edits("resize: one step of Edit inverses");
		revert_checked(BEFORE, false, false);
		check(view_of(instance) && view_of(instance)->length == 2 * loop, "resize: undone, its length back");
		revert_checked(AFTER, false, false);
		check(view_of(instance) && view_of(instance)->length == loop, "resize: redone");
		revert_checked(BEFORE, false, false);
		actionLogger.deleteAllLogs();
		// Lengthened past the arrangement's limit: cut short of it (the instance is its track's last)
		check(edits.resize_instance(track, instance, kMaxSequenceLength).has_value()
		          && view_of(instance)->length == kMaxSequenceLength - free_pos,
		      "resize: lengthened, cut short of the arrangement's limit");
		one_step_of_edits("resize lengthen: one step of Edit inverses");
		revert_checked(BEFORE, false, false);
		check(view_of(instance) && view_of(instance)->length == 2 * loop, "resize lengthen: undone, its length back");
		revert_checked(AFTER, false, false);
		check(view_of(instance) && view_of(instance)->length == kMaxSequenceLength - free_pos,
		      "resize lengthen: redone, the same cut");
		revert_checked(BEFORE, false, false);
		actionLogger.deleteAllLogs();
	}

	// Move along its row: the id stays
	{
		const int32_t to = free_pos + 4 * loop;
		check(edits.move_instance(track, instance, {.track = track, .pos = to}).has_value()
		          && view_of(instance)->pos == to,
		      "move: along its row");
		one_step_of_edits("move: one step of Edit inverses");
		revert_checked(BEFORE, false, false);
		check(view_of(instance) && view_of(instance)->pos == free_pos, "move: undone, back where it was");
		revert_checked(AFTER, false, false);
		check(view_of(instance) && view_of(instance)->pos == to, "move: redone, the same id");
		revert_checked(BEFORE, false, false);
		actionLogger.deleteAllLogs();
	}

	// Set clip: to none, keeping its length
	{
		check(edits.set_instance_clip(track, instance, std::nullopt).has_value() && plays(instance) == nullptr
		          && view_of(instance)->length == 2 * loop,
		      "set-clip none: the instance plays nothing, its length kept");
		one_step_of_edits("set-clip none: one step of Edit inverses");
		revert_checked(BEFORE, false, false);
		check(plays(instance) == source, "set-clip none: undone, its clip back");
		revert_checked(AFTER, false, false);
		check(view_of(instance) && plays(instance) == nullptr, "set-clip none: redone");
		revert_checked(BEFORE, false, false);
		actionLogger.deleteAllLogs();
	}

	// Clone to white: the instance, one loop long (the clone repeats its clip over the instance's length), plays a
	// clone of its own, an arrangement-only clip
	{
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::ResizeInstance one_loop{track, instance, loop};
		(void)deluge::edits::apply(ctx, one_loop, nullptr);
		actionLogger.deleteAllLogs();
	}
	const int32_t notes = totalNotes(static_cast<InstrumentClip*>(source));
	const auto white = edits.clone_to_white(track, instance);
	Clip* clone = plays(instance);
	check(white.has_value() && clone != nullptr && clone != source && arrangement_only(clone)
	          && clone->id() == static_cast<uint32_t>(*white),
	      "clone-to-white: the instance plays a clone");
	check(clone != nullptr && totalNotes(static_cast<InstrumentClip*>(clone)) == notes,
	      "clone-to-white: the source's notes");
	one_step_of_edits("clone-to-white: one step of Edit inverses");
	revert_checked(BEFORE, false, false);
	check(plays(instance) == source && !arrangement_only(clone), "clone-to-white: undone, the source plays again");
	revert_checked(AFTER, false, false);
	check(plays(instance) == clone && arrangement_only(clone), "clone-to-white: redone, the same clone");

	// Move to session: the clone joins the session, still played by the instance
	if (clone != nullptr) {
		actionLogger.deleteAllLogs();
		const auto moved = edits.move_to_session(track, instance, 0);
		check(moved.has_value() && moved->clip_id == clone->id() && !arrangement_only(clone)
		          && song->live.clips.session_clips.getIndexForClip(clone) >= 0 && plays(instance) == clone,
		      "move-to-session: the clone is a session clip");
		one_step_of_edits("move-to-session: one step of Edit inverses");
		revert_checked(BEFORE, false, false);
		check(arrangement_only(clone) && plays(instance) == clone, "move-to-session: undone, arrangement-only again");
		revert_checked(AFTER, false, false);
		check(!arrangement_only(clone) && song->live.clips.session_clips.getIndexForClip(clone) >= 0,
		      "move-to-session: redone, the same clip in the session");
		revert_checked(BEFORE, false, false);
		actionLogger.deleteAllLogs();
	}

	// Remove: the last instance of the clone, the clone with it
	if (clone != nullptr) {
		const uint32_t clone_id = clone->id();
		song->setCurrentClip(clone); // the press on the instance made its clip the current one
		check(edits.remove_instance(track, instance).has_value() && !view_of(instance)
		          && song->clipForId(clone_id) == nullptr,
		      "remove: the instance and its clip go");
		one_step_of_edits("remove: one step of Edit inverses");
		revert_checked(BEFORE, false, false);
		check(plays(instance) == clone && arrangement_only(clone), "remove: undone, the same clone plays");
		revert_checked(AFTER, false, false);
		check(!view_of(instance) && song->clipForId(clone_id) == nullptr, "remove: redone");
		revert_checked(BEFORE, false, false);
		actionLogger.deleteAllLogs();
	}
	unplace(instance);

	// Give clip, and set clip to a session clip: an instance with none
	const deluge::project::InstanceId empty = place(std::nullopt, loop);
	{
		const auto given = edits.give_clip(track, empty);
		Clip* made = plays(empty);
		check(given.has_value() && made != nullptr && arrangement_only(made) && made->output == output
		          && made->id() == static_cast<uint32_t>(*given),
		      "give-clip: the instance plays a new clip");
		one_step_of_edits("give-clip: one step of Edit inverses");
		revert_checked(BEFORE, false, false);
		check(plays(empty) == nullptr && !arrangement_only(made), "give-clip: undone, the instance has no clip");
		revert_checked(AFTER, false, false);
		check(plays(empty) == made && arrangement_only(made), "give-clip: redone, the same clip");
		revert_checked(BEFORE, false, false);
		actionLogger.deleteAllLogs();
	}
	{
		check(edits.set_instance_clip(track, empty, source_id).has_value() && plays(empty) == source
		          && view_of(empty)->length == loop,
		      "set-clip session: the instance plays the clip, at its length");
		one_step_of_edits("set-clip session: one step of Edit inverses");
		revert_checked(BEFORE, false, false);
		check(view_of(empty) && plays(empty) == nullptr, "set-clip session: undone, no clip");
		revert_checked(AFTER, false, false);
		check(plays(empty) == source, "set-clip session: redone");
		revert_checked(BEFORE, false, false);
		actionLogger.deleteAllLogs();
	}
	unplace(empty);

	// Shift time: inserted then deleted at the first instance after the arrangement's start, every track's
	// instances back under their ids when undone
	const ArrangementByIds before = arrangement_by_ids(song);
	int32_t from = 0;
	int32_t end = 0;
	for (const auto& [key, fields] : before) {
		const int32_t pos = std::get<0>(fields);
		from = pos > 0 && (from == 0 || pos < from) ? pos : from;
		end = std::max(end, pos + std::get<1>(fields));
	}
	const auto bar = static_cast<int32_t>(song->getBarLength());
	if (from > 0 && end <= kMaxSequenceLength - bar) {
		for (const int32_t amount : {bar, -std::min(bar, from)}) {
			const char* const what = amount > 0 ? "shift-time insert" : "shift-time delete";
			check(edits.shift_time(from, amount).has_value(), what);
			const ArrangementByIds shifted = arrangement_by_ids(song);
			const StepKinds kinds = newest_step_kinds();
			check(actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->nextAction == nullptr
			          && kinds.edits > 0 && kinds.others <= (amount > 0 ? 1 : 0),
			      what);
			check_topology(what);
			if (amount > 0) {
				bool moved = true;
				for (const auto& [key, fields] : before) {
					const int32_t pos = std::get<0>(fields);
					moved = moved && shifted.contains(key)
					        && std::get<0>(shifted.at(key)) == (pos >= from ? pos + amount : pos);
				}
				check(moved, "shift-time insert: every instance from the position moved, the ids kept");
			}
			revert_checked(BEFORE, false, false);
			check(arrangement_by_ids(song) == before, "shift-time: undone, every instance back under its id");
			revert_checked(AFTER, false, false);
			check(arrangement_by_ids(song) == shifted, "shift-time: redone, the same ids");
			revert_checked(BEFORE, false, false);
			actionLogger.deleteAllLogs();
		}
	}
	else {
		std::fprintf(io.out, "# no-shift-time\n");
	}

	// Clear: every instance gone, back under its id when undone
	if (!before.empty()) {
		edits.clear_arrangement();
		check(arrangement_by_ids(song).empty(), "clear: no instance left");
		check(actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->nextAction == nullptr
		          && newest_step_kinds().others == 0,
		      "clear: one step of Edit inverses and param records");
		check_topology("clear");
		revert_checked(BEFORE, false, false);
		check(arrangement_by_ids(song) == before, "clear: undone, every instance back under its id");
		revert_checked(AFTER, false, false);
		check(arrangement_by_ids(song).empty(), "clear: redone");
		revert_checked(BEFORE, false, false);
		actionLogger.deleteAllLogs();
	}
	check_topology("the arrangement edits' end");
	actionLogger.deleteAllLogs(); // lets go of the clips it kept: the snapshot is withdrawn until the next publish
}

/// A kit taken off the song's list holds its rows itself, in its track's order; put back, its track takes them again.
void kitRowsHomeTarget(Song* song) {
	Kit* kit = nullptr;
	for (Output* output = song->live.media.first_output; output != nullptr && kit == nullptr; output = output->next) {
		if (output->type == OutputType::KIT && output->id()
		    && deluge::model::kit_record(*song, *(Kit*)output) != nullptr
		    && deluge::model::kit_record(*song, *(Kit*)output)->rows.size() >= 2) {
			kit = (Kit*)output;
		}
	}
	if (kit == nullptr) {
		std::fprintf(io.out, "# no-kit-for-rows-home\n");
		return;
	}
	std::fprintf(io.out, "# target kit-rows-home\n");
	actionLogger.deleteAllLogs();
	// Reordered first, so the order the kit takes off the list is one its list was not created in
	deluge::edits::Context ctx{*song, song->project};
	const deluge::project::KitRowId last = deluge::model::kit_record(*song, *kit)->rows.back().id;
	deluge::edits::writes::move_kit_row(ctx, *kit, last, 0);
	const deluge::project::Kit before = kit->rows_view();
	(void)song->removeOutputFromMainList(kit);
	check(kit->own_rows() == before && kit->rows_view() == before, "kit-rows-home: off the list, it holds its rows");
	song->addOutput(kit);
	deluge::bridge::refresh_topology_if_dirty(*song); // the job end's refresh and publish
	check(deluge::model::kit_record(*song, *kit) != nullptr && kit->rows_view() == before,
	      "kit-rows-home: back on the list, its track holds them again");
	check_topology("kit-rows-home");
}

/// A drum's row is the one whose link names it, before the reconciler has moved the rows' cached drums to follow:
/// inside one write, the first row's link is cleared and the second's names the first's drum; the second is then the
/// drum's row.
void kitRowByLinkTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (Clip* cl : song->live.clips.session_clips) {
		auto* ic = static_cast<InstrumentClip*>(cl);
		if (cl->type == ClipType::INSTRUMENT && cl->output != nullptr && cl->output->type == OutputType::KIT
		    && std::ssize(ic->noteRows) >= 2 && ic->noteRows[0].drum != nullptr && ic->noteRows[0].drum->id()
		    && ic->noteRows[0].row_id() && ic->noteRows[1].row_id()) {
			clip = ic;
			break;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-kit-clip-for-row-by-link\n");
		return;
	}
	std::fprintf(io.out, "# target kit-row-by-link\n");
	actionLogger.deleteAllLogs();
	deluge::edits::Context ctx{*song, song->project};
	Drum* drum = clip->noteRows[0].drum;
	const deluge::project::NoteRowId first = *clip->noteRows[0].row_id();
	const deluge::project::NoteRowId second = *clip->noteRows[1].row_id();
	const std::optional<deluge::project::KitRowId> secondsLink = clip->noteRows[1].doc_kit_row();
	{
		deluge::model::RecordOperation operation{song};
		(void)deluge::edits::writes::set_note_row_kit_row(ctx, *clip, first, std::nullopt);
		(void)deluge::edits::writes::set_note_row_kit_row(ctx, *clip, second, deluge::project::KitRowId{*drum->id()});
		check(clip->noteRows[0].drum == drum, "row-by-link: the cache still names the old row");
		check(clip->getNoteRowForDrum(drum) == &clip->noteRows[1], "row-by-link: the drum's row is its link's");
		(void)deluge::edits::writes::set_note_row_kit_row(ctx, *clip, second, secondsLink);
		(void)deluge::edits::writes::set_note_row_kit_row(ctx, *clip, first, deluge::project::KitRowId{*drum->id()});
	}
	check(clip->noteRows[0].drum == drum, "row-by-link: the links put back");
	check_topology("row-by-link");
}

/// The kit-row Edits, each applied, undone and redone by id, the topology checked after each: a gate kit row added (the
/// same drum back on redo), a clip row added on it, its link cleared, moved to the front, removed; a row with notes
/// removed (its notes and drum back on undo); the kit row removed (its drum hibernates; the same drum back on undo; let
/// go of once no record can re-add it).
void kitRowEditsTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type == ClipType::INSTRUMENT && cl->output != nullptr && cl->output->type == OutputType::KIT
		    && cl->output->id() && std::ssize(((InstrumentClip*)cl)->noteRows) >= 2
		    && !((InstrumentClip*)cl)->noteRows[1].notes().empty()
		    && ((InstrumentClip*)cl)->noteRows[1].drum != nullptr) {
			clip = (InstrumentClip*)cl;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-kit-clip-for-row-edits\n");
		return;
	}
	std::fprintf(io.out, "# target kit-row-edits\n");
	song->setCurrentClip(clip);
	auto* kit = static_cast<Kit*>(clip->output);
	const deluge::project::TrackId track{*kit->id()};
	const deluge::project::ClipId clipId{clip->id()};
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	constexpr deluge::edits::StepOpening kStep{.type = ActionType::MISC, .addition = ActionAddition::NOT_ALLOWED};
	const auto step = [&](deluge::edits::ReversibleEdit& edit, const char* what, auto after, auto before) {
		actionLogger.deleteAllLogs(); // dropped, not orphaned: a step holds the drums of the kit rows it names
		check(deluge::edits::apply(ctx, edit, kStep) == Error::NONE, what);
		check_topology(what);
		check(after(), what);
		revert_checked(BEFORE, false, false);
		check(before(), what);
		revert_checked(AFTER, false, false);
		check(after(), what);
	};
	const auto row_index = [&](deluge::project::NoteRowId id) -> std::optional<int32_t> {
		for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
			if (clip->noteRows[i].row_id() == id) {
				return i;
			}
		}
		return std::nullopt;
	};

	deluge::edits::AddKitRow addKit{
	    track, INT32_MAX,
	    deluge::project::DocDrum::with_identity({.drum_type = DrumType::GATE, .channel = 2, .name = "ED"})};
	check(deluge::edits::apply(ctx, addKit, kStep) == Error::NONE && addKit.id().has_value(), "kit-add: applies");
	if (!addKit.id()) {
		return;
	}
	const deluge::project::KitRowId kitRow = *addKit.id();
	const uint32_t drumId = std::to_underlying(kitRow);
	Drum* drum = kit->drumWithId(drumId);
	check_topology("kit-add");
	check(drum != nullptr, "kit-add: the reconciler built its drum");
	revert_checked(BEFORE, false, false);
	check(kit->drumWithId(drumId) == nullptr && !song->live.drum_hibernation.holds(kitRow)
	          && song->project.drum_structure.find(drumId) != nullptr,
	      "kit-add: undone, no drum is kept and its records stay");
	revert_checked(AFTER, false, false);
	drum = kit->drumWithId(drumId);
	check(drum != nullptr, "kit-add: redone, a drum built from its records");

	deluge::edits::AddNoteRow addRow{clipId, static_cast<int32_t>(std::ssize(clip->noteRows)), kitRow};
	step(
	    addRow, "row-add",
	    [&] { return addRow.id() && row_index(*addRow.id()) && clip->noteRows[*row_index(*addRow.id())].drum == drum; },
	    [&] { return !row_index(*addRow.id()); });
	const deluge::project::NoteRowId newRow = *addRow.id();
	deluge::edits::RemoveKitRow played{track, kitRow};
	check(deluge::edits::apply(ctx, played, nullptr) == Error::BUG && kit->drumWithId(drumId) == drum,
	      "kit-remove: refused while a clip row plays it");
	{
		// A kit row gone from under a row that plays it (a write with no guard): the row plays no drum, never the
		// hibernated one; the kit row and the link put back
		const deluge::project::DocDrum record = *song->project.drum_structure.find(drumId);
		deluge::edits::writes::remove_kit_row(ctx, *kit, kitRow);
		check(clip->noteRows[*row_index(newRow)].drum == nullptr, "kit-row gone under a row: it plays none");
		check(deluge::edits::writes::add_kit_row(ctx, *kit, INT32_MAX, record, kitRow).has_value(),
		      "kit-row gone under a row: put back");
		(void)deluge::edits::writes::set_note_row_kit_row(ctx, *clip, newRow, kitRow);
		check(clip->noteRows[*row_index(newRow)].drum == drum, "kit-row gone under a row: its drum back");
	}

	// A new lowest row keeps the others' colours; its undo puts the clip's colour offset back
	const int16_t colour = clip->colourOffset();
	deluge::edits::AddNoteRow addLowest{clipId, 0, std::nullopt, std::nullopt,
	                                    std::optional{static_cast<int16_t>(colour - 1)}};
	step(
	    addLowest, "row-add-lowest",
	    [&] { return clip->colourOffset() == colour - 1 && row_index(*addLowest.id()) == 0; },
	    [&] { return clip->colourOffset() == colour && !row_index(*addLowest.id()); });
	revert_checked(BEFORE, false, false);

	deluge::edits::SetNoteRowKitRow unlink{clipId, newRow, std::nullopt};
	step(
	    unlink, "row-kit-row", [&] { return clip->noteRows[*row_index(newRow)].drum == nullptr; },
	    [&] { return clip->noteRows[*row_index(newRow)].drum == drum; });
	revert_checked(BEFORE, false, false); // back on its drum for what follows

	const int32_t last = *row_index(newRow);
	deluge::edits::MoveNoteRow move{clipId, newRow, 0};
	step(move, "row-move", [&] { return row_index(newRow) == 0; }, [&] { return row_index(newRow) == last; });
	revert_checked(BEFORE, false, false);

	NoteRow& noted = clip->noteRows[1];
	const deluge::project::NoteRowId notedId = *noted.row_id();
	const Drum* notedDrum = noted.drum;
	const auto notes = std::ssize(noted.notes());
	deluge::edits::RemoveNoteRow removeNoted{clipId, notedId};
	step(
	    removeNoted, "row-remove", [&] { return !row_index(notedId); },
	    [&] {
		    const std::optional<int32_t> at = row_index(notedId);
		    return at && clip->noteRows[*at].drum == notedDrum && std::ssize(clip->noteRows[*at].notes()) == notes;
	    });
	revert_checked(BEFORE, false, false);

	deluge::edits::RemoveNoteRow removeRow{clipId, newRow};
	check(deluge::edits::apply(ctx, removeRow, nullptr) == Error::NONE, "row-remove: the new row goes");
	actionLogger.deleteAllLogs();
	// Moved to the front first, so its place is one an undo must restore
	deluge::edits::writes::move_kit_row(ctx, *kit, kitRow, 0);
	std::vector<std::optional<uint32_t>> order;
	for (const Drum* d : kit->drums()) {
		order.push_back(d->id());
	}
	const auto kit_order = [&] {
		std::vector<std::optional<uint32_t>> now;
		for (const Drum* d : kit->drums()) {
			now.push_back(d->id());
		}
		return now;
	};
	deluge::edits::RemoveKitRow removeKit{track, kitRow};
	step(
	    removeKit, "kit-remove",
	    [&] {
		    return kit->drumWithId(drumId) == nullptr && !song->live.drum_hibernation.holds(kitRow)
		           && song->project.drum_structure.find(drumId) != nullptr;
	    },
	    [&] { return kit_order() == order; });
	actionLogger.deleteAllLogs();
	check(!song->live.drum_hibernation.holds(kitRow) && song->project.drum_structure.find(drumId) == nullptr,
	      "kit-remove: its records let go of once no step can re-add it");
	check_topology("kit-remove let go");
	song->setCurrentClip(nullptr);
}

/// The kit-row writes, records only, each followed by the reconciler: a gate row added (its drum built from its
/// record), moved to the front, linked from a clip row, removed (its drum hibernates) and added back under its id (the
/// same drum returns). The topology is checked after each.
void kitRowWritesTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type == ClipType::INSTRUMENT && cl->output != nullptr && cl->output->type == OutputType::KIT
		    && !((InstrumentClip*)cl)->noteRows.empty() && cl->output->id()) {
			clip = (InstrumentClip*)cl;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-kit-clip-for-row-writes\n");
		return;
	}
	std::fprintf(io.out, "# target kit-row-writes\n");
	auto* kit = static_cast<Kit*>(clip->output);
	deluge::edits::Context ctx{*song, song->project};
	const int32_t before = drumCount(kit);

	const auto added = deluge::edits::writes::add_kit_row(
	    ctx, *kit, before,
	    deluge::project::DocDrum::with_identity({.drum_type = DrumType::GATE, .channel = 2, .name = "WR"}));
	check(added.has_value(), "kit-row-writes: the row is added");
	if (!added) {
		return;
	}
	const uint32_t id = std::to_underlying(*added);
	check_topology("kit-row-writes add");
	Drum* drum = kit->drumWithId(id);
	check(drum != nullptr && drumCount(kit) == before + 1, "kit-row-writes: the reconciler built its drum");

	deluge::edits::writes::move_kit_row(ctx, *kit, *added, 0);
	check_topology("kit-row-writes move");
	check(kit->drum_at(0) == drum, "kit-row-writes: the drum is first, as its row");

	NoteRow& row = clip->noteRows[0];
	const std::optional<deluge::project::KitRowId> was = row.doc_kit_row();
	check(deluge::edits::writes::set_note_row_kit_row(ctx, *clip, *row.row_id(), *added) == Error::NONE,
	      "kit-row-writes: the link is written");
	check_topology("kit-row-writes link");
	check(row.drum == drum, "kit-row-writes: the row plays the drum its link names");
	check(deluge::edits::writes::set_note_row_kit_row(ctx, *clip, *row.row_id(), was) == Error::NONE,
	      "kit-row-writes: the link is written back");
	check(row.doc_kit_row() == was && (was.has_value() ? row.drum == kit->drumWithId(std::to_underlying(*was)) : true),
	      "kit-row-writes: the row plays its drum again");

	deluge::edits::writes::remove_kit_row(ctx, *kit, *added);
	check_topology("kit-row-writes remove");
	check(kit->drumWithId(id) == nullptr && drumCount(kit) == before, "kit-row-writes: the drum left the kit");
	check(song->live.drum_hibernation.holds(*added), "kit-row-writes: the drum hibernates");

	const auto again = deluge::edits::writes::add_kit_row(ctx, *kit, before, deluge::project::DocDrum{}, *added);
	check_topology("kit-row-writes re-add");
	check(again.has_value() && kit->drumWithId(id) == drum, "kit-row-writes: the same drum came back");

	deluge::edits::writes::remove_kit_row(ctx, *kit, *added);
	song->live.drum_hibernation.let_go(*song, *added);
	check_topology("kit-row-writes let go");
	check(!song->live.drum_hibernation.holds(*added), "kit-row-writes: the drum was let go of");
}

/// A note's removal is undone onto its row after the rows moved: the note-row records name their row by its id. The
/// kit's first two rows are swapped between the removal and its undo (as a drag does), and the note comes back to the
/// row it was removed from, which the other row does not take.
void kitNoteAcrossMoveTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type == ClipType::INSTRUMENT && cl->output != nullptr && cl->output->type == OutputType::KIT
		    && std::ssize(((InstrumentClip*)cl)->noteRows) >= 2
		    && !((InstrumentClip*)cl)->noteRows[1].notes().empty()) {
			clip = (InstrumentClip*)cl;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-kit-clip-for-note-across-move\n");
		return;
	}
	std::fprintf(io.out, "# target kit-note-across-move\n");
	song->setCurrentClip(clip);
	NoteRow* moving = &clip->noteRows[1];
	const std::optional<deluge::project::NoteRowId> movingId = moving->row_id();
	const std::optional<deluge::project::NoteRowId> otherId = clip->noteRows[0].row_id();
	const int32_t pos = moving->notes()[0].pos;
	const int32_t otherNotes = static_cast<int32_t>(std::ssize(clip->noteRows[0].notes()));
	const int32_t movingNotes = static_cast<int32_t>(std::ssize(moving->notes()));

	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithNoteRow* ms =
	    setupModelStackWithTimelineCounter(mem, song, clip)->addNoteRow(clip->getNoteRowId(moving, 1), moving);
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::RemoveNote rem{address_or_none(*ms), pos};
	check(apply_checked(ctx, rem, kNoteStep) == Error::NONE, "note-across-move: the note is removed");
	{
		AudioExcludedSection section;
		clip->noteRows.swapRows(0, 1);
	}
	revert_checked(BEFORE, false, false);
	const auto row_with = [&](std::optional<deluge::project::NoteRowId> id) -> NoteRow* {
		for (NoteRow& row : clip->noteRows) {
			if (row.row_id() == id) {
				return &row;
			}
		}
		return nullptr;
	};
	NoteRow* back = row_with(movingId);
	NoteRow* other = row_with(otherId);
	check(back != nullptr && std::ssize(back->notes()) == movingNotes && noteAtPos(back, pos),
	      "note-across-move: the undo restores the note to its own row");
	check(other != nullptr && std::ssize(other->notes()) == otherNotes, "note-across-move: the other row is untouched");
	song->setCurrentClip(nullptr);
}

/// A song save changes nothing in the song: a row no clip plays, added at the front, keeps its drum, its record and its
/// place; the file leaves it out.
void kitSaveTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips) && clip == nullptr; c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type == ClipType::INSTRUMENT && cl->output != nullptr && cl->output->type == OutputType::KIT
		    && !((InstrumentClip*)cl)->noteRows.empty() && cl->output->id() && cl->output->getActiveClip() != nullptr) {
			clip = (InstrumentClip*)cl;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-kit-clip-for-save\n");
		return;
	}
	std::fprintf(io.out, "# target kit-save\n");
	auto* kit = static_cast<Kit*>(clip->output);
	deluge::edits::Context ctx{*song, song->project};
	const auto added = deluge::edits::writes::add_kit_row(
	    ctx, *kit, 0,
	    deluge::project::DocDrum::with_identity({.drum_type = DrumType::GATE, .channel = 2, .name = "UNUSED"}));
	check(added.has_value() && kit->drum_at(0) != nullptr && kit->drum_at(0)->id() == std::to_underlying(*added),
	      "kit-save: an unplayed row leads the kit");
	if (!added) {
		return;
	}
	std::vector<const Drum*> before;
	kit->for_each_drum([&](const Drum& drum) { before.push_back(&drum); });
	std::vector<char> saved(16 << 20); // the largest corpus song saves to a few MB
	song->setCurrentClip(nullptr);
	const long length =
	    deluge::scenarios::driver::saveSongCapture(*song, saved.data(), static_cast<uint32_t>(saved.size()));
	check(length > 0, "kit-save: the song saves");
	check_topology("kit-save");
	check(kit->drumWithId(std::to_underlying(*added)) != nullptr, "kit-save: the unplayed row's drum stays");
	check(song->project.drum_structure.find(std::to_underlying(*added)) != nullptr, "kit-save: its record stays");
	std::vector<const Drum*> after;
	kit->for_each_drum([&](const Drum& drum) { after.push_back(&drum); });
	check(after == before, "kit-save: the kit's drums keep their order");
	const std::string_view text{saved.data(), static_cast<std::size_t>(std::max(length, 0L))};
	check(text.find("\"UNUSED\"") == std::string_view::npos, "kit-save: the file leaves the unplayed drum out");
}

// Delete a SOUND-drum kit row via RemoveKitRow (apply-only — non-undoable by design).
/// Whether a row of any clip, other than @p except's, plays @p drum. Compares addresses only.
bool anyRowPlays(Song* song, const Drum* drum, const Clip* except = nullptr) {
	for (Clip* clip : AllClips::everywhere(song)) {
		if (clip == except || clip->type != ClipType::INSTRUMENT) {
			continue;
		}
		for (NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
			if (row.drum == drum) {
				return true;
			}
		}
	}
	return false;
}

// Change a song's own arrangement instance's length via ResizeInstance, undo/redo, by its id. Skips songs with no
// arrangement instances.
void arrangementTarget(Song* song) {
	Output* output = nullptr;
	std::optional<deluge::model::InstanceView> inst;
	for (Output* o = song->live.media.first_output; o != nullptr; o = o->next) {
		if (arranged(*o).size() > 0) {
			output = o;
			inst = arranged(*o)[0];
			break;
		}
	}
	if (output == nullptr) {
		std::fprintf(io.out, "# no-arrangement-clip-instance\n");
		return;
	}
	std::fprintf(io.out, "# target arrangement\n");
	int32_t before = inst->length;
	int32_t newLength = before + 24; // any different length; pos + clip held fixed for an unambiguous revert

	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	const deluge::project::InstanceId id = inst->id;
	deluge::edits::ResizeInstance edit{deluge::project::TrackId{output->id().value_or(0)}, id, newLength};
	check(deluge::edits::apply(ctx, edit,
	                           {.type = ActionType::CLIP_INSTANCE_EDIT, .addition = ActionAddition::NOT_ALLOWED})
	          == Error::NONE,
	      "arrangement: apply succeeds");
	check_topology("an apply");
	checkLanesPublished(__LINE__);
	check(arranged(*output)[0].length == newLength, "arrangement: length changed");
	revert_checked(BEFORE, false, false);
	checkLanesPublished(__LINE__);
	check(arranged(*output)[0].length == before, "arrangement: undo restores length");
	revert_checked(AFTER, false, false);
	checkLanesPublished(__LINE__);
	check(arranged(*output)[0].length == newLength, "arrangement: redo re-applies");
}

// Find the first addressable session instrument clip (any output type). Returns nullptr if none.
InstrumentClip* firstAddressableClip(Song* song) {
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips); c++) {
		Clip* cl = song->live.clips.session_clips[c];
		if (cl->type == ClipType::INSTRUMENT && cl->output != nullptr && cl->output->type != OutputType::AUDIO
		    && deluge::edits::clipAddressFor(*cl).has_value()) {
			return (InstrumentClip*)cl;
		}
	}
	return nullptr;
}

// A clip's launch style set through the launch port twice in a run: one step, undone to the style it began with and
// redone to the last; the record holds it.
void launchStyleTarget(Song* song) {
	InstrumentClip* clip = firstAddressableClip(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-addressable-clip-for-launchstyle\n");
		return;
	}
	std::fprintf(io.out, "# target launch-style\n");
	actionLogger.deleteAllLogs();
	const LaunchStyle before = clip->launchStyle();
	const LaunchStyle first = before == LaunchStyle::FILL ? LaunchStyle::ONCE : LaunchStyle::FILL;
	const LaunchStyle last = first == LaunchStyle::FILL ? LaunchStyle::ONCE : LaunchStyle::DEFAULT;
	const deluge::project::ClipAddress address = *deluge::edits::clipAddressFor(*clip);
	deluge::ports::launch_actions().set_launch_style(address, first);
	deluge::ports::launch_actions().set_launch_style(address, last);
	check(clip->launchStyle() == last, "launch-style: set");
	deluge::project::DocClip* doc = song->project.resolveClip(address);
	check(doc != nullptr && doc->fields.launch_style == last, "launch-style: DocClip matches accessor");
	check(actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->nextAction == nullptr,
	      "launch-style: one step for the run");
	revert_checked(BEFORE, false, false);
	check(clip->launchStyle() == before, "launch-style: undone to the style it began with");
	revert_checked(AFTER, false, false);
	check(clip->launchStyle() == last, "launch-style: redone");
	actionLogger.deleteAllLogs();
}

// Nudge a clip's colour via SetClipColour (apply-only, non-undoable) + shadow check.
void colourTarget(Song* song) {
	InstrumentClip* clip = firstAddressableClip(song);
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-addressable-clip-for-colour\n");
		return;
	}
	std::fprintf(io.out, "# target colour\n");
	int16_t before = clip->colourOffset();

	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetClipColour edit{*deluge::edits::clipAddressFor(*clip), /*offset=*/5};
	check(apply_checked(ctx, edit) == Error::NONE, "colour: apply succeeds");
	checkLanesPublished(__LINE__);
	check(clip->colourOffset() == static_cast<int16_t>(before + 5), "colour: colour nudged");
	// Loaded clips are bound (load-binding pass): the accessor reads the tree DocClip, so resolveClip agrees.
	deluge::project::DocClip* doc = song->project.resolveClip(*deluge::edits::clipAddressFor(*clip));
	check(doc != nullptr && doc->fields.colour_offset == clip->colourOffset(), "colour: DocClip matches accessor");
}

// After load + assignMissingIds + the load-binding pass, EVERY clip is id-addressable and bound to a
// DocClip.
void universalIdsTarget(Song* song) {
	std::fprintf(io.out, "# target universal-ids\n");
	int32_t clips = 0, addressable = 0, bound = 0;
	auto checkArray = [&](auto& arr) {
		for (int32_t c = 0; c < std::ssize(arr); c++) {
			Clip* cl = arr[c];
			clips++;
			std::optional<deluge::project::ClipAddress> a = deluge::edits::clipAddressFor(*cl);
			if (a.has_value()) {
				addressable++;
				if (song->project.resolveClip(*a) != nullptr) {
					bound++;
				}
			}
		}
	};
	checkArray(song->live.clips.session_clips);
	checkArray(song->live.clips.arrangement_only_clips);
	check(clips > 0, "universal-ids: song has clips");
	check(addressable == clips, "universal-ids: EVERY clip is id-addressable");
	check(bound == clips, "universal-ids: EVERY clip is bound to a DocClip (load flip is total)");
}

// Three section-cycle turns on one clip, then one on another: the first clip's run is one step, undone to the section
// it began on; the other clip's turn is a step of its own; redo is exact.
void sectionTarget(Song* song) {
	auto [a, b] = two_view_clips(song);
	if (a == nullptr) {
		std::fprintf(io.out, "# no-two-clips-for-section\n");
		return;
	}
	std::fprintf(io.out, "# target section\n");
	actionLogger.deleteAllLogs();
	const uint8_t a_before = a->section();
	const uint8_t b_before = b->section();
	const deluge::project::ClipAddress a_address = *deluge::edits::clipAddressFor(*a);
	const deluge::project::ClipAddress b_address = *deluge::edits::clipAddressFor(*b);
	// A run of turns on the first clip, until it is in another section than it began in (the cycle can come round)
	int32_t turns = 0;
	while (turns < 2 || (a->section() == a_before && turns < 8)) {
		deluge::ports::launch_actions().cycle_clip_section(a_address);
		turns++;
	}
	const uint8_t a_after = a->section();
	check(a_after != a_before, "section: the run moves the clip's section");
	check(actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->nextAction == nullptr,
	      "section: the run is one step");
	deluge::ports::launch_actions().cycle_clip_section(b_address);
	const uint8_t b_after = b->section();
	check(actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->nextAction != nullptr,
	      "section: another clip's turn is a step of its own");
	deluge::project::DocClip* doc = song->project.resolveClip(a_address);
	check(doc != nullptr && doc->fields.section == a_after, "section: DocClip matches accessor");
	revert_checked(BEFORE, false, false);
	check(b->section() == b_before && a->section() == a_after, "section: undone, the other clip's turn only");
	revert_checked(BEFORE, false, false);
	check(a->section() == a_before, "section: undone, the clip's run back to where it began");
	revert_checked(AFTER, false, false);
	revert_checked(AFTER, false, false);
	check(a->section() == a_after && b->section() == b_after, "section: redone");
	actionLogger.deleteAllLogs();
}

} // namespace

// Every lane a stack names has an address, and the exact lookup of that address names the same AutoParam: over the
// song's own params, every clip's (synth, kit, kit rows of every drum type, audio, MIDI with its CC lanes, CV), their
// expression lanes, cables, and arranger rows' backed-up params.
int exactChecked = 0;
std::map<std::string, int> exactByShape;
bool exactTouchDoc = false; // newShapesTarget: also resolve each lane's nodes, as the engine does
void checkExact(Song* song, ModelStackWithAutoParam* s, const char* what) {
	if (s == nullptr || s->autoParam == nullptr) {
		return;
	}
	const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*s);
	if (!address) {
		std::fprintf(io.out, "# exact: no address for %s kind=%d id=%d\n", what, static_cast<int>(s->kind),
		             static_cast<int>(s->paramId));
	}
	check(address.has_value(), "exact: the lane has an address");
	if (!address) {
		return;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* found = deluge::test::param_stack_exact(*song, *address, memory);
	if (found == nullptr || found->autoParam != s->autoParam) {
		std::fprintf(io.out, "# exact: %s kind=%d id=%d resolves %s\n", what, static_cast<int>(s->kind),
		             static_cast<int>(s->paramId), found == nullptr ? "nothing" : "another lane");
	}
	check(found != nullptr && found->autoParam == s->autoParam, "exact: the address names the stack's lane");
	if (exactTouchDoc) {
		(void)s->doc(); // relocates an owner not yet in the tree; the engine fallback counts in docFallbackHits
	}
	exactChecked++;
	exactByShape[what]++;
}

void sweepCollections(Song* song, ModelStackWithThreeMainThings* owner, const char* what) {
	ParamManager* pm = owner->paramManager;
	if (pm == nullptr) {
		return;
	}
	for (ParamCollectionSummary* summary = pm->summaries; summary->paramCollection != nullptr; summary++) {
		std::vector<int32_t> ids{0, 1, 2};
		if (summary->paramCollection->getParamKind() == params::Kind::PatchCable) {
			ids.clear();
			auto* cables = static_cast<PatchCableSet*>(summary->paramCollection);
			for (int32_t c = 0; c < cables->numPatchCables; c++) {
				ids.push_back(
				    PatchCableSet::getParamId(cables->patchCables[c].destination, cables->patchCables[c].from));
			}
		}
		for (int32_t id : ids) {
			alignas(ModelStackWithAutoParam) char m[MODEL_STACK_MAX_SIZE];
			copyModelStack(m, owner, sizeof(ModelStackWithThreeMainThings));
			auto* o = reinterpret_cast<ModelStackWithThreeMainThings*>(m);
			ModelStackWithAutoParam* s = summary->paramCollection->getAutoParamFromId(
			    o->addParamCollectionAndId(summary->paramCollection, summary, id), false);
			checkExact(song, s, what);
		}
	}
}

void exactAddressTarget(Song* song) {
	exactChecked = 0;
	exactByShape.clear();
	{
		alignas(ModelStackWithAutoParam) char m[MODEL_STACK_MAX_SIZE];
		sweepCollections(song, song->setupModelStackWithSongAsTimelineCounter(m), "song");
	}
	for (ClipArray* clips : {&song->live.clips.session_clips, &song->live.clips.arrangement_only_clips}) {
		for (int32_t c = 0; c < std::ssize(*clips); c++) {
			Clip* clip = (*clips)[c];
			if (clip->output == nullptr || deluge::model::is_none(deluge::model::owner_of(*clip->output))) {
				continue;
			}
			alignas(ModelStackWithAutoParam) char m[MODEL_STACK_MAX_SIZE];
			if (clip->type == ClipType::AUDIO) {
				sweepCollections(song,
				                 setupModelStackWithThreeMainThingsButNoNoteRow(
				                     m, song, deluge::model::owner_of(*clip->output), clip, &clip->paramManager),
				                 "audio clip");
				continue;
			}
			auto* ic = static_cast<InstrumentClip*>(clip);
			const char* shape = clip->output->type == OutputType::CV         ? "cv clip"
			                    : clip->output->type == OutputType::MIDI_OUT ? "midi clip"
			                                                                 : "instrument clip";
			sweepCollections(song,
			                 setupModelStackWithThreeMainThingsIncludingNoteRow(m, song, clip, 0, nullptr,
			                                                                    deluge::model::owner_of(*clip->output),
			                                                                    &clip->paramManager),
			                 shape);
			if (clip->output->type != OutputType::KIT) {
				continue;
			}
			for (int32_t i = 0; i < std::ssize(ic->noteRows); i++) {
				NoteRow& row = ic->noteRows[i];
				if (row.drum == nullptr || deluge::model::is_none(deluge::model::owner_of(*row.drum))) {
					continue;
				}
				alignas(ModelStackWithAutoParam) char rm[MODEL_STACK_MAX_SIZE];
				sweepCollections(song,
				                 setupModelStackWithThreeMainThingsIncludingNoteRow(
				                     rm, song, clip, i, &row, deluge::model::owner_of(*row.drum), &row.params()),
				                 row.drum->type == DrumType::SOUND ? "sound row" : "non-sound row");
			}
		}
	}
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (deluge::model::is_none(deluge::model::owner_of(*output))) {
			continue;
		}
		if (ParamManager* backed = deluge::bridge::held_params_exact(*output, nullptr)) {
			alignas(ModelStackWithAutoParam) char m[MODEL_STACK_MAX_SIZE];
			sweepCollections(song,
			                 setupModelStackWithThreeMainThingsButNoNoteRow(m, song, deluge::model::owner_of(*output),
			                                                                nullptr, backed),
			                 "backed output");
		}
		if (output->type != OutputType::KIT) {
			continue;
		}
		for (Drum* drum : static_cast<Kit*>(output)->drums()) {
			if (drum->type != DrumType::SOUND) {
				continue;
			}
			if (ParamManager* backed = deluge::bridge::held_params_exact(*drum, nullptr)) {
				alignas(ModelStackWithAutoParam) char m[MODEL_STACK_MAX_SIZE];
				sweepCollections(song,
				                 setupModelStackWithThreeMainThingsButNoNoteRow(m, song, deluge::model::owner_of(*drum),
				                                                                nullptr, backed),
				                 "backed drum");
			}
		}
	}
	std::fprintf(io.out, "# exact-checked %d\n", exactChecked);
	for (const auto& [shape, n] : exactByShape) {
		std::fprintf(io.out, "# exact-shape %s %d\n", shape.c_str(), n);
	}
}

// The table of the render's working copies, on a synth clip's patched lanes: a copy found by its collection and
// paramId, made once, committed into the model only once the render has written it, dropped with its collection, held
// for the take or while written, released, and refused past the table's size.
void workingCopiesTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (Clip* candidate : song->live.clips.session_clips) {
		if (candidate->type == ClipType::INSTRUMENT && candidate->output != nullptr
		    && candidate->output->type == OutputType::SYNTH) {
			clip = static_cast<InstrumentClip*>(candidate);
			break;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-synth-clip-for-working-copies\n");
		return;
	}
	std::fprintf(io.out, "# target working-copies\n");
	namespace modulation = deluge::modulation;
	auto ownerIn = [&](char* memory) {
		return setupModelStackWithThreeMainThingsIncludingNoteRow(
		    memory, song, clip, 0, nullptr, deluge::model::owner_of(*clip->output), &clip->paramManager);
	};
	alignas(ModelStackWithAutoParam) char m[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* lane = ownerIn(m)->getPatchedAutoParamFromId(params::LOCAL_LPF_FREQ);
	ParamCollection& collection = *lane->paramCollection;
	const size_t heldBefore = modulation::workingCopiesHeld();
	actionLogger.firstAction[BEFORE] = nullptr;
	actionLogger.firstAction[AFTER] = nullptr;

	deluge::project::DocAutoParam* copy =
	    modulation::makeWorkingCopy(deluge::bridge::target_of(*lane, std::nullopt), 8).copy;
	check(copy != nullptr && collection.hasWorkingCopies(), "working-copies: a copy is made");
	check(modulation::workingCopy(collection, lane->paramId) == copy, "working-copies: it is found");
	check(modulation::makeWorkingCopy(deluge::bridge::target_of(*lane, std::nullopt), 8).copy == copy,
	      "working-copies: a second make finds it");
	check(modulation::workingCopy(collection, params::LOCAL_LPF_RESONANCE) == nullptr,
	      "working-copies: another lane has none");

	const int32_t baseBefore = base_of(*lane);
	{
		// The model changed since the copy was made: committing the unwritten copy would undo it
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
		set_base_of(*lane, baseBefore + 1111);
	}
	modulation::commitWorkingCopies();
	check(base_of(*lane) == baseBefore + 1111, "working-copies: an unwritten copy is not committed");
	{
		deluge::memory::RenderBlock block;
		deluge::project::set_base(*copy, frame_of(*lane).baseline, baseBefore + 4321);
		modulation::noteWorkingCopyWritten(*copy);
	}
	modulation::commitWorkingCopies();
	check(base_of(*lane) == baseBefore + 4321, "working-copies: a written copy is committed");

	modulation::dropWorkingCopies(collection);
	check(!collection.hasWorkingCopies() && modulation::workingCopy(collection, lane->paramId) == nullptr
	          && modulation::workingCopiesHeld() == heldBefore,
	      "working-copies: a collection's copies drop with it");

	// A copy held while written (an MPE lane's) is kept by a commit after the render wrote it and released by the next
	// that finds it unwritten; one held for the take stays
	deluge::project::DocAutoParam* mpe =
	    modulation::makeWorkingCopy(deluge::bridge::target_of(*lane, std::nullopt), 8, modulation::Hold::WRITES).copy;
	{
		deluge::memory::RenderBlock block;
		modulation::noteWorkingCopyWritten(*mpe);
	}
	modulation::commitWorkingCopies();
	check(mpe != nullptr && modulation::workingCopy(collection, lane->paramId) == mpe,
	      "working-copies: a copy held while written stays while the render writes it");
	modulation::commitWorkingCopies();
	check(modulation::workingCopy(collection, lane->paramId) == nullptr
	          && modulation::workingCopiesHeld() == heldBefore,
	      "working-copies: a copy held while written is released once the render stops writing it");
	deluge::project::DocAutoParam* take =
	    modulation::makeWorkingCopy(deluge::bridge::target_of(*lane, std::nullopt), 8, modulation::Hold::WRITES).copy;
	(void)modulation::makeWorkingCopy(deluge::bridge::target_of(*lane, std::nullopt), 8)
	    .copy; // a knob overrides it too: held for the take
	modulation::commitWorkingCopies();
	modulation::commitWorkingCopies();
	check(take != nullptr && modulation::workingCopy(collection, lane->paramId) == take,
	      "working-copies: a copy held for the take stays unwritten");
	modulation::dropWorkingCopies(collection);

	// Past the table's size: one copy per patched lane until it refuses
#if ALPHA_OR_BETA_VERSION
	const uint32_t overflowsBefore = modulation::workingCopyOverflows;
#endif
	bool refused = false;
	alignas(ModelStackWithAutoParam) char each[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* others = ownerIn(each);
	for (int32_t p = 0; p < static_cast<int32_t>(modulation::kWorkingCopies) + 1 && !refused; p++) {
		ModelStackWithAutoParam* other = others->getPatchedAutoParamFromId(p);
		refused = other != nullptr && other->autoParam != nullptr
		          && modulation::makeWorkingCopy(deluge::bridge::target_of(*other, std::nullopt), 0).copy == nullptr;
	}
	check(refused && modulation::workingCopiesHeld() == modulation::kWorkingCopies,
	      "working-copies: the table refuses past its size");
#if ALPHA_OR_BETA_VERSION
	check(modulation::workingCopyOverflows == overflowsBefore + 1, "working-copies: the refusal is counted");
	modulation::workingCopyOverflows = overflowsBefore;
#endif
	modulation::releaseWorkingCopies();
	check(modulation::workingCopiesHeld() == 0 && !collection.hasWorkingCopies(), "working-copies: all released");
	actionLogger.closeAction(ActionType::RECORD);
	revert_checked(BEFORE, false, false);
	// The take's step holds the lane from its first commit: the write no step held (the +1111) is what it gives back
	check(base_of(*lane) == baseBefore + 1111,
	      "working-copies: the take's undo gives the lane back as its commit found it");
}

// A snapshot built apart from publishing, from a synth clip's patched lanes and their published snapshot: it holds the
// same lanes, shares each unchanged one with the published snapshot, copies a changed one, and is freed again without
// touching the published one.
void stagedSnapshotTarget(Song* song) {
	InstrumentClip* clip = nullptr;
	for (Clip* candidate : song->live.clips.session_clips) {
		if (candidate->type == ClipType::INSTRUMENT && candidate->output != nullptr
		    && candidate->output->type == OutputType::SYNTH) {
			clip = static_cast<InstrumentClip*>(candidate);
			break;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-synth-clip-for-staged-snapshot\n");
		return;
	}
	std::fprintf(io.out, "# target staged-snapshot\n");
	namespace modulation = deluge::modulation;
	alignas(ModelStackWithAutoParam) char m[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* lane =
	    setupModelStackWithThreeMainThingsIncludingNoteRow(m, song, clip, 0, nullptr,
		                                                   deluge::model::owner_of(*clip->output), &clip->paramManager)
	        ->getPatchedAutoParamFromId(params::LOCAL_LPF_FREQ);
	ParamCollection& collection = *lane->paramCollection;
	{
		// A lane with nodes, published: the lanes a built snapshot shares
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
		(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), clip->loopLength() / 2, 1 << 28, false);
	}
	modulation::markLanesChanged(collection);
	modulation::publishDirtyLanes(true);
	const modulation::LaneSnapshot* published = collection.published();
	check(published != nullptr && published->find(lane->paramId) != nullptr,
	      "staged-snapshot: the collection is published with the lane");
	if (published == nullptr) {
		return;
	}
	const auto lanes = [&](modulation::LaneVisit visit) { collection.forEachLane(visit); };
	const auto bases = [&](modulation::BaseVisit visit) { collection.forEachBase(visit); };

	const modulation::LaneSnapshot* same = modulation::buildSnapshot(lanes, bases, published);
	bool holdsAll = same != nullptr && same->count == published->count && same->count > 0;
	bool sharesAll = holdsAll;
	collection.forEachLane([&](int32_t key, const deluge::project::DocAutoParam& model) {
		const modulation::PublishedLane* built = same != nullptr ? same->find(key) : nullptr;
		holdsAll = holdsAll && built != nullptr && built->equals(model);
		sharesAll = sharesAll && built == published->find(key);
	});
	check(holdsAll, "staged-snapshot: a built snapshot holds the collection's lanes");
	check(sharesAll, "staged-snapshot: each unchanged lane is shared with the published snapshot");
	if (same != nullptr) {
		modulation::discardSnapshot(same, published);
	}

	// A lane given a node the published snapshot lacks is copied; the rest stay shared
	{
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
		(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), clip->loopLength() / 4, 1 << 27, false);
	}
	const modulation::LaneSnapshot* changed = modulation::buildSnapshot(lanes, bases, published);
	const modulation::PublishedLane* copied = changed != nullptr ? changed->find(lane->paramId) : nullptr;
	check(copied != nullptr && copied != published->find(lane->paramId) && copied->equals(*lane->doc()),
	      "staged-snapshot: a changed lane is copied");
	if (changed != nullptr) {
		modulation::discardSnapshot(changed, published);
	}
	check(collection.published() == published && modulation::checkPublished(*song) > 0,
	      "staged-snapshot: building publishes nothing");
	modulation::markLanesChanged(collection);
	modulation::publishDirtyLanes(true);
	check(modulation::checkPublished(*song) == 0, "staged-snapshot: the change publishes as before");
}

// Each sound-family instance's player, bound to the set it plays, holds what that set's manager plays; a published base
// reaches it when it follows; a bound collection that goes leaves it unbound.
void playerBindTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target player-bind\n");
	deluge::modulation::publishDirtyLanes(true);
	int32_t bound = 0;
	int32_t mismatches = 0;
	// An automated lane is compared with its value at the position, the rest with their base (the managers no longer
	// play them)
	const auto expected = [](ParamCollection& set, int32_t key, const players::Position& at) {
		const deluge::project::LaneView lane = set.playedLane(key);
		return lane.empty() ? players::PublishedSource{set}.base(key)
		                    : deluge::project::getValueAtPos(lane, static_cast<uint32_t>(at.pos), at.length, false);
	};
	const auto compare = [&](players::SoundPlayer& player, ParamManagerForTimeline& manager,
	                         const players::Position& at) {
		bound++;
		UnpatchedParamSet& unpatched = *manager.getUnpatchedParamSet();
		for (int32_t p = 0; p < unpatched.getNumParams(); p++) {
			mismatches += (player.unpatched(p) != expected(unpatched, p, at)) ? 1 : 0;
		}
		PatchedParamSet& patched = *manager.getPatchedParamSet();
		for (int32_t p = 0; p < patched.getNumParams(); p++) {
			mismatches += (player.patched(p) != expected(patched, p, at)) ? 1 : 0;
		}
		PatchCableSet& cables = *manager.getPatchCableSet();
		for (int32_t c = 0; c < cables.numPatchCables; c++) {
			const int32_t key =
			    PatchCableSet::getParamId(cables.patchCables[c].destination, cables.patchCables[c].from);
			mismatches += (player.depth(c) != expected(cables, key, at)) ? 1 : 0;
		}
		if (ArpParamSet* arp = manager.getArpParamSet()) {
			for (int32_t k = 0; k < static_cast<int32_t>(deluge::note_devices::arp::params::kParamCount); k++) {
				mismatches += (player.arp_values().words[k] != expected(*arp, k, at)) ? 1 : 0;
			}
		}
	};
	struct Bind {
		players::SoundPlayer* player;
		ParamManagerForTimeline* manager;
		Clip* clip;
	};
	std::vector<Bind> binds;
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == OutputType::SYNTH) {
			auto* synth = static_cast<SoundInstrument*>(output);
			ParamManagerForTimeline* manager =
			    output->getActiveClip() != nullptr ? &output->getActiveClip()->paramManager : output->clipless_params();
			if (manager != nullptr) {
				binds.push_back({&synth->player(), manager, output->getActiveClip()});
			}
		}
		else if (output->type == OutputType::KIT) {
			auto* kit = static_cast<Kit*>(output);
			for (Drum* drum : kit->drums()) {
				if (drum->type != DrumType::SOUND) {
					continue;
				}
				auto* sound = static_cast<SoundDrum*>(drum);
				NoteRow* row = output->getActiveClip() != nullptr
				                   ? static_cast<InstrumentClip*>(output->getActiveClip())->getNoteRowForDrum(drum)
				                   : nullptr;
				ParamManagerForTimeline* manager = row != nullptr ? &row->params() : sound->clipless_params();
				if (manager != nullptr && manager->containsAnyMainParamCollections()) {
					binds.push_back({&sound->player(), manager, output->getActiveClip()});
				}
			}
		}
	}
	for (const Bind& b : binds) {
		const players::Position at{.pos = b.clip != nullptr ? b.clip->lastProcessedPos : 0,
		                           .length = b.clip != nullptr ? b.clip->loopLength() : 2147483647,
		                           .may_interpolate = true};
		b.player->bind({.clip = players::soundSourcesOf(*b.manager)}, at);
		compare(*b.player, *b.manager, at);
	}
	check(bound > 0 || binds.empty(), "player-bind: players were bound");
	check(mismatches == 0, "player-bind: each player holds its lanes at the position (an automated lane's value there, "
	                       "any other its base)");
	if (binds.empty()) {
		return;
	}

	// A plain base edited and published reaches the player when it follows
	const Bind& first = binds.front();
	PatchedParamSet& patched = *first.manager->getPatchedParamSet();
	int32_t plain = -1;
	for (int32_t p = 0; p < patched.getNumParams() && plain < 0; p++) {
		if (patched.playedLane(p).empty()) {
			plain = p;
		}
	}
	if (plain >= 0) {
		deluge::project::DocAutoParam* lane = patched.findDocParamForKey(plain);
		const int32_t baseline = patched.baselineOf(plain);
		const int32_t written = (lane != nullptr ? base_value(baseline, *lane) : 0) + 54321;
		if (lane != nullptr) {
			{
				const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
				set_base(*lane, baseline, written);
			}
			deluge::modulation::markLanesChanged(patched);
			deluge::modulation::publishDirtyLanes(true);
			first.player->follow({.length = 2147483647, .may_interpolate = true});
			check(first.player->patched(plain) == written, "player-bind: a published base reaches the player");
			// Back as it was: the write went round the manager, which still plays the old base
			{
				const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
				set_base(*lane, baseline, written - 54321);
			}
			deluge::modulation::markLanesChanged(patched);
			deluge::modulation::publishDirtyLanes(true);
		}
	}

	// A bound collection that goes leaves its player unbound
	for (const Bind& b : binds) {
		b.player->unbind();
	}
	players::SoundPlayer probe;
	ParamManagerForTimeline scratch;
	if (scratch.setupWithPatching() == Error::NONE) {
		Sound::initParams(&scratch);
		probe.bind({.clip = players::soundSourcesOf(scratch)}, {.length = 2147483647, .may_interpolate = true});
		ParamCollection& collection = *scratch.getPatchedParamSet();
		check(probe.bound_to(collection), "player-bind: the probe is bound");
		scratch.destructAndForgetParamCollections();
		check(!probe.bound_to(collection), "player-bind: a collection that goes leaves its player unbound");
	}
}

// The switch routine: a held override is gone from the player after the switch, and kept on the manager (which the
// interaction tier reads); a playing kit row deleted leaves its drum's player bound to nothing it freed, and the next
// block binds it to what the kit renders the drum from.
void playerSwitchTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target player-switch\n");
	deluge::modulation::publishDirtyLanes(true);
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		ParamManagerForTimeline& manager = output->getActiveClip()->paramManager;
		synth.bindPlayer();
		PatchedParamSet& patched = *manager.getPatchedParamSet();
		constexpr int32_t kKey = deluge::modulation::params::LOCAL_LPF_FREQ;
		players::postPlayed(patched, kKey, players::PlayerCommand::Kind::OVERRIDE, 12345, 0x1000);
		check(synth.player().patched(kKey) == 12345, "player-switch: the override reaches the player");
		synth.bindPlayer();
		check(synth.player().patched(kKey) != 12345 || patched.playedLane(kKey).empty(),
		      "player-switch: the switch re-derives the overridden lane");
		// A control shows the layer it edits, the clip value (#5425), never the override the switch dropped
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* lane =
		    setupModelStackWithThreeMainThingsButNoNoteRow(memory, song, deluge::model::owner_of(synth),
			                                               output->getActiveClip(), &manager)
		        ->getPatchedAutoParamFromId(kKey);
		if (const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane)) {
			const std::optional<int32_t> shown = deluge::ports::host_ports().controls->param_value(*address);
			check(shown == std::optional{base_of(*lane)},
			      "player-switch: the value shown is the clip value after the switch");
			check(deluge::players::playingValue(*song, *address) == std::optional{synth.player().patched(kKey)},
			      "player-switch: the playing value at the address is the player's");
		}

		// A cable added while playing lays the cables out again: a cable already there plays on
		PatchCableSet& cables = *manager.getPatchCableSet();
		const std::optional<deluge::plugin::ParamId> depth = deluge::instruments::classic::cable_depth_id(
		    deluge::instruments::classic::PatchSource::LfoGlobal1, deluge::instruments::classic::params::kArpRate);
		if (cables.numPatchCables > 0 && depth && output->id()) {
			const int32_t held =
			    PatchCableSet::getParamId(cables.patchCables[0].destination, cables.patchCables[0].from);
			players::postPlayed(cables, held, players::PlayerCommand::Kind::OVERRIDE, 7777, 0x1000);
			const deluge::project::ParamAddress cable{.owner = deluge::project::OwnerId::instrument(*output->id()),
			                                          .space = deluge::project::ParamSpace::ENGINE,
			                                          .id = *depth,
			                                          .clip_id = output->getActiveClip()->id()};
			deluge::edits::Context ctx{*song, song->project};
			deluge::edits::SetPatchCable make{cable, 1 << 28, Polarity::Bipolar,
			                                  deluge::project::WhileRecording::Record};
			if (deluge::edits::apply(ctx, make) == Error::NONE) {
				deluge::modulation::publishDirtyLanes(true);
				{
					AudioExcludedSection section;
					players::playBlock(*song);
				}
				check(players::playingValue(cables, held) == std::optional{7777},
				      "player-switch: a cable relayout keeps a cable's cursor");
			}
			actionLogger.deleteAllLogs();
			synth.bindPlayer(); // the override was the player's alone: back to what its manager plays
		}
		break;
	}

	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::KIT || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& kit = *static_cast<Kit*>(output);
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
			NoteRow& row = clip->noteRows[i];
			if (row.drum == nullptr || row.drum->type != DrumType::SOUND) {
				continue;
			}
			auto& drum = *static_cast<SoundDrum*>(row.drum);
			{
				AudioExcludedSection section;
				players::playBlock(*song); // every player bound to what it plays, as the render leaves them
			}
			kit.bindDrum(drum);
			const ParamCollection* rowSet = row.params().getPatchedParamSet();
			// A row after it, moved down by the delete: its drum's player plays on, its override kept
			SoundDrum* after = nullptr;
			for (int32_t j = i + 1; j < std::ssize(clip->noteRows) && after == nullptr; j++) {
				if (clip->noteRows[j].drum != nullptr && clip->noteRows[j].drum->type == DrumType::SOUND) {
					after = static_cast<SoundDrum*>(clip->noteRows[j].drum);
					kit.bindDrum(*after);
					PatchedParamSet& set = *clip->noteRows[j].params().getPatchedParamSet();
					players::postPlayed(set, deluge::modulation::params::LOCAL_LPF_FREQ,
					                    players::PlayerCommand::Kind::OVERRIDE, 4321, 0x1000);
				}
			}
			check(drum.player().bound_to(*rowSet), "player-switch: the drum plays its row");
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			clip->deleteNoteRow(setupModelStackWithTimelineCounter(memory, song, clip), i);
			check(!drum.player().bound_to(*rowSet), "player-switch: a deleted row leaves its drum's player");
			if (after != nullptr) {
				const uint32_t lateBefore = players::playerLateBinds;
				{
					AudioExcludedSection section;
					players::playBlock(*song);
				}
				check(players::playerLateBinds == lateBefore, "player-switch: a moved row is not a switch");
				check(after->player().patched(deluge::modulation::params::LOCAL_LPF_FREQ) == 4321,
				      "player-switch: a moved row's drum keeps its override");
				kit.bindDrum(*after); // the override was the player's alone: back to what its manager plays
			}
			kit.bindDrum(drum);
			check(!drum.player().bound() || drum.player().plays(*drum.clipless_params()),
			      "player-switch: the drum binds to what the kit renders it from");
			actionLogger.deleteAllLogs();
			return;
		}
	}
}

// Players bind on events: a row moved, removed and put back while its kit plays, then one block start (no per-block
// walk any more): every sound drum's player plays its own row's sets, and no block found a binding no edit announced.
void playerEventsTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target player-events\n");
	const auto block = [&] {
		AudioExcludedSection section;
		players::playBlock(*song);
	};
	const auto rows_played = [&](InstrumentClip& clip, const char* what) {
		for (NoteRow& row : clip.noteRows) {
			if (row.drum != nullptr && row.drum->type == DrumType::SOUND) {
				const auto& player = static_cast<SoundDrum*>(row.drum)->player();
				auto* drum = static_cast<SoundDrum*>(row.drum);
				const std::optional<deluge::project::OwnerKey> owner =
				    drum->id() ? std::optional{deluge::project::OwnerKey{
				                     .owner = deluge::project::OwnerId::drum(*drum->id()), .clip_id = clip.id()}}
					           : std::nullopt;
				check(player.plays(row.params()) && player.sources().playing().owner == owner
				          && drum->playedParams() == &row.params(),
				      what);
			}
		}
	};
	constexpr deluge::edits::StepOpening kStep{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::NOT_ALLOWED};
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::KIT || output->getActiveClip() == nullptr) {
			continue;
		}
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		std::optional<deluge::project::NoteRowId> sound;
		int32_t sounds = 0;
		for (NoteRow& row : clip->noteRows) {
			if (row.drum != nullptr && row.drum->type == DrumType::SOUND && row.row_id()) {
				sound = sound ? sound : row.row_id();
				sounds++;
			}
		}
		if (sounds < 2) {
			continue;
		}
		block(); // settled: every player bound to what the render plays
		const uint32_t stale = players::playerStaleBindings;
		deluge::edits::Context ctx{*song, song->project};
		const deluge::project::ClipId clipId{clip->id()};
		deluge::edits::MoveNoteRow move{clipId, *sound, static_cast<int32_t>(std::ssize(clip->noteRows)) - 1};
		check(deluge::edits::apply(ctx, move, kStep) == Error::NONE, "player-events: a row moves");
		block();
		rows_played(*clip, "player-events: a moved row's drum plays its row");
		deluge::edits::RemoveNoteRow remove{clipId, *sound};
		check(deluge::edits::apply(ctx, remove, kStep) == Error::NONE, "player-events: a row goes");
		block();
		rows_played(*clip, "player-events: the rows left play theirs");
		revert_checked(BEFORE, false, false);
		block();
		rows_played(*clip, "player-events: a row put back plays at once");
		block();
		check(players::playerStaleBindings == stale, "player-events: every change was announced");
		actionLogger.deleteAllLogs();
		return;
	}
}

// One reaction per expression change: an edit to a playing synth clip's mono pitch bend reacts once, from the
// instrument's expression player, never from the set's manager.
void expressionReactsOnceTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target expression-reacts-once\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* lane = setupModelStackWithThreeMainThingsButNoNoteRow(
		                                    memory, song, deluge::model::owner_of(synth), clip, &clip->paramManager)
		                                    ->getExpressionAutoParamFromID(0);
		if (lane == nullptr || lane->autoParam == nullptr || !lane->laneView().empty()) {
			continue; // an unautomated lane: one edit is one value change
		}
		synth.active_sets().reserve_rows(static_cast<int32_t>(std::ssize(clip->noteRows)));
		synth.active_sets().bind(clip); // a set created by the stack above joins the clip's player
		check(lane->paramCollection->binding() == &synth.active_sets(),
		      "expression-reacts-once: the clip's expression plays from its instrument");
		const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
		if (!address) {
			continue;
		}
		const int32_t value = players::shownValue(*lane) ^ 0x01000000;
		const uint32_t expressionBefore = players::reactionCounts().expression;
		const uint32_t playerBefore = players::playerReactions;
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::SetParamValue edit{*address, value, deluge::project::WhileRecording::Record,
		                                  0,        0,     deluge::edits::SetParamValue::Resolve::WRITE};
		if (deluge::edits::apply(ctx, edit) != Error::NONE) {
			continue;
		}
		check(players::reactionCounts().expression - expressionBefore <= 1u,
		      "expression-reacts-once: at most one expression event, whichever path made it");
		check(players::playerReactions - playerBefore == 1, "expression-reacts-once: one reaction, the player's");
		check(players::shownValue(*lane) == value, "expression-reacts-once: the player plays the edit");
		actionLogger.deleteAllLogs();
		return;
	}
}

// A note's release lets go of its row's expression on the row's player too: an override the note-on made (as a
// recorded note-on or live MPE posts it) is cancelled where it plays, so the lane is retaken at the next step.
void releaseCancelsOnceTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target release-cancels-once\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		if (clip->noteRows.empty()) {
			continue;
		}
		NoteRow& row = clip->noteRows[0];
		if (!row.params().ensureExpressionParamSetExists()) {
			continue;
		}
		ExpressionParamSet& set = *row.params().getExpressionParamSet();
		synth.active_sets().reserve_rows(static_cast<int32_t>(std::ssize(clip->noteRows)));
		synth.active_sets().bind(clip);
		check(set.binding() == &synth.active_sets(), "release-cancels-once: the row plays from its instrument");
		players::postPlayed(set, 1, players::PlayerCommand::Kind::OVERRIDE, 0x10000000, 0x1000);
		check(set.binding()->overriding(set, 1), "release-cancels-once: the note-on overrides the row's lane");
		set.cancelAllOverriding(); // the release
		check(!set.binding()->overriding(set, 1), "release-cancels-once: the release lets go where it plays");
		actionLogger.deleteAllLogs();
		return;
	}
}

// A melodic clip's rows edited while it plays: each row's expression block reacts for its own row at once (an
// interaction-tier command right after a row is inserted before it, before any block start), a publish in the same
// window as a structure change is followed, and every row added, moved or put back plays from its instrument.
void expressionRowsFollowEditsTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target expression-rows-follow-edits\n");
	const auto block = [&] {
		AudioExcludedSection section;
		players::playBlock(*song);
	};
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		if (std::ssize(clip->noteRows) < 2) {
			continue;
		}
		players::ActiveClipSets& player = synth.active_sets();
		const auto owner_of_set = [&](const ParamCollection* set) -> const NoteRow* {
			for (const NoteRow& row : clip->noteRows) {
				if (const_cast<NoteRow&>(row).params().getExpressionParamSet() == set) {
					return &row;
				}
			}
			return nullptr;
		};
		const auto rows_paired = [&](const char* what) {
			for (NoteRow& row : clip->noteRows) {
				ExpressionParamSet* set = row.params().getExpressionParamSet();
				if (set != nullptr) {
					check(set->binding() == &player && player.row_of(*set) == &row, what);
				}
			}
		};
		for (NoteRow& row : clip->noteRows) {
			(void)row.params().ensureExpressionParamSetExists();
		}
		player.reserve_rows(static_cast<int32_t>(std::ssize(clip->noteRows)) + 8);
		block();
		rows_paired("expression-rows: every row plays from its instrument");
		ExpressionParamSet& kept = *clip->noteRows[std::ssize(clip->noteRows) - 1].params().getExpressionParamSet();

		// A row inserted below the others, and at once (no block start) a command on a row above it: its reaction is
		// for its own row, which has moved
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		const int32_t lowest = clip->noteRows[0].y() - 1;
		(void)clip->getOrCreateNoteRowForYNote(lowest, setupModelStackWithTimelineCounter(memory, song, clip));
		players::postPlayed(kept, 1, players::PlayerCommand::Kind::OVERRIDE, 0x10000000, 0x1000);
		check(player.row_of(kept) == owner_of_set(&kept), "expression-rows: a command reacts for its row as it now is");
		kept.cancelAllOverriding();

		// A publish of a kept row's lanes in the same window as a structure change: the kept row follows it
		const auto keptNodes = kept.docForParam(1)->nodes();
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
			(void)deluge::project::setNodeAtPos(kept.frameOf(1), *kept.docForParam(1), 0, 0x20000000, false);
		}
		(void)deluge::modulation::publishParamManager(
		    *const_cast<NoteRow*>(owner_of_set(&kept))->params().toForTimeline());
		(void)clip->getOrCreateNoteRowForYNote(lowest - 1, setupModelStackWithTimelineCounter(memory, song, clip));
		block();
		check(player.current(kept), "expression-rows: a publish beside a structure change is followed");
		rows_paired("expression-rows: rows added while playing play from their instrument");

		// Rows moved: the last row to the front
		const int32_t last = static_cast<int32_t>(std::ssize(clip->noteRows)) - 1;
		clip->noteRows.swapRows(0, last);
		block();
		rows_paired("expression-rows: rows moved play their own rows");

		// Put back as found, for the targets after: the swap, the two rows added, the lane
		clip->noteRows.swapRows(0, last);
		// A row detached and attached again (a scale change and its undo): it plays from its instrument again
		{
			NoteRow detached = clip->detachNoteRowAtIndex(last);
			block();
			(void)clip->attachNoteRow(std::move(detached));
			block();
			rows_paired("expression-rows: a row attached again plays from its instrument");
		}

		for (const int32_t y : {lowest - 1, lowest}) {
			int32_t index = -1;
			if (clip->getNoteRowForYNote(y, &index) != nullptr && index >= 0) {
				clip->deleteNoteRow(setupModelStackWithTimelineCounter(memory, song, clip), index);
			}
		}
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
			kept.docForParam(1)->write_nodes() = keptNodes;
		}
		(void)deluge::modulation::publishParamManager(
		    *const_cast<NoteRow*>(owner_of_set(&kept))->params().toForTimeline());
		block();
		rows_paired("expression-rows: rows put back play their own rows");
		actionLogger.deleteAllLogs();
		return;
	}
}

// Rows past an expression player's room stay on their managers until room is made off the render; making it
// announces itself, so the next block start takes them.
void expressionRoomTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target expression-room\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		if (clip->noteRows.empty()) {
			continue;
		}
		players::ActiveClipSets& player = synth.active_sets();
		const auto block = [&] {
			AudioExcludedSection section;
			players::playBlock(*song);
		};
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		const int32_t lowest = clip->noteRows[0].y();
		(void)clip->noteRows[std::ssize(clip->noteRows) - 1].params().ensureExpressionParamSetExists();
		block();
		ExpressionParamSet& kept = *clip->noteRows[std::ssize(clip->noteRows) - 1].params().getExpressionParamSet();
		players::postPlayed(kept, 1, players::PlayerCommand::Kind::OVERRIDE, 0x10000000, 0x1000);
		const int32_t extra = player.row_capacity() - static_cast<int32_t>(std::ssize(clip->noteRows)) + 2;
		for (int32_t k = 1; k <= extra; k++) {
			(void)clip->getOrCreateNoteRowForYNote(lowest - k, setupModelStackWithTimelineCounter(memory, song, clip));
		}
		for (NoteRow& row : clip->noteRows) {
			(void)row.params().ensureExpressionParamSetExists();
		}
		block();
		check(kept.binding() == &player && player.overriding(kept, 1),
		      "expression-room: rows past the room take no bound row's block (its override kept)");
		kept.cancelAllOverriding();
		players::reserveExpressionRoom(*song); // as the app loop does after the job
		block();
		bool all = true;
		for (NoteRow& row : clip->noteRows) {
			all = all && row.params().getExpressionParamSet()->binding() == &player;
		}
		check(all, "expression-room: rows past the room play once room is made");
		for (int32_t k = 1; k <= extra; k++) {
			int32_t index = -1;
			if (clip->getNoteRowForYNote(lowest - k, &index) != nullptr && index >= 0) {
				clip->deleteNoteRow(setupModelStackWithTimelineCounter(memory, song, clip), index);
			}
		}
		block();
		actionLogger.deleteAllLogs();
		return;
	}
}

// A playing MIDI clip's CC lanes play from its instrument's clip player: an edit to one sends one CC, from the
// player, none from the collection's notify; a CC lane made while it plays is played from the next block start.
void midiClipCCsTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target midi-clip-ccs\n");
	const auto block = [&] {
		AudioExcludedSection section;
		players::playBlock(*song);
	};
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::MIDI_OUT || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& midi = *static_cast<MIDIInstrument*>(output);
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		MIDIParamCollection* ccs = clip->paramManager.getMIDIParamCollection();
		if (ccs == nullptr) {
			continue;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* owner = setupModelStackWithThreeMainThingsButNoNoteRow(
		    memory, song, deluge::model::owner_of(midi), clip, &clip->paramManager);
		ParamCollectionSummary* summary = clip->paramManager.getMIDIParamCollectionSummary();
		ModelStackWithAutoParam* lane =
		    ccs->getAutoParamFromId(owner->addParamCollectionAndId(ccs, summary, 74), true); // made if absent
		if (lane == nullptr || lane->autoParam == nullptr) {
			continue;
		}
		block();
		check(ccs->binding() == &midi.active_sets() && midi.active_sets().played(*ccs, 74).has_value(),
		      "midi-clip-ccs: a CC lane made while playing plays from its instrument");
		const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
		if (!address || !lane->laneView().empty()) {
			continue; // an unautomated lane: one edit is one value change
		}
		const int32_t value = players::shownValue(*lane) ^ 0x40000000;
		const uint32_t sentBefore = deluge::output_trace::midi.count;
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::SetParamValue edit{*address, value, deluge::project::WhileRecording::Record,
		                                  0,        0,     deluge::edits::SetParamValue::Resolve::WRITE};
		if (deluge::edits::apply(ctx, edit) != Error::NONE) {
			continue;
		}
		check(deluge::output_trace::midi.count - sentBefore == (song->isOutputActiveInArrangement(&midi) ? 1u : 0u),
		      "midi-clip-ccs: one CC sent for one edit");
		check(players::shownValue(*lane) == value, "midi-clip-ccs: the player plays the edit");
		// Released (a launch of another clip), then bound again by the walk
		block();
		{
			AudioExcludedSection section;
			midi.active_sets().unbind();
		}
		ccs->noteSetChanged();
		block();
		actionLogger.deleteAllLogs();
		return;
	}
}

// The song's own params play from the track player the song holds (P5-4a2b2b2): the walk binds the song's set to it,
// a master param edited in session reaches it (master_knob_in_session), and the arranger's step of the song's set
// advances the player (song_params_from_player; no manager can step it: none plays on the render).
// A set no player plays reacts as next's managers reacted (P5-4a2c1: through the players' reaction code): a synth's
// patched edit reaches the param LPF once; a MIDI clip's CC edit sends one CC while its output is active in the
// arrangement, none while it is muted there.
void unplayedReactionsTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target unplayed-reactions\n");
	const auto block = [&] {
		AudioExcludedSection section;
		players::playBlock(*song);
	};
	const auto edit = [&](ModelStackWithAutoParam* lane, int32_t value) {
		const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
		if (!address) {
			return false;
		}
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::SetParamValue e{*address, value, deluge::project::WhileRecording::Record,
		                               0,        0,     deluge::edits::SetParamValue::Resolve::WRITE};
		return deluge::edits::apply(ctx, e) == Error::NONE;
	};
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		Clip* clip = output->getActiveClip();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* lane =
		    setupModelStackWithThreeMainThingsIncludingNoteRow(memory, song, clip, 0, nullptr,
			                                                   deluge::model::owner_of(*output), &clip->paramManager)
		        ->getPatchedAutoParamFromId(deluge::modulation::params::LOCAL_LPF_FREQ);
		if (lane == nullptr || lane->autoParam == nullptr || !lane->laneView().empty()) {
			break;
		}
		{
			AudioExcludedSection section;
			synth.player().unbind();
		}
		const uint32_t lpf = players::reactionCounts().lpf;
		const int32_t before = players::shownValue(*lane);
		if (edit(lane, before ^ 0x10000000)) {
			check(players::reactionCounts().lpf - lpf == 1u,
			      "unplayed-reactions: a synth's unplayed patched edit reaches the LPF once");
		}
		(void)edit(lane, before);
		synth.bindPlayer();
		block();
		break;
	}
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::MIDI_OUT || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& midi = *static_cast<MIDIInstrument*>(output);
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		MIDIParamCollection* ccs = clip->paramManager.getMIDIParamCollection();
		if (ccs == nullptr) {
			continue;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* owner = setupModelStackWithThreeMainThingsButNoNoteRow(
		    memory, song, deluge::model::owner_of(midi), clip, &clip->paramManager);
		ModelStackWithAutoParam* lane = ccs->getAutoParamFromId(
		    owner->addParamCollectionAndId(ccs, clip->paramManager.getMIDIParamCollectionSummary(), 74), true);
		if (lane == nullptr || lane->autoParam == nullptr || !lane->laneView().empty()) {
			continue;
		}
		block();
		{
			AudioExcludedSection section;
			midi.active_sets().unbind();
		}
		const int32_t before = players::shownValue(*lane);
		const bool muted = output->mutedInArrangementMode;
		const bool active = song->isOutputActiveInArrangement(output);
		uint32_t sent = players::reactionCounts().cc_send;
		if (edit(lane, before ^ 0x40000000)) {
			check(players::reactionCounts().cc_send - sent == (active ? 1u : 0u),
			      "unplayed-reactions: an unplayed CC edit sends one CC while its output plays in the arrangement");
		}
		output->mutedInArrangementMode = true;
		sent = players::reactionCounts().cc_send;
		if (!song->isOutputActiveInArrangement(output) && edit(lane, before)) {
			check(players::reactionCounts().cc_send == sent,
			      "unplayed-reactions: an unplayed CC edit sends nothing while its output is muted in the arrangement");
		}
		output->mutedInArrangementMode = muted;
		(void)edit(lane, before);

		// A set a player once played, its lane automated, given an override's value (no model write): its CC is the
		// written value's, not the model's at the position it was last played
		if (song->isOutputActiveInArrangement(output)) {
			{
				const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
				(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), 0, before, false);
			}
			deluge::modulation::markLanesChanged(*ccs);
			deluge::modulation::publishDirtyLanes(true);
			sent = players::reactionCounts().cc_send;
			const int32_t held = players::shownValue(*lane);
			deluge::bridge::notify_modified(*lane, {.before = held,
			                                        .after = before ^ 0x40000000, // the write's own value, passed
			                                        .automation_changed = false,
			                                        .automated_before = true,
			                                        .automated_now = true});
			check(players::reactionCounts().cc_send - sent == 1u,
			      "unplayed-reactions: a once-played set's override write sends the written value's CC");
			{
				const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
				lane->doc()->write_nodes().clear();
			}
			deluge::modulation::markLanesChanged(*ccs);
			deluge::modulation::publishDirtyLanes(true);
		}
		ccs->noteSetChanged(); // the walk binds it again
		block();
		actionLogger.deleteAllLogs();
		return;
	}
}

// A lane's change makes its effects once, from onLaneChanged (P5-4a2c1): an undo of a patched edit restores the
// player's value with one LPF reaction; a source volume crossing silence from a render-tier write sets the patching up
// with no allocation on the render.
void laneChangedTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target lane-changed\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		Clip* clip = output->getActiveClip();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* three = setupModelStackWithThreeMainThingsIncludingNoteRow(
		    memory, song, clip, 0, nullptr, deluge::model::owner_of(*output), &clip->paramManager);
		ModelStackWithAutoParam* lane = three->getPatchedAutoParamFromId(deluge::modulation::params::LOCAL_LPF_FREQ);
		if (lane == nullptr || lane->autoParam == nullptr || !lane->laneView().empty()) {
			break;
		}
		const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
		if (!address) {
			break;
		}
		actionLogger.deleteAllLogs();
		const int32_t before = players::shownValue(*lane);
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::SetParamValue e{*address,
		                               before ^ 0x10000000,
		                               deluge::project::WhileRecording::Record,
		                               0,
		                               0,
		                               deluge::edits::SetParamValue::Resolve::WRITE};
		if (deluge::edits::apply(ctx, e) == Error::NONE) {
			actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
			const uint32_t lpf = players::reactionCounts().lpf;
			if (actionLogger.revert(BEFORE, false, false)) {
				check(players::shownValue(*lane) == before, "lane-changed: an undo restores the played value");
				check(players::reactionCounts().lpf - lpf == 1u, "lane-changed: an undo's change reacts once");
			}
		}
		actionLogger.deleteAllLogs();

		// A source volume across silence and back, written from the render tier
		alignas(ModelStackWithAutoParam) char volMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* volThree = setupModelStackWithThreeMainThingsIncludingNoteRow(
		    volMemory, song, clip, 0, nullptr, deluge::model::owner_of(*output), &clip->paramManager);
		ModelStackWithAutoParam* volume =
		    volThree->getPatchedAutoParamFromId(deluge::modulation::params::LOCAL_OSC_A_VOLUME);
		if (volume != nullptr && volume->autoParam != nullptr && volume->laneView().empty()) {
			const int32_t level = players::shownValue(*volume);
			const int32_t allocations = deluge::memory::audioTierAllocations();
			{
				AudioExcludedSection section;
				deluge::memory::noteRenderBlock(true);
				deluge::automation::set_current_value_no_reversion(deluge::bridge::target_of(*volume, std::nullopt),
				                                                   std::numeric_limits<int32_t>::min());
				deluge::automation::set_current_value_no_reversion(deluge::bridge::target_of(*volume, std::nullopt),
				                                                   level);
				deluge::memory::noteRenderBlock(false);
			}
			check(deluge::memory::audioTierAllocations() == allocations,
			      "lane-changed: a silence crossing written from the render allocates nothing");
		}
		return;
	}
}

// A region edit away from the playhead while the clock runs leaves the lane's base alone, and the player playing the
// lane keeps playing its automation (P5-4a2c2a, decision 4: it once pushed the unchanged base to the player).
void regionOutsidePlayheadTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target region-outside-playhead\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		Clip* clip = output->getActiveClip();
		const int32_t length = clip->loopLength();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* lane =
		    setupModelStackWithThreeMainThingsIncludingNoteRow(memory, song, clip, 0, nullptr,
			                                                   deluge::model::owner_of(*output), &clip->paramManager)
		        ->getPatchedAutoParamFromId(deluge::modulation::params::LOCAL_LPF_FREQ);
		if (lane == nullptr || lane->autoParam == nullptr || !lane->laneView().empty() || length < 96) {
			break;
		}
		const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
		if (!address) {
			break;
		}
		ParamCollection& collection = *lane->paramCollection;
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
			(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), 0, 1 << 28, false);
			(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), length / 2, 1 << 27, false);
		}
		deluge::modulation::markLanesChanged(collection);
		deluge::modulation::publishDirtyLanes(true);
		synth.bindPlayer();
		Clip* const currentBefore = getCurrentClip();
		song->setCurrentClip(clip); // playback sets up from the current clip
		playbackHandler.recording = RecordingMode::OFF;
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		{
			AudioExcludedSection section;
			players::playBlock(*song);
		}
		const int32_t playing = players::shownValue(*lane);
		deluge::edits::Context ctx{*song, song->project};
		// A held region three quarters in: the playhead is at the clip's start
		deluge::edits::SetParamValue edit{*address,       0x30000000, deluge::project::WhileRecording::Record,
		                                  length * 3 / 4, length / 8, deluge::edits::SetParamValue::Resolve::WRITE};
		(void)deluge::edits::apply(ctx, edit);
		std::fprintf(io.out, "LEG-RAN region-outside-playhead\n");
		check(players::shownValue(*lane) == playing,
		      "region-outside-playhead: a region edit away from the playhead leaves the playing automation alone");
		if (playbackHandler.playbackState) {
			playbackHandler.endPlayback();
		}
		song->setCurrentClip(currentBefore);
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
			lane->doc()->write_nodes().clear();
		}
		deluge::modulation::markLanesChanged(collection);
		deluge::modulation::publishDirtyLanes(true);
		synth.bindPlayer();
		actionLogger.deleteAllLogs();
		return;
	}
}

// A knob turned over a playing automated lane (not recording) overrides the lane on its player with the turned value
// from now (P5-4a2c2a: the override carries the edit's value and time, not the cursor's).
void overrideCarriesValueTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target override-carries-value\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		// A clip the session can play (an arrangement-only clip plays only in the arranger)
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr
		    || output->getActiveClip()->isArrangementOnlyClip()) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		Clip* clip = output->getActiveClip();
		const int32_t length = clip->loopLength();
		constexpr int32_t kKey = deluge::modulation::params::LOCAL_LPF_FREQ;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* lane =
		    setupModelStackWithThreeMainThingsIncludingNoteRow(memory, song, clip, 0, nullptr,
			                                                   deluge::model::owner_of(*output), &clip->paramManager)
		        ->getPatchedAutoParamFromId(kKey);
		if (lane == nullptr || lane->autoParam == nullptr || !lane->laneView().empty() || length < 96) {
			break;
		}
		const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
		if (!address) {
			break;
		}
		ParamCollection& collection = *lane->paramCollection;
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
			(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), 0, 1 << 28, false);
			(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), length / 2, 1 << 27, false);
		}
		deluge::modulation::markLanesChanged(collection);
		deluge::modulation::publishDirtyLanes(true);
		synth.bindPlayer();
		Clip* const currentBefore = getCurrentClip();
		const bool activeBefore = clip->activeIfNoSolo;
		clip->activeIfNoSolo = true; // the clip plays, so its automation plays (Clip::isPlayingAutomationNow)
		song->setCurrentClip(clip);
		const int32_t arrangerPosBefore = song->persistentView.lastClipInstanceEnteredStartPos;
		song->persistentView.lastClipInstanceEnteredStartPos =
		    -1; // the session plays, not a song saved in the arranger
		playbackHandler.recording = RecordingMode::OFF;
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		playbackHandler.ticksLeftInCountIn = 0; // past any count-in: the edit is made while the automation plays
		{
			AudioExcludedSection section;
			players::playBlock(*song);
		}
		constexpr int32_t kTurned = 0x30000000;
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::SetParamValue edit{*address, kTurned, deluge::project::WhileRecording::Record,
		                                  0,        0,       deluge::edits::SetParamValue::Resolve::WRITE};
		(void)deluge::edits::apply(ctx, edit);
		std::fprintf(io.out, "LEG-RAN override-carries-value\n");
		check(synth.player().patched(kKey) == kTurned,
		      "override-carries-value: the player plays the turned value over its automation");
		check(players::playingOverride(collection, kKey).value_or(false),
		      "override-carries-value: the player overrides its automation from now");
		if (playbackHandler.playbackState) {
			playbackHandler.endPlayback();
		}
		song->setCurrentClip(currentBefore);
		clip->activeIfNoSolo = activeBefore;
		song->persistentView.lastClipInstanceEnteredStartPos = arrangerPosBefore;
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
			lane->doc()->write_nodes().clear();
		}
		deluge::modulation::markLanesChanged(collection);
		deluge::modulation::publishDirtyLanes(true);
		synth.bindPlayer();
		actionLogger.deleteAllLogs();
		return;
	}
}

// A cable added to a playing sound, then given a depth: the player plays the depth from the next block (P5-4a2c2b,
// Review Focus 4: the edit writes the model, and the publish at the next block carries the depth; no cursor does).
void newCableDepthPlaysTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target new-cable-depth-plays\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr
		    || output->getActiveClip()->type != ClipType::INSTRUMENT) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		PatchCableSet& cables = *clip->paramManager.getPatchCableSet();
		const deluge::instruments::classic::patch::CableTarget cutoff =
		    deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_FREQ);
		if (cables.records().find(PatchSource::Random, cutoff).has_value()) {
			continue;
		}
		synth.bindPlayer();
		if (!synth.player().plays(clip->paramManager)) {
			continue;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
		ModelStackWithThreeMainThings* owner = setupModelStackWithThreeMainThingsButNoNoteRow(
		    memory, song, deluge::model::owner_of(*output), clip, &clip->paramManager);
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::EditCable add = deluge::edits::EditCable::add(
		    *deluge::edits::ownerAddressFor(*owner),
		    {PatchSource::Random, cutoff, deluge::instruments::classic::patch::CablePolarity::Bipolar});
		if (deluge::edits::apply(ctx, add) != Error::NONE) {
			continue;
		}
		// The cable's runtime index (the player's), and its lane by param id
		const int32_t at = cables.getPatchCableIndex(PatchSource::Random, cutoff);
		ModelStackWithAutoParam* lane = cables.getAutoParamFromId(
		    owner->addParamCollectionAndId(&cables, clip->paramManager.getPatchCableSetSummary(),
			                               PatchCableSet::getParamId(cutoff, PatchSource::Random)),
		    false);
		const std::optional<deluge::project::ParamAddress> address =
		    lane != nullptr && at != 255 ? deluge::edits::addressFor(*lane) : std::nullopt;
		if (address) {
			constexpr int32_t kDepth = 0x2345678;
			deluge::edits::SetParamValue edit{*address, kDepth, deluge::project::WhileRecording::Record,
			                                  0,        0,      deluge::edits::SetParamValue::Resolve::WRITE};
			(void)deluge::edits::apply(ctx, edit);
			std::fprintf(io.out, "LEG-RAN new-cable-depth-plays\n");
			check(base_value(cables.baselineOfCable(at), *cables.docForParam(at)) == kDepth,
			      "new-cable-depth-plays: the depth is the model's");
			{
				AudioExcludedSection section;
				players::playBlock(*song);
			}
			check(synth.player().depth(at) == kDepth, "new-cable-depth-plays: the player plays it from the next block");
		}
		actionLogger.revert(BEFORE, false, false);
		actionLogger.revert(BEFORE, false, false);
		synth.bindPlayer();
		actionLogger.deleteAllLogs();
		return;
	}
}

namespace {
/// A synth clip whose LPF lane the seek legs automate, with what they restore.
struct SeekLane {
	SoundInstrument* synth{};
	Clip* clip{};
	ModelStackWithAutoParam* lane{};
	ModelStackWithThreeMainThings* three{};
	int32_t length{};
};

/// Find a synth clip with an unautomated LPF lane, give it @p nodes (pos, value, interpolated), and bind it.
std::optional<SeekLane> seekLane(Song* song, char* laneMemory, char* threeMemory,
                                 std::initializer_list<std::tuple<int32_t, int32_t, bool>> nodes) {
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		SeekLane found{.synth = static_cast<SoundInstrument*>(output), .clip = output->getActiveClip()};
		found.length = found.clip->loopLength();
		found.lane = setupModelStackWithThreeMainThingsIncludingNoteRow(laneMemory, song, found.clip, 0, nullptr,
		                                                                deluge::model::owner_of(*output),
		                                                                &found.clip->paramManager)
		                 ->getPatchedAutoParamFromId(deluge::modulation::params::LOCAL_LPF_FREQ);
		if (found.lane == nullptr || found.lane->autoParam == nullptr || !found.lane->laneView().empty()
		    || found.length < 96) {
			continue;
		}
		found.three = setupModelStackWithThreeMainThingsButNoNoteRow(
		    threeMemory, song, deluge::model::owner_of(*output), found.clip, &found.clip->paramManager);
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
			for (const auto& [pos, value, interpolated] : nodes) {
				(void)deluge::project::setNodeAtPos(frame_of(*found.lane), *found.lane->doc(), pos * found.length / 8,
				                                    value, interpolated);
			}
		}
		static_cast<ParamSet*>(found.lane->paramCollection)
		    ->paramHasAutomationNow(found.lane->summary, found.lane->paramId); // as an edit's notify flags it
		deluge::modulation::markLanesChanged(*found.lane->paramCollection);
		deluge::modulation::publishDirtyLanes(true);
		found.synth->bindPlayer();
		if (!found.synth->player().plays(found.clip->paramManager)) {
			continue;
		}
		return found;
	}
	return std::nullopt;
}

/// The lane's value at eighth @p eighth of the loop, played forwards or backwards.
int32_t seekLaneAt(const SeekLane& at, int32_t eighth, bool reversed = false) {
	return deluge::project::getValueAtPos(at.lane->laneView(), static_cast<uint32_t>(eighth * at.length / 8), at.length,
	                                      reversed);
}

/// Clear the lane's nodes and bind its sound again.
void releaseSeekLane(const SeekLane& at, int32_t positionBefore, bool reversedBefore) {
	at.clip->lastProcessedPos = positionBefore;
	at.clip->currentlyPlayingReversed = reversedBefore;
	{
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
		at.lane->doc()->write_nodes().clear();
	}
	static_cast<ParamSet*>(at.lane->paramCollection)->paramHasNoAutomationNow(at.lane->summary, at.lane->paramId);
	deluge::modulation::markLanesChanged(*at.lane->paramCollection);
	deluge::modulation::publishDirtyLanes(true);
	at.synth->bindPlayer();
}
} // namespace

// A seek and a grab move what plays to the lane's value at the position: a bound set's player, and an unbound set's
// shown value (P5-4a2c2b: positions and notifies only, no cursor).
void seekGrabCarryValuesTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target seek-grab-carry-values\n");
	alignas(ModelStackWithAutoParam) char laneMemory[MODEL_STACK_MAX_SIZE];
	alignas(ModelStackWithAutoParam) char threeMemory[MODEL_STACK_MAX_SIZE];
	const std::optional<SeekLane> at =
	    seekLane(song, laneMemory, threeMemory, {{0, 1 << 28, false}, {4, 1 << 26, false}});
	if (!at) {
		return;
	}
	constexpr int32_t kKey = deluge::modulation::params::LOCAL_LPF_FREQ;
	const int32_t positionBefore = at->clip->lastProcessedPos;
	const bool reversedBefore = at->clip->currentlyPlayingReversed;
	ParamManagerForTimeline& params = at->clip->paramManager;
	const auto seek = [&](int32_t eighth) {
		AudioExcludedSection section;
		params.setPlayPos(eighth * at->length / 8, at->three, false);
	};
	const auto grab = [&](int32_t eighth) {
		AudioExcludedSection section;
		params.grabValuesFromPos(eighth * at->length / 8, at->three);
	};
	std::fprintf(io.out, "LEG-RAN seek-grab-carry-values\n");
	seek(6);
	check(at->synth->player().patched(kKey) == seekLaneAt(*at, 6),
	      "seek-grab-carry-values: a seek moves the bound player to the lane's value there");
	grab(2);
	check(at->synth->player().patched(kKey) == seekLaneAt(*at, 2),
	      "seek-grab-carry-values: a grab moves the bound player to the lane's value there");
	{
		AudioExcludedSection section;
		at->synth->player().unbind();
	}
	seek(6);
	check(players::shownValue(*at->lane) == seekLaneAt(*at, 6),
	      "seek-grab-carry-values: an unbound set shows the lane's value where it was sought");
	grab(2);
	check(players::shownValue(*at->lane) == seekLaneAt(*at, 2),
	      "seek-grab-carry-values: an unbound set shows the lane's value where it was grabbed");
	releaseSeekLane(*at, positionBefore, reversedBefore);
}

// A clip stopped mid-interpolation, then relaunched from elsewhere: it plays the lane's value at the new position,
// with no slope left over from where it stopped (P5-4a2c2b, Review Focus 1).
void relaunchAfterStopSeeksTarget(Song* song) {
	std::fprintf(io.out, "# target relaunch-after-stop-seeks\n");
	alignas(ModelStackWithAutoParam) char laneMemory[MODEL_STACK_MAX_SIZE];
	alignas(ModelStackWithAutoParam) char threeMemory[MODEL_STACK_MAX_SIZE];
	// A ramp over the first quarter, then flat to the loop's end
	const std::optional<SeekLane> at =
	    seekLane(song, laneMemory, threeMemory, {{0, 1 << 24, false}, {2, 1 << 28, true}, {4, 1 << 28, false}});
	if (!at) {
		return;
	}
	constexpr int32_t kKey = deluge::modulation::params::LOCAL_LPF_FREQ;
	const int32_t positionBefore = at->clip->lastProcessedPos;
	const bool reversedBefore = at->clip->currentlyPlayingReversed;
	ParamManagerForTimeline& params = at->clip->paramManager;
	int32_t onRamp = 0;
	{
		AudioExcludedSection section;
		params.setPlayPos(at->length / 8, at->three, false); // inside the ramp
		onRamp = at->synth->player().patched(kKey);
		at->synth->player().tick_samples(256);
	}
	std::fprintf(io.out, "LEG-RAN relaunch-after-stop-seeks\n");
	check(at->synth->player().patched(kKey) != onRamp,
	      "relaunch-after-stop-seeks: the player was moving along the ramp when the clip stopped");
	{
		AudioExcludedSection section;
		at->clip->expectNoFurtherTicks(song, false);             // stopped there, as a clip's stop does
		params.setPlayPos(at->length * 6 / 8, at->three, false); // relaunched on the flat stretch
	}
	check(at->synth->player().patched(kKey) == seekLaneAt(*at, 6),
	      "relaunch-after-stop-seeks: the player plays the lane's value where it was relaunched");
	{
		AudioExcludedSection section;
		at->synth->player().tick_samples(4096);
	}
	check(at->synth->player().patched(kKey) == seekLaneAt(*at, 6),
	      "relaunch-after-stop-seeks: no slope is left over from where it stopped");
	releaseSeekLane(*at, positionBefore, reversedBefore);
}

// A ping-pong clip unbound across its turn, then bound: the bind derives the lane's value at the reversed position, as
// a step node reads played backwards (P5-4a2c2b, Review Focus 2).
void pingpongUnplayedBindsReversedTarget(Song* song) {
	std::fprintf(io.out, "# target pingpong-unplayed-binds-reversed\n");
	alignas(ModelStackWithAutoParam) char laneMemory[MODEL_STACK_MAX_SIZE];
	alignas(ModelStackWithAutoParam) char threeMemory[MODEL_STACK_MAX_SIZE];
	const std::optional<SeekLane> at =
	    seekLane(song, laneMemory, threeMemory, {{0, 1 << 28, false}, {4, 1 << 26, false}});
	if (!at || seekLaneAt(*at, 4, true) == seekLaneAt(*at, 4, false)) {
		if (at) {
			releaseSeekLane(*at, at->clip->lastProcessedPos, at->clip->currentlyPlayingReversed);
		}
		return;
	}
	constexpr int32_t kKey = deluge::modulation::params::LOCAL_LPF_FREQ;
	const int32_t positionBefore = at->clip->lastProcessedPos;
	const bool reversedBefore = at->clip->currentlyPlayingReversed;
	ParamManagerForTimeline& params = at->clip->paramManager;
	{
		AudioExcludedSection section;
		at->synth->player().unbind();
		params.setPlayPos(at->length * 4 / 8, at->three, false); // played forwards to the step node, unbound
		at->clip->lastProcessedPos = at->length * 4 / 8;
		at->clip->currentlyPlayingReversed = true; // the turn
		params.notifyPingpongOccurred(at->three);
	}
	at->synth->bindPlayer();
	std::fprintf(io.out, "LEG-RAN pingpong-unplayed-binds-reversed\n");
	check(at->synth->player().patched(kKey) == seekLaneAt(*at, 4, true),
	      "pingpong-unplayed-binds-reversed: the bind plays the lane's value at the reversed position");
	releaseSeekLane(*at, positionBefore, reversedBefore);
}

// An overdub's clone of a playing clip's params, its automation stripped: each lane's base is what the source played,
// and a player bound to the clone plays it (P5-4a2c2b, Review Focus 3: no played value is carried by a cursor).
void cloneBindsFromModelTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target clone-binds-from-model\n");
	alignas(ModelStackWithAutoParam) char laneMemory[MODEL_STACK_MAX_SIZE];
	alignas(ModelStackWithAutoParam) char threeMemory[MODEL_STACK_MAX_SIZE];
	const std::optional<SeekLane> at =
	    seekLane(song, laneMemory, threeMemory, {{0, 1 << 24, false}, {4, 1 << 28, true}});
	if (!at) {
		return;
	}
	constexpr int32_t kKey = deluge::modulation::params::LOCAL_LPF_FREQ;
	const int32_t positionBefore = at->clip->lastProcessedPos;
	const bool reversedBefore = at->clip->currentlyPlayingReversed;
	{
		AudioExcludedSection section;
		at->clip->paramManager.setPlayPos(at->length * 2 / 8, at->three, false); // mid-ramp
	}
	const int32_t played = at->synth->player().patched(kKey);
	ParamManagerForTimeline clone;
	if (clone.cloneParamCollectionsFrom(&at->clip->paramManager, false) == Error::NONE) {
		deluge::modulation::publishParamManager(clone);
		players::SoundPlayer probe;
		probe.bind({.clip = players::soundSourcesOf(clone)}, {});
		std::fprintf(io.out, "LEG-RAN clone-binds-from-model\n");
		const deluge::project::DocAutoParam* lane = clone.getPatchedParamSet()->findDocParamForKey(kKey);
		check(lane != nullptr && lane->nodes().empty()
		          && base_value(clone.getPatchedParamSet()->baselineOf(kKey), *lane) == played,
		      "clone-binds-from-model: the clone's lane holds, as its base, what the source played");
		check(probe.patched(kKey) == played, "clone-binds-from-model: a player bound to the clone plays it");
		probe.unbind();
		clone.destructAndForgetParamCollections();
	}
	releaseSeekLane(*at, positionBefore, reversedBefore);
}

// A knob turned over a playing automated lane while recording, then undone: the player latches the turned value
// through the turn, and the undo puts the lane back as the model held it (P5-4a2c2b, Review Focus 5).
void undoAfterRecordedOverrideTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target undo-after-recorded-override\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr
		    || output->getActiveClip()->isArrangementOnlyClip()) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		Clip* clip = output->getActiveClip();
		const int32_t length = clip->loopLength();
		constexpr int32_t kKey = deluge::modulation::params::LOCAL_LPF_FREQ;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* lane =
		    setupModelStackWithThreeMainThingsIncludingNoteRow(memory, song, clip, 0, nullptr,
			                                                   deluge::model::owner_of(*output), &clip->paramManager)
		        ->getPatchedAutoParamFromId(kKey);
		if (lane == nullptr || lane->autoParam == nullptr || !lane->laneView().empty() || length < 96) {
			break;
		}
		ParamCollection& collection = *lane->paramCollection;
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
			(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), 0, 1 << 28, false);
			(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), length / 2, 1 << 27, false);
		}
		static_cast<ParamSet&>(collection).paramHasAutomationNow(lane->summary, kKey);
		deluge::modulation::markLanesChanged(collection);
		deluge::modulation::publishDirtyLanes(true);
		synth.bindPlayer();
		const deluge::project::DocAutoParam modelBefore = *lane->doc();
		Clip* const currentBefore = getCurrentClip();
		const bool activeBefore = clip->activeIfNoSolo;
		const bool armedBefore = clip->armedForRecording;
		clip->activeIfNoSolo = true;
		song->setCurrentClip(clip);
		const int32_t arrangerPosBefore = song->persistentView.lastClipInstanceEnteredStartPos;
		song->persistentView.lastClipInstanceEnteredStartPos = -1;
		playbackHandler.recording = RecordingMode::OFF;
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		playbackHandler.ticksLeftInCountIn = 0;
		{
			AudioExcludedSection section;
			players::playBlock(*song);
		}
		actionLogger.deleteAllLogs();
		const int32_t playedBefore = synth.player().patched(kKey);
		playbackHandler.recording = RecordingMode::NORMAL;
		clip->armedForRecording = true;
		constexpr int32_t kTurned = 0x30000000;
		AudioEngine::audioSampleTimer += 100;
		lane->autoParam->setCurrentValueInResponseToUserInput(kTurned, deluge::bridge::target_of(*lane, std::nullopt),
		                                                      deluge::project::WhileRecording::Record, true, length / 8,
		                                                      true, false);
		{
			deluge::memory::RenderBlock block;
			deluge::modulation::applyRecordEvents(*song);
		}
		// Through the turn: a block and its samples render before anything is read
		{
			AudioExcludedSection section;
			players::playBlock(*song);
			synth.player().tick_samples(128);
		}
		std::fprintf(io.out, "LEG-RAN undo-after-recorded-override\n");
		check(synth.player().patched(kKey) == kTurned,
		      "undo-after-recorded-override: the player plays the turn through a rendered block");
		check(players::playingOverride(collection, kKey).value_or(false),
		      "undo-after-recorded-override: the player latches the turn over its automation through a rendered block");
		playbackHandler.recording = RecordingMode::OFF;
		deluge::modulation::commitBeforeJob(*song);
		actionLogger.closeAction(ActionType::RECORD);
		check(actionLogger.revert(BEFORE, false, false), "undo-after-recorded-override: the take undoes");
		const deluge::project::DocAutoParam& modelAfter = *lane->doc();
		bool same = base_value(0, modelAfter) == base_value(0, modelBefore)
		            && modelAfter.nodes().size() == modelBefore.nodes().size();
		for (size_t i = 0; same && i < modelAfter.nodes().size(); i++) {
			same = modelAfter.nodes()[i].pos == modelBefore.nodes()[i].pos
			       && deluge::test::value_of_node(modelAfter, i) == deluge::test::value_of_node(modelBefore, i);
		}
		check(same, "undo-after-recorded-override: the undo restores the model's lane");
		check(synth.player().patched(kKey) == playedBefore,
		      "undo-after-recorded-override: the player plays what played before the turn");
		if (playbackHandler.playbackState) {
			playbackHandler.endPlayback();
		}
		song->setCurrentClip(currentBefore);
		clip->activeIfNoSolo = activeBefore;
		clip->armedForRecording = armedBefore;
		song->persistentView.lastClipInstanceEnteredStartPos = arrangerPosBefore;
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
			lane->doc()->write_nodes().clear();
		}
		static_cast<ParamSet&>(collection).paramHasNoAutomationNow(lane->summary, kKey);
		deluge::modulation::markLanesChanged(collection);
		deluge::modulation::publishDirtyLanes(true);
		synth.bindPlayer();
		actionLogger.deleteAllLogs();
		return;
	}
}

// A set no player has played reads the model (P5-4a2c2a): an unautomated lane its base, an automated one its lane
// where a seek positioned it, never positioned its base.
void fallbackReadsModelTarget(Song* /*song*/) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target fallback-reads-model\n");
	ParamManagerForTimeline pm;
	if (pm.setupUnpatched() != Error::NONE) {
		return;
	}
	UnpatchedParamSet& set = *pm.getUnpatchedParamSet();
	constexpr int32_t kPlain = 2;
	constexpr int32_t kAutomated = 3;
	{
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
		deluge::project::set_base(*set.docForParam(kPlain), set.baselineOf(kPlain), 0x12340000);
		deluge::project::set_base(*set.docForParam(kAutomated), set.baselineOf(kAutomated), 0x01000000);
		(void)deluge::project::setNodeAtPos(set.frameOf(kAutomated), *set.docForParam(kAutomated), 0, 1 << 28, true);
		(void)deluge::project::setNodeAtPos(set.frameOf(kAutomated), *set.docForParam(kAutomated), 96, 1 << 26, true);
	}
	std::fprintf(io.out, "LEG-RAN fallback-reads-model\n");
	check(players::shownValue(set, kPlain) == 0x12340000, "fallback-reads-model: an unautomated lane shows its base");
	check(players::shownValue(set, kAutomated) == 0x01000000,
	      "fallback-reads-model: an automated lane never positioned shows its base");
	set.notePositioned(48, 192, false);
	const int32_t at = deluge::project::getValueAtPos(deluge::project::LaneView::of(*set.docForParam(kAutomated),
	                                                                                set.baselineOf(kAutomated),
	                                                                                deluge::project::kFullRange),
	                                                  48, 192, false);
	check(players::shownValue(set, kAutomated) == at,
	      "fallback-reads-model: an automated lane shows its lane where a seek positioned it");
	// Played backwards, a step node's value is the segment's before it, as a reversed seek takes it
	{
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
		(void)deluge::project::setNodeAtPos(set.frameOf(kAutomated), *set.docForParam(kAutomated), 120, 1 << 25, false);
	}
	set.notePositioned(120, 192, true);
	const int32_t reversed = deluge::project::getValueAtPos(deluge::project::LaneView::of(*set.docForParam(kAutomated),
	                                                                                      set.baselineOf(kAutomated),
	                                                                                      deluge::project::kFullRange),
	                                                        120, 192, true);
	const int32_t forwards = deluge::project::getValueAtPos(deluge::project::LaneView::of(*set.docForParam(kAutomated),
	                                                                                      set.baselineOf(kAutomated),
	                                                                                      deluge::project::kFullRange),
	                                                        120, 192, false);
	check(reversed != forwards && players::shownValue(set, kAutomated) == reversed,
	      "fallback-reads-model: a lane positioned playing backwards shows its value that way");
	// A copy shows its lanes where its source was positioned, as the source does
	UnpatchedParamSet copy{set};
	check(copy.positioned() && copy.lastPlayedPos() == 120 && copy.lastPlayedReversed(),
	      "fallback-reads-model: a copy carries where its source was positioned");
}

// An unautomated CC lane edited while its MIDI clip plays nowhere, then played: the bind takes the model's base
// (P5-4a2c2a, Review Focus 1).
void ccBindTakesModelBaseTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target cc-bind-takes-model-base\n");
	const auto block = [&] {
		AudioExcludedSection section;
		players::playBlock(*song);
	};
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::MIDI_OUT || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& midi = *static_cast<MIDIInstrument*>(output);
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		MIDIParamCollection* ccs = clip->paramManager.getMIDIParamCollection();
		if (ccs == nullptr) {
			continue;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* owner = setupModelStackWithThreeMainThingsButNoNoteRow(
		    memory, song, deluge::model::owner_of(midi), clip, &clip->paramManager);
		ModelStackWithAutoParam* lane = ccs->getAutoParamFromId(
		    owner->addParamCollectionAndId(ccs, clip->paramManager.getMIDIParamCollectionSummary(), 74), true);
		if (lane == nullptr || lane->autoParam == nullptr || !lane->laneView().empty()) {
			continue;
		}
		const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
		if (!address) {
			continue;
		}
		{
			AudioExcludedSection section;
			midi.active_sets().unbind();
		}
		const int32_t original = players::shownValue(*lane);
		const int32_t value = original ^ 0x20000000;
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::SetParamValue edit{*address, value, deluge::project::WhileRecording::Record,
		                                  0,        0,     deluge::edits::SetParamValue::Resolve::WRITE};
		const uint32_t sentBeforeEdit = players::reactionCounts().cc_send;
		if (deluge::edits::apply(ctx, edit) != Error::NONE) {
			continue;
		}
		const uint32_t sentByEdit = players::reactionCounts().cc_send - sentBeforeEdit;
		std::fprintf(io.out, "LEG-RAN cc-bind-takes-model-base\n");
		check(base_of(*lane) == value, "cc-bind-takes-model-base: the edit wrote the lane's base");
		ccs->noteSetChanged();
		block();
		check(midi.active_sets().played(*ccs, 74) == std::optional<int32_t>{value},
		      "cc-bind-takes-model-base: the bound CC lane plays the model's base");
		// Undone with nothing playing the set (Review Focus 2): it shows the restored model value
		{
			AudioExcludedSection section;
			midi.active_sets().unbind();
		}
		const uint32_t sentBeforeUndo = players::reactionCounts().cc_send;
		check(actionLogger.revert(BEFORE, false, false), "undo-unplayed-shows-model: the edit undoes");
		// It sends as the edit did for the value it now shows: one CC for one change, none for a value it doesn't show
		check(players::reactionCounts().cc_send - sentBeforeUndo == sentByEdit && sentByEdit <= 1,
		      "undo-unplayed-shows-model: the undo sends one CC for the change it shows, as the edit did");
		check(base_of(*lane) == original && players::shownValue(*lane) == original,
		      "undo-unplayed-shows-model: the unplayed set shows the restored base");
		ccs->noteSetChanged();
		block();
		actionLogger.deleteAllLogs();
		return;
	}
}

// The sample preview, which no player plays, takes its levels as bases: what it shows is what it was given
// (P5-4a2c2a, Review Focus 3).
void previewLevelsFromBasesTarget(Song* /*song*/) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target preview-levels-from-bases\n");
	if (AudioEngine::paramManagerForSamplePreview == nullptr) {
		return;
	}
	PatchedParamSet& params = *AudioEngine::paramManagerForSamplePreview->getPatchedParamSet();
	const int32_t postFx = deluge::bridge::patchedIndex(deluge::instruments::classic::params::kVolumePostFX);
	const int32_t local = deluge::bridge::patchedIndex(deluge::instruments::classic::params::kVolume);
	AudioEngine::PreviewVolume volume = AudioEngine::PreviewVolume::neutral();
	volume.volumePostFX = 0x1A000000;
	volume.localVolume = -0x05000000;
	AudioEngine::soundPreview(volume);
	std::fprintf(io.out, "LEG-RAN preview-levels-from-bases\n");
	check(base_value(params.baselineOf(postFx), *params.docForParam(postFx)) == 0x1A000000
	          && players::shownValue(params, postFx) == 0x1A000000,
	      "preview-levels-from-bases: the post-FX volume is the preview's base and what it shows");
	check(base_value(params.baselineOf(local), *params.docForParam(local)) == -0x05000000
	          && players::shownValue(params, local) == -0x05000000,
	      "preview-levels-from-bases: the local volume is the preview's base and what it shows");
	// The render reads the preview from its player, never its manager, and the player plays the levels given
	const players::ManagerReads manager{*AudioEngine::paramManagerForSamplePreview};
	const auto soundFallbacks = [] {
		return players::playerManagerReadsBy[std::to_underlying(players::ManagerReadSite::SoundFallback)];
	};
	const uint32_t before = soundFallbacks();
	deluge::memory::noteRenderBlock(true);
	const players::ParamReads& reads = AudioEngine::sampleForPreview->reads(manager);
	const int32_t playedPostFx = reads.patched(postFx);
	deluge::memory::noteRenderBlock(false);
	check(&reads == static_cast<const players::ParamReads*>(&AudioEngine::sampleForPreview->player())
	          && soundFallbacks() == before,
	      "preview-levels-from-bases: the render reads the preview from its player");
	check(playedPostFx == 0x1A000000, "preview-levels-from-bases: the preview's player plays the level it was given");
}

// stutterRateDetentByState: the stutter-rate knob's middle detent, asked of the owner's stutter
// (model::stutterRateIndicatesMiddle, which the knob view asks wherever params::detent_follows_stutter), is what
// UnpatchedParamSet::shouldParamIndicateMiddleValue gave (compared with it before it was deleted): marked for a free
// stutter, and for a quantized one only while stuttering, with the owner's stutter its own or the song's. The knobs'
// own rule for a turn's detent (controls::indicates_middle, which ModKnobs::turn asks and whose answer blinks a centred
// knob) is asked on the stutter-rate lane of a synth (UnpatchedSound) and a kit's chain (UnpatchedGlobal) in every
// state.
void stutterRateDetentByStateTarget(Song* song) {
	std::fprintf(io.out, "# target stutter-rate-detent-by-state\n");
	namespace params = deluge::modulation::params;
	Song* const currentBefore = currentSong;
	deluge::test::make_current(song);
	const bool song_quantized = song->live.master_channel.binding().effects().stutter.quantized;
	int32_t states = 0;
	int32_t owners = 0;
	for (const OutputType type : {OutputType::SYNTH, OutputType::KIT}) {
		Output* output = song->live.media.first_output;
		while (output != nullptr && (output->type != type || output->getActiveClip() == nullptr)) {
			output = output->next;
		}
		if (output == nullptr) {
			continue;
		}
		const params::Kind kind =
		    type == OutputType::KIT ? params::Kind::UnpatchedGlobal : params::Kind::UnpatchedSound;
		const deluge::project::ParamAddress rate =
		    deluge::bridge::addressOf(deluge::project::OwnerId::instrument(*output->id()), kind,
			                          params::UNPATCHED_STUTTER_RATE, output->getActiveClip()->id());
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* lane = deluge::test::param_stack_exact(*song, rate, memory);
		check(lane != nullptr, "stutter-rate-detent-by-state: the owner's stutter-rate lane resolves");
		if (lane == nullptr) {
			continue;
		}
		++owners;
		const deluge::model::EffectsOwner effects = *deluge::model::effects_owner_of(deluge::model::owner_of(*output));
		const deluge::effects::EffectStates before = effects.effects();
		for (const bool follows_song : {false, true}) {
			for (const bool quantized : {true, false}) {
				for (const bool stuttering : {false, true}) {
					deluge::effects::EffectStates next = before;
					next.stutter.use_song_stutter = follows_song;
					next.stutter.quantized = quantized;
					deluge::model::storeEffects(effects, next);
					if (stuttering) {
						deluge::ui::scenes::spec::hold(deluge::ui::shell::Gesture::Stuttering);
					}
					const bool marked = deluge::model::stutterRateIndicatesMiddle(
					    effects.effects().stutter, deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering));
					if (stuttering) {
						deluge::ui::scenes::spec::let_go(deluge::ui::shell::Gesture::Stuttering);
					}
					const bool quantized_now = follows_song ? song_quantized : quantized;
					// The knobs' own rule for the turn's detent (`ModKnobs::turn`).
					const bool blinks = deluge::ui::controls::indicates_middle(
					    rate, deluge::modulation::params::paramInfoFor(kind, params::UNPATCHED_STUTTER_RATE),
					    quantized_now, stuttering);
					check(marked == (!quantized_now || stuttering),
					      "stutter-rate-detent-by-state: a free stutter's rate is marked, a quantized one's only while "
					      "stuttering");
					check(blinks == marked,
					      "stutter-rate-detent-by-state: the knobs stop a turn on a centred rate exactly "
					      "when it is marked");
					++states;
				}
			}
		}
		deluge::model::storeEffects(effects, before);
	}
	deluge::test::make_current(currentBefore);
	std::fprintf(io.out, "LEG-RAN stutter-rate-detent-by-state (%d owners, %d states)\n", owners, states);
}

// A quantized stutter ended on a playing sound: its rate returns, as the lane's base, to where it was before the
// stutter, and the player plays it (P5-4a2c2a, Review Focus 5).
void stutterEndPostsBaseTarget(Song* song) {
	std::fprintf(io.out, "# target stutter-end-posts-base\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		Clip* clip = output->getActiveClip();
		synth.bindPlayer();
		if (!synth.player().plays(clip->paramManager)) {
			continue;
		}
		constexpr int32_t kRate = deluge::modulation::params::UNPATCHED_STUTTER_RATE;
		UnpatchedParamSet& unpatched = *clip->paramManager.getUnpatchedParamSet();
		if (!unpatched.docForParam(kRate)->nodes().empty()) {
			continue;
		}
		const int32_t baseBefore = base_value(unpatched.baselineOf(kRate), *unpatched.docForParam(kRate));
		const int32_t restored = baseBefore ^ 0x10000000;
		deluge::model::SongStutter& stutter = song->live.stutter;
		const deluge::effects::StutterState playingBefore = stutter.playing;
		stutter.playing.quantized = true;
		stutter.valueBeforeStuttering = restored;
		Song* const currentBefore = currentSong;
		deluge::test::make_current(song);
		deluge::model::endStutter(&clip->paramManager);
		deluge::test::make_current(currentBefore);
		std::fprintf(io.out, "LEG-RAN stutter-end-posts-base\n");
		check(base_value(unpatched.baselineOf(kRate), *unpatched.docForParam(kRate)) == restored,
		      "stutter-end-posts-base: the restored rate is the lane's base");
		check(synth.player().unpatched(kRate) == restored,
		      "stutter-end-posts-base: the player plays the restored rate");
		stutter.playing = playingBefore;
		deluge::project::set_base(*unpatched.docForParam(kRate), unpatched.baselineOf(kRate), baseBefore);
		deluge::modulation::markLanesChanged(unpatched);
		deluge::players::postPlayed(unpatched, kRate, deluge::players::PlayerCommand::Kind::TEMPORARY, baseBefore);
		return;
	}
}

// A delete of a region holding every node of a playing lane empties it, and the kernel zeroes its base: the player
// plays 0 from now, not its old value until the next publish.
void deleteEmptiesLaneTarget(Song* song) {
	std::fprintf(io.out, "# target delete-empties-lane\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		Clip* clip = output->getActiveClip();
		const int32_t length = clip->loopLength();
		constexpr int32_t kKey = deluge::modulation::params::LOCAL_LPF_FREQ;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* lane =
		    setupModelStackWithThreeMainThingsIncludingNoteRow(memory, song, clip, 0, nullptr,
			                                                   deluge::model::owner_of(*output), &clip->paramManager)
		        ->getPatchedAutoParamFromId(kKey);
		if (lane == nullptr || lane->autoParam == nullptr || !lane->laneView().empty() || length < 96) {
			continue;
		}
		ParamCollection& collection = *lane->paramCollection;
		const int32_t baseBefore = base_of(*lane);
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
			(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), 8, 1 << 28, false);
			(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), 16, 1 << 27, false);
		}
		deluge::modulation::markLanesChanged(collection);
		deluge::modulation::publishDirtyLanes(true);
		synth.bindPlayer();
		if (!synth.player().plays(clip->paramManager) || synth.player().patched(kKey) == 0) {
			continue;
		}
		std::fprintf(io.out, "LEG-RAN delete-empties-lane\n");
		deluge::automation::delete_nodes_within_region(deluge::bridge::target_of(*lane, std::nullopt), 0, length / 2,
		                                               lane->getLoopLength());
		check(lane->laneView().empty() && base_of(*lane) == 0,
		      "delete-empties-lane: the emptied lane's base is zeroed");
		check(synth.player().patched(kKey) == 0, "delete-empties-lane: the player plays the zeroed base from now");
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
			set_base_of(*lane, baseBefore);
		}
		deluge::modulation::markLanesChanged(collection);
		deluge::modulation::publishDirtyLanes(true);
		synth.bindPlayer();
		actionLogger.deleteAllLogs();
		return;
	}
}

void songParamsTarget(Song* song) {
	namespace players = deluge::players;
	using deluge::modulation::params::UNPATCHED_DELAY_AMOUNT;
	std::fprintf(io.out, "# target song-params\n");
	const auto block = [&] {
		AudioExcludedSection section;
		players::playBlock(*song);
	};
	if (!song->paramManager.containsAnyMainParamCollections()) {
		return;
	}
	block();
	check(song->track_player().plays(song->paramManager), "song-params: the song's set plays from its track player");
	// A song swapped in with nothing announced after it (a load publishes before an armed swap, whose old song's blocks
	// take the announcements) is bound at the next block all the same
	{
		AudioExcludedSection section;
		song->track_player().unbind();
	}
	block();
	block();
	check(song->track_player().plays(song->paramManager),
	      "song-params: the song's player binds at the next block with nothing announced (a song swap)");
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* lane =
	    song->setupModelStackWithSongAsTimelineCounter(memory)->getUnpatchedAutoParamFromId(UNPATCHED_DELAY_AMOUNT);
	if (lane == nullptr || lane->autoParam == nullptr || !lane->laneView().empty()) {
		return; // an unautomated lane: one edit is one value
	}
	const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
	if (!address) {
		return;
	}
	const int32_t before = players::shownValue(*lane);
	const int32_t value = before ^ 0x20000000;
	deluge::edits::Context ctx{*song, song->project};
	deluge::edits::SetParamValue edit{*address, value, deluge::project::WhileRecording::Record,
	                                  0,        0,     deluge::edits::SetParamValue::Resolve::WRITE};
	if (deluge::edits::apply(ctx, edit) != Error::NONE) {
		return;
	}
	block();
	const players::ManagerReads manager{song->paramManager};
	check(song->track_player().unpatched(UNPATCHED_DELAY_AMOUNT) == value,
	      "song-params: a master param edited in session reaches the song's track player");
	check(song->reads(manager).unpatched(UNPATCHED_DELAY_AMOUNT) == value,
	      "song-params: the render's reads of the master take the track player's value");
	{
		AudioExcludedSection section;
		(void)players::stepSongParams(*song, 1);
	}
	check(song->track_player().unpatched(UNPATCHED_DELAY_AMOUNT) == value,
	      "song-params: the step keeps the player's unautomated value");
	deluge::edits::SetParamValue back{*address, before, deluge::project::WhileRecording::Record,
	                                  0,        0,      deluge::edits::SetParamValue::Resolve::WRITE};
	(void)deluge::edits::apply(ctx, back);
	block();

	// Leaving automation mode (the arranger stopped, session played) puts the master's unautomated values back where
	// the player plays them
	song->setParamsInAutomationMode(true); // backs up `before`
	ParamCollection& globals = *lane->paramCollection;
	{
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
		(void)deluge::project::setNodeAtPos(frame_of(*lane), *lane->doc(), 0, before ^ 0x10000000, false);
	}
	deluge::modulation::markLanesChanged(globals);
	deluge::modulation::publishDirtyLanes(true);
	block();
	players::postPlayed(globals, UNPATCHED_DELAY_AMOUNT, players::PlayerCommand::Kind::TEMPORARY,
	                    before ^ 0x10000000); // where the arranger's automation left it
	song->setParamsInAutomationMode(false);
	block();
	check(song->track_player().unpatched(UNPATCHED_DELAY_AMOUNT) == before,
	      "song-params: leaving automation mode puts the master's unautomated value back in its player");
	{
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
		lane->doc()->write_nodes().clear();
	}
	deluge::modulation::markLanesChanged(globals);
	deluge::modulation::publishDirtyLanes(true);
	block();
	actionLogger.deleteAllLogs();
}

// The arranger's tick steps the song's own params through its track player, never the manager: a song tempo lane with
// two steps, ticked two bars, moves the tempo as the lane says and reads no manager on the way.
void songTickPlaysFromPlayerTarget(Song* song) {
	namespace players = deluge::players;
	using players::ManagerReadSite;
	std::fprintf(io.out, "# target song-tick-plays-from-player\n");
	if (!song->paramManager.containsAnyMainParamCollections()) {
		return;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* lane = song->setupModelStackWithSongAsTimelineCounter(memory)->getUnpatchedAutoParamFromId(
	    deluge::modulation::params::UNPATCHED_TEMPO);
	if (lane == nullptr || lane->autoParam == nullptr || !lane->laneView().empty()) {
		return;
	}
	check(lane->doc()->absolute_nodes,
	      "song-tick-plays-from-player: the song's tempo automation holds absolute tempos");
	const auto block = [&] {
		AudioExcludedSection section;
		players::playBlock(*song);
	};
	ParamCollection& globals = *lane->paramCollection;
	const auto publish = [&] {
		deluge::modulation::markLanesChanged(globals);
		deluge::modulation::publishDirtyLanes(true);
		block();
	};
	const float bpmBefore = song->calculateBPM();
	const int32_t posBefore = arrangement.lastProcessedPos;
	const auto bar = static_cast<int32_t>(song->getBarLength());
	constexpr int32_t kFirst = 12000;  // 120 BPM
	constexpr int32_t kSecond = 14000; // 140 BPM, from the second bar
	const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
	if (!address) {
		return;
	}
	// Two regions, as a knob turned over each bar writes them
	deluge::edits::Context ctx{*song, song->project};
	deluge::edits::SetParamValue first{*address, kFirst, deluge::project::WhileRecording::Record,
	                                   0,        bar,    deluge::edits::SetParamValue::Resolve::WRITE};
	deluge::edits::SetParamValue second{*address, kSecond, deluge::project::WhileRecording::Record,
	                                    bar,      bar,     deluge::edits::SetParamValue::Resolve::WRITE};
	if (deluge::edits::apply(ctx, first) != Error::NONE || deluge::edits::apply(ctx, second) != Error::NONE) {
		check(false, "song-tick: the tempo regions are written");
		return;
	}
	song->setParamsInAutomationMode(true); // the arranger plays the song's automation
	publish();
	check(song->track_player().plays(song->paramManager), "song-tick: the song's sets play from its track player");

	const auto& by = players::playerManagerReadsBy;
	const auto at = [&](ManagerReadSite site) { return by[std::to_underlying(site)]; };
	const uint32_t songBefore = at(ManagerReadSite::SongFallback);
	const uint32_t automationBefore = at(ManagerReadSite::TickAutomation);
	const uint32_t stepBefore = at(ManagerReadSite::TickStep);
	int32_t tempoInFirstBar = 0;
	int32_t tempoInSecondBar = 0;
	constexpr int32_t kStep = 24;
	// The arranger's start: the playhead to 0, the song's params sought there
	arrangement.lastProcessedPos = 0;
	{
		alignas(ModelStackWithThreeMainThings) char seekMemory[MODEL_STACK_MAX_SIZE];
		song->paramManager.setPlayPos(0, song->setupModelStackWithSongAsTimelineCounter(seekMemory), false);
	}
	block();
	deluge::memory::noteRenderBlock(true);
	for (int32_t pos = kStep; pos <= 2 * bar - kStep; pos += kStep) {
		arrangement.lastProcessedPos = pos; // as the arranger's tick moves it before stepping the song
		if (players::songParamsAutomated(*song)) {
			(void)players::stepSongParams(*song, kStep);
			song->updateBPMFromAutomation();
		}
		if (pos == bar / 2) {
			tempoInFirstBar = static_cast<int32_t>(std::lround(song->calculateBPM()));
		}
		if (pos == bar + bar / 2) {
			tempoInSecondBar = static_cast<int32_t>(std::lround(song->calculateBPM()));
		}
	}
	deluge::memory::noteRenderBlock(false);
	check(at(ManagerReadSite::SongFallback) == songBefore, "song-tick: the song's reads took no manager");
	check(at(ManagerReadSite::TickAutomation) == automationBefore,
	      "song-tick: the tick asked the player, not the manager, whether the song's params are automated");
	check(at(ManagerReadSite::TickStep) == stepBefore, "song-tick: the tick stepped the player, not the manager");
	if (tempoInFirstBar != kFirst / 100 || tempoInSecondBar != kSecond / 100) {
		std::fprintf(io.err, "song-tick: tempos %d and %d BPM\n", tempoInFirstBar, tempoInSecondBar);
	}
	check(tempoInFirstBar == kFirst / 100, "song-tick: the first bar plays the lane's first tempo");
	check(tempoInSecondBar == kSecond / 100, "song-tick: the second bar plays the lane's second tempo");

	check(deluge::edits::delete_param_automation(ctx, *address) == Error::NONE,
	      "song-tick: the tempo automation is deleted after");
	song->setParamsInAutomationMode(false);
	publish();
	arrangement.lastProcessedPos = posBefore;
	song->setBPM(bpmBefore);
	actionLogger.deleteAllLogs();
}

// A kit's MIDI and gate drum rows play their arp and expression sets from the kit's clip player, and keep doing so
// when a row loses its drum and gets it back (a drum change announces itself).
void drumRowsTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target drum-rows\n");
	const auto block = [&] {
		AudioExcludedSection section;
		players::playBlock(*song);
	};
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::KIT || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& kit = *static_cast<Kit*>(output);
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		NoteRow* row = nullptr;
		for (NoteRow& candidate : clip->noteRows) {
			if (candidate.drum != nullptr
			    && (candidate.drum->type == DrumType::MIDI || candidate.drum->type == DrumType::GATE)
			    && candidate.params().getArpParamSet() != nullptr && candidate.row_id()) {
				row = &candidate;
				break;
			}
		}
		if (row == nullptr) {
			continue;
		}
		(void)row->params().ensureExpressionParamSetExists(true);
		kit.active_sets().reserve_rows(2 * static_cast<int32_t>(std::ssize(clip->noteRows)));
		block();
		const auto paired = [&](NoteRow& r, const char* what) {
			check(r.params().getArpParamSet()->binding() == &kit.active_sets()
			          && r.params().getExpressionParamSet()->binding() == &kit.active_sets(),
			      what);
		};
		paired(*row, "drum-rows: a MIDI or gate drum row's arp and expression play from the kit");
		check(kit.active_sets().row_arp_values(*row).has_value(), "drum-rows: the kit's arpeggiator reads the player");

		// The row loses its drum and gets it back: each step announced, the row's sets played again
		deluge::edits::Context ctx{*song, song->project};
		const deluge::project::ClipId clipId{clip->id()};
		const deluge::project::NoteRowId rowId = *row->row_id();
		const std::optional<deluge::project::KitRowId> kitRow = row->doc_kit_row();
		deluge::edits::SetNoteRowKitRow unlink{clipId, rowId, std::nullopt};
		if (kitRow && deluge::edits::apply(ctx, unlink, nullptr) == Error::NONE) {
			block();
			deluge::edits::SetNoteRowKitRow relink{clipId, rowId, kitRow};
			check(deluge::edits::apply(ctx, relink, nullptr) == Error::NONE, "drum-rows: the row gets its drum back");
			block();
			for (NoteRow& r : clip->noteRows) {
				if (r.row_id() == rowId && r.params().getArpParamSet() != nullptr) {
					(void)r.params().ensureExpressionParamSetExists(true);
					block();
					paired(r, "drum-rows: a row given its drum back plays from the kit");
				}
			}
		}
		actionLogger.deleteAllLogs();
		return;
	}
}

// One reaction per change: an edit to a playing sound's patched param reacts once, from its player.
void playerReactionTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target player-reaction\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		synth.bindPlayer();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* lane = setupModelStackWithThreeMainThingsButNoNoteRow(
		                                    memory, song, deluge::model::owner_of(synth), output->getActiveClip(),
		                                    &output->getActiveClip()->paramManager)
		                                    ->getPatchedAutoParamFromId(deluge::modulation::params::LOCAL_LPF_FREQ);
		const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
		if (!address || !lane->laneView().empty()) {
			continue; // an unautomated lane: one edit is one value change
		}
		const int32_t value = deluge::players::shownValue(*lane) ^ 0x01000000;
		const uint32_t lpfBefore = players::soundLpfReactions;
		const uint32_t playerBefore = players::playerReactions;
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::SetParamValue edit{*address, value, deluge::project::WhileRecording::Record,
		                                  0,        0,     deluge::edits::SetParamValue::Resolve::WRITE};
		if (deluge::edits::apply(ctx, edit) != Error::NONE) {
			continue;
		}
		check(players::soundLpfReactions - lpfBefore == 1, "player-reaction: one LPF reaction for one edit");
		check(players::playerReactions - playerBefore == 1, "player-reaction: the player made it");
		check(synth.player().patched(deluge::modulation::params::LOCAL_LPF_FREQ) == value,
		      "player-reaction: the player plays the edit");
		actionLogger.deleteAllLogs();
		return;
	}
}

// The value shown is the one that plays: a playing set's from its player, a set no player plays from its model.
void playerShownTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target player-shown\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		synth.bindPlayer();
		constexpr int32_t kKey = deluge::modulation::params::LOCAL_LPF_FREQ;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* lane = setupModelStackWithThreeMainThingsButNoNoteRow(
		                                    memory, song, deluge::model::owner_of(synth), output->getActiveClip(),
		                                    &output->getActiveClip()->paramManager)
		                                    ->getPatchedAutoParamFromId(kKey);
		check(players::shownValue(*lane) == synth.player().patched(kKey),
		      "player-shown: a playing set shows its player");
		check(players::shownValue(*lane->paramCollection, kKey) == synth.player().patched(kKey),
		      "player-shown: by collection too");
		break;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* tempo =
	    song->setupModelStackWithSongAsTimelineCounter(memory)->getUnpatchedAutoParamFromId(
	        deluge::modulation::params::UNPATCHED_TEMPO);
	if (tempo != nullptr && tempo->autoParam != nullptr) {
		// The song's params play from its track player (P5-4a2b2b2) where it plays them; else its manager's
		const int32_t shown = players::shownValue(*tempo);
		check(song->track_player().plays(song->paramManager)
		          ? shown == song->track_player().unpatched(deluge::modulation::params::UNPATCHED_TEMPO)
				  : shown == deluge::players::shownValue(*tempo),
		      "player-shown: the song's params show their track player, or their manager where none plays them");
	}
}

// A command after a publish the render has not followed yet: the render's next block keeps the commanded value (it
// does not take the older published base over it).
void playerCommandRaceTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target player-command-race\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		synth.bindPlayer();
		PatchedParamSet& patched = *output->getActiveClip()->paramManager.getPatchedParamSet();
		constexpr int32_t kKey = deluge::modulation::params::LOCAL_LPF_FREQ;
		deluge::project::DocAutoParam* lane = patched.findDocParamForKey(kKey);
		if (lane == nullptr || !lane->nodes().empty()) {
			continue;
		}
		const int32_t held = base_value(0, *lane);
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
			set_base(*lane, 0, held ^ 0x01000000); // an older edit's base, published but not yet followed
		}
		deluge::modulation::markLanesChanged(patched);
		deluge::modulation::publishDirtyLanes(true);
		players::postPlayed(patched, kKey, players::PlayerCommand::Kind::TEMPORARY, held ^ 0x02000000);
		{
			AudioExcludedSection section;
			players::playBlock(*song);
		}
		check(synth.player().patched(kKey) == (held ^ 0x02000000),
		      "player-command-race: the render keeps the commanded value over an older publish");
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
			set_base(*lane, 0, held);
		}
		deluge::modulation::markLanesChanged(patched);
		deluge::modulation::publishDirtyLanes(true);
		synth.bindPlayer();
		return;
	}
}

// A source's level made automated, its value still silent, makes a cable into it usable: the crossing is the model's
// (its automation appearing), which a player's value report cannot see, so the manager's notify runs setupPatching
// for a set a player plays too.
void sourceSilenceTarget(Song* song) {
	std::fprintf(io.out, "# target source-silence\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		if (synth.getSynthMode() != SynthMode::Subtractive) {
			continue;
		}
		Clip* clip = output->getActiveClip();
		synth.bindPlayer();
		deluge::modulation::publishDirtyLanes(true);
		alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
		ModelStackWithThreeMainThings* ms = setupModelStackWithThreeMainThingsButNoNoteRow(
		    mem, song, deluge::model::owner_of(synth), clip, &clip->paramManager);
		alignas(ModelStackWithAutoParam) char laneMem[MODEL_STACK_MAX_SIZE]{};
		ModelStackWithAutoParam* noise = setupModelStackWithThreeMainThingsButNoNoteRow(
		                                     laneMem, song, deluge::model::owner_of(synth), clip, &clip->paramManager)
		                                     ->getPatchedAutoParamFromId(params::LOCAL_NOISE_VOLUME);
		if (noise == nullptr || noise->autoParam == nullptr || !noise->doc()->nodes().empty()) {
			continue;
		}
		const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*noise);
		if (!address) {
			continue;
		}
		PatchCableSet& cables = *clip->paramManager.getPatchCableSet();
		const deluge::instruments::classic::patch::CableTarget target =
		    deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_NOISE_VOLUME);
		deluge::edits::Context ctx{*song, song->project};
		const auto fresh = [] {
			actionLogger.firstAction[BEFORE] = nullptr;
			actionLogger.firstAction[AFTER] = nullptr;
		};
		int32_t applied = 0;
		// Silent and unautomated, with a cable from the first local LFO into it: the cable is not usable
		fresh();
		deluge::edits::SetParamValue silence{
		    *address, std::numeric_limits<int32_t>::min(),         deluge::project::WhileRecording::Record, 0,
		    0,        deluge::edits::SetParamValue::Resolve::EXACT};
		applied += apply_checked(ctx, silence) == Error::NONE ? 1 : 0;
		fresh();
		const std::optional<deluge::bridge::LaneTarget> depth = deluge::edits::cableDepthLaneForEdit(
		    *song, *deluge::edits::ownerAddressFor(*ms), PatchSource::LfoLocal1, target);
		if (!depth) {
			return;
		}
		deluge::edits::SetParamValue cable{
		    *deluge::edits::addressFor(*depth),          1 << 28, deluge::project::WhileRecording::Record, 0, 0,
		    deluge::edits::SetParamValue::Resolve::EXACT};
		applied += apply_checked(ctx, cable) == Error::NONE ? 1 : 0;
		deluge::modulation::publishDirtyLanes(true);
		const auto usable = [&] {
			const std::optional<size_t> c = cables.records().find(PatchSource::LfoLocal1, target);
			return c.has_value() && static_cast<int32_t>(*c) < cables.numUsablePatchCables;
		};
		check(!usable(), "source-silence: a cable into a silent source is not usable");
		// Automated over a region, the source can sound: its cable becomes usable
		fresh();
		deluge::edits::SetParamValue region{*address,
		                                    0,
		                                    deluge::project::WhileRecording::Record,
		                                    0,
		                                    clip->loopLength() / 4,
		                                    deluge::edits::SetParamValue::Resolve::EXACT};
		applied += apply_checked(ctx, region) == Error::NONE ? 1 : 0;
		deluge::modulation::publishDirtyLanes(true);
		check(usable(), "source-silence: automating the source makes its cable usable");
		for (int32_t a = 0; a < applied; a++) {
			revert_checked(BEFORE, false, false);
		}
		deluge::modulation::publishDirtyLanes(true);
		return;
	}
}

// A cable's played depth changing raises the reverb's recompute, as the cable set's notify did on every change: an
// automated cable to the reverb amount re-picks the reverb candidate.
void cableReverbTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target cable-reverb\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		synth.bindPlayer();
		PatchCableSet& cables = *output->getActiveClip()->paramManager.getPatchCableSet();
		if (cables.numPatchCables == 0) {
			continue;
		}
		const int32_t key = PatchCableSet::getParamId(cables.patchCables[0].destination, cables.patchCables[0].from);
		const std::optional<int32_t> held = players::playingValue(cables, key);
		if (!held) {
			continue;
		}
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = false;
		players::postPlayed(cables, key, players::PlayerCommand::Kind::TEMPORARY, *held ^ 0x00100000);
		check(AudioEngine::mustUpdateReverbParamsBeforeNextRender,
		      "cable-reverb: a cable's change raises the reverb flag");
		players::postPlayed(cables, key, players::PlayerCommand::Kind::TEMPORARY, *held);
		return;
	}
}

// A clip a player played and plays no longer (another clip of its synth launched) shows its lanes at the position it
// was last played: an automated lane's value there, any other its base.
void unplayedClipShowsLaneTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target unplayed-clip-shows-lane\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		Clip* clip = output->getActiveClip();
		PatchedParamSet& patched = *clip->paramManager.getPatchedParamSet();
		int32_t key = -1;
		for (int32_t p = 0; p < patched.getNumParams() && key < 0; p++) {
			const deluge::project::DocAutoParam* lane = patched.findDocParamForKey(p);
			if (lane != nullptr && std::ssize(lane->nodes()) >= 2) {
				key = p;
			}
		}
		if (key < 0) {
			continue;
		}
		const deluge::project::DocAutoParam& lane = *patched.findDocParamForKey(key);
		const int32_t length = clip->loopLength();
		const int32_t pos = (lane.nodes()[0].pos + lane.nodes()[1].pos) / 2; // between its first two nodes
		const int32_t held = clip->lastProcessedPos;
		clip->lastProcessedPos = pos;
		synth.bindPlayer();      // played there
		synth.player().unbind(); // and no longer
		const int32_t expected = deluge::project::getValueAtPos(
		    deluge::project::LaneView::of(lane, patched.baselineOf(key), deluge::project::kFullRange),
		    static_cast<uint32_t>(pos), length, false);
		check(players::shownValue(patched, key) == expected,
		      "unplayed-clip-shows-lane: an automated lane shows its value where it was last played");
		clip->lastProcessedPos = held;
		synth.bindPlayer();
		return;
	}
}

// A command on the interaction tier after a publish the render has not followed, the model since changed again: the
// render still follows that publish's lanes (the command takes only its bases), so a lane the snapshot automates plays
// as automated though the model's lane, unpublished, has lost its nodes.
void commandKeepsPublishTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target command-keeps-publish\n");
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto& synth = *static_cast<SoundInstrument*>(output);
		PatchedParamSet& patched = *output->getActiveClip()->paramManager.getPatchedParamSet();
		constexpr int32_t kAutomated = deluge::modulation::params::LOCAL_LPF_FREQ;
		constexpr int32_t kCommanded = deluge::modulation::params::LOCAL_LPF_RESONANCE;
		deluge::project::DocAutoParam* lane = patched.findDocParamForKey(kAutomated);
		if (lane == nullptr || !lane->nodes().empty() || !patched.findDocParamForKey(kCommanded)) {
			continue;
		}
		synth.bindPlayer();
		deluge::modulation::publishDirtyLanes(true);
		{
			AudioExcludedSection section;
			deluge::memory::noteRenderBlock(true); // the render's block: its lanes are the snapshot's
			players::playBlock(*song);
			deluge::memory::noteRenderBlock(false);
		}
		const deluge::project::DocAutoParam kept = *lane;
		const int32_t length = output->getActiveClip()->loopLength();
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
			deluge::project::setNodeAtPos(patched.frameOf(kAutomated), *lane, 0, 1 << 28, true);
			deluge::project::setNodeAtPos(patched.frameOf(kAutomated), *lane, length / 2, -(1 << 28), true);
		}
		deluge::modulation::markLanesChanged(patched);
		deluge::modulation::publishDirtyLanes(true); // the render has not followed it yet
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
			lane->write_nodes().clear(); // the model moves on, unpublished
		}
		const std::optional<int32_t> resonance = players::playingValue(patched, kCommanded);
		players::postPlayed(patched, kCommanded, players::PlayerCommand::Kind::TEMPORARY,
		                    resonance.value_or(0) ^ 0x00100000);
		{
			AudioExcludedSection section;
			deluge::memory::noteRenderBlock(true); // the render's block: its lanes are the snapshot's
			players::playBlock(*song);
			deluge::memory::noteRenderBlock(false);
		}
		check(synth.player().automated(kAutomated),
		      "command-keeps-publish: the render follows the publish's lanes after a command");
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
			*lane = kept;
		}
		deluge::modulation::markLanesChanged(patched);
		deluge::modulation::publishDirtyLanes(true);
		synth.bindPlayer();
		return;
	}
}

// Every row of a playing clip plays from its clip player: rows added past the room the load made (to three times as
// many), each given its own expression, are all bound at the next block, none left on its manager.
void everyRowPlaysFromPlayerTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target every-row-plays-from-player\n");
	for (Clip* candidate : song->live.clips.session_clips) {
		if (candidate->type != ClipType::INSTRUMENT || candidate->output == nullptr
		    || candidate->output->type != OutputType::SYNTH || candidate->output->getActiveClip() != candidate) {
			continue;
		}
		auto* clip = static_cast<InstrumentClip*>(candidate);
		players::ActiveClipSets& player = static_cast<Instrument*>(clip->output)->active_sets();
		const auto block = [&] {
			AudioExcludedSection section;
			players::playBlock(*song);
		};
		block();
		const int32_t wanted = 2 * std::max<int32_t>(player.row_capacity(), 4);
		std::vector<int32_t> added;
		for (int32_t y = 0; y < 128 && std::ssize(added) < wanted; y++) {
			if (clip->getNoteRowForYNote(y) != nullptr) {
				continue;
			}
			NoteRow* row = clip->make_row_at(y);
			if (row == nullptr) {
				break;
			}
			(void)row->params().ensureExpressionParamSetExists(); // MPE on the new row, while it plays
			added.push_back(y);
		}
		ParamCollection::noteSetChanged();
		const uint32_t missesBefore = players::playerRoomMisses;
		block();
		check(players::playerRoomMisses == missesBefore,
		      "every-row: a row added while playing found room in its clip player");
		check(player.plays(*clip), "every-row: the clip player plays every row of the clip, each from its row");
		for (const int32_t y : added) {
			int32_t index = -1;
			if (clip->getNoteRowForYNote(y, &index) != nullptr) {
				(void)clip->detachNoteRowAtIndex(index);
			}
		}
		ParamCollection::noteSetChanged();
		block();
		actionLogger.deleteAllLogs();
		return;
	}
}

// The kit form of every-row-plays-from-player: rows added to the kit's active clip past the room its load made (each
// with its expression set, while playing) find room in its clip player, and it plays every row.
void everyKitRowPlaysFromPlayerTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target every-kit-row-plays-from-player\n");
	for (Clip* candidate : song->live.clips.session_clips) {
		if (candidate->type != ClipType::INSTRUMENT || candidate->output == nullptr
		    || candidate->output->type != OutputType::KIT || candidate->output->getActiveClip() != candidate) {
			continue;
		}
		auto* clip = static_cast<InstrumentClip*>(candidate);
		players::ActiveClipSets& player = static_cast<Instrument*>(clip->output)->active_sets();
		const auto block = [&] {
			AudioExcludedSection section;
			players::playBlock(*song);
		};
		block();
		const int32_t rowsBefore = static_cast<int32_t>(std::ssize(clip->noteRows));
		const int32_t wanted = 2 * std::max<int32_t>(player.row_capacity(), 4);
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song, clip);
		for (int32_t added = 0; added < wanted; added++) {
			NoteRow* row = clip->createNewNoteRowForKit(stack, false);
			if (row == nullptr) {
				break;
			}
			(void)row->params().ensureExpressionParamSetExists(true); // MPE on the new row, while it plays
		}
		const uint32_t missesBefore = players::playerRoomMisses;
		block();
		check(std::ssize(clip->noteRows) == rowsBefore + wanted,
		      "every-kit-row: rows were added past the room the load made");
		check(players::playerRoomMisses == missesBefore,
		      "every-kit-row: a kit row added while playing found room in its clip player");
		check(player.plays(*clip), "every-kit-row: the clip player plays every row of the kit clip, each from its row");
		while (std::ssize(clip->noteRows) > rowsBefore) {
			(void)clip->detachNoteRowAtIndex(static_cast<int32_t>(std::ssize(clip->noteRows)) - 1);
		}
		ParamCollection::noteSetChanged();
		block();
		actionLogger.deleteAllLogs();
		return;
	}
}

// A sound drum's row of a kit clip that is not the kit's active one does not bind the drum's player when it steps: the
// player plays the active clip's row, and a bind there would rebind (and re-patch) at every step.
void inactiveRowBindsNothingTarget(Song* song) {
	namespace players = deluge::players;
	std::fprintf(io.out, "# target inactive-row-binds-nothing\n");
	for (Clip* candidate : song->live.clips.session_clips) {
		if (candidate->type != ClipType::INSTRUMENT || candidate->output == nullptr
		    || candidate->output->type != OutputType::KIT || candidate->output->getActiveClip() == candidate) {
			continue;
		}
		auto* clip = static_cast<InstrumentClip*>(candidate);
		for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
			NoteRow& row = clip->noteRows[i];
			if (row.drum == nullptr || row.drum->type != DrumType::SOUND
			    || static_cast<Kit*>(clip->output)->playersFor(*clip, row).instance != nullptr) {
				continue;
			}
			alignas(ModelStackWithNoteRow) char mem[MODEL_STACK_MAX_SIZE]{};
			ModelStackWithNoteRow* ms =
			    setupModelStackWithTimelineCounter(mem, song, clip)->addNoteRow(clip->getNoteRowId(&row, i), &row);
			players::PendingNoteOnList pending{};
			const uint32_t before = players::playerDemandBinds;
			{
				// The row steps as the render steps it: on the render, with the render's own run held off. The render
				// plays a kit's rows from their published players, and a clip not the kit's active one publishes none:
				// the step of its model row is a probe, so its reach into the row list is no fault
				AudioExcludedSection section;
				const deluge::memory::RenderBlock render;
				const deluge::RenderReadProbe probe;
				(void)clip->player().play_row(*ms, row, 0, pending);
			}
			check(players::playerDemandBinds == before,
			      "inactive-row-binds-nothing: a row of an inactive clip binds nothing");
			return;
		}
	}
}

// Every published snapshot holds every lane's base under the key its lanes use, nodes or not: a base edited with the
// clock stopped on a lane without nodes is in the next snapshot, and a snapshot that cannot be built leaves the
// published one in place until the next publish.
void basePublishedTarget(Song* song) {
	namespace modulation = deluge::modulation;
	std::fprintf(io.out, "# target base-published\n");
	modulation::publishDirtyLanes(true);
	const auto basesOf = [](ParamCollection& collection) {
		std::vector<modulation::LaneSnapshot::Base> bases;
		collection.forEachBase([&](int32_t key, int64_t clip_offset, int32_t baseline) {
			bases.push_back(modulation::LaneSnapshot::Base::of(key, clip_offset, baseline));
		});
		std::ranges::sort(bases, {}, &modulation::LaneSnapshot::Base::key);
		return bases;
	};
	const auto holds = [&](ParamCollection& collection) {
		const modulation::LaneSnapshot* published = collection.published();
		const std::vector<modulation::LaneSnapshot::Base> model = basesOf(collection);
		return published != nullptr && std::ranges::equal(published->bases(), model, [](const auto& a, const auto& b) {
			       return a.key == b.key && a.clip_offset() == b.clip_offset();
		       });
	};
	int32_t collections = 0;
	int32_t differing = 0;
	for (Clip* clip : AllClips::everywhere(song)) {
		for (ParamCollectionSummary& summary : clip->paramManager.summaries) {
			if (summary.paramCollection == nullptr) {
				break;
			}
			if (summary.paramCollection->published() == nullptr) {
				continue;
			}
			collections++;
			differing += holds(*summary.paramCollection) ? 0 : 1;
		}
	}
	check(collections > 0, "base-published: the song publishes collections");
	check(differing == 0, "base-published: each snapshot holds every lane's base");

	InstrumentClip* clip = nullptr;
	for (Clip* candidate : song->live.clips.session_clips) {
		if (candidate->type == ClipType::INSTRUMENT && candidate->output != nullptr
		    && candidate->output->type == OutputType::SYNTH) {
			clip = static_cast<InstrumentClip*>(candidate);
			break;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-synth-clip-for-base-published\n");
		return;
	}
	alignas(ModelStackWithAutoParam) char m[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* lane =
	    setupModelStackWithThreeMainThingsIncludingNoteRow(m, song, clip, 0, nullptr,
		                                                   deluge::model::owner_of(*clip->output), &clip->paramManager)
	        ->getUnpatchedAutoParamFromId(params::UNPATCHED_PORTAMENTO);
	if (lane == nullptr || lane->autoParam == nullptr || lane->autoParam->isAutomated(*lane->doc())) {
		std::fprintf(io.out, "# no-plain-portamento-for-base-published\n");
		return;
	}
	ParamCollection& collection = *lane->paramCollection;
	const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
	check(address.has_value(), "base-published: portamento has an address");
	if (!address) {
		return;
	}
	deluge::edits::Context ctx{*song, song->project};
	const int32_t edited = base_of(*lane) + 23456789;
	deluge::edits::SetParamValue write{*address, edited, deluge::project::WhileRecording::Record,
	                                   0,        0,      deluge::edits::SetParamValue::Resolve::EXACT};
	apply_checked(ctx, write);
	modulation::publishDirtyLanes(true);
	const modulation::LaneSnapshot* published = collection.published();
	check(published != nullptr && published->base_value(params::UNPATCHED_PORTAMENTO) == std::optional<int32_t>{edited},
	      "base-published: a plain base edited while stopped is published");
	check(modulation::checkPublished(*song) == 0, "base-published: every snapshot equals the model after the edit");

	// Out of memory: the snapshot cannot be made, the published one stays, and the next publish takes the edit
	const uint32_t failuresBefore = modulation::publishFailures;
	const size_t snapshotSize = sizeof(modulation::LaneSnapshot)
	                            + (published->count * sizeof(modulation::LaneSnapshot::Entry))
	                            + (basesOf(collection).size() * sizeof(modulation::LaneSnapshot::Base));
	deluge::memory::failNextAllocationOfSize(snapshotSize);
	const int32_t again = edited + 1;
	deluge::edits::SetParamValue retry{*address, again, deluge::project::WhileRecording::Record,
	                                   0,        0,     deluge::edits::SetParamValue::Resolve::EXACT};
	apply_checked(ctx, retry); // the operation's end publishes, and that build fails
	check(collection.published() == published, "base-published: a failed build keeps the published snapshot");
	check(modulation::publishFailures == failuresBefore + 1, "base-published: the failure is counted");
	check(!deluge::memory::allocationFailurePending(), "base-published: the build tried the snapshot's allocation");
	modulation::publishDirtyLanes(true);
	check(collection.published() != nullptr
	          && collection.published()->base_value(params::UNPATCHED_PORTAMENTO) == std::optional<int32_t>{again},
	      "base-published: the next publish takes the edit");
	check(modulation::checkPublished(*song) == 0, "base-published: nothing stale after the retry");
}

// A sound's cable snapshot holds its records and the compiled routing it shares with the set: each cable edit's
// publish carries the new routing and records together, and a routing an older snapshot holds outlives the compile
// that replaced it.
void routingPublishedTarget(Song* song) {
	namespace modulation = deluge::modulation;
	InstrumentClip* clip = nullptr;
	for (Clip* candidate : song->live.clips.session_clips) {
		if (candidate->type == ClipType::INSTRUMENT && candidate->output != nullptr
		    && candidate->output->type == OutputType::SYNTH) {
			clip = static_cast<InstrumentClip*>(candidate);
			break;
		}
	}
	if (clip == nullptr) {
		std::fprintf(io.out, "# no-synth-clip-for-routing-published\n");
		return;
	}
	std::fprintf(io.out, "# target routing-published\n");
	alignas(ModelStackWithAutoParam) char mem[MODEL_STACK_MAX_SIZE]{};
	ModelStackWithThreeMainThings* ms = setupModelStackWithThreeMainThingsButNoNoteRow(
	    mem, song, deluge::model::owner_of(*clip->output), clip, &clip->paramManager);
	PatchCableSet& cables = *clip->paramManager.getPatchCableSet();
	deluge::edits::Context ctx{*song, song->project};
	const auto agrees = [&](const char* what) {
		modulation::publishDirtyLanes(true);
		const modulation::LaneSnapshot* published = cables.published();
		check(published != nullptr && published->routing() == cables.compiled()
		          && (cables.numPatchCables == 0 || published->routing() != nullptr),
		      what);
		check(published != nullptr && std::ranges::equal(published->cables(), cables.records().records()), what);
	};
	agrees("routing-published: the loaded set's snapshot holds its routing and records");
	// A recompile that routes the same keeps the routing and marks nothing; one that routes differently with the
	// records as they are (a cable made unusable) still gives the snapshot the new routing
	const deluge::modulation::CompiledRouting* loaded = cables.compiled();
	if (loaded == nullptr) {
		return;
	}
	loaded->hold(); // so a replaced routing cannot be freed and its block handed to the new one
	const modulation::LaneSnapshot* loadedSnapshot = cables.published();
	cables.setupPatching(*static_cast<SoundInstrument*>(clip->output), clip->paramManager);
	modulation::publishDirtyLanes(true);
	check(cables.compiled() == loaded && cables.published() == loadedSnapshot,
	      "routing-published: a recompile that routes the same keeps the routing and the snapshot");
	if (cables.numUsablePatchCables > 0) {
		std::bitset<kMaxNumPatchCables> fewer;
		for (int32_t c = 0; c < cables.numUsablePatchCables - 1; c++) {
			fewer.set(c);
		}
		const deluge::instruments::classic::CableRecords records = cables.records();
		cables.setupPatching(*clip->paramManager.getPatchCableSetSummary(), fewer);
		check(cables.compiled() != loaded,
		      "routing-published: a recompile that routes differently makes a new routing");
		if (cables.records() == records) {
			agrees("routing-published: a new routing with the same records publishes");
		}
		cables.setupPatching(*static_cast<SoundInstrument*>(clip->output), clip->paramManager);
		agrees("routing-published: the restored routing publishes");
	}
	loaded->let_go();

	const deluge::instruments::classic::patch::CableTarget cutoff =
	    deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_FREQ);
	if (cables.records().find(PatchSource::Random, cutoff).has_value()) {
		std::fprintf(io.out, "# random-to-cutoff-present-for-routing-published\n");
		return;
	}
	const modulation::LaneSnapshot* before = cables.published();
	const modulation::CompiledRouting* held = before != nullptr ? before->routing() : nullptr;
	const uint8_t heldUsable = held != nullptr ? held->num_usable() : 0;
	const deluge::project::ParamAddress soundOwner = *deluge::edits::ownerAddressFor(*ms);
	const auto listed = [&](PatchSource source, deluge::instruments::classic::patch::CableTarget target) {
		return deluge::edits::cables::index_in(cables.cableList(), source, target);
	};
	deluge::edits::EditCable add = deluge::edits::EditCable::add(
	    soundOwner, {PatchSource::Random, cutoff, deluge::instruments::classic::patch::CablePolarity::Bipolar});
	{
		// Held off the publish: the add is the model's, and the player waits for the publish to compile it
		const modulation::LaneOperation operation;
		check(apply_checked(ctx, add) == Error::NONE, "routing-published: add applies");
		check(held == nullptr || cables.compiled() == held, "routing-published: the add compiles at the publish");
		check(held == nullptr || (cables.published() == before && held->num_usable() == heldUsable),
		      "routing-published: the routing stays while the publish is held off");
	}
	check(held == nullptr || cables.compiled() != held, "routing-published: the publish compiles a new routing");
	agrees("routing-published: an added cable publishes its routing and records");

	deluge::edits::EditCable polarity = deluge::edits::EditCable::setPolarity(
	    soundOwner, *listed(PatchSource::Random, cutoff), deluge::instruments::classic::patch::CablePolarity::Unipolar);
	apply_checked(ctx, polarity);
	agrees("routing-published: a polarity change publishes");

	const deluge::instruments::classic::patch::CableTarget resonance =
	    deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_RESONANCE);
	if (!cables.records().find(PatchSource::Random, resonance).has_value()) {
		deluge::edits::EditCable reroute =
		    deluge::edits::EditCable::reroute(soundOwner, *listed(PatchSource::Random, cutoff), resonance);
		apply_checked(ctx, reroute);
		agrees("routing-published: a reroute publishes");
	}
	const std::optional<size_t> last = listed(PatchSource::Random, resonance).has_value()
	                                       ? listed(PatchSource::Random, resonance)
	                                       : listed(PatchSource::Random, cutoff);
	if (last) {
		deluge::edits::EditCable remove = deluge::edits::EditCable::remove(soundOwner, *last);
		apply_checked(ctx, remove);
		agrees("routing-published: a removal publishes");
	}
	check(modulation::checkPublished(*song) == 0, "routing-published: nothing stale after the cable edits");
}

// Every set the render can play is published, a track's or a drum's clipless set among them: each has a snapshot that
// equals the model, and a base written to one reaches its snapshot at the next publish.
void cliplessPublishedTarget(Song* song) {
	namespace modulation = deluge::modulation;
	std::fprintf(io.out, "# target clipless-published\n");
	std::vector<ParamManagerForTimeline*> clipless;
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (ParamManagerForTimeline* params = output->clipless_params()) {
			clipless.push_back(params);
		}
		if (output->type == OutputType::KIT) {
			for (Drum* drum : static_cast<Kit*>(output)->drums()) {
				if (drum->type == DrumType::SOUND) {
					if (ParamManagerForTimeline* params = static_cast<SoundDrum*>(drum)->clipless_params()) {
						clipless.push_back(params);
					}
				}
			}
		}
	}
	if (clipless.empty()) {
		std::fprintf(io.out, "# no-clipless-set\n");
		return;
	}
	modulation::publishDirtyLanes(true);
	int32_t unpublished = 0;
	for (ParamManagerForTimeline* params : clipless) {
		for (ParamCollectionSummary& summary : params->summaries) {
			if (summary.paramCollection == nullptr) {
				break;
			}
			unpublished += (summary.paramCollection->published() == nullptr) ? 1 : 0;
		}
	}
	check(unpublished == 0, "clipless-published: every clipless collection has a snapshot");
	check(modulation::checkPublished(*song) == 0, "clipless-published: each equals the model");

	ParamCollection* collection = clipless.front()->summaries[0].paramCollection;
	int32_t key = -1;
	collection->forEachBase([&](int32_t k, int64_t, int32_t) { key = (key < 0) ? k : key; });
	deluge::project::DocAutoParam* lane = key >= 0 ? collection->findDocParamForKey(key) : nullptr;
	if (lane == nullptr) {
		return;
	}
	const int32_t written = base_value(0, *lane) + 34567;
	{
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
		set_base(*lane, 0, written);
	}
	modulation::markLanesChanged(*collection);
	modulation::publishDirtyLanes(true);
	check(collection->published() != nullptr
	          && collection->published()->clip_offset(key) == std::optional<int64_t>{written},
	      "clipless-published: a base written to a clipless set is published");

	// A sound drum's clipless set is walked too: one given to a drum with a row (which the render does not play) for
	// the check, then taken away
	SoundDrum* drum = nullptr;
	for (Output* output = song->live.media.first_output; output != nullptr && drum == nullptr; output = output->next) {
		if (output->type != OutputType::KIT) {
			continue;
		}
		for (Drum* candidate : static_cast<Kit*>(output)->drums()) {
			if (candidate->type == DrumType::SOUND
			    && static_cast<SoundDrum*>(candidate)->clipless_params() == nullptr) {
				drum = static_cast<SoundDrum*>(candidate);
				break;
			}
		}
	}
	if (drum == nullptr) {
		return;
	}
	ParamManagerForTimeline& slot = drum->clipless_slot();
	if (slot.setupWithPatching() != Error::NONE) {
		return;
	}
	Sound::initParams(&slot);
	modulation::publishDirtyLanes(true);
	int32_t drumUnpublished = 0;
	for (ParamCollectionSummary& summary : slot.summaries) {
		if (summary.paramCollection == nullptr) {
			break;
		}
		drumUnpublished += (summary.paramCollection->published() == nullptr) ? 1 : 0;
	}
	check(drumUnpublished == 0, "clipless-published: a sound drum's clipless set is published");
	ParamCollection* drumCollection = slot.summaries[0].paramCollection;
	int32_t drumKey = -1;
	drumCollection->forEachBase([&](int32_t k, int64_t, int32_t) { drumKey = (drumKey < 0) ? k : drumKey; });
	if (deluge::project::DocAutoParam* drumLane =
	        drumKey >= 0 ? drumCollection->findDocParamForKey(drumKey) : nullptr) {
		const int32_t drumWritten = base_value(0, *drumLane) + 45678;
		{
			const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
			set_base(*drumLane, 0, drumWritten);
		}
		modulation::markLanesChanged(*drumCollection);
		modulation::publishDirtyLanes(true);
		check(drumCollection->published() != nullptr
		          && drumCollection->published()->clip_offset(drumKey) == std::optional<int64_t>{drumWritten},
		      "clipless-published: a base written to a drum's clipless set is published");
	}
	slot.destructAndForgetParamCollections();
	check(modulation::checkPublished(*song) == 0, "clipless-published: nothing stale once the drum's set is gone");
}

// The MPE value a played note sends, written through its Edit with the clock stopped: the lane takes it, and one undo
// gives back what it was (the engine's own unautomated-change record).
void recordExpressionTarget(Song* song) {
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips); c++) {
		Clip* clip = song->live.clips.session_clips[c];
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr || clip->output->type != OutputType::SYNTH
		    || !clip->paramManager.ensureExpressionParamSetExists()) {
			continue;
		}
		alignas(ModelStackWithAutoParam) char m[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* owner = setupModelStackWithThreeMainThingsIncludingNoteRow(
		    m, song, clip, 0, nullptr, deluge::model::owner_of(*clip->output), &clip->paramManager);
		ParamCollectionSummary* summary = owner->paramManager->getExpressionParamSetSummary();
		ModelStackWithAutoParam* lane = summary->paramCollection->getAutoParamFromId(
		    owner->addParamCollectionAndId(summary->paramCollection, summary, 1), false);
		const std::optional<deluge::project::ParamAddress> address =
		    lane != nullptr ? deluge::edits::addressFor(*lane) : std::nullopt;
		if (!address) {
			continue;
		}
		std::fprintf(io.out, "# target record-expression\n");
		const int32_t before = deluge::players::shownValue(*lane);
		actionLogger.firstAction[BEFORE] = nullptr;
		actionLogger.firstAction[AFTER] = nullptr;
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::RecordExpressionValue edit{*address, before + 1234567, 0, false,
		                                          deluge::project::WhileRecording::Record};
		check(apply_checked(ctx, edit) == Error::NONE, "record-expression: applies");
		checkLanesPublished(__LINE__);
		check(deluge::players::shownValue(*lane) == before + 1234567, "record-expression: the lane takes the value");
		revert_checked(BEFORE, false, false);
		checkLanesPublished(__LINE__);
		check(deluge::players::shownValue(*lane) == before, "record-expression: undo gives the value back");
		return;
	}
	std::fprintf(io.out, "# no-synth-clip-for-expression\n");
}

// A param write's undo record outlives its owner's deletion and restore: an arrangement-only synth clip's lane is
// turned, its clip instance (and with it the clip) deleted; undoing both brings the clip back by its id and the lane
// back to its value; redoing both deletes it again.
void undoAcrossClipDeleteTarget(Song* song) {
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH) {
			continue;
		}
		for (int32_t i = 0; i < arranged(*output).size(); i++) {
			const std::optional<deluge::model::InstanceView> inst = arranged(*output)[i];
			if (inst->clip == nullptr || !inst->clip->isArrangementOnlyClip()) {
				continue;
			}
			auto* clip = static_cast<InstrumentClip*>(inst->clip);
			const uint32_t clipId = clip->id();
			alignas(ModelStackWithAutoParam) char m[MODEL_STACK_MAX_SIZE];
			ModelStackWithAutoParam* lane =
			    setupModelStackWithThreeMainThingsIncludingNoteRow(
			        m, song, clip, 0, nullptr, deluge::model::owner_of(*output), &clip->paramManager)
			        ->getUnpatchedAutoParamFromId(params::UNPATCHED_PORTAMENTO);
			const std::optional<deluge::project::ParamAddress> address =
			    lane != nullptr ? deluge::edits::addressFor(*lane) : std::nullopt;
			if (!address) {
				continue;
			}
			std::fprintf(io.out, "# target undo-across-clip-delete\n");
			auto valueNow = [&]() -> std::optional<int32_t> {
				alignas(ModelStackWithAutoParam) char e[MODEL_STACK_MAX_SIZE];
				ModelStackWithAutoParam* found = deluge::test::param_stack_exact(*song, *address, e);
				return found != nullptr ? std::optional{deluge::players::shownValue(*found)} : std::nullopt;
			};
			const int32_t before = deluge::players::shownValue(*lane);
			actionLogger.firstAction[BEFORE] = nullptr;
			actionLogger.firstAction[AFTER] = nullptr;
			deluge::edits::Context ctx{*currentSong, currentSong->project};
			deluge::edits::SetParamValue turn{*address, before + 12345678, deluge::project::WhileRecording::Record};
			check(apply_checked(ctx, turn) == Error::NONE, "undo-across-delete: the turn applies");
			checkLanesPublished(__LINE__);
			if (actionLogger.firstAction[BEFORE] != nullptr) {
				actionLogger.firstAction[BEFORE]->openForAdditions = false;
			}
			// The arranger's delete of a clip instance, through its host: the instance, then its clip, in a step of its
			// own
			check(deluge::ports::arrangement_edits()
			          .remove_instance(deluge::project::TrackId{output->id().value_or(0)}, inst->id)
			          .has_value(),
			      "undo-across-delete: the delete removes the instance");
			Action* const action = actionLogger.firstAction[BEFORE];
			check(action != nullptr && action->type == ActionType::CLIP_INSTANCE_EDIT,
			      "undo-across-delete: the delete opens an Action");
			if (action == nullptr) {
				return;
			}
			action->openForAdditions = false;
			check(song->clipForId(clipId) == nullptr, "undo-across-delete: the clip is gone");
			revert_checked(BEFORE, false, false);
			checkLanesPublished(__LINE__);
			revert_checked(BEFORE, false, false);
			checkLanesPublished(__LINE__);
			check(song->clipForId(clipId) != nullptr, "undo-across-delete: undo brings the clip back by its id");
			check(valueNow() == before, "undo-across-delete: undo brings the lane back");
			revert_checked(AFTER, false, false);
			checkLanesPublished(__LINE__);
			revert_checked(AFTER, false, false);
			checkLanesPublished(__LINE__);
			check(song->clipForId(clipId) == nullptr, "undo-across-delete: redo deletes the clip again");
			return;
		}
	}
	std::fprintf(io.out, "# no-arrangement-only-synth-clip\n");
}

// The owners no corpus song holds lanes for: a MIDI or gate drum's row and a CV clip, each given an expression set
// here, then swept as exactAddressTarget sweeps the rest.
void newShapesTarget(Song* song) {
	exactByShape.clear();
	exactTouchDoc = true;
#if ALPHA_OR_BETA_VERSION
	const uint32_t fallbackBefore = deluge::edits::docFallbackHits;
#endif
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips); c++) {
		Clip* clip = song->live.clips.session_clips[c];
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr || clip->output->type != OutputType::KIT) {
			continue;
		}
		auto* ic = static_cast<InstrumentClip*>(clip);
		for (int32_t i = 0; i < std::ssize(ic->noteRows); i++) {
			NoteRow& row = ic->noteRows[i];
			if (row.drum == nullptr || row.drum->type == DrumType::SOUND
			    || !row.params().ensureExpressionParamSetExists(true)) {
				continue;
			}
			alignas(ModelStackWithAutoParam) char m[MODEL_STACK_MAX_SIZE];
			sweepCollections(song,
			                 setupModelStackWithThreeMainThingsIncludingNoteRow(
			                     m, song, clip, i, &row, deluge::model::owner_of(*row.drum), &row.params()),
			                 "non-sound row");
		}
	}
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::SYNTH || output->getActiveClip() == nullptr) {
			continue;
		}
		auto* cv = static_cast<Instrument*>(output);
		Instrument* made = song->changeOutputType(cv, OutputType::CV, deluge::edits::kTrackStep);
		if (made == nullptr) {
			std::fprintf(io.out, "# no-cv-instrument\n");
			break;
		}
		for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips); c++) {
			Clip* clip = song->live.clips.session_clips[c];
			if (clip->output != made || !clip->paramManager.ensureExpressionParamSetExists()) {
				continue;
			}
			alignas(ModelStackWithAutoParam) char m[MODEL_STACK_MAX_SIZE];
			sweepCollections(song,
			                 setupModelStackWithThreeMainThingsIncludingNoteRow(
			                     m, song, clip, 0, nullptr, deluge::model::owner_of(*made), &clip->paramManager),
			                 "cv clip");
		}
		break;
	}
	for (const auto& [shape, n] : exactByShape) {
		std::fprintf(io.out, "# new-shape %s %d\n", shape.c_str(), n);
	}
#if ALPHA_OR_BETA_VERSION
	check(deluge::edits::docFallbackHits == fallbackBefore, "new shapes: every lane resolves through the project tree");
#endif
	exactTouchDoc = false;

	// A melodic note row's lanes are held by its own expression set, not the project tree.
	// A synth clip's note rows (per-note MPE): swept, and one lane written and undone through its Edit.
	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips); c++) {
		Clip* clip = song->live.clips.session_clips[c];
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr || clip->output->type != OutputType::SYNTH) {
			continue;
		}
		auto* ic = static_cast<InstrumentClip*>(clip);
		for (int32_t i = 0; i < std::ssize(ic->noteRows); i++) {
			NoteRow& row = ic->noteRows[i];
			if (!row.params().ensureExpressionParamSetExists()) {
				continue;
			}
			alignas(ModelStackWithAutoParam) char m[MODEL_STACK_MAX_SIZE];
			ModelStackWithThreeMainThings* owner = setupModelStackWithThreeMainThingsIncludingNoteRow(
			    m, song, clip, ic->getNoteRowId(&row, i), &row, deluge::model::owner_of(*clip->output), &row.params());
			sweepCollections(song, owner, "melodic row");
			if (exactByShape["melodic row written"] > 0) {
				continue;
			}
			ParamCollectionSummary* summary = owner->paramManager->getExpressionParamSetSummary();
			ModelStackWithAutoParam* lane = summary->paramCollection->getAutoParamFromId(
			    owner->addParamCollectionAndId(summary->paramCollection, summary, 1), false);
			const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*lane);
			check(address.has_value(), "melodic row: the lane has an address");
			if (!address) {
				continue;
			}
			const int32_t before = deluge::players::shownValue(*lane);
			actionLogger.firstAction[BEFORE] = nullptr;
			actionLogger.firstAction[AFTER] = nullptr;
			deluge::edits::Context ctx{*currentSong, currentSong->project};
			deluge::edits::SetParamValue edit{*address,
			                                  before + 7654321,
			                                  deluge::project::WhileRecording::Record,
			                                  0,
			                                  0,
			                                  deluge::edits::SetParamValue::Resolve::EXACT};
			check(apply_checked(ctx, edit) == Error::NONE, "melodic row: the write applies");
			checkLanesPublished(__LINE__);
			check(deluge::players::shownValue(*lane) == before + 7654321, "melodic row: the lane takes the value");
			revert_checked(BEFORE, false, false);
			checkLanesPublished(__LINE__);
			check(deluge::players::shownValue(*lane) == before, "melodic row: undo gives the value back");
			exactByShape["melodic row written"]++;
		}
		break;
	}
	std::fprintf(io.out, "# melodic-rows %d written %d\n", exactByShape["melodic row"],
	             exactByShape["melodic row written"]);
}

/// Give @p output the clipless set @p manager (its values copied), as a load of a clipless track does.
void seed_clipless_set(Song& song, Output& output, ParamManagerForTimeline& manager) {
	ParamManagerForTimeline copy;
	if (copy.cloneParamCollectionsFrom(&manager, false) == Error::NONE) {
		deluge::bridge::hold_params(&output, nullptr, &copy, true);
	}
}

// ---- P5-4a1: a clip's values across the gestures that park and take back its param manager --------------------

/// One param manager's values as the model stores them: every lane's base and nodes, each cable's source, target and
/// polarity, and a MIDI clip's CCs.
struct ManagerPicture {
	deluge::project::DocParamManager lanes;
	std::vector<deluge::instruments::classic::patch::CableRecord> cables;
	std::vector<deluge::project::DocMidiParam> ccs;
};

bool same_lane(const deluge::project::DocAutoParam& a, const deluge::project::DocAutoParam& b) {
	return base_value(0, a) == base_value(0, b) && std::ranges::equal(a.nodes(), b.nodes());
}

bool same_set(const std::optional<deluge::project::DocParamSet>& a,
              const std::optional<deluge::project::DocParamSet>& b) {
	if (a.has_value() != b.has_value()) {
		return false;
	}
	if (!a) {
		return true;
	}
	return a->first == b->first && std::ranges::equal(a->params, b->params, same_lane);
}

bool same_picture(const ManagerPicture& a, const ManagerPicture& b) {
	for (std::size_t i = 0; i < deluge::project::kEngineParamBlocks; i++) {
		if (!same_set(a.lanes.engine_params[i], b.lanes.engine_params[i])) {
			return false;
		}
	}
	return same_set(a.lanes.expression, b.lanes.expression) && same_set(a.lanes.arp, b.lanes.arp)
	       && std::ranges::equal(
	           a.lanes.cable_depths, b.lanes.cable_depths,
	           [](const auto& x, const auto& y) { return x.depth == y.depth && same_lane(x.amount, y.amount); })
	       && a.cables == b.cables && std::ranges::equal(a.ccs, b.ccs, [](const auto& x, const auto& y) {
		          return x.cc == y.cc && same_lane(x.param, y.param);
	          });
}

/// Print where two pictures first differ (diagnostic).
void explain_difference(const ManagerPicture& a, const ManagerPicture& b, const char* where) {
	for (std::size_t i = 0; i < deluge::project::kEngineParamBlocks; i++) {
		const auto& x = a.lanes.engine_params[i];
		const auto& y = b.lanes.engine_params[i];
		if (!same_set(x, y)) {
			std::fprintf(io.err, "  DIFF %s block %zu: has %d/%d size %zu/%zu\n", where, i, x.has_value(),
			             y.has_value(), x ? x->params.size() : 0, y ? y->params.size() : 0);
			if (x && y) {
				for (std::size_t p = 0; p < std::min(x->params.size(), y->params.size()); p++) {
					if (!same_lane(x->params[p], y->params[p])) {
						std::fprintf(io.err, "    param %zu: base %d/%d nodes %zu/%zu\n", p,
						             base_value(0, x->params[p]), base_value(0, y->params[p]),
						             x->params[p].nodes().size(), y->params[p].nodes().size());
					}
				}
			}
		}
	}
	if (!same_set(a.lanes.expression, b.lanes.expression)) {
		std::fprintf(io.err, "  DIFF %s expression has %d/%d\n", where, a.lanes.expression.has_value(),
		             b.lanes.expression.has_value());
	}
	if (!same_set(a.lanes.arp, b.lanes.arp)) {
		std::fprintf(io.err, "  DIFF %s arp has %d/%d\n", where, a.lanes.arp.has_value(), b.lanes.arp.has_value());
	}
	if (a.lanes.cable_depths.size() != b.lanes.cable_depths.size()) {
		std::fprintf(io.err, "  DIFF %s cable depths %zu/%zu\n", where, a.lanes.cable_depths.size(),
		             b.lanes.cable_depths.size());
	}
	if (a.cables != b.cables) {
		std::fprintf(io.err, "  DIFF %s cables %zu/%zu\n", where, a.cables.size(), b.cables.size());
	}
	for (std::size_t i = 0; i < std::min(a.lanes.cable_depths.size(), b.lanes.cable_depths.size()); i++) {
		if (a.lanes.cable_depths[i].depth != b.lanes.cable_depths[i].depth
		    || !same_lane(a.lanes.cable_depths[i].amount, b.lanes.cable_depths[i].amount)) {
			std::fprintf(io.err, "  DIFF %s depth %zu id %u/%u\n", where, i, a.lanes.cable_depths[i].depth.value,
			             b.lanes.cable_depths[i].depth.value);
		}
	}
	for (std::size_t i = 0; i < std::min(a.ccs.size(), b.ccs.size()); i++) {
		if (a.ccs[i].cc != b.ccs[i].cc || !same_lane(a.ccs[i].param, b.ccs[i].param)) {
			std::fprintf(io.err, "  DIFF %s cc %zu (%u/%u) base %d/%d nodes %zu/%zu\n", where, i, a.ccs[i].cc,
			             b.ccs[i].cc, base_value(0, a.ccs[i].param), base_value(0, b.ccs[i].param),
			             a.ccs[i].param.nodes().size(), b.ccs[i].param.nodes().size());
		}
	}
	if (a.ccs.size() != b.ccs.size()) {
		std::fprintf(io.err, "  DIFF %s ccs %zu/%zu\n", where, a.ccs.size(), b.ccs.size());
	}
}

ManagerPicture picture_of(ParamManager& manager, bool midi) {
	ManagerPicture picture;
	if (midi) {
		if (manager.summaries[0].paramCollection != nullptr) {
			picture.ccs = deluge::bridge::toDocMidiParams(*manager.getMIDIParamCollection());
		}
		return picture;
	}
	picture.lanes = deluge::bridge::toDocParamManagerFromStore(manager);
	if (ParamCollection* c = manager.summaries[2].paramCollection;
	    c != nullptr && c->getParamKind() == deluge::modulation::params::Kind::PatchCable) {
		const auto records = static_cast<PatchCableSet*>(c)->records().records();
		picture.cables.assign(records.begin(), records.end());
	}
	return picture;
}

/// A clip's values: its own manager's, and each kit row's by its drum's id.
struct ClipPicture {
	ManagerPicture clip;
	std::vector<std::pair<uint32_t, ManagerPicture>> rows;
	bool operator==(const ClipPicture& other) const {
		return same_picture(clip, other.clip) && std::ranges::equal(rows, other.rows, [](const auto& x, const auto& y) {
			       return x.first == y.first && same_picture(x.second, y.second);
		       });
	}
};

ClipPicture picture_of(Clip& clip) {
	const bool midi = clip.output != nullptr && clip.output->type == OutputType::MIDI_OUT;
	ClipPicture picture{.clip = picture_of(clip.paramManager, midi), .rows = {}};
	if (clip.type == ClipType::INSTRUMENT && clip.output != nullptr && clip.output->type == OutputType::KIT) {
		for (NoteRow& row : static_cast<InstrumentClip&>(clip).noteRows) {
			if (row.drum != nullptr && row.drum->type == DrumType::SOUND
			    && row.params().containsAnyMainParamCollections()) {
				picture.rows.emplace_back(row.drum->id().value_or(0), picture_of(row.params(), false));
			}
		}
	}
	return picture;
}

/// A session clip on a track of @p type that the session may delete (not the final clip, not the sync-scaling clip).
Clip* deletable_session_clip(Song* song, OutputType type, bool with_cables = false) {
	ClipArray& session = song->live.clips.session_clips;
	if (std::ssize(session) < 2) {
		return nullptr;
	}
	for (Clip* clip : session) {
		if (clip->output == nullptr || clip->output->type != type || !clip->output->id() || clip->isPendingOverdub
		    || clip == song->getSyncScalingClip()
		    || clip->getCurrentlyRecordingLinearly()
		    // a track's last clip is a track-crossing delete (not undoable until P5-5), and a clip arrangement
		    // instances play moves to the arrangement-only list instead of leaving its track
		    || song->getClipWithOutput(clip->output, false, clip) == nullptr
		    || clip->output->clipHasInstance(*song, clip)) {
			continue;
		}
		if (with_cables) {
			ParamCollection* c = clip->paramManager.summaries[2].paramCollection;
			if (c == nullptr || c->getParamKind() != deluge::modulation::params::Kind::PatchCable
			    || static_cast<PatchCableSet*>(c)->records().empty()) {
				continue;
			}
		}
		return clip;
	}
	return nullptr;
}

/// An instrument of @p type in the song other than @p not.
Instrument* other_instrument(Song* song, OutputType type, const Output* not_this) {
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output != not_this && output->type == type && output->id()) {
			return static_cast<Instrument*>(output);
		}
	}
	return nullptr;
}

Error change_instrument(Song* song, InstrumentClip& clip, Instrument& to) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithSong(memory, song)->addTimelineCounter(&clip);
	return clip.changeInstrument(stack, &to, nullptr, InstrumentRemoval::NONE);
}

/// A synth clip moved to another synth and back gets its first values back, the first instrument having kept them for
/// it; a kit clip likewise between two kits.
void instrumentRoundTripTarget(Song* song) {
	// A kit clip's round trip is lossy on main (its rows are re-mapped to the other kit's drums and not back), so only
	// a synth's is pinned.
	for (const OutputType type : {OutputType::SYNTH}) {
		const char* const kind = "synth";
		Clip* found = deletable_session_clip(song, type);
		Instrument* other = found != nullptr ? other_instrument(song, type, found->output) : nullptr;
		if (found == nullptr || other == nullptr || found->type != ClipType::INSTRUMENT) {
			std::fprintf(io.out, "# no-%s-pair-for-instrument-round-trip\n", kind);
			continue;
		}
		std::fprintf(io.out, "# target instrument-round-trip %s\n", kind);
		auto& clip = static_cast<InstrumentClip&>(*found);
		auto* first = static_cast<Instrument*>(clip.output);
		actionLogger.deleteAllLogs();
		const ClipPicture before = picture_of(clip);
		check(change_instrument(song, clip, *other) == Error::NONE,
		      "round-trip: the clip moves to the other instrument");
		check(clip.output == other, "round-trip: on the other instrument");
		check(change_instrument(song, clip, *first) == Error::NONE, "round-trip: the clip moves back");
		check(clip.output == first, "round-trip: back on the first instrument");
		const ClipPicture after = picture_of(clip);
		check(after == before, "round-trip: the first instrument's values for the clip are back");
		if (!(after == before)) {
			explain_difference(before.clip, after.clip, "round-trip clip");
			std::fprintf(io.err, "  rows %zu/%zu\n", before.rows.size(), after.rows.size());
			for (std::size_t r = 0; r < std::min(before.rows.size(), after.rows.size()); r++) {
				std::fprintf(io.err, "  row drum %u/%u\n", before.rows[r].first, after.rows[r].first);
				explain_difference(before.rows[r].second, after.rows[r].second, "round-trip row");
			}
		}
		check_topology("instrument round trip");
		actionLogger.deleteAllLogs();
	}
}

/// A synth clip moved to another synth: the index lets go of what it held, the clip's lane answers by the new owner's
/// address (from its player where one plays it) and by the old owner's address no longer. Moved back, the old address
/// answers again.
void instrumentChangeIndexesTarget(Song* song) {
	namespace players = deluge::players;
	Clip* found = deletable_session_clip(song, OutputType::SYNTH);
	Instrument* other = found != nullptr ? other_instrument(song, OutputType::SYNTH, found->output) : nullptr;
	if (found == nullptr || other == nullptr || found->type != ClipType::INSTRUMENT || !found->output->id()) {
		return;
	}
	std::fprintf(io.out, "# target instrument-change-indexes\n");
	auto& clip = static_cast<InstrumentClip&>(*found);
	int32_t heldChecks = 0;
	auto* first = static_cast<Instrument*>(clip.output);
	const int32_t volume = deluge::bridge::patchedIndex(deluge::instruments::classic::params::kVolume);
	const auto at = [&](const Output& owner) {
		return deluge::project::ParamAddress{deluge::project::OwnerId::instrument(*owner.id()),
		                                     deluge::project::ParamSpace::ENGINE,
		                                     deluge::plugin::ParamId{static_cast<uint32_t>(volume)}, clip.id()};
	};
	const deluge::project::ParamAddress before = at(*first);
	const deluge::project::ParamAddress after = at(*other);
	check(players::AddressIndex::instance().find(*song, before) == clip.paramManager.getPatchedParamSet(),
	      "instrument-change: the old owner's address finds the clip's lane");
	actionLogger.deleteAllLogs();
	if (change_instrument(song, clip, *other) != Error::NONE) {
		return;
	}
	{
		AudioExcludedSection section;
		players::playBlock(*song);
	}
	check(players::AddressIndex::instance().find(*song, after) == clip.paramManager.getPatchedParamSet(),
	      "instrument-change: the new owner's address finds the clip's lane");
	check(players::AddressIndex::instance().find(*song, before) == nullptr,
	      "instrument-change: the old owner's address finds none");
	check(players::playingValue(*song, before) == std::nullopt, "instrument-change: the old address plays nothing");
	// The old owner's held set, by its clipless address: found through the index, and read unplayed where its player
	// no longer plays it
	if (ParamManager* held = deluge::bridge::held_params(*first, nullptr);
	    held != nullptr && held->getPatchedParamSet() != nullptr) {
		deluge::project::ParamAddress clipless = before;
		clipless.clip_id = std::nullopt;
		ParamCollection* heldSet = held->getPatchedParamSet();
		check(players::AddressIndex::instance().find(*song, clipless) == heldSet,
		      "instrument-change: the old owner's clipless address finds its held set");
		if (!static_cast<SoundInstrument*>(first)->player().plays(*held)) {
			check(players::playingValue(*song, clipless) == std::nullopt,
			      "instrument-change: the old owner's held set plays nothing");
			check(players::shownValue(*song, clipless) == players::shownValue(*heldSet, volume),
			      "instrument-change: the old owner's held set shows its model");
		}
		heldChecks++;
	}
	check(players::shownValue(*song, after) == players::shownValue(*clip.paramManager.getPatchedParamSet(), volume),
	      "instrument-change: the new address shows the clip's lane");
	if (static_cast<SoundInstrument*>(other)->player().plays(clip.paramManager)) {
		check(players::playingValue(*song, after)
		          == players::playingValue(*clip.paramManager.getPatchedParamSet(), volume),
		      "instrument-change: the new address answers from the new owner's player");
	}
	std::fprintf(io.out, "# instrument-change held=%d\n", heldChecks);
	check(change_instrument(song, clip, *first) == Error::NONE, "instrument-change: the clip moves back");
	check(players::AddressIndex::instance().find(*song, before) == clip.paramManager.getPatchedParamSet(),
	      "instrument-change: moved back, the old owner's address finds the clip's lane again");
	check_topology("instrument change indexes");
	actionLogger.deleteAllLogs();
}

/// A MIDI clip moved to a synth, shortened there and moved back gets its CCs back, trimmed to its new length.
void midiParkTarget(Song* song) {
	Clip* found = nullptr;
	for (Clip* clip : song->live.clips.session_clips) {
		if (clip->output == nullptr || clip->output->type != OutputType::MIDI_OUT || clip->type != ClipType::INSTRUMENT
		    || clip->paramManager.summaries[0].paramCollection == nullptr || clip->loopLength() < 2) {
			continue;
		}
		const ManagerPicture ccs = picture_of(clip->paramManager, true);
		if (std::ranges::any_of(ccs.ccs, [](const auto& cc) { return !cc.param.nodes().empty(); })) {
			found = clip;
			break;
		}
	}
	Instrument* synth = found != nullptr ? other_instrument(song, OutputType::SYNTH, nullptr) : nullptr;
	if (found == nullptr || synth == nullptr) {
		std::fprintf(io.out, "# no-automated-midi-clip-for-midi-park\n");
		return;
	}
	std::fprintf(io.out, "# target midi-park\n");
	auto& clip = static_cast<InstrumentClip&>(*found);
	auto* midi = static_cast<Instrument*>(clip.output);
	actionLogger.deleteAllLogs();
	const ManagerPicture before = picture_of(clip.paramManager, true);
	const int32_t length = clip.loopLength();
	const int32_t shorter = length / 2;
	check(change_instrument(song, clip, *synth) == Error::NONE, "midi-park: the clip moves to a synth");
	clip.setLoopLength(shorter);
	check(change_instrument(song, clip, *midi) == Error::NONE, "midi-park: the clip moves back");
	check(clip.output == midi, "midi-park: back on the MIDI instrument");
	const ManagerPicture after = picture_of(clip.paramManager, true);
	check(after.ccs.size() == before.ccs.size(), "midi-park: every CC is back");
	for (std::size_t i = 0; i < std::min(after.ccs.size(), before.ccs.size()); i++) {
		check(after.ccs[i].cc == before.ccs[i].cc, "midi-park: the CCs in order");
		check(base_value(0, after.ccs[i].param) == base_value(0, before.ccs[i].param), "midi-park: a CC's base kept");
		check(std::ranges::all_of(after.ccs[i].param.nodes(), [&](const auto& node) { return node.pos < shorter; }),
		      "midi-park: a CC's nodes trimmed to the clip's new length");
	}
	clip.setLoopLength(length);
	check_topology("midi park");
	actionLogger.deleteAllLogs();
}

/// The values of @p output's clipless set (the set its track plays with no clip), or nullopt when it has none.
std::optional<ManagerPicture> clipless_picture(Song& song, Output& output) {
	ParamManager* set = deluge::bridge::held_params_exact(&output, nullptr);
	return set != nullptr ? std::optional{picture_of(*set, false)} : std::nullopt;
}

/// A clip deleted and let go while its track keeps another clip: its values replace the track's clipless set (the
/// clip's replaces the null).
void clipDestroyedTarget(Song* song) {
	Clip* found = deletable_session_clip(song, OutputType::SYNTH);
	if (found == nullptr) {
		std::fprintf(io.out, "# no-synth-clip-for-clip-destroyed\n");
		return;
	}
	std::fprintf(io.out, "# target clip-destroyed\n");
	Output* output = found->output;
	const uint32_t id = found->id();
	actionLogger.deleteAllLogs();
	ManagerPicture clip_values = picture_of(found->paramManager, false);
	clip_values.lanes.expression.reset(); // MPE expression stays with the clip: the track's set never takes it
	// The track's clipless set before: the clip's values with one base moved, so the two can be told apart.
	ParamManagerForTimeline clipless;
	check(clipless.cloneParamCollectionsFrom(&found->paramManager, false) == Error::NONE, "clip-destroyed: a set");
	if (deluge::project::DocAutoParam* lane = clipless.summaries[0].paramCollection->docParamForId(0)) {
		deluge::project::set_base(*lane, 0, base_value(0, *lane) ^ 0x00100000);
	}
	check(!same_picture(picture_of(clipless, false), clip_values), "clip-destroyed: the old clipless set differs");
	seed_clipless_set(*song, *output, clipless);
	check(deluge::model::session_model::remove_clip(*found, true).has_value(), "clip-destroyed: the clip goes");
	check(song->live.unlisted_clips.holds(deluge::project::ClipId{id}), "clip-destroyed: the clip waits for its undo");
	actionLogger.deleteAllLogs(); // its undo dropped: the clip is let go
	check(!song->live.unlisted_clips.holds(deluge::project::ClipId{id}), "clip-destroyed: the clip is let go");
	const std::optional<ManagerPicture> now = clipless_picture(*song, *output);
	check(now.has_value() && same_picture(*now, clip_values),
	      "clip-destroyed: the clip's values replaced the track's clipless set");
	if (now && !same_picture(*now, clip_values)) {
		explain_difference(clip_values, *now, "clip-destroyed");
		std::fprintf(io.err, "  old-set %d\n", same_picture(*now, picture_of(clipless, false)));
	}
}

/// Cables come back with their polarity: a kit row's through its removal and undo, a synth clip's through its delete
/// and undo.
void cableUndoTarget(Song* song) {
	if (Clip* synth = deletable_session_clip(song, OutputType::SYNTH, true); synth != nullptr) {
		std::fprintf(io.out, "# target cable-undo synth\n");
		actionLogger.deleteAllLogs();
		const ClipPicture before = picture_of(*synth);
		const uint32_t id = synth->id();
		check(deluge::model::session_model::remove_clip(*synth, true).has_value(), "cable-undo: the synth clip goes");
		revert_checked(BEFORE, false, false);
		Clip* back = song->clipForId(id);
		check(back != nullptr && picture_of(*back) == before, "cable-undo: the synth clip's cables are back");
		actionLogger.deleteAllLogs();
	}
	else {
		std::fprintf(io.out, "# no-synth-clip-with-cables-for-cable-undo\n");
	}
	for (Clip* clip : song->live.clips.session_clips) {
		if (clip->output == nullptr || clip->output->type != OutputType::KIT || clip->type != ClipType::INSTRUMENT) {
			continue;
		}
		auto& kit_clip = static_cast<InstrumentClip&>(*clip);
		for (NoteRow& row : kit_clip.noteRows) {
			if (row.drum == nullptr || row.drum->type != DrumType::SOUND || !row.row_id()
			    || !row.params().containsAnyMainParamCollections()
			    || row.params().getPatchCableSet()->records().empty()) {
				continue;
			}
			std::fprintf(io.out, "# target cable-undo kit-row\n");
			const uint32_t drum_id = row.drum->id().value_or(0);
			const ClipPicture before = picture_of(kit_clip);
			actionLogger.deleteAllLogs();
			song->setCurrentClip(&kit_clip);
			deluge::edits::Context ctx{*currentSong, currentSong->project};
			deluge::edits::RemoveNoteRow remove{deluge::project::ClipId{kit_clip.id()}, *row.row_id()};
			check(deluge::edits::apply(
			          ctx, remove,
			          deluge::edits::StepOpening{.type = ActionType::MISC, .addition = ActionAddition::NOT_ALLOWED})
			          == Error::NONE,
			      "cable-undo: the kit row goes");
			revert_checked(BEFORE, false, false);
			const ClipPicture after = picture_of(kit_clip);
			check(after == before, "cable-undo: the kit row's cables are back");
			(void)drum_id;
			actionLogger.deleteAllLogs();
			return;
		}
	}
	std::fprintf(io.out, "# no-kit-row-with-cables-for-cable-undo\n");
}

/// Delete, undo, redo and undo again, for a clip of each kind: its values are back each time.
void undoDetachPerKindTarget(Song* song) {
	for (const OutputType type :
	     {OutputType::SYNTH, OutputType::KIT, OutputType::MIDI_OUT, OutputType::CV, OutputType::AUDIO}) {
		Clip* clip = deletable_session_clip(song, type);
		if (clip == nullptr) {
			std::fprintf(io.out, "# no-clip-for-undo-detach type=%d\n", static_cast<int>(type));
			continue;
		}
		std::fprintf(io.out, "# target undo-detach type=%d\n", static_cast<int>(type));
		const uint32_t id = clip->id();
		actionLogger.deleteAllLogs();
		const ClipPicture before = picture_of(*clip);
		const auto removed = deluge::model::session_model::remove_clip(*clip, true);
		check(removed.has_value(), "undo-detach: the clip goes");
		const auto back = [&](const char* what) {
			Clip* now = song->clipForId(id);
			check(now != nullptr, what);
			if (now == nullptr) {
				return;
			}
			const ClipPicture picture = picture_of(*now);
			check(picture == before, what);
			if (!(picture == before)) {
				std::fprintf(io.err, "  same object %d\n", now == clip);
				explain_difference(before.clip, picture.clip, "undo-detach clip");
			}
		};
		revert_checked(BEFORE, false, false);
		back("undo-detach: undone, the clip's values are back");
		revert_checked(AFTER, false, false);
		revert_checked(BEFORE, false, false);
		back("undo-detach: redone and undone, the clip's values are back");
		actionLogger.deleteAllLogs();
	}
}

/// @return Whether every param @p manager holds plays its lane's base, and its summaries' automated flags are what its
///         lanes say.
bool plays_bases(ParamManager& manager) {
	for (ParamCollectionSummary& summary : manager.summaries) {
		ParamCollection* collection = summary.paramCollection;
		if (collection == nullptr) {
			break;
		}
		const deluge::plugin::ParamKind kind = collection->getParamKind();
		if (kind == deluge::plugin::ParamKind::Midi || kind == deluge::plugin::ParamKind::PatchCable) {
			continue; // their played values are checked through the picture's lanes
		}
		auto& set = *static_cast<ParamSet*>(collection);
		for (int32_t p = 0; p < set.getNumParams(); p++) {
			const deluge::project::DocAutoParam* lane = set.findDocParamForKey(p);
			if (lane == nullptr) {
				continue;
			}
			if (deluge::players::shownValue(set, p) != base_value(set.baselineOf(p), *lane)
			    || set.params[p].isAutomated(*lane)
			           != ((summary.whichParamsAreAutomated[p >> 5] & (uint32_t{1} << (p & 31))) != 0)) {
				return false;
			}
		}
	}
	return true;
}

/// @p manager's picture without its expression set, which stays with a clip and is never built from the model.
ManagerPicture mains_picture(ParamManager& manager, bool midi) {
	ManagerPicture picture = picture_of(manager, midi);
	picture.lanes.expression.reset();
	return picture;
}

/// Every listed clip's manager and drum row's, built afresh from the model at its key, equals the live one: the same
/// lanes, cables and CCs; every param playing its base; bound to the tree. Out of memory, the build fails whole.
void buildFromModelTarget(Song* song) {
	int32_t built = 0;
	const auto compare = [&](const deluge::bridge::ParamOwner& owner, Clip* clip, ParamManager& live, bool midi) {
		const std::optional<deluge::bridge::ParamOwnerKey> key = deluge::bridge::tree_key_for(owner, clip);
		if (!key) {
			return;
		}
		ParamManagerForTimeline fresh;
		check(deluge::bridge::build_from_model(song->project, owner, *key, fresh), "build-from-model: builds");
		const ManagerPicture built_picture = mains_picture(fresh, midi);
		const ManagerPicture live_picture = mains_picture(live, midi);
		check(same_picture(built_picture, live_picture), "build-from-model: the live manager's values");
		if (!same_picture(built_picture, live_picture)) {
			explain_difference(live_picture, built_picture, "build-from-model");
		}
		check(plays_bases(fresh), "build-from-model: every param plays its base");
		check(deluge::bridge::bound_to_tree(fresh), "build-from-model: bound to the tree");
		built++;
	};
	for (Clip* clip : AllClips::everywhere(song)) {
		if (clip->output == nullptr || clip->paramManager.summaries[0].paramCollection == nullptr) {
			continue;
		}
		compare(clip->output, clip, clip->paramManager, clip->output->type == OutputType::MIDI_OUT);
		if (clip->type == ClipType::INSTRUMENT && clip->output->type == OutputType::KIT) {
			for (NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
				if (row.drum != nullptr && row.params().summaries[0].paramCollection != nullptr) {
					compare(row.drum, clip, row.params(), false);
				}
			}
		}
	}
	// The lanes copied to a key no clip holds build the same manager there.
	for (Clip* clip : AllClips::everywhere(song)) {
		if (clip->output == nullptr || clip->output->type != OutputType::SYNTH || !clip->output->id()) {
			continue;
		}
		const deluge::bridge::ParamOwnerKey from{
		    deluge::project::BackedParamKey{deluge::project::OwnerId::instrument(*clip->output->id()), clip->id()}};
		const deluge::project::BackedParamKey spare{deluge::project::OwnerId::instrument(*clip->output->id()),
		                                            0xfffffff0u};
		deluge::bridge::copy_lanes(song->project, from, deluge::bridge::ParamOwnerKey{spare});
		ParamManagerForTimeline copied;
		check(
		    deluge::bridge::build_from_model(song->project, clip->output, deluge::bridge::ParamOwnerKey{spare}, copied),
		    "copy-lanes: builds at the copy");
		check(same_picture(mains_picture(copied, false), mains_picture(clip->paramManager, false)),
		      "copy-lanes: the copy's manager has the source's values");
		copied.destructAndForgetParamCollections();
		song->project.backed_params.remove(spare.owner, spare.clip_id,
		                                   deluge::edits::sink<deluge::project::BackedParamRecords>(song->project));
		std::fprintf(io.out, "# target copy-lanes\n");
		break;
	}
	// Out of memory part way: nothing is left half-built.
	for (Clip* clip : AllClips::everywhere(song)) {
		if (clip->output == nullptr || clip->output->type != OutputType::SYNTH) {
			continue;
		}
		const std::optional<deluge::bridge::ParamOwnerKey> key = deluge::bridge::tree_key_for(clip->output, clip);
		if (!key) {
			continue;
		}
		ParamManagerForTimeline fresh;
		deluge::memory::failNextAllocationOfSize(sizeof(PatchCableSet));
		check(!deluge::bridge::build_from_model(song->project, clip->output, *key, fresh),
		      "build-from-model: out of memory, it fails");
		check(fresh.summaries[0].paramCollection == nullptr, "build-from-model: out of memory, nothing is left");
		(void)deluge::memory::injectedAllocationFailure(sizeof(PatchCableSet)); // disarm, if the failure went unused
		break;
	}
	std::fprintf(io.out, "# target build-from-model n=%d\n", built);
}

/// Fix pass: a parked clip's expression set resolves from a store it owns, so no slot the model drops dangles under it.
void parkedExpressionOwnedTarget(Song* song) {
	Clip* found = deletable_session_clip(song, OutputType::SYNTH);
	if (found == nullptr || !found->paramManager.ensureExpressionParamSetExists()) {
		std::fprintf(io.out, "# no-synth-clip-for-parked-expression\n");
		return;
	}
	std::fprintf(io.out, "# target parked-expression-owned\n");
	auto* clip = static_cast<InstrumentClip*>(found);
	ExpressionParamSet* expression = clip->paramManager.getExpressionParamSet();
	if (const std::optional<deluge::bridge::ParamOwnerKey> key = deluge::bridge::tree_key_for(clip->output, clip)) {
		deluge::bridge::bind_to_tree(song->project, *key, clip->paramManager); // its expression bound into the slot
	}
	const uint32_t id = clip->id();
	actionLogger.deleteAllLogs();
	check(deluge::model::session_model::remove_clip(*clip, true).has_value(), "parked-expression: the clip goes");
	ExpressionParamSet* parked = clip->paramManager.getExpressionParamSet();
	check(parked != nullptr && !parked->domStoreIsExternal(), "parked-expression: the parked clip owns its expression");
	(void)expression;
	revert_checked(BEFORE, false, false);
	check(song->clipForId(id) != nullptr, "parked-expression: undo brings it back");
	actionLogger.deleteAllLogs();
}

/// Fix pass: every clipless set an owner holds reads its lanes from the model at (owner, none).
void cliplessBoundTarget(Song* song) {
	int32_t checked = 0;
	const auto check_one = [&](const deluge::bridge::ParamOwner& owner, ParamManagerForTimeline* clipless) {
		if (clipless == nullptr) {
			return;
		}
		const std::optional<deluge::bridge::ParamOwnerKey> key = deluge::bridge::tree_key_for(owner, nullptr);
		if (!key) {
			return;
		}
		check(deluge::bridge::find_tree_slot(song->project, *key) != nullptr
		          && deluge::bridge::bound_to_tree(*clipless),
		      "clipless-bound: an owner's clipless set reads its (owner, none) lanes");
		checked++;
	};
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		check_one(output, output->clipless_params());
		if (output->type == OutputType::KIT) {
			for (Drum* drum : static_cast<Kit*>(output)->drums()) {
				if (drum->type == DrumType::SOUND) {
					check_one(drum, static_cast<SoundDrum*>(drum)->clipless_params());
				}
			}
		}
	}
	std::fprintf(io.out, "# target clipless-bound n=%d\n", checked);
}

/// Fix pass: dropping every clip-keyed set (before a load) drops the lanes the model parks for clips and the views too.
void dropWithClipsTarget(Song* song) {
	std::fprintf(io.out, "# target drop-with-clips\n");
	actionLogger.deleteAllLogs();
	deluge::bridge::drop_clip_keyed_params(*song);
	int32_t parked = 0;
	int32_t views = 0;
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		deluge::bridge::for_each_parked(*song, output, [&](ParamManagerForTimeline&) { parked++; });
		views += output->clipless_is_view_ ? 1 : 0;
	}
	check(parked == 0, "drop-with-clips: no parked lanes are left");
	check(views == 0, "drop-with-clips: no view of parked lanes is left");
}

// resolverMatchesStackWalk: the resolver walks owner → set holder → collection → lane with no ModelStack, and finds
// what the engine stack walk (this driver's oracle, forEachLaneStack) finds: for every lane the song holds (a synth
// clip's, every kit row's, the song's, a clipless track's, every MIDI CC, cable and expression lane), lane_at's (a
// clipless lane's: lane_exact's, which reads an owner's held params) collection, summary, kind, param id, AutoParam,
// owner and timeline are the stack's, and no resolve builds a stack. A slot of a set the param table gives no address
// (its address does not map back to it) resolves to no lane (P5-4a2c3b1).
void resolverMatchesStackWalkTarget(Song* song) {
	namespace bridge = deluge::bridge;
	std::fprintf(io.out, "# target resolver-matches-stack-walk\n");
	int32_t lanes = 0;
	int32_t unaddressed = 0;
	int32_t unnamed = 0;
	int32_t mismatches = 0;
	int32_t builds = 0;
	forEachLaneStack(song, [&](ModelStackWithAutoParam* stack, LaneCategory category) {
		const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*stack);
		if (!address) {
			unaddressed++;
			return;
		}
		const bridge::LaneTarget oracle = bridge::target_of(*stack, address);
		const uint32_t before = bridge::resolverStackBuilds() + bridge::targetStackBuilds();
		// An owner's held params (an INSTRUMENT or DRUM address with no clip): lane_exact's, as lane_at reads clips
		// only
		using OwnerKind = deluge::project::OwnerId::Kind;
		const bool held = (address->owner.kind == OwnerKind::INSTRUMENT || address->owner.kind == OwnerKind::DRUM)
		                  && !address->clip_id;
		const std::optional<bridge::LaneTarget> found =
		    held ? bridge::lane_exact(*song, *address) : bridge::lane_at(*song, *address);
		builds += static_cast<int32_t>(bridge::resolverStackBuilds() + bridge::targetStackBuilds() - before);
		lanes++;
		// A set's slot the param table names no address for (an unpatched slot past the table's) reads back as no lane
		const bool engine = address->space == deluge::project::ParamSpace::ENGINE
		                    && oracle.kind != deluge::modulation::params::Kind::PatchCable;
		if (engine && bridge::runtimeIndexOf(oracle.kind, address->id) != oracle.param_id) {
			unnamed++;
			if (found.has_value()) {
				mismatches++;
				std::fprintf(io.err, "resolver-matches-stack-walk: an unnamed slot %d resolved\n", oracle.param_id);
			}
			return;
		}
		const bool same = found.has_value() && found->collection == oracle.collection
		                  && found->summary == oracle.summary && found->kind == oracle.kind
		                  && found->param_id == oracle.param_id && found->auto_param == oracle.auto_param
		                  && found->owner == oracle.owner && found->timeline == oracle.timeline
		                  && found->note_row == oracle.note_row && found->engine_manager == oracle.engine_manager;
		if (!same) {
			mismatches++;
			if (mismatches <= 5) {
				std::fprintf(io.err,
				             "resolver-matches-stack-walk: owner %d/%u clip %d space %d id %u (category %d, kind %d, "
				             "param %d) differs (found=%d)\n",
				             static_cast<int>(address->owner.kind), address->owner.id,
				             address->clip_id ? static_cast<int>(*address->clip_id) : -1,
				             static_cast<int>(address->space), address->id.value, static_cast<int>(category),
				             static_cast<int>(oracle.kind), oracle.param_id, found.has_value() ? 1 : 0);
			}
		}
	});
	std::fprintf(io.out,
	             "LEG-RAN resolver-matches-stack-walk lanes=%d unaddressed=%d unnamed=%d builds=%d mismatches=%d\n",
	             lanes, unaddressed, unnamed, builds, mismatches);
	check(builds == 0, "resolver-matches-stack-walk: no resolve builds a ModelStack");
	check(mismatches == 0, "resolver-matches-stack-walk: the resolver finds the stack walk's lane");
}

// resolverFollowsOwnerMoves: lane_at resolves an address by the owner now at it: a kit row moved to the front (the
// drum's address names the drum's row), a melodic row transposed (the new pitch names the row, the old one no longer)
// and a synth clip moved to another synth (the new owner's address names the clip's lane, the old
// owner's none) (P5-4a2c3b1).
void resolverFollowsOwnerMovesTarget(Song* song) {
	namespace bridge = deluge::bridge;
	using deluge::project::OwnerId;
	using deluge::project::ParamAddress;
	using deluge::project::ParamSpace;
	std::fprintf(io.out, "# target resolver-follows-owner-moves\n");
	int32_t moves = 0;
	const deluge::plugin::ParamId volume{
	    static_cast<uint32_t>(deluge::bridge::patchedIndex(deluge::instruments::classic::params::kVolume))};
	// A kit row moved to the front
	for (Clip* clip : song->live.clips.session_clips) {
		auto* kitClip = static_cast<InstrumentClip*>(clip);
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr || clip->output->type != OutputType::KIT
		    || !clip->output->id() || std::ssize(kitClip->noteRows) < 2) {
			continue;
		}
		auto* kit = static_cast<Kit*>(clip->output);
		const deluge::project::Kit* record = deluge::model::kit_record(*song, *kit);
		if (record == nullptr || record->rows.size() < 2) {
			continue;
		}
		Drum* drum = song->drumForId(std::to_underlying(record->rows.back().id));
		if (drum == nullptr || drum->type != DrumType::SOUND || kitClip->getNoteRowForDrum(drum) == nullptr) {
			continue;
		}
		const ParamAddress address{OwnerId::drum(*drum->id()), ParamSpace::ENGINE, volume, clip->id()};
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::writes::move_kit_row(ctx, *kit, record->rows.back().id, 0);
		NoteRow* row = kitClip->getNoteRowForDrum(drum);
		const std::optional<bridge::LaneTarget> lane = bridge::lane_at(*song, address);
		check(lane.has_value() && lane->note_row == row && row != nullptr
		          && lane->auto_param == &row->params().getPatchedParamSet()->params[volume.value],
		      "resolver-follows-owner-moves: a moved kit row's drum names its row");
		moves++;
		break;
	}
	// A melodic row transposed, by its expression lane
	for (Clip* clip : AllClips::everywhere(song)) {
		auto* melodic = static_cast<InstrumentClip*>(clip);
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr || clip->output->type != OutputType::SYNTH
		    || melodic->noteRows.empty()) {
			continue;
		}
		NoteRow& row = melodic->noteRows[0];
		if (!row.params().ensureExpressionParamSetExists()) {
			continue;
		}
		const int32_t y = row.y();
		const auto at = [&](int32_t note) {
			return ParamAddress{OwnerId::note_row(clip->id(), note), ParamSpace::EXPRESSION,
			                    deluge::plugin::ParamId{0}};
		};
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE]{};
		{
			AudioExcludedSection section;
			melodic->transpose(1, setupModelStackWithTimelineCounter(memory, song, clip));
		}
		const std::optional<bridge::LaneTarget> old = bridge::lane_at(*song, at(y));
		const std::optional<bridge::LaneTarget> moved = bridge::lane_at(*song, at(y + 1));
		check(!old.has_value() || old->note_row != &row,
		      "resolver-follows-owner-moves: a transposed row's old pitch no longer names it");
		check(moved.has_value() && moved->note_row == &row,
		      "resolver-follows-owner-moves: a transposed row's new pitch names it");
		{
			AudioExcludedSection section;
			melodic->transpose(-1, setupModelStackWithTimelineCounter(memory, song, clip));
		}
		moves++;
		break;
	}
	// A synth clip moved to another synth (stopped: this late in the run the transport cannot start; lane_at reads no
	// transport)
	Clip* found = deletable_session_clip(song, OutputType::SYNTH);
	Instrument* other = found != nullptr ? other_instrument(song, OutputType::SYNTH, found->output) : nullptr;
	if (found != nullptr && other != nullptr && found->type == ClipType::INSTRUMENT && found->output->id()) {
		auto& clip = static_cast<InstrumentClip&>(*found);
		auto* first = static_cast<Instrument*>(clip.output);
		const ParamAddress before{OwnerId::instrument(*first->id()), ParamSpace::ENGINE, volume, clip.id()};
		const ParamAddress after{OwnerId::instrument(*other->id()), ParamSpace::ENGINE, volume, clip.id()};
		actionLogger.deleteAllLogs();
		if (change_instrument(song, clip, *other) == Error::NONE) {
			const std::optional<bridge::LaneTarget> moved = bridge::lane_at(*song, after);
			check(moved.has_value()
			          && moved->auto_param == &clip.paramManager.getPatchedParamSet()->params[volume.value],
			      "resolver-follows-owner-moves: a moved clip's new owner names its lane");
			check(!bridge::lane_at(*song, before).has_value(),
			      "resolver-follows-owner-moves: a moved clip's old owner names none");
			check(change_instrument(song, clip, *first) == Error::NONE,
			      "resolver-follows-owner-moves: the clip moves back");
			moves++;
		}
		actionLogger.deleteAllLogs();
	}
	std::fprintf(io.out, "LEG-RAN resolver-follows-owner-moves moves=%d\n", moves);
}

// resolverCreatesCcLane: a write to a CC a MIDI clip has no lane for makes the lane once, with no stack built; a second
// write finds it (P5-4a2c3b1).
void resolverCreatesCcLaneTarget(Song* song) {
	namespace bridge = deluge::bridge;
	for (Clip* clip : song->live.clips.session_clips) {
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr || clip->output->type != OutputType::MIDI_OUT
		    || clip->paramManager.getMIDIParamCollectionSummary()->paramCollection == nullptr) {
			continue;
		}
		auto* ccs =
		    static_cast<MIDIParamCollection*>(clip->paramManager.getMIDIParamCollectionSummary()->paramCollection);
		int32_t cc = 0;
		while (cc < kNumRealCCNumbers && ccs->params.getParamFromCC(cc) != nullptr) {
			cc++;
		}
		if (cc == kNumRealCCNumbers) {
			continue;
		}
		std::fprintf(io.out, "# target resolver-creates-cc-lane\n");
		deluge::project::ParamAddress address{deluge::project::OwnerId::clip(clip->id()),
		                                      deluge::project::ParamSpace::MIDI_CC,
		                                      deluge::plugin::ParamId{static_cast<uint32_t>(cc)}};
		check(!bridge::lane_at(*song, address).has_value(), "resolver-creates-cc-lane: the CC has no lane");
		const std::size_t lanesBefore = ccs->params.size();
		const uint32_t builds = bridge::resolverStackBuilds() + bridge::targetStackBuilds();
		const std::optional<bridge::LaneTarget> made = bridge::lane_for_write(*song, address);
		const std::optional<bridge::LaneTarget> again = bridge::lane_for_write(*song, address);
		const uint32_t built = bridge::resolverStackBuilds() + bridge::targetStackBuilds() - builds;
		std::fprintf(io.out, "LEG-RAN resolver-creates-cc-lane cc=%d built=%u\n", cc, built);
		check(made.has_value() && made->auto_param != nullptr && ccs->params.size() == lanesBefore + 1,
		      "resolver-creates-cc-lane: the write makes the lane");
		check(again.has_value() && again->auto_param == made->auto_param && ccs->params.size() == lanesBefore + 1,
		      "resolver-creates-cc-lane: a second write finds it");
		check(built == 0, "resolver-creates-cc-lane: no stack is built");
		return;
	}
}

// cableDepthCreateAndUndo: a depth written to a cable a synth does not have makes the cable (the lane it lands in is
// the cable's, read through the cable depth's knob mapping) and one undo takes it away; a polarity change recorded
// through the cable's lane (edits::cableEditInStep) undoes to the polarity before (P5-4a2c3b1).
void cableDepthCreateAndUndoTarget(Song* song) {
	namespace bridge = deluge::bridge;
	namespace classic = deluge::instruments::classic;
	const std::optional<deluge::plugin::ParamId> depth =
	    classic::cable_depth_id(classic::PatchSource::LfoGlobal1, classic::params::kArpRate);
	for (Output* output = song->live.media.first_output; output != nullptr && depth; output = output->next) {
		if (output->type != OutputType::SYNTH || !output->id() || output->getActiveClip() == nullptr) {
			continue;
		}
		const deluge::project::ParamAddress cable{.owner = deluge::project::OwnerId::instrument(*output->id()),
		                                          .space = deluge::project::ParamSpace::ENGINE,
		                                          .id = *depth,
		                                          .clip_id = output->getActiveClip()->id()};
		if (bridge::lane_at(*song, cable).has_value()) {
			continue; // the synth has the cable already
		}
		std::fprintf(io.out, "# target cable-depth-create-and-undo\n");
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::SetParamValue turn{cable, 1 << 28, deluge::project::WhileRecording::Record,
		                                  0,     0,       deluge::edits::SetParamValue::Resolve::WRITE};
		check(deluge::edits::apply(ctx, turn) == Error::NONE, "cable-depth-create: the write applies");
		actionLogger.closeAction(actionLogger.getParameterChangeActionType());
		const std::optional<bridge::LaneTarget> made = bridge::lane_at(*song, cable);
		check(made.has_value() && made->kind == deluge::modulation::params::Kind::PatchCable,
		      "cable-depth-create: the cable is made");
		if (!made) {
			return;
		}
		const int32_t value = deluge::players::shownValue(*made);
		// The CableDepth mapping itself is the oracle, and the value is one the table's Standard mapping shows apart
		check(deluge::plugin::to_knob(deluge::plugin::MappingKind::CableDepth, value)
		          != deluge::plugin::to_knob(deluge::plugin::MappingKind::Standard, value),
		      "cable-depth-create: the depth written tells the cable's mapping from the table's");
		check(deluge::modulation::params::knob_pos_for(made->kind, made->param_id, value)
		          == deluge::plugin::to_knob(deluge::plugin::MappingKind::CableDepth, value),
		      "cable-depth-create: its knob reads through the cable depth's mapping");

		// A polarity change recorded through the lane
		auto& cables = *static_cast<PatchCableSet*>(made->collection);
		PatchSource source{};
		deluge::instruments::classic::patch::CableTarget target{};
		PatchCableSet::dissectParamId(made->param_id, &target, &source);
		const std::optional<size_t> index = cables.records().find(source, target);
		if (index) {
			const deluge::instruments::classic::patch::CablePolarity before = cables.records()[*index].polarity;
			const deluge::instruments::classic::patch::CablePolarity flipped =
			    before == deluge::instruments::classic::patch::CablePolarity::Bipolar
			        ? deluge::instruments::classic::patch::CablePolarity::Unipolar
			        : deluge::instruments::classic::patch::CablePolarity::Bipolar;
			const deluge::project::ParamAddress owner = *deluge::edits::ownerAddressFor(*made);
			const std::optional<size_t> listed = deluge::edits::cables::index_in(cables.cableList(), source, target);
			(void)actionLogger.getNewAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE, ActionAddition::NOT_ALLOWED);
			const std::optional<CableEdit> edit =
			    listed ? deluge::edits::cableEditInStep(
			                 *song, owner, std::nullopt,
			                 [&] { return deluge::edits::cables::set_polarity(*song, owner, *listed, flipped); })
				       : std::nullopt;
			actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
			if (edit) {
				deluge::modulation::publishDirtyLanes(true);
				check(cables.records()[*cables.records().find(source, target)].polarity == flipped,
				      "cable-depth-create: the polarity flips");
				revert_checked(BEFORE, false, false);
				check(cables.records()[*cables.records().find(source, target)].polarity == before,
				      "cable-depth-create: undo brings the polarity back, recorded by the lane");
			}
		}
		revert_checked(BEFORE, false, false);
		check(!bridge::lane_at(*song, cable).has_value(), "cable-depth-create: undo takes the cable away");
		std::fprintf(io.out, "LEG-RAN cable-depth-create-and-undo\n");
		actionLogger.deleteAllLogs();
		return;
	}
}

// paramUndoRecordsByLane: a value edit and a region edit undo and redo to the values recorded, and a value set through
// a lane its step's frame holds (edits::LaneCapture) undoes to the value before.
void paramUndoRecordsByLaneTarget(Song* song) {
	namespace bridge = deluge::bridge;
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		Clip* clip = output->getActiveClip();
		if (output->type != OutputType::SYNTH || !output->id() || clip == nullptr || clip->loopLength() < 4) {
			continue;
		}
		const deluge::project::ParamAddress volume{
		    deluge::project::OwnerId::instrument(*output->id()), deluge::project::ParamSpace::ENGINE,
		    deluge::plugin::ParamId{
		        static_cast<uint32_t>(bridge::patchedIndex(deluge::instruments::classic::params::kVolume))},
		    clip->id()};
		const std::optional<bridge::LaneTarget> lane = bridge::lane_at(*song, volume);
		if (!lane || lane->auto_param == nullptr) {
			continue;
		}
		std::fprintf(io.out, "# target param-undo-records-by-lane\n");
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{*song, song->project};
		const auto doc = [&] { return bridge::doc_of(*bridge::lane_at(*song, volume)); };
		const int32_t base = base_value(0, *doc());
		const auto nodes = [&] { return deluge::test::resolved_nodes(*doc()); };
		const std::vector<deluge::project::ParamNode> nodesBefore = nodes();

		// A value edit
		deluge::edits::SetParamValue value{volume, base ^ 0x10000000, deluge::project::WhileRecording::Record};
		check(deluge::edits::apply(ctx, value) == Error::NONE, "param-undo-by-lane: the value edit applies");
		actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
		const int32_t edited = base_value(0, *doc());
		revert_checked(BEFORE, false, false);
		check(base_value(0, *doc()) == base, "param-undo-by-lane: a value edit undoes");
		revert_checked(AFTER, false, false);
		check(base_value(0, *doc()) == edited, "param-undo-by-lane: a value edit redoes");
		revert_checked(BEFORE, false, false);

		// A region edit
		const int32_t quarter = clip->loopLength() / 4;
		deluge::edits::SetParamValue region{volume, base ^ 0x20000000, deluge::project::WhileRecording::Record, quarter,
		                                    quarter};
		check(deluge::edits::apply(ctx, region) == Error::NONE, "param-undo-by-lane: the region edit applies");
		actionLogger.closeAction(actionLogger.firstAction[BEFORE] != nullptr ? actionLogger.firstAction[BEFORE]->type
		                                                                     : ActionType::NOTE_EDIT);
		const std::vector<deluge::project::ParamNode> nodesEdited = nodes();
		revert_checked(BEFORE, false, false);
		check(std::ranges::equal(nodes(), nodesBefore) && base_value(0, *doc()) == base,
		      "param-undo-by-lane: a region edit undoes");
		revert_checked(AFTER, false, false);
		check(std::ranges::equal(nodes(), nodesEdited), "param-undo-by-lane: a region edit redoes");
		revert_checked(BEFORE, false, false);

		// A value set through the lane, recorded by the lane
		Action* action =
		    actionLogger.getNewAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE, ActionAddition::NOT_ALLOWED);
		if (action != nullptr) {
			const bridge::LaneTarget now = *bridge::lane_at(*song, volume);
			{
				deluge::edits::LaneCapture capture{*action, *song};
				capture.note(now);
				deluge::automation::set_current_value_no_reversion(now, base ^ 0x30000000);
			}
			actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
			revert_checked(BEFORE, false, false);
			check(base_value(0, *doc()) == base, "param-undo-by-lane: a value recorded by its lane undoes");
		}
		std::fprintf(io.out, "LEG-RAN param-undo-records-by-lane\n");
		actionLogger.deleteAllLogs();
		return;
	}
}

// The owner key a clip's own lanes have: a synth's or kit's are its instrument's in the clip, a MIDI or CV clip's the
// clip's; none without the output's durable id.
std::optional<deluge::project::OwnerKey> clipOwnerKey(Clip& clip) {
	const uint32_t clipId = clip.id();
	if (clip.output == nullptr) {
		return std::nullopt;
	}
	if (clip.output->type == OutputType::SYNTH || clip.output->type == OutputType::KIT) {
		const std::optional<uint32_t> outId = clip.output->id();
		return outId ? std::optional{deluge::project::OwnerKey{.owner = deluge::project::OwnerId::instrument(*outId),
		                                                       .clip_id = clipId}}
		             : std::nullopt;
	}
	return deluge::project::OwnerKey{.owner = deluge::project::OwnerId::clip(clipId)};
}

// learnedCcCreatesLane: a learned CC turned on a MIDI clip lane it does not have makes the lane (learnedLaneFor, by the
// clip's owner key), which shows the value sent; one undo takes back the value and the CC (P5-4a2c3b1, P5-4a2c3b3).
void learnedCcCreatesLaneTarget(Song* song) {
	namespace bridge = deluge::bridge;
	for (Clip* clip : song->live.clips.session_clips) {
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr
		    || clip->output->type != OutputType::MIDI_OUT) {
			continue;
		}
		const std::optional<deluge::project::OwnerKey> key = clipOwnerKey(*clip);
		if (!key) {
			continue;
		}
		auto* instrument = static_cast<MIDIInstrument*>(clip->output);
		int32_t cc = 0;
		while (cc < kNumRealCCNumbers && instrument->learnedLaneFor(*song, *key, cc, false).has_value()) {
			cc++;
		}
		if (cc == kNumRealCCNumbers) {
			continue;
		}
		const deluge::project::ParamAddress address = deluge::project::ParamAddress::of(
		    key->owner, deluge::project::ParamTarget{deluge::project::ParamSpace::MIDI_CC,
			                                         deluge::plugin::ParamId{static_cast<uint32_t>(cc)}});
		std::fprintf(io.out, "# target learned-cc-creates-lane\n");
		actionLogger.deleteAllLogs();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		constexpr int32_t kSent = 1 << 28;
		instrument->processParamFromInputMIDIChannel(cc, kSent, setupModelStackWithTimelineCounter(memory, song, clip),
		                                             deluge::project::WhileRecording::Record);
		actionLogger.closeAction(actionLogger.getParameterChangeActionType());
		const std::optional<bridge::LaneTarget> made = bridge::lane_at(*song, address);
		std::fprintf(io.out, "LEG-RAN learned-cc-creates-lane cc=%d\n", cc);
		check(made.has_value() && made->auto_param != nullptr, "learned-cc-creates-lane: the turn makes the lane");
		check(made.has_value() && deluge::players::shownValue(*made) == kSent,
		      "learned-cc-creates-lane: the lane shows the value sent");
		check(bridge::doc_at(*song, address) != nullptr, "learned-cc-creates-lane: its model lane is found by address");
		check(actionLogger.revert(BEFORE, false, false), "learned-cc-creates-lane: the turn undoes");
		// The CC the turn made was recorded with it (P5-4a2c3b3, decision 4): one undo takes back the value and the CC
		const std::optional<bridge::LaneTarget> undone = bridge::lane_at(*song, address);
		check(!undone.has_value() || undone->auto_param == nullptr,
		      "learned-cc-creates-lane: undo takes back the CC the turn made");
		actionLogger.deleteAllLogs();

		// A learned knob on a CC lane not made yet: the knob's Edit resolves as LEARNED (bridge::lane_for_write)
		int32_t knobCc = cc + 1;
		while (knobCc < kNumRealCCNumbers && instrument->learnedLaneFor(*song, *key, knobCc, false).has_value()) {
			knobCc++;
		}
		if (knobCc < kNumRealCCNumbers) {
			const deluge::project::ParamAddress knob = deluge::project::ParamAddress::of(
			    key->owner, deluge::project::ParamTarget{deluge::project::ParamSpace::MIDI_CC,
				                                         deluge::plugin::ParamId{static_cast<uint32_t>(knobCc)}});
			deluge::edits::Context ctx{*song, song->project};
			deluge::edits::SetParamValue turn{knob, kSent, deluge::project::WhileRecording::Record,
			                                  0,    0,     deluge::edits::SetParamValue::Resolve::LEARNED};
			check(deluge::edits::apply(ctx, turn) == Error::NONE, "learned-cc-creates-lane: the learned knob applies");
			actionLogger.closeAction(actionLogger.getParameterChangeActionType());
			const std::optional<bridge::LaneTarget> knobLane = bridge::lane_at(*song, knob);
			std::fprintf(io.out, "LEG-RAN learned-cc-creates-lane-knob cc=%d\n", knobCc);
			check(knobLane.has_value() && deluge::players::shownValue(*knobLane) == kSent,
			      "learned-cc-creates-lane: the learned knob makes the lane and shows its value");
			check(actionLogger.revert(BEFORE, false, false), "learned-cc-creates-lane: the learned knob undoes");
			const std::optional<bridge::LaneTarget> knobUndone = bridge::lane_at(*song, knob);
			check(!knobUndone.has_value() || knobUndone->auto_param == nullptr,
			      "learned-cc-creates-lane: undo takes back the learned knob's value and its CC");
			actionLogger.deleteAllLogs();
		}
		return;
	}
}

// followReachesLaneByAddress: a followed MIDI channel's aftertouch on a synth's clip and on a MIDI clip writes the
// expression lane its owner key names (a kit's own processParamFromInputMIDIChannel does nothing: its rows follow
// through their drums) (P5-4a2c3b1).
void followReachesLaneByAddressTarget(Song* song) {
	bool synthDone = false;
	bool midiDone = false;
	for (Clip* clip : song->live.clips.session_clips) {
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr) {
			continue;
		}
		const OutputType type = clip->output->type;
		bool& done = type == OutputType::SYNTH ? synthDone : midiDone;
		if ((type != OutputType::SYNTH && type != OutputType::MIDI_OUT) || done
		    || clip->output->getActiveClip() != clip) {
			continue;
		}
		const std::optional<deluge::project::OwnerKey> key = clipOwnerKey(*clip);
		if (!key) {
			continue;
		}
		done = true;
		std::fprintf(io.out, "# target follow-reaches-lane-by-address\n");
		actionLogger.deleteAllLogs();
		const deluge::project::ParamAddress address = deluge::project::ParamAddress::of(
		    key->owner,
		    deluge::project::ParamTarget{deluge::project::ParamSpace::EXPRESSION, deluge::plugin::ParamId{2}},
		    key->clip_id);
		const int32_t sent = (1 << 27) + 12345;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		static_cast<MelodicInstrument*>(clip->output)
		    ->processParamFromInputMIDIChannel(CC_NUMBER_AFTERTOUCH, sent,
			                                   setupModelStackWithTimelineCounter(memory, song, clip),
			                                   deluge::project::WhileRecording::Record);
		actionLogger.closeAction(actionLogger.getParameterChangeActionType());
		const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_at(*song, address);
		std::fprintf(io.out, "LEG-RAN follow-reaches-lane-by-address %s\n",
		             type == OutputType::SYNTH ? "synth" : "midi");
		check(lane.has_value() && deluge::players::shownValue(*lane) == sent,
		      "follow-reaches-lane-by-address: the aftertouch lands in the owner's expression lane");
		check(deluge::bridge::doc_at(*song, address) == (lane ? deluge::bridge::doc_of(*lane) : nullptr),
		      "follow-reaches-lane-by-address: doc_at names the lane's model lane");
		if (actionLogger.revert(BEFORE, false, false)) {
			actionLogger.deleteAllLogs();
		}
	}
}

// isAutomatedByAddress: each rewritten automation read gives what the collection read it replaced gave: a MIDI clip's
// CC and expression lanes (doesAutomationExistOnMIDIParam by owner key), a clip's bend (doc_at), and any note row's
// pitch expression (hasAnyPitchExpressionAutomationOnNoteRows) (P5-4a2c3b1).
void isAutomatedByAddressTarget(Song* song) {
	std::fprintf(io.out, "# target is-automated-by-address\n");
	const auto automated = [](const ExpressionParamSet* set, int32_t id) {
		return set != nullptr && set->params[id].isAutomated(*const_cast<ExpressionParamSet*>(set)->docForParam(id));
	};
	int32_t compared = 0;
	int32_t automatedSeen = 0;
	for (Clip* clip : song->live.clips.session_clips) {
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr) {
			continue;
		}
		const std::optional<deluge::project::OwnerKey> key = clipOwnerKey(*clip);
		if (!key) {
			continue;
		}
		auto* ic = static_cast<InstrumentClip*>(clip);
		ExpressionParamSet* expression = clip->paramManager.getExpressionParamSet();
		if (clip->output->type != OutputType::KIT) {
			const deluge::project::ParamAddress bend = deluge::project::ParamAddress::of(
			    key->owner,
			    deluge::project::ParamTarget{deluge::project::ParamSpace::EXPRESSION, deluge::plugin::ParamId{0}},
			    key->clip_id);
			const deluge::project::DocAutoParam* doc = deluge::bridge::doc_at(*song, bend);
			const bool byAddress = doc != nullptr && !doc->nodes().empty();
			check(byAddress == automated(expression, 0), "is-automated-by-address: a clip's bend");
			compared++;
			automatedSeen += byAddress ? 1 : 0;
		}
		bool rowsOracle = false;
		for (NoteRow& row : ic->noteRows) {
			rowsOracle = rowsOracle || automated(row.params().getExpressionParamSet(), 0);
		}
		check(ic->hasAnyPitchExpressionAutomationOnNoteRows() == rowsOracle,
		      "is-automated-by-address: the note rows' pitch expression");
		compared++;
		if (clip->output->type != OutputType::MIDI_OUT) {
			continue;
		}
		auto* instrument = static_cast<MIDIInstrument*>(clip->output);
		auto* ccs =
		    static_cast<MIDIParamCollection*>(clip->paramManager.getMIDIParamCollectionSummary()->paramCollection);
		for (int32_t cc = 0; cc < kNumCCExpression; cc++) {
			bool oracle = false;
			if (cc == CC_NUMBER_PITCH_BEND || cc == CC_NUMBER_Y_AXIS || cc == CC_NUMBER_AFTERTOUCH) {
				oracle = automated(expression, cc == CC_NUMBER_PITCH_BEND ? 0 : cc == CC_NUMBER_Y_AXIS ? 1 : 2);
			}
			else if (ccs != nullptr) {
				const deluge::project::DocAutoParam* doc =
				    ccs->params.getParamFromCC(cc) != nullptr ? ccs->findDocParamForKey(cc) : nullptr;
				oracle = doc != nullptr && !doc->nodes().empty();
			}
			const bool byAddress = instrument->doesAutomationExistOnMIDIParam(*song, *key, cc);
			check(byAddress == oracle, "is-automated-by-address: a MIDI clip's CC");
			compared++;
			automatedSeen += byAddress ? 1 : 0;
		}
	}
	std::fprintf(io.out, "LEG-RAN is-automated-by-address compared=%d automated=%d\n", compared, automatedSeen);
}

// knobLaneMatchesFocus: the gold knobs' owner lane (bridge::knobLaneAt) for a focus on a synth's clip, a kit row, the
// song, a clipless synth track and an audio clip names the owner, clip, note row and param manager the stack the
// focus's owner was reached by did (built here as the views built it); an owner holding no params there (a synth track
// with no backed-up params) has no lane, as it had no stack (P5-4a2c3b1).
void knobLaneMatchesFocusTarget(Song* song) {
	namespace controls = deluge::ui::controls;
	namespace project = deluge::project;
	std::fprintf(io.out, "# target knob-lane-matches-focus\n");
	int32_t compared = 0;
	const auto compare = [&](const char* what, const controls::KnobFocus& focus, TimelineCounter* timeline,
	                         deluge::model::LaneOwner owner, ParamManager* manager, NoteRow* row) {
		const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::knobLaneAt(*song, focus);
		compared++;
		if (manager == nullptr) { // an owner holding no params there: no stack was built for it, and no lane is
			check(!lane.has_value(), what);
			return;
		}
		check(lane.has_value() && lane->timeline == timeline && lane->owner == owner && lane->engine_manager == manager
		          && lane->note_row == row && lane->auto_param == nullptr,
		      what);
	};
	compare("knob-lane-matches-focus: the song", {.owner = controls::SongFocus{}}, song, &song->live.master_channel,
	        &song->paramManager, nullptr);
	bool synth = false;
	bool clipless = false;
	bool kitRow = false;
	bool audio = false;
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		const std::optional<uint32_t> outId = output->id();
		if (!outId) {
			continue;
		}
		Clip* clip = output->getActiveClip();
		if (output->type == OutputType::SYNTH && clip != nullptr && !synth) {
			synth = true;
			compare("knob-lane-matches-focus: a synth's clip",
			        {.owner = controls::SoundFocus{.slot = {project::SlotAddress::Kind::OUTPUT, *outId},
			                                       .clip = project::ClipAddress{clip->id()}}},
			        clip, deluge::model::owner_of(*output), &clip->paramManager, nullptr);
		}
		if (output->type == OutputType::SYNTH && !clipless) {
			clipless = true;
			compare("knob-lane-matches-focus: a clipless synth track",
			        {.owner = controls::SoundFocus{.slot = {project::SlotAddress::Kind::OUTPUT, *outId}}}, nullptr,
			        deluge::model::owner_of(*output), deluge::bridge::held_params(*output, nullptr), nullptr);
		}
		if (output->type == OutputType::AUDIO && clip != nullptr && !audio) {
			audio = true;
			compare("knob-lane-matches-focus: an audio clip",
			        {.owner = controls::ChainFocus{.chain = {project::ChainAddress::Kind::OUTPUT, *outId},
			                                       .owner = controls::ChainOwner::AudioTrack,
			                                       .clip = project::ClipAddress{clip->id()}}},
			        clip, deluge::model::owner_of(*output), &clip->paramManager, nullptr);
		}
		if (output->type == OutputType::KIT && clip != nullptr && !kitRow) {
			auto* ic = static_cast<InstrumentClip*>(clip);
			for (NoteRow& row : ic->noteRows) {
				if (row.drum == nullptr || row.drum->type != DrumType::SOUND || !row.drum->id()) {
					continue;
				}
				kitRow = true;
				compare("knob-lane-matches-focus: a kit row",
				        {.owner = controls::SoundFocus{.slot = {project::SlotAddress::Kind::DRUM, *row.drum->id()},
				                                       .clip = project::ClipAddress{clip->id()},
				                                       .kit = *outId}},
				        clip, deluge::model::owner_of(*row.drum), &row.params(), &row);
				break;
			}
		}
	}
	std::fprintf(io.out, "LEG-RAN knob-lane-matches-focus compared=%d\n", compared);
}

int edit_undo_redo_main(int argc, char** argv, Io driverIo) {
	io = driverIo;
	if (argc < 2) {
		std::fprintf(io.err, "usage: %s <song.XML>\n", argv[0]);
		return 2;
	}

	FILE* f = std::fopen(argv[1], "rb");
	if (!f) {
		std::fprintf(io.err, "cannot open %s\n", argv[1]);
		return 2;
	}
	std::fseek(f, 0, SEEK_END);
	long sz = std::ftell(f);
	std::fseek(f, 0, SEEK_SET);
	char* xml = (char*)std::malloc(sz + 1);
	if (std::fread(xml, 1, sz, f) != (size_t)sz) {
		std::fprintf(io.err, "read error\n");
		return 2;
	}
	xml[sz] = 0;
	std::fclose(f);

	Error loadErr = Error::NONE;
	Song* song = load_song(xml, sz, deluge::storage::formatOfPath(argv[1]), &loadErr);
	if (!song) {
		std::fprintf(io.err, "load error %d\n", (int)loadErr);
		return 1;
	}
	playbackHandler.recording = RecordingMode::OFF;

	std::fprintf(io.out, "# edit_undo_redo: %s\n", argv[1]);

	// The load mints instance ids in output order, then by position, as every load of the song does
	{
		uint32_t previous = 0;
		for (const Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
			for (const deluge::model::InstanceView instance : arranged(*output)) {
				const uint32_t id = std::to_underlying(instance.id);
				if (id <= previous) {
					std::fprintf(io.err, "LOAD-ID FAIL: an instance's id is not above the one before it in output and "
					                     "position order\n");
					failures++;
					break;
				}
				previous = id;
			}
		}
	}
	cableRecordsInTreeTarget(song);
	ccRecordsInTreeTarget(song);
	buildFromModelTarget(song);
	cliplessBoundTarget(song);
	universalIdsTarget(song); // first, on the pristine loaded song (before any target mutates clip/drum membership)
	exactAddressTarget(song);
	laneAgreementTarget(song);
	laneAddressWithoutStackTarget(song);
	addressHooksAnswerTarget(song);
	clearRevealsClipValueTarget(song);

	// Target 1 — song-global UNPATCHED_VOLUME (OwnerId::song()). Always present.
	{
		alignas(ModelStackWithAutoParam) char msMem[MODEL_STACK_MAX_SIZE]{};
		ModelStackWithThreeMainThings* ms3 = song->setupModelStackWithSongAsTimelineCounter(msMem);
		ModelStackWithAutoParam* msap = ms3->getUnpatchedAutoParamFromId(params::UNPATCHED_VOLUME);
		if (!msap || !msap->autoParam) {
			std::fprintf(io.err, "no song-global UNPATCHED_VOLUME param\n");
			return 3;
		}
		scriptEditUndoRedo("song-global", song, msap);
	}

	// Between targets: close the song-global Action so target 2 opens its own Action rather than coalescing
	// into it (getNewAction coalesces same-type, still-open Actions). No free -> no audio-engine pump.
	if (actionLogger.firstAction[BEFORE] != nullptr) {
		actionLogger.firstAction[BEFORE]->openForAdditions = false;
	}

	// Target 2 — first synth/kit InstrumentClip's unpatched param (OwnerId::instrument[Session]()). The
	// post-load relocation gives owners durable ids and moves clip-level instrument params into the tree, so a freshly
	// loaded (never-saved) song resolves them. Defensive: skip if no such clip, or if no unpatched param on it
	// resolves to a live instrument address (still nothing to assert then; song-global is the guaranteed coverage).
	{
		InstrumentClip* instClip = nullptr;
		for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips); c++) {
			Clip* clip = song->live.clips.session_clips[c];
			if (clip->type == ClipType::INSTRUMENT && clip->output != nullptr
			    && (clip->output->type == OutputType::SYNTH || clip->output->type == OutputType::KIT)) {
				instClip = (InstrumentClip*)clip;
				break;
			}
		}
		if (instClip == nullptr) {
			std::fprintf(io.out, "# no-instrument-clip\n");
		}
		else {
			// Find the first unpatched param on this clip that resolves to a live instrument address (a relocated
			// lane). Unlike the song-global invariant, the instrument target is best-effort per song.
			int32_t chosenPid = -1;
			for (int32_t pid = 0; pid < params::kMaxNumUnpatchedParams && chosenPid < 0; pid++) {
				alignas(ModelStackWithAutoParam) char pm[MODEL_STACK_MAX_SIZE]{};
				ModelStackWithThreeMainThings* p3 = setupModelStackWithThreeMainThingsButNoNoteRow(
				    pm, song, deluge::model::owner_of(*instClip->output), instClip, &instClip->paramManager);
				ModelStackWithAutoParam* pmsap = p3->getUnpatchedAutoParamFromId(pid);
				if (!pmsap || !pmsap->autoParam) {
					continue;
				}
				std::optional<deluge::project::ParamAddress> pa = deluge::edits::addressFor(*pmsap);
				if (pa.has_value() && song->project.resolve_param(*pa, deluge::edits::recorder()) != nullptr) {
					chosenPid = pid;
				}
			}
			if (chosenPid < 0) {
				std::fprintf(io.out, "# instrument-param-not-addressed\n");
			}
			else {
				alignas(ModelStackWithAutoParam) char instMem[MODEL_STACK_MAX_SIZE]{};
				ModelStackWithThreeMainThings* i3 = setupModelStackWithThreeMainThingsButNoNoteRow(
				    instMem, song, deluge::model::owner_of(*instClip->output), instClip, &instClip->paramManager);
				scriptEditUndoRedo("instrument-clip", song, i3->getUnpatchedAutoParamFromId(chosenPid));
			}
		}
	}

	mainNoteLocksTarget(song); // first: the rows as the song was read
	noteTarget(song);
	kitNoteTarget(song);
	scaleChangeTarget(song);
	lengthTarget(song);
	shiftTarget(song);
	euclideanTarget(song);
	repeatTarget(song);
	nudgeTarget(song);
	noteRowGoneTarget(song);
	noteRunTarget(song);
	noteValueTarget(song);
	rowMuteTarget(song);
	quantizeRunTarget(song);
	transposeScreenTarget(song);
	padEntryTarget(song);
	notePlaceTarget(song);
	clipLengthRunTarget(song);
	liveNoteTarget(song);
	instantStopTarget(song);
	autoExtendTarget(song);
	finishMoveTarget(song);
	earlyNotesTarget(song);
	earlyNotesRenderTarget(song);
	extendThenStopTarget(song);
	heldAndReversedTarget(song);
	passRaceTarget(song);
	passViewChangeTarget(song);
	passGestureTarget(song);
	passRecordOffTarget(song);
	passAbortRecordOffTarget(song);
	passBudgetTarget(song);
	passAbortTarget(song);
	clipShiftByIdTarget(song);
	clipShiftTarget(song);
	clipClearTarget(song);
	clipMultiplyTarget(song);
	mixed_step_target();
	swingTarget(song);
	clipLengthTarget(song);
	audioClipMarkerTarget(song);
	audioClipResizeTarget(song);
	audioClipSetSampleTarget(song);
	tempoTarget(song);
	fast_tempo_target(song);
	tempo_timing_target(song);
	instance_edits_target(song);
	instance_with_clip_target(song);
	clear_beyond_target(song);
	held_instance_survives_insert_target(song);
	budget_target(song);
	whole_steps_target(song);
	tempo_join_target(song);
	history_marks_target(song);
	pasteTarget(song);
	kitRowEditsTarget(song);
	kitRowByLinkTarget(song);
	kitRowGesturesTarget(song);
	kitRowWritesTarget(song);
	kitNoteAcrossMoveTarget(song);
	kitSaveTarget(song);
	arrangementTarget(song);
	launchStyleTarget(song);
	colourTarget(song);
	sectionTarget(song);
	cableTarget(song);
	ccTarget(song);
	ccStartOnRenderTarget(song);
	knobMoveTarget(song);
	undoAcrossClipDeleteTarget(song);
	syncScalingTarget(song);
	songSettingsUndoTarget(song);
	tempoKnobRunTarget(song);
	olderTempoUndoTarget(song);
	recordingTempoTarget(song);
	syncScalingClipGoneTarget(song);
	recordExpressionTarget(song);
	workingCopiesTarget(song);
	stagedSnapshotTarget(song);
	playerBindTarget(song);
	playerSwitchTarget(song);
	playerEventsTarget(song);
	expressionReactsOnceTarget(song);
	releaseCancelsOnceTarget(song);
	expressionRowsFollowEditsTarget(song);
	expressionRoomTarget(song);
	midiClipCCsTarget(song);
	drumRowsTarget(song);
	songParamsTarget(song);
	songTickPlaysFromPlayerTarget(song);
	unplayedReactionsTarget(song);
	laneChangedTarget(song);
	regionOutsidePlayheadTarget(song);
	overrideCarriesValueTarget(song);
	newCableDepthPlaysTarget(song);
	seekGrabCarryValuesTarget(song);
	relaunchAfterStopSeeksTarget(song);
	pingpongUnplayedBindsReversedTarget(song);
	cloneBindsFromModelTarget(song);
	undoAfterRecordedOverrideTarget(song);
	fallbackReadsModelTarget(song);
	ccBindTakesModelBaseTarget(song);
	previewLevelsFromBasesTarget(song);
	stutterEndPostsBaseTarget(song);
	stutterRateDetentByStateTarget(song);
	deleteEmptiesLaneTarget(song);
	playerReactionTarget(song);
	playerShownTarget(song);
	playerCommandRaceTarget(song);
	sourceSilenceTarget(song);
	cableReverbTarget(song);
	unplayedClipShowsLaneTarget(song);
	commandKeepsPublishTarget(song);
	inactiveRowBindsNothingTarget(song);
	everyRowPlaysFromPlayerTarget(song);
	everyKitRowPlaysFromPlayerTarget(song);
	basePublishedTarget(song);
	routingPublishedTarget(song);
	cliplessPublishedTarget(song);
	newShapesTarget(song);
	instrumentRoundTripTarget(song);
	instrumentChangeIndexesTarget(song);
	midiParkTarget(song);
	cableUndoTarget(song);
	undoDetachPerKindTarget(song);
	rowMoveKeepsAddressTarget(song);
	hibernatedDrumComesBackTarget(song);
	songAutomationOnRenderTarget(song);
	transposeMovesRowKeyTarget(song);
	activeClipMovesTrackKeyTarget(song);
	expressionSetJoinsPlayerTarget(song);

#if ALPHA_OR_BETA_VERSION
	// Only the interaction tier changes a lane store.
	check(deluge::renderStructuralEdits(deluge::StructuralContainer::PARAM_STORE) == 0,
	      "the render changed no lane store");
	// The interaction tier's lanes are the render's, after every target's mutations too.
	laneAgreementTarget(song);
	check(deluge::modulation::laneSplits == 0, "every lane the interaction tier resolved is the render's");
	check(deluge::modulation::renderModelReads == 0, "the render reached no lane or param store in the model");
	check(deluge::players::playerStaleBindings == 0, "every change to what a player plays was announced");
	check(deluge::players::playerOwnerMismatches == 0, "every bound player's owner is its owner's now");
	check(deluge::players::addressIndexSplits == 0, "every lane's address names the lane's own collection");
	check(deluge::players::addressIndexRenderLookups == 0, "the render looked up no address");
#endif
	clipListsTarget(song);
	clipStatesTarget(song);
	clipBroughtBackTarget(song);
	currentClipGoneTarget(song);
	arrangementEditsTarget(song);
	sessionDeleteWithInstancesTarget(song);
	recordingStartTarget(song);
	gridClipsTarget(song);
	audioDragTarget(song);
	audioOutputNavTarget(song);
	clipDestroyedTarget(song);
	kitRowsHomeTarget(song); // late: it moves a kit to the front of the output list
	parkedExpressionOwnedTarget(song);
	instance_cascades_target(song); // it removes a session clip
	resolverMatchesStackWalkTarget(song);
	resolverFollowsOwnerMovesTarget(song);
	resolverCreatesCcLaneTarget(song);
	cableDepthCreateAndUndoTarget(song);
	paramUndoRecordsByLaneTarget(song);
	isAutomatedByAddressTarget(song);
	learnedCcCreatesLaneTarget(song);
	followReachesLaneByAddressTarget(song);
	knobLaneMatchesFocusTarget(song);
	laneOpsWithoutAddressTarget(song);
	laneOpsMatchMembersTarget(song); // it edits nodes and puts them back
	syncScalingRefusedTarget(song);  // late: a clip goes with no step
	dropWithClipsTarget(song);       // last: it drops every parked set
	std::free(xml);
	std::fprintf(io.out, "EUR-SNAPSHOT stale=%d\n", static_cast<int>(g_lanesStale));
	return (failures != 0 || g_lanesStale != 0) ? 3 : 0;
}

} // namespace

DELUGE_DRIVER_SCENARIO(edit_undo_redo, edit_undo_redo_main)
