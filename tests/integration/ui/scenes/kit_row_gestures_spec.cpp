/// @file
/// @brief `bind::ClipEdits`' kit-row members: the host's port on the live instrument clip view's kit song, each
///        member's result asserted on the clip's rows, the kit's drums, the undo log and the selection; and each clip
///        view gesture asserted to reach its member, through a recording fake.
///
/// The kit song's rows r1, r2 and r3, playing drums 1, 2 and 3, are on pad rows 0 to 2, each with notes.

#include "board_layout.hpp"
#include "model/edits/recording.h"
#include "model/edits/write_recorder.h"
#include "modulation/action/action_type.h"
#include "ports/clip_edits.h"
#include "ports/host_ports.h"
#include "ports/note_edit_seam.h"
#include "ports/shell_drum_creator.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/drum_type.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "definitions_cxx.hpp"
#include "integration/scenarios/drivers/driver.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "project/lane_write_scope.h"
#include "support/golden_update.h"

#include "support/note_edit_fakes.h"
#include "support/note_edit_rig.h"
#include "support/param_store_digest.h"
#include "support/scene_steps.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <optional>
#include <stdio.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "board_layout.hpp"
#include "modulation/action/action_type.h"
#include "project/note_params.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/ports.h"

#include "support/test_paths.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.project.transaction;
import deluge.ui.widgets.core.input;
import deluge.ui.shell.profile;

namespace script = deluge::ui::test::scene_steps;
namespace ne = deluge::ui::test::note_edit;
namespace project = deluge::project;
namespace bind = deluge::ui::scenes::bind;
using deluge::ui::scenes::spec::RecordingClipEdits;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using script::Step;

namespace {

/// @brief The audition column.
constexpr uint8_t kAudition = kDisplayWidth + 1;
/// @brief The mute column.
constexpr uint8_t kMute = kDisplayWidth;
/// @brief The pad row just above the kit song's drums.
constexpr uint8_t kAbove = 3;

/// @brief The current clip.
project::ClipAddress current_clip() {
	return {.clip_id = getCurrentInstrumentClip()->id()};
}

/// @brief The row on pad row @p y of the current clip, by its address.
project::NoteRowAddress address_at(uint8_t y) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	const NoteRow* row = clip->getNoteRowOnScreen(y, currentSong);
	return row != nullptr ? deluge::bridge::address_of(*clip, *row).value_or(project::NoteRowAddress{})
	                      : project::NoteRowAddress{};
}

/// @brief The current kit.
Kit& kit() {
	return *static_cast<Kit*>(getCurrentInstrumentClip()->output);
}

/// @return The current clip's rows, bottom to top: each `r<row id>:<drum>`, the drum `d<its id>`, with `m` for a MIDI
///         drum and `g` for a gate drum, or `-` for none.
std::string rows() {
	std::string out;
	for (const NoteRow& row : getCurrentInstrumentClip()->noteRows) {
		std::string drum = "-";
		if (row.drum != nullptr) {
			drum = std::format("d{}{}", row.drum->id().value_or(0),
			                   row.drum->type == DrumType::MIDI   ? "m"
			                   : row.drum->type == DrumType::GATE ? "g"
			                                                      : "");
		}
		out += std::format("{}r{}:{}", out.empty() ? "" : " ", std::to_underlying(row.row_id().value_or({})), drum);
	}
	return out;
}

/// @return How many drums the current kit holds.
int64_t kit_drums() {
	return std::ranges::distance(kit().drums());
}

/// @return The id of the current kit's selected drum; none for none.
std::optional<uint32_t> selected_drum() {
	const Drum* drum = kit().selected_drum();
	return drum != nullptr ? drum->id() : std::nullopt;
}

/// @return The newest undo step's type, as a number; none for an empty log.
std::optional<int32_t> newest_step_type() {
	const Action* newest = actionLogger.firstAction[BEFORE];
	return newest != nullptr ? std::optional{static_cast<int32_t>(newest->type)} : std::nullopt;
}

/// @brief The kit-row step type, as a number.
const std::optional<int32_t> kKitRowStep{static_cast<int32_t>(ActionType::KIT_ROW_EDIT)};

/// @brief Undo the newest step, as BACK does.
void undo() {
	(void)actionLogger.undo();
}

/// @brief Applies @p edit to the current song in a step of its own.
Error in_new_step(deluge::edits::ReversibleEdit& edit) {
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	return deluge::edits::apply(
	    ctx, edit,
	    deluge::edits::StepOpening{.type = ActionType::KIT_ROW_EDIT, .addition = ActionAddition::NOT_ALLOWED});
}

/// @return The current kit's track.
project::TrackId kit_track() {
	return project::TrackId{kit().id().value_or(0)};
}

/// @brief Adds a gate drum's row to the current kit, at its top, in a step of its own. @return Its id.
project::KitRowId add_gate_row() {
	deluge::edits::AddKitRow add{kit_track(), 99,
	                             project::DocDrum::with_identity({.drum_type = project::DrumType::GATE})};
	(void)in_new_step(add);
	return add.id().value_or(project::KitRowId{0});
}

/// @return Whether the song's hibernation keeps the drum of the row @p id.
bool hibernated(project::KitRowId id) {
	return currentSong->live.drum_hibernation.holds(id);
}

/// @return Whether the row @p id's drum records stay with no drum in a kit or kept: a step holds them, and an undo
///        rebuilds the drum from them.
bool record_kept(project::KitRowId id) {
	return currentSong->project.drum_structure.find(std::to_underlying(id)) != nullptr && !hibernated(id)
	       && currentSong->drumForId(std::to_underlying(id)) == nullptr;
}

/// @return The current kit's record's rows, by drum id, in order.
std::vector<uint32_t> record_rows() {
	std::vector<uint32_t> ids;
	for (const project::KitRow& row : kit().rows_view().rows) {
		ids.push_back(std::to_underlying(row.id));
	}
	return ids;
}

/// @return The current song as a song save writes it.
std::string saved_song() {
	static std::array<char, 1 << 20> buffer{};
	const long length = deluge::scenarios::driver::saveSongCapture(*currentSong, buffer.data(), buffer.size());
	return length > 0 ? std::string{buffer.data(), static_cast<std::size_t>(length)} : std::string{};
}

/// @return The text of @p path, or empty when it cannot be read.
std::string file_text(const std::filesystem::path& path) {
	std::ifstream in{path, std::ios::binary};
	return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

/// The song the save cases write, as its save writes it: re-recorded with `./dbt test --update ui-scenes-spec`.
const std::filesystem::path kPrunedKitSave =
    deluge::test::repo_root() / "tests/golden/ui/scenes/kit_save/pruned_kit_song.json";

/// @brief Redo the newest undone step.
void redo() {
	(void)actionLogger.revert(AFTER, false, false);
}

/// @brief Writes the current kit's track and leaves its rows as they are; its undo is the track's versions.
class WriteKitTrack final : public deluge::edits::ReversibleEdit {
public:
	std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& ctx) override {
		(void)ctx.model.topology.write_track(kit_track(),
		                                     deluge::edits::sink<deluge::project::TrackRecords>(ctx.model));
		return deluge::edits::Inverse{};
	}
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
};

/// @brief The instrument clip scene's kit-row gestures sent to @p fake while it lives.
struct Routed {
	deluge::ui::scenes::bind::Ports ports = deluge::ports::host_ports();
	explicit Routed(RecordingClipEdits& fake) {
		ports.clip_edits = &fake;
		deluge::ports::route_clip_edits(&fake); // the host's drum creator edits through the routing
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().set_ports(&ports);
	}
	~Routed() {
		deluge::ports::route_clip_edits(nullptr);
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().set_ports(&deluge::ports::host_ports());
	}
	Routed(const Routed&) = delete;
	Routed& operator=(const Routed&) = delete;
};

/// @brief The delete-unused-rows feature on while it lives, as it was found after.
struct DeleteUnusedRowsOn {
	uint32_t saved = runtimeFeatureSettings.get(RuntimeFeatureSettingType::DeleteUnusedKitRows);
	DeleteUnusedRowsOn() {
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::DeleteUnusedKitRows,
		                           static_cast<uint32_t>(RuntimeFeatureStateToggle::On));
	}
	~DeleteUnusedRowsOn() { runtimeFeatureSettings.set(RuntimeFeatureSettingType::DeleteUnusedKitRows, saved); }
	DeleteUnusedRowsOn(const DeleteUnusedRowsOn&) = delete;
	DeleteUnusedRowsOn& operator=(const DeleteUnusedRowsOn&) = delete;
};

/// @brief @p call's line with the row addresses on pad rows @p ys of the current clip after it.
std::string line(std::string_view call, std::initializer_list<uint8_t> ys) {
	std::string out{call};
	for (const uint8_t y : ys) {
		out += " " + deluge::ui::scenes::spec::describe(project::RowAddress{address_at(y)});
	}
	return out;
}

} // namespace

// clang-format off
describe kit_row_gestures_group("scenes::bind ClipEdits' kit rows, the host's port over the clip view's kit "
                                "gestures", $ {
	it("makes a MIDI drum on a new row above the drums, the row and its kit row one step the undo takes away", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();

		const std::optional<project::NoteRowAddress> made = deluge::ports::clip_edits().create_drum_row(
		    current_clip(), bind::KitRowEnd::Highest, project::DrumType::MIDI).value_or(std::nullopt);

		expect(made.has_value()).to_be_true();
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3 r4:d4m"});
		expect(kit_drums()).to_equal(4);
		expect(selected_drum()).to_equal(std::optional<uint32_t>{4});
		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(kKitRowStep);
		expect(std::to_underlying(made.value_or(project::NoteRowAddress{}).row)).to_equal(4u);

		undo();
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});
		expect(kit_drums()).to_equal(3);
	});

	it("a removed row's drum is rebuilt from its records while a step can bring it back", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const project::KitRowId row = add_gate_row();
		deluge::edits::RemoveKitRow remove{kit_track(), row};
		expect(in_new_step(remove)).to_equal(Error::NONE);
		expect(record_kept(row)).to_be_true(); // no live drum: the step holds its records
		undo();
		expect(kit().drumWithId(std::to_underlying(row))).not_().to_be_null();
		redo();
		expect(record_kept(row)).to_be_true();
		undo();
		expect(kit().drumWithId(std::to_underlying(row))).not_().to_be_null();
	});

	it("a budget drop of a step naming a live drum's row keeps its records", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const project::KitRowId row = add_gate_row();
		deluge::edits::RemoveKitRow remove{kit_track(), row};
		expect(in_new_step(remove)).to_equal(Error::NONE);
		undo(); // rebuilt: live again
		(void)add_gate_row(); // a new step: the redo goes
		while (ne::undo_steps() > 1) {
			actionLogger.set_budget_for_test(actionLogger.undo_memory_bytes() - 1);
			actionLogger.enforce_budget();
		}
		actionLogger.reset_budget_for_test();
		expect(currentSong->project.drum_structure.find(std::to_underlying(row))).not_().to_be_null();
		expect(kit().drumWithId(std::to_underlying(row))).not_().to_be_null();
	});

	it("a refresh with nothing changed keeps every track's version", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const project::Topology& topology = currentSong->project.topology;
		std::vector<const project::Track*> before;
		for (const project::Track& track : topology.tracks()) {
			before.push_back(topology.track_version(track.id).get());
		}
		deluge::bridge::refresh_topology(*currentSong);
		std::vector<const project::Track*> after;
		for (const project::Track& track : topology.tracks()) {
			after.push_back(topology.track_version(track.id).get());
		}
		expect(after).to_equal(before);
	});

	it("an undo of a kit-row step leaves the track at the version it restored", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const project::Track* const held = currentSong->project.topology.track_version(kit_track()).get();
		(void)add_gate_row();
		expect(currentSong->project.topology.track_version(kit_track()).get()).not_().to_equal(held);
		undo();
		expect(currentSong->project.topology.track_version(kit_track()).get()).to_equal(held);
	});

	it("a removed row's drum goes once no step names it", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const project::KitRowId row = add_gate_row();
		undo(); // the row goes: its records stay while the redo can bring it back
		expect(record_kept(row)).to_be_true();
		(void)add_gate_row(); // a new edit: the redo goes
		expect(hibernated(row)).to_be_false();
		expect(currentSong->project.drum_structure.find(std::to_underlying(row))).to_be_null();
	});

	it("a drum two steps name goes only with the last", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const project::KitRowId row = add_gate_row();
		const project::DocDrum record = *currentSong->project.drum_structure.find(std::to_underlying(row));
		deluge::edits::RemoveKitRow first{kit_track(), row};
		expect(in_new_step(first)).to_equal(Error::NONE);
		deluge::edits::AddKitRow back{kit_track(), 99, record, row};
		expect(in_new_step(back)).to_equal(Error::NONE);
		deluge::edits::RemoveKitRow second{kit_track(), row};
		expect(in_new_step(second)).to_equal(Error::NONE);
		expect(record_kept(row)).to_be_true();
		// The two oldest steps go (the add and the first removal): the newest still names the row
		while (ne::undo_steps() > 2) {
			actionLogger.set_budget_for_test(actionLogger.undo_memory_bytes() - 1);
			actionLogger.enforce_budget();
		}
		actionLogger.reset_budget_for_test();
		expect(record_kept(row)).to_be_true();
		actionLogger.deleteAllLogs();
		expect(currentSong->project.drum_structure.find(std::to_underlying(row))).to_be_null();
	});

	it("a step that leaves the kit's rows keeps no removed row's drum", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const project::KitRowId row = add_gate_row();
		WriteKitTrack write;
		Action* step = nullptr;
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		expect(deluge::edits::apply(ctx, write,
		                            deluge::edits::StepOpening{.type = ActionType::KIT_ROW_EDIT,
		                                                       .addition = ActionAddition::NOT_ALLOWED},
		                            &step))
		    .to_equal(Error::NONE);
		expect(step).not_().to_be_null();
		if (step == nullptr) {
			return;
		}
		const std::size_t held = step->memory_bytes();
		deluge::edits::RemoveKitRow remove{kit_track(), row};
		expect(in_new_step(remove)).to_equal(Error::NONE);
		expect(record_kept(row)).to_be_true();
		expect(step->memory_bytes()).to_equal(held);
	});

	it("a step's versions with no room to hold their rows make no record and hold nothing", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const project::KitRowId row = add_gate_row();
		actionLogger.deleteAllLogs();
		deluge::edits::RemoveKitRow remove{kit_track(), row};
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::project::Transaction transaction{currentSong->project};
		const deluge::edits::RecordInto recording{transaction};
		{
			const project::LaneWriteScope scope{project::LaneWrite::Edit};
			expect(remove.apply(ctx).has_value()).to_be_true();
		}
		project::CapturedVersions taken = transaction.take();
		expect(hibernated(row)).to_be_true();
		// The first thing the record allocates: the list of the rows it holds
		deluge::memory::failNextAllocationOfSize(sizeof(project::KitRowId));
		bool thrown = false;
		deluge::edits::Inverse record;
		try {
			record = deluge::edits::make_inverse<deluge::edits::RecordPairs>(std::move(taken), currentSong);
		} catch (...) {
			thrown = true;
		}
		expect(std::pair{thrown, record == nullptr}).to_equal(std::pair{false, true});
		expect(deluge::memory::allocationFailurePending()).to_equal(false);
		// Nothing holds the row: the drum goes with the next let-go
		currentSong->live.drum_hibernation.let_go_unheld(*currentSong);
		expect(hibernated(row)).to_be_false();
	});

	it("the reconciler's writes in a recorded edit hold no version", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		deluge::edits::AddKitRow add{kit_track(), 99, project::DocDrum::with_identity({.drum_type = project::DrumType::GATE})};
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::project::Transaction transaction{currentSong->project};
		const deluge::edits::RecordInto recording{transaction};
		{
			const project::LaneWriteScope scope{project::LaneWrite::Edit};
			expect(add.apply(ctx).has_value()).to_be_true();
		}
		const project::CapturedVersions taken = transaction.take();
		expect(std::array{taken.of<project::OutputRecords>().size(), taken.of<project::BaselineRecords>().size(), taken.of<project::TrackRecords>().size()})
		    .to_equal(std::array<std::size_t, 3>{0, 0, 1});
	});

	it("makes a new lowest row below the drums, scrolling the rows up one and keeping their colours", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		const int32_t offset = clip->colourOffset();

		(void)deluge::ports::clip_edits().create_drum_row(current_clip(), bind::KitRowEnd::Lowest,
		                                                            project::DrumType::GATE);

		expect(rows()).to_equal(std::string{"r4:d4g r1:d1 r2:d2 r3:d3"});
		expect(clip->yScroll).to_equal(1);
		expect(static_cast<int32_t>(clip->colourOffset())).to_equal(offset - 1);
		expect(ne::undo_steps()).to_equal(1);
	});

	it("makes a gate drum on a row that plays a sound, and refuses a second of the same type", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const project::NoteRowAddress r3 = address_at(2);

		expect(deluge::ports::clip_edits().create_drum(r3, project::DrumType::GATE).value_or(false)).to_be_true();
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d4g"});
		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(kKitRowStep);

		expect(deluge::ports::clip_edits().create_drum(r3, project::DrumType::GATE).value_or(true)).to_be_false();
		expect(ne::undo_steps()).to_equal(1);

		undo();
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});
	});

	it("refuses a drum for a row that is gone", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const project::NoteRowAddress gone{.clip = project::ClipId{current_clip().clip_id},
		                                   .row = project::NoteRowId{99}};

		expect(deluge::ports::clip_edits().create_drum(gone, project::DrumType::MIDI).value_or(true)).to_be_false();
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});
		expect(ne::undo_steps()).to_equal(0);
	});

	// A drum made from an audition two rows above the drums lands on the row just above them, whose audition stays
	// held after the pad's release, as on main. Undoing the drum then takes that row away under the held audition.
	it("makes nothing on a MIDI press whose held audition's row an undo took away", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::pad(kAudition, kAbove + 1, true), Step::press(ButtonId::Midi, true),
		           Step::press(ButtonId::Midi, false), Step::pad(kAudition, kAbove + 1, false)});
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3 r4:d4m"});
		expect(deluge::ports::note_edit::row_auditioned(kAbove)).to_be_true();
		run.feed({Step::press(ButtonId::Back, true), Step::press(ButtonId::Back, false)});
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});

		run.feed({Step::press(ButtonId::Midi, true), Step::press(ButtonId::Midi, false)});

		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});
		expect(kit_drums()).to_equal(3);
		expect(ne::undo_steps()).to_equal(0);
	});

	it("drags a row up a place a turn, each turn its own step, the rows scrolled with it", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		const project::NoteRowAddress r1 = address_at(0);

		expect(deluge::ports::clip_edits().move_kit_row(r1, 1)).to_be_true();
		expect(rows()).to_equal(std::string{"r2:d2 r1:d1 r3:d3"});
		expect(clip->yScroll).to_equal(1);
		expect(deluge::ports::clip_edits().move_kit_row(r1, 1)).to_be_true();
		expect(rows()).to_equal(std::string{"r2:d2 r3:d3 r1:d1"});
		expect(clip->yScroll).to_equal(2);
		expect(ne::undo_steps()).to_equal(2);
		expect(newest_step_type()).to_equal(kKitRowStep);

		expect(deluge::ports::clip_edits().move_kit_row(r1, 1)).to_be_false();
		expect(ne::undo_steps()).to_equal(2);

		undo();
		expect(rows()).to_equal(std::string{"r2:d2 r1:d1 r3:d3"});
		expect(clip->yScroll).to_equal(1);
		expect(actionLogger.revert(AFTER)).to_equal(true); // a redo with its navigation, which puts back the view after
		expect(rows()).to_equal(std::string{"r2:d2 r3:d3 r1:d1"});
		expect(clip->yScroll).to_equal(2, "the scroll the turn left, which its step keeps for a redo");
	});

	it("moves a held row onto the selected row's place in one step", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();

		expect(deluge::ports::clip_edits().reorder_kit_row(address_at(2), address_at(0))).to_be_true();

		expect(rows()).to_equal(std::string{"r3:d3 r1:d1 r2:d2"});
		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(kKitRowStep);
	});

	it("flips a row's drum to the next no row plays, or none, each flip a step the undo flips back", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const project::NoteRowAddress r3 = address_at(2);

		expect(deluge::ports::clip_edits().flip_drum(r3, 1).value_or(std::nullopt)).to_equal(std::optional<project::KitRowId>{});
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:-"});
		expect(selected_drum()).to_equal(std::optional<uint32_t>{});
		expect(deluge::ports::clip_edits().flip_drum(r3, 1).value_or(std::nullopt)).to_equal(std::optional{project::KitRowId{3}});
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});
		expect(selected_drum()).to_equal(std::optional<uint32_t>{3});
		expect(deluge::ports::clip_edits().flip_drum(r3, -1).value_or(std::nullopt)).to_equal(std::optional<project::KitRowId>{});
		expect(ne::undo_steps()).to_equal(3);
		expect(newest_step_type()).to_equal(kKitRowStep);

		undo();
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});
	});

	it("a song save leaves the song unchanged: the history, the kit's rows and a drum no row plays", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		expect(deluge::ports::clip_edits().delete_kit_row(address_at(2))).to_be_true();
		const int32_t steps = ne::undo_steps();
		const std::vector<uint32_t> record = record_rows();
		const int64_t drums = kit_drums();
		expect(saved_song().empty()).to_be_false();
		expect(ne::undo_steps()).to_equal(steps);
		expect(record_rows()).to_equal(record);
		expect(kit_drums()).to_equal(drums);
	});

	it("saves the song's file, a drum no row plays left out of it", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		expect(deluge::ports::clip_edits().delete_kit_row(address_at(2))).to_be_true();
		const std::string text = saved_song();
		if (deluge::test::golden::updating()) {
			(void)deluge::test::golden::write_if_changed(kPrunedKitSave, text);
		}
		expect(text).to_equal(file_text(kPrunedKitSave));
	});

	it("a row deleted, the song saved and the delete undone, plays its drum, and the next save names it", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		expect(deluge::ports::clip_edits().delete_kit_row(address_at(2))).to_be_true();
		const std::string pruned = saved_song();
		undo();
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});
		expect(kit().drum(project::KitRowId{3})).not_().to_be_null();
		const std::string kept = saved_song();
		expect(pruned.find("\"drumId\": 3")).to_equal(std::string::npos);
		expect(kept.find("\"drumId\": 3")).not_().to_equal(std::string::npos);
	});

	it("deletes a row in one step, its drum kept in the kit and no drum selected", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();

		expect(deluge::ports::clip_edits().delete_kit_row(address_at(2))).to_be_true();

		expect(rows()).to_equal(std::string{"r1:d1 r2:d2"});
		expect(kit_drums()).to_equal(3);
		expect(selected_drum()).to_equal(std::optional<uint32_t>{});
		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(kKitRowStep);

		undo();
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});
	});

	it("deletes the rows with no notes in one step, the rows scrolled to the lowest, and reports it", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		(void)deluge::ports::clip_edits().create_drum_row(current_clip(), bind::KitRowEnd::Highest,
		                                                            project::DrumType::MIDI);
		getCurrentInstrumentClip()->yScroll = 1;
		(void)run.popups();

		expect(std::to_underlying(deluge::ports::clip_edits().delete_unused_kit_rows(current_clip())))
		    .to_equal(std::to_underlying(bind::RowSweep::Deleted));

		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});
		expect(getCurrentInstrumentClip()->yScroll).to_equal(0);
		expect(ne::undo_steps()).to_equal(2);
		expect(newest_step_type()).to_equal(kKitRowStep);
		expect(run.popups()).to_equal(std::vector<std::string>{}, "the scene says it");
	});

	it("removes a drum in no step: its row plays no drum, and a row with no notes goes", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();

		deluge::ports::clip_edits().remove_drum(current_clip(), project::KitRowId{3});
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:-"});
		expect(kit_drums()).to_equal(2);
		expect(ne::undo_steps()).to_equal(0);

		(void)deluge::ports::clip_edits().create_drum_row(current_clip(), bind::KitRowEnd::Highest,
		                                                            project::DrumType::MIDI);
		deluge::ports::clip_edits().remove_drum(current_clip(), project::KitRowId{4});
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:-"});
		expect(ne::undo_steps()).to_equal(1);
	});

	it("has the clip view's MIDI press with a new row's audition held make the drum row", _ {
		RecordingClipEdits fake;
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const Routed routed{fake};

		run.feed({Step::pad(kAudition, kAbove, true), Step::press(ButtonId::Midi, true)});

		expect(fake.calls).to_equal(
		    std::vector<std::string>{std::format("create_drum_row {} highest midi", current_clip().clip_id)});
	});

	it("has the clip view's CV press with a row's audition held make its drum", _ {
		RecordingClipEdits fake;
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const Routed routed{fake};

		run.feed({Step::pad(kAudition, 2, true), Step::press(ButtonId::Cv, true)});

		expect(fake.calls).to_equal(std::vector<std::string>{line("create_drum", {2}) + " gate"});
	});

	it("has the clip view's drag (audition and mute pad held, vertical turn) move the row", _ {
		RecordingClipEdits fake;
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const Routed routed{fake};
		const std::string expected = line("move_kit_row", {0}) + " +1";

		run.feed({Step::pad(kAudition, 0, true), Step::pad(kMute, 0, true), Step::turn(EncoderRole::Vertical, 1)});

		expect(fake.calls).to_equal(std::vector<std::string>{expected});
	});

	it("has the clip view's vertical encoder press with two auditions held move the other onto the selected", _ {
		RecordingClipEdits fake;
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const Routed routed{fake};

		run.feed({Step::pad(kAudition, 0, true), Step::pad(kAudition, 2, true), Step::press(ButtonId::YEnc, true)});

		expect(fake.calls).to_equal(std::vector<std::string>{line("reorder_kit_row", {0, 2})});
	});

	it("a kit row reorder through the clip view keeps older steps, and one undo gives the rows' order back", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		(void)add_gate_row(); // an older step
		const std::string before = rows();
		expect(ne::undo_steps()).to_equal(1);

		run.feed({Step::pad(kAudition, 0, true), Step::pad(kAudition, 2, true), Step::press(ButtonId::YEnc, true)});

		expect(rows()).not_().to_equal(before);
		expect(ne::undo_steps()).to_equal(2);
		undo();
		expect(rows()).to_equal(before);
		expect(ne::undo_steps()).to_equal(1);
	});

	it("has the clip view's SELECT turn with two auditions held flip the selected row's drum", _ {
		RecordingClipEdits fake;
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const Routed routed{fake};

		run.feed({Step::pad(kAudition, 1, true), Step::pad(kAudition, 2, true), Step::press(ButtonId::SelectEnc, true),
		          Step::turn(EncoderRole::Select, 1)});

		expect(fake.calls).to_equal(std::vector<std::string>{line("flip_drum", {2}) + " +1"});
	});

	it("has the clip view's SAVE with a note held delete its row", _ {
		RecordingClipEdits fake;
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const Routed routed{fake};
		const std::string expected = line("delete_kit_row", {2});

		run.feed({Step::pad(9, 2, true), Step::press(ButtonId::Save, true)});

		expect(fake.calls).to_equal(std::vector<std::string>{expected});
	});

	it("has the clip view's SHIFT + KIT + SAVE delete the unused rows", _ {
		const DeleteUnusedRowsOn on;
		RecordingClipEdits fake;
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const Routed routed{fake};

		run.feed({Step::press(ButtonId::Shift, true), Step::press(ButtonId::Kit, true),
		          Step::press(ButtonId::Save, true)});

		// The KIT press is the instrument change first, which a kit clip takes as it is
		expect(fake.calls).to_equal(std::vector<std::string>{
		    std::format("change_device {} {}", current_clip().clip_id, static_cast<int32_t>(project::TrackKind::KIT)),
		    std::format("delete_unused_kit_rows {}", current_clip().clip_id)});
	});

	it("has the drum creator's discard on leaving with no file undo its new drum, with no edit of its own", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::pad(kAudition, 2, true), Step::pad(kAudition, 2, false)});
		const int32_t steps = ne::undo_steps();
		expect(deluge::ports::clip_edits().add_kit_row(current_clip()).value_or(false)).to_be_true();
		const std::optional<uint32_t> made = selected_drum();
		RecordingClipEdits fake;
		const Routed routed{fake};

		deluge::gui::ui::discardShellDrumCreatorBeforeClose();

		expect(fake.calls).to_equal(std::vector<std::string>{});
		const auto* kit = static_cast<const Kit*>(getCurrentInstrumentClip()->output);
		expect(kit->drumWithId(made.value_or(0))).to_be_null();
		expect(ne::undo_steps()).to_equal(steps);
	});

	// The host builds each kit-row, scale and instrument edit from the model, so its object names no instrument clip
	// view member.
	it("links against no instrument clip view member for the kit rows", _ {
		const std::string object = deluge::test::app_object_dir().string() + "/ports/clip_edits.cpp.o";
		expect(std::filesystem::exists(object)).to_be_true(object + " is built");
		std::vector<std::string> members;
		if (FILE* nm = popen(("nm -C '" + object + "'").c_str(), "r"); nm != nullptr) {
			std::array<char, 512> text{};
			while (fgets(text.data(), static_cast<int>(text.size()), nm) != nullptr) {
				const std::string entry{text.data()};
				if (const size_t at = entry.find("InstrumentClipView::"); at != std::string::npos) {
					members.push_back(entry.substr(at, entry.find('(', at) - at));
				}
			}
			pclose(nm);
		}
		expect(members).to_equal(std::vector<std::string>{});
	});

	it("a new sound drum and a row playing it: its param managers go with the undos and come back with the redos", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const std::string before = deluge::ui::scenes::spec::param_store_digest(currentSong->project);
		deluge::edits::AddKitRow add{kit_track(), 99,
		                             project::DocDrum::with_identity({.drum_type = project::DrumType::SOUND})};
		expect(in_new_step(add)).to_equal(Error::NONE);
		deluge::edits::AddNoteRow row{project::ClipId{getCurrentInstrumentClip()->id()},
		                              std::numeric_limits<int32_t>::max(), add.id(), std::nullopt, std::nullopt};
		expect(in_new_step(row)).to_equal(Error::NONE);
		const std::string after = deluge::ui::scenes::spec::param_store_digest(currentSong->project);
		expect(after).not_().to_equal(before);
		// The undos put the stores back as they were: the step holds the drum's params in the clip as made, and the
		// redo makes them again from its versions
		undo();
		undo();
		expect(deluge::ui::scenes::spec::param_store_digest(currentSong->project)).to_equal(before);
		redo();
		redo();
		expect(deluge::ui::scenes::spec::param_store_digest(currentSong->project)).to_equal(after);
	});
	it("moves a stopped kit's row, holding the render for no whole operation", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const uint32_t held = deluge::model::held_record_operations();
		expect(deluge::ports::clip_edits().move_kit_row(address_at(0), 1)).to_be_true();
		expect(rows()).to_equal(std::string{"r2:d2 r1:d1 r3:d3"});
		expect(deluge::model::held_record_operations() - held).to_equal(0u);
	});

	it("deletes a row and flips a drum, holding the render for no whole operation", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const uint32_t held = deluge::model::held_record_operations();
		expect(deluge::ports::clip_edits().delete_kit_row(address_at(2))).to_be_true();
		expect(deluge::ports::clip_edits().flip_drum(address_at(1), 1).has_value()).to_be_true();
		expect(deluge::model::held_record_operations() - held).to_equal(0u);
	});
});
// clang-format on

DELUGE_SPEC(kit_row_gestures_spec, kit_row_gestures_group)
