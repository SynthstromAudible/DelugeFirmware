/// @file
/// @brief `bind::DrumCreator`, the host's port over the clip view's kit song: each member's result asserted on the
///        clip's rows, the kit's drums, the selection, the undo log and the UI's mode. The gestures that reach it are
///        `instrument_clip_scene_spec`'s.
///
/// The kit song's rows r1, r2 and r3, playing drums 1, 2 and 3, are on pad rows 0 to 2, each with notes.

#include "app/guest.h"
#include "board_layout.hpp"
#include "ports/clip_edits.h"
#include "ports/drum_creator.h"
#include "ports/view.h"
#include "project/clip_address.h"
#include "project/drum_type.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "storage/load/randomize_drums.h"
#include "support/held_gestures.h"
#include "support/root_input.h"
#include "ui/scenes/bind/ports/drum_creator.h"

#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "storage/audio/audio_file_holder.h"
#include "storage/multi_range/multi_range.h"

#include "support/note_edit_rig.h"
#include "support/scene_steps.h"

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>

#include "board_layout.hpp"
#include "ui/scenes/bind/ports/clip_edits.h"

#include "storage/multi_range/multisample_range.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.gesture;
import deluge.ui.shell.profile;

namespace script = deluge::ui::test::scene_steps;
namespace ne = deluge::ui::test::note_edit;
namespace project = deluge::project;
using script::Step;

namespace {

/// @brief The audition column.
constexpr uint8_t kAudition = kDisplayWidth + 1;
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
///         drum, or `-` for none.
std::string rows() {
	std::string out;
	for (const NoteRow& row : getCurrentInstrumentClip()->noteRows) {
		std::string drum = "-";
		if (row.drum != nullptr) {
			drum = std::format("d{}{}", row.drum->id().value_or(0), row.drum->type == DrumType::MIDI ? "m" : "");
		}
		out += std::format("{}r{}:{}", out.empty() ? "" : " ", std::to_underlying(row.row_id().value_or({})), drum);
	}
	return out;
}

/// @return The current kit's selected drum's name; empty for none.
std::string selected_name() {
	Drum* drum = kit().selected_drum();
	return drum != nullptr ? std::string{drum->getDrumName()} : std::string{};
}

/// @return The id of the current kit's selected drum; none for none.
std::optional<uint32_t> selected_drum() {
	const Drum* drum = kit().selected_drum();
	return drum != nullptr ? drum->id() : std::nullopt;
}

/// @brief The drum creator's port.
deluge::ui::scenes::bind::DrumCreator& creator() {
	return deluge::ports::drum_creator();
}

/// @return How many steps the redo log holds.
[[nodiscard]] int32_t redo_steps() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[AFTER]; a != nullptr; a = a->nextAction) {
		n++;
	}
	return n;
}

/// @brief Backs out of the browser the creator opened: BACK, then the guest's ticks until it closes.
void back_out() {
	deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Back, true);
	deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Back, false);
	for (int tick = 0; tick < 8 && deluge::app::guest().is_open(); ++tick) {
		deluge::ui::test::root_input::tick();
	}
}

/// @brief What a sample's auto-load leaves on the selected drum: its file on source 0, written to the drum's record.
void auto_load(const char* path) {
	auto* drum = static_cast<SoundDrum*>(kit().selected_drum());
	if (drum == nullptr || std::ssize(drum->sourceResources[0].ranges) == 0) {
		return;
	}
	auto* range = static_cast<MultisampleRange*>(drum->sourceResources[0].ranges.getElement(0));
	range->sampleHolder.filePath = path;
	deluge::edits::recordRanges(*drum, 0);
}

} // namespace

// clang-format off
describe drum_creator_port_group("scenes::bind DrumCreator, the host's port over the clip view's kit song", $ {
	it("opens the browser on a new sample drum for the empty pad row above the drums, selected, inside a visit", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();

		expect(creator().open(current_clip(), kAbove, /*record=*/false, /*quiet=*/false).value_or(false)).to_be_true();

		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3 r4:d4"});
		expect(selected_drum()).to_equal(std::optional<uint32_t>{4});
		expect(selected_name()).to_equal(std::string{"U1"});
		expect(deluge::app::guest().is_open()).to_be_true();
		expect(actionLogger.preview_open()).to_be_true();
		back_out();
	});

	it("takes the new row and drum away on Back with no sample, leaving no step and the redo history", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		creator().delete_row(address_at(1), 1);
		(void)actionLogger.revert(BEFORE, false, false);
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});
		expect(redo_steps()).to_equal(1);

		expect(creator().open(current_clip(), kAbove, /*record=*/false, /*quiet=*/false).value_or(false)).to_be_true();
		back_out();

		expect(deluge::app::guest().is_open()).to_be_false();
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});
		expect(kit().drumWithId(4)).to_be_null();
		expect(ne::undo_steps()).to_equal(0);
		expect(redo_steps()).to_equal(1);
	});

	it("keeps the new drum on Back with no sample on a row that played none, as one step", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::pad(kAudition, 2, true)});
		expect(creator().flip_auditioned(current_clip(), 1).value_or(std::nullopt)).to_equal(std::optional<uint8_t>{2});
		run.feed({Step::pad(kAudition, 2, false)});
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:-"});
		const int32_t steps = ne::undo_steps();

		expect(creator().open(current_clip(), 2, /*record=*/false, /*quiet=*/false).value_or(false)).to_be_true();
		back_out();

		expect(deluge::app::guest().is_open()).to_be_false();
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d4"});
		expect(ne::undo_steps()).to_equal(steps + 1);
	});

	it("keeps the row with the auto-loaded sample on Back, as one step", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();

		expect(creator().open(current_clip(), kAbove, /*record=*/false, /*quiet=*/false).value_or(false)).to_be_true();
		auto_load("SAMPLES/KICK.WAV");
		back_out();

		expect(deluge::app::guest().is_open()).to_be_false();
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3 r4:d4"});
		expect(ne::undo_steps()).to_equal(1);
		(void)actionLogger.revert(BEFORE, false, false);
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});
	});

	it("lets go of the creator with a drum chosen: the row with no drum there plays it, in no step", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		(void)deluge::ports::clip_edits().flip_drum(address_at(2), 1);
		const int32_t steps = ne::undo_steps();

		creator().release(current_clip(), 2, project::KitRowId{3});

		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});
		expect(ne::undo_steps()).to_equal(steps);
	});

	it("replaces the auditioned row's drum with a MIDI drum in one step, and refuses a second", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::pad(kAudition, 2, true)});

		(void)creator().replace_drum(current_clip(), project::DrumType::MIDI);
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d4m"});
		expect(ne::undo_steps()).to_equal(1);

		(void)creator().replace_drum(current_clip(), project::DrumType::MIDI);
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d4m"});
		expect(ne::undo_steps()).to_equal(1);
	});

	it("flips the auditioned row's drum and answers its pad row; with no audition, nothing", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		expect(creator().flip_auditioned(current_clip(), 1).value_or(std::nullopt)).to_equal(std::optional<uint8_t>{});
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:d3"});

		run.feed({Step::pad(kAudition, 2, true)});
		expect(creator().flip_auditioned(current_clip(), 1).value_or(std::nullopt)).to_equal(std::optional<uint8_t>{2});
		expect(rows()).to_equal(std::string{"r1:d1 r2:d2 r3:-"});
	});

	it("deletes a held row in one step", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();

		creator().delete_row(address_at(1), 1);

		expect(rows()).to_equal(std::string{"r1:d1 r3:d3"});
		expect(ne::undo_steps()).to_equal(1);
	});

	it("randomizes nothing for a drum with no sample, and starts the walk for one with a sample", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const deluge::ui::shell::Gestures before = deluge::ports::view::gestures();
		Drum* drum = kit().selected_drum();
		expect(drum).not_().to_be_null();
		if (drum == nullptr) {
			return;
		}
		expect(deluge::storage::load::drum_is_randomizable(drum)).to_be_false();
		expect(creator().randomize(current_clip())).to_be_false();
		expect(deluge::ports::view::gestures().bits()).to_equal(before.bits());

		MultiRange* range = static_cast<SoundDrum*>(drum)->sourceResources[0].getOrCreateFirstRange();
		expect(range).not_().to_be_null();
		if (range == nullptr) {
			return;
		}
		range->getAudioFileHolder()->filePath = "SAMPLES/NONE.WAV";
		expect(deluge::storage::load::drum_is_randomizable(drum)).to_be_true();
		expect(creator().randomize(current_clip())).to_be_true();
		expect(deluge::ports::view::held_only(deluge::ui::shell::Gesture::Loading)).to_be_true();
		deluge::storage::load::randomizeDrums.cancelWalk();
		range->getAudioFileHolder()->filePath.clear();
		deluge::ui::scenes::spec::set_load_gate(false);
	});
});
// clang-format on

DELUGE_SPEC(drum_creator_port_spec, drum_creator_port_group)
